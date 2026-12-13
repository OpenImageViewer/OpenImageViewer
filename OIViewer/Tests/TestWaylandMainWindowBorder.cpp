#if defined(LWS_HAS_WAYLAND_BACKEND)
#include <catch2/catch_test_macros.hpp>
#include "MainWindow.h"
#include <LWS/Platform.hpp>
#include <LWSUI/Canvas.hpp>
#include <LWSUI/internal/ClientFrameBorder.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>

TEST_CASE("Wayland border visibility does not disable window resizing", "[oiviewer][wayland][frame]")
{
    if (!std::getenv("WAYLAND_DISPLAY") || !std::getenv("XDG_RUNTIME_DIR"))
        SKIP("Wayland display is not available");

    LWS::PlatformContext platform;
    REQUIRE(platform.Init({.backend = LWS::BackendId::Wayland}) == LWS::Result::Success);
    OIV::MainWindow window(platform, {});
    REQUIRE(window.Create({.clientSize = {640, 480}, .visible = false}) == LWS::Result::Success);

    window.ApplyInterfacePreferences({.borders = false});
    const auto borderOffPlacement = window.GetCanvasWindow().GetPlacement();
    REQUIRE(borderOffPlacement.position.has_value());

    window.ApplyInterfacePreferences({.borders = true});
    const auto borderOnPlacement = window.GetCanvasWindow().GetPlacement();
    REQUIRE(borderOnPlacement.position.has_value());
    CHECK(borderOnPlacement.position->x > borderOffPlacement.position->x);
    CHECK(borderOnPlacement.clientSize.x < borderOffPlacement.clientSize.x);

    for (const bool visible : {false, true})
    {
        window.ApplyInterfacePreferences({.borders = visible});
        CHECK((window.GetWindow().GetWindowStyles() & LWS::WindowStyle::ResizableBorder) !=
              LWS::WindowStyle::NoStyle);
    }

    REQUIRE(window.Destroy() == LWS::Result::Success);
}

TEST_CASE("Client frame border changes rendered edge pixels", "[oiviewer][frame][render]")
{
    LWSUI::Canvas canvas;
    constexpr LLUtils::Color background{10, 20, 30, 255};
    constexpr LLUtils::Color border{230, 180, 40, 255};
    canvas.Begin(24, 24);
    canvas.Fill(0, 0, 24, 24, background);
    LWSUI::internal::DrawClientFrameBorder(canvas, 24, 24, 2, border);
    const auto bitmap = canvas.End();

    REQUIRE(bitmap.pixels.size() >= bitmap.rowPitch * bitmap.height);
    const auto pixel = [&](uint32_t x, uint32_t y)
    {
        const size_t offset = size_t(y) * bitmap.rowPitch + size_t(x) * 4;
        return std::array<std::byte, 4>{bitmap.pixels[offset], bitmap.pixels[offset + 1],
                                        bitmap.pixels[offset + 2], bitmap.pixels[offset + 3]};
    };
    CHECK(pixel(1, 12) != pixel(12, 12));
    CHECK(pixel(12, 1) != pixel(12, 12));
    CHECK(pixel(12, 12) == pixel(6, 6));
}
#endif
