#pragma once

#include <RendererFactory.h>
#include <OIVAppCore/UserStorage.h>
#include <LLUtils/Utility.h>
#include <LLUtils/Exception.h>
#include <LLUtils/Rect.h>
#include <LLUtils/EnumClassBitwise.h>

#include <LWS/Clipboard.hpp>
#include <LWS/FileDialog.hpp>
#include <LWS/Platform.hpp>
#include <LWS/Timer.hpp>
#include <LWSUI/UIHost.hpp>

#include "MainWindow.h"
#include "UI/ViewerLayout.h"
#include "AutoScroll.h"
#include "ImageDescriptor.h"
#include <OIVAppCore/CommandController.h>
#include <OIVAppCore/ConfigurationLoader.h>
#include <OIVShared/AdaptiveMotion.h>
#include <OIVShared/FileSorter.h>
#include <OIVShared/RecursiveDelayOp.h>

#include <LLUtils/Logging/Logger.h>
#include <RendererCore/Renderer.h>
#include "LabelManager.h"
#include "VirtualStatusBar.h"
#include "MonitorProvider.h"
#include <OIVAppCore/AppSettingsPolicy.h>
#include <OIVAppCore/SequencerPolicy.h>
#include <OIVAppCore/FolderFileList.h>
#include <OIVAppCore/FileReloadPolicy.h>
#include <OIVAppCore/FileAssociationPolicy.h>
#include <OIVAppCore/BrowseSessionController.h>
#include <OIVAppCore/FileRemovalPolicy.h>
#include <OIVAppCore/ImageOpenController.h>
#include <OIVAppCore/ViewerSession.h>
#include <OIVAppCore/SelectionRect.h>
#include <OIVAppCore/SlideshowPolicy.h>
#include <OIVAppCore/ViewerPresentationPolicy.h>
#include <OIVAppCore/ViewCommandPolicy.h>
#include <OIVShared/ViewTransformController.h>

#include "UI/MessageManager.h"
#include "UI/ResizeForm.h"

#include "ViewerShell.h"
#include "ViewerResources.h"
#ifdef LWS_HAS_WAYLAND_BACKEND
    #include "WaylandWindowSizeRequest.h"
#endif
#include <ImageLoader.h>
#include <ImageCodec.h>
#include <OIVAppCore/ViewerCompletion.h>
#include <OIVAppCore/ImageResidencyCache.h>

#include <atomic>
#include <map>
#include <variant>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>
namespace OIV::Win32
{
    class HostedInputAdapter;
}

namespace OIV
{
    class ViewerMouseInput;
    class ImageEncodeSettingsController;
    struct ViewerSettingsReloadTestAccess;
    struct WindowSizeDecision;
#ifdef LWS_HAS_WAYLAND_BACKEND
    struct ViewerInitialFolderIndexTestAccess;
#endif
    enum class ClipboardPasteResult
    {
        NothingUsable,
        Image,
        Text,
        Cancelled
    };
    using ClipboardPasteCompletion = std::function<void(ClipboardPasteResult)>;

    enum class UserMessageGroups
    {
        Default,
        SuccessfulFileLoad,
        FailedFileLoad,
        WindowOnTop
    };

    // Assue Count exists and presenting the total number of values in an enum.
    template <typename T, typename UnderlyingType = typename std::underlying_type_t<T>>
    T GetNextEnumValue(T enumVal)
    {
        //   using UnderlyingType = std::underlying_type_t<T>;
        return static_cast<T>((static_cast<UnderlyingType>(enumVal) + static_cast<UnderlyingType>(1)) %
                              static_cast<UnderlyingType>(T::Count));
    }

    class KeyDoubleTap
    {
        static constexpr int MaxDelayBetweenTaps = 320;
        std::chrono::high_resolution_clock::time_point fLastTap;

      public:

        std::function<void()> callback;
        void SetState(bool down)
        {
            const bool up = !down;
            using namespace std::chrono;

            if (up)
            {
                high_resolution_clock::time_point now = high_resolution_clock::now();
                if (std::chrono::duration_cast<milliseconds>(now - fLastTap).count() < MaxDelayBetweenTaps)
                {
                    // trigger double tap.
                    callback();
                    fLastTap = high_resolution_clock::time_point::min();
                }
                fLastTap = high_resolution_clock::now();
            }
        }
    };

    // Owns the current native presentation, borrowing a longer-lived session and frontend services. Surface
    // destruction invalidates UI callbacks before GPU cleanup and leaves CPU state and session producers intact.
    class Viewer
    {
      public:

        void OnLabelRefreshRequest();
        // The storage session and its immutable directories must outlive the viewer and its workers.
        Viewer(LWS::PlatformContext& platform, ViewerSession& session, const UserDirectories& directories,
               ViewerResources resources, ViewerShell shell);
        ~Viewer();
        void Init(LLUtils::native_string_type filePath, const RendererOptions& rendering,
                  const LWS::WindowConfig& windowConfig);
        void SetDeferSwapChainResize(bool defer) { fDeferSwapChainResize = defer; }
        bool IsImageOpen() const;
        bool LoadFile(LLUtils::native_string_type filePath, IMCodec::PluginTraverseMode loaderFlags);
        bool ExecutePredefinedCommand(std::string command,
                                      CommandInputSource inputSource = CommandInputSource::Command);
        OperationResult CopyVisibleToClipBoard();
        void Stop();
        // Explicit callers can finish post-init before the standalone first-show deferral expires.
        void CompleteInitialization();
        // Borrowed composite for native host parenting, resize, and focus. The viewer retains ownership.
        MainWindow& GetWindow() { return fWindow; }
        bool IsClosing() const { return fIsShuttingDown; }
        void ApplyEditorSetting(const std::string& key, const std::string& value);
        void ReportSettingsError(const std::string& message);
        enum class ViewFit
        {
            Original,
            Fit,
            FitLargerOnly
        };
        // Host presentation requests reuse the normal viewer fit and pan behavior.
        void SetViewFit(ViewFit fit, bool center);
        bool ScrollToPercent(int percent);

      private:  // types

        friend class ViewerMouseInput;
        friend class Win32::HostedInputAdapter;
        friend class ViewerApplication;
        friend struct ViewerSettingsReloadTestAccess;
#ifdef LWS_HAS_WAYLAND_BACKEND
        friend struct ViewerInitialFolderIndexTestAccess;
#endif

#ifdef LWS_HAS_WIN32_BACKEND
        static constexpr LWS::WindowStyle WindowFrameStyles = LWS::WindowStyle::ResizableBorder |
                                                               LWS::WindowStyle::CaptionlessMaximizeButton;
#else
        static constexpr LWS::WindowStyle WindowFrameStyles = LWS::WindowStyle::ResizableBorder;
#endif

        struct CommandRequestIntenal
        {
            std::string commandName;
            std::string args;
        };

      private:  // methods

#pragma region platform event handling
        bool handleKeyInput(const LWS::AnyEvent& eventData);
        bool ExecuteKeyboardBindings(std::vector<std::string> commands, bool repeat);
        bool HasThumbnailUiFocus();
        bool HasImageSidebarUiFocus();
        bool HasThumbnailKeyboardFocus();
        bool HasImageSidebarKeyboardFocus();
        std::intptr_t ClientWindwMessage(const LWS::AnyEvent& eventData);
#ifdef LWS_HAS_WIN32_BACKEND
        bool HandleMouseWheel(const LWS::EventMouseWheel& wheel, bool allowWhenRawInputActive);
#endif
        void SetAppActive(bool active);
        bool GetAppActive() const;

        void CloseApplication(bool closeToTray);
        void CMD_FileAssociations(const CommandManager::CommandRequest&, CommandManager::CommandResult&);
        bool HandleWinMessageEvent(const LWS::AnyEvent& eventData);
        bool HandleFileDragDropEvent(const LWS::EventDragDropFile& eventDragDropFile);
        bool HandleMessages(const LWS::AnyEvent& eventData);
        bool HandleClientWindowMessages(const LWS::AnyEvent& eventData);
        double GetMinimumPixelSize();

#pragma endregion platform event handling
        void InitializeCommands();
        void InitializeShortcuts();
        void CompleteInitializationIfReady();
        std::vector<LWSUI::MenuBarItem> BuildMainMenu();
        void ApplyInterface(bool save);
        void CMD_About(const CommandManager::CommandRequest&, CommandManager::CommandResult&);
        void AddPlatformKeyBindings(const ConfigurationLoader::KeyBindingList& bindings);
        void OnMonitorChanged(const LWS::MonitorDesc& monitor);
        void NotifyTrayViewStateChanged() const;
        void PerformRefresh();
        void UpdateMainRenderImages();
        void PresentPreparedFrame();
        void ResumePresentation();
        static LLUtils::native_string_type DescribeImage(const IMCodec::ImageSharedPtr& pixels);
        void SetUserMessage(const LLUtils::native_string_type& message, GroupID groupID = 0,
                            MessageFlags groupFlags = MessageFlags::Interchangeable);
        bool ExecuteCommandInternal(const CommandRequestIntenal& request);
        bool ExecuteCommand(const CommandManager::CommandRequest& request);
        void PostInitOperations();
#pragma region Commands
        void CMD_Zoom(const CommandManager::CommandRequest&, CommandManager::CommandResult&);
        void CMD_ViewState(const CommandManager::CommandRequest&, CommandManager::CommandResult&);
        void CMD_ToggleKeyBindings(const CommandManager::CommandRequest&, CommandManager::CommandResult&);
        void CMD_ShowSystemInfo(const CommandManager::CommandRequest&, CommandManager::CommandResult&);
        void CMD_OpenFile(const CommandManager::CommandRequest&, CommandManager::CommandResult&);
        void CMD_AxisAlignedTransform(const CommandManager::CommandRequest&, CommandManager::CommandResult&);
        void CMD_ToggleColorCorrection(const CommandManager::CommandRequest&, CommandManager::CommandResult&);
        void CMD_ColorCorrection(const CommandManager::CommandRequest&, CommandManager::CommandResult&);
        void CMD_Pan(const CommandManager::CommandRequest& request, CommandManager::CommandResult& result);
        void CMD_Placement(const CommandManager::CommandRequest& request, CommandManager::CommandResult& result);
        void CMD_CopyToClipboard(const CommandManager::CommandRequest& request, CommandManager::CommandResult& result);
        void CMD_PasteFromClipboard([[maybe_unused]] const CommandManager::CommandRequest& request,
                                    CommandManager::CommandResult& result);
        void CMD_ImageManipulation(const CommandManager::CommandRequest& request,
                                   CommandManager::CommandResult& result);
        void CMD_Navigate(const CommandManager::CommandRequest& request, CommandManager::CommandResult& result);
        void CMD_Shell(const CommandManager::CommandRequest& request, CommandManager::CommandResult& result);
        void CMD_DeleteFile(const CommandManager::CommandRequest& request, CommandManager::CommandResult& result);
        void CMD_SetWindowSize(const CommandManager::CommandRequest& request, CommandManager::CommandResult& result);
        void CMD_SortFiles(const CommandManager::CommandRequest& request, CommandManager::CommandResult& result);
        void CMD_Sequencer(const CommandManager::CommandRequest& request, CommandManager::CommandResult& result);
        void CMD_ResizeForm(const CommandManager::CommandRequest& request, CommandManager::CommandResult& result);

#pragma endregion  // Commands
        void OnSelectionRectChanged(const LLUtils::RectI32&, bool);
        void OnRefresh();
        void OnRefreshTimer();
        void RefreshThumbnailFiles();
        void UpdateThumbnailPanelVisibility();
        void UpdateThumbnailRequests(const ThumbnailControl::Viewport& viewport);
        void QueueBackgroundThumbnailBatch();
        void UpdateThumbnailZoomRange();
        void UpdateThumbnailResidencyIndicators();
        void OnThumbnailResidencyChanged(const ImageResidencyChanged& change);
        LWS::BitmapSharedPtr GetThumbnailBitmap(const ImageResidencyCacheValue& image);
        void OpenThumbnailPopout();
        enum class ThumbnailHideReason { Minimize, Tray };
        void HideThumbnailPopoutForMainWindow(ThumbnailHideReason reason);
        bool MinimizeWithThumbnailPopout();
        void ShowThumbnailPopout();
        void RestoreThumbnailPopout();
        void UpdateThumbnailPopoutSnapping();
        void QueueWindowLayoutSave();
        void UpdateMainWindowLayout();
        void SaveWindowLayout();
        void ResetWindowLayout();
        void RestoreThumbnailPopoutIfReady();
        void RestoreThumbnailPopoutAttachment();
        void UpdateSequencerInterval();
        void OnPreserveSelectionRect();
        LWS::Handle GetWindowHandle() const;
        void UpdateTitle();
        // bool JumpTo(FileIndexType fileIndex);
        bool JumpFiles(FolderFileList::index_type step);
        void ToggleFullScreen(bool multiFullScreen);
        void ToggleBorders();
        void SetSlideShowEnabled(bool enabled);
        bool GetSlideShowEnabled() const { return fSession.fSlideshowPolicy.IsEnabled(); }
        void SetFilterLevel(OIV::FilterType filterType);
        OIV::FilterType GetFilterType() const;
        void ToggleGrid();
        void UpdateRenderViewParams();
        void Pan(const LLUtils::PointF64& panAmount);
        // One wheel step is one logical detent. Fractional steps are supported.
        void Zoom(double wheelSteps, int zoomX = -1, int zoomY = -1);
        void ZoomInternal(double steps, int zoomX, int zoomY, AdaptiveMotion* motion = nullptr);
        void FitToClientAreaAndCenter();
        LLUtils::PointF64 GetImageSize(ImageSizeType type);
        void SetImageSpaceSelection(const LLUtils::RectI32& rect);
        void SaveImageSpaceSelection();
        void LoadImageSpaceSelection();
        void SetZoomInternal(double zoom, int x = -1, int y = -1, bool preserveFitToScreenState = false);
        double GetScale() const;
        LLUtils::PointF64 GetOffset() const;
        LLUtils::PointF64 ImageToClient(LLUtils::PointF64 imagepos) const;
        LLUtils::RectF64 ImageToClient(LLUtils::RectF64 clientRect) const;
        LLUtils::PointF64 ClientToImage(LLUtils::PointI32 clientPos) const;
        LLUtils::RectF64 ClientToImage(LLUtils::RectI32 clientRect) const;
        LLUtils::RectI32 ClientToImageRounded(LLUtils::RectI32 clientRect) const;
        LLUtils::PointF64 GetCanvasCenter();
        void UpdateTexelPos();
        void AutoPlaceImage(bool forceCenter = false);
        void UpdateWindowSize();
        void Center();
        void SetOffset(LLUtils::PointF64 offset, bool preserveOffsetLockState = false);
        void SetOriginalSize();
        void OnScroll(const LLUtils::PointF64& panAmount);
        void OnImageSelectionChanged(const ImageList::ImageSelectionChangeArgs& ImageSelectionChangeArgs);
        bool LoadFileOrFolder(const LLUtils::native_string_type& filePath, IMCodec::PluginTraverseMode traverseMode);
        bool ProcessImageLoadResult(const ImageLoadResult& loadResult);
        void LoadOivImage(ViewerImage oivImage);
        void UpdateOpenImageUI();
        void UnloadWelcomeMessage();
        void ShowWelcomeMessage();
        void UpdateWelcomeMessage();
        void UpdateWelcomeMessageLayout();
        const LLUtils::native_string_type& GetOpenedFileName() const;
        bool IsOpenedImageIsAFile() const;
        void TransformImage(IMUtil::AxisAlignedRotation transform, IMUtil::AxisAlignedFlip flip);
        void PasteFromClipBoard(ClipboardPasteCompletion completion);
        bool LoadClipboardText(const LLUtils::native_string_type& text);
        bool SetClipboardImage(IMCodec::ImageSharedPtr image);
        OperationResult CropVisibleImage();
        OperationResult CutSelectedArea();
        void UnloadOpenedImaged();
        void DeleteFile(const LLUtils::native_string_type& fileName, bool permanently);
        bool RemoveMissingThumbnailFile(const LLUtils::native_string_type& fileName);
        void ConfigureThumbnailContextMenu(ThumbnailControl& control);
        void RefreshImage();
        void DisplayOpenedFileName();
        void UpdateExposure();
        bool ToggleColorCorrection();
        void CancelSelection();
        void UpdateSelectionCursor(bool altPressed);
        void LoadSubImages(bool restoreSelection = false);
        void AddImageToControl(IMCodec::ImageSharedPtr image, uint16_t imageSlot, uint16_t totalImages);
        void OnContextMenuTimer();
        void SetDownScalingTechnique(DownscalingTechnique technique);
        bool IsMainThread() const { return fMainThreadID == std::this_thread::get_id(); }
        void OnFileChangedImpl(const IFileWatcher::FileChangedEventArgs*
                                   fileChangedEventArgs);  // file change handler, runs in the main thread.
        void OnFileIndexResidencyReady(const LLUtils::native_string_type& fileName, IMCodec::ImageSharedPtr image);

        void ProcessCurrentFileChanged();
        void ProcessRemovalOfOpenedFile(const LLUtils::native_string_type& fileName);

        void DelayResamplingCallback();
        void ShowImageInfo();
        void SetImageInfoVisible(bool visible);
        bool GetImageInfoVisible() const;
        void PerformReloadFile(const LLUtils::native_string_type& requestedFile);
        void HandleReloadAction(ReloadAction action, const LLUtils::native_string_type& requestedFile);
        bool ConfirmFileReload(const LLUtils::native_string_type& requestedFile);
        IMCodec::ImageSharedPtr GetImageByIndex(int32_t index);
        bool IsSubImagesVisible() const;
        void UpdateSelectionRectText();
        LLUtils::PointI32 SnapToScreenSpaceImagePixels(LLUtils::PointI32 pointOnScreen);
        void OnMessageFromBackgroundThread(ViewerCompletion& sharedData);
        void HandleFileChange(const IFileWatcher::FileChangedEventArgs& data, bool refreshThumbnails = true);
        void CompleteInitialFolderIndex(InitialFolderIndex& index);
        bool DiscardObsoleteInitialFolderIndex();
        void OnCountingColorsCompleted(const CountColorsData& countColorsData);
        bool HandleEventCallback(const std::function<bool()>& callback) noexcept;
        std::function<void()> MakeSafeCallback(std::function<void()> callback);
        void InitializePlatformState();
        void PrepareStartupPlacement(LWS::WindowConfig& config);
        void RestoreStartupPlacement();
        [[nodiscard]] LWS::WindowShowState GetMainWindowShowState() const;
        void CaptureMaximizedMainWindowPlacement();
        void InitializeRawInput();
#ifdef LWS_HAS_WIN32_BACKEND
        void EnableRawMouse();
#endif
        [[nodiscard]] int GetRawNavigationDirection() const;
        void InitializeRenderer(const RendererOptions& rendering);
        [[nodiscard]] WindowSizeDecision GetWindowSizeDecision(const CommandManager::CommandArgs& args) const;
        [[nodiscard]] LLUtils::native_string_type GetApplicationModulePath() const { return fModulePath.native(); }

      private:  // member fields

#ifdef OIVIEWER_PLATFORM_LINUX
        uint64_t fClipboardPasteSequence{};
#endif

        ViewerShell fShell;
        LWS::PlatformContext& fPlatform;
        ViewerSession& fSession;
        std::unique_ptr<ImageEncodeSettingsController> fImageEncodeSettings;
        // Input acceleration and idle refinement are reset when a new surface attaches.
        bool fIsResamplingEnabled                               = false;
        static constexpr double ZoomAmountPerWheelStep          = 0.2;
        static constexpr double ZoomAccelerationFactor          = 0.6;
        static constexpr double ZoomDecelerationFactor          = 1.0;
        static constexpr double DefaultKeyboardZoomBaseStep     = 0.2;
        static constexpr double DefaultKeyboardZoomAcceleration = 0.6;
        static constexpr double DefaultKeyboardZoomDeceleration = 1.0;
        static constexpr double DefaultKeyboardPanBaseStep      = 10.0;
        static constexpr double DefaultKeyboardPanAcceleration  = 0.02;
        static constexpr double DefaultKeyboardPanDeceleration  = 1.0;
        bool fInvertKeyboardPanning                             = false;
        // Wheel and keyboard input have independent adaptive motion so their bursts cannot cross-accelerate.
        AdaptiveMotion fAdaptiveKeyboardZoom{DefaultKeyboardZoomBaseStep, DefaultKeyboardZoomAcceleration,
                                             DefaultKeyboardZoomDeceleration};
        AdaptiveMotion fAdaptiveWheelZoom{ZoomAmountPerWheelStep, ZoomAccelerationFactor, ZoomDecelerationFactor};
        AdaptiveMotion fAdaptivePanLeftRight = AdaptiveMotion(1.6, 1.0, 5.2);
        AdaptiveMotion fAdaptivePanUpDown    = AdaptiveMotion(1.6, 1.0, 5.2);
        AdaptiveMotion fAdaptiveKeyboardPanLeftRight{DefaultKeyboardPanBaseStep, DefaultKeyboardPanAcceleration,
                                                     DefaultKeyboardPanDeceleration};
        AdaptiveMotion fAdaptiveKeyboardPanUpDown{DefaultKeyboardPanBaseStep, DefaultKeyboardPanAcceleration,
                                                  DefaultKeyboardPanDeceleration};

        const std::filesystem::path fResources;
        const std::filesystem::path fSettingsFile;
        const std::filesystem::path fLayoutFile;
        const std::filesystem::path fModulePath;
        const UserDirectories& fUserDirectories;

#pragma region FrameLimiter
        const bool EnableFrameLimiter = true;
        std::chrono::high_resolution_clock::time_point fLastRefreshTime;
        LWS::HighPrecisionTimer fRefreshTimer;
        uint32_t fRefreshRateTimes1000 = 60'000;
        LWS::MonitorDesc fCurrentMonitorProperties{};
        MonitorProvider fMonitorProvider;
#ifdef LWS_HAS_WAYLAND_BACKEND
        WaylandWindowSizeRequest fWaylandWindowSizeRequest;
        bool fResizeInProgress = false;
        bool fResizeRefreshPending = false;
        bool fResizeFrameRequestQueued = false;
        void QueueResizeFrame();
        bool fThumbnailWorkDeferred = false;
        std::optional<LLUtils::native_string_type> fStartupPrefetchFile;
        LWS::Timer fResizeIdleTimer;
#endif
        bool fDeferSwapChainResize = true;
#pragma endregion FrameLimiter
        MainWindow fWindow;
        // Native rendering stops before window teardown. Presentations release before their renderer owner.
        // Declared before every presentation owner so registrations are destroyed first.
        std::unique_ptr<Renderer> fRenderer;
        RendererType fRendererType = RendererType::Null;
        ViewParameters fRenderViewParams{};
        std::optional<LWS::PixelSize> fViewportSize;
        // Optional main-image registrations, never created for CPU-only stages.
        std::optional<RenderImage> fMainRenderImage;
        // Retained software-resampled or viewport-detail registration, released with its CPU pixels.
        std::optional<RenderImage> fResampledRenderImage;
        // Time from loading to prepared display, formatted by viewer information policy.
        double fDisplayTime = 0.0;
        // Deferred platform readiness and coalesced redraw request belong to the scheduler.
        bool fPresentationReady = true;
        // A redraw requested before platform presentation becomes ready.
        bool fPresentationPending = false;
        ResizeThumbwheelSettings fResizeDialogThumbwheel;
        AutoScrollUniquePtr fAutoScroll;
        RecursiveDelayedOp fRefreshOperation;
        RecursiveDelayedOp fPreserveImageSpaceSelection;

        struct RawInputState;
        struct RawInputStateDeleter
        {
            void operator()(RawInputState* state) const noexcept;
        };
        std::unique_ptr<RawInputState, RawInputStateDeleter> fRawInputState;
        bool fInfinitePanning = true;
#ifdef LWS_HAS_WIN32_BACKEND
        bool fRawMouseInputActive{};
#endif

        // Independent autoscroll overlay released before renderer shutdown.
        std::optional<RenderImage> fAutoScrollAnchor;
        std::thread::id fMainThreadID = std::this_thread::get_id();
        SelectionRect fSelectionRect;
        uint32_t fQueueResamplingDelay = 50;
        uint32_t fScreenSpaceDelayMs   = 100;
        LWS::Timer fTimerSlideShow;
        LWS::Timer fSettingsReloadTimer;
        LWS::Timer fKeyBindingsReloadTimer;
        std::optional<std::filesystem::file_time_type> fKeyBindingsModified;
        InterfacePreferences fInterface;
        ViewerLayout fLayout;
        LWS::LogicalSize fDefaultMainClientSize{946, 602};
        bool fHasRestoredMainPosition{};
        bool fRestoreThumbnailPopoutPending{};
        bool fThumbnailAttachmentRestorePending{};
        bool fThumbnailPopoutRestorePending{};
        LWS::WindowShowState fThumbnailPopoutLastShowState = LWS::WindowShowState::Restored;
        bool fThumbnailPopoutRequestedVisible{};
        bool fShowSubImagePanel = true;
        bool fShowThumbnailPanel{};
        bool fShowThumbnailPanelWhenEmpty{};
        bool fThumbnailPanelVisibilityOverridden{};
        bool fThumbnailPanelHiddenForEmptyFolder{};
        size_t fThumbnailPadding    = 3;
        uint32_t fThumbnailMaxWidth = 128;
        float fThumbnailMinimumZoom = 50.f, fThumbnailMaximumZoom = 200.f;
        bool fThumbnailSmoothScroll{};
        bool fThumbnailSnapToMain{};
        bool fThumbnailAlphaBlending = true;
        // RefreshThumbnailFiles clears this before replacing ThumbnailControl::Files.
        // Residency completions identify the source path. Keep the folder index beside that key for direct lookup;
        // the index is revalidated against the active folder because folder replacement clears this map.
        std::map<LLUtils::native_string_type, size_t> fThumbnailTasks;
        // TODO(memory): Measure repeated file edits first; weak ownership needs batched cleanup and dock/popout reuse
        // tests.
        std::map<ImageResidencyCacheValue, LWS::BitmapSharedPtr, std::owner_less<ImageResidencyCacheValue>>
            fThumbnailBitmaps;
        LWS::Window fThumbnailPopoutWindow;
        std::unique_ptr<LWSUI::UIHost> fThumbnailPopoutHost;
        ThumbnailControl* fThumbnailPopoutControl{};
        LWS::EventConnection fThumbnailPopoutEvents;
        LWSUI::ConnectionSet fThumbnailPopoutInputConnections;
        LWSUI::Event<void(const ThumbnailControl::Viewport&)>::Connection fThumbnailPopoutViewportSubscription;
        LLUtils::Event<void(float)>::Subscription fThumbnailScaleSubscription;
        LLUtils::Event<void(float)>::Subscription fThumbnailPopoutScaleSubscription;
        LLUtils::Event<void(size_t)>::Subscription fThumbnailPopoutSelectionSubscription;
        bool fGenerateOffscreenThumbnails{};
        bool fThumbnailBackgroundContinuationQueued{};
        size_t fThumbnailBackgroundDistance{};
        std::optional<LLUtils::native_string_type> fThumbnailLoadingFile;
        std::optional<std::filesystem::file_time_type> fSettingsModified;
        LWS::Clipboard fClipboardHelper;

        LWS::Timer fTimerNoActiveZoom;
        LWS::Timer fTimerNavigation;
        bool fQueueImageInfoLoad   = false;
        uint16_t fQuickBrowseDelay = 100;

        /// Tracks whether PostInitOperations has run.
        bool fIsInitializationComplete   = false;
        bool fPostInitDeferredUntilShown = false;
        bool fRestoringSession{};
        bool fSessionAttached{};
        bool fImageInfoVisible = false;
        bool fIsActive         = false;
        LLUtils::PointF64 fDPIadjustmentFactor{1.0, 1.0};
        LLUtils::PointI32 fWelcomeMessageReferenceSize{};
        LLUtils::PointI32 fWelcomeMessageReferenceDPI{};
        // LWS::ClipboardFormatType fRTFFormatID {};
        // LWS::ClipboardFormatType fHTMLFormatID {};

        DeletedFileRemovalMode fDeletedFileRemovalMode = DeletedFileRemovalMode::DeletedInternally;

        LLUtils::native_string_type fRequestedFileForRemoval;
        FileReloadPolicy fFileReloadPolicy;
        LLUtils::native_string_type DefaultTextKeyColorTag   = LLUTILS_TEXT("<textcolor=#ff8930ff>");
        LLUtils::native_string_type DefaultTextValueColorTag = LLUTILS_TEXT("<textcolor=#7672ffff>");
        LLUtils::StopWatch fFileDisplayTimer;
        VirtualStatusBar fVirtualStatusBar;

        ConfigurationLoader::CommandGroupList fConfiguredCommands;
        ConfigurationLoader::KeyBindingList fConfiguredBindings;
        CommandController fCommandController;
        std::unique_ptr<FreeType::FreeTypeConnector> fFreeType;
        LabelManager fLabelManager;
        KeyDoubleTap fDoubleTap;
        LLUtils::native_string_type fCurrentFolderWatched;
        LWS::ListFileDialogFilters fOpenComDlgFilters;
        LWS::ListFileDialogFilters fSaveComDlgFilters;
        LLUtils::native_string_type fDefaultSaveFileExtension = LLUTILS_TEXT("png");
        int16_t fDefaultSaveFileFormatIndex                   = -1;
        LLUtils::StopWatch fLastImageLoadTimeStamp;
        std::unique_ptr<MessageManager> fMessageManager;
        std::unique_ptr<ResizeFormController> fResizeForm;
        void OnSettingChange(const LLUtils::native_string_type& key, const LLUtils::native_string_type& value);
        void ApplySetting(const AppSettingsPolicy::Action& action);
        void SetSettingsReloadEnabled(bool enabled);
        void LoadSettings(bool reload = false);
        void SetResamplingEnabled(bool enable);
        bool GetResamplingEnabled() const;
        void QueueResampling();
        void SortFolderFileList();
        void ApplyBrowseSessionResult(const BrowseSessionController::BrowseSessionResult& result);
        void DrainUiCompletions();

        template <typename T>
        void QueueUiCompletion(T&& value)
        {
            fSession.QueueCompletion(std::forward<T>(value));
        }

        MonitorProvider::ChangeEvent::Subscription fMonitorSubscription;
        ImageList::ImageSelectionChangEvent::Subscription fImageSelectionSubscription;
        LWSUI::Event<void(const ThumbnailControl::Viewport&)>::Connection fThumbnailViewportSubscription;
        LLUtils::Event<void(size_t)>::Subscription fThumbnailSelectionSubscription;
        LLUtils::Event<void(double, bool&)>::Subscription fSubImageAltWheelSubscription;
        LWSUI::Event<void(const LWSUI::Input&, bool&)>::Connection fThumbnailNavigationConnection;
        LWSUI::Event<void()>::Connection fLayoutChangedConnection;

        std::unique_ptr<ViewerMouseInput> fMouseInput;
        LWS::Timer fContextMenuTimer;
        LWS::Timer fSequencerTimer;
        LWS::Timer fThumbnailAnimationTimer;
        LWS::Timer fLayoutSaveTimer;
        struct UiLifetime
        {
        };
        std::shared_ptr<UiLifetime> fUiLifetime{std::make_shared<UiLifetime>()};
        const std::weak_ptr<UiLifetime> fUiWeakLifetime{fUiLifetime};
        std::atomic_bool fIsShuttingDown = false;
        LWS::EventConnection fWindowConnection;
        LWS::EventConnection fCanvasConnection;
        LWS::EventConnection fPlatformConnection;
        LWS::EventConnection fCanvasPlatformConnection;
        LWS::EventConnection fThumbnailPlatformConnection;
    };
}  // namespace OIV
