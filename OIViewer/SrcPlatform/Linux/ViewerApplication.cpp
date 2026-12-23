#include "ViewerApplication.h"
#include "ViewerApplicationPlatformState.h"
#include "TrayWindowController.h"

#include <exception>
#include <utility>

namespace OIV
{
    void ViewerApplication::InitializeNotificationIcons()
    {
        try
        {
            fNativeWindowState->trayLifetime     = std::make_shared<int>(0);
            const std::weak_ptr<int> lifetime    = fNativeWindowState->trayLifetime;
            fNativeWindowState->notificationItem = std::make_unique<StatusNotifierItem>(
                fPlatform, fViewer.fWindow.ApplicationIcon(),
                [this, lifetime](std::string activationToken)
                {
                    if (!lifetime.expired() && !fViewer.fIsShuttingDown)
                    {
                        auto& window = fViewer.fWindow.GetWindow();
                        fViewer.HideThumbnailPopoutForMainWindow(Viewer::ThumbnailHideReason::Tray);
                        if (Linux::TrayWindowController::ToggleVisibility(window, activationToken))
                            fViewer.ShowThumbnailPopout();
                    }
                },
                [this, lifetime]
                {
                    if (!lifetime.expired() && !fViewer.fIsShuttingDown)
                        CloseApplication(false);
                },
                [this, lifetime](TrayMenuAction action)
                {
                    if (lifetime.expired() || fViewer.fIsShuttingDown)
                        return;
                    if (action == TrayMenuAction::MinimizeToTray)
                    {
                        CloseApplication(true);
                        return;
                    }
                    Viewer::CommandRequestIntenal request;
                    request.commandName = "cmd_view_state";
                    switch (action)
                    {
                        case TrayMenuAction::ToggleGrid:
                            request.args = "type=grid";
                            break;
                        case TrayMenuAction::ToggleFullScreen:
                            request.args = "type=toggleFullScreen";
                            break;
                        case TrayMenuAction::ToggleSlideShow:
                            request.args = "type=slideShow";
                            break;
                        case TrayMenuAction::MinimizeToTray:
                            return;
                    }
                    fViewer.ExecuteCommandInternal(request);
                },
                [this, lifetime](bool)
                {
                    if (!lifetime.expired() && fViewer.fWindow.GetWindow().IsCreated())
                        fViewer.fWindow.RefreshMenu();
                });
            fViewer.NotifyTrayViewStateChanged();
        }
        catch (const std::exception&)
        {
            // Tray support is optional and must not prevent the viewer from starting.
        }
    }

    void ViewerApplication::ShutdownNotificationIcons()
    {
        // D-Bus callbacks may already be posted to the UI loop when the item is destroyed.
        if (fNativeWindowState)
        {
            fNativeWindowState->trayLifetime.reset();
            fNativeWindowState->notificationItem.reset();
        }
    }

    bool ViewerApplication::CanUseTray() const
    {
        return fNativeWindowState && fNativeWindowState->notificationItem &&
               fNativeWindowState->notificationItem->IsAvailable();
    }

    void ViewerApplication::MinimizeViewer()
    {
        if (CanUseTray())
        {
            fViewer.HideThumbnailPopoutForMainWindow(Viewer::ThumbnailHideReason::Tray);
            std::ignore = fViewer.fWindow.SetVisible(false);
        }
        else if (fViewer.MinimizeWithThumbnailPopout())
            return;
        else
            std::ignore = fViewer.fWindow.GetWindow().RequestShowState(LWS::WindowShowState::Minimized);
    }

    void ViewerApplication::UpdateTrayViewState(const TrayViewState& state)
    {
        if (fNativeWindowState && fNativeWindowState->notificationItem)
            fNativeWindowState->notificationItem->UpdateViewState(state);
    }

    LWS::Handle ViewerApplication::FindTrayBarWindow()
    {
        return 0;
    }

    void ViewerApplication::InitializeShellState()
    {
        fNativeWindowState = std::make_unique<NativeWindowState>();
    }
}  // namespace OIV
