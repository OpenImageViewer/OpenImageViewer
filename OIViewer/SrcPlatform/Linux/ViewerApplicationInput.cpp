#include "ViewerApplication.h"

#include <LWS/Platform.hpp>

#include "ViewerApplicationPlatformState.h"
#include "ViewerMouseInput.h"
#include "TrayWindowController.h"

#include <OIVAppCore/ConfigurationLoader.h>

namespace OIV
{
    void ViewerApplication::CloseApplication(bool closeToTray)
    {
        const bool trayAvailable = fNativeWindowState && fNativeWindowState->notificationItem &&
                                   fNativeWindowState->notificationItem->IsAvailable();
        std::ignore = Linux::TrayWindowController::Close(fViewer.fWindow.GetWindow(), closeToTray, trayAvailable,
                                                         [this] { fPlatform.RequestQuit(); });
    }
}  // namespace OIV
