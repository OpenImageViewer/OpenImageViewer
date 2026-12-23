#if defined(LWS_HAS_WAYLAND_BACKEND)
#include <catch2/catch_test_macros.hpp>
#include "Viewer.h"
#include "ViewerResources.h"
#include <LWS/Timer.hpp>
#include <OIVAppCore/UserStorage.h>
#include <OIVAppCore/ViewerSession.h>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <unistd.h>

namespace
{
    struct TemporaryProfile
    {
        std::filesystem::path path = std::filesystem::temp_directory_path() /
                                     ("oiv-wayland-size-test-" + std::to_string(getpid()));

        ~TemporaryProfile()
        {
            std::error_code ignored;
            std::filesystem::remove_all(path, ignored);
        }
    };

    bool Near(int32_t actual, int32_t expected)
    {
        return std::abs(actual - expected) <= 2;
    }
}  // namespace

TEST_CASE("Wayland window-size commands survive maximized and fullscreen restore",
          "[oiviewer][wayland][integration][window]")
{
    if (!std::getenv("OIV_RUN_WAYLAND_INTEGRATION_TESTS"))
        SKIP("Set OIV_RUN_WAYLAND_INTEGRATION_TESTS=1 to open a real Wayland viewer window");
    if (!std::getenv("WAYLAND_DISPLAY") || !std::getenv("XDG_RUNTIME_DIR"))
        SKIP("Wayland display is not available");

    LWS::PlatformContext platform;
    REQUIRE(platform.Init({.backend = LWS::BackendId::Wayland}) == LWS::Result::Success);
    const auto monitor = platform.GetPrimaryMonitor(true);
    REQUIRE(monitor.has_value());

    TemporaryProfile profile;
    const OIV::UserDirectories directories{.config = profile.path / "config",
                                           .state  = profile.path / "state",
                                           .cache  = profile.path / "cache"};
    OIV::ViewerSession session;
    {
        OIV::Viewer viewer(platform, session, directories, OIV::ResolveViewerResources(directories), {});
        const OIV::RendererOptions renderer{.renderer = OIV::RendererType::OpenGL};
        REQUIRE_NOTHROW(viewer.Init({}, renderer, {.clientSize = {800, 600}, .visible = true}));

        const auto monitorWidth = monitor->monitorRect.GetWidth();
        const auto monitorHeight = monitor->monitorRect.GetHeight();
        const LWS::LogicalSize quarterSize{int32_t(std::lround(monitorWidth * 0.25)),
                                           int32_t(std::lround(monitorHeight * 0.25))};
        const LWS::LogicalSize halfSize{int32_t(std::lround(monitorWidth * 0.5)),
                                        int32_t(std::lround(monitorHeight * 0.5))};

        enum class Phase
        {
            WaitingForMaximize,
            WaitingForQuarterSize,
            WaitingForFullscreen,
            WaitingForHalfSize,
            Finished
        };
        Phase phase = Phase::WaitingForMaximize;
        bool timedOut{};
        std::string commandError;

        LWS::Timer timeout(platform);
        REQUIRE(timeout.SetTargetWindow(&viewer.GetWindow().GetWindow()) == LWS::Result::Success);
        timeout.SetCallback(
            [&]
            {
                timedOut = true;
                platform.RequestQuit();
            });
        timeout.SetInterval(12000);

        auto windowEvents = viewer.GetWindow().GetWindow().Listen(
            [&](const LWS::AnyEvent& event)
            {
                if (phase == Phase::WaitingForMaximize)
                {
                    if (const auto* state = std::get_if<LWS::EventShowStateChanged>(&event);
                        state && state->state == LWS::WindowShowState::Maximized)
                    {
                        if (!viewer.ExecutePredefinedCommand("WindowSizeX1/4"))
                            commandError = "WindowSizeX1/4 was not found";
                        else
                            phase = Phase::WaitingForQuarterSize;
                    }
                }
                else if (phase == Phase::WaitingForQuarterSize)
                {
                    if (const auto* size = std::get_if<LWS::EventClientAreaSizeChanged>(&event);
                        size && viewer.GetWindow().GetWindowMode() == LWS::WindowMode::Windowed &&
                        viewer.GetWindow().GetWindow().GetReportedShowState() == LWS::WindowShowState::Restored &&
                        Near(size->size.logical.x, quarterSize.x) && Near(size->size.logical.y, quarterSize.y))
                    {
                        if (!viewer.ExecutePredefinedCommand("WindowSizeFullScreen"))
                            commandError = "WindowSizeFullScreen was not found";
                        else
                            phase = Phase::WaitingForFullscreen;
                    }
                }
                else if (phase == Phase::WaitingForFullscreen)
                {
                    if (const auto* size = std::get_if<LWS::EventClientAreaSizeChanged>(&event);
                        size && viewer.GetWindow().GetWindowMode() == LWS::WindowMode::Fullscreen &&
                        size->size.logical.x >= monitorWidth * 0.75 && size->size.logical.y >= monitorHeight * 0.75)
                    {
                        if (!viewer.ExecutePredefinedCommand("WindowSizeX1/2"))
                            commandError = "WindowSizeX1/2 was not found";
                        else
                            phase = Phase::WaitingForHalfSize;
                    }
                }
                else if (phase == Phase::WaitingForHalfSize)
                {
                    if (const auto* size = std::get_if<LWS::EventClientAreaSizeChanged>(&event);
                        size && viewer.GetWindow().GetWindowMode() == LWS::WindowMode::Windowed &&
                        viewer.GetWindow().GetWindow().GetReportedShowState() == LWS::WindowShowState::Restored &&
                        Near(size->size.logical.x, halfSize.x) && Near(size->size.logical.y, halfSize.y))
                    {
                        phase = Phase::Finished;
                        platform.RequestQuit();
                    }
                }
                return LWS::EventResponse::Unhandled;
            });
        REQUIRE(windowEvents);
        REQUIRE(viewer.ExecutePredefinedCommand("WindowSizeX1"));

        CHECK(platform.RunMessageLoop() == LWS::LoopResult::Quit);
        CHECK_FALSE(timedOut);
        CHECK(commandError.empty());
        CHECK(phase == Phase::Finished);
    }
    CHECK(platform.Shutdown() == LWS::Result::Success);
}
#endif
