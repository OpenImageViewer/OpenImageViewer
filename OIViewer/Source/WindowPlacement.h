#pragma once
#include <LWS/WindowPlacement.hpp>

namespace OIV
{
    struct SavedWindowPlacement
    {
        std::optional<LWS::Point> position;
        LWS::LogicalSize clientSize;
        double positionScale = 1.0;
    };

    SavedWindowPlacement CaptureWindowPlacement(const LWS::Window& window, double fallbackPositionScale = 1.0);

    // Restores saved logical client geometry, converting the saved screen position across DPI changes.
    // The request form permits restoring only the position without replaying a client-size change.
    LWS::Result RestoreWindowPlacement(LWS::Window& window, const LWS::WindowPlacementRequest& placement,
                                       double savedPositionScale = 1.0);
    // Absolute window bounds are platform-specific; unsupported platforms conservatively report visible.
    bool IsWindowAtLeastHalfVisibleOnWorkArea(LWS::Window& window);

}  // namespace OIV
