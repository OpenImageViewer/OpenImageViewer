#pragma once

namespace OIV::Linux
{
    // Wayland taskbars may resolve icons through the app_id's desktop entry, so each build flavor needs its own
    // identity when several OIViewer variants are installed or registered at once.
#if OIV_OFFICIAL_BUILD
    inline constexpr char WaylandAppId[] = "org.openimageviewer.OIViewer";
#elif defined(_DEBUG)
    inline constexpr char WaylandAppId[] = "org.openimageviewer.OIViewer.Debug";
#else
    inline constexpr char WaylandAppId[] = "org.openimageviewer.OIViewer.Release";
#endif
    inline constexpr const char* StatusNotifierId = WaylandAppId;
}
