#include <iomanip>
#include <filesystem>
#include <thread>
#include <future>
#include <cassert>

#include "Viewer.h"
#include "ImageEncodeSettingsController.h"
#include "HandledException.h"

#include <Version.h>

#include <LWS/Platform.hpp>
#ifdef LWS_HAS_WIN32_BACKEND
    #include <LWS/Win32/WindowExtensions.hpp>
#elif defined(LWS_HAS_WAYLAND_BACKEND)
    #include <LWS/Wayland/WindowExtensions.hpp>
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
#include <OIVAppCore/MessageFormatter.h>
#include <OIVAppCore/MessageHelper.h>
#include <OIVAppCore/ShellIntegrationHelper.h>
#include "Helpers/ShellCommandHandler.h"

#include "VirtualStatusBar.h"
#include "MonitorProvider.h"

#include "Globals.h"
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
#include "ViewerMouseInput.h"

namespace OIV
{
    Viewer::~Viewer()
    {
        Stop();
        // Keep application members and listener registrations alive throughout native window cleanup.
        std::ignore = fWindow.Destroy();
    }

    void Viewer::SetImageInfoVisible(bool visible)
    {
        if (visible != fImageInfoVisible)
        {
            fImageInfoVisible = visible;

            if (fImageInfoVisible == true)
            {
                ShowImageInfo();
            }
            else
            {
                TextLabel* text = fLabelManager.GetTextLabel("imageInfo");
                if (text != nullptr)
                {
                    fLabelManager.Remove("imageInfo");
                    fRefreshOperation.Queue();
                }
            }
        }
    }

    bool Viewer::GetImageInfoVisible() const
    {
        return fImageInfoVisible;
    }

    void Viewer::Stop()
    {
        // Stop callbacks before native rendering, including timers entered through nested dispatch.
        // The renderer owner stays alive until its image registrations and queued results are released.
        if (!fIsShuttingDown.exchange(true))
        {
            fUiLifetime.reset();
            if (fSessionAttached)
            {
                fSession.Detach();
                fSessionAttached = false;
            }
            if (fShell.stop)
                fShell.stop();
            fRefreshTimer.Enable(false);
#ifdef LWS_HAS_WAYLAND_BACKEND
            fResizeIdleTimer.SetInterval(0);
#endif
            fSequencerTimer.SetInterval(0);
            fThumbnailAnimationTimer.SetInterval(0);
            fTimerSlideShow.SetInterval(0);
            fSettingsReloadTimer.SetInterval(0);
            fKeyBindingsReloadTimer.SetInterval(0);
            fTimerNoActiveZoom.SetInterval(0);
            fMouseInput->Cancel();
            if (fAutoScroll != nullptr && fAutoScroll->IsAutoScrolling())
                fAutoScroll->ToggleAutoScroll();
            if (fMessageManager)
                fMessageManager->Stop();
            // Presentation owners release while their renderer and native handles are still available.
            fAutoScrollAnchor.reset();
            fLabelManager.RemoveAll();
            fResampledRenderImage.reset();
            fMainRenderImage.reset();
            if (fRenderer != nullptr)
                fRenderer->Shutdown();
        }
    }

    bool Viewer::HandleEventCallback(const std::function<bool()>& callback) noexcept
    {
        if (fIsShuttingDown)
            return true;
        try
        {
            return callback();
        }
        catch (...)
        {
            ReportHandledException(std::current_exception());
            return true;
        }
    }

    std::function<void()> Viewer::MakeSafeCallback(std::function<void()> callback)
    {
        return [this, lifetime = fUiWeakLifetime, callback = std::move(callback)]()
        {
            // Normal platform shutdown drains tasks after the viewer is destroyed. Both run on the UI thread,
            // so checking the token before any owner access is sufficient. It need not retain the viewer.
            if (!lifetime.expired())
                HandleEventCallback(
                    [&]()
                    {
                        callback();
                        return true;
                    });
        };
    }

    Viewer::Viewer(LWS::PlatformContext& platform, ViewerSession& session, const UserDirectories& directories,
                   ViewerResources resources, ViewerShell shell)
        : fShell(std::move(shell)), fPlatform(platform), fSession(session), fResources(std::move(resources.directory)),
          fSettingsFile(std::move(resources.settingsFile)), fLayoutFile(directories.state / "WindowLayout.json"),
          fModulePath(std::move(resources.modulePath)), fUserDirectories(directories),
          fRefreshTimer(platform,
                        [this]()
                        {
                            HandleEventCallback(
                                [this]()
                                {
                                    OnRefreshTimer();
                                    return true;
                                });
                        }),
#ifdef LWS_HAS_WAYLAND_BACKEND
          fResizeIdleTimer(platform),
#endif
          fWindow(platform, fResources), fThumbnailPopoutWindow(platform), fRefreshOperation(
                                                                               [this]()
                                                                               {
                                                                                   HandleEventCallback(
                                                                                       [this]()
                                                                                       {
                                                                                           OnRefresh();
                                                                                           return true;
                                                                                       });
                                                                               }),
          fPreserveImageSpaceSelection(
              [this]()
              {
                  HandleEventCallback(
                      [this]()
                      {
                          OnPreserveSelectionRect();
                          return true;
                      });
              }),
          fSelectionRect(
              [this](const LLUtils::RectI32& rect, bool visible)
              {
                  HandleEventCallback(
                      [&]()
                      {
                          OnSelectionRectChanged(rect, visible);
                          return true;
                      });
              }),
          fVirtualStatusBar(&fLabelManager,
                            [this]()
                            {
                                HandleEventCallback(
                                    [this]()
                                    {
                                        OnLabelRefreshRequest();
                                        return true;
                                    });
                            }),
          fTimerSlideShow(platform), fSettingsReloadTimer(platform), fKeyBindingsReloadTimer(platform),
          fClipboardHelper(platform), fTimerNoActiveZoom(platform), fTimerNavigation(platform),
          fFreeType(std::make_unique<FreeType::FreeTypeConnector>()),
          fLabelManager(fFreeType.get(), fResources / "Fonts" / "CascadiaCode.ttf"), fContextMenuTimer(platform),
          fSequencerTimer(platform), fThumbnailAnimationTimer(platform), fLayoutSaveTimer(platform)

    {
        InitializePlatformState();
        fMouseInput = std::make_unique<ViewerMouseInput>(*this);
        fCommandController.SetResultSink([this](const LLUtils::native_string_type& message)
                                         { SetUserMessage(message); });

        // LLUtils::Exception::SetThrowErrorsInDebug(false);
        fMonitorSubscription = fMonitorProvider.Changed.Subscribe(
            std::bind(&Viewer::OnMonitorChanged, this, std::placeholders::_1));
    }

    void Viewer::OnLabelRefreshRequest()
    {
        fRefreshOperation.Queue();
    }

    void Viewer::OnMonitorChanged(const LWS::MonitorDesc& monitor)
    {
        fCurrentMonitorProperties = monitor;
        fLabelManager.SetContentScale(monitor.contentScale);

        // update the refresh rate.
        fRefreshRateTimes1000 = monitor.displayFrequency == 59 ? 59940 : monitor.displayFrequency * 1000;

        // DPI adjustment. The mouse generates movement events as district units.
        // To keep movement speed constant across several monitors in terms of distance,
        // DPI must be taken care into consideration.
        fDPIadjustmentFactor = {monitor.contentScale.x, monitor.contentScale.y};
    }

    // Update GPU-sized fallback and detail presentations from cached ImageState results.
    // This one-way update creates, updates or releases renderer registrations without
    // processing pixels or drawing a frame.
    void Viewer::UpdateMainRenderImages()
    {
        // Before renderer initialization, retain only CPU data and desired view state.
        if (!fRenderer)
            return;
        Renderer& renderer           = *fRenderer;
        const auto updateRenderImage = [&renderer](std::optional<RenderImage>& presentation,
                                                   const IMCodec::ImageSharedPtr& pixels,
                                                   const RenderImageProperties& properties)
        {
            // Discarded results release their registrations even when the next draw is deferred.
            if (!pixels)
                presentation.reset();
            else if (presentation)
            {
                // Reuse the registration identity. Unchanged pixels keep their upload revision.
                presentation->SetImage(pixels);
                presentation->SetProperties(properties);
            }
            else
                presentation.emplace(renderer.CreateImage(pixels, properties));
        };
        const auto presentation = fSession.fImageState.GetPresentation();
        const auto& fallback    = fSession.fImageState.GetRetainedImage(ImageProcessingStage::Downscaled);
        const bool showFallback = presentation.image == fallback;
        RenderImageProperties properties{
            // Screen-space detail crops add a scale-dependent crop offset after the base view offset
            // was rounded. Snap the final placement so high-frequency detail keeps a stable pixel phase.
            .position        = presentation.offset.Round(),
            .scale           = presentation.scale,
            .opacity         = 1.0,
            .visible         = showFallback,
            .filterType      = fSession.fImageFilter,
            .imageRenderMode = OIV::ImageRenderMode::MainImage,
        };
        // Keep hidden registrations for texture reuse. Their placement is refreshed when selected,
        // so only the visible layer needs its own transform during this update.
        updateRenderImage(fMainRenderImage, fallback, properties);
        properties.visible = !showFallback;
        updateRenderImage(fResampledRenderImage,
                          showFallback ? fSession.fImageState.GetCachedScreenSpaceImage() : presentation.image,
                          properties);
        fRenderViewParams.showGrid = fSession.fIsGridEnabled && presentation.canShowPixelGrid;
    }

    void Viewer::PresentPreparedFrame()
    {
        if (!fPresentationReady)
        {
            fPresentationPending = true;
        }
        else if (!fIsShuttingDown)
        {
            UpdateMainRenderImages();
            fLabelManager.Prepare(*fRenderer);
            fRenderer->SetViewParams(fRenderViewParams);
            fRenderer->Redraw();
        }
    }

    void Viewer::ResumePresentation()
    {
        fPresentationReady = true;
        if (std::exchange(fPresentationPending, false))
            PresentPreparedFrame();
    }

#ifdef LWS_HAS_WAYLAND_BACKEND
    void Viewer::QueueResizeFrame()
    {
        if (fResizeFrameRequestQueued)
            return;
        fResizeFrameRequestQueued = true;
        // Let any pending parent UI paint latch the canvas first. If the UI is unchanged,
        // request a frame using its existing buffer so animation can also advance during a pause.
        const auto result = fPlatform.PostTask(MakeSafeCallback([this]
        {
            fResizeFrameRequestQueued = false;
            if (fResizeInProgress)
                std::ignore = LWS::Wayland::RequestFrame(fWindow.GetWindow());
        }));
        if (result != LWS::Result::Success)
            fResizeFrameRequestQueued = false;
    }
#endif

    void Viewer::PerformRefresh()
    {
        using namespace std::chrono;

#ifdef LWS_HAS_WAYLAND_BACKEND
        if (fResizeInProgress)
        {
            fResizeRefreshPending = true;
            QueueResizeFrame();
            return;
        }
#endif
        const high_resolution_clock::time_point now = high_resolution_clock::now();
        const auto decision = FrameLimiterPolicy::Decide(EnableFrameLimiter, fRefreshTimer.GetEnabled(),
                                                         duration_cast<microseconds>(now - fLastRefreshTime).count(),
                                                         fRefreshRateTimes1000);

        switch (decision.action)
        {
            case FrameRefreshAction::RefreshNow:
                if (EnableFrameLimiter == true)
                    fRefreshTimer.Enable(false);

                PresentPreparedFrame();
                fLastRefreshTime = now;
                break;
            case FrameRefreshAction::ScheduleRefresh:
                fRefreshTimer.SetDueTime(static_cast<uint32_t>(decision.delayMs));
                fRefreshTimer.Enable(true);
                break;
            case FrameRefreshAction::None:
                break;
        }
    }

    void Viewer::OnRefresh()
    {
        PerformRefresh();
    }

    // callback from a too early refresh operation

    void Viewer::OnRefreshTimer()
    {
        using namespace std::chrono;
        PresentPreparedFrame();
        fLastRefreshTime = high_resolution_clock::now();
    }

    void Viewer::OnPreserveSelectionRect()
    {
        LoadImageSpaceSelection();
    }

    LWS::Handle Viewer::GetWindowHandle() const
    {
#ifdef LWS_HAS_WIN32_BACKEND
        return reinterpret_cast<LWS::Handle>(*LWS::Win32::GetHwnd(fWindow.GetWindow()));
#else
        return reinterpret_cast<LWS::Handle>(*LWS::Wayland::GetSurface(fWindow.GetWindow()));
#endif
    }

    void Viewer::UpdateTitle()
    {
        LLUtils::native_string_type title;
        if (fSession.fImageState.GetOpenedImage() != nullptr)
        {
            const ImageSource imageSource = fSession.fImageState.GetOpenedImage()->source;
            if (imageSource == ImageSource::File)
            {
                const auto& committedCurrentFile = fSession.fBrowseSessionController != nullptr
                                                       ? fSession.fBrowseSessionController->GetCommittedCurrentFile()
                                                       : LLUtils::native_string_type{};
                auto decomposedPath              = MessageFormatter::DecomposePath(
                    committedCurrentFile.empty() ? GetOpenedFileName() : committedCurrentFile);
                bool includeIndex   = false;
                size_t displayIndex = 0;
                size_t fileCount    = 0;
                if (GetAppActive() == true && fSession.fBrowseSessionController != nullptr)
                {
                    const auto& fileList = fSession.fBrowseSessionController->GetFolderFileList();
                    if (fileList.IsIndexValid(fileList.GetCurrentIndex()))
                    {
                        includeIndex = true;
                        displayIndex = fileList.GetCurrentIndex() + 1;
                        fileCount    = fileList.GetSize();
                    }
                }
                title = ViewerPresentationPolicy::FormatFileTitlePrefix(decomposedPath.fileName,
                                                                        decomposedPath.extension,
                                                                        decomposedPath.parentPath, includeIndex,
                                                                        displayIndex, fileCount);
            }
            else
                title = ViewerPresentationPolicy::FormatNonFileTitlePrefix(imageSource);
        }
        fWindow.SetTitle(ViewerPresentationPolicy::FormatTitle(title, LLUTILS_TEXT("OpenImageViewer")));
    }

    void Viewer::OnContextMenuTimer()
    {
        fContextMenuTimer.SetInterval(0);
        fMouseInput->Cancel();
        const auto* image = fSession.fImageState.GetOpenedImage();
        const bool isFile = image != nullptr && image->source == ImageSource::File;
        const auto command = [this](std::string label, std::string commandName, std::string args = {},
                                    bool enabled = true)
        {
            LWSUI::MenuItem item;
            item.label = std::move(label);
            item.enabled = enabled;
            item.action = [this, commandName = std::move(commandName), args = std::move(args)]
            {
                CommandRequestIntenal request;
                request.commandName = commandName;
                request.args = args;
                ExecuteCommandInternal(request);
            };
            return item;
        };
        fWindow.ShowCanvasContextMenu({command("Open", "cmd_open_file"),
                                       command("Open containing folder", "cmd_shell", "cmd=containingFolder", isFile),
                                       command("Open in new window", "cmd_shell", "cmd=newWindow"),
                                       command("Quit", "cmd_view_state", "type=quit")});
    }

    void Viewer::ApplyEditorSetting(const std::string& key, const std::string& value)
    {
        OnSettingChange(LLUtils::StringUtility::ToNativeString(key), LLUtils::StringUtility::ToNativeString(value));
    }

    void Viewer::ReportSettingsError(const std::string& message)
    {
        SetUserMessage(LLUtils::StringUtility::ToNativeString("Settings: " + message));
    }

    void Viewer::OnSettingChange(const LLUtils::native_string_type& key, const LLUtils::native_string_type& value)
    {
        if (fInterface.Apply(LLUtils::StringUtility::ConvertString<std::string>(key),
                             LLUtils::StringUtility::ConvertString<std::string>(value)))
        {
            ApplyInterface(false);
            UpdateWelcomeMessage();
        }
        else
            ApplySetting(AppSettingsPolicy::ParseAction(key, value));
    }

    void Viewer::ApplySetting(const AppSettingsPolicy::Action& action)
    {
        if (fSession.ApplySetting(action))
            return;
        switch (action.type)
        {
            case AppSettingsPolicy::ActionType::LogLevel:
                std::ignore = LLUtils::Logger::SetGlobalMinimumLevel(action.logLevel);
                break;
            case AppSettingsPolicy::ActionType::ScreenSpaceDelayMs:
                fScreenSpaceDelayMs = static_cast<uint32_t>(action.integralValue);
                QueueResampling();
                break;
            case AppSettingsPolicy::ActionType::ScreenSpaceWorkFactor:
                fSession.fImageState.SetScreenSpaceWorkFactor(action.floatValue);
                QueueResampling();
                break;
            case AppSettingsPolicy::ActionType::ScreenSpaceZoomTolerance:
                fSession.fImageState.SetScreenSpaceZoomTolerance(action.floatValue);
                QueueResampling();
                break;
            case AppSettingsPolicy::ActionType::ScreenSpacePixelBufferTargetBytes:
                fSession.fImageState.SetScreenSpacePixelBufferTargetBytes(static_cast<uint64_t>(action.integralValue));
                QueueResampling();
                break;
            case AppSettingsPolicy::ActionType::ScreenSpaceTexelThresholdPixels:
                fSession.fImageState.SetScreenSpaceTexelThresholdPixels(action.floatValue);
                QueueResampling();
                break;
            case AppSettingsPolicy::ActionType::SlideshowInterval:
                fSession.fSlideshowPolicy.SetIntervalMs(static_cast<uint32_t>(action.integralValue));
                if (fSession.fSlideshowPolicy.IsEnabled())
                    fTimerSlideShow.SetInterval(fSession.fSlideshowPolicy.GetTimerIntervalMs());
                break;
            case AppSettingsPolicy::ActionType::QuickBrowseDelay:
                fQuickBrowseDelay = static_cast<uint16_t>(action.integralValue);
                break;
            case AppSettingsPolicy::ActionType::MouseWheelZoomSensitivity:
                fAdaptiveWheelZoom = AdaptiveMotion(ZoomAmountPerWheelStep * action.floatValue, ZoomAccelerationFactor,
                                                    ZoomDecelerationFactor);
                break;
            case AppSettingsPolicy::ActionType::KeyboardZoomSensitivity:
                fAdaptiveKeyboardZoom = AdaptiveMotion(DefaultKeyboardZoomBaseStep * action.floatValue,
                                                       DefaultKeyboardZoomAcceleration, DefaultKeyboardZoomDeceleration);
                break;
            case AppSettingsPolicy::ActionType::InvertKeyboardPanning:
                fInvertKeyboardPanning = action.boolValue;
                break;
            case AppSettingsPolicy::ActionType::ThumbnailPadding:
                fThumbnailPadding = static_cast<size_t>(action.integralValue);
                fWindow.GetThumbnailControl().SetViewportPadding(fThumbnailPadding);
                if (fThumbnailPopoutControl)
                    fThumbnailPopoutControl->SetViewportPadding(fThumbnailPadding);
                break;
            case AppSettingsPolicy::ActionType::InfinitePanning:
                fInfinitePanning = action.boolValue;
                break;
            case AppSettingsPolicy::ActionType::ThumbnailCache:
                if (fSession.fImageResidencyCache)
                    fSession.fImageResidencyCache->SetThumbnailDiskCacheEnabled(action.boolValue);
                break;
            case AppSettingsPolicy::ActionType::ThumbnailAlphaBlending:
                fThumbnailAlphaBlending = action.boolValue;
                fWindow.GetThumbnailControl().SetAlphaBlending(fThumbnailAlphaBlending);
                if (fThumbnailPopoutControl)
                    fThumbnailPopoutControl->SetAlphaBlending(fThumbnailAlphaBlending);
                break;
            case AppSettingsPolicy::ActionType::ThumbnailMaxWidth:
            {
                const auto width = static_cast<uint32_t>(action.integralValue);
                if (width != fThumbnailMaxWidth)
                {
                    fThumbnailMaxWidth = width;
                    if (fSession.fImageResidencyCache)
                    {
                        fSession.fImageResidencyCache->SetThumbnailMaxWidth(width);
                        const auto& files = fWindow.GetThumbnailControl().Files();
                        for (const auto& file : files)
                            fSession.fImageResidencyCache->removeResidency(file,
                                                                           ImageResidencyCacheItemType::Thumbnail);
                    }
                    fThumbnailBitmaps.clear();
                    fThumbnailTasks.clear();
                    fWindow.GetThumbnailControl().ClearThumbnails();
                    if (fThumbnailPopoutControl)
                        fThumbnailPopoutControl->ClearThumbnails();
                    fThumbnailBackgroundDistance = 0;
                    if (fShowThumbnailPanel || fThumbnailPopoutWindow.IsVisible())
                        UpdateThumbnailRequests((fThumbnailPopoutWindow.IsVisible() && fThumbnailPopoutControl
                                                     ? fThumbnailPopoutControl
                                                     : &fWindow.GetThumbnailControl())
                                                    ->GetViewport());
                }
                break;
            }
            case AppSettingsPolicy::ActionType::ThumbnailMinZoom:
                fThumbnailMinimumZoom = static_cast<float>(action.integralValue);
                UpdateThumbnailZoomRange();
                break;
            case AppSettingsPolicy::ActionType::ThumbnailMaxZoom:
                fThumbnailMaximumZoom = static_cast<float>(action.integralValue);
                UpdateThumbnailZoomRange();
                break;
            case AppSettingsPolicy::ActionType::ThumbnailSmoothScroll:
                fThumbnailSmoothScroll = action.boolValue;
                fWindow.GetThumbnailControl().SetSmoothScroll(fThumbnailSmoothScroll);
                if (fThumbnailPopoutControl)
                    fThumbnailPopoutControl->SetSmoothScroll(fThumbnailSmoothScroll);
                break;
            case AppSettingsPolicy::ActionType::SidebarSmoothScroll:
                fWindow.GetImageControl().SetSmoothScroll(action.boolValue);
                break;
            case AppSettingsPolicy::ActionType::ThumbnailShowWhenEmpty:
                fShowThumbnailPanelWhenEmpty = action.boolValue;
                UpdateThumbnailPanelVisibility();
                break;
            case AppSettingsPolicy::ActionType::ThumbnailSnapToMain:
                fThumbnailSnapToMain = action.boolValue;
                if (!fThumbnailSnapToMain)
                    fThumbnailAttachmentRestorePending = false;
                UpdateThumbnailPopoutSnapping();
                break;
            case AppSettingsPolicy::ActionType::ThumbnailGenerateOffscreen:
                fGenerateOffscreenThumbnails = action.boolValue;
                fThumbnailBackgroundDistance = 0;
                if (fShowThumbnailPanel || fThumbnailPopoutWindow.IsVisible())
                    UpdateThumbnailRequests((fThumbnailPopoutWindow.IsVisible() && fThumbnailPopoutControl
                                                 ? fThumbnailPopoutControl
                                                 : &fWindow.GetThumbnailControl())
                                                ->GetViewport());
                break;
            case AppSettingsPolicy::ActionType::AnimationMinFrameInterval:
            case AppSettingsPolicy::ActionType::AnimationSlowFrameInterval:
            case AppSettingsPolicy::ActionType::AnimationSlowSpeedPercent:
            {
                auto settings = fSession.fSequencerPolicy.GetSettings();
                AppSettingsPolicy::StageAnimationSetting(action, settings);
                if (fSession.fSequencerPolicy.SetSettings(settings))
                    UpdateSequencerInterval();
                break;
            }
            case AppSettingsPolicy::ActionType::AutoScrollDeadZoneRadius:
                fAutoScroll->SetDeadZoneRadius(static_cast<int32_t>(action.integralValue));
                break;
            case AppSettingsPolicy::ActionType::AutoScrollSpeedFactorIn:
                fAutoScroll->SetSpeedFactorIn(action.floatValue);
                break;
            case AppSettingsPolicy::ActionType::AutoScrollSpeedFactorOut:
                fAutoScroll->SetSpeedFactorOut(action.floatValue);
                break;
            case AppSettingsPolicy::ActionType::AutoScrollSpeedFactorRange:
                fAutoScroll->SetSpeedFactorRange(static_cast<int32_t>(action.integralValue));
                break;
            case AppSettingsPolicy::ActionType::ResizeDialogThumbwheelStartSpeed:
                fResizeDialogThumbwheel.startSpeed = action.floatValue;
                break;
            case AppSettingsPolicy::ActionType::ResizeDialogThumbwheelMaximumSpeed:
                fResizeDialogThumbwheel.maximumSpeed = action.floatValue;
                break;
            case AppSettingsPolicy::ActionType::ResizeDialogThumbwheelAcceleration:
                fResizeDialogThumbwheel.acceleration = action.floatValue;
                break;
            case AppSettingsPolicy::ActionType::ResizeDialogThumbwheelDeadZone:
                fResizeDialogThumbwheel.deadZonePercent = action.floatValue;
                break;
            case AppSettingsPolicy::ActionType::ResizeDialogThumbwheelDragSensitivity:
                fResizeDialogThumbwheel.dragSensitivity = action.floatValue;
                break;
            case AppSettingsPolicy::ActionType::ResizeDialogThumbwheelFineModeMultiplier:
                fResizeDialogThumbwheel.fineModeMultiplier = action.floatValue;
                break;
            case AppSettingsPolicy::ActionType::AutoScrollMaxSpeed:
                fAutoScroll->SetMaxSpeed(static_cast<int32_t>(action.integralValue));
                break;
            case AppSettingsPolicy::ActionType::DeletedFileRemovalMode:
                fDeletedFileRemovalMode = action.deletedFileRemovalMode;
                break;
            case AppSettingsPolicy::ActionType::FileReloadMode:
                fFileReloadPolicy.SetMode(action.fileReloadMode);
                break;
            case AppSettingsPolicy::ActionType::ReloadSettingsFileIfChanged:
                SetSettingsReloadEnabled(action.boolValue);
                break;
            case AppSettingsPolicy::ActionType::BackgroundColor:
                fRenderer->SetBackgroundColor(action.backgroundColorIndex,
                                              LLUtils::Color::FromString(
                                                  LLUtils::StringUtility::ToAString(action.textValue)));
                fRefreshOperation.Queue();
                break;
            default:
                break;
        }
    }

    void Viewer::SetSettingsReloadEnabled(bool enabled)
    {
        if (fSession.fFileWatcher)
        {
            if (enabled && fSession.fConfigurationFolderID == 0)
                fSession.fConfigurationFolderID = fSession.fFileWatcher->AddFolder(
                    fSettingsFile.parent_path().native());
            else if (!enabled && fSession.fConfigurationFolderID != 0)
            {
                fSession.fFileWatcher->RemoveFolder(fSession.fConfigurationFolderID);
                fSession.fConfigurationFolderID = 0;
            }
        }
        else if (enabled && fSettingsReloadTimer.GetInterval() == 0)
        {
            std::error_code error;
            const auto modified = std::filesystem::last_write_time(fSettingsFile, error);
            fSettingsModified   = error ? std::nullopt : std::optional{modified};
            std::ignore         = fSettingsReloadTimer.SetTargetWindow(&fWindow.GetWindow());
            fSettingsReloadTimer.SetCallback(MakeSafeCallback(
                [this]
                {
                    std::error_code error;
                    const auto modified = std::filesystem::last_write_time(fSettingsFile, error);
                    if (!error && (!fSettingsModified || *fSettingsModified != modified))
                    {
                        fSettingsModified = modified;
                        LoadSettings(true);
                        if (fShell.settingsReloaded)
                            fShell.settingsReloaded();
                    }
                }));
            fSettingsReloadTimer.SetInterval(1000);
        }
        else if (!enabled)
        {
            fSettingsReloadTimer.SetInterval(0);
            fSettingsModified.reset();
        }
    }

    void Viewer::LoadSettings(bool reload)
    {
        const auto settings = ConfigurationLoader::LoadSettings(fSettingsFile);
        auto animation      = fSession.fSequencerPolicy.GetSettings();
        for (const auto& [key, value] : settings)
        {
            // Interface preferences are shared on disk, but should remain local to each running window.
            if (fInterface.Apply(key, value, reload))
                continue;
            const auto action = AppSettingsPolicy::ParseAction(LLUtils::StringUtility::ToNativeString(key),
                                                               LLUtils::StringUtility::ToNativeString(value));
            if (!AppSettingsPolicy::StageAnimationSetting(action, animation))
                ApplySetting(action);
        }
        fShowThumbnailPanel = fInterface.thumbnailPanel;
        UpdateThumbnailPanelVisibility();
        ApplyInterface(false);
        UpdateWelcomeMessage();
        // Limits depend on the whole set. Intermediate settings can otherwise clamp a speed
        // that is valid under the final values, and rearm the timer multiple times per reload.
        if (fSession.fSequencerPolicy.SetSettings(animation))
            UpdateSequencerInterval();
    }

    void Viewer::SetUserMessage(const LLUtils::native_string_type& message, GroupID groupID, MessageFlags groupFlags)
    {
        fMessageManager->SetUserMessage(groupID, groupFlags, message);
    }

    void Viewer::ShowImageInfo()
    {
        if (IsImageOpen())
        {
            fSession.RequestColorCount();

            LLUtils::native_string_type imageInfoString = MessageHelper::CreateImageInfoMessage(
                fSession.fImageState.GetOpenedImage(),
                fSession.fImageState.GetRetainedImage(ImageProcessingStage::Source), fDisplayTime,
                fSession.fImageState.GetNumUniqueColors(), fSession.fImageLoader.GetImageCodec());
            TextLabel* imageInfoText = fLabelManager.GetOrCreateTextLabel("imageInfo");

            imageInfoText->SetText(imageInfoString);
            imageInfoText->SetBackgroundColor(LLUtils::Color(0, 0, 0, 127));
            imageInfoText->SetFontSize(12);
            imageInfoText->SetOutlineWidth(2);
            imageInfoText->SetPosition({20, 60});

            if (imageInfoText->IsDirty())
                fRefreshOperation.Queue();
        }
    }

    void Viewer::ShowWelcomeMessage()
    {
        if (!fInterface.welcomeMessage || IsImageOpen())
        {
            UnloadWelcomeMessage();
            return;
        }

        TextLabel* welcomeMessage = fLabelManager.GetOrCreateTextLabel("welcomeMessage");
        welcomeMessage->SetText(
            LLUTILS_TEXT("<textcolor=#4a80e2>Welcome to <textcolor=#ff0000>O<textcolor=#00ff00>I<textcolor=#0000ff>V\n"
                         "<textcolor=#25bc25>Drag <textcolor=#4a80e2>here an image to start\n"
                         "Press <textcolor=#25bc25>F1<textcolor=#4a80e2> to show key bindings"));
        welcomeMessage->SetBackgroundColor(LLUtils::Color(0));
        welcomeMessage->SetOutlineWidth(3);

        UpdateWelcomeMessageLayout();
    }

    void Viewer::UpdateWelcomeMessage()
    {
        if (fIsInitializationComplete)
            ShowWelcomeMessage();
    }

    void Viewer::UpdateWelcomeMessageLayout()
    {
        using namespace LLUtils;
        if (TextLabel* welcomeMessage = fLabelManager.GetTextLabel("welcomeMessage"); welcomeMessage != nullptr)
        {
            constexpr uint16_t referenceFontSize = 44;
            constexpr uint16_t minimumFontSize   = 14;
            constexpr double canvasCoverage      = 0.9;

            const PointI32 dpi{
                static_cast<int32_t>(std::lround(fDPIadjustmentFactor.x * 96.0)),
                static_cast<int32_t>(std::lround(fDPIadjustmentFactor.y * 96.0)),
            };
            // Keep one high-quality raster per DPI. Resize by changing the image transform, not the font size:
            // FreeType measurement and glyph rasterization on every size event cause visible stalls on Linux.
            if (fWelcomeMessageReferenceSize == PointI32::Zero || fWelcomeMessageReferenceDPI != dpi)
            {
                welcomeMessage->SetFontSize(referenceFontSize);
                fWelcomeMessageReferenceSize = welcomeMessage->GetMetrics().pixelSize;
                fWelcomeMessageReferenceDPI  = dpi;
            }

            const LWS::PixelSize canvasSize = fWindow.GetCanvasPixelSize();
            const double fitScale           = std::min({
                1.0,
                canvasSize.x * canvasCoverage / fWelcomeMessageReferenceSize.x,
                canvasSize.y * canvasCoverage / fWelcomeMessageReferenceSize.y,
            });
            const bool isVisible = referenceFontSize * fitScale >= minimumFontSize;
            welcomeMessage->SetVisible(isVisible);
            if (isVisible)
            {
                welcomeMessage->SetScale({fitScale, fitScale});
                const PointI32 textSize{
                    static_cast<int32_t>(std::lround(fWelcomeMessageReferenceSize.x * fitScale)),
                    static_cast<int32_t>(std::lround(fWelcomeMessageReferenceSize.y * fitScale))};
                welcomeMessage->SetPosition(
                    static_cast<PointF64>((PointI32{canvasSize.x, canvasSize.y} - textSize) / 2));
            }

            if (welcomeMessage->IsDirty())
                fRefreshOperation.Queue();
        }
    }

    void Viewer::UnloadWelcomeMessage()
    {
        fLabelManager.Remove("welcomeMessage");
    }
}  // namespace OIV

namespace OIV
{
    void Viewer::CloseApplication(bool tray)
    {
        if (fShell.close)
            fShell.close(tray);
    }
    void Viewer::CMD_FileAssociations(const CommandManager::CommandRequest& request,
                                      CommandManager::CommandResult& result)
    {
        if (fShell.fileAssociations)
            fShell.fileAssociations(request, result);
    }
}  // namespace OIV
