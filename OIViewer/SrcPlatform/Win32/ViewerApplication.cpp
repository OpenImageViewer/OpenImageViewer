#include "ViewerApplication.h"
#include "ViewerApplicationPlatformState.h"

#include "FileWatcherWin32.h"
#include "Resource.h"

#include <LLUtils/Exception.h>
#include <LLUtils/PlatformUtility.h>
#include <OIVAppCore/ViewCommandPolicy.h>
#include <OIVAppCore/ShellIntegrationHelper.h>

#include <Windows.h>

#include <LWS/Win32/WindowExtensions.hpp>

#include <cmath>

namespace OIV
{
    void ViewerApplication::InitializeNotificationIcons()
    {
        using Action            = LWS::NotificationIconGroup::NotificationIconAction;
        using TrayCommand       = NativeWindowState::TrayCommand;
        auto& native            = *fNativeWindowState;
        native.notificationMenu = std::make_shared<ContextMenu<TrayCommand>>(fViewer.fWindow.GetWindow());
        native.notificationMenu->AddItem(LLUTILS_TEXT("Quit"), TrayCommand::Quit);
        const auto iconId = native.notificationIcons.AddIconResource(IDI_APP_ICON, LLUTILS_TEXT("Open Image Viewer"));
        fNativeWindowState->notificationSubscription =
            fNativeWindowState->notificationIcons.OnNotificationIconEvent.Subscribe(
                [this, iconId](LWS::NotificationIconGroup::NotificationIconEventArgs args)
                {
                    if (fViewer.fIsShuttingDown)
                        return;
                    if (args.action == Action::None)
                    {
                        LL_EXCEPTION_UNEXPECTED_VALUE;
                        return;
                    }
                    auto& window = fViewer.fWindow.GetWindow();
                    if (!window.IsVisible() || window.GetReportedShowState() == LWS::WindowShowState::Minimized)
                    {
                        std::ignore = fViewer.fWindow.SetVisible(true);
                        std::ignore = window.RequestShowState(LWS::WindowShowState::Restored);
                        std::ignore = window.RequestActivation();
                        return;
                    }
                    if (args.action == Action::Select)
                    {
                        std::ignore = window.SetVisible(false);
                        return;
                    }
                    if (args.action != Action::ContextMenu)
                        return;

                    // TrackPopupMenu pumps messages, so keep the menu alive through reentrant shutdown.
                    const auto menu = fNativeWindowState->notificationMenu;
                    if (!menu)
                        return;
                    const auto rect   = fNativeWindowState->notificationIcons.GetIconRect(iconId);
                    const auto anchor = ShellIntegrationHelper::TrayContextMenuPosition(rect);
                    std::ignore       = window.RequestActivation();
                    const auto* item  = menu->Show(anchor.x, anchor.y, AlignmentHorizontal::Right,
                                                   AlignmentVertical::Bottom);
                    if (!fViewer.fIsShuttingDown && item && item->userData == TrayCommand::Quit)
                    {
                        Viewer::CommandRequestIntenal request;
                        request.commandName = "cmd_view_state";
                        request.args        = "type=quit";
                        fViewer.ExecuteCommandInternal(request);
                    }
                });
    }

    void ViewerApplication::ShutdownNotificationIcons()
    {
        if (fNativeWindowState)
        {
            fNativeWindowState->notificationSubscription.Unsubscribe();
            fNativeWindowState->notificationMenu.reset();
        }
    }

    bool ViewerApplication::CanUseTray() const
    {
        return fPlatform.Supports(LWS::PlatformFeature::NotificationIcon).value_or(false);
    }

    void ViewerApplication::MinimizeViewer()
    {
        std::ignore = fViewer.fWindow.GetWindow().RequestShowState(LWS::WindowShowState::Minimized);
    }

    void ViewerApplication::UpdateTrayViewState(const TrayViewState&) {}

    LWS::Handle ViewerApplication::FindTrayBarWindow()
    {
        HWND nextChild = nullptr;
        do
        {
            nextChild = FindWindowEx(nullptr, nextChild, nullptr, nullptr);
        } while (nextChild != nullptr && !MainWindow::GetIsTrayWindow(reinterpret_cast<LWS::Handle>(nextChild)));
        return reinterpret_cast<LWS::Handle>(nextChild);
    }

    void ViewerApplication::InitializeShellState()
    {
        fNativeWindowState = std::make_unique<NativeWindowState>(fPlatform);
    }
}  // namespace OIV
