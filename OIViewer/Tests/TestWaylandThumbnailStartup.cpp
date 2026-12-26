#if defined(LWS_HAS_WAYLAND_BACKEND)
    #include <catch2/catch_test_macros.hpp>
    #include <catch2/generators/catch_generators.hpp>

    #include "UI/InterfacePreferences.h"
    #include "Viewer.h"
    #include "ViewerResources.h"
    #include <LWS/Timer.hpp>
    #include <OIVAppCore/UserStorage.h>
    #include <OIVAppCore/ViewerSession.h>

    #include <algorithm>
    #include <chrono>
    #include <cstdlib>
    #include <filesystem>
    #include <string>
    #include <unistd.h>
    #include <utility>

namespace
{
    struct TemporaryProfile
    {
        std::filesystem::path path = std::filesystem::temp_directory_path() /
                                     ("oiv-wayland-thumbnail-test-" + std::to_string(getpid()));

        ~TemporaryProfile()
        {
            std::error_code ignored;
            std::filesystem::remove_all(path, ignored);
        }
    };
}  // namespace

namespace OIV
{
    struct ViewerInitialFolderIndexTestAccess
    {
        static bool PressKey(Viewer& viewer, LWS::KeyCode key, bool repeat)
        {
            return viewer.HandleMessages(LWS::EventKeyDown{key, repeat});
        }

        static void ClickCanvas(Viewer& viewer)
        {
            viewer.HandleClientWindowMessages(LWS::EventMouseButton{.button = LWS::MouseButton::Left,
                                                                   .pressed = true});
            viewer.HandleClientWindowMessages(LWS::EventMouseButton{.button = LWS::MouseButton::Left,
                                                                   .pressed = false});
        }

        static double Speed(const Viewer& viewer) { return viewer.fSession.fSequencerPolicy.GetSpeed(); }

        static void OpenThumbnailPopout(Viewer& viewer) { viewer.OpenThumbnailPopout(); }

        static ThumbnailControl* PopoutThumbnails(Viewer& viewer) { return viewer.fThumbnailPopoutControl; }

        static bool PressEscapeOnMainWindow(Viewer& viewer)
        {
            return viewer.HandleMessages(LWS::EventKeyDown{LWS::KeyCode::Escape});
        }

        static bool EscapeRestoresThumbnailPopout(Viewer& viewer)
        {
            if (!viewer.fThumbnailPopoutHost)
                return false;
            viewer.fThumbnailPopoutHost->Route({.kind = LWSUI::InputKind::KeyDown, .key = LWS::KeyCode::Escape});
            return !viewer.fThumbnailPopoutWindow.IsVisible() && viewer.fWindow.GetShowThumbnailControl();
        }

        static bool RestoreMainWindow(Viewer& viewer)
        {
            viewer.HandleMessages(LWS::EventFocusLost{});
            if (viewer.fWindow.GetWindow().RequestShowState(LWS::WindowShowState::Restored) != LWS::Result::Success ||
                viewer.fThumbnailPopoutWindow.IsVisible())
                return false;
            viewer.HandleMessages(LWS::EventFocusGained{});
            return true;
        }

        static bool IsThumbnailPopoutVisible(const Viewer& viewer)
        {
            return viewer.fThumbnailPopoutWindow.IsVisible() &&
                   viewer.fThumbnailPopoutWindow.IsConfigured() &&
                   viewer.fThumbnailPopoutWindow.GetReportedShowState() != LWS::WindowShowState::Minimized;
        }

        static bool AreMainAndThumbnailWindowsMinimized(const Viewer& viewer)
        {
            return viewer.fWindow.GetWindow().GetRequestedShowState() == LWS::WindowShowState::Minimized &&
                   !viewer.fThumbnailPopoutWindow.IsVisible();
        }

        static bool DefersObsoleteScanDuringResize(Viewer& viewer)
        {
            viewer.fResizeInProgress = true;
            ViewerCompletion completion{InitialFolderIndex{}, {}};
            viewer.OnMessageFromBackgroundThread(completion);
            viewer.fResizeInProgress = false;
            return viewer.fSession.fDeferredInitialFolderIndex.has_value();
        }
    };
}  // namespace OIV

TEST_CASE("Wayland thumbnail startup handles a large folder", "[oiviewer][wayland][integration][thumbnail][folder-index]")
{
    if (!std::getenv("OIV_RUN_WAYLAND_INTEGRATION_TESTS"))
        SKIP("Set OIV_RUN_WAYLAND_INTEGRATION_TESTS=1 to open a real Wayland viewer window");
    if (!std::getenv("WAYLAND_DISPLAY") || !std::getenv("XDG_RUNTIME_DIR"))
        SKIP("Wayland display is not available");

    LWS::PlatformContext platform;
    REQUIRE(platform.Init({.backend = LWS::BackendId::Wayland}) == LWS::Result::Success);

    TemporaryProfile profile;
    const OIV::UserDirectories directories{.config = profile.path / "config",
                                           .state  = profile.path / "state",
                                           .cache  = profile.path / "cache"};
    const auto resources = std::filesystem::path(OIV_TEST_CONFIGURATION_DIR).parent_path();
    const auto settings  = directories.InitializeSettings(resources / "Configuration" / "Settings.json");
    OIV::InterfacePreferences preferences;
    preferences.thumbnailPanel = true;
    REQUIRE(OIV::SaveInterfacePreferences(settings, preferences));

    const auto folder = profile.path / "images";
    std::filesystem::create_directories(folder);
    const auto firstImage = folder / "image-0.png";
    std::filesystem::copy_file(resources / "resize-picture.png", firstImage);
    constexpr int imageCount = 256;
    for (int index = 1; index < imageCount; ++index)
        std::filesystem::create_hard_link(firstImage, folder / ("image-" + std::to_string(index) + ".png"));
    const bool openFile = GENERATE(false, true);

    auto watcher = OIV::CreateViewerFileWatcher();
    OIV::ViewerSession session(
        std::move(watcher), [&platform](std::move_only_function<void()> task)
        { return platform.PostTask(std::move(task)) == LWS::Result::Success; }, directories.cache / "Thumbnails");
    {
        OIV::Viewer viewer(platform, session, directories, OIV::ResolveViewerResources(directories), {});
        REQUIRE_NOTHROW(viewer.Init((openFile ? firstImage : folder).native(), {.renderer = OIV::RendererType::OpenGL},
                                    {.clientSize = {800, 600}, .visible = true}));

        bool thumbnailReady{};
        bool timedOut{};
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        LWS::Timer poll(platform);
        REQUIRE(poll.SetTargetWindow(&viewer.GetWindow().GetWindow()) == LWS::Result::Success);
        poll.SetCallback(
            [&]
            {
                const auto& thumbnails = viewer.GetWindow().GetThumbnailControl();
                thumbnailReady = viewer.IsImageOpen() && thumbnails.Files().size() == imageCount &&
                                 thumbnails.HasThumbnail(0);
                timedOut = std::chrono::steady_clock::now() >= deadline;
                if (thumbnailReady || timedOut)
                    platform.RequestQuit();
            });
        poll.SetInterval(50);
        CHECK(platform.RunMessageLoop() == LWS::LoopResult::Quit);
        CHECK(thumbnailReady);
        CHECK_FALSE(timedOut);
        CHECK_FALSE(OIV::ViewerInitialFolderIndexTestAccess::DefersObsoleteScanDuringResize(viewer));
    }
    CHECK(platform.Shutdown() == LWS::Result::Success);
}

TEST_CASE("Wayland thumbnails preview a single opened file and watcher additions",
          "[oiviewer][wayland][integration][thumbnail][folder-index][file-watcher]")
{
    if (!std::getenv("OIV_RUN_WAYLAND_INTEGRATION_TESTS"))
        SKIP("Set OIV_RUN_WAYLAND_INTEGRATION_TESTS=1 to open a real Wayland viewer window");
    if (!std::getenv("WAYLAND_DISPLAY") || !std::getenv("XDG_RUNTIME_DIR"))
        SKIP("Wayland display is not available");

    LWS::PlatformContext platform;
    REQUIRE(platform.Init({.backend = LWS::BackendId::Wayland}) == LWS::Result::Success);

    TemporaryProfile profile;
    const OIV::UserDirectories directories{.config = profile.path / "config",
                                           .state  = profile.path / "state",
                                           .cache  = profile.path / "cache"};
    const auto resources = std::filesystem::path(OIV_TEST_CONFIGURATION_DIR).parent_path();
    const auto settings  = directories.InitializeSettings(resources / "Configuration" / "Settings.json");
    OIV::InterfacePreferences preferences;
    preferences.thumbnailPanel = true;
    REQUIRE(OIV::SaveInterfacePreferences(settings, preferences));

    const auto folder = profile.path / "images";
    std::filesystem::create_directories(folder);
    const auto firstImage = folder / "image-0.png";
    std::filesystem::copy_file(resources / "resize-picture.png", firstImage);
    constexpr int imageCount = 1;
    const bool openFile = GENERATE(false, true);

    auto watcher = OIV::CreateViewerFileWatcher();
    OIV::ViewerSession session(
        std::move(watcher), [&platform](std::move_only_function<void()> task)
        { return platform.PostTask(std::move(task)) == LWS::Result::Success; }, directories.cache / "Thumbnails");
    {
        OIV::Viewer viewer(platform, session, directories, OIV::ResolveViewerResources(directories), {});
        REQUIRE_NOTHROW(viewer.Init((openFile ? firstImage : folder).native(), {.renderer = OIV::RendererType::OpenGL},
                                    {.clientSize = {800, 600}, .visible = true}));

        bool initialThumbnailReady{};
        bool addedThumbnailReady{};
        bool escapeMinimizeRequested{};
        bool escapeMinimizedBothWindows{};
        bool escapeRestoreRequested{};
        bool escapeRestoreShowedPopout{};
        bool escapeRestoredThumbnailPanel{};
        bool timedOut{};
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        const auto addedImage = folder / "image-new.png";
        LWS::Timer poll(platform);
        REQUIRE(poll.SetTargetWindow(&viewer.GetWindow().GetWindow()) == LWS::Result::Success);
        poll.SetCallback(
            [&]
            {
                const auto now = std::chrono::steady_clock::now();
                if (!initialThumbnailReady)
                {
                    const auto& thumbnails = viewer.GetWindow().GetThumbnailControl();
                    initialThumbnailReady = viewer.IsImageOpen() && thumbnails.Files().size() == imageCount &&
                                            thumbnails.HasThumbnail(0);
                    if (initialThumbnailReady)
                    {
                        OIV::ViewerInitialFolderIndexTestAccess::OpenThumbnailPopout(viewer);
                        std::filesystem::copy_file(firstImage, addedImage);
                        deadline = now + std::chrono::seconds(10);
                    }
                }
                else if (auto* thumbnails = OIV::ViewerInitialFolderIndexTestAccess::PopoutThumbnails(viewer))
                {
                    const auto found = std::ranges::find(thumbnails->Files(), addedImage.native());
                    addedThumbnailReady = found != thumbnails->Files().end() &&
                                          thumbnails->HasThumbnail(static_cast<size_t>(found - thumbnails->Files().begin()));
                    if (addedThumbnailReady && !escapeMinimizeRequested)
                    {
                        escapeMinimizeRequested =
                            OIV::ViewerInitialFolderIndexTestAccess::PressEscapeOnMainWindow(viewer);
                    }
                    if (escapeMinimizeRequested && !escapeMinimizedBothWindows)
                        escapeMinimizedBothWindows =
                            OIV::ViewerInitialFolderIndexTestAccess::AreMainAndThumbnailWindowsMinimized(viewer);
                    if (escapeMinimizedBothWindows && !escapeRestoreRequested)
                        escapeRestoreRequested =
                            OIV::ViewerInitialFolderIndexTestAccess::RestoreMainWindow(viewer);
                    if (escapeRestoreRequested && !escapeRestoreShowedPopout)
                        escapeRestoreShowedPopout =
                            OIV::ViewerInitialFolderIndexTestAccess::IsThumbnailPopoutVisible(viewer);
                    if (escapeRestoreShowedPopout && !escapeRestoredThumbnailPanel)
                    {
                        escapeRestoredThumbnailPanel =
                            OIV::ViewerInitialFolderIndexTestAccess::EscapeRestoresThumbnailPopout(viewer);
                    }
                }
                timedOut = now >= deadline;
                if ((initialThumbnailReady && addedThumbnailReady && escapeMinimizedBothWindows &&
                     escapeRestoreShowedPopout && escapeRestoredThumbnailPanel) || timedOut)
                    platform.RequestQuit();
            });
        poll.SetInterval(50);
        CHECK(platform.RunMessageLoop() == LWS::LoopResult::Quit);
        CHECK(initialThumbnailReady);
        CHECK(addedThumbnailReady);
        CHECK(escapeMinimizeRequested);
        CHECK(escapeMinimizedBothWindows);
        CHECK(escapeRestoreRequested);
        CHECK(escapeRestoreShowedPopout);
        CHECK(escapeRestoredThumbnailPanel);
        CHECK_FALSE(timedOut);

        CHECK_FALSE(OIV::ViewerInitialFolderIndexTestAccess::DefersObsoleteScanDuringResize(viewer));
    }
    CHECK(platform.Shutdown() == LWS::Result::Success);
}
TEST_CASE("Wayland canvas click restores image shortcuts after panel focus",
          "[oiviewer][wayland][integration][keyboard]")
{
    if (!std::getenv("OIV_RUN_WAYLAND_INTEGRATION_TESTS") ||
        !std::getenv("WAYLAND_DISPLAY") || !std::getenv("XDG_RUNTIME_DIR"))
        SKIP("A Wayland session with integration tests enabled is required");

    LWS::PlatformContext platform;
    REQUIRE(platform.Init({.backend = LWS::BackendId::Wayland}) == LWS::Result::Success);
    TemporaryProfile profile;
    const OIV::UserDirectories directories{.config = profile.path / "config",
                                           .state = profile.path / "state",
                                           .cache = profile.path / "cache"};
    const auto configuration = std::filesystem::path(OIV_TEST_CONFIGURATION_DIR);
    REQUIRE(std::filesystem::exists(directories.InitializeSettings(configuration / "Settings.json")));
    const auto fixtures = std::filesystem::path(OIV_TEST_SOURCE_DIR).parent_path() /
                          "External/ImageCodec/External/FreeImageRe/TestAPI";
    OIV::ViewerSession session;
    {
        OIV::Viewer viewer(platform, session, directories, OIV::ResolveViewerResources(directories), {});
        viewer.Init((fixtures / "mpages.tif").native(), {.renderer = OIV::RendererType::OpenGL},
                    {.clientSize = {800, 600}, .visible = true});
        viewer.CompleteInitialization();
        using Access = OIV::ViewerInitialFolderIndexTestAccess;
        auto& window = viewer.GetWindow();
        window.SetShowImageControl(true);
        auto& sidebar = window.GetImageControl();
        REQUIRE(sidebar.Host()->Focus(&sidebar));
        auto& images = sidebar.GetImageList();
        REQUIRE(images.GetNumberOfElements() > 2);
        images.SetSelected(0);
        CHECK_FALSE(Access::PressKey(viewer, LWS::KeyCode::Down, false));
        Access::ClickCanvas(viewer);
        CHECK_FALSE(sidebar.Host()->HasFocusWithin(sidebar));
        REQUIRE(Access::PressKey(viewer, LWS::KeyCode::Down, false));
        CHECK(images.GetSelected() == 1);
        REQUIRE(Access::PressKey(viewer, LWS::KeyCode::Down, true));
        CHECK(images.GetSelected() == 2);

        REQUIRE(viewer.LoadFile((fixtures / "sample.gif").native(), IMCodec::PluginTraverseMode::AnyPlugin));
        window.SetShowThumbnailControl(true);
        auto& thumbnails = window.GetThumbnailControl();
        REQUIRE(thumbnails.Host()->Focus(&thumbnails));
        const double initialSpeed = Access::Speed(viewer);
        CHECK_FALSE(Access::PressKey(viewer, LWS::KeyCode::Up, false));
        CHECK(Access::Speed(viewer) == initialSpeed);
        Access::ClickCanvas(viewer);
        CHECK_FALSE(thumbnails.Host()->HasFocusWithin(thumbnails));
        REQUIRE(Access::PressKey(viewer, LWS::KeyCode::Up, false));
        const double pressedSpeed = Access::Speed(viewer);
        CHECK(pressedSpeed > initialSpeed);
        REQUIRE(Access::PressKey(viewer, LWS::KeyCode::Up, true));
        CHECK(Access::Speed(viewer) > pressedSpeed);
    }
    CHECK(platform.Shutdown() == LWS::Result::Success);
}
#endif
