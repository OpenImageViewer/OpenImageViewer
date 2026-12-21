#include <LLUtils/StringDefs.h>
#include <catch2/catch_all.hpp>

#include <Image.h>
#include <ImageItem.h>
#include <OIVAppCore/BrowseResidencyController.h>
#include <OIVAppCore/ImageState.h>
#include <OIVAppCore/ImageResidencyCache.h>
#include <OIVAppCore/Task.h>
#include <Version.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <latch>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

namespace
{
    IMCodec::ImageSharedPtr CreateTestImage(uint32_t width = 1, uint32_t height = 1)
    {
        auto imageItem        = std::make_shared<IMCodec::ImageItem>();
        imageItem->itemType   = IMCodec::ImageItemType::Image;
        imageItem->descriptor = {.width                   = width,
                                 .height                  = height,
                                 .rowPitchInBytes         = width * 4,
                                 .texelFormatDecompressed = IMCodec::TexelFormat::I_B8_G8_R8_A8,
                                 .texelFormatStorage      = IMCodec::TexelFormat::I_B8_G8_R8_A8};
        imageItem->data.Allocate(size_t(width) * height * 4);
        for (size_t i = 0; i < imageItem->data.size(); i += 4)
        {
            imageItem->data.data()[i]     = std::byte{32};
            imageItem->data.data()[i + 1] = std::byte{64};
            imageItem->data.data()[i + 2] = std::byte{128};
            imageItem->data.data()[i + 3] = std::byte{255};
        }
        imageItem->colorInfo.encoding         = IMCodec::ImageItem::ColorInfo::Encoding::SRGB;
        imageItem->colorInfo.transferFunction = IMCodec::ImageItem::ColorInfo::TransferFunction::SRGB;
        imageItem->colorInfo.alphaMode        = IMCodec::ImageItem::ColorInfo::AlphaMode::Opaque;
        return std::make_shared<IMCodec::Image>(imageItem, IMCodec::ImageItemType::Unknown);
    }

    IMCodec::ImageSharedPtr CreateFloatRgbImage(uint32_t width, uint32_t height)
    {
        auto imageItem        = std::make_shared<IMCodec::ImageItem>();
        imageItem->itemType   = IMCodec::ImageItemType::Image;
        imageItem->descriptor = {.width                   = width,
                                 .height                  = height,
                                 .rowPitchInBytes         = width * 3 * static_cast<uint32_t>(sizeof(float)),
                                 .texelFormatDecompressed = IMCodec::TexelFormat::F_R32_G32_B32,
                                 .texelFormatStorage      = IMCodec::TexelFormat::F_R32_G32_B32};
        imageItem->data.Allocate(size_t(width) * height * 3 * sizeof(float));
        constexpr std::array<float, 3> pixel{0.2f, 0.4f, 0.8f};
        for (size_t offset = 0; offset < imageItem->data.size(); offset += sizeof(pixel))
            std::memcpy(imageItem->data.data() + offset, pixel.data(), sizeof(pixel));
        return std::make_shared<IMCodec::Image>(imageItem, IMCodec::ImageItemType::Unknown);
    }

    class FakeResidencyProcessor : public OIV::RequestProcessorType
    {
      public:

        explicit FakeResidencyProcessor(IMCodec::ImageSharedPtr image, bool shouldBlock = false)
            : fImage(std::move(image)), fShouldBlock(shouldBlock)
        {
        }

        bool ProcessResidencyRequest(const OIV::ImageResidencyCacheKey&,
                                     OIV::ImageResidencyCacheValue& outValue) override
        {
            fOperationId = LLUtils::OperationScope::Current().value;
            ++fCallCount;

            std::unique_lock lock(fMutex);
            fStarted = true;
            fStartedCv.notify_all();

            if (fShouldBlock)
                fReleaseCv.wait(lock, [&] { return fReleased; });

            lock.unlock();

            if (fShouldSucceed == false)
                return false;

            outValue = fImage;
            return true;
        }

        void WaitUntilStarted()
        {
            std::unique_lock lock(fMutex);
            fStartedCv.wait(lock, [&] { return fStarted; });
        }

        void Release()
        {
            if (fShouldBlock)
            {
                std::lock_guard lock(fMutex);
                fReleased = true;
            }

            fReleaseCv.notify_all();
        }

        int GetCallCount() const { return fCallCount.load(); }
        LLUtils::OperationId GetOperationId() const { return {fOperationId.load()}; }

        void SetShouldSucceed(bool shouldSucceed) { fShouldSucceed = shouldSucceed; }

      private:

        IMCodec::ImageSharedPtr fImage;
        bool fShouldBlock                       = false;
        std::atomic<std::uint64_t> fOperationId = 0;
        std::atomic<int> fCallCount             = 0;
        std::atomic<bool> fShouldSucceed        = true;

        std::mutex fMutex;
        std::condition_variable fStartedCv;
        std::condition_variable fReleaseCv;
        bool fStarted  = false;
        bool fReleased = false;
    };

    class ReloadResidencyProcessor : public OIV::RequestProcessorType
    {
      public:

        ReloadResidencyProcessor(IMCodec::ImageSharedPtr firstImage, IMCodec::ImageSharedPtr secondImage)
            : fFirstImage(std::move(firstImage)), fSecondImage(std::move(secondImage))
        {
        }

        bool ProcessResidencyRequest(const OIV::ImageResidencyCacheKey&,
                                     OIV::ImageResidencyCacheValue& outValue) override
        {
            const int callIndex = ++fCallCount;

            if (callIndex == 1)
            {
                {
                    std::lock_guard lock(fMutex);
                    fFirstStarted = true;
                }

                fStartedCv.notify_all();

                std::unique_lock lock(fMutex);
                fReleaseCv.wait(lock, [&] { return fFirstReleased; });
                outValue = fFirstImage;
                return true;
            }

            outValue = fSecondImage;
            return true;
        }

        void WaitUntilFirstStarted()
        {
            std::unique_lock lock(fMutex);
            fStartedCv.wait(lock, [&] { return fFirstStarted; });
        }

        void ReleaseFirst()
        {
            {
                std::lock_guard lock(fMutex);
                fFirstReleased = true;
            }

            fReleaseCv.notify_all();
        }

        int GetCallCount() const { return fCallCount.load(); }

      private:

        IMCodec::ImageSharedPtr fFirstImage;
        IMCodec::ImageSharedPtr fSecondImage;
        std::atomic<int> fCallCount = 0;

        std::mutex fMutex;
        std::condition_variable fStartedCv;
        std::condition_variable fReleaseCv;
        bool fFirstStarted  = false;
        bool fFirstReleased = false;
    };

    class SelectiveResidencyProcessor : public OIV::RequestProcessorType
    {
      public:

        explicit SelectiveResidencyProcessor(std::vector<LLUtils::native_string_type> successfulFiles)
            : fSuccessfulFiles(std::move(successfulFiles))
        {
        }

        bool ProcessResidencyRequest(const OIV::ImageResidencyCacheKey& key,
                                     OIV::ImageResidencyCacheValue& outValue) override
        {
            ++fCallCount;

            const auto& fileName = std::get<0>(key);
            if (std::find(fSuccessfulFiles.begin(), fSuccessfulFiles.end(), fileName) == fSuccessfulFiles.end())
                return false;

            outValue = CreateTestImage();
            return true;
        }

        int GetCallCount() const { return fCallCount.load(); }

      private:

        std::vector<LLUtils::native_string_type> fSuccessfulFiles;
        std::atomic<int> fCallCount = 0;
    };

    class FolderSwitchResidencyProcessor : public OIV::RequestProcessorType
    {
      public:

        explicit FolderSwitchResidencyProcessor(IMCodec::ImageSharedPtr image) : fImage(std::move(image)) {}

        bool ProcessResidencyRequest(const OIV::ImageResidencyCacheKey& key,
                                     OIV::ImageResidencyCacheValue& outValue) override
        {
            ++fCallCount;

            if (std::get<0>(key) == LLUTILS_TEXT("folder-a\\a"))
            {
                {
                    std::lock_guard lock(fMutex);
                    fFolderAStarted = true;
                }

                fStartedCv.notify_all();

                std::unique_lock lock(fMutex);
                fReleaseCv.wait(lock, [&] { return fFolderAReleased; });
            }

            outValue = fImage;
            return true;
        }

        void WaitUntilFolderAStarted()
        {
            std::unique_lock lock(fMutex);
            fStartedCv.wait(lock, [&] { return fFolderAStarted; });
        }

        void ReleaseFolderA()
        {
            {
                std::lock_guard lock(fMutex);
                fFolderAReleased = true;
            }

            fReleaseCv.notify_all();
        }

        int GetCallCount() const { return fCallCount.load(); }

      private:

        IMCodec::ImageSharedPtr fImage;
        std::atomic<int> fCallCount = 0;

        std::mutex fMutex;
        std::condition_variable fStartedCv;
        std::condition_variable fReleaseCv;
        bool fFolderAStarted  = false;
        bool fFolderAReleased = false;
    };

    bool WaitUntil(const std::function<bool()>& predicate,
                   std::chrono::milliseconds timeout = std::chrono::milliseconds(500))
    {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (std::chrono::steady_clock::now() < deadline)
        {
            if (predicate())
                return true;

            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }

        return predicate();
    }
}  // namespace

namespace OIV
{
    struct ImageResidencyCacheTestAccess
    {
        static bool HasThumbnailGeneration(ImageResidencyCache& cache)
        {
            std::shared_lock lock(cache.fDefaultProcessor->fThumbnailCacheImagesMutex);
            return !cache.fDefaultProcessor->fThumbnailGenerations.empty();
        }

        static size_t ThumbnailGenerationCount(ImageResidencyCache& cache)
        {
            std::shared_lock lock(cache.fDefaultProcessor->fThumbnailCacheImagesMutex);
            return cache.fDefaultProcessor->fThumbnailGenerations.size();
        }

        static std::unique_lock<std::mutex> LockResidency(ImageResidencyCache& cache)
        {
            return std::unique_lock(cache.fMutex);
        }

        static void RemovePendingThumbnail(ImageResidencyCache& cache, const LLUtils::native_string_type& sourcePath)
        {
            const ImageResidencyCacheKey key{sourcePath, ImageResidencyCacheItemType::Thumbnail};
            cache.fResidentCache.Clear(key);
            cache.fPendingTasks.erase(key);
            cache.fDefaultProcessor->ForgetCachedThumbnailPath(sourcePath);
        }
    };
}  // namespace OIV

TEST_CASE("Task copies share completion state", "[Task]")
{
    Task<int> task = Task<int>::CreatePending();
    Task<int> copy = task;

    std::jthread worker(
        [task]() mutable
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            task.SetValue(42);
        });

    REQUIRE(task.await_ready() == false);
    REQUIRE(copy.get() == 42);
    REQUIRE(task.get() == 42);
    REQUIRE(task.await_ready() == true);
}

TEST_CASE("PriorityTaskExecutor preserves submission order for equal priorities", "[TaskExecutor]")
{
    std::mutex processedMutex;
    std::vector<int> processedOrder;

    PriorityTaskExecutor<int, int> executor(1,
                                            [&](const int request)
                                            {
                                                std::lock_guard lock(processedMutex);
                                                processedOrder.push_back(request);
                                                return request;
                                            });

    auto firstTask  = executor.Submit(1, 0);
    auto secondTask = executor.Submit(2, 0);

    REQUIRE(firstTask.get() == 1);
    REQUIRE(secondTask.get() == 2);
    REQUIRE(processedOrder == std::vector<int>{1, 2});
}

TEST_CASE("PriorityTaskExecutor reprioritizes queued work", "[TaskExecutor]")
{
    std::latch started(1), release(1);
    std::mutex mutex;
    std::vector<int> order;
    PriorityTaskExecutor<int, int> executor(1,
                                            [&](int value)
                                            {
                                                if (value == 1)
                                                {
                                                    started.count_down();
                                                    release.wait();
                                                }
                                                std::lock_guard lock(mutex);
                                                order.push_back(value);
                                                return value;
                                            });
    auto running = executor.Submit(1, 0);
    started.wait();
    auto reprioritized = executor.Submit(2, -1);
    auto queued        = executor.Submit(3, 0);
    CHECK(executor.Reprioritize(reprioritized, 5));
    release.count_down();
    CHECK(running.get() == 1);
    CHECK(reprioritized.get() == 2);
    CHECK(queued.get() == 3);
    CHECK(order == std::vector<int>{1, 2, 3});
}

TEST_CASE("PriorityTaskExecutor cancels a queued task by its handle", "[TaskExecutor]")
{
    std::latch started(1), release(1);
    PriorityTaskExecutor<int, int> executor(1,
                                            [&](int value)
                                            {
                                                if (value == 1)
                                                {
                                                    started.count_down();
                                                    release.wait();
                                                }
                                                return value;
                                            });
    auto running = executor.Submit(1, 0);
    started.wait();
    auto cancelled = executor.Submit(2, 0);
    CHECK(executor.Cancel(cancelled));
    auto queued = executor.Submit(3, 0);
    release.count_down();
    CHECK(running.get() == 1);
    CHECK_THROWS_AS(cancelled.get(), TaskError);
    CHECK(queued.get() == 3);
}

TEST_CASE("Explicit executor shutdown cancels queued work and joins running work", "[TaskExecutor][wlx]")
{
    std::latch started(1), release(1);
    PriorityTaskExecutor<int, int> executor(1,
                                            [&](int value)
                                            {
                                                started.count_down();
                                                release.wait();
                                                return value;
                                            });
    auto running = executor.Submit(1, 0);
    started.wait();
    auto queued         = executor.Submit(2, 0);
    TaskError cancelled = TaskError::None;
    std::jthread unblock(
        [&]
        {
            try
            {
                (void) queued.get();
            }
            catch (TaskError error)
            {
                cancelled = error;
            }
            release.count_down();
        });
    executor.Stop();
    unblock.join();
    CHECK(cancelled == TaskError::ExecutorStopped);
    CHECK(running.get() == 1);
    CHECK_NOTHROW(executor.Stop());
    CHECK_THROWS_AS(executor.Submit(3, 0).get(), TaskError);
}

TEST_CASE("ImageResidencyCache coalesces in-flight requests and caches successful results", "[Residency]")
{
    auto expectedImage                   = CreateTestImage();
    auto processor                       = std::make_unique<FakeResidencyProcessor>(expectedImage, true);
    FakeResidencyProcessor* processorPtr = processor.get();
    OIV::ImageResidencyCache residency(std::move(processor), 1);

    OIV::TicketID firstTask;
    REQUIRE_NOTHROW(firstTask = residency.requestResidencyAsync(LLUTILS_TEXT("image-a"),
                                                                OIV::ImageResidencyCacheItemType::FullSize));
    REQUIRE_NOTHROW(processorPtr->WaitUntilStarted());

    OIV::TicketID secondTask;
    REQUIRE_NOTHROW(secondTask = residency.requestResidencyAsync(LLUTILS_TEXT("image-a"),
                                                                 OIV::ImageResidencyCacheItemType::FullSize));
    REQUIRE(processorPtr->GetCallCount() == 1);

    REQUIRE_NOTHROW(processorPtr->Release());

    IMCodec::ImageSharedPtr firstImage;
    IMCodec::ImageSharedPtr secondImage;
    REQUIRE_NOTHROW(firstImage = firstTask.get());
    REQUIRE_NOTHROW(secondImage = secondTask.get());
    REQUIRE(firstImage == expectedImage);
    REQUIRE(secondImage == expectedImage);
    REQUIRE(processorPtr->GetCallCount() == 1);

    OIV::TicketID cachedTask;
    REQUIRE_NOTHROW(cachedTask = residency.requestResidencyAsync(LLUTILS_TEXT("image-a"),
                                                                 OIV::ImageResidencyCacheItemType::FullSize));
    REQUIRE(cachedTask.await_ready() == true);
    IMCodec::ImageSharedPtr cachedImage;
    REQUIRE_NOTHROW(cachedImage = cachedTask.get());
    REQUIRE(cachedImage == expectedImage);
    REQUIRE(processorPtr->GetCallCount() == 1);
}

TEST_CASE("Thumbnail residency derives from a pending full-size read-ahead without a second decode", "[Residency]")
{
    auto expectedImage = CreateTestImage();
    auto processor     = std::make_unique<FakeResidencyProcessor>(expectedImage, true);
    auto* processorPtr = processor.get();
    OIV::ImageResidencyCache residency(std::move(processor), 1);
    std::vector<OIV::ImageResidencyChanged> changes;
    auto subscription = residency.GetResidencyChangedEvent().Subscribe([&](const OIV::ImageResidencyChanged& change)
                                                                       { changes.push_back(change); });

    auto fullTask = residency.requestResidencyAsync(LLUTILS_TEXT("shared.jpg"),
                                                    OIV::ImageResidencyCacheItemType::FullSize);
    processorPtr->WaitUntilStarted();
    auto thumbnailTask = residency.requestResidencyAsync(LLUTILS_TEXT("shared.jpg"),
                                                         OIV::ImageResidencyCacheItemType::Thumbnail);
    CHECK(processorPtr->GetCallCount() == 1);
    processorPtr->Release();

    CHECK(fullTask.get() == expectedImage);
    const auto thumbnail = thumbnailTask.get();
    REQUIRE(thumbnail);
    CHECK(thumbnail->GetWidth() == 1);
    CHECK(thumbnail->GetHeight() == 1);
    CHECK(residency.getResidencyState(LLUTILS_TEXT("shared.jpg"), OIV::ImageResidencyCacheItemType::FullSize) ==
          OIV::ResidencyState::Resident);
    CHECK(residency.getResidencyState(LLUTILS_TEXT("shared.jpg"), OIV::ImageResidencyCacheItemType::Thumbnail) ==
          OIV::ResidencyState::Resident);
    CHECK(processorPtr->GetCallCount() == 1);
    REQUIRE(changes.size() == 2);
    CHECK(std::get<1>(changes[0].key) == OIV::ImageResidencyCacheItemType::FullSize);
    CHECK(std::get<1>(changes[1].key) == OIV::ImageResidencyCacheItemType::Thumbnail);
    CHECK(changes[1].value == thumbnail);
}

TEST_CASE("Throwing thumbnail residency listeners do not strand deferred tickets", "[Residency]")
{
    auto expectedImage = CreateTestImage();
    auto processor     = std::make_unique<FakeResidencyProcessor>(expectedImage, true);
    auto* processorPtr = processor.get();
    OIV::ImageResidencyCache residency(std::move(processor), 1);
    std::mutex notificationMutex;
    std::condition_variable notificationCv;
    bool thumbnailNotified = false;
    auto subscription      = residency.GetResidencyChangedEvent().Subscribe(
        [&](const OIV::ImageResidencyChanged& change)
        {
            if (std::get<1>(change.key) == OIV::ImageResidencyCacheItemType::Thumbnail)
            {
                {
                    std::lock_guard lock(notificationMutex);
                    thumbnailNotified = true;
                }
                notificationCv.notify_one();
                throw std::runtime_error("simulated listener failure");
            }
        });

    auto fullTask = residency.requestResidencyAsync(LLUTILS_TEXT("throwing-listener.jpg"),
                                                    OIV::ImageResidencyCacheItemType::FullSize);
    processorPtr->WaitUntilStarted();
    auto thumbnailTask = residency.requestResidencyAsync(LLUTILS_TEXT("throwing-listener.jpg"),
                                                         OIV::ImageResidencyCacheItemType::Thumbnail);
    processorPtr->Release();

    CHECK(fullTask.get() == expectedImage);
    {
        std::unique_lock lock(notificationMutex);
        REQUIRE(notificationCv.wait_for(lock, std::chrono::seconds(1), [&] { return thumbnailNotified; }));
    }
    CHECK(thumbnailTask.await_ready());
    CHECK(thumbnailTask.get());
    CHECK(residency.getResidencyState(LLUTILS_TEXT("throwing-listener.jpg"),
                                      OIV::ImageResidencyCacheItemType::Thumbnail) == OIV::ResidencyState::Resident);
}

TEST_CASE("Thumbnail residency scales an already resident full-size image", "[Residency]")
{
    auto expectedImage = CreateTestImage(256, 192);
    auto processor     = std::make_unique<FakeResidencyProcessor>(expectedImage);
    auto* processorPtr = processor.get();
    OIV::ImageResidencyCache residency(std::move(processor), 1);
    const auto full =
        residency.requestResidencyAsync(LLUTILS_TEXT("large.png"), OIV::ImageResidencyCacheItemType::FullSize).get();
    const auto thumbnail =
        residency.requestResidencyAsync(LLUTILS_TEXT("large.png"), OIV::ImageResidencyCacheItemType::Thumbnail).get();
    REQUIRE(full == expectedImage);
    REQUIRE(thumbnail);
    CHECK(thumbnail->GetWidth() == 128);
    CHECK(thumbnail->GetHeight() == 96);
    CHECK(
        residency.requestResidencyAsync(LLUTILS_TEXT("large.png"), OIV::ImageResidencyCacheItemType::FullSize).get() ==
        expectedImage);
    CHECK(processorPtr->GetCallCount() == 1);
}

TEST_CASE("Thumbnail residency converts float RGB images", "[Residency][Thumbnail]")
{
    auto expectedImage = CreateFloatRgbImage(256, 192);
    auto processor     = std::make_unique<FakeResidencyProcessor>(expectedImage);
    OIV::ImageResidencyCache residency(std::move(processor), 1);
    const auto full =
        residency.requestResidencyAsync(LLUTILS_TEXT("float-rgb.tif"), OIV::ImageResidencyCacheItemType::FullSize).get();
    REQUIRE(full == expectedImage);

    const auto thumbnail = residency
                               .requestResidencyAsync(LLUTILS_TEXT("float-rgb.tif"),
                                                      OIV::ImageResidencyCacheItemType::Thumbnail)
                               .get();
    REQUIRE(thumbnail);
    CHECK(thumbnail->GetTexelFormat() == IMCodec::TexelFormat::I_B8_G8_R8_A8);
    CHECK(thumbnail->GetWidth() == 128);
    CHECK(thumbnail->GetHeight() == 96);
}

TEST_CASE("Cancelling pending thumbnail work preserves completed residency", "[Residency]")
{
    auto image         = CreateTestImage(256, 192);
    auto processor     = std::make_unique<FakeResidencyProcessor>(image);
    auto* processorPtr = processor.get();
    OIV::ImageResidencyCache residency(std::move(processor), 1);
    const auto thumbnail =
        residency.requestResidencyAsync(LLUTILS_TEXT("retained.png"), OIV::ImageResidencyCacheItemType::Thumbnail).get();
    REQUIRE(thumbnail);

    residency.cancelPendingResidency(LLUTILS_TEXT("retained.png"), OIV::ImageResidencyCacheItemType::Thumbnail);

    CHECK(residency.getResidencyState(LLUTILS_TEXT("retained.png"), OIV::ImageResidencyCacheItemType::Thumbnail) ==
          OIV::ResidencyState::Resident);
    CHECK(residency.requestResidencyAsync(LLUTILS_TEXT("retained.png"), OIV::ImageResidencyCacheItemType::Thumbnail)
              .get() == thumbnail);
    CHECK(processorPtr->GetCallCount() == 1);
}

#if defined(OIV_TEST_TRANSFER_ENCODERS) && defined(OIV_TEST_WEBP_ENCODER)
TEST_CASE("Thumbnail disk cache uses source content hashes", "[Residency][ThumbnailCache]")
{
    const auto root      = std::filesystem::temp_directory_path() /
                           ("oiv-thumbnail-cache-" +
                            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto inputFile = root / "source.png";
    const auto cacheDir  = root / "Thumbnails";
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup()
        {
            std::error_code error;
            std::filesystem::remove_all(path, error);
        }
    } cleanup{root};

    std::filesystem::create_directories(cacheDir);
    std::ofstream(cacheDir / "legacy.png", std::ios::binary).put('x');
    std::ofstream(cacheDir / "metadata.txt") << "OIV-THUMBNAILS-1-WEBP-Q90 0.17.0 128 96\n";
    const auto countExtension = [&](const std::filesystem::path& extension)
    {
        return std::count_if(std::filesystem::directory_iterator(cacheDir), std::filesystem::directory_iterator{},
                             [&](const auto& entry) { return entry.path().extension() == extension; });
    };

    IMCodec::ImageLoader loader;
    const auto writeSource = [&](IMCodec::ImageSharedPtr image)
    {
        OIV::ImageState state;
        state.SetSelectedSource(std::move(image));
        state.Refresh(OIV::ImageProcessingStage::RenderFormat);
        LLUtils::Buffer encoded;
        REQUIRE(loader.Encode(state.GetRetainedImage(OIV::ImageProcessingStage::RenderFormat), LLUTILS_TEXT("png"),
                              encoded) == IMCodec::ImageResult::Success);
        std::filesystem::create_directories(root);
        std::ofstream output(inputFile, std::ios::binary | std::ios::trunc);
        REQUIRE(output);
        output.write(reinterpret_cast<const char*>(encoded.data()), static_cast<std::streamsize>(encoded.size()));
        REQUIRE(output.good());
    };

    std::vector<std::byte> expectedThumbnail;
    writeSource(CreateTestImage(256, 192));
    {
        OIV::ImageResidencyCache residency(cacheDir);
        const auto thumbnail =
            residency.requestResidencyAsync(inputFile.native(), OIV::ImageResidencyCacheItemType::Thumbnail).get();
        REQUIRE(thumbnail);
        expectedThumbnail.assign(thumbnail->GetBuffer(), thumbnail->GetBuffer() + thumbnail->GetSizeInMemory());
    }
    CHECK(std::distance(std::filesystem::directory_iterator(cacheDir), std::filesystem::directory_iterator{}) == 2);
    CHECK(countExtension(".webp") == 1);
    CHECK(countExtension(".png") == 0);

    writeSource(CreateTestImage(128, 96));
    {
        OIV::ImageResidencyCache residency(cacheDir);
        const auto thumbnail =
            residency.requestResidencyAsync(inputFile.native(), OIV::ImageResidencyCacheItemType::Thumbnail).get();
        REQUIRE(thumbnail);
        CHECK(thumbnail->GetWidth() == 128);
        CHECK(thumbnail->GetHeight() == 96);
    }
    CHECK(std::distance(std::filesystem::directory_iterator(cacheDir), std::filesystem::directory_iterator{}) == 3);
    CHECK(countExtension(".webp") == 2);

    {
        OIV::ImageResidencyCache residency(cacheDir);
        residency.SetThumbnailMaxWidth(64);
        const auto thumbnail =
            residency.requestResidencyAsync(inputFile.native(), OIV::ImageResidencyCacheItemType::Thumbnail).get();
        REQUIRE(thumbnail);
        CHECK(thumbnail->GetWidth() == 64);
        CHECK(thumbnail->GetHeight() == 48);
    }
    CHECK(std::distance(std::filesystem::directory_iterator(cacheDir), std::filesystem::directory_iterator{}) == 2);
    CHECK(countExtension(".webp") == 1);
    {
        std::ifstream metadata(cacheDir / "metadata.txt");
        std::string contents((std::istreambuf_iterator<char>(metadata)), std::istreambuf_iterator<char>());
        CHECK(contents == "OIV-THUMBNAILS-1-WEBP-Q90 " + OIV::FormatReleaseVersion(OIV::CurrentVersion) + " 64 48\n");
    }

    {
        OIV::ImageResidencyCache residency(cacheDir);
        const auto thumbnail =
            residency.requestResidencyAsync(inputFile.native(), OIV::ImageResidencyCacheItemType::Thumbnail).get();
        REQUIRE(thumbnail);
        CHECK(thumbnail->GetWidth() == 128);
        CHECK(thumbnail->GetHeight() == 96);
        REQUIRE(expectedThumbnail.size() == thumbnail->GetSizeInMemory());
        int maximumChannelDifference = 0;
        for (size_t i = 0; i < thumbnail->GetSizeInMemory(); ++i)
        {
            const int difference     = std::to_integer<int>(expectedThumbnail[i]) -
                                       std::to_integer<int>(thumbnail->GetBuffer()[i]);
            maximumChannelDifference = std::max(maximumChannelDifference, difference < 0 ? -difference : difference);
        }
        CHECK(maximumChannelDifference <= 16);
    }
    CHECK(std::distance(std::filesystem::directory_iterator(cacheDir), std::filesystem::directory_iterator{}) == 2);
    CHECK(countExtension(".webp") == 1);
}

TEST_CASE("Removed thumbnail requests cannot republish their cached path", "[Residency][ThumbnailCache][concurrency]")
{
    const auto root      = std::filesystem::temp_directory_path() /
                           ("oiv-thumbnail-path-removal-" +
                            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto inputFile = root / "source.png";
    const auto cacheDir  = root / "Thumbnails";
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup()
        {
            std::error_code error;
            std::filesystem::remove_all(path, error);
        }
    } cleanup{root};

    IMCodec::ImageLoader loader;
    OIV::ImageState state;
    state.SetSelectedSource(CreateTestImage(1024, 768));
    state.Refresh(OIV::ImageProcessingStage::RenderFormat);
    LLUtils::Buffer encoded;
    REQUIRE(loader.Encode(state.GetRetainedImage(OIV::ImageProcessingStage::RenderFormat), LLUTILS_TEXT("png"),
                          encoded) == IMCodec::ImageResult::Success);
    std::filesystem::create_directories(root);
    std::ofstream output(inputFile, std::ios::binary);
    REQUIRE(output);
    output.write(reinterpret_cast<const char*>(encoded.data()), static_cast<std::streamsize>(encoded.size()));
    REQUIRE(output.good());
    output.close();

    OIV::ImageResidencyCache residency(cacheDir, 1);
    auto request = residency.requestResidencyAsync(inputFile.native(), OIV::ImageResidencyCacheItemType::Thumbnail);
    REQUIRE(WaitUntil([&] { return OIV::ImageResidencyCacheTestAccess::HasThumbnailGeneration(residency); },
                      std::chrono::seconds(10)));

    auto residencyLock = OIV::ImageResidencyCacheTestAccess::LockResidency(residency);
    REQUIRE(WaitUntil([&] { return !OIV::ImageResidencyCacheTestAccess::HasThumbnailGeneration(residency); },
                      std::chrono::seconds(10)));
    REQUIRE(WaitUntil(
        [&]
        {
            if (!std::filesystem::exists(cacheDir))
                return false;
            return std::ranges::any_of(std::filesystem::directory_iterator(cacheDir),
                                       std::filesystem::directory_iterator{},
                                       [](const auto& entry) { return entry.path().extension() == ".webp"; });
        },
        std::chrono::seconds(10)));

    // Removal occurs after the cache file is written but before its path can be published by the worker.
    OIV::ImageResidencyCacheTestAccess::RemovePendingThumbnail(residency, inputFile.native());
    residencyLock.unlock();
    REQUIRE(WaitUntil([&] { return request.await_ready(); }, std::chrono::seconds(10)));
    try
    {
        (void) request.get();
    }
    catch (...)
    {
    }

    CHECK(residency.getResidencyState(inputFile.native(), OIV::ImageResidencyCacheItemType::Thumbnail) ==
          OIV::ResidencyState::NotResident);
    CHECK_FALSE(residency.getThumbnailCacheFilePath(inputFile.native()));
}

TEST_CASE("Removing one thumbnail does not block another in-flight cache path",
          "[Residency][ThumbnailCache][concurrency]")
{
    const auto root       = std::filesystem::temp_directory_path() /
                            ("oiv-thumbnail-path-independent-removal-" +
                             std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto firstFile  = root / "first.png";
    const auto secondFile = root / "second.png";
    const auto cacheDir   = root / "Thumbnails";
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup()
        {
            std::error_code error;
            std::filesystem::remove_all(path, error);
        }
    } cleanup{root};

    IMCodec::ImageLoader loader;
    const auto writeSource = [&](const std::filesystem::path& path, IMCodec::ImageSharedPtr image)
    {
        OIV::ImageState state;
        state.SetSelectedSource(std::move(image));
        state.Refresh(OIV::ImageProcessingStage::RenderFormat);
        LLUtils::Buffer encoded;
        REQUIRE(loader.Encode(state.GetRetainedImage(OIV::ImageProcessingStage::RenderFormat), LLUTILS_TEXT("png"),
                              encoded) == IMCodec::ImageResult::Success);
        std::filesystem::create_directories(path.parent_path());
        std::ofstream output(path, std::ios::binary);
        REQUIRE(output);
        output.write(reinterpret_cast<const char*>(encoded.data()), static_cast<std::streamsize>(encoded.size()));
        REQUIRE(output.good());
    };
    writeSource(firstFile, CreateTestImage(1024, 768));
    writeSource(secondFile, CreateTestImage(1536, 1152));

    OIV::ImageResidencyCache residency(cacheDir, 2);
    auto firstRequest  = residency.requestResidencyAsync(firstFile.native(),
                                                         OIV::ImageResidencyCacheItemType::Thumbnail);
    auto secondRequest = residency.requestResidencyAsync(secondFile.native(),
                                                         OIV::ImageResidencyCacheItemType::Thumbnail);
    REQUIRE(WaitUntil([&] { return OIV::ImageResidencyCacheTestAccess::ThumbnailGenerationCount(residency) == 2; },
                      std::chrono::seconds(10)));

    auto residencyLock = OIV::ImageResidencyCacheTestAccess::LockResidency(residency);
    REQUIRE(WaitUntil(
        [&]
        {
            if (!std::filesystem::exists(cacheDir))
                return false;
            const auto count = std::ranges::count_if(std::filesystem::directory_iterator(cacheDir),
                                                     std::filesystem::directory_iterator{}, [](const auto& entry)
                                                     { return entry.path().extension() == ".webp"; });
            return count == 2 && OIV::ImageResidencyCacheTestAccess::ThumbnailGenerationCount(residency) == 0;
        },
        std::chrono::seconds(10)));

    // Both paths have been generated and their workers are held before completion; removing the first must not
    // invalidate publication of the second path.
    OIV::ImageResidencyCacheTestAccess::RemovePendingThumbnail(residency, firstFile.native());
    residencyLock.unlock();
    REQUIRE(
        WaitUntil([&] { return firstRequest.await_ready() && secondRequest.await_ready(); }, std::chrono::seconds(10)));
    (void) firstRequest.get();
    REQUIRE(secondRequest.get());

    CHECK(residency.getResidencyState(firstFile.native(), OIV::ImageResidencyCacheItemType::Thumbnail) ==
          OIV::ResidencyState::NotResident);
    CHECK_FALSE(residency.getThumbnailCacheFilePath(firstFile.native()));
    CHECK(residency.getResidencyState(secondFile.native(), OIV::ImageResidencyCacheItemType::Thumbnail) ==
          OIV::ResidencyState::Resident);
    CHECK(residency.getThumbnailCacheFilePath(secondFile.native()));
}
#endif

TEST_CASE("ImageResidencyCache publishes completed residency changes", "[Residency]")
{
    auto image = CreateTestImage();
    OIV::ImageResidencyCache residency(std::make_unique<FakeResidencyProcessor>(image), 1);
    std::vector<OIV::ImageResidencyChanged> changes;
    auto subscription = residency.GetResidencyChangedEvent().Subscribe([&](const OIV::ImageResidencyChanged& change)
                                                                       { changes.push_back(change); });

    REQUIRE(
        residency.requestResidencyAsync(LLUTILS_TEXT("events.jpg"), OIV::ImageResidencyCacheItemType::FullSize).get() ==
        image);
    REQUIRE(
        residency.requestResidencyAsync(LLUTILS_TEXT("events.jpg"), OIV::ImageResidencyCacheItemType::Thumbnail).get());

    REQUIRE(changes.size() == 2);
    CHECK(std::get<1>(changes[0].key) == OIV::ImageResidencyCacheItemType::FullSize);
    CHECK(changes[0].state == OIV::ResidencyState::Resident);
    CHECK(changes[0].value == nullptr);
    CHECK(std::get<1>(changes[1].key) == OIV::ImageResidencyCacheItemType::Thumbnail);
    CHECK(changes[1].state == OIV::ResidencyState::Resident);
    CHECK(changes[1].value != nullptr);
}

TEST_CASE("Removed deferred thumbnail requests skip resampling when full-size loading completes", "[Residency]")
{
    auto expectedImage = CreateTestImage();
    auto processor     = std::make_unique<FakeResidencyProcessor>(expectedImage, true);
    auto* processorPtr = processor.get();
    OIV::ImageResidencyCache residency(std::move(processor), 1);

    auto fullTask = residency.requestResidencyAsync(LLUTILS_TEXT("removed.jpg"),
                                                    OIV::ImageResidencyCacheItemType::FullSize);
    processorPtr->WaitUntilStarted();
    auto thumbnailTask = residency.requestResidencyAsync(LLUTILS_TEXT("removed.jpg"),
                                                         OIV::ImageResidencyCacheItemType::Thumbnail);
    residency.removeResidency(LLUTILS_TEXT("removed.jpg"), OIV::ImageResidencyCacheItemType::Thumbnail);
    processorPtr->Release();

    CHECK(fullTask.get() == expectedImage);
    CHECK_FALSE(thumbnailTask.get());
    CHECK(residency.getResidencyState(LLUTILS_TEXT("removed.jpg"), OIV::ImageResidencyCacheItemType::Thumbnail) ==
          OIV::ResidencyState::NotResident);
    CHECK(processorPtr->GetCallCount() == 1);
}

TEST_CASE("ImageResidencyCache retries after a failed request", "[Residency]")
{
    auto expectedImage                   = CreateTestImage();
    auto processor                       = std::make_unique<FakeResidencyProcessor>(expectedImage);
    FakeResidencyProcessor* processorPtr = processor.get();
    OIV::ImageResidencyCache residency(std::move(processor), 1);

    processorPtr->SetShouldSucceed(false);
    OIV::TicketID failedTask;
    REQUIRE_NOTHROW(failedTask = residency.requestResidencyAsync(LLUTILS_TEXT("image-b"),
                                                                 OIV::ImageResidencyCacheItemType::Thumbnail));
    IMCodec::ImageSharedPtr failedImage;
    REQUIRE_NOTHROW(failedImage = failedTask.get());
    REQUIRE(failedImage == nullptr);
    REQUIRE(processorPtr->GetCallCount() == 1);

    processorPtr->SetShouldSucceed(true);
    OIV::TicketID retryTask;
    REQUIRE_NOTHROW(retryTask = residency.requestResidencyAsync(LLUTILS_TEXT("image-b"),
                                                                OIV::ImageResidencyCacheItemType::Thumbnail));
    IMCodec::ImageSharedPtr retryImage;
    REQUIRE_NOTHROW(retryImage = retryTask.get());
    REQUIRE(retryImage == expectedImage);
    REQUIRE(processorPtr->GetCallCount() == 2);
}

TEST_CASE("ImageResidencyCache removes resident items from the cache", "[Residency]")
{
    auto expectedImage = CreateTestImage();
    auto processor     = std::make_unique<FakeResidencyProcessor>(expectedImage);
    OIV::ImageResidencyCache residency(std::move(processor), 1);

    auto firstTask = residency.requestResidencyAsync(LLUTILS_TEXT("image-c"),
                                                     OIV::ImageResidencyCacheItemType::FullSize);
    REQUIRE(firstTask.get() == expectedImage);
    REQUIRE(residency.getResidencyState(LLUTILS_TEXT("image-c"), OIV::ImageResidencyCacheItemType::FullSize) ==
            OIV::ResidencyState::Resident);

    residency.removeResidency(LLUTILS_TEXT("image-c"), OIV::ImageResidencyCacheItemType::FullSize);
    REQUIRE(residency.getResidencyState(LLUTILS_TEXT("image-c"), OIV::ImageResidencyCacheItemType::FullSize) ==
            OIV::ResidencyState::NotResident);
}

TEST_CASE("ImageResidencyCache reload bypasses stale in-flight requests", "[Residency]")
{
    auto firstImage                        = CreateTestImage();
    auto secondImage                       = CreateTestImage();
    auto processor                         = std::make_unique<ReloadResidencyProcessor>(firstImage, secondImage);
    ReloadResidencyProcessor* processorPtr = processor.get();
    OIV::ImageResidencyCache residency(std::move(processor), 2);

    auto firstTask = residency.requestResidencyAsync(LLUTILS_TEXT("image-reload"),
                                                     OIV::ImageResidencyCacheItemType::FullSize);
    processorPtr->WaitUntilFirstStarted();

    residency.removeResidency(LLUTILS_TEXT("image-reload"), OIV::ImageResidencyCacheItemType::FullSize);
    auto secondTask = residency.requestResidencyAsync(LLUTILS_TEXT("image-reload"),
                                                      OIV::ImageResidencyCacheItemType::FullSize);

    REQUIRE(WaitUntil([&] { return processorPtr->GetCallCount() >= 2; }));
    REQUIRE(secondTask.get() == secondImage);

    processorPtr->ReleaseFirst();
    REQUIRE(firstTask.get() == firstImage);

    auto cachedTask = residency.requestResidencyAsync(LLUTILS_TEXT("image-reload"),
                                                      OIV::ImageResidencyCacheItemType::FullSize);
    REQUIRE(cachedTask.await_ready() == true);
    REQUIRE(cachedTask.get() == secondImage);
    REQUIRE(processorPtr->GetCallCount() == 2);
}

TEST_CASE("BrowseResidencyController predicts forward and bounds retained residency", "[Residency][BrowsePolicy]")
{
    auto processor = std::make_unique<FakeResidencyProcessor>(CreateTestImage());
    OIV::ImageResidencyCache residency(std::move(processor), 1);

    std::mutex callbackMutex;
    std::condition_variable callbackCv;
    std::vector<LLUtils::native_string_type> currentReadyFiles;

    OIV::BrowseResidencyController manager(
        residency,
        [&](const LLUtils::native_string_type& fileName, IMCodec::ImageSharedPtr)
        {
            std::lock_guard lock(callbackMutex);
            currentReadyFiles.push_back(fileName);
            callbackCv.notify_all();
        },
        [](const OIV::BrowseResidencyController::FolderFileListSnapshot&, const LLUtils::native_string_type&,
           IMCodec::ImageSharedPtr) {});

    const OIV::BrowseResidencyController::FolderFileListSnapshot fileList{
        LLUTILS_TEXT("folder-a"),
        {LLUTILS_TEXT("a"), LLUTILS_TEXT("b"), LLUTILS_TEXT("c"), LLUTILS_TEXT("d"), LLUTILS_TEXT("e"),
         LLUTILS_TEXT("f"), LLUTILS_TEXT("g")},
        0};

    manager.RefreshCommittedCurrent(fileList);
    REQUIRE(WaitUntil(
        [&]
        {
            return residency.getResidencyState(LLUTILS_TEXT("b"), OIV::ImageResidencyCacheItemType::FullSize) ==
                       OIV::ResidencyState::Resident &&
                   residency.getResidencyState(LLUTILS_TEXT("c"), OIV::ImageResidencyCacheItemType::FullSize) ==
                       OIV::ResidencyState::Resident;
        }));

    auto secondSnapshot         = fileList;
    secondSnapshot.currentIndex = 1;
    manager.CommitNavigation(secondSnapshot, 0);
    REQUIRE(WaitUntil(
        [&]
        {
            return residency.getResidencyState(LLUTILS_TEXT("d"), OIV::ImageResidencyCacheItemType::FullSize) ==
                   OIV::ResidencyState::Resident;
        }));

    auto thirdSnapshot         = fileList;
    thirdSnapshot.currentIndex = 2;
    manager.CommitNavigation(thirdSnapshot, 1);
    REQUIRE(WaitUntil(
        [&]
        {
            return residency.getResidencyState(LLUTILS_TEXT("e"), OIV::ImageResidencyCacheItemType::FullSize) ==
                   OIV::ResidencyState::Resident;
        }));

    auto fourthSnapshot         = fileList;
    fourthSnapshot.currentIndex = 3;
    manager.CommitNavigation(fourthSnapshot, 2);
    REQUIRE(WaitUntil(
        [&]
        {
            return residency.getResidencyState(LLUTILS_TEXT("f"), OIV::ImageResidencyCacheItemType::FullSize) ==
                       OIV::ResidencyState::Resident &&
                   residency.getResidencyState(LLUTILS_TEXT("a"), OIV::ImageResidencyCacheItemType::FullSize) ==
                       OIV::ResidencyState::NotResident;
        }));

    REQUIRE_FALSE(WaitUntil(
        [&]
        {
            std::lock_guard lock(callbackMutex);
            return currentReadyFiles.empty() == false;
        },
        std::chrono::milliseconds(100)));
}

TEST_CASE("BrowseResidencyController reverses prediction direction and reloads through residency",
          "[Residency][BrowsePolicy]")
{
    auto processor                       = std::make_unique<FakeResidencyProcessor>(CreateTestImage());
    FakeResidencyProcessor* processorPtr = processor.get();
    OIV::ImageResidencyCache residency(std::move(processor), 1);

    std::atomic<int> currentReadyCount = 0;
    OIV::BrowseResidencyController manager(
        residency, [&](const LLUtils::native_string_type&, IMCodec::ImageSharedPtr) { ++currentReadyCount; },
        [](const OIV::BrowseResidencyController::FolderFileListSnapshot&, const LLUtils::native_string_type&,
           IMCodec::ImageSharedPtr) {});

    const OIV::BrowseResidencyController::FolderFileListSnapshot fileList{LLUTILS_TEXT("folder-a"),
                                                                          {LLUTILS_TEXT("a"), LLUTILS_TEXT("b"),
                                                                           LLUTILS_TEXT("c"), LLUTILS_TEXT("d"),
                                                                           LLUTILS_TEXT("e"), LLUTILS_TEXT("f")},
                                                                          4};

    manager.CommitNavigation(fileList, 3);
    REQUIRE(WaitUntil(
        [&]
        {
            return residency.getResidencyState(LLUTILS_TEXT("f"), OIV::ImageResidencyCacheItemType::FullSize) ==
                   OIV::ResidencyState::Resident;
        }));

    auto reversedSnapshot         = fileList;
    reversedSnapshot.currentIndex = 3;
    manager.CommitNavigation(reversedSnapshot, 4);
    REQUIRE(WaitUntil(
        [&]
        {
            return residency.getResidencyState(LLUTILS_TEXT("c"), OIV::ImageResidencyCacheItemType::FullSize) ==
                       OIV::ResidencyState::Resident &&
                   residency.getResidencyState(LLUTILS_TEXT("b"), OIV::ImageResidencyCacheItemType::FullSize) ==
                       OIV::ResidencyState::Resident;
        }));

    const int callsBeforeReload = processorPtr->GetCallCount();
    manager.ReloadCurrent(reversedSnapshot);
    REQUIRE(WaitUntil([&] { return processorPtr->GetCallCount() > callsBeforeReload; }));
    REQUIRE(WaitUntil([&] { return currentReadyCount.load() > 0; }));
}

TEST_CASE("BrowseResidencyController reports current image load failures", "[Residency][BrowsePolicy]")
{
    auto processor                       = std::make_unique<FakeResidencyProcessor>(CreateTestImage());
    FakeResidencyProcessor* processorPtr = processor.get();
    OIV::ImageResidencyCache residency(std::move(processor), 1);

    processorPtr->SetShouldSucceed(false);

    std::mutex callbackMutex;
    std::condition_variable callbackCv;
    std::vector<std::pair<LLUtils::native_string_type, IMCodec::ImageSharedPtr>> currentReadyResults;

    OIV::BrowseResidencyController manager(
        residency,
        [&](const LLUtils::native_string_type& fileName, IMCodec::ImageSharedPtr image)
        {
            std::lock_guard lock(callbackMutex);
            currentReadyResults.emplace_back(fileName, image);
            callbackCv.notify_all();
        },
        [](const OIV::BrowseResidencyController::FolderFileListSnapshot&, const LLUtils::native_string_type&,
           IMCodec::ImageSharedPtr) {});

    const OIV::BrowseResidencyController::FolderFileListSnapshot fileList{LLUTILS_TEXT("folder-a"),
                                                                          {LLUTILS_TEXT("failed-image")},
                                                                          0};

    manager.ReloadCurrent(fileList);

    std::unique_lock callbackLock(callbackMutex);
    REQUIRE(callbackCv.wait_for(callbackLock, std::chrono::milliseconds(500),
                                [&] { return currentReadyResults.empty() == false; }));
    REQUIRE(currentReadyResults.front().first == LLUTILS_TEXT("failed-image"));
    REQUIRE(currentReadyResults.front().second == nullptr);
}

TEST_CASE("BrowseResidencyController ties residency eviction to working folder", "[Residency][BrowsePolicy]")
{
    auto processor = std::make_unique<FakeResidencyProcessor>(CreateTestImage());
    OIV::ImageResidencyCache residency(std::move(processor), 1);

    OIV::BrowseResidencyController manager(
        residency, [](const LLUtils::native_string_type&, IMCodec::ImageSharedPtr) {},
        [](const OIV::BrowseResidencyController::FolderFileListSnapshot&, const LLUtils::native_string_type&,
           IMCodec::ImageSharedPtr) {});

    const OIV::BrowseResidencyController::FolderFileListSnapshot fileListA{
        LLUTILS_TEXT("folder-a"),
        {LLUTILS_TEXT("folder-a\\a"), LLUTILS_TEXT("folder-a\\b"), LLUTILS_TEXT("folder-a\\c"),
         LLUTILS_TEXT("folder-a\\d")},
        1};

    manager.RefreshCommittedCurrent(fileListA);
    REQUIRE(WaitUntil(
        [&]
        {
            return residency.getResidencyState(LLUTILS_TEXT("folder-a\\c"),
                                               OIV::ImageResidencyCacheItemType::FullSize) ==
                       OIV::ResidencyState::Resident &&
                   residency.getResidencyState(LLUTILS_TEXT("folder-a\\d"),
                                               OIV::ImageResidencyCacheItemType::FullSize) ==
                       OIV::ResidencyState::Resident;
        }));

    manager.InvalidateCurrent();
    REQUIRE(residency.getResidencyState(LLUTILS_TEXT("folder-a\\c"), OIV::ImageResidencyCacheItemType::FullSize) ==
            OIV::ResidencyState::Resident);

    const OIV::BrowseResidencyController::FolderFileListSnapshot fileListB{LLUTILS_TEXT("folder-b"),
                                                                           {LLUTILS_TEXT("folder-b\\a"),
                                                                            LLUTILS_TEXT("folder-b\\b")},
                                                                           0};
    manager.RefreshCommittedCurrent(fileListB);
    REQUIRE(WaitUntil(
        [&]
        {
            return residency.getResidencyState(LLUTILS_TEXT("folder-a\\c"),
                                               OIV::ImageResidencyCacheItemType::FullSize) ==
                       OIV::ResidencyState::NotResident &&
                   residency.getResidencyState(LLUTILS_TEXT("folder-a\\d"),
                                               OIV::ImageResidencyCacheItemType::FullSize) ==
                       OIV::ResidencyState::NotResident;
        }));
}

TEST_CASE("BrowseResidencyController ignores stale folder-load completions", "[Residency][BrowsePolicy]")
{
    auto processor                               = std::make_unique<FolderSwitchResidencyProcessor>(CreateTestImage());
    FolderSwitchResidencyProcessor* processorPtr = processor.get();
    OIV::ImageResidencyCache residency(std::move(processor), 2);

    std::mutex callbackMutex;
    std::condition_variable callbackCv;
    std::vector<LLUtils::native_string_type> callbackFolders;

    OIV::BrowseResidencyController manager(
        residency, [](const LLUtils::native_string_type&, IMCodec::ImageSharedPtr) {},
        [&](const OIV::BrowseResidencyController::FolderFileListSnapshot& snapshot, const LLUtils::native_string_type&,
            IMCodec::ImageSharedPtr)
        {
            std::lock_guard lock(callbackMutex);
            callbackFolders.push_back(snapshot.folderPath);
            callbackCv.notify_all();
        });

    const OIV::BrowseResidencyController::FolderFileListSnapshot folderA{
        LLUTILS_TEXT("folder-a"),
        {LLUTILS_TEXT("folder-a\\a")},
        OIV::BrowseResidencyController::FolderFileListSnapshot::IndexStart};
    const OIV::BrowseResidencyController::FolderFileListSnapshot folderB{
        LLUTILS_TEXT("folder-b"),
        {LLUTILS_TEXT("folder-b\\a")},
        OIV::BrowseResidencyController::FolderFileListSnapshot::IndexStart};

    manager.RequestFolderLoadResidency(folderA);
    processorPtr->WaitUntilFolderAStarted();

    manager.RequestFolderLoadResidency(folderB);
    {
        std::unique_lock callbackLock(callbackMutex);
        REQUIRE(callbackCv.wait_for(callbackLock, std::chrono::milliseconds(500),
                                    [&]
                                    {
                                        return std::find(callbackFolders.begin(), callbackFolders.end(),
                                                         LLUTILS_TEXT("folder-b")) != callbackFolders.end();
                                    }));
    }

    processorPtr->ReleaseFolderA();
    REQUIRE_FALSE(WaitUntil(
        [&]
        {
            std::lock_guard lock(callbackMutex);
            return std::find(callbackFolders.begin(), callbackFolders.end(), LLUTILS_TEXT("folder-a")) !=
                   callbackFolders.end();
        },
        std::chrono::milliseconds(100)));
    REQUIRE(processorPtr->GetCallCount() >= 2);
}

TEST_CASE("BrowseResidencyController reports folder load failure after all candidates fail",
          "[Residency][BrowsePolicy]")
{
    auto processor = std::make_unique<SelectiveResidencyProcessor>(std::vector<LLUtils::native_string_type>{});
    SelectiveResidencyProcessor* processorPtr = processor.get();
    OIV::ImageResidencyCache residency(std::move(processor), 1);

    std::mutex callbackMutex;
    std::condition_variable callbackCv;
    std::vector<std::pair<LLUtils::native_string_type, IMCodec::ImageSharedPtr>> folderReadyResults;

    OIV::BrowseResidencyController manager(
        residency, [](const LLUtils::native_string_type&, IMCodec::ImageSharedPtr) {},
        [&](const OIV::BrowseResidencyController::FolderFileListSnapshot&, const LLUtils::native_string_type& fileName,
            IMCodec::ImageSharedPtr image)
        {
            std::lock_guard lock(callbackMutex);
            folderReadyResults.emplace_back(fileName, image);
            callbackCv.notify_all();
        });

    const OIV::BrowseResidencyController::FolderFileListSnapshot folder{
        LLUTILS_TEXT("folder-a"),
        {LLUTILS_TEXT("folder-a\\a"), LLUTILS_TEXT("folder-a\\b")},
        OIV::BrowseResidencyController::FolderFileListSnapshot::IndexStart};

    manager.RequestFolderLoadResidency(folder);

    std::unique_lock callbackLock(callbackMutex);
    REQUIRE(callbackCv.wait_for(callbackLock, std::chrono::milliseconds(500),
                                [&] { return folderReadyResults.empty() == false; }));
    REQUIRE(folderReadyResults.size() == 1);
    REQUIRE(folderReadyResults.front().first == LLUTILS_TEXT("folder-a\\a"));
    REQUIRE(folderReadyResults.front().second == nullptr);
    REQUIRE(processorPtr->GetCallCount() == 2);
}

TEST_CASE("BrowseResidencyController keeps scanning folder failures until a candidate loads",
          "[Residency][BrowsePolicy]")
{
    auto processor = std::make_unique<SelectiveResidencyProcessor>(
        std::vector<LLUtils::native_string_type>{LLUTILS_TEXT("folder-a\\b")});
    SelectiveResidencyProcessor* processorPtr = processor.get();
    OIV::ImageResidencyCache residency(std::move(processor), 1);

    std::mutex callbackMutex;
    std::condition_variable callbackCv;
    std::vector<std::pair<LLUtils::native_string_type, IMCodec::ImageSharedPtr>> folderReadyResults;

    OIV::BrowseResidencyController manager(
        residency, [](const LLUtils::native_string_type&, IMCodec::ImageSharedPtr) {},
        [&](const OIV::BrowseResidencyController::FolderFileListSnapshot&, const LLUtils::native_string_type& fileName,
            IMCodec::ImageSharedPtr image)
        {
            std::lock_guard lock(callbackMutex);
            folderReadyResults.emplace_back(fileName, image);
            callbackCv.notify_all();
        });

    const OIV::BrowseResidencyController::FolderFileListSnapshot folder{
        LLUTILS_TEXT("folder-a"),
        {LLUTILS_TEXT("folder-a\\a"), LLUTILS_TEXT("folder-a\\b")},
        OIV::BrowseResidencyController::FolderFileListSnapshot::IndexStart};

    manager.RequestFolderLoadResidency(folder);

    std::unique_lock callbackLock(callbackMutex);
    REQUIRE(callbackCv.wait_for(callbackLock, std::chrono::milliseconds(500),
                                [&] { return folderReadyResults.empty() == false; }));
    REQUIRE(folderReadyResults.size() == 1);
    REQUIRE(folderReadyResults.front().first == LLUTILS_TEXT("folder-a\\b"));
    REQUIRE(folderReadyResults.front().second != nullptr);
    REQUIRE(processorPtr->GetCallCount() == 2);
}

TEST_CASE("Shared decode retains its operation while coroutine callbacks restore each request",
          "[Residency][operation]")
{
    auto processor = std::make_unique<FakeResidencyProcessor>(CreateTestImage(), true);
    auto* observed = processor.get();
    OIV::ImageResidencyCache residency(std::move(processor), 1);
    OIV::BrowseResidencyController controller(residency, {}, {});
    const auto first = LLUtils::OperationId::Create(), second = LLUtils::OperationId::Create();
    std::mutex mutex;
    std::latch ready(2);
    std::vector<LLUtils::OperationId> completed;
    const auto callback = [&](auto, auto, const auto&, auto)
    {
        const std::lock_guard lock(mutex);
        completed.push_back(LLUtils::OperationScope::Current());
        ready.count_down();
    };
    {
        const LLUtils::OperationScope operation(first);
        controller.RequestCandidateResidency(LLUTILS_TEXT("shared"), 0, 1, callback);
    }
    observed->WaitUntilStarted();
    {
        const LLUtils::OperationScope operation(second);
        controller.RequestCandidateResidency(LLUTILS_TEXT("shared"), 1, 2, callback);
    }
    CHECK(observed->GetOperationId() == first);
    CHECK(LLUtils::OperationScope::Current().value == 0);
    observed->Release();
    ready.wait();
    const std::lock_guard lock(mutex);
    REQUIRE(completed.size() == 2);
    CHECK(completed[0] == first);
    CHECK(completed[1] == second);
    CHECK(observed->GetCallCount() == 1);
}

TEST_CASE("Coroutine tasks become ready after local destruction finishes", "[task][lifetime]")
{
    Task<int> pending = Task<int>::CreatePending();
    std::latch entered(1), release(1);
    auto completion = [](Task<int> source, std::latch& entered, std::latch& release) -> Task<int>
    {
        struct Guard
        {
            std::latch& entered;
            std::latch& release;
            ~Guard()
            {
                entered.count_down();
                release.wait();
            }
        } guard{entered, release};
        co_return co_await source;
    }(pending, entered, release);

    std::jthread producer([&] { pending.SetValue(42); });
    entered.wait();
    CHECK_FALSE(completion.await_ready());
    release.count_down();
    producer.join();
    CHECK(completion.get() == 42);
}
