#include "StatusNotifierItem.h"
#include "DesktopIdentity.h"

#include <catch2/catch_test_macros.hpp>
#include <gio/gio.h>
#include <gio/gtestdbus.h>

#include <chrono>
#include <array>
#include <fstream>
#include <filesystem>
#include <functional>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <unistd.h>
#include <vector>

namespace
{
    struct TestSessionBus
    {
        TestSessionBus() : bus(g_test_dbus_new(G_TEST_DBUS_NONE)) { g_test_dbus_up(bus); }
        ~TestSessionBus()
        {
            g_test_dbus_down(bus);
            g_object_unref(bus);
        }
        GTestDBus* bus;
    };

    constexpr char WatcherName[]      = "org.kde.StatusNotifierWatcher";
    constexpr char WatcherPath[]      = "/StatusNotifierWatcher";
    constexpr char WatcherInterface[] = "org.kde.StatusNotifierWatcher";
    constexpr char WatcherXml[]       = R"xml(
<node><interface name="org.kde.StatusNotifierWatcher">
  <method name="RegisterStatusNotifierItem"><arg type="s" direction="in"/></method>
</interface></node>)xml";

    void RegisterStatusNotifierItem(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar*, GVariant*,
                                    GDBusMethodInvocation* invocation, gpointer)
    {
        g_dbus_method_invocation_return_value(invocation, nullptr);
    }

    const GDBusInterfaceVTable& WatcherVTable()
    {
        static const GDBusInterfaceVTable table{.method_call = RegisterStatusNotifierItem};
        return table;
    }

    struct ToggleSignalState
    {
        bool gridChecked{};
        bool received{};
    };

    void OnPropertiesUpdated(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar*, GVariant* data,
                             gpointer userData)
    {
        auto& state     = *static_cast<ToggleSignalState*>(userData);
        GVariant* items = g_variant_get_child_value(data, 0);
        for (size_t index = 0; index < g_variant_n_children(items); ++index)
        {
            GVariant* item = g_variant_get_child_value(items, index);
            gint32 id{};
            g_variant_get_child(item, 0, "i", &id);
            if (id == 2)
            {
                GVariant* properties = g_variant_get_child_value(item, 1);
                gint32 checked{};
                if (g_variant_lookup(properties, "toggle-state", "i", &checked))
                {
                    state.gridChecked = checked == 1;
                    state.received    = true;
                }
                g_variant_unref(properties);
            }
            g_variant_unref(item);
        }
        g_variant_unref(items);
    }

    bool WaitFor(const std::function<bool()>& predicate)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!predicate() && std::chrono::steady_clock::now() < deadline)
        {
            while (g_main_context_iteration(nullptr, FALSE))
            {
            }
            g_usleep(1000);
        }
        return predicate();
    }
}  // namespace

TEST_CASE("Linux build packages a valid launcher icon", "[linux][launcher]")
{
    const std::filesystem::path iconPath = std::filesystem::path(OIV_TEST_RESOURCE_DIR) / "OIViewer.png";
    constexpr std::string_view expectedAppId =
#if OIV_OFFICIAL_BUILD
        "org.openimageviewer.OIViewer";
#elif defined(_DEBUG)
        "org.openimageviewer.OIViewer.Debug";
#else
        "org.openimageviewer.OIViewer.Release";
#endif
    CHECK(std::string_view(OIV::Linux::WaylandAppId) == expectedAppId);
    std::ifstream icon(iconPath, std::ios::binary);
    REQUIRE(icon.good());
    std::ifstream expected(OIV_TEST_EXPECTED_ICON_PATH, std::ios::binary);
    REQUIRE(expected.good());
    const std::vector<char> packagedBytes{std::istreambuf_iterator<char>(icon), {}};
    const std::vector<char> expectedBytes{std::istreambuf_iterator<char>(expected), {}};
    CHECK(packagedBytes == expectedBytes);
    std::array<unsigned char, 24> header{};
    std::istringstream packagedStream(std::string(packagedBytes.begin(), packagedBytes.end()));
    packagedStream.read(reinterpret_cast<char*>(header.data()), header.size());
    REQUIRE(packagedStream.gcount() == static_cast<std::streamsize>(header.size()));
    CHECK(header[0] == 0x89);
    CHECK(header[1] == 'P');
    CHECK(header[2] == 'N');
    CHECK(header[3] == 'G');
    const auto readBigEndian = [&](size_t offset)
    {
        return (uint32_t(header[offset]) << 24U) | (uint32_t(header[offset + 1]) << 16U) |
               (uint32_t(header[offset + 2]) << 8U) | uint32_t(header[offset + 3]);
    };
    CHECK(readBigEndian(16) == 192);
    CHECK(readBigEndian(20) == 192);
}

TEST_CASE("StatusNotifierItem exports live view toggle state", "[linux][status-notifier]")
{
    TestSessionBus testBus;
    GError* error{};
    std::unique_ptr<GDBusConnection, decltype(&g_object_unref)> connection(
        g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &error), &g_object_unref);
    REQUIRE(connection != nullptr);
    REQUIRE(error == nullptr);

    std::unique_ptr<GVariant, decltype(&g_variant_unref)> nameReply(
        g_dbus_connection_call_sync(connection.get(), "org.freedesktop.DBus", "/org/freedesktop/DBus",
                                    "org.freedesktop.DBus", "RequestName", g_variant_new("(su)", WatcherName, 4U),
                                    G_VARIANT_TYPE("(u)"), G_DBUS_CALL_FLAGS_NONE, 1000, nullptr, &error),
        &g_variant_unref);
    REQUIRE(nameReply != nullptr);
    REQUIRE(error == nullptr);

    std::unique_ptr<GDBusNodeInfo, decltype(&g_dbus_node_info_unref)> watcherNode(
        g_dbus_node_info_new_for_xml(WatcherXml, &error), &g_dbus_node_info_unref);
    REQUIRE(watcherNode != nullptr);
    REQUIRE(error == nullptr);
    const guint watcherRegistration = g_dbus_connection_register_object(connection.get(), WatcherPath,
                                                                        watcherNode->interfaces[0], &WatcherVTable(),
                                                                        nullptr, nullptr, &error);
    REQUIRE(watcherRegistration != 0);
    REQUIRE(error == nullptr);

    LWS::PlatformContext platform;
    OIV::StatusNotifierItem item(platform, {}, [](std::string) {}, [] {}, [](OIV::TrayMenuAction) {}, [](bool) {});
    REQUIRE(WaitFor([&] { return item.IsAvailable(); }));

    const std::string serviceName = "org.freedesktop.StatusNotifierItem-" + std::to_string(getpid()) + "-1";
    std::unique_ptr<GVariant, decltype(&g_variant_unref)> itemIntrospection(
        g_dbus_connection_call_sync(connection.get(), serviceName.c_str(), "/StatusNotifierItem",
                                    "org.freedesktop.DBus.Introspectable", "Introspect", nullptr,
                                    G_VARIANT_TYPE("(s)"), G_DBUS_CALL_FLAGS_NONE, 2000, nullptr, &error),
        &g_variant_unref);
    REQUIRE(itemIntrospection != nullptr);
    REQUIRE(error == nullptr);
    const gchar* itemXml{};
    g_variant_get(itemIntrospection.get(), "(&s)", &itemXml);
    CHECK(std::string_view(itemXml).find("org.freedesktop.StatusNotifierItem") != std::string_view::npos);
    CHECK(std::string_view(itemXml).find("org.kde.StatusNotifierItem") != std::string_view::npos);

    std::unique_ptr<GVariant, decltype(&g_variant_unref)> idReply(
        g_dbus_connection_call_sync(connection.get(), serviceName.c_str(), "/StatusNotifierItem",
                                    "org.freedesktop.DBus.Properties", "Get",
                                    g_variant_new("(ss)", "org.freedesktop.StatusNotifierItem", "Id"),
                                    G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NONE, 2000, nullptr, &error),
        &g_variant_unref);
    REQUIRE(idReply != nullptr);
    REQUIRE(error == nullptr);
    GVariant* idVariant{};
    g_variant_get(idReply.get(), "(v)", &idVariant);
    CHECK(std::string_view(g_variant_get_string(idVariant, nullptr)) == OIV::Linux::StatusNotifierId);
    g_variant_unref(idVariant);

    auto call                     = [&](const char* method, GVariant* parameters, const GVariantType* replyType)
    {
        GError* callError{};
        auto* result = g_dbus_connection_call_sync(connection.get(), serviceName.c_str(), "/Menu",
                                                   "com.canonical.dbusmenu", method, parameters, replyType,
                                                   G_DBUS_CALL_FLAGS_NONE, 2000, nullptr, &callError);
        if (callError != nullptr)
            g_error_free(callError);
        return result;
    };

    std::unique_ptr<GVariant, decltype(&g_variant_unref)> layoutReply(
        call("GetLayout", g_variant_new("(ii@as)", 0, 1, g_variant_new_strv(nullptr, 0)),
             G_VARIANT_TYPE("(u(ia{sv}av))")),
        &g_variant_unref);
    REQUIRE(layoutReply != nullptr);
    GVariant* layout   = g_variant_get_child_value(layoutReply.get(), 1);
    GVariant* children = g_variant_get_child_value(layout, 2);
    REQUIRE(g_variant_n_children(children) == 5);
    std::vector<std::string> labels;
    for (size_t index = 0; index < g_variant_n_children(children); ++index)
    {
        GVariant* wrapped = g_variant_get_child_value(children, index);
        GVariant* child   = g_variant_get_variant(wrapped);
        GVariant* props   = g_variant_get_child_value(child, 1);
        const gchar* label{};
        REQUIRE(g_variant_lookup(props, "label", "&s", &label));
        labels.emplace_back(label);
        if (index >= 1 && index <= 3)
        {
            const gchar* toggleType{};
            gint32 toggleState{};
            REQUIRE(g_variant_lookup(props, "toggle-type", "&s", &toggleType));
            REQUIRE(g_variant_lookup(props, "toggle-state", "i", &toggleState));
            CHECK(std::string(toggleType) == "checkmark");
            CHECK(toggleState == 0);
        }
        g_variant_unref(props);
        g_variant_unref(child);
        g_variant_unref(wrapped);
    }
    CHECK(labels == std::vector<std::string>{"Quit", "Toggle Grid", "Toggle Full Screen", "Toggle Slideshow",
                                             "Minimize to Tray"});
    g_variant_unref(children);
    g_variant_unref(layout);

    std::unique_ptr<GVariant, decltype(&g_variant_unref)> minimizeReply(
        call("Event", g_variant_new("(isvu)", 5, "clicked", g_variant_new_string(""), 0U), G_VARIANT_TYPE("()")),
        &g_variant_unref);
    REQUIRE(minimizeReply != nullptr);

    ToggleSignalState signalState;
    const guint signalSubscription = g_dbus_connection_signal_subscribe(
        connection.get(), serviceName.c_str(), "com.canonical.dbusmenu", "ItemsPropertiesUpdated", "/Menu", nullptr,
        G_DBUS_SIGNAL_FLAGS_NONE, OnPropertiesUpdated, &signalState, nullptr);
    item.UpdateViewState({.gridEnabled = true, .fullScreen = false, .slideShow = false});
    REQUIRE(WaitFor([&] { return signalState.received; }));
    CHECK(signalState.gridChecked);

    std::unique_ptr<GVariant, decltype(&g_variant_unref)> stateReply(
        call("GetProperty", g_variant_new("(is)", 2, "toggle-state"), G_VARIANT_TYPE("(v)")), &g_variant_unref);
    REQUIRE(stateReply != nullptr);
    GVariant* stateVariant{};
    g_variant_get(stateReply.get(), "(v)", &stateVariant);
    CHECK(g_variant_get_int32(stateVariant) == 1);
    g_variant_unref(stateVariant);

    g_dbus_connection_signal_unsubscribe(connection.get(), signalSubscription);
    g_dbus_connection_unregister_object(connection.get(), watcherRegistration);
}

TEST_CASE("StatusNotifierItem exports a valid application icon", "[linux][status-notifier]")
{
    TestSessionBus testBus;
    GError* error{};
    std::unique_ptr<GDBusConnection, decltype(&g_object_unref)> connection(
        g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &error), &g_object_unref);
    REQUIRE(connection != nullptr);
    REQUIRE(error == nullptr);

    const auto requestName = [&]
    {
        return g_dbus_connection_call_sync(connection.get(), "org.freedesktop.DBus", "/org/freedesktop/DBus",
                                           "org.freedesktop.DBus", "RequestName",
                                           g_variant_new("(su)", WatcherName, 4U), G_VARIANT_TYPE("(u)"),
                                           G_DBUS_CALL_FLAGS_NONE, 1000, nullptr, &error);
    };
    std::unique_ptr<GVariant, decltype(&g_variant_unref)> nameReply(requestName(), &g_variant_unref);
    REQUIRE(nameReply != nullptr);
    REQUIRE(error == nullptr);
    std::unique_ptr<GDBusNodeInfo, decltype(&g_dbus_node_info_unref)> watcherNode(
        g_dbus_node_info_new_for_xml(WatcherXml, &error), &g_dbus_node_info_unref);
    REQUIRE(watcherNode != nullptr);
    const guint watcherRegistration = g_dbus_connection_register_object(
        connection.get(), WatcherPath, watcherNode->interfaces[0], &WatcherVTable(), nullptr, nullptr, &error);
    REQUIRE(watcherRegistration != 0);

    std::vector<std::byte> pixels(16U * 16U * 4U, std::byte{0xff});
    const LWS::BitmapBuffer bitmapBuffer{.pixels = pixels,
                                         .width = 16,
                                         .height = 16,
                                         .rowPitch = 16U * 4U};
    LWS::PlatformContext platform;
    OIV::StatusNotifierItem item(platform, std::make_shared<LWS::Bitmap>(bitmapBuffer), [](std::string) {}, [] {},
                                 [](OIV::TrayMenuAction) {}, [](bool) {});
    REQUIRE(WaitFor([&] { return item.IsAvailable(); }));

    const std::string serviceName = "org.freedesktop.StatusNotifierItem-" + std::to_string(getpid()) + "-1";
    std::unique_ptr<GVariant, decltype(&g_variant_unref)> reply(
        g_dbus_connection_call_sync(connection.get(), serviceName.c_str(), "/StatusNotifierItem",
                                    "org.freedesktop.DBus.Properties", "Get",
                                    g_variant_new("(ss)", "org.freedesktop.StatusNotifierItem", "IconPixmap"),
                                    G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NONE, 2000, nullptr, &error),
        &g_variant_unref);
    REQUIRE(reply != nullptr);
    GVariant* boxed = g_variant_get_child_value(reply.get(), 0);
    GVariant* value = g_variant_get_variant(boxed);
    REQUIRE(g_variant_is_of_type(value, G_VARIANT_TYPE("a(iiay)")));
    REQUIRE(g_variant_n_children(value) == 1);
    GVariant* pixmap = g_variant_get_child_value(value, 0);
    gint32 width{}, height{};
    g_variant_get_child(pixmap, 0, "i", &width);
    g_variant_get_child(pixmap, 1, "i", &height);
    CHECK(width == 16);
    CHECK(height == 16);
    GVariant* data = g_variant_get_child_value(pixmap, 2);
    gsize byteCount{};
    const auto* bytes = static_cast<const uint8_t*>(g_variant_get_fixed_array(data, &byteCount, sizeof(uint8_t)));
    REQUIRE(bytes != nullptr);
    CHECK(byteCount == 16U * 16U * 4U);
    g_variant_unref(data);
    g_variant_unref(pixmap);
    g_variant_unref(value);
    g_variant_unref(boxed);
}
