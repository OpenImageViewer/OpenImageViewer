#if defined(LWS_HAS_WIN32_BACKEND)
    #include <catch2/catch_test_macros.hpp>

    #include "Viewer.h"
    #include "ViewerResources.h"
    #include "UI/InterfacePreferences.h"
    #include <LWS/Timer.hpp>
    #include <LWS/Win32/Platform.hpp>
    #include <OIVAppCore/UserStorage.h>
    #include <OIVAppCore/ViewerSession.h>

    #include <algorithm>
    #include <chrono>
    #include <cstdlib>
    #include <filesystem>
#endif

#if defined(LWS_HAS_WIN32_BACKEND)
namespace
{
    struct TemporaryProfile
    {
        std::filesystem::path path = std::filesystem::temp_directory_path() /
                                     ("oiv-thumbnail-watcher-" +
                                      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));

        ~TemporaryProfile()
        {
            std::error_code ignored;
            std::filesystem::remove_all(path, ignored);
        }
    };
}  // namespace

TEST_CASE("Win32 file watcher additions receive thumbnail previews", "[oiviewer][win32][thumbnail][file-watcher]")
{
    if (!std::getenv("OIV_RUN_WINDOWS_THUMBNAIL_INTEGRATION_TESTS"))
        SKIP("Set OIV_RUN_WINDOWS_THUMBNAIL_INTEGRATION_TESTS=1 to open a real Windows viewer window");

    REQUIRE(LWS::Win32::BootstrapProcess() == LWS::Result::Success);
    LWS::PlatformContext platform;
    REQUIRE(platform.Init({.backend = LWS::BackendId::Win32}) == LWS::Result::Success);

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
    const auto firstImage = folder / "image-first.png";
    const auto addedImage = folder / "image-zz-added.png";
    std::filesystem::copy_file(resources / "resize-picture.png", firstImage);

    auto watcher = OIV::CreateViewerFileWatcher();
    OIV::ImageResidencyCache residency(directories.cache / "Thumbnails");
    OIV::ViewerSession session(watcher.get(), &residency, [&platform](std::move_only_function<void()> task)
                               { return platform.PostTask(std::move(task)) == LWS::Result::Success; });
    {
        OIV::Viewer viewer(platform, session, directories, OIV::ResolveViewerResources(directories), {});
        REQUIRE_NOTHROW(viewer.Init(firstImage.native(), {.renderer = OIV::RendererType::Null},
                                    {.clientSize = {800, 600}, .visible = true}));

        bool initialThumbnailReady{};
        bool addedThumbnailReady{};
        bool timedOut{};
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        LWS::Timer poll(platform);
        REQUIRE(poll.SetTargetWindow(&viewer.GetWindow().GetWindow()) == LWS::Result::Success);
        poll.SetCallback(
            [&]
            {
                const auto now = std::chrono::steady_clock::now();
                const auto& thumbnails = viewer.GetWindow().GetThumbnailControl();
                if (!initialThumbnailReady && thumbnails.Files().size() == 1 && thumbnails.HasThumbnail(0))
                {
                    initialThumbnailReady = true;
                    std::filesystem::copy_file(firstImage, addedImage);
                    deadline = now + std::chrono::seconds(15);
                }
                else if (initialThumbnailReady)
                {
                    const auto found = std::ranges::find(thumbnails.Files(), addedImage.native());
                    addedThumbnailReady =
                        found != thumbnails.Files().end() &&
                        thumbnails.HasThumbnail(static_cast<size_t>(found - thumbnails.Files().begin()));
                }
                timedOut = now >= deadline;
                if ((initialThumbnailReady && addedThumbnailReady) || timedOut)
                    platform.RequestQuit();
            });
        poll.SetInterval(50);
        CHECK(platform.RunMessageLoop() == LWS::LoopResult::Quit);
        CHECK(initialThumbnailReady);
        INFO("thumbnail residency state: " << static_cast<int>(
                 residency.getResidencyState(addedImage.native(), OIV::ImageResidencyCacheItemType::Thumbnail)));
        CHECK(addedThumbnailReady);
        CHECK_FALSE(timedOut);
    }
    CHECK(platform.Shutdown() == LWS::Result::Success);
}
#endif
