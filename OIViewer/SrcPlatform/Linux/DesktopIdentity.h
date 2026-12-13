#pragma once

namespace OIV::Linux
{
    // Keep the desktop entry basename, Wayland app_id, and StatusNotifier application ID aligned.
    inline constexpr char WaylandAppId[] = "org.openimageviewer.OIViewer";
    inline constexpr const char* StatusNotifierId = WaylandAppId;
}
