#include "ViewerLayout.h"
#include <OIVShared/AtomicFile.h>
#include <nlohmann/json.hpp>
#include <fstream>
#include <limits>
#include <span>

namespace OIV
{
    namespace
    {
        using Json = nlohmann::ordered_json;

        std::optional<LWS::Point> ReadIntegerPair(const Json& object, const char* key)
        {
            const auto value = object.find(key);
            if (value == object.end() || !value->is_array() || value->size() != 2 || !(*value)[0].is_number_integer() ||
                !(*value)[1].is_number_integer())
                return std::nullopt;

            const double x     = (*value)[0].get<double>();
            const double y     = (*value)[1].get<double>();
            constexpr auto min = std::numeric_limits<int32_t>::min();
            constexpr auto max = std::numeric_limits<int32_t>::max();
            if (x < min || x > max || y < min || y > max)
                return std::nullopt;
            return LWS::Point{static_cast<int32_t>(x), static_cast<int32_t>(y)};
        }

        bool ReadBool(const Json& object, const char* key, bool fallback)
        {
            const auto value = object.find(key);
            return value != object.end() && value->is_boolean() ? value->get<bool>() : fallback;
        }

        template <typename T>
        T ReadNumber(const Json& object, const char* key, T fallback, T minimum, T maximum)
        {
            const auto value = object.find(key);
            if (value == object.end() || !value->is_number())
                return fallback;
            const double number = value->get<double>();
            return number >= minimum && number <= maximum ? static_cast<T>(number) : fallback;
        }

        bool ReadPlacement(const Json& object, SavedWindowPlacement& placement)
        {
            placement.position      = ReadIntegerPair(object, "position");
            placement.positionScale = ReadNumber(object, "positionScale", placement.positionScale, 0.5, 4.0);
            const auto size         = ReadIntegerPair(object, "clientSize");
            const bool hasSize      = size && size->x > 0 && size->y > 0;
            if (hasSize)
                placement.clientSize = {size->x, size->y};
            return hasSize;
        }

        Json WritePlacement(const SavedWindowPlacement& placement)
        {
            Json object = Json::object();
            if (placement.position)
                object["position"] = {placement.position->x, placement.position->y};
            object["positionScale"] = placement.positionScale;
            object["clientSize"]    = {placement.clientSize.x, placement.clientSize.y};
            return object;
        }
    }  // namespace

    ViewerLayout LoadViewerLayout(const std::filesystem::path& path)
    {
        ViewerLayout layout;
        std::ifstream file(path, std::ios::binary);
        if (!file)
            return layout;

        Json document;
        try
        {
            document = Json::parse(file);
        }
        catch (const Json::exception&)
        {
            return layout;
        }
        if (!document.is_object())
            return layout;

        // Preserve valid fields when an older or manually edited layout has a malformed value.
        const Json emptyObject = Json::object();
        const auto getObject   = [&](const Json& object, const char* key) -> const Json&
        {
            const auto value = object.find(key);
            return value != object.end() && value->is_object() ? *value : emptyObject;
        };

        const auto& main       = getObject(document, "mainWindow");
        layout.hasMainGeometry = ReadPlacement(main, layout.main);
        layout.mainMaximized   = ReadBool(main, "maximized", layout.mainMaximized);

        const auto& sidebar   = getObject(document, "sidebar");
        layout.sidebarVisible = ReadBool(sidebar, "visible", layout.sidebarVisible);
        layout.sidebarWidth   = ReadNumber(sidebar, "width", layout.sidebarWidth, 80.f, 4096.f);

        const auto& thumbnail       = getObject(document, "thumbnailView");
        layout.thumbnailPanelHeight = ReadNumber(thumbnail, "panelHeight", layout.thumbnailPanelHeight, 80.f, 4096.f);
        layout.thumbnailDetached    = ReadBool(thumbnail, "detached", layout.thumbnailDetached);
        layout.thumbnailZoom        = ReadNumber(thumbnail, "zoom", layout.thumbnailZoom, .25f, 4.f);

        const auto& popout          = getObject(thumbnail, "popout");
        layout.hasThumbnailGeometry = ReadPlacement(popout, layout.thumbnail);
        layout.thumbnailMaximized   = ReadBool(popout, "maximized", layout.thumbnailMaximized);
        layout.thumbnailAttached    = ReadBool(popout, "attached", layout.thumbnailAttached);
        ReadPlacement(getObject(document, "settingsWindow"), layout.settings);
        return layout;
    }

    void SaveViewerLayout(const std::filesystem::path& path, const ViewerLayout& layout)
    {
        Json document              = Json::object();
        document["dataVersion"]   = 1;
        Json main                  = WritePlacement(layout.main);
        main["maximized"]          = layout.mainMaximized;
        document["mainWindow"]     = std::move(main);
        Json sidebar               = Json::object();
        sidebar["visible"]         = layout.sidebarVisible;
        sidebar["width"]           = layout.sidebarWidth;
        document["sidebar"]        = std::move(sidebar);
        Json thumbnail             = Json::object();
        thumbnail["panelHeight"] = layout.thumbnailPanelHeight;
        thumbnail["detached"]      = layout.thumbnailDetached;
        thumbnail["zoom"]          = layout.thumbnailZoom;
        Json popout                = WritePlacement(layout.thumbnail);
        popout["maximized"]        = layout.thumbnailMaximized;
        popout["attached"]         = layout.thumbnailAttached;
        thumbnail["popout"]        = std::move(popout);
        document["thumbnailView"] = std::move(thumbnail);
        document["settingsWindow"] = WritePlacement(layout.settings);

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
