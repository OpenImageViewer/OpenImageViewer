#include "MonitorProvider.h"

#include <LWS/Window.hpp>

namespace OIV
{
    void MonitorProvider::UpdateFromWindow(LWS::Window& window)
    {
        const auto monitor     = window.GetCurrentMonitorInfo();
        const auto rectChanged = [](const auto& left, const auto& right)
        {
            return left.GetCorner(LLUtils::TopLeft) != right.GetCorner(LLUtils::TopLeft) ||
                   left.GetCorner(LLUtils::BottomRight) != right.GetCorner(LLUtils::BottomRight);
        };
        if (monitor &&
            (monitor->handle != fMonitorDesc.handle || monitor->deviceName != fMonitorDesc.deviceName ||
             rectChanged(monitor->monitorRect, fMonitorDesc.monitorRect) ||
             rectChanged(monitor->workRect, fMonitorDesc.workRect) ||
             monitor->contentScale != fMonitorDesc.contentScale || monitor->pixelSize.x != fMonitorDesc.pixelSize.x ||
             monitor->pixelSize.y != fMonitorDesc.pixelSize.y ||
             monitor->displayFrequency != fMonitorDesc.displayFrequency || monitor->primary != fMonitorDesc.primary))
        {
            fMonitorDesc = *monitor;
            Changed.Raise(fMonitorDesc);
        }
    }
}  // namespace OIV
