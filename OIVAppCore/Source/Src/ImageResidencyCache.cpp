#include <LLUtils/Logging/Logger.h>
#include <LLUtils/StringUtility.h>
#include <OIVAppCore/ImageResidencyCache.h>
#include <Version.h>
#include <ImageProcessing/FileImage.h>
#include <ImageProcessing/Resampler.h>
#include <ImageUtil/ImageUtil.h>
#include <OIVShared/AtomicFile.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <fstream>
#include <memory>
#include <span>
#include <string_view>
#include <xxh3.h>

namespace
{
    constexpr uint32_t DefaultThumbnailMaxWidth           = 128;
    constexpr uint32_t ThumbnailHeightRatio               = 3;
    constexpr uint32_t ThumbnailWidthRatio                = 4;
    constexpr std::string_view ThumbnailCacheMetadataName = "metadata.txt";
    constexpr std::string_view ThumbnailCacheVersion      = "OIV-THUMBNAILS-1-WEBP-Q90";

    IMCodec::ImageSharedPtr SelectThumbnailImage(IMCodec::ImageSharedPtr image, uint32_t maxWidth)
    {
        if (!image || image->GetNumSubImages() == 0)
            return image;

        const auto suitable = [maxWidth](const IMCodec::ImageSharedPtr& candidate)
        {
            return candidate && candidate->GetWidth() >= maxWidth &&
                   candidate->GetHeight() >= maxWidth * ThumbnailHeightRatio / ThumbnailWidthRatio;
        };
        auto selected = image->GetSubImage(0);
        if (suitable(selected))
            return selected;

        const auto area = [](const IMCodec::ImageSharedPtr& candidate)
        { return candidate ? uint64_t(candidate->GetWidth()) * candidate->GetHeight() : uint64_t{}; };
        auto largest = selected;
        for (uint32_t index = 1; index < image->GetNumSubImages(); ++index)
        {
            auto candidate = image->GetSubImage(static_cast<uint16_t>(index));
            if (suitable(candidate))
                return candidate;
            if (area(candidate) > area(largest))
                largest = std::move(candidate);
        }
        return largest;
    }

    IMCodec::ImageSharedPtr MakeThumbnail(IMCodec::ImageSharedPtr image, uint32_t maxWidth = DefaultThumbnailMaxWidth)
    {
        if (!image)
            return {};
        // Multi-image formats often store a tiny first preview before larger icon sizes or animation frames.
        image = SelectThumbnailImage(std::move(image), maxWidth);
        if (!image)
            return {};
        image = IMUtil::ImageUtil::EncodeLinearImageForDisplay(IMUtil::ImageUtil::ApplyTransferFunction(image));
        const bool floatRgb = image->GetTexelFormat() == IMCodec::TexelFormat::F_R32_G32_B32;
        image               = IMUtil::ImageUtil::ConvertImageWithNormalization(
            image, floatRgb ? IMCodec::TexelFormat::I_R8_G8_B8_A8 : IMCodec::TexelFormat::I_B8_G8_R8_A8, false);
        if (image && floatRgb)
            image = IMUtil::ImageUtil::Convert(image, IMCodec::TexelFormat::I_B8_G8_R8_A8);
        if (!image)
            return {};
        const double scale = std::min(
            {1.0, double(maxWidth) / image->GetWidth(),
             double(maxWidth * ThumbnailHeightRatio / ThumbnailWidthRatio) / image->GetHeight()});
        const LLUtils::PointI32 size{std::max(1, int32_t(std::lround(image->GetWidth() * scale))),
                                     std::max(1, int32_t(std::lround(image->GetHeight() * scale)))};
        if (size.x == int32_t(image->GetWidth()) && size.y == int32_t(image->GetHeight()))
            return image;
        thread_local OIV::Resampler resampler;
        return resampler.Resample(std::move(image), size);
    }

    LLUtils::LogCategory ResidencyLog()
    {
        static const auto category = LLUtils::Logger::RegisterCategory("ImageResidency");
        return category;
    }

    // Disk thumbnails are keyed by exact encoded bytes. Keep the full-file hash so edits cannot reuse stale cache
    // entries, but stream through a fixed buffer instead of retaining a second copy of a potentially large image.
    std::optional<uint64_t> HashFileContents(const std::filesystem::path& filePath)
    {
        std::ifstream file(filePath, std::ios::binary);
        if (!file)
            return {};

        std::unique_ptr<XXH3_state_t, decltype(&XXH3_freeState)> state(XXH3_createState(), &XXH3_freeState);
        if (!state || XXH3_64bits_reset(state.get()) != XXH_OK)
            return {};

        std::array<char, 64 * 1024> buffer{};
        uint64_t bytesRead = 0;
        while (file)
        {
            file.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
            const auto count = file.gcount();
            if (count > 0)
            {
                if (XXH3_64bits_update(state.get(), buffer.data(), static_cast<size_t>(count)) != XXH_OK)
                    return {};
                bytesRead += static_cast<uint64_t>(count);
            }
        }
        if (!file.eof() || bytesRead == 0)
            return {};
        return XXH3_64bits_digest(state.get());
    }

    std::string HashName(uint64_t hash)
    {
        std::array<char, 16> digits{};
        const auto [end, error] = std::to_chars(digits.data(), digits.data() + digits.size(), hash, 16);
        std::string result(16 - static_cast<size_t>(end - digits.data()), '0');
        if (error == std::errc{})
            result.append(digits.data(), end);
        return result;
    }

    LLUtils::native_string_type NormalizePathForPrefixCheck(const std::filesystem::path& path)
    {
        auto normalized = path.lexically_normal().native();
        if (!normalized.empty() && normalized.back() != std::filesystem::path::preferred_separator)
            normalized.push_back(std::filesystem::path::preferred_separator);
#ifdef _WIN32
        return LLUtils::StringUtility::ToLower(normalized);
#else
        return normalized;
#endif
    }
}  // namespace

namespace OIV
{

    ImageResidencyCacheProcessor::ImageResidencyCacheProcessor(std::filesystem::path thumbnailCacheDirectory)
        : fThumbnailCacheDirectory(std::move(thumbnailCacheDirectory))
    {
        if (!fThumbnailCacheDirectory.empty())
            fThumbnailCacheDirectoryPrefix = NormalizePathForPrefixCheck(fThumbnailCacheDirectory);
    }

    bool ImageResidencyCacheProcessor::PrepareThumbnailCache(uint32_t width, uint32_t height)
    {
        // The common path only checks the loaded cache dimensions. Keep concurrent thumbnail
        // requests on shared locks; serialize only the rare metadata validation/invalidation path.
        {
            std::shared_lock lock(fThumbnailCacheMetadataMutex);
            if (fThumbnailCacheMetadataWidth == width && fThumbnailCacheMetadataHeight == height)
                return true;
        }
        // A writer lock protects dimension changes because invalidation deletes entries and replaces metadata.
        std::unique_lock lock(fThumbnailCacheMetadataMutex);
        if (fThumbnailCacheMetadataWidth == width && fThumbnailCacheMetadataHeight == height)
            return true;
        try
        {
            std::filesystem::create_directories(fThumbnailCacheDirectory);
            const auto metadataPath = fThumbnailCacheDirectory / ThumbnailCacheMetadataName;
            std::string version;
            std::string viewerVersion;
            uint32_t storedWidth{}, storedHeight{};
            {
                std::ifstream metadata(metadataPath);
                if (metadata >> version >> viewerVersion >> storedWidth >> storedHeight &&
                    version == ThumbnailCacheVersion &&
                    viewerVersion == OIV::FormatReleaseVersion(OIV::CurrentVersion) && storedWidth == width &&
                    storedHeight == height)
                {
                    fThumbnailCacheMetadataWidth  = width;
                    fThumbnailCacheMetadataHeight = height;
                    return true;
                }
            }
            std::error_code error;
            for (std::filesystem::directory_iterator it(fThumbnailCacheDirectory, error), end; !error && it != end;
                 it.increment(error))
                if (it->path().extension() == ".png" || it->path().extension() == ".webp")
                    std::filesystem::remove(it->path(), error);
            if (error)
                return false;
            {
                std::unique_lock cacheLock(fThumbnailCacheImagesMutex);
                fCachedThumbnailPaths.clear();
            }
            const std::string contents = std::string(ThumbnailCacheVersion) + " " +
                                         OIV::FormatReleaseVersion(OIV::CurrentVersion) + " " + std::to_string(width) +
                                         " " + std::to_string(height) + "\n";
            WriteFileAtomically(metadataPath, std::as_bytes(std::span(contents.data(), contents.size())));
            fThumbnailCacheMetadataWidth  = width;
            fThumbnailCacheMetadataHeight = height;
            return true;
        }
        catch (...)
        {
            return false;
        }
    }

    std::optional<std::filesystem::path> ImageResidencyCacheProcessor::GetCachedThumbnailPath(
        const LLUtils::native_string_type& sourcePath) const
    {
        if (!fThumbnailDiskCacheEnabled.load(std::memory_order_relaxed) || fThumbnailCacheDirectory.empty())
            return {};

        std::shared_lock lock(fThumbnailCacheImagesMutex);
        const auto found = fCachedThumbnailPaths.find(sourcePath);
        if (found == fCachedThumbnailPaths.end())
            return {};
        std::error_code error;
        return std::filesystem::is_regular_file(found->second, error) && !error ? std::optional{found->second}
                                                                                : std::nullopt;
    }

    void ImageResidencyCacheProcessor::ForgetCachedThumbnailPath(const LLUtils::native_string_type& sourcePath,
                                                                 bool invalidatePending)
    {
        const std::unique_lock lock(fThumbnailCacheImagesMutex);
        if (invalidatePending)
            fThumbnailCachePathEpoch.fetch_add(1, std::memory_order_relaxed);
        fCachedThumbnailPaths.erase(sourcePath);
    }

    void ImageResidencyCacheProcessor::RememberCachedThumbnailPath(const LLUtils::native_string_type& sourcePath,
                                                                   const std::filesystem::path& cachePath,
                                                                   std::uint64_t pathEpoch)
    {
        const std::unique_lock lock(fThumbnailCacheImagesMutex);
        if (fThumbnailCachePathEpoch.load(std::memory_order_relaxed) != pathEpoch)
            return;
        fCachedThumbnailPaths.insert_or_assign(sourcePath, cachePath);
    }

    bool ImageResidencyCacheProcessor::ProcessResidencyRequest(const ImageResidencyCacheKey& key,
                                                               ImageResidencyCacheValue& outValue)
    {
        IMCodec::ItemMetaDataSharedPtr metadata;
        const bool thumbnail = std::get<1>(key) == ImageResidencyCacheItemType::Thumbnail;
        const auto traverse  = IMCodec::PluginTraverseMode::AnyFileType | IMCodec::PluginTraverseMode::AnyPlugin;
        if (thumbnail)
        {
            return ProcessThumbnailRequest(std::get<0>(key), {}, outValue);
        }
        else
            outValue = DecodeFileImage(fImageLoader, std::get<0>(key), metadata, traverse);
        return outValue != nullptr;
    }

    bool ImageResidencyCacheProcessor::ProcessThumbnailRequest(const LLUtils::native_string_type& filePath,
                                                               ImageResidencyCacheValue sourceImage,
                                                               ImageResidencyCacheValue& outValue,
                                                               std::optional<std::filesystem::path>* cachePathOut,
                                                               std::uint64_t* cachePathEpochOut)
    {
        if (!fThumbnailCacheDirectoryPrefix.empty() &&
            NormalizePathForPrefixCheck(std::filesystem::path(filePath)).starts_with(fThumbnailCacheDirectoryPrefix))
        {
            // Cache files are already thumbnails. Decode them directly so opening the cache folder never recurses.
            IMCodec::ItemMetaDataSharedPtr metadata;
            constexpr auto preview = IMCodec::ImageLoadFlags::Preview | IMCodec::ImageLoadFlags::LoadOnlyFirstImage;
            outValue               = DecodeFileImage(fImageLoader, filePath, metadata,
                                                     IMCodec::PluginTraverseMode::AnyFileType |
                                                         IMCodec::PluginTraverseMode::AnyPlugin,
                                                     preview);
            return outValue != nullptr;
        }

        ForgetCachedThumbnailPath(filePath, false);
        const auto cachePathEpoch = fThumbnailCachePathEpoch.load(std::memory_order_relaxed);
        if (cachePathEpochOut)
            *cachePathEpochOut = cachePathEpoch;
        // Resolve the content-addressed cache key before generation so requests for duplicate content share one result.
        std::optional<std::filesystem::path> cachePath;
        std::optional<uint64_t> contentHash;
        std::shared_ptr<std::promise<ImageResidencyCacheValue>> generationPromise;
        std::shared_future<ImageResidencyCacheValue> generationFuture;
        const uint32_t maxWidth  = fThumbnailMaxWidth.load(std::memory_order_relaxed);
        const uint32_t maxHeight = maxWidth * ThumbnailHeightRatio / ThumbnailWidthRatio;
        if (fThumbnailDiskCacheEnabled.load(std::memory_order_relaxed) && !fThumbnailCacheDirectory.empty())
        {
            try
            {
                if (PrepareThumbnailCache(maxWidth, maxHeight))
                    contentHash = HashFileContents(std::filesystem::path(filePath));
                if (contentHash)
                {
                    cachePath      = fThumbnailCacheDirectory / (HashName(*contentHash) + ".webp");
                    const auto key = std::pair{*contentHash, maxWidth};
                    std::unique_lock cacheLock(fThumbnailCacheImagesMutex);
                    const auto cached = fThumbnailCacheImages.find(key);
                    if (cached != fThumbnailCacheImages.end())
                        outValue = cached->second.lock();
                    if (outValue)
                    {
                        cacheLock.unlock();
                        if (cachePathOut)
                            *cachePathOut = *cachePath;
                        return true;
                    }

                    const auto inFlight = fThumbnailGenerations.find(key);
                    if (inFlight != fThumbnailGenerations.end())
                        generationFuture = inFlight->second;
                    else
                    {
                        generationPromise = std::make_shared<std::promise<ImageResidencyCacheValue>>();
                        generationFuture  = generationPromise->get_future().share();
                        fThumbnailGenerations.emplace(key, generationFuture);
                    }
                }
            }
            catch (...)
            { /* Persistent caching is optional and cannot fail image residency. */
            }
        }

        // Only the first request for a content/size pair checks disk and creates the thumbnail. Waiters share the
        // completed image without holding the cache lock while decoding or waiting.
        if (generationFuture.valid() && !generationPromise)
        {
            outValue = generationFuture.get();
            if (outValue && cachePath && cachePathOut)
                *cachePathOut = *cachePath;
            return outValue != nullptr;
        }

        bool loadedFromDisk = false;
        try
        {
            if (cachePath)
            {
                try
                {
                    if (fImageLoader.Decode(
                            cachePath->native(),
                            IMCodec::ImageLoadFlags::Preview | IMCodec::ImageLoadFlags::LoadOnlyFirstImage, {},
                            IMCodec::PluginTraverseMode::AnyFileType | IMCodec::PluginTraverseMode::AnyPlugin,
                            outValue) != IMCodec::ImageResult::Success)
                        outValue.reset();
                }
                catch (...)
                {
                    outValue.reset();
                }
                if (outValue)
                {
                    if (outValue->GetWidth() <= maxWidth && outValue->GetHeight() <= maxHeight)
                        outValue = IMUtil::ImageUtil::ConvertImageWithNormalization(outValue,
                                                                                    IMCodec::TexelFormat::I_B8_G8_R8_A8,
                                                                                    false);
                    else
                        outValue = MakeThumbnail(std::move(outValue), maxWidth);
                    loadedFromDisk = outValue != nullptr;
                }
            }

            if (!outValue)
            {
                IMCodec::ItemMetaDataSharedPtr metadata;
                if (sourceImage)
                    outValue = MakeThumbnail(std::move(sourceImage), maxWidth);
                else
                {
                    constexpr auto preview = IMCodec::ImageLoadFlags::Preview |
                                             IMCodec::ImageLoadFlags::LoadOnlyFirstImage;
                    outValue               = MakeThumbnail(DecodeFileImage(fImageLoader, filePath, metadata,
                                                                           IMCodec::PluginTraverseMode::AnyFileType |
                                                                               IMCodec::PluginTraverseMode::AnyPlugin,
                                                                           preview),
                                                           maxWidth);
                    if (!outValue)
                        outValue = MakeThumbnail(DecodeFileImage(fImageLoader, filePath, metadata,
                                                                 IMCodec::PluginTraverseMode::AnyFileType |
                                                                     IMCodec::PluginTraverseMode::AnyPlugin),
                                                 maxWidth);
                }
            }

            if (outValue && contentHash)
            {
                std::unique_lock cacheLock(fThumbnailCacheImagesMutex);
                // TODO(perf): Measure map size, sweep frequency, and lock time before adding threshold state here.
                if (fThumbnailCacheImages.size() >= 4096)
                    std::erase_if(fThumbnailCacheImages, [](const auto& entry) { return entry.second.expired(); });
                if (fThumbnailCacheImages.size() >= 8192)
                    fThumbnailCacheImages.clear();
                fThumbnailCacheImages.insert_or_assign({*contentHash, maxWidth}, outValue);
            }

            if (generationPromise && outValue)
            {
                generationPromise->set_value(outValue);
                {
                    std::unique_lock cacheLock(fThumbnailCacheImagesMutex);
                    fThumbnailGenerations.erase({*contentHash, maxWidth});
                }
                generationPromise.reset();
            }

            if (outValue && !loadedFromDisk && cachePath &&
                fThumbnailDiskCacheEnabled.load(std::memory_order_relaxed) &&
                maxWidth == fThumbnailMaxWidth.load(std::memory_order_relaxed))
            {
                try
                {
                    LLUtils::Buffer encoded;
                    // TODO(perf): Keep parameters local unless end-to-end concurrent encoding shows setup is material.
                    IMCodec::Parameters parameters;
                    parameters.SetCustom(LLUTILS_TEXT("quality"), 90.0);
                    if (fImageLoader.Encode(outValue, LLUTILS_TEXT("webp"), parameters, encoded) ==
                        IMCodec::ImageResult::Success)
                    {
                        std::shared_lock metadataLock(fThumbnailCacheMetadataMutex);
                        if (fThumbnailCacheMetadataWidth == maxWidth && fThumbnailCacheMetadataHeight == maxHeight &&
                            maxWidth == fThumbnailMaxWidth.load(std::memory_order_relaxed))
                            WriteFileAtomically(*cachePath, {encoded.data(), encoded.size()});
                    }
                }
                catch (...)
                { /* A failed cache write only means the thumbnail will be regenerated next time. */
                }
            }
        }
        catch (...)
        {
            outValue.reset();
        }

        if (generationPromise)
        {
            generationPromise->set_value(outValue);
            {
                std::unique_lock cacheLock(fThumbnailCacheImagesMutex);
                fThumbnailGenerations.erase({*contentHash, maxWidth});
            }
        }
        if (outValue && cachePath && cachePathOut)
            *cachePathOut = *cachePath;
        return outValue != nullptr;
    }

    void ImageResidencyCacheProcessor::SetThumbnailDiskCacheEnabled(bool enabled)
    {
        fThumbnailDiskCacheEnabled = enabled;
    }

    void ImageResidencyCacheProcessor::SetThumbnailMaxWidth(uint32_t width)
    {
        fThumbnailMaxWidth = std::clamp(width, uint32_t{32}, uint32_t{512});
    }

    ImageResidencyCache::ImageResidencyCache() : ImageResidencyCache(std::make_unique<ImageResidencyCacheProcessor>())
    {
    }

    ImageResidencyCache::ImageResidencyCache(std::filesystem::path thumbnailCacheDirectory, size_t threadCount)
        : ImageResidencyCache(std::make_unique<ImageResidencyCacheProcessor>(std::move(thumbnailCacheDirectory)),
                              threadCount)
    {
    }

    ImageResidencyCache::ImageResidencyCache(std::unique_ptr<RequestProcessorType> processor, size_t threadCount)
        : fResidencyProcessor(processor != nullptr ? std::move(processor)
                                                   : std::make_unique<ImageResidencyCacheProcessor>()),
          fResidentCache(fResidencyProcessor.get()),
          fTaskExecutor(GetWorkerCount(threadCount),
                        [this](const ImageResidencyCacheTaskRequest& request) { return ProcessTask(request); })
    {
        fDefaultProcessor = dynamic_cast<ImageResidencyCacheProcessor*>(fResidencyProcessor.get());
    }

    void ImageResidencyCache::SetThumbnailDiskCacheEnabled(bool enabled)
    {
        if (fDefaultProcessor)
            fDefaultProcessor->SetThumbnailDiskCacheEnabled(enabled);
    }

    void ImageResidencyCache::SetThumbnailMaxWidth(uint32_t width)
    {
        if (fDefaultProcessor)
            fDefaultProcessor->SetThumbnailMaxWidth(width);
    }

    size_t ImageResidencyCache::GetWorkerCount(size_t threadCount)
    {
        if (threadCount != 0)
            return threadCount;

        const unsigned int defaultThreadCount = std::thread::hardware_concurrency();
        return defaultThreadCount == 0 ? 1 : defaultThreadCount;
    }

    TicketID ImageResidencyCache::SubmitTask(const ImageResidencyCacheKey& key, std::uint64_t version, int priority)
    {
        auto id = LLUtils::OperationScope::Current();
        if (!id.value)
            id = LLUtils::OperationId::Create();
        TicketID task      = fTaskExecutor.Submit(ImageResidencyCacheTaskRequest{key, version, id}, priority);
        fPendingTasks[key] = PendingTask{task, version, id};
        return task;
    }

    ImageResidencyCacheValue ImageResidencyCache::ProcessTask(const ImageResidencyCacheTaskRequest& request)
    {
        const LLUtils::OperationScope operation(request.operationId);
        LL_LOG(ResidencyLog(), LLUtils::LogLevel::Debug, "Decode request version {}", request.version);
        ImageResidencyCacheValue value{};
        std::optional<std::filesystem::path> thumbnailCachePath;
        std::uint64_t thumbnailCachePathEpoch{};
        bool requestSucceeded            = false;
        const auto& [filePath, itemType] = request.key;
        if (itemType == ImageResidencyCacheItemType::Thumbnail)
        {
            ImageResidencyCacheValue fullImage;
            {
                std::lock_guard lock(fMutex);
                fullImage = fResidentCache.GetResident({filePath, ImageResidencyCacheItemType::FullSize});
            }
            if (fDefaultProcessor)
                requestSucceeded = fDefaultProcessor->ProcessThumbnailRequest(filePath, std::move(fullImage), value,
                                                                              &thumbnailCachePath,
                                                                              &thumbnailCachePathEpoch);
            else
            {
                value            = MakeThumbnail(std::move(fullImage));
                requestSucceeded = value != nullptr;
            }
        }
        if (!requestSucceeded && !(itemType == ImageResidencyCacheItemType::Thumbnail && fDefaultProcessor))
            requestSucceeded = fResidencyProcessor->ProcessResidencyRequest(request.key, value);

        LL_LOG(ResidencyLog(), requestSucceeded ? LLUtils::LogLevel::Debug : LLUtils::LogLevel::Warning,
               "Decode version {} completed: {}", request.version, requestSucceeded);
        const auto state = requestSucceeded ? ResidencyState::Resident : ResidencyState::Failed;
        if (CommitCompletion(request.key, request.version, state, value))
        {
            if (requestSucceeded && thumbnailCachePath && fDefaultProcessor)
                fDefaultProcessor->RememberCachedThumbnailPath(filePath, *thumbnailCachePath, thumbnailCachePathEpoch);
            PublishResidencyChanged(request.key, state,
                                    requestSucceeded && itemType == ImageResidencyCacheItemType::Thumbnail
                                        ? value
                                        : ImageResidencyCacheValue{});
        }

        return requestSucceeded ? value : ImageResidencyCacheValue{};
    }

    // A removed or superseded request may still finish, but it must leave the cache and its listeners alone.
    // Callers publish after the lock has been released and control when their ticket becomes ready.
    bool ImageResidencyCache::CommitCompletion(const ImageResidencyCacheKey& key, std::uint64_t version,
                                               ResidencyState state, const ImageResidencyCacheValue& value)
    {
        std::lock_guard lock(fMutex);
        const auto pending = fPendingTasks.find(key);
        if (pending == fPendingTasks.end() || pending->second.version != version)
            return false;

        if (state == ResidencyState::Resident)
            fResidentCache.SetResident(key, value);
        else if (state == ResidencyState::Failed)
            fResidentCache.SetFailure(key);
        else
            fResidentCache.Clear(key);

        fPendingTasks.erase(pending);
        return true;
    }

    TicketID ImageResidencyCache::requestResidencyAsync(const LLUtils::native_string_type& filePath,
                                                        ImageResidencyCacheItemType itemType, int priority)
    {
        const ImageResidencyCacheKey key{filePath, itemType};

        std::unique_lock lock(fMutex);
        if (fResidentCache.HasResident(key))
            return TicketID::FromValue(fResidentCache.GetResident(key));

        const int adjustedPriority = itemType == ImageResidencyCacheItemType::FullSize ? priority + 5000 : priority;
        auto taskIt                = fPendingTasks.find(key);
        if (taskIt != fPendingTasks.end())
        {
            const auto sharedId = taskIt->second.operationId;
            const auto task     = taskIt->second.task;
            lock.unlock();
            fTaskExecutor.Reprioritize(task, adjustedPriority);
            LL_LOG(ResidencyLog(), LLUtils::LogLevel::Debug, "Request associated with shared decode operation {}",
                   sharedId.value);
            return task;
        }

        if (itemType == ImageResidencyCacheItemType::Thumbnail)
        {
            const ImageResidencyCacheKey fullKey{filePath, ImageResidencyCacheItemType::FullSize};
            if (fResidentCache.GetResidencyState(fullKey) == ResidencyState::Pending)
            {
                const auto fullTask = fPendingTasks.find(fullKey);
                if (fullTask != fPendingTasks.end())
                {
                    auto operationId = LLUtils::OperationScope::Current();
                    if (!operationId.value)
                        operationId = LLUtils::OperationId::Create();
                    const auto version     = ++fNextRequestVersion;
                    TicketID thumbnailTask = TicketID::CreatePending();
                    fResidentCache.SetPending(key);
                    fPendingTasks[key] = PendingTask{thumbnailTask, version, operationId};
                    auto fullTicket    = fullTask->second.task;
                    const LLUtils::OperationScope operation(operationId);
                    if (fullTicket.OnReady(
                            [this, key, version, fullTicket, thumbnailTask, operationId]() mutable
                            {
                                const LLUtils::OperationScope operation(operationId);
                                ImageResidencyCacheValue thumbnail;
                                bool stillRequested = false;
                                {
                                    std::lock_guard lock(fMutex);
                                    const auto pending = fPendingTasks.find(key);
                                    stillRequested     = pending != fPendingTasks.end() &&
                                                         pending->second.version == version;
                                }
                                if (!stillRequested)
                                {
                                    thumbnailTask.SetValue({});
                                    return;
                                }
                                std::optional<std::filesystem::path> thumbnailCachePath;
                                std::uint64_t thumbnailCachePathEpoch{};
                                try
                                {
                                    // Derive from the full decode on its worker to avoid starting a second
                                    // source-image decode. Keep this inline unless profiling shows it delays
                                    // queued full-size work; enqueuing requires bridging two task handles.
                                    if (fDefaultProcessor)
                                        fDefaultProcessor->ProcessThumbnailRequest(std::get<0>(key), fullTicket.get(),
                                                                                   thumbnail, &thumbnailCachePath,
                                                                                   &thumbnailCachePathEpoch);
                                    else
                                        thumbnail = MakeThumbnail(fullTicket.get());
                                }
                                catch (...)
                                {
                                    // The deferred ticket must complete even if thumbnail processing throws.
                                }
                                const auto state = thumbnail ? ResidencyState::Resident : ResidencyState::NotResident;
                                const bool completed = CommitCompletion(key, version, state, thumbnail);
                                thumbnailTask.SetValue(thumbnail);
                                if (completed)
                                {
                                    if (thumbnail && thumbnailCachePath && fDefaultProcessor)
                                        fDefaultProcessor->RememberCachedThumbnailPath(std::get<0>(key),
                                                                                       *thumbnailCachePath,
                                                                                       thumbnailCachePathEpoch);
                                    PublishResidencyChanged(key, state, std::move(thumbnail));
                                }
                            }))
                        return thumbnailTask;

                    fPendingTasks.erase(key);
                    fResidentCache.Clear(key);
                }
            }
        }
        fResidentCache.SetPending(key);
        return SubmitTask(key, ++fNextRequestVersion, adjustedPriority);
    }

    void ImageResidencyCache::cancelPendingResidency(const LLUtils::native_string_type& filePath,
                                                     ImageResidencyCacheItemType itemType)
    {
        ClearResidency({filePath, itemType}, true);
    }

    void ImageResidencyCache::removeResidency(const LLUtils::native_string_type& filePath,
                                              ImageResidencyCacheItemType itemType)
    {
        ClearResidency({filePath, itemType}, false);
        if (itemType == ImageResidencyCacheItemType::Thumbnail && fDefaultProcessor)
            fDefaultProcessor->ForgetCachedThumbnailPath(filePath);
    }

    void ImageResidencyCache::ClearResidency(const ImageResidencyCacheKey& key, bool pendingOnly)
    {
        TicketID task;
        ResidencyState previousState;
        {
            std::lock_guard lock(fMutex);
            const auto pending = fPendingTasks.find(key);
            if (pendingOnly && pending == fPendingTasks.end())
            {
                previousState = ResidencyState::NotResident;
            }
            else
            {
                previousState = pending != fPendingTasks.end() ? ResidencyState::Pending
                                                               : fResidentCache.GetResidencyState(key);
                fResidentCache.Clear(key);
                if (pending != fPendingTasks.end())
                {
                    task = pending->second.task;
                    fPendingTasks.erase(pending);
                }
            }
        }
        if (task.await_ready() == false)
        {
            // Deferred thumbnail tasks are not in the executor and complete when their full-size source does.
            (void) fTaskExecutor.Cancel(task);
        }
        if (previousState != ResidencyState::NotResident)
            PublishResidencyChanged(key, ResidencyState::NotResident);
    }

    void ImageResidencyCache::PublishResidencyChanged(const ImageResidencyCacheKey& key, ResidencyState state,
                                                      ImageResidencyCacheValue value) noexcept
    {
        // Residency and task state are already committed. Observer notifications must not turn a successful request
        // or cancellation into a failed operation if event dispatch or a callback throws.
        try
        {
            fResidencyChangedEvent.Raise(ImageResidencyChanged{key, state, std::move(value)});
        }
        catch (...)
        {
        }
    }

    ResidencyState ImageResidencyCache::getResidencyState(const LLUtils::native_string_type& filePath,
                                                          ImageResidencyCacheItemType itemType) const
    {
        const ImageResidencyCacheKey key{filePath, itemType};

        std::lock_guard lock(fMutex);
        if (fPendingTasks.contains(key))
            return ResidencyState::Pending;

        return fResidentCache.GetResidencyState(key);
    }

    std::optional<std::filesystem::path> ImageResidencyCache::getThumbnailCacheFilePath(
        const LLUtils::native_string_type& sourcePath) const
    {
        return fDefaultProcessor ? fDefaultProcessor->GetCachedThumbnailPath(sourcePath) : std::nullopt;
    }

}  // namespace OIV
