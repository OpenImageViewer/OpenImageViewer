#include "ViewerApplication.h"
#include <LLUtils/Exception.h>
#include <OIVAppCore/ShellIntegrationHelper.h>
#ifdef OIVIEWER_PLATFORM_LINUX
    #include "TrayWindowController.h"
#endif

namespace OIV
{
    void ViewerApplication::OnNotificationIcon(LWS::NotificationIconGroup::NotificationIconEventArgs args,
                                               std::string activationToken)
    {
        if (fViewer.fIsShuttingDown)
            return;
#ifdef LWS_HAS_WIN32_BACKEND
        const auto requestActivation = [&]
        {
            if (activationToken.empty())
                std::ignore = fViewer.fWindow.GetWindow().RequestActivation();
            else
                std::ignore = fViewer.fWindow.GetWindow().RequestActivation(activationToken);
        };
#endif
        switch (args.action)
        {
            case LWS::NotificationIconGroup::NotificationIconAction::Select:
#ifdef OIVIEWER_PLATFORM_LINUX
                Linux::TrayWindowController::ToggleVisibility(fViewer.fWindow.GetWindow(), activationToken);
#else
                if (!fViewer.fWindow.GetWindow().IsVisible() ||
                    fViewer.fWindow.GetWindow().GetShowState() == LWS::WindowShowState::Minimized)
                {
                    // Map the viewer before requesting activation of its surface.
                    std::ignore = fViewer.fWindow.SetVisible(true);
                    std::ignore = fViewer.fWindow.GetWindow().RequestShowState(LWS::WindowShowState::Restored);
                    requestActivation();
                }
                else
                {
                    std::ignore = fViewer.fWindow.GetWindow().SetVisible(false);
                }
#endif
                break;
            case LWS::NotificationIconGroup::NotificationIconAction::ContextMenu:
#ifdef LWS_HAS_WIN32_BACKEND
            {
                if (!fViewer.fWindow.GetWindow().IsVisible() ||
                    fViewer.fWindow.GetWindow().GetShowState() == LWS::WindowShowState::Minimized)
                {
                    std::ignore = fViewer.fWindow.SetVisible(true);
                    std::ignore = fViewer.fWindow.GetWindow().RequestShowState(LWS::WindowShowState::Restored);
                    requestActivation();
                    break;
                }
                auto rect       = GetNotificationIconRect(fNotificationIconID);
                auto bottomLeft = ShellIntegrationHelper::TrayContextMenuPosition(rect);

                requestActivation();
                auto chosenItem = fNotificationContextMenu->Show(bottomLeft.x, bottomLeft.y, AlignmentHorizontal::Right,
                                                                 AlignmentVertical::Bottom);
                if (chosenItem != nullptr)
                {
                    Viewer::CommandRequestIntenal request;
                    request.commandName = "cmd_view_state";
                    request.args = ShellIntegrationHelper::ViewCommandArgsFromTrayItem(chosenItem->itemDisplayName);
                    fViewer.ExecuteCommandInternal(request);
                }
            }
#endif
            break;
            case LWS::NotificationIconGroup::NotificationIconAction::None:
                LL_EXCEPTION_UNEXPECTED_VALUE;
                break;
        }
    }
}  // namespace OIV
