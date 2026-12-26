#include <iomanip>
#include <filesystem>
#include <thread>
#include <future>
#include <cassert>
#include <algorithm>
#include <cmath>
#include <utility>

#include "Viewer.h"

#include <Version.h>

#include <LWS/Platform.hpp>
#ifdef LWS_HAS_WIN32_BACKEND
    #include <LWS/Win32/WindowExtensions.hpp>
#endif

#include <LLUtils/Exception.h>
#include <LLUtils/FileHelper.h>
#include <LLUtils/PlatformUtility.h>
#include <LLUtils/StringUtility.h>
#include <LLUtils/UniqueIDProvider.h>
#include <LLUtils/FileSystemHelper.h>
#include <LLUtils/Rect.h>

#include <OIVAppCore/OIVHelper.h>
#include "Helpers/ClipboardSetup.h"
#include <OIVAppCore/MessageHelper.h>
#include <OIVAppCore/ShellIntegrationHelper.h>
#include "Helpers/ShellCommandHandler.h"

#include <ImageProcessing/FileImage.h>
#include "VirtualStatusBar.h"
#include "MonitorProvider.h"

#include "Globals.h"
#include "HandledException.h"
#include "WindowPlacement.h"
#include <OIVAppCore/ConfigurationLoader.h>
#include "CommandRegistry.h"
#include <OIVAppCore/ColorCorrectionCommandPolicy.h>
#include <OIVAppCore/FileChangePolicy.h>
#include <OIVAppCore/FrameLimiterPolicy.h>
#include <OIVAppCore/ImageEditPolicy.h>
#include <OIVAppCore/ImageFormatCatalogPolicy.h>
#include <OIVAppCore/ImageLoadPresentationPolicy.h>
#include <OIVAppCore/ImageTransformCommandPolicy.h>
#include <OIVAppCore/InputGesturePolicy.h>
#include <OIVAppCore/SelectionWorkflowPolicy.h>
#include <OIVAppCore/SequencerPolicy.h>
#include <OIVAppCore/SortCommandPolicy.h>
#include <OIVAppCore/SubImagePolicy.h>
#include <OIVAppCore/ViewActionController.h>
#include <OIVAppCore/ViewCommandPolicy.h>
#include <OIVAppCore/ViewerPresentationPolicy.h>
#include <ImageUtil/ImageUtil.h>
#include <OIVAppCore/ViewerCompletion.h>

namespace OIV
{
    bool Viewer::HasThumbnailUiFocus()
    {
        const auto hasFocus = [](ThumbnailControl* control, bool parentVisible)
        {
            return control != nullptr && control->Host() != nullptr &&
                   parentVisible && control->Visible() && control->Host()->HasFocusWithin(*control);
        };
        return hasFocus(&fWindow.GetThumbnailControl(), fWindow.GetShowThumbnailControl()) ||
               hasFocus(fThumbnailPopoutControl, fThumbnailPopoutWindow.IsVisible());
    }

    bool Viewer::HasImageSidebarUiFocus()
    {
        auto& control = fWindow.GetImageControl();
        return control.Visible() && control.Host() && control.Host()->HasFocusWithin(control);
    }

    void Viewer::Init(LLUtils::native_string_type relativeFilePath, const RendererOptions& rendering,
                      const LWS::WindowConfig& windowConfig)
    {
        using namespace std;
        using namespace placeholders;

        // Only the standalone window defers post-init; hosted viewers require it to finish synchronously.
        fPostInitDeferredUntilShown = windowConfig.parent == nullptr;

        LLUtils::native_string_type filePath = LLUtils::FileSystemHelper::ResolveFullPath(relativeFilePath);
        filePath                             = std::filesystem::path(filePath).lexically_normal();

        const bool isDirectory = std::filesystem::is_directory(filePath);

        const bool isInitialFileProvided = filePath.empty() == false && isDirectory == false;
        const bool isInitialFileExists   = isInitialFileProvided && filesystem::exists(filePath);

        if (isDirectory)
            fSession.fPendingFolderLoad = filePath;

        // Declare metadata before the future so the worker finishes before it is destroyed
        // during unwinding. The UI thread reads it only after future::get completes.
        IMCodec::ItemMetaDataSharedPtr initialMetaData;
        future<IMCodec::ImageSharedPtr> asyncResult;

        if (isInitialFileExists == true)
        {
            // Decode pixels and metadata while the UI thread initializes the renderer.
            // No OIV wrapper is constructed on the worker.
            asyncResult = async(launch::async,
                                [this, &filePath, &initialMetaData]()
                                {
                                    return DecodeFileImage(fSession.fImageLoader, filePath, initialMetaData,
                                                           IMCodec::PluginTraverseMode::AnyPlugin |
                                                               IMCodec::PluginTraverseMode::AnyFileType);
                                });
        }

        // Creating the custom title bar and menus and restoring status-bar visibility can request a redraw.
        // Defer those requests until the renderer and its label resources are initialized.
        fRefreshOperation.Begin();
        fWindow.requestClose    = [this] { CloseApplication(false); };
        fWindow.requestMinimize = [this]
        {
            if (fShell.minimize)
                fShell.minimize();
            else
                std::ignore = fWindow.GetWindow().RequestShowState(LWS::WindowShowState::Minimized);
        };
        fLayout                            = LoadViewerLayout(fLayoutFile);
        fDefaultMainClientSize             = windowConfig.clientSize;
        fShowSubImagePanel                 = fLayout.sidebarVisible;
        fRestoreThumbnailPopoutPending     = fLayout.thumbnailDetached;
        fThumbnailAttachmentRestorePending = fLayout.thumbnailAttached;
        auto mainWindowConfig              = windowConfig;
        if (fLayout.hasMainGeometry)
        {
            mainWindowConfig.clientSize = fLayout.main.clientSize;
            mainWindowConfig.position   = fLayout.main.position;
#ifdef LWS_HAS_WIN32_BACKEND
            mainWindowConfig.position.reset();
#endif
            mainWindowConfig.showState = fLayout.mainMaximized ? LWS::WindowShowState::Maximized
                                                               : LWS::WindowShowState::Restored;
            fHasRestoredMainPosition   = fLayout.main.position.has_value();
        }
        else
            fLayout.main.clientSize = windowConfig.clientSize;
#ifdef LWS_HAS_WAYLAND_BACKEND
        constexpr bool defaultBordersVisible = false;
#else
        constexpr bool defaultBordersVisible = true;
#endif
        fInterface.borders = defaultBordersVisible;
        if (auto preferences = LoadInterfacePreferences(fSettingsFile, defaultBordersVisible))
            fInterface = *preferences;
        fShowThumbnailPanel = fInterface.thumbnailPanel;
        fWindow.ApplyInterfacePreferences(fInterface);
        fWindow.restoreMenu = [this]
        {
            fInterface.caption = true;
            fInterface.menuBar = true;
            ApplyInterface(true);
        };
        // Register menu commands first; the window then creates its text-only menu before shortcuts load.
        InitializeCommands();
        fWindow.SetMenuProvider([this] { return BuildMainMenu(); });
        auto hiddenWindowConfig    = mainWindowConfig;
        hiddenWindowConfig.visible = false;
        if (fWindow.Create(hiddenWindowConfig) != LWS::Result::Success)
            LL_EXCEPTION(LLUtils::Exception::ErrorCode::InvalidState, "Unable to create the main window");
#ifdef LWS_HAS_WIN32_BACKEND
        if (fLayout.main.position)
        {
            fHasRestoredMainPosition = RestoreWindowPlacement(fWindow.GetWindow(), {.position = fLayout.main.position},
                                                              fLayout.main.positionScale) == LWS::Result::Success;
        }
#endif
        if (fLayout.main.position && !IsWindowAtLeastHalfVisibleOnWorkArea(fWindow.GetWindow()))
            fHasRestoredMainPosition = fWindow.GetWindow().Center(LWS::CenterTarget::PrimaryMonitor) ==
                                       LWS::Result::Success;
        fWindow.RestorePanelSizes(fLayout.sidebarWidth, fLayout.thumbnailPanelHeight);
        fWindow.GetThumbnailControl().SetDisplayScale(fLayout.thumbnailZoom);
        std::ignore = fLayoutSaveTimer.SetTargetWindow(&fWindow.GetWindow());
        fLayoutSaveTimer.SetCallback(MakeSafeCallback(
            [this]
            {
                fLayoutSaveTimer.SetInterval(0);
                SaveWindowLayout();
            }));
        fLayoutChangedConnection = fWindow.LayoutChanged.Connect([this] { QueueWindowLayoutSave(); });
        if (fShell.created)
            fShell.created();
        UpdateMainWindowLayout();
        fMonitorProvider.UpdateFromWindow(fWindow.GetWindow());
#ifdef LWS_HAS_WIN32_BACKEND
        std::ignore = LWS::Win32::SetMenuChar(fWindow.GetWindow(), false);
#endif
        fWindow.ShowStatusBar(false);
        fVirtualStatusBar.SetVisible(fInterface.statusBar);
        // Match renderer clears so the native canvas fill stays seamless while the renderer initializes.
        std::ignore = fWindow.GetCanvasWindow().SetBackgroundColor(LLUtils::Color(45, 45, 48));

        AutoScroll::CreateParams params = {&fWindow.GetWindow(),
                                           std::bind(&Viewer::OnScroll, this, std::placeholders::_1)};
        fAutoScroll                     = std::make_unique<AutoScroll>(params);

        auto windowConnection = fWindow.GetWindow().Listen(
            [this](const LWS::AnyEvent& eventData)
            {
#ifdef LWS_HAS_WAYLAND_BACKEND
                if (std::holds_alternative<LWS::EventResizeStarted>(eventData))
                {
                    if (!fResizeInProgress)
                    {
                        fResizeIdleTimer.SetInterval(0);
                        fTimerNoActiveZoom.SetInterval(0);
                        // Keep the GPU fallback during resize. CPU resampling a temporary size can block dispatch.
                        fSession.fImageState.SetResample(false);
                    }
                    fResizeInProgress = true;
                    fResizeRefreshPending = false;
                    fRefreshTimer.Enable(false);
                    if (fRenderer && fDeferSwapChainResize)
                        fRenderer->SetInteractiveResize(true);
                }
                else if (std::holds_alternative<LWS::EventResizeEnded>(eventData))
                {
                    fResizeInProgress = false;
                    const bool finalizeSwapChain = fRenderer && fDeferSwapChainResize;
                    if (finalizeSwapChain)
                        fRenderer->SetInteractiveResize(false);
                    QueueResampling();
                    if (fStartupPrefetchFile || fThumbnailWorkDeferred || fSession.fDeferredInitialFolderIndex)
                        fResizeIdleTimer.SetInterval(50);
                    bool refresh = std::exchange(fResizeRefreshPending, false);
                    const bool visible = fWindow.GetWindow().IsVisible();
                    if (visible && fMessageManager)
                    {
                        HandleEventCallback([this]
                        {
                            fRefreshOperation.Run(
                                [this] { fMessageManager->OnWindowSizeChange(fWindow.GetCanvasPixelSize()); }, false);
                            return true;
                        });
                        refresh = true;
                    }
                    if (visible && (refresh || finalizeSwapChain))
                        PresentPreparedFrame();
                }
                else if (std::holds_alternative<LWS::EventFramePresented>(eventData) && fResizeInProgress &&
                         std::exchange(fResizeRefreshPending, false))
                {
                    // Use the parent surface's compositor pacing while resizing. Canvas child
                    // commits are synchronized with the parent, so this keeps animation moving
                    // without allowing configure events to trigger unbounded Vulkan work.
                    PresentPreparedFrame();
                    QueueResizeFrame();
                }
#endif
                if (std::holds_alternative<LWS::EventMonitorConfigurationChanged>(eventData))
                    fMonitorProvider.UpdateFromWindow(fWindow.GetWindow());
#ifdef LWS_HAS_WAYLAND_BACKEND
                if (const auto* sizeEvent = std::get_if<LWS::EventClientAreaSizeChanged>(&eventData))
                {
                    if (const auto requested = fWaylandWindowSizeRequest.OnClientAreaSizeChanged(
                            fWindow.GetWindowMode(), fWindow.GetWindow().GetReportedShowState(), sizeEvent->size.logical))
                        std::ignore = fWindow.GetWindow().RequestPlacement({.clientSize = *requested});
                }
#endif
                if (std::holds_alternative<LWS::EventWindowDestroying>(eventData))
                {
                    try
                    {
                        SaveWindowLayout();
                    }
                    catch (...)
                    {
                        ReportHandledException(std::current_exception());
                    }
                    Stop();
                }
                if (std::holds_alternative<LWS::EventWindowDestroyed>(eventData) && fShell.destroyed)
                    fShell.destroyed();
                const bool placementChanged = std::holds_alternative<LWS::EventMove>(eventData) ||
                                              std::holds_alternative<LWS::EventClientAreaSizeChanged>(eventData) ||
                                              std::holds_alternative<LWS::EventShowStateChanged>(eventData);
                if (placementChanged)
                    UpdateMainWindowLayout();
                if (placementChanged || std::holds_alternative<LWS::EventSnappingStateChanged>(eventData))
                    QueueWindowLayoutSave();
                if (const auto* state = std::get_if<LWS::EventShowStateChanged>(&eventData))
                {
                    if (state->state == LWS::WindowShowState::Minimized)
                    {
                        HideThumbnailPopoutForMainWindow(ThumbnailHideReason::Minimize);
                    }
                    else if (fPlatform.GetBackendId() != LWS::BackendId::Wayland &&
                             fThumbnailPopoutRestorePending && fThumbnailPopoutWindow.IsCreated())
                    {
                        std::ignore = RestoreWindowPlacement(
                            fThumbnailPopoutWindow,
                            LWS::WindowPlacementRequest{.position   = fLayout.thumbnail.position,
                                                        .clientSize = fLayout.thumbnail.clientSize},
                            fLayout.thumbnail.positionScale);
                        if (fThumbnailPopoutRequestedVisible)
                            ShowThumbnailPopout();
                        else
                            fThumbnailPopoutRestorePending = false;
                    }
                }
                const bool handled = HandleEventCallback([&]() { return HandleMessages(eventData); });
                return handled ? LWS::EventResponse::Handled : LWS::EventResponse::Unhandled;
            });
        auto canvasConnection = fWindow.GetCanvasWindow().Listen(
            [this](const LWS::AnyEvent& eventData)
            {
                if (std::holds_alternative<LWS::EventWindowDestroying>(eventData))
                    Stop();
                return HandleEventCallback([&]() { return HandleClientWindowMessages(eventData); })
                           ? LWS::EventResponse::Handled
                           : LWS::EventResponse::Unhandled;
            });
        if (!windowConnection.has_value() || !canvasConnection.has_value())
            LL_EXCEPTION(LLUtils::Exception::ErrorCode::InvalidState, "Unable to register window listeners");
        fWindowConnection = std::move(*windowConnection);
        fCanvasConnection = std::move(*canvasConnection);

        std::ignore = fTimerNoActiveZoom.SetTargetWindow(&fWindow.GetWindow());

        fTimerNoActiveZoom.SetCallback(MakeSafeCallback([this]() { DelayResamplingCallback(); }));

        std::ignore = fTimerNavigation.SetTargetWindow(&fWindow.GetWindow());
        fTimerNavigation.SetCallback(MakeSafeCallback(
            [this]()
            {
                const int jump = GetRawNavigationDirection();

                if (jump != 0 &&
                    fLastImageLoadTimeStamp.GetElapsedTimeInteger(LLUtils::StopWatch::Milliseconds) > fQuickBrowseDelay)
                {
                    fLastImageLoadTimeStamp.Start();
                    fLastImageLoadTimeStamp.Stop();

                    if (JumpFiles(jump) == false)
                    {
                        fLastImageLoadTimeStamp.Start();
                    }
                }
            }));

        // TODO: move sequencer initialiaztion to PostInitOperations.
        std::ignore = fSequencerTimer.SetTargetWindow(&fWindow.GetWindow());
        fSequencerTimer.SetCallback(MakeSafeCallback(
            [this]()
            {
                // The session deadline, not a possibly stale native tick, decides whether to advance.
                const auto step = fSession.AdvanceAnimation();
                fSequencerTimer.SetInterval(step.intervalMs);
                if (step.changed)
                    RefreshImage();
            }));

        fMessageManager = std::make_unique<MessageManager>(fWindow.GetWindow(), &fLabelManager, 5,
                                                           MakeSafeCallback([this]() { fRefreshOperation.Queue(); }));

        // The main UI host paints the full main surface, so avoid clearing its prepared first frame.
        std::ignore = fWindow.GetWindow().SetEraseBackground(false);

#ifdef LWS_HAS_WIN32_BACKEND
        // Show the no-image shell before synchronous renderer setup to reduce time to the first visible window.
        // Keep the matching native canvas fill enabled until the renderer supplies its first frame.
        const bool showBeforeRenderer = fPostInitDeferredUntilShown && !isInitialFileExists && !IsImageOpen();
#else
        constexpr bool showBeforeRenderer = false;
#endif
        bool windowShownEarly = false;
        if (showBeforeRenderer)
        {
            fWindow.ShowCanvas();
            UpdateTitle();
            windowShownEarly = fWindow.SetVisible(true) == LWS::Result::Success;
        }
        if (!windowShownEarly)
        {
            // Disable background buffers before renderer ownership; Wayland explicit sync requires this ordering.
            std::ignore = fWindow.GetCanvasWindow().SetEraseBackground(false);
        }

        InitializeRenderer(rendering);
        // A new renderer starts with backend defaults, while color correction survives in the session.
        UpdateExposure();
        UpdateRenderViewParams();
        fLabelManager.InitializeRenderer(*fRenderer);

        // Capture the canvas extent for the first presentation.
        UpdateWindowSize();
        if (!windowShownEarly)
            fWindow.ShowCanvas();

        IMCodec::ImageSharedPtr initialImage;
        if (asyncResult.valid())
            initialImage = asyncResult.get();
        const bool isInitialFileLoadedSuccesfuly = initialImage != nullptr;

        // If initial file is provided but doesn't exist
        if (isInitialFileProvided && !isInitialFileExists)
        {
            using namespace std::string_literals;
            SetUserMessage(LLUTILS_TEXT("Can not load the file: "s) + filePath + LLUTILS_TEXT(", it doesn't exist"s),
                           static_cast<GroupID>(UserMessageGroups::FailedFileLoad), MessageFlags::Persistent);
        }

        if (isInitialFileLoadedSuccesfuly)
            fRefreshOperation.End(false);

        if (isInitialFileLoadedSuccesfuly)
        {
            LoadOivImage(ViewerImage{.pixels   = std::move(initialImage),
                                     .metadata = std::move(initialMetaData),
                                     .source   = ImageSource::File,
                                     .path     = std::filesystem::path(filePath).lexically_normal().native()});
        }
        else if (IsImageOpen())
        {
            // A new surface observes the existing session. Reopening the image here would reset its source
            // generation, animation position, and selection, and invalidate otherwise reusable CPU caches.
            fSession.fImageState.Refresh();
            UpdateMainRenderImages();
            fWindow.SetShowImageControl(fShowSubImagePanel && IsSubImagesVisible());
            UnloadWelcomeMessage();
            fRestoringSession = true;
            LoadSubImages(true);
            fRestoringSession = false;
            LoadImageSpaceSelection();
            UpdateOpenImageUI();
            SetResamplingEnabled(true);
            const auto& pixels = fSession.fImageState.GetOpenedImage()->pixels;
            if (pixels->GetSubImageGroupType() == IMCodec::ImageItemType::AnimationFrame && pixels->GetNumSubImages())
                fSequencerTimer.SetInterval(std::max(1U, fSession.fSequencerPolicy.RemainingFrameMs()));
        }
        fSession.Attach(MakeSafeCallback([this] { DrainUiCompletions(); }));
        fSessionAttached = true;

        UpdateTitle();
        if (!fPostInitDeferredUntilShown)
            CompleteInitialization();
        if (windowShownEarly)
        {
            // One startup frame replaces the native fill; disable it afterward so redraws use the renderer alone.
            PresentPreparedFrame();
            std::ignore = fWindow.GetCanvasWindow().SetEraseBackground(false);
        }
        if (!isInitialFileLoadedSuccesfuly)
            fRefreshOperation.End(!windowShownEarly);
        if (!windowShownEarly)
            std::ignore = fWindow.SetVisible(true);

        if (fPostInitDeferredUntilShown)
        {
            // Let the prepared first frame reach the platform before running the remaining startup work.
            const LWS::Result postInitResult = fPlatform.PostTask(MakeSafeCallback(
                [this]
                {
                    fPostInitDeferredUntilShown = false;
                    CompleteInitialization();
                }));
            if (postInitResult != LWS::Result::Success)
            {
                fPostInitDeferredUntilShown = false;
                CompleteInitialization();
            }
        }
    }

    IMCodec::ImageSharedPtr Viewer::GetImageByIndex(int32_t index)
    {
        using namespace IMCodec;
        auto openedImage = fSession.fImageState.GetOpenedImage()->pixels;

        const auto isMainAnActualImage = SubImagePolicy::IncludeMainImage(openedImage->GetItemType());
        const auto actualIndex         = SubImagePolicy::ActualImageIndexFromDisplayIndex(index, isMainAnActualImage);

        if (actualIndex == SubImagePolicy::MainImageIndex)
        {
            return openedImage;
        }
        else
        {
            return openedImage->GetSubImage(actualIndex);
        }
    }

    void Viewer::PostInitOperations()
    {
        UpdateWelcomeMessage();

        std::ignore = fTimerSlideShow.SetTargetWindow(&fWindow.GetWindow());
        fTimerSlideShow.SetCallback(MakeSafeCallback(
            [this]()
            {
                SetSlideShowEnabled(false);

                if (fSession.fBrowseSessionController == nullptr)
                    return;

                const auto& fileList = fSession.fBrowseSessionController->GetFolderFileList();
                bool foundFile       = JumpFiles(1) || (fSession.fSlideshowPolicy.ShouldWrap(fileList.GetCurrentIndex(),
                                                                                             fileList.GetSize()) &&
                                                  JumpFiles(FolderFileList::IndexStart));

                SetSlideShowEnabled(foundFile);
            }));

        fDoubleTap.callback = [this]
        {
            if (fShell.topMost)
                fShell.topMost();
        };

        const ImageFormatCatalog imageFormatCatalog = ImageFormatCatalogPolicy::Build(
            fSession.fImageLoader.GetImageCodec().GetPluginsInfo());

        LWS::ListFileDialogFilters readFilters;
        LWS::ListFileDialogFilters writeFilters;

        for (const ImageFormatFilter& filter : imageFormatCatalog.readFilters)
            readFilters.push_back({filter.description, filter.extensions});

        for (const ImageFormatFilter& filter : imageFormatCatalog.writeFilters)
            writeFilters.push_back({filter.description, filter.extensions});

        fSession.fKnownFileTypesSet = imageFormatCatalog.knownFileTypesSet;
        fSession.fKnownFileTypes    = imageFormatCatalog.knownFileTypes;
        fDefaultSaveFileExtension   = imageFormatCatalog.defaultSaveFileExtension;
        fDefaultSaveFileFormatIndex = imageFormatCatalog.defaultSaveFileFormatIndex;

        fOpenComDlgFilters = std::move(readFilters);
        fSaveComDlgFilters = std::move(writeFilters);

#ifdef LWS_HAS_WAYLAND_BACKEND
        std::ignore = fResizeIdleTimer.SetTargetWindow(&fWindow.GetWindow());
        fResizeIdleTimer.SetCallback(MakeSafeCallback([this]
        {
            fResizeIdleTimer.SetInterval(0);
            if (fResizeInProgress)
                return;
            const auto file = std::exchange(fStartupPrefetchFile, std::nullopt);
            if (file && *file == GetOpenedFileName() &&
                fSession.fBrowseSessionController)
                fSession.fBrowseSessionController->PrefetchCurrentFolder();
            if (std::exchange(fThumbnailWorkDeferred, false))
            {
                const auto& thumbnails = fThumbnailPopoutWindow.IsVisible() && fThumbnailPopoutControl
                                             ? *fThumbnailPopoutControl : fWindow.GetThumbnailControl();
                UpdateThumbnailRequests(thumbnails.GetViewport());
            }
            if (auto index = std::exchange(fSession.fDeferredInitialFolderIndex, {}))
                CompleteInitialFolderIndex(*index);
        }));
#else
        fSession.InitializeBrowsing();
#endif

        UpdateTitle();

        // Add shortcut labels after the window has already built the text-only menu.
        InitializeShortcuts();

        // Apply thumbnail and interface settings before restoring the folder view so the first viewport
        // notification uses the configured size and the pane starts hidden until its contents are known.
        LoadSettings();
#ifdef LWS_HAS_WAYLAND_BACKEND
        // The worker reads the final sort settings. Its result is published after the window starts dispatching.
        fSession.InitializeBrowsing(true);
#endif
        RestoreThumbnailPopoutAttachment();

        fImageSelectionSubscription = fWindow.GetImageControl().GetImageList().ImageSelectionChanged.Subscribe(
            std::bind(&Viewer::OnImageSelectionChanged, this, std::placeholders::_1));
        fSubImageAltWheelSubscription = fWindow.GetImageControl().AltWheel.Subscribe(
            [this](double steps, bool& handled)
            { handled = ExecutePredefinedCommand(steps > 0 ? "PreviousSubImage" : "NextSubImage"); });
        fThumbnailNavigationConnection = fWindow.CommandInput().Connect(
            [this](const LWSUI::Input& input, bool& handled)
            {
                if (!handled && input.kind == LWSUI::InputKind::KeyDown &&
                    input.key == LWS::KeyCode::Escape && !input.repeat && !input.control && !input.shift &&
                    !input.alt && !fWindow.HasKeyboardOverlay())
                    handled = MinimizeWithThumbnailPopout();
                // Handle the application shortcut before UIHost interprets Tab as focus traversal.
                if (!handled && input.key == LWS::KeyCode::Tab && !input.control && !input.shift && !input.alt &&
                    !fWindow.HasKeyboardOverlay())
                    handled = ExecutePredefinedCommand("ToggleStatusBar");
                if (!handled && fWindow.GetShowThumbnailControl() && !fThumbnailPopoutWindow.IsVisible() &&
                    HasThumbnailKeyboardFocus() &&
                    !fWindow.HasKeyboardOverlay() && !input.control && !input.shift && !input.alt &&
                    (input.key == LWS::KeyCode::Left || input.key == LWS::KeyCode::Right ||
                     input.key == LWS::KeyCode::Up || input.key == LWS::KeyCode::Down ||
                     input.key == LWS::KeyCode::PageUp || input.key == LWS::KeyCode::PageDown))
                    handled = fWindow.GetThumbnailControl().HandleNavigationKey(input);
            });
        fThumbnailViewportSubscription = fWindow.GetThumbnailControl().ViewportChanged.Connect(
            [this](const ThumbnailControl::Viewport& viewport)
            {
                if (!fThumbnailPopoutWindow.IsVisible())
                    UpdateThumbnailRequests(viewport);
            });
        ConfigureThumbnailContextMenu(fWindow.GetThumbnailControl());
        fThumbnailScaleSubscription = fWindow.GetThumbnailControl().DisplayScaleChanged.Subscribe(
            [this](float scale)
            {
                fLayout.thumbnailZoom = scale;
                QueueWindowLayoutSave();
                if (fThumbnailPopoutControl)
                    fThumbnailPopoutControl->SetDisplayScale(scale);
            });
        fThumbnailSelectionSubscription = fWindow.GetThumbnailControl().SelectionChanged.Subscribe(
            [this](size_t index)
            {
                const auto& files = fWindow.GetThumbnailControl().Files();
                if (index >= files.size())
                    return;
                const auto& file = files[index];
                if (RemoveMissingThumbnailFile(file))
                    return;
                // The attached and popped-out controls share this folder order, so synchronize by index.
                if (file == GetOpenedFileName())
                {
                    fThumbnailLoadingFile.reset();
                    fWindow.GetThumbnailControl().SetSelectedIndex(index, false);
                    if (fThumbnailPopoutControl)
                        fThumbnailPopoutControl->SetSelectedIndex(index, false);
                    UpdateThumbnailResidencyIndicators();
                }
                else if (fSession.fBrowseSessionController)
                {
                    fThumbnailLoadingFile = file;
                    if (fSession.fBrowseSessionController->NavigateToIndex(
                            static_cast<FolderFileList::index_type>(index)))
                    {
                        fWindow.GetThumbnailControl().SetSelectedIndex(index, false);
                        if (fThumbnailPopoutControl)
                            fThumbnailPopoutControl->SetSelectedIndex(index, false);
                        UpdateThumbnailResidencyIndicators();
                        fThumbnailAnimationTimer.SetInterval(50);
                    }
                    else
                    {
                        fThumbnailLoadingFile.reset();
                        UpdateThumbnailResidencyIndicators();
                    }
                }
            });

        std::ignore = fThumbnailAnimationTimer.SetTargetWindow(&fWindow.GetWindow());
        fThumbnailAnimationTimer.SetCallback(MakeSafeCallback(
            [this]
            {
                if (fThumbnailLoadingFile && fShowThumbnailPanel)
                    fWindow.GetThumbnailControl().AdvanceLoadingAnimation();
                else
                    fThumbnailAnimationTimer.SetInterval(0);
            }));
        fWindow.GetThumbnailControl().SetViewportPadding(fThumbnailPadding);
        RefreshThumbnailFiles();
#ifdef LWS_HAS_WAYLAND_BACKEND
        if (fSession.fDeferredInitialFolderIndex && !fResizeInProgress)
            fResizeIdleTimer.SetInterval(1);
#endif

        std::ignore = fContextMenuTimer.SetTargetWindow(&fWindow.GetWindow());
        fContextMenuTimer.SetCallback(MakeSafeCallback([this]() { OnContextMenuTimer(); }));
        InitializeRawInput();

        if (fSession.fPendingFolderLoad.empty() == false)
        {
            LoadFileOrFolder(fSession.fPendingFolderLoad,
                             IMCodec::PluginTraverseMode::AnyPlugin | IMCodec::PluginTraverseMode::AnyFileType);
            fSession.fPendingFolderLoad.clear();
        }

        ClipboardSetup::RegisterDefaultFormats(fClipboardHelper);
        if (fShell.ready)
            fShell.ready();
    }

    LLUtils::PointF64 Viewer::GetImageSize(ImageSizeType type)
    {
        return fSession.ImageSize(type);
    }

    LLUtils::PointI32 Viewer::SnapToScreenSpaceImagePixels(LLUtils::PointI32 pointOnScreen)
    {
        return SelectionWorkflowPolicy::SnapToImagePixels(pointOnScreen, GetScale(), GetOffset());
    }

    LLUtils::RectI32 Viewer::ClientToImageRounded(LLUtils::RectI32 clientRect) const
    {
        return static_cast<LLUtils::RectI32>(ClientToImage(clientRect).Round());
    }

    LLUtils::PointF64 Viewer::GetOffset() const
    {
        return fSession.fImageState.GetOffset();
    }

    LLUtils::PointF64 Viewer::ImageToClient(LLUtils::PointF64 imagepos) const
    {
        return ViewTransformController::ImageToClient(imagepos, GetScale(), GetOffset());
    }

    LLUtils::RectF64 Viewer::ImageToClient(LLUtils::RectF64 clientRect) const
    {
        return ViewTransformController::ImageToClient(clientRect, GetScale(), GetOffset());
    }

    LLUtils::PointF64 Viewer::ClientToImage(LLUtils::PointI32 clientPos) const
    {
        return ViewTransformController::ClientToImage(static_cast<LLUtils::PointF64>(clientPos), GetScale(),
                                                      GetOffset());
    }

    LLUtils::RectF64 Viewer::ClientToImage(LLUtils::RectI32 clientRect) const
    {
        return ViewTransformController::ClientToImage(static_cast<LLUtils::RectF64>(clientRect), GetScale(),
                                                      GetOffset());
    }

    LLUtils::PointF64 Viewer::GetCanvasCenter()
    {
        using namespace LLUtils;

        PointF64 canvasCenter;

        if (fWindow.GetWindowMode() != LWS::WindowMode::FullscreenAllMonitors) [[likely]]
        {
            const LWS::PixelSize size = fWindow.GetCanvasPixelSize();
            canvasCenter              = PointF64(size.x, size.y) / 2.0;
        }
        else [[unlikely]]
        {
            const auto primaryMonitor   = fPlatform.GetPrimaryMonitor(false)->monitorRect;
            const auto boundingArea     = *fPlatform.GetBoundingMonitorArea();
            const auto primaryMonitorP0 = primaryMonitor.GetCorner(TopLeft);
            const auto boundingAreaP0   = boundingArea.GetCorner(TopLeft);

            using point_type     = PointF64::point_type;
            const auto leftDelta = primaryMonitorP0.x - boundingAreaP0.x;
            const auto topDelta  = primaryMonitorP0.y - boundingAreaP0.y;

            const LLUtils::PointF64 primaryScreenOffset = LLUtils::PointF64(static_cast<point_type>(leftDelta),
                                                                            static_cast<point_type>(topDelta));

            const LLUtils::PointF64 primaryScreenSize = LLUtils::PointF64(
                static_cast<point_type>(primaryMonitor.GetWidth()),
                static_cast<point_type>(primaryMonitor.GetHeight()));

            canvasCenter = primaryScreenOffset + primaryScreenSize / 2.0;
        }
        return canvasCenter;
    }

}  // namespace OIV
