#include <catch2/catch_test_macros.hpp>

#ifdef _WIN32
    #include "Viewer.h"

    #include <LWS/Win32/Platform.hpp>
    #include <chrono>
    #include <filesystem>
    #include <fstream>

namespace OIV
{
    struct ViewerSettingsReloadTestAccess
    {
        static InterfacePreferences GetInterface(const Viewer& viewer) { return viewer.fInterface; }
        static uint16_t GetQuickBrowseDelay(const Viewer& viewer) { return viewer.fQuickBrowseDelay; }
        static void Reload(Viewer& viewer) { viewer.LoadSettings(true); }
    };
}  // namespace OIV

TEST_CASE("Viewer settings reload keeps every interface preference local", "[win32][settings]")
{
    REQUIRE(LWS::Win32::BootstrapProcess() == LWS::Result::Success);
    LWS::PlatformContext platform;
    REQUIRE(platform.Init({.backend = LWS::BackendId::Win32}) == LWS::Result::Success);
    struct TemporaryDirectory
    {
        std::filesystem::path path = std::filesystem::temp_directory_path() /
                                     ("oiv-interface-reload-" +
                                      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        ~TemporaryDirectory() { std::filesystem::remove_all(path); }
    } temporary;
    const OIV::UserDirectories directories{temporary.path / "config", temporary.path / "state",
                                           temporary.path / "cache"};
    std::filesystem::create_directories(directories.state);
    const auto settings = temporary.path / "Settings.json";
    auto writeSettings = [&](std::string_view text)
    {
        std::ofstream file(settings, std::ios::binary | std::ios::trunc);
        file << text;
        REQUIRE(file.good());
    };
    writeSettings(R"({
        "viewsettings": {
            "quickbrowsedelay": 137,
            "interface": {
                "showborders": false,
                "showmenubar": false,
                "showcaption": false,
                "showstatusbar": true,
                "showwelcomemessage": false,
                "showthumbnailpanel": true
            }
        }
    })");

    const auto source    = std::filesystem::path(OIV_TEST_SOURCE_DIR).parent_path();
    const auto resources = source / "OIViewer/Resources";
    const OIV::ViewerResources paths{resources, settings,
                                     std::filesystem::path(LLUtils::PlatformUtility::GetExePath())};
    {
        OIV::ViewerSession session;
        OIV::Viewer viewer(platform, session, directories, paths, {});
        viewer.Init({}, {.renderer = OIV::RendererType::Null}, {.clientSize = {640, 480}});
        const auto initial = OIV::ViewerSettingsReloadTestAccess::GetInterface(viewer);
        const OIV::InterfacePreferences expected{.borders = false,
                                                  .menuBar = false,
                                                  .statusBar = true,
                                                  .caption = false,
                                                  .welcomeMessage = false,
                                                  .thumbnailPanel = true};
        CHECK(initial == expected);

        writeSettings(R"({
            "viewsettings": {
                "quickbrowsedelay": 271,
                "interface": {
                    "showborders": true,
                    "showmenubar": true,
                    "showcaption": true,
                    "showstatusbar": false,
                    "showwelcomemessage": true,
                    "showthumbnailpanel": false
                }
            }
        })");
        OIV::ViewerSettingsReloadTestAccess::Reload(viewer);
        CHECK(OIV::ViewerSettingsReloadTestAccess::GetInterface(viewer) == initial);
        CHECK(OIV::ViewerSettingsReloadTestAccess::GetQuickBrowseDelay(viewer) == 271);
    }
    REQUIRE(platform.Shutdown() == LWS::Result::Success);
}
#endif
