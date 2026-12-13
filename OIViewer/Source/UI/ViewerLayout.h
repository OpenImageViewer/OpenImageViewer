#pragma once

#include "WindowPlacement.h"
#include <filesystem>

namespace OIV
{
    struct ViewerLayout
    {
        SavedWindowPlacement main{{}, {946, 602}};
        bool hasMainGeometry{};
        bool mainMaximized{};
        bool sidebarVisible = true;
        float sidebarWidth = 160.f;
        float thumbnailPanelHeight = 240.f;
        bool thumbnailDetached{};
        SavedWindowPlacement thumbnail{{}, {820, 180}};
        bool hasThumbnailGeometry{};
        bool thumbnailMaximized{};
        bool thumbnailAttached{};
        float thumbnailZoom = 1.f;
        SavedWindowPlacement settings{{}, {640, 520}};
    };

    ViewerLayout LoadViewerLayout(const std::filesystem::path& path);
    void SaveViewerLayout(const std::filesystem::path& path, const ViewerLayout& layout);
}  // namespace OIV
