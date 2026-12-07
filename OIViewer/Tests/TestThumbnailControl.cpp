#include <catch2/catch_all.hpp>

#include "ThumbnailControl.h"
#include <LWSUI/Canvas.hpp>

#include <filesystem>

namespace
{
    std::vector<LLUtils::native_string_type> ThumbnailTestFiles(size_t count)
    {
        std::vector<LLUtils::native_string_type> files;
        files.reserve(count);
        for (size_t index = 0; index < count; ++index)
            files.push_back(std::filesystem::path("thumbnail-" + std::to_string(index) + ".jpg").native());
        return files;
    }
}  // namespace

TEST_CASE("Thumbnail scrolling lays out horizontal and multi-row viewports", "[oiviewer][thumbnail][scroll]")
{
    OIV::ThumbnailControl control;
    control.SetFiles(ThumbnailTestFiles(40));

    control.Arrange({0, 0, 600, 120});
    auto* scrollBar = dynamic_cast<LWSUI::ScrollBar*>(control.Content());
    REQUIRE(scrollBar != nullptr);
    CHECK(scrollBar->GetOrientation() == LWSUI::Orientation::Horizontal);

    control.SetSmoothScroll(true);
    CHECK(control.Dispatch({.kind = LWSUI::InputKind::Wheel, .wheel = -.5f}));
    CHECK(control.GetViewport().first == 0);
    CHECK(control.GetViewport().last == 7);  // Six complete slots plus the partially visible next item.
    const double firstWheelOffset = scrollBar->Value();
    CHECK(firstWheelOffset > 0);
    CHECK(control.Dispatch({.kind = LWSUI::InputKind::Wheel, .wheel = -.5f}));
    CHECK(scrollBar->Value() == Catch::Approx(firstWheelOffset * 2));

    control.Arrange({0, 0, 600, 300});
    CHECK(scrollBar->GetOrientation() == LWSUI::Orientation::Vertical);
    CHECK(control.GetViewport().last > control.GetViewport().first + 5);
}

TEST_CASE("Thumbnail up and down navigation moves by a row", "[oiviewer][thumbnail][scroll]")
{
    OIV::ThumbnailControl control;
    control.SetFiles(ThumbnailTestFiles(40));
    control.Arrange({0, 0, 600, 300});

    std::vector<size_t> selectedIndices;
    auto selection = control.SelectionChanged.Subscribe([&](size_t index) { selectedIndices.push_back(index); });

    CHECK(control.Dispatch({.kind = LWSUI::InputKind::KeyDown, .key = LWS::KeyCode::Down}));
    const auto firstRowStep = control.SelectedIndex();
    CHECK(firstRowStep > 0);
    CHECK(control.Dispatch({.kind = LWSUI::InputKind::KeyDown, .key = LWS::KeyCode::Down}));
    CHECK(control.SelectedIndex() == 2 * firstRowStep);
    CHECK(control.Dispatch({.kind = LWSUI::InputKind::KeyDown, .key = LWS::KeyCode::Up}));
    CHECK(control.SelectedIndex() == firstRowStep);
    REQUIRE(selectedIndices.size() == 3);
    CHECK(selectedIndices.back() == firstRowStep);
}

TEST_CASE("Thumbnail Ctrl plus and minus adjust display zoom", "[oiviewer][thumbnail][zoom]")
{
    OIV::ThumbnailControl control;
    control.SetDisplayZoomRange(.5f, 1.1f);

    CHECK(control.HandleNavigationKey(
        {.kind = LWSUI::InputKind::KeyDown, .key = LWS::KeyCode::Equals, .control = true, .shift = true}));
    CHECK(control.DisplayScale() == Catch::Approx(1.1f));
    CHECK(control.HandleNavigationKey(
        {.kind = LWSUI::InputKind::KeyDown, .key = LWS::KeyCode::NumpadSubtract, .control = true}));
    CHECK(control.DisplayScale() == Catch::Approx(1.f));
    CHECK(control.HandleNavigationKey(
        {.kind = LWSUI::InputKind::KeyDown, .key = LWS::KeyCode::NumpadAdd, .control = true}));
    CHECK(control.DisplayScale() == Catch::Approx(1.1f));
}

TEST_CASE("Thumbnail click hit testing follows fractional scroll position", "[oiviewer][thumbnail][scroll]")
{
    OIV::ThumbnailControl horizontal;
    horizontal.SetFiles(ThumbnailTestFiles(40));
    horizontal.Arrange({0, 0, 600, 120});
    horizontal.SetSmoothScroll(true);
    horizontal.SetDisplayScale(1.25f);
    size_t horizontalSelection = OIV::ThumbnailControl::NoSelection;
    auto horizontalSubscription = horizontal.SelectionChanged.Subscribe(
        [&](size_t index) { horizontalSelection = index; });
    const auto clickHorizontal  = [&](size_t index, double offset)
    {
        const float scale = horizontal.DisplayScale();
        const float pitch = (112 + 6) * scale;
        const float x     = 3 * scale + static_cast<float>(index - offset) * pitch + (112 - 6) * scale / 2;
        const float y     = 3 * scale + (96 - 6) * scale / 2;
        REQUIRE(
            horizontal.Dispatch({.kind = LWSUI::InputKind::Down, .x = x, .y = y, .button = LWS::MouseButton::Left}));
        REQUIRE(horizontal.Dispatch({.kind = LWSUI::InputKind::Up, .x = x, .y = y, .button = LWS::MouseButton::Left}));
        CHECK(horizontalSelection == index);
    };
    REQUIRE(horizontal.Dispatch({.kind = LWSUI::InputKind::Wheel, .wheel = -.25f}));
    clickHorizontal(2, .25);
    REQUIRE(horizontal.Dispatch({.kind = LWSUI::InputKind::Wheel, .wheel = -.5f}));
    clickHorizontal(3, .75);
    REQUIRE(horizontal.Dispatch({.kind = LWSUI::InputKind::Wheel, .wheel = -7.75f}));
    clickHorizontal(10, 8.5);

    OIV::ThumbnailControl vertical;
    vertical.SetFiles(ThumbnailTestFiles(40));
    vertical.Arrange({0, 0, 600, 300});
    vertical.SetSmoothScroll(true);
    REQUIRE(vertical.Dispatch({.kind = LWSUI::InputKind::KeyDown, .key = LWS::KeyCode::Down}));
    const size_t columns = vertical.SelectedIndex();
    REQUIRE(columns > 1);
    vertical.SetSelectedIndex(0, false);
    REQUIRE(vertical.Dispatch({.kind = LWSUI::InputKind::Wheel, .wheel = -.5f}));

    size_t verticalSelection = OIV::ThumbnailControl::NoSelection;
    auto verticalSubscription = vertical.SelectionChanged.Subscribe(
        [&](size_t index) { verticalSelection = index; });
    REQUIRE(vertical.Dispatch({.kind = LWSUI::InputKind::Down, .x = 56, .y = 99, .button = LWS::MouseButton::Left}));
    REQUIRE(vertical.Dispatch({.kind = LWSUI::InputKind::Up, .x = 56, .y = 99, .button = LWS::MouseButton::Left}));
    CHECK(verticalSelection == columns);

    REQUIRE(vertical.Dispatch({.kind = LWSUI::InputKind::Wheel, .wheel = -4.0f}));
    REQUIRE(vertical.Dispatch({.kind = LWSUI::InputKind::Down, .x = 56, .y = 99, .button = LWS::MouseButton::Left}));
    REQUIRE(vertical.Dispatch({.kind = LWSUI::InputKind::Up, .x = 56, .y = 99, .button = LWS::MouseButton::Left}));
    CHECK(verticalSelection == 5 * columns);
}

TEST_CASE("Thumbnail hit targets follow pixel-snapped render bounds", "[oiviewer][thumbnail][scroll]")
{
    OIV::ThumbnailControl control;
    control.SetFiles(ThumbnailTestFiles(2));
    control.SetDisplayScale(1.25f);
    control.Arrange({0, 0, 600, 120});

    LWSUI::Canvas canvas;
    canvas.Begin(750, 150, {1.25, 1.25});
    control.Render(canvas);
    canvas.End();

    std::vector<size_t> selectedIndices;
    auto selection = control.SelectionChanged.Subscribe([&](size_t index) { selectedIndices.push_back(index); });
    control.Dispatch({.kind = LWSUI::InputKind::Down, .x = 3.8f, .y = 20, .button = LWS::MouseButton::Left});
    control.Dispatch({.kind = LWSUI::InputKind::Up, .x = 3.8f, .y = 20, .button = LWS::MouseButton::Left});
    CHECK(selectedIndices.empty());

    control.Dispatch({.kind = LWSUI::InputKind::Down, .x = 4.1f, .y = 20, .button = LWS::MouseButton::Left});
    control.Dispatch({.kind = LWSUI::InputKind::Up, .x = 4.1f, .y = 20, .button = LWS::MouseButton::Left});
    REQUIRE(selectedIndices.size() == 1);
    CHECK(selectedIndices[0] == 0);
}
