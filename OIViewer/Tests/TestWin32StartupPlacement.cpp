#include <catch2/catch_test_macros.hpp>

#ifdef _WIN32
    #include "StartupPlacement.h"

TEST_CASE("Maximized startup placement resolves saved positions against monitor work areas", "[win32][placement]")
{
    const std::vector<LWS::MonitorDesc> monitors{
        {.handle = 1,
         .deviceName = LLUTILS_TEXT("primary"),
         .monitorRect = {{0, 0}, {1920, 1080}},
         .workRect = {{0, 0}, {1920, 1040}},
         .contentScale = {1.5, 1.5},
         .pixelSize = {1920, 1080},
         .primary = true},
        {.handle = 2,
         .deviceName = LLUTILS_TEXT("secondary"),
         .monitorRect = {{1920, 0}, {3840, 2160}},
         .workRect = {{1920, 0}, {3840, 2120}},
         .contentScale = {2.0, 2.0},
         .pixelSize = {1920, 2160}}};

    SECTION("positions on the primary monitor are converted from saved to system DPI")
    {
        const OIV::SavedWindowPlacement placement{LWS::Point{640, 360}, {720, 520}, 1.5};
        CHECK(OIV::Win32::ResolveMaximizedStartupPosition(monitors, placement) == LWS::Point{640, 360});
    }

    SECTION("positions on a secondary monitor use system DPI for creation")
    {
        const OIV::SavedWindowPlacement placement{LWS::Point{1200, 400}, {720, 520}, 2.0};
        CHECK(OIV::Win32::ResolveMaximizedStartupPosition(monitors, placement) == LWS::Point{1600, 533});
    }

    SECTION("a missing saved position cannot target a monitor")
    {
        const OIV::SavedWindowPlacement placement{{}, {720, 520}, 1.0};
        CHECK_FALSE(OIV::Win32::ResolveMaximizedStartupPosition(monitors, placement));
    }

    SECTION("invalid saved scales cannot target a monitor")
    {
        for (const double scale : {0.0, -1.0})
        {
            const OIV::SavedWindowPlacement placement{LWS::Point{640, 360}, {720, 520}, scale};
            CHECK_FALSE(OIV::Win32::ResolveMaximizedStartupPosition(monitors, placement));
        }
    }

    SECTION("a saved position outside all current work areas cannot target a monitor")
    {
        const OIV::SavedWindowPlacement placement{LWS::Point{-10000, -10000}, {720, 520}, 1.0};
        CHECK_FALSE(OIV::Win32::ResolveMaximizedStartupPosition(monitors, placement));
    }

    SECTION("missing primary monitor metadata cannot resolve creation coordinates")
    {
        auto withoutPrimary = monitors;
        withoutPrimary[0].primary = false;
        const OIV::SavedWindowPlacement placement{LWS::Point{640, 360}, {720, 520}, 1.5};
        CHECK_FALSE(OIV::Win32::ResolveMaximizedStartupPosition(withoutPrimary, placement));
        CHECK_FALSE(OIV::Win32::ResolveMaximizedStartupPosition({}, placement));
    }

    SECTION("invalid primary scale cannot resolve creation coordinates")
    {
        auto invalidPrimary = monitors;
        invalidPrimary[0].contentScale.x = 0.75;
        const OIV::SavedWindowPlacement placement{LWS::Point{640, 360}, {720, 520}, 1.5};
        CHECK_FALSE(OIV::Win32::ResolveMaximizedStartupPosition(invalidPrimary, placement));
    }
}
#endif
