#pragma once

#include <WindowPlacement.h>

#include <LWS/Platform.hpp>

#include <optional>
#include <vector>

namespace OIV::Win32
{
    std::optional<LWS::Point> ResolveMaximizedStartupPosition(const std::vector<LWS::MonitorDesc>& monitors,
                                                              const SavedWindowPlacement& placement);
}
