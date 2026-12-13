#if defined(LWS_HAS_WAYLAND_BACKEND)
#include <catch2/catch_test_macros.hpp>
#include "WaylandWindowSizeRequest.h"

TEST_CASE("Wayland reapplies a window size when restore configures the previous size", "[oiviewer][wayland][window]")
{
    OIV::WaylandWindowSizeRequest request;
    request.Set({800, 600});

    SECTION("A size configure before restore does not consume the request")
    {
        CHECK_FALSE(request.OnClientAreaSizeChanged(LWS::WindowMode::Windowed, LWS::WindowShowState::Maximized,
                                                    {1920, 1080}));
        CHECK(request.IsPending());

        CHECK((request.OnClientAreaSizeChanged(LWS::WindowMode::Windowed, LWS::WindowShowState::Restored,
                                               {1920, 1080}) == LWS::LogicalSize{800, 600}));
        CHECK_FALSE(request.IsPending());
        CHECK_FALSE(request.OnClientAreaSizeChanged(LWS::WindowMode::Windowed, LWS::WindowShowState::Restored,
                                                    {1920, 1080}));
    }

    SECTION("The compositor's matching size consumes the request without another placement")
    {
        CHECK_FALSE(request.OnClientAreaSizeChanged(LWS::WindowMode::Windowed, LWS::WindowShowState::Restored,
                                                    {800, 600}));
        CHECK_FALSE(request.IsPending());
    }

    SECTION("A newer window-size command replaces the pending request")
    {
        request.Set({1024, 768});
        CHECK((request.OnClientAreaSizeChanged(LWS::WindowMode::Windowed, LWS::WindowShowState::Restored,
                                               {1920, 1080}) == LWS::LogicalSize{1024, 768}));
        CHECK_FALSE(request.IsPending());
    }

    SECTION("A fullscreen configure does not consume a windowed size request")
    {
        CHECK_FALSE(request.OnClientAreaSizeChanged(LWS::WindowMode::Fullscreen, LWS::WindowShowState::Restored,
                                                    {1920, 1080}));
        CHECK(request.IsPending());
    }
}
#endif
