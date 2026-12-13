#include "ViewerApplication.h"
#include "ViewerApplicationPlatformState.h"

#include <exception>
#include <utility>

namespace OIV
{
    void ViewerApplication::InitializeNotificationIcons()
    {
        const std::weak_ptr<int> lifetime = fTrayLifetime;
        try
        {
            fNativeWindowState->notificationItem = std::make_unique<StatusNotifierItem>(
                fPlatform, fViewer.fWindow.ApplicationIcon(),
                [this, lifetime](std::string activationToken)
                {
                    if (!lifetime.expired())
                        OnNotificationIcon({LWS::NotificationIconGroup::NotificationIconAction::Select},
                                           std::move(activationToken));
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

    LWS::Handle ViewerApplication::FindTrayBarWindow()
    {
        return 0;
    }

    void ViewerApplication::InitializeShellState()
    {
        fNativeWindowState = std::make_unique<NativeWindowState>();
    }
}  // namespace OIV
