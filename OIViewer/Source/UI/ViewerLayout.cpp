#include "ViewerLayout.h"
#include <OIVShared/AtomicFile.h>
#include <nlohmann/json.hpp>
#include <cmath>
#include <fstream>
#include <span>

namespace OIV
{
    namespace
    {
        using Json = nlohmann::ordered_json;

        std::optional<LWS::Point> ReadPosition(const Json& object, const char* key)
        {
            const auto iterator = object.find(key);
            if (iterator == object.end() || !iterator->is_array() || iterator->size() != 2 ||
                !(*iterator)[0].is_number_integer() || !(*iterator)[1].is_number_integer())
                return std::nullopt;
            return LWS::Point{(*iterator)[0].get<int32_t>(), (*iterator)[1].get<int32_t>()};
        }

        LWS::LogicalSize ReadSize(const Json& object, const char* key, LWS::LogicalSize fallback,
                                  bool* wasValid = nullptr)
        {
            if (wasValid)
                *wasValid = false;
            const auto iterator = object.find(key);
            if (iterator == object.end() || !iterator->is_array() || iterator->size() != 2 ||
                !(*iterator)[0].is_number_integer() || !(*iterator)[1].is_number_integer())
                return fallback;
            const LWS::LogicalSize size{(*iterator)[0].get<int32_t>(), (*iterator)[1].get<int32_t>()};
            if (size.x <= 0 || size.y <= 0)
                return fallback;
            if (wasValid)
                *wasValid = true;
            return size;
        }

        float ReadPositiveSize(const Json& object, const char* key, float fallback)
        {
            const auto iterator = object.find(key);
            if (iterator == object.end() || !iterator->is_number())
                return fallback;
            const float size = iterator->get<float>();
            return std::isfinite(size) && size >= 80.f && size <= 4096.f ? size : fallback;
        }

        void WritePosition(Json& object, const char* key, const std::optional<LWS::Point>& position)
        {
            if (position)
                object[key] = {position->x, position->y};
            else
                object.erase(key);
        }
    }  // namespace

    ViewerLayout LoadViewerLayout(const std::filesystem::path& path)
    {
        ViewerLayout layout;
        try
        {
            std::ifstream file(path, std::ios::binary);
            if (!file)
                return layout;
            const Json document = Json::parse(file);
            if (!document.is_object())
                return layout;

            const Json emptyObject = Json::object();
            const auto getObject = [&](const char* key) -> const Json&
            {
                const auto iterator = document.find(key);
                return iterator != document.end() && iterator->is_object() ? *iterator : emptyObject;
            };

            const auto& main = getObject("mainWindow");
            layout.mainPosition = ReadPosition(main, "position");
            layout.mainClientSize = ReadSize(main, "clientSize", layout.mainClientSize, &layout.hasMainGeometry);
            layout.mainMaximized = main.value("maximized", layout.mainMaximized);
            const double positionScale = main.value("positionScale", layout.mainPositionScale);
            if (std::isfinite(positionScale) && positionScale >= 0.5 && positionScale <= 4.0)
                layout.mainPositionScale = positionScale;

            const auto& sidebar = getObject("sidebar");
            layout.sidebarVisible = sidebar.value("visible", layout.sidebarVisible);
            layout.sidebarWidth = ReadPositiveSize(sidebar, "width", layout.sidebarWidth);

            const auto& thumbnail = getObject("thumbnailView");
            layout.thumbnailPanelHeight = ReadPositiveSize(thumbnail, "panelHeight", layout.thumbnailPanelHeight);
            layout.thumbnailDetached = thumbnail.value("detached", layout.thumbnailDetached);
            const float zoom = thumbnail.value("zoom", layout.thumbnailZoom);
            if (std::isfinite(zoom) && zoom >= .25f && zoom <= 4.f)
                layout.thumbnailZoom = zoom;

            const auto& popout = thumbnail.contains("popout") && thumbnail["popout"].is_object()
                                     ? thumbnail["popout"]
                                     : emptyObject;
            layout.thumbnailPosition = ReadPosition(popout, "position");
            const double popoutPositionScale = popout.value("positionScale", layout.thumbnailPositionScale);
            if (std::isfinite(popoutPositionScale) && popoutPositionScale >= 0.5 && popoutPositionScale <= 4.0)
                layout.thumbnailPositionScale = popoutPositionScale;
            layout.thumbnailClientSize =
                ReadSize(popout, "clientSize", layout.thumbnailClientSize, &layout.hasThumbnailGeometry);
            layout.thumbnailMaximized = popout.value("maximized", layout.thumbnailMaximized);
            layout.thumbnailAttached = popout.value("attached", layout.thumbnailAttached);

            const auto& settings = getObject("settingsWindow");
            layout.settingsClientSize = ReadSize(settings, "clientSize", layout.settingsClientSize);
            layout.settingsPosition = ReadPosition(settings, "position");
            const double settingsPositionScale = settings.value("positionScale", layout.settingsPositionScale);
            if (std::isfinite(settingsPositionScale) && settingsPositionScale >= 0.5 && settingsPositionScale <= 4.0)
                layout.settingsPositionScale = settingsPositionScale;
        }
        catch (const std::exception&)
        {
        }
        return layout;
    }

    void SaveViewerLayout(const std::filesystem::path& path, const ViewerLayout& layout)
    {
        Json document       = Json::object();
        Json main           = Json::object();
        WritePosition(main, "position", layout.mainPosition);
        main["positionScale"]    = layout.mainPositionScale;
        main["clientSize"]       = {layout.mainClientSize.x, layout.mainClientSize.y};
        main["maximized"]        = layout.mainMaximized;
        document["mainWindow"]   = std::move(main);
        Json sidebar             = Json::object();
        sidebar["visible"]       = layout.sidebarVisible;
        sidebar["width"]         = layout.sidebarWidth;
        document["sidebar"]      = std::move(sidebar);
        Json thumbnail           = Json::object();
        thumbnail["panelHeight"] = layout.thumbnailPanelHeight;
        thumbnail["detached"]    = layout.thumbnailDetached;
        thumbnail["zoom"]        = layout.thumbnailZoom;
        Json popout              = Json::object();
        WritePosition(popout, "position", layout.thumbnailPosition);
        popout["positionScale"]   = layout.thumbnailPositionScale;
        popout["clientSize"]      = {layout.thumbnailClientSize.x, layout.thumbnailClientSize.y};
        popout["maximized"]       = layout.thumbnailMaximized;
        popout["attached"]        = layout.thumbnailAttached;
        thumbnail["popout"]       = std::move(popout);
        document["thumbnailView"] = std::move(thumbnail);
        Json settings             = Json::object();
        WritePosition(settings, "position", layout.settingsPosition);
        settings["positionScale"] = layout.settingsPositionScale;
        settings["clientSize"]    = {layout.settingsClientSize.x, layout.settingsClientSize.y};
        document["settingsWindow"] = std::move(settings);

        std::string text = document.dump(2) + "\n";
        std::string crlf;
        crlf.reserve(text.size());
        for (const char character : text)
        {
            if (character == '\n')
                crlf += '\r';
            crlf += character;
        }
        WriteFileAtomically(path, std::as_bytes(std::span(crlf.data(), crlf.size())));
    }
}  // namespace OIV
