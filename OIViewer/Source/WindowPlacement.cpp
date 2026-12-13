#include "WindowPlacement.h"
#include <algorithm>
#include <limits>
#include <cmath>
#ifdef LWS_HAS_WIN32_BACKEND
    #include <LWS/Win32/WindowExtensions.hpp>
#endif

namespace OIV
{
    SavedWindowPlacement CaptureWindowPlacement(const LWS::Window& window, double fallbackPositionScale)
    {
        const auto placement = window.GetPlacement();
        double scale         = fallbackPositionScale;
#ifdef LWS_HAS_WIN32_BACKEND
        if (const auto dpi = LWS::Win32::GetDpi(window); dpi && *dpi != 0)
            scale = *dpi / 96.0;
#endif
        return {placement.position, placement.clientSize, scale};
    }

    LWS::Result RestoreWindowPlacement(LWS::Window& window, const LWS::WindowPlacementRequest& placement,
                                       double savedPositionScale)
    {
        auto request = placement;
#ifdef LWS_HAS_WIN32_BACKEND
        if (placement.position)
        {
            auto position = *placement.position;
            if (const auto dpi = LWS::Win32::GetDpi(window); dpi && *dpi != 0 && std::isfinite(savedPositionScale) &&
                savedPositionScale > 0)
            {
                const double currentScale = *dpi / 96.0;
                const auto convert = [savedPositionScale, currentScale](int32_t coordinate)
                {
                    const double logical = std::round(coordinate * savedPositionScale / currentScale);
                    return static_cast<int32_t>(std::clamp(logical, double(std::numeric_limits<int32_t>::min()),
                                                           double(std::numeric_limits<int32_t>::max())));
                };
                position = {convert(position.x), convert(position.y)};
            }
            request.position = position;
        }
#else
        // Other backends do not support absolute placement; preserve their prior size-only behavior.
        request.position.reset();
        (void)savedPositionScale;
#endif
        return window.RequestPlacement(request);
    }

    bool IsWindowAtLeastHalfVisibleOnWorkArea(LWS::Window& window)
    {
        const auto bounds   = window.GetScreenBounds();
        const auto monitors = window.GetPlatformContext().GetMonitors(true);
        if (!bounds || !monitors || monitors->empty())
            return true;

        const auto first     = bounds->GetCorner(LLUtils::TopLeft);
        const auto last      = bounds->GetCorner(LLUtils::BottomRight);
        const int64_t width  = int64_t(last.x) - first.x;
        const int64_t height = int64_t(last.y) - first.y;
        if (width <= 0 || height <= 0)
            return true;

        const int64_t windowArea = width * height;
        int64_t visibleArea{};
        for (const auto& monitor : *monitors)
        {
            const auto workFirst        = monitor.workRect.GetCorner(LLUtils::TopLeft);
            const auto workLast         = monitor.workRect.GetCorner(LLUtils::BottomRight);
            const int64_t overlapWidth  = std::max<int64_t>(0, std::min<int64_t>(last.x, workLast.x) -
                                                                   std::max<int64_t>(first.x, workFirst.x));
            const int64_t overlapHeight = std::max<int64_t>(0, std::min<int64_t>(last.y, workLast.y) -
                                                                   std::max<int64_t>(first.y, workFirst.y));
            visibleArea                 = std::max(visibleArea, overlapWidth * overlapHeight);
        }
        return visibleArea >= (windowArea + 1) / 2;
    }

}  // namespace OIV
