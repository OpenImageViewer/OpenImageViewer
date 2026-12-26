#if defined(LWS_HAS_WIN32_BACKEND)
    #include <catch2/catch_test_macros.hpp>

    #include "Viewer.h"
    #include "ViewerResources.h"
    #include <LWS/Win32/Platform.hpp>
    #include <LWS/Win32/WindowExtensions.hpp>
    #include <OIVAppCore/UserStorage.h>
    #include <OIVAppCore/ViewerSession.h>
    #include <Windows.h>

    #include <chrono>
    #include <filesystem>
#endif

#if defined(LWS_HAS_WIN32_BACKEND)
namespace OIV
{
    struct ViewerKeyboardRoutingTestAccess
    {
        static double AnimationSpeed(const ViewerSession& session) { return session.fSequencerPolicy.GetSpeed(); }
    };
}  // namespace OIV

namespace
{
    struct TemporaryProfile
    {
        std::filesystem::path path = std::filesystem::temp_directory_path() /
                                     ("oiv-keyboard-routing-" +
                                      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));

        ~TemporaryProfile()
        {
            std::error_code ignored;
            std::filesystem::remove_all(path, ignored);
        }
    };

    void PressAndRepeat(HWND window, WPARAM key, auto afterPress, auto afterRepeat)
    {
        const LPARAM keyData = (LPARAM{MapVirtualKeyW(static_cast<UINT>(key), MAPVK_VK_TO_VSC) & 0xff} << 16) |
                               (LPARAM{1} << 24);
        SendMessageW(window, WM_KEYDOWN, key, keyData);
        afterPress();
        SendMessageW(window, WM_KEYDOWN, key, keyData | (LPARAM{1} << 30));
        afterRepeat();
        SendMessageW(window, WM_KEYUP, key, keyData | (LPARAM{1} << 30) | (LPARAM{1} << 31));
    }

    void Click(HWND window, int x, int y)
    {
        const LPARAM position = MAKELPARAM(x, y);
        SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, position);
        SendMessageW(window, WM_LBUTTONUP, 0, position);
    }
}  // namespace

TEST_CASE("Win32 canvas routes repeated subimage and animation shortcuts", "[oiviewer][win32][keyboard]")
{
    REQUIRE(LWS::Win32::BootstrapProcess() == LWS::Result::Success);
    LWS::PlatformContext platform;
    REQUIRE(platform.Init({.backend = LWS::BackendId::Win32}) == LWS::Result::Success);

    TemporaryProfile profile;
    const OIV::UserDirectories directories{.config = profile.path / "config",
                                           .state  = profile.path / "state",
                                           .cache  = profile.path / "cache"};
    const auto configuration = std::filesystem::path(OIV_TEST_CONFIGURATION_DIR);
    const auto settings = directories.InitializeSettings(configuration / "Settings.json");
    REQUIRE(std::filesystem::exists(settings));
    const auto repository = std::filesystem::path(OIV_TEST_SOURCE_DIR).parent_path();
    const auto multipage  = repository / "External/ImageCodec/External/FreeImageRe/TestAPI/mpages.tif";
    const auto animation  = repository / "External/ImageCodec/External/FreeImageRe/TestAPI/sample.gif";
    REQUIRE(std::filesystem::exists(multipage));
    REQUIRE(std::filesystem::exists(animation));

    OIV::ViewerSession session;
    {
        OIV::Viewer viewer(platform, session, directories, OIV::ResolveViewerResources(directories), {});
        REQUIRE_NOTHROW(viewer.Init(multipage.native(), {.renderer = OIV::RendererType::Null},
                                    {.clientSize = {640, 480}, .visible = true}));
        const auto canvas = *LWS::Win32::GetHwnd(viewer.GetWindow().GetCanvasWindow());
        Click(canvas, 320, 240);
        REQUIRE(viewer.GetWindow().GetCanvasWindow().HasKeyboardFocus());
        std::ignore = platform.ProcessMessages();

        auto& images = viewer.GetWindow().GetImageControl().GetImageList();
        REQUIRE(images.GetNumberOfElements() > 2);
        images.SetSelected(0);
        const auto imageCount = images.GetNumberOfElements();
        PressAndRepeat(canvas, VK_DOWN, [&] { CHECK(images.GetSelected() == 1); },
                       [&] { CHECK(images.GetSelected() == 2 % imageCount); });

        REQUIRE(viewer.LoadFile(animation.native(), IMCodec::PluginTraverseMode::AnyPlugin |
                                                       IMCodec::PluginTraverseMode::AnyFileType));
        const auto opened = session.Image().GetOpenedImage();
        REQUIRE(opened != nullptr);
        REQUIRE(opened->pixels->GetSubImageGroupType() == IMCodec::ImageItemType::AnimationFrame);
        const double initialSpeed = OIV::ViewerKeyboardRoutingTestAccess::AnimationSpeed(session);
        auto& imageList = viewer.GetWindow().GetImageControl().GetImageList();
        imageList.SetSelected(0);
        Click(canvas, 320, 240);
        REQUIRE(viewer.GetWindow().GetCanvasWindow().HasKeyboardFocus());
        const auto speed = [&] { return OIV::ViewerKeyboardRoutingTestAccess::AnimationSpeed(session); };
        double pressedSpeed{};
        PressAndRepeat(canvas, VK_UP, [&] { pressedSpeed = speed(); CHECK(pressedSpeed > initialSpeed); },
                       [&] { CHECK(speed() > pressedSpeed); });
        const double raisedSpeed = speed();
        PressAndRepeat(canvas, VK_DOWN, [&] { pressedSpeed = speed(); CHECK(pressedSpeed < raisedSpeed); },
                       [&] { CHECK(speed() < pressedSpeed); });
        CHECK(imageList.GetSelected() == 0);

        auto& imageControl = viewer.GetWindow().GetImageControl();
        viewer.GetWindow().SetShowImageControl(true);
        REQUIRE(imageControl.Host() != nullptr);
        const auto mainWindow = *LWS::Win32::GetHwnd(viewer.GetWindow().GetWindow());
        SetFocus(mainWindow);
        REQUIRE(imageControl.Host()->Focus(&imageControl));
        REQUIRE(imageControl.Host()->HasFocusWithin(imageControl));
        REQUIRE(viewer.GetWindow().GetWindow().HasKeyboardFocus());
        const double sidebarSpeed = OIV::ViewerKeyboardRoutingTestAccess::AnimationSpeed(session);
        PressAndRepeat(mainWindow, VK_UP, [&] { CHECK(speed() == sidebarSpeed); }, [] {});
        CHECK(OIV::ViewerKeyboardRoutingTestAccess::AnimationSpeed(session) == sidebarSpeed);

        auto& thumbnails = viewer.GetWindow().GetThumbnailControl();
        viewer.GetWindow().SetShowThumbnailControl(true);
        REQUIRE(thumbnails.Host() != nullptr);
        const auto thumbnailWindow = *LWS::Win32::GetHwnd(viewer.GetWindow().GetThumbnailWindow());
        Click(thumbnailWindow, 20, 20);
        REQUIRE(thumbnails.Host()->Focus(&thumbnails));
        REQUIRE(thumbnails.Host()->HasFocusWithin(thumbnails));
        REQUIRE(viewer.GetWindow().GetThumbnailWindow().HasKeyboardFocus());
        const double thumbnailSpeed = speed();
        PressAndRepeat(thumbnailWindow, VK_UP, [&] { CHECK(speed() == thumbnailSpeed); },
                       [&] { CHECK(speed() == thumbnailSpeed); });

        thumbnails.SetFiles({multipage.native(), animation.native(), (repository / "unused.png").native()});
        thumbnails.SetSelectedIndex(0);
        PressAndRepeat(thumbnailWindow, VK_RIGHT, [&] { CHECK(thumbnails.SelectedIndex() == 1); },
                       [&] { CHECK(thumbnails.SelectedIndex() == 2); });
    }
    CHECK(platform.Shutdown() == LWS::Result::Success);
}
#endif
