#pragma once

#include <OIVAppCore/ResidentCache.h>
#include <LLUtils/EnumClassBitwise.h>
#include <LLUtils/StringDefs.h>
#include <LLUtils/Logging/OperationContext.h>
#include <LLUtils/Event.h>
#include <IImagePlugin.h>
#include <ImageLoader.h>
#include <cstdint>
#include <atomic>
#include <filesystem>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <thread>
#include <tuple>
#include <OIVAppCore/PriorityTaskExecutor.h>

namespace OIV
{
    struct ImageResidencyCacheTestAccess;

    enum class ImageResidencyCacheItemType
    {
        None       = 0 << 0,
        Icon32x32  = 1 << 0,
        Icon64x64  = 1 << 1,
        Thumbnail  = 2 << 1,
        ScreenSize = 3 << 1,
        FullSize   = 4 << 1
    };

    LLUTILS_DEFINE_ENUM_CLASS_FLAG_OPERATIONS(ImageResidencyCacheItemType)

    struct ImageResidencyCacheParameters
    {
        bool traverseAllFileTypes = false;
    };

    using ImageResidencyCacheKey   = std::tuple<LLUtils::native_string_type, ImageResidencyCacheItemType>;
    using ImageResidencyCacheValue = IMCodec::ImageSharedPtr;
    using ResidentCacheType        = ResidentCache<ImageResidencyCacheKey, ImageResidencyCacheValue>;
    using RequestProcessorType     = ResidentCacheType::IRequestProcessor;

    struct ImageResidencyCacheTaskRequest
    {
        ImageResidencyCacheKey key;
        std::uint64_t version = 0;
        LLUtils::OperationId operationId;
    };

    using TaskExecutorType = PriorityTaskExecutor<ImageResidencyCacheTaskRequest, ImageResidencyCacheValue>;
    using TicketID         = TaskExecutorType::TaskType;

    struct ImageResidencyChanged
    {
        ImageResidencyCacheKey key;
        ResidencyState state;
        ImageResidencyCacheValue value;
    };

    class ImageResidencyCacheProcessor : public RequestProcessorType
    {
      public:

        explicit ImageResidencyCacheProcessor(std::filesystem::path thumbnailCacheDirectory = {});
        bool ProcessResidencyRequest(const ImageResidencyCacheKey& key, ImageResidencyCacheValue& outValue) override;

      private:

        friend class ImageResidencyCache;
        friend struct ImageResidencyCacheTestAccess;
        std::optional<std::filesystem::path> GetCachedThumbnailPath(const LLUtils::native_string_type& sourcePath) const;
        void RememberCachedThumbnailPath(const LLUtils::native_string_type& sourcePath,
                                         const std::filesystem::path& cachePath, std::uint64_t pathEpoch);
        bool ProcessThumbnailRequest(const LLUtils::native_string_type& filePath, ImageResidencyCacheValue sourceImage,
                                     ImageResidencyCacheValue& outValue,
                                     std::optional<std::filesystem::path>* cachePathOut = nullptr,
                                     std::uint64_t* cachePathEpochOut                   = nullptr);
        bool PrepareThumbnailCache(uint32_t width, uint32_t height);
        void ForgetCachedThumbnailPath(const LLUtils::native_string_type& sourcePath, bool invalidatePending = true);
        void SetThumbnailDiskCacheEnabled(bool enabled);
        void SetThumbnailMaxWidth(uint32_t width);

        IMCodec::ImageLoader fImageLoader;
        std::filesystem::path fThumbnailCacheDirectory;
        LLUtils::native_string_type fThumbnailCacheDirectoryPrefix;
        std::atomic_bool fThumbnailDiskCacheEnabled = true;
        std::atomic_uint32_t fThumbnailMaxWidth     = 128;
        mutable std::shared_mutex fThumbnailCacheMetadataMutex;
        mutable std::shared_mutex fThumbnailCacheImagesMutex;
        std::atomic_uint64_t fThumbnailCachePathEpoch{};
        std::map<std::pair<uint64_t, uint32_t>, std::weak_ptr<IMCodec::Image>> fThumbnailCacheImages;
        std::map<std::pair<uint64_t, uint32_t>, std::shared_future<ImageResidencyCacheValue>> fThumbnailGenerations;
        std::map<LLUtils::native_string_type, std::filesystem::path> fCachedThumbnailPaths;
        uint32_t fThumbnailCacheMetadataWidth{}, fThumbnailCacheMetadataHeight{};
    };

    class ImageResidencyCache
    {
      public:

        // Raised after releasing the cache lock, on the thread that changed residency. Thumbnail completions include
        // their small image; full-size notifications carry no extra image reference.
        using ResidencyChangedEvent = LLUtils::Event<void(const ImageResidencyChanged&), true>;

        ImageResidencyCache();
        explicit ImageResidencyCache(std::filesystem::path thumbnailCacheDirectory, size_t threadCount = 0);
        void Stop() { fTaskExecutor.Stop(); }
        explicit ImageResidencyCache(std::unique_ptr<RequestProcessorType> processor, size_t threadCount = 0);
        TicketID requestResidencyAsync(const LLUtils::native_string_type& filePath,
                                       ImageResidencyCacheItemType itemType, int priority = 0);
        void cancelPendingResidency(const LLUtils::native_string_type& filePath, ImageResidencyCacheItemType itemType);
        void removeResidency(const LLUtils::native_string_type& filePath, ImageResidencyCacheItemType itemType);
        ResidencyState getResidencyState(const LLUtils::native_string_type& filePath,
                                         ImageResidencyCacheItemType itemType) const;
        std::optional<std::filesystem::path> getThumbnailCacheFilePath(
            const LLUtils::native_string_type& sourcePath) const;
        ResidencyChangedEvent& GetResidencyChangedEvent() { return fResidencyChangedEvent; }
        void SetThumbnailDiskCacheEnabled(bool enabled);
        void SetThumbnailMaxWidth(uint32_t width);

      private:

        friend struct ImageResidencyCacheTestAccess;

        struct PendingTask
        {
            TicketID task;
            std::uint64_t version = 0;
            LLUtils::OperationId operationId;
        };

        static size_t GetWorkerCount(size_t threadCount);
        TicketID SubmitTask(const ImageResidencyCacheKey& key, std::uint64_t version, int priority);
        ImageResidencyCacheValue ProcessTask(const ImageResidencyCacheTaskRequest& request);
        bool CommitCompletion(const ImageResidencyCacheKey& key, std::uint64_t version, ResidencyState state,
                              const ImageResidencyCacheValue& value);
        void ClearResidency(const ImageResidencyCacheKey& key, bool pendingOnly);
        void PublishResidencyChanged(const ImageResidencyCacheKey& key, ResidencyState state,
                                     ImageResidencyCacheValue value = {}) noexcept;

        std::unique_ptr<RequestProcessorType> fResidencyProcessor;
        ImageResidencyCacheProcessor* fDefaultProcessor = nullptr;
        ResidentCacheType fResidentCache;
        std::map<ImageResidencyCacheKey, PendingTask> fPendingTasks;
        std::uint64_t fNextRequestVersion = 0;
        mutable std::mutex fMutex;
        ResidencyChangedEvent fResidencyChangedEvent;
        TaskExecutorType fTaskExecutor;
    };

}  // namespace OIV
