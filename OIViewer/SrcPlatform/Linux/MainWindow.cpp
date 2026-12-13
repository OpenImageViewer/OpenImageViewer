#include "MainWindow.h"
#include "DesktopIdentity.h"

#include <LWS/Platform.hpp>
#include <LWS/Wayland/WindowExtensions.hpp>
#include <LLUtils/Exception.h>
#include <LWSUI/UIHost.hpp>
#include "ImageBitmap.h"
#include <ImageLoader.h>
#include <ImageUtil/ImageUtil.h>
#include <cstdint>
#include <exception>
#include <utility>

namespace OIV
{
    struct MainWindow::NativeState
    {
    };

    MainWindow::MainWindow(LWS::PlatformContext& platform, const std::filesystem::path& resources)
        : fResources(resources), fWindow(platform), fCanvasWindow(platform), fThumbnailWindow(platform),
          fNativeState(std::make_unique<NativeState>())
    {
        auto connection = fWindow.Listen(
            [this](const LWS::AnyEvent& eventData)
            { return HandleWindowEvent(eventData) ? LWS::EventResponse::Handled : LWS::EventResponse::Unhandled; });
        if (!connection.has_value())
            LL_EXCEPTION(LLUtils::Exception::ErrorCode::InvalidState, "Unable to register required window listener");
        fEventConnection = std::move(*connection);
    }

    MainWindow::~MainWindow() = default;

    LWS::Result MainWindow::Destroy()
    {
        return fWindow.Destroy();
    }

    LWS::Result MainWindow::SetVisible(bool visible)
    {
        const bool showing     = visible && !fWindow.IsVisible();
        const bool initialShow = showing && !fHasBeenShown;
        if (showing && fMainUiHost)
            fMainUiHost->RenderFrameWhileHidden();
        const LWS::Result result = fWindow.SetVisible(visible);
        if (result == LWS::Result::Success && showing && fMainUiHost)
            fMainUiHost->Update();
        if (result == LWS::Result::Success && showing && fThumbnailHost)
            fThumbnailHost->Update();
        if (result == LWS::Result::Success && initialShow)
            fHasBeenShown = true;
        return result;
    }

    LWS::WindowMode MainWindow::GetWindowMode() const
    {
        return fWindow.GetWindowMode();
    }
    LWS::Result MainWindow::SetWindowMode(LWS::WindowMode mode)
    {
        const auto result = fWindow.SetWindowMode(mode);
        if (result == LWS::Result::Success)
            UpdateLayout();
        return result;
    }
    void MainWindow::SetApplicationIcon()
    {
        // Wayland uses the desktop entry ID to associate this toplevel with its launcher and taskbar icon.
        std::ignore = LWS::Wayland::SetAppId(fWindow, Linux::WaylandAppId);
        try
        {
            IMCodec::ImageLoader loader;
            IMCodec::ImageSharedPtr image;
            if (loader.Decode((fResources / "OIViewer.ico").native(), IMCodec::ImageLoadFlags::None, {},
                              IMCodec::PluginTraverseMode::AnyFileType, image) == IMCodec::ImageResult::Success &&
                image)
            {
                // ICO decodes to a container of size variants; convert its largest raster rather than the empty
                // container node.
                const auto numSubImages = image->GetNumSubImages();
                if (numSubImages != 0)
                {
                    auto largestImage = image->GetSubImage(0);
                    auto largestArea  = static_cast<uint64_t>(largestImage->GetWidth()) * largestImage->GetHeight();
                    for (uint32_t index = 1; index < numSubImages; ++index)
                    {
                        auto candidate  = image->GetSubImage(static_cast<uint16_t>(index));
                        const auto area = static_cast<uint64_t>(candidate->GetWidth()) * candidate->GetHeight();
                        if (area > largestArea)
                        {
                            largestImage = std::move(candidate);
                            largestArea  = area;
                        }
                    }
                    image = std::move(largestImage);
                }
                image = IMUtil::ImageUtil::ConvertImageWithNormalization(image, IMCodec::TexelFormat::I_B8_G8_R8_A8,
                                                                         false);
                if (image)
                {
                    fApplicationIcon = std::make_shared<LWS::Bitmap>(MakeBgraBitmapView(*image));
                    if (const auto icon = LWS::WindowIcon::FromBitmap(fApplicationIcon->GetBuffer()); icon.has_value())
                        std::ignore = fWindow.SetWindowIcon(*icon);
                }
            }
        }
        catch (const std::exception&)
        {
            // A missing or unreadable optional icon must not prevent the viewer from opening.
        }
    }
    void MainWindow::UpdateNativeWindowBorders(bool visible)
    {
        // Border visibility is client presentation; keep Wayland's resize hit zones enabled either way.
        const auto styles = fWindow.GetWindowStyles();
        if ((styles & LWS::WindowStyle::ResizableBorder) == LWS::WindowStyle::NoStyle)
            std::ignore = fWindow.SetWindowStyles(styles | LWS::WindowStyle::ResizableBorder);
        if (fMainUiHost)
            fMainUiHost->SetClientFrameBorderVisible(visible);
    }

    void MainWindow::UpdateNativeStatusBar([[maybe_unused]] LWS::LogicalSize& canvasSize) {}

    void MainWindow::SetStatusBarText([[maybe_unused]] LLUtils::native_string_type message, [[maybe_unused]] int part,
                                      [[maybe_unused]] int type)
    {
    }

    bool MainWindow::HandleWindowEvent(const LWS::AnyEvent& eventData)
    {
        PrepareMenu(eventData);
        if (std::holds_alternative<LWS::EventClientAreaSizeChanged>(eventData) ||
            std::holds_alternative<LWS::EventShowStateChanged>(eventData))
            UpdateLayout();
        return false;
    }

    void MainWindow::SetIsTrayWindow([[maybe_unused]] bool isTrayWindow) {}

    bool MainWindow::GetIsTrayWindow([[maybe_unused]] LWS::Handle windowHandle)
    {
        return false;
    }
}  // namespace OIV
