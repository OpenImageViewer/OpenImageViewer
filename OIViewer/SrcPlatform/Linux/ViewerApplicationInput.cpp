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
        if (closeToTray && CanUseTray())
            fViewer.HideThumbnailPopoutForMainWindow(Viewer::ThumbnailHideReason::Tray);
        std::ignore = Linux::TrayWindowController::Close(fViewer.fWindow.GetWindow(), closeToTray, CanUseTray(),
                                                         [this] { fPlatform.RequestQuit(); });
    }
}  // namespace OIV
