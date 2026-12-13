#pragma once

namespace OIV
{
    struct TrayViewState
    {
        bool gridEnabled{};
        bool fullScreen{};
        bool slideShow{};
    };

    enum class TrayMenuAction
    {
        ToggleGrid,
        ToggleFullScreen,
        ToggleSlideShow,
        MinimizeToTray
    };
}  // namespace OIV
