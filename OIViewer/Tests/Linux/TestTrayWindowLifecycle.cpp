#include "StatusNotifierItem.h"
#include "TrayWindowController.h"

#include <catch2/catch_test_macros.hpp>
#include <gio/gio.h>
#include <gio/gtestdbus.h>
#include <LWS/Window.hpp>

#include <chrono>
#include <cstdlib>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <unistd.h>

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

TEST_CASE("StatusNotifier tray actions hide, restore, and quit the Wayland window",
          "[linux][status-notifier][integration]")
{
    if (!std::getenv("OIV_RUN_WAYLAND_INTEGRATION_TESTS"))
        SKIP("Set OIV_RUN_WAYLAND_INTEGRATION_TESTS=1 to open a real Wayland window");
    if (!std::getenv("WAYLAND_DISPLAY") || !std::getenv("XDG_RUNTIME_DIR"))
        SKIP("Wayland display is not available");

    LWS::PlatformContext platform;
    REQUIRE(platform.Init({.backend = LWS::BackendId::Wayland}) == LWS::Result::Success);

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
    const guint watcherRegistration = g_dbus_connection_register_object(
        connection.get(), WatcherPath, watcherNode->interfaces[0], &WatcherVTable(), nullptr, nullptr, &error);
    REQUIRE(watcherRegistration != 0);
    REQUIRE(error == nullptr);

    {
        LWS::Window window(platform);
        REQUIRE(window.Create({.clientSize = {480, 320}, .visible = true}) == LWS::Result::Success);

        bool trayAvailable{};
        bool minimizeReceived{};
        bool quitRequested{};
        std::string activationToken;
        bool quitFallback{};
        CHECK_FALSE(OIV::Linux::TrayWindowController::Close(window, true, false, [&] { quitFallback = true; }));
        CHECK(quitFallback);
        CHECK(window.IsVisible());
        {
            OIV::StatusNotifierItem item(
                platform, {},
                [&](std::string token)
                {
                    activationToken = std::move(token);
                    OIV::Linux::TrayWindowController::ToggleVisibility(window, activationToken);
                },
                [&]
                {
                    std::ignore = OIV::Linux::TrayWindowController::Close(
                        window, false, trayAvailable,
                        [&]
                        {
                            quitRequested = true;
                            platform.RequestQuit();
                        });
                },
                [&](OIV::TrayMenuAction action)
                {
                    if (action == OIV::TrayMenuAction::MinimizeToTray)
                    {
                        minimizeReceived = true;
                        std::ignore = OIV::Linux::TrayWindowController::Close(
                            window, true, trayAvailable,
                            [&]
                            {
                                quitRequested = true;
                                platform.RequestQuit();
                            });
                    }
                },
                [&](bool available) { trayAvailable = available; });
            REQUIRE(WaitFor([&] { return item.IsAvailable(); }));
            CHECK(platform.ProcessMessages() == LWS::LoopResult::Continue);
            CHECK(trayAvailable);

            const std::string serviceName = "org.freedesktop.StatusNotifierItem-" + std::to_string(getpid()) + "-1";
            auto call = [&](const char* path, const char* interface, const char* method, GVariant* parameters)
            {
                GError* callError{};
                auto* result = g_dbus_connection_call_sync(connection.get(), serviceName.c_str(), path, interface,
                                                           method, parameters, G_VARIANT_TYPE("()"),
                                                           G_DBUS_CALL_FLAGS_NONE, 2000, nullptr, &callError);
                if (callError != nullptr)
                    g_error_free(callError);
                return result;
            };

            std::unique_ptr<GVariant, decltype(&g_variant_unref)> minimizeReply(
                call("/Menu", "com.canonical.dbusmenu", "Event",
                     g_variant_new("(isvu)", 5, "clicked", g_variant_new_int32(0), 0U)),
                &g_variant_unref);
            REQUIRE(minimizeReply != nullptr);
            CHECK(platform.ProcessMessages() == LWS::LoopResult::Continue);
            CHECK(minimizeReceived);
            CHECK_FALSE(window.IsVisible());
            CHECK_FALSE(quitRequested);

            std::unique_ptr<GVariant, decltype(&g_variant_unref)> activateReply(
                call("/StatusNotifierItem", "org.freedesktop.StatusNotifierItem", "Activate",
                     g_variant_new("(ii)", 0, 0)),
                &g_variant_unref);
            REQUIRE(activateReply != nullptr);
            CHECK(platform.ProcessMessages() == LWS::LoopResult::Continue);
            CHECK(window.IsVisible());

            activateReply.reset(call("/StatusNotifierItem", "org.freedesktop.StatusNotifierItem", "Activate",
                                     g_variant_new("(ii)", 0, 0)));
            REQUIRE(activateReply != nullptr);
            CHECK(platform.ProcessMessages() == LWS::LoopResult::Continue);
            CHECK_FALSE(window.IsVisible());
            CHECK(activationToken.empty());
            CHECK_FALSE(quitRequested);

            activateReply.reset(call("/StatusNotifierItem", "org.freedesktop.StatusNotifierItem", "Activate",
                                     g_variant_new("(ii)", 0, 0)));
            REQUIRE(activateReply != nullptr);
            CHECK(platform.ProcessMessages() == LWS::LoopResult::Continue);
            CHECK(window.IsVisible());

            std::unique_ptr<GVariant, decltype(&g_variant_unref)> quitReply(
                call("/Menu", "com.canonical.dbusmenu", "Event",
                     g_variant_new("(isvu)", 1, "clicked", g_variant_new_int32(0), 0U)),
                &g_variant_unref);
            REQUIRE(quitReply != nullptr);
            CHECK(platform.ProcessMessages() == LWS::LoopResult::Quit);
            CHECK(quitRequested);
        }
        REQUIRE(window.Destroy() == LWS::Result::Success);
    }
    CHECK(platform.Shutdown() == LWS::Result::Success);
    g_dbus_connection_unregister_object(connection.get(), watcherRegistration);
}
