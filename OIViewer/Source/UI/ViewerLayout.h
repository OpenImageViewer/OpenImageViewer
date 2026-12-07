#pragma once

#include <LWS/WindowTypes.hpp>
#include <filesystem>
#include <optional>

namespace OIV
{
    struct ViewerLayout
    {
        std::optional<LWS::Point> mainPosition;
        double mainPositionScale = 1.0;
        LWS::LogicalSize mainClientSize{946, 602};
        bool hasMainGeometry{};
        bool mainMaximized{};
        bool sidebarVisible = true;
        float sidebarWidth = 160.f;
        float thumbnailPanelHeight = 240.f;
        bool thumbnailDetached{};
        std::optional<LWS::Point> thumbnailPosition;
        double thumbnailPositionScale = 1.0;
        LWS::LogicalSize thumbnailClientSize{820, 180};
        bool hasThumbnailGeometry{};
        bool thumbnailMaximized{};
        bool thumbnailAttached{};
        float thumbnailZoom = 1.f;
        LWS::LogicalSize settingsClientSize{640, 520};
        std::optional<LWS::Point> settingsPosition;
        double settingsPositionScale = 1.0;
    };

    ViewerLayout LoadViewerLayout(const std::filesystem::path& path);
    void SaveViewerLayout(const std::filesystem::path& path, const ViewerLayout& layout);
}  // namespace OIV
