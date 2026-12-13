#include "StatusNotifierItem.h"
#include "DesktopIdentity.h"

#include <gio/gio.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <unistd.h>
#include <vector>

namespace OIV
{
    namespace
    {
        constexpr char ItemPath[]           = "/StatusNotifierItem";
        constexpr char MenuPath[]           = "/Menu";
        constexpr gint32 MenuRoot           = 0;
        constexpr gint32 QuitItem           = 1;
        constexpr gint32 GridItem           = 2;
        constexpr gint32 FullScreenItem     = 3;
        constexpr gint32 SlideShowItem      = 4;
        constexpr gint32 MinimizeToTrayItem = 5;
        constexpr uint32_t GridState        = 1U << 0U;
        constexpr uint32_t FullScreenState  = 1U << 1U;
        constexpr uint32_t SlideShowState   = 1U << 2U;
        constexpr char WatcherName[]        = "org.kde.StatusNotifierWatcher";
        constexpr char WatcherPath[]        = "/StatusNotifierWatcher";
        constexpr char WatcherInterface[]   = "org.kde.StatusNotifierWatcher";

        // Plasma uses the KDE interface name. Other hosts can use the freedesktop name.
        constexpr std::array ItemInterfaces{"org.freedesktop.StatusNotifierItem", "org.kde.StatusNotifierItem"};
        constexpr char ItemIntrospection[] = R"xml(">
    <method name="Activate"><arg type="i" direction="in"/><arg type="i" direction="in"/></method>
    <method name="SecondaryActivate"><arg type="i" direction="in"/><arg type="i" direction="in"/></method>
    <method name="ContextMenu"><arg type="i" direction="in"/><arg type="i" direction="in"/></method>
    <method name="Scroll"><arg type="i" direction="in"/><arg type="s" direction="in"/></method>
    <method name="ProvideXdgActivationToken"><arg type="s" direction="in"/></method>
    <property name="Category" type="s" access="read"/>
    <property name="Id" type="s" access="read"/>
    <property name="Title" type="s" access="read"/>
    <property name="Status" type="s" access="read"/>
    <property name="WindowId" type="u" access="read"/>
    <property name="IconName" type="s" access="read"/>
    <property name="IconPixmap" type="a(iiay)" access="read"/>
    <property name="OverlayIconName" type="s" access="read"/>
    <property name="OverlayIconPixmap" type="a(iiay)" access="read"/>
    <property name="AttentionIconName" type="s" access="read"/>
    <property name="AttentionIconPixmap" type="a(iiay)" access="read"/>
    <property name="AttentionMovieName" type="s" access="read"/>
    <property name="ToolTip" type="(sa(iiay)ss)" access="read"/>
    <property name="ItemIsMenu" type="b" access="read"/>
    <property name="Menu" type="o" access="read"/>
    <signal name="NewTitle"/>
    <signal name="NewIcon"/>
    <signal name="NewAttentionIcon"/>
    <signal name="NewOverlayIcon"/>
    <signal name="NewToolTip"/>
    <signal name="NewStatus"><arg type="s"/></signal>
  </interface>
</node>)xml";

        // The tray host renders this menu on its own surface, even when the viewer is hidden.
        constexpr char MenuIntrospection[] = R"xml(
<node>
  <interface name="com.canonical.dbusmenu">
    <method name="GetLayout">
      <arg type="i" direction="in"/><arg type="i" direction="in"/><arg type="as" direction="in"/>
      <arg type="u" direction="out"/><arg type="(ia{sv}av)" direction="out"/>
    </method>
    <method name="GetGroupProperties">
      <arg type="ai" direction="in"/><arg type="as" direction="in"/><arg type="a(ia{sv})" direction="out"/>
    </method>
    <method name="GetProperty">
      <arg type="i" direction="in"/><arg type="s" direction="in"/><arg type="v" direction="out"/>
    </method>
    <method name="Event">
      <arg type="i" direction="in"/><arg type="s" direction="in"/><arg type="v" direction="in"/>
      <arg type="u" direction="in"/>
    </method>
    <method name="EventGroup">
      <arg type="a(isvu)" direction="in"/><arg type="ai" direction="out"/>
    </method>
    <method name="AboutToShow"><arg type="i" direction="in"/><arg type="b" direction="out"/></method>
    <method name="AboutToShowGroup">
      <arg type="ai" direction="in"/><arg type="ai" direction="out"/><arg type="ai" direction="out"/>
    </method>
    <signal name="ItemsPropertiesUpdated"><arg type="a(ia{sv})"/><arg type="a(ias)"/></signal>
    <property name="Version" type="u" access="read"/>
    <property name="TextDirection" type="s" access="read"/>
    <property name="Status" type="s" access="read"/>
    <property name="IconThemePath" type="as" access="read"/>
  </interface>
</node>)xml";

        bool IsMenuItem(gint32 id)
        {
            return id >= MenuRoot && id <= MinimizeToTrayItem;
        }

        const char* MenuItemLabel(gint32 id)
        {
            switch (id)
            {
                case QuitItem:
                    return "Quit";
                case GridItem:
                    return "Toggle Grid";
                case FullScreenItem:
                    return "Toggle Full Screen";
                case SlideShowItem:
                    return "Toggle Slideshow";
                case MinimizeToTrayItem:
                    return "Minimize to Tray";
                default:
                    return "";
            }
        }

        std::optional<TrayMenuAction> MenuItemAction(gint32 id)
        {
            switch (id)
            {
                case GridItem:
                    return TrayMenuAction::ToggleGrid;
                case FullScreenItem:
                    return TrayMenuAction::ToggleFullScreen;
                case SlideShowItem:
                    return TrayMenuAction::ToggleSlideShow;
                case MinimizeToTrayItem:
                    return TrayMenuAction::MinimizeToTray;
                default:
                    return std::nullopt;
            }
        }

        bool PropertyRequested(GVariant* names, const char* property)
        {
            if (g_variant_n_children(names) == 0)
                return true;

            GVariantIter iter;
            g_variant_iter_init(&iter, names);
            const gchar* requested{};
            while (g_variant_iter_next(&iter, "&s", &requested))
                if (std::strcmp(requested, property) == 0)
                    return true;
            return false;
        }

        uint32_t ToggleStateMask(gint32 id)
        {
            switch (id)
            {
                case GridItem:
                    return GridState;
                case FullScreenItem:
                    return FullScreenState;
                case SlideShowItem:
                    return SlideShowState;
                default:
                    return 0;
            }
        }

        GVariant* MenuProperties(gint32 id, GVariant* names, uint32_t state)
        {
            GVariantBuilder properties;
            g_variant_builder_init(&properties, G_VARIANT_TYPE_VARDICT);
            if (id == MenuRoot && PropertyRequested(names, "children-display"))
                g_variant_builder_add(&properties, "{sv}", "children-display", g_variant_new_string("submenu"));
            else if (MenuItemLabel(id)[0] != '\0' && PropertyRequested(names, "label"))
                g_variant_builder_add(&properties, "{sv}", "label", g_variant_new_string(MenuItemLabel(id)));

            const uint32_t toggleMask = ToggleStateMask(id);
            if (toggleMask != 0)
            {
                if (PropertyRequested(names, "toggle-type"))
                    g_variant_builder_add(&properties, "{sv}", "toggle-type", g_variant_new_string("checkmark"));
                if (PropertyRequested(names, "toggle-state"))
                    g_variant_builder_add(&properties, "{sv}", "toggle-state",
                                          g_variant_new_int32((state & toggleMask) != 0 ? 1 : 0));
            }
            return g_variant_builder_end(&properties);
        }

        GVariant* MenuLayout(gint32 id, gint32 depth, GVariant* names, uint32_t state)
        {
            GVariantBuilder children;
            g_variant_builder_init(&children, G_VARIANT_TYPE("av"));
            if (id == MenuRoot && depth != 0)
                for (gint32 item = QuitItem; item <= MinimizeToTrayItem; ++item)
                    g_variant_builder_add(&children, "v", MenuLayout(item, 0, names, state));
            return g_variant_new("(i@a{sv}av)", id, MenuProperties(id, names, state), &children);
        }

        GVariant* EmptyPixmaps()
        {
            return g_variant_new_array(G_VARIANT_TYPE("(iiay)"), nullptr, 0);
        }

        GVariant* MakeIconPixmap(const LWS::BitmapSharedPtr& icon)
        {
            GVariantBuilder builder;
            g_variant_builder_init(&builder, G_VARIANT_TYPE("a(iiay)"));
            if (icon)
            {
                const auto bitmap = icon->GetBuffer();
                if (bitmap.format == LWS::BitmapPixelFormat::Bgra8Premultiplied &&
                    bitmap.rowOrder == LWS::BitmapRowOrder::TopDown && bitmap.width > 0 && bitmap.height > 0 &&
                    bitmap.width <= 512 && bitmap.height <= 512 && bitmap.rowPitch >= bitmap.width * 4U &&
                    bitmap.pixels.size() / bitmap.rowPitch >= bitmap.height)
                {
                    std::vector<uint8_t> argb(static_cast<size_t>(bitmap.width) * bitmap.height * 4U);
                    for (uint32_t y = 0; y < bitmap.height; ++y)
                        for (uint32_t x = 0; x < bitmap.width; ++x)
                        {
                            const auto* source = bitmap.pixels.data() + static_cast<size_t>(y) * bitmap.rowPitch +
                                                 x * 4U;
                            auto* destination   = argb.data() + (static_cast<size_t>(y) * bitmap.width + x) * 4U;
                            const uint8_t alpha = std::to_integer<uint8_t>(source[3]);
                            destination[0]      = alpha;
                            for (size_t channel = 0; channel < 3; ++channel)
                            {
                                const uint8_t premultiplied = std::to_integer<uint8_t>(source[2U - channel]);
                                destination[channel + 1] =
                                    alpha == 0 ? 0
                                               : static_cast<uint8_t>(std::min(
                                                     255U, (static_cast<unsigned>(premultiplied) * 255U + alpha / 2U) /
                                                               alpha));
                            }
                        }
                    GVariant* pixels = g_variant_new_fixed_array(G_VARIANT_TYPE_BYTE, argb.data(), argb.size(),
                                                                 sizeof(uint8_t));
                    g_variant_builder_add(&builder, "(ii@ay)", static_cast<gint32>(bitmap.width),
                                          static_cast<gint32>(bitmap.height), pixels);
                }
            }
            return g_variant_ref_sink(g_variant_builder_end(&builder));
        }
    }  // namespace

    class StatusNotifierItem::Impl final
    {
      public:

        Impl(LWS::PlatformContext& platform, LWS::BitmapSharedPtr icon, ActivateHandler activateHandler,
             QuitHandler quitHandler, MenuActionHandler menuActionHandler, AvailabilityHandler availabilityHandler)
            : fPlatform(platform), fIconPixmap(MakeIconPixmap(icon), &g_variant_unref),
              fActivateHandler(std::move(activateHandler)), fQuitHandler(std::move(quitHandler)),
              fMenuActionHandler(std::move(menuActionHandler)), fAvailabilityHandler(std::move(availabilityHandler)),
              fThread([this] { Run(); })
        {
        }

        ~Impl()
        {
            GMainContext* context{};
            {
                std::unique_lock lock(fMutex);
                fReady.wait(lock, [this] { return fMainContext != nullptr || fFinished; });
                if (fMainContext != nullptr)
                    context = g_main_context_ref(fMainContext);
            }
            if (context != nullptr)
            {
                g_main_context_invoke(
                    context,
                    [](gpointer data)
                    {
                        auto& self = *static_cast<Impl*>(data);
                        if (self.fMainLoop != nullptr)
                            g_main_loop_quit(self.fMainLoop);
                        return G_SOURCE_REMOVE;
                    },
                    this);
                g_main_context_unref(context);
            }
            if (fThread.joinable())
                fThread.join();
        }

        [[nodiscard]] bool IsAvailable() const { return fAvailable.load(std::memory_order_acquire); }

        // Publish a UI-thread snapshot on the D-Bus context so menu hosts never read viewer state cross-thread.
        void UpdateViewState(const TrayViewState& state)
        {
            const uint32_t stateBits = (state.gridEnabled ? GridState : 0U) |
                                       (state.fullScreen ? FullScreenState : 0U) |
                                       (state.slideShow ? SlideShowState : 0U);
            if (fViewState.exchange(stateBits, std::memory_order_acq_rel) == stateBits)
                return;

            GMainContext* context{};
            {
                std::lock_guard lock(fMutex);
                if (fMainContext != nullptr)
                    context = g_main_context_ref(fMainContext);
            }
            if (context != nullptr)
            {
                g_main_context_invoke(context, EmitViewStateChanged, this);
                g_main_context_unref(context);
            }
        }

      private:

        static gboolean EmitViewStateChanged(gpointer data)
        {
            auto& self = *static_cast<Impl*>(data);
            if (self.fConnection != nullptr)
            {
                GVariantBuilder updates;
                g_variant_builder_init(&updates, G_VARIANT_TYPE("a(ia{sv})"));
                const uint32_t state = self.fViewState.load(std::memory_order_acquire);
                for (gint32 id = GridItem; id <= SlideShowItem; ++id)
                {
                    GVariantBuilder properties;
                    g_variant_builder_init(&properties, G_VARIANT_TYPE_VARDICT);
                    g_variant_builder_add(&properties, "{sv}", "toggle-state",
                                          g_variant_new_int32((state & ToggleStateMask(id)) != 0 ? 1 : 0));
                    g_variant_builder_add(&updates, "(i@a{sv})", id, g_variant_builder_end(&properties));
                }
                GVariantBuilder removed;
                g_variant_builder_init(&removed, G_VARIANT_TYPE("a(ias)"));
                g_dbus_connection_emit_signal(self.fConnection, nullptr, MenuPath, "com.canonical.dbusmenu",
                                              "ItemsPropertiesUpdated",
                                              g_variant_new("(@a(ia{sv})@a(ias))", g_variant_builder_end(&updates),
                                                            g_variant_builder_end(&removed)),
                                              nullptr);
            }
            return G_SOURCE_REMOVE;
        }

        static void MethodCall(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* method,
                               GVariant* parameters, GDBusMethodInvocation* invocation, gpointer data)
        {
            auto& self = *static_cast<Impl*>(data);
            if (std::strcmp(method, "ProvideXdgActivationToken") == 0)
            {
                const gchar* token{};
                g_variant_get(parameters, "(&s)", &token);
                self.fActivationToken = token;
            }
            else if (std::strcmp(method, "Activate") == 0)
            {
                static_cast<void>(self.fPlatform.PostTask(
                    [activate = self.fActivateHandler, token = std::exchange(self.fActivationToken, {})]() mutable
                    { activate(std::move(token)); }));
            }
            else
                self.fActivationToken.clear();
            g_dbus_method_invocation_return_value(invocation, nullptr);
        }

        static GVariant* GetProperty(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* property,
                                     GError**, gpointer data)
        {
            auto& self = *static_cast<Impl*>(data);
            if (std::strcmp(property, "Category") == 0)
                return g_variant_new_string("ApplicationStatus");
            if (std::strcmp(property, "Id") == 0)
                return g_variant_new_string(Linux::StatusNotifierId);
            if (std::strcmp(property, "Title") == 0)
                return g_variant_new_string("Open Image Viewer");
            if (std::strcmp(property, "Status") == 0)
                return g_variant_new_string("Active");
            if (std::strcmp(property, "WindowId") == 0)
                return g_variant_new_uint32(0);
            if (std::strcmp(property, "IconName") == 0)
                // The app icon is embedded as IconPixmap. Advertising an uninstalled theme icon name makes
                // StatusNotifier hosts prefer that missing name and can leave the tray item blank.
                return g_variant_new_string("");
            if (std::strcmp(property, "IconPixmap") == 0)
                return g_variant_ref(self.fIconPixmap.get());
            if (std::strcmp(property, "OverlayIconName") == 0 || std::strcmp(property, "AttentionIconName") == 0 ||
                std::strcmp(property, "AttentionMovieName") == 0)
                return g_variant_new_string("");
            if (std::strcmp(property, "OverlayIconPixmap") == 0 || std::strcmp(property, "AttentionIconPixmap") == 0)
                return EmptyPixmaps();
            if (std::strcmp(property, "ToolTip") == 0)
                return g_variant_new("(s@a(iiay)ss)", "", g_variant_ref(self.fIconPixmap.get()), "Open Image Viewer",
                                     "");
            if (std::strcmp(property, "ItemIsMenu") == 0)
                return g_variant_new_boolean(false);
            if (std::strcmp(property, "Menu") == 0)
                return g_variant_new_object_path(MenuPath);
            return nullptr;
        }

        static const GDBusInterfaceVTable& VTable()
        {
            static const GDBusInterfaceVTable vtable{.method_call = MethodCall, .get_property = GetProperty};
            return vtable;
        }

        static GVariant* GetMenuProperty(GDBusConnection*, const gchar*, const gchar*, const gchar*,
                                         const gchar* property, GError**, gpointer)
        {
            if (std::strcmp(property, "Version") == 0)
                return g_variant_new_uint32(4);
            if (std::strcmp(property, "TextDirection") == 0)
                return g_variant_new_string("ltr");
            if (std::strcmp(property, "Status") == 0)
                return g_variant_new_string("normal");
            if (std::strcmp(property, "IconThemePath") == 0)
                return g_variant_new_strv(nullptr, 0);
            return nullptr;
        }

        static void MenuMethodCall(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* method,
                                   GVariant* parameters, GDBusMethodInvocation* invocation, gpointer data)
        {
            auto& self = *static_cast<Impl*>(data);
            GVariant* reply{};
            bool quit{};
            std::vector<TrayMenuAction> actions;
            if (std::strcmp(method, "GetLayout") == 0)
            {
                gint32 id{}, depth{};
                GVariant* names{};
                g_variant_get(parameters, "(ii@as)", &id, &depth, &names);
                if (IsMenuItem(id))
                    reply = g_variant_new("(u@(ia{sv}av))", 1U,
                                          MenuLayout(id, depth, names,
                                                     self.fViewState.load(std::memory_order_acquire)));
                g_variant_unref(names);
            }
            else if (std::strcmp(method, "GetGroupProperties") == 0)
            {
                GVariantIter* ids{};
                GVariant* names{};
                g_variant_get(parameters, "(ai@as)", &ids, &names);
                GVariantBuilder items;
                g_variant_builder_init(&items, G_VARIANT_TYPE("a(ia{sv})"));
                const auto add = [&](gint32 id)
                {
                    g_variant_builder_add(&items, "(i@a{sv})", id,
                                          MenuProperties(id, names, self.fViewState.load(std::memory_order_acquire)));
                };
                if (g_variant_iter_n_children(ids) == 0)
                {
                    add(MenuRoot);
                    for (gint32 item = QuitItem; item <= MinimizeToTrayItem; ++item)
                        add(item);
                }
                for (gint32 id{}; g_variant_iter_next(ids, "i", &id);)
                    if (IsMenuItem(id))
                        add(id);
                reply = g_variant_new("(a(ia{sv}))", &items);
                g_variant_iter_free(ids);
                g_variant_unref(names);
            }
            else if (std::strcmp(method, "GetProperty") == 0)
            {
                gint32 id{};
                const gchar* name{};
                g_variant_get(parameters, "(i&s)", &id, &name);
                if (id != MenuRoot && MenuItemLabel(id)[0] != '\0' && std::strcmp(name, "label") == 0)
                    reply = g_variant_new("(v)", g_variant_new_string(MenuItemLabel(id)));
                else if (id == MenuRoot && std::strcmp(name, "children-display") == 0)
                    reply = g_variant_new("(v)", g_variant_new_string("submenu"));
                else if (ToggleStateMask(id) != 0 && std::strcmp(name, "toggle-type") == 0)
                    reply = g_variant_new("(v)", g_variant_new_string("checkmark"));
                else if (ToggleStateMask(id) != 0 && std::strcmp(name, "toggle-state") == 0)
                    reply = g_variant_new("(v)", g_variant_new_int32((self.fViewState.load(std::memory_order_acquire) &
                                                                      ToggleStateMask(id)) != 0
                                                                         ? 1
                                                                         : 0));
                else if (IsMenuItem(id) && (std::strcmp(name, "enabled") == 0 || std::strcmp(name, "visible") == 0))
                    reply = g_variant_new("(v)", g_variant_new_boolean(true));
            }
            else if (std::strcmp(method, "Event") == 0)
            {
                gint32 id{};
                const gchar* event{};
                g_variant_get_child(parameters, 0, "i", &id);
                g_variant_get_child(parameters, 1, "&s", &event);
                if (IsMenuItem(id))
                {
                    quit = id == QuitItem && std::strcmp(event, "clicked") == 0;
                    if (std::strcmp(event, "clicked") == 0)
                    {
                        if (auto action = MenuItemAction(id))
                            actions.emplace_back(*action);
                    }
                    reply = g_variant_new("()");
                }
            }
            else if (std::strcmp(method, "EventGroup") == 0 || std::strcmp(method, "AboutToShowGroup") == 0)
            {
                const bool events = std::strcmp(method, "EventGroup") == 0;
                GVariantBuilder errors;
                g_variant_builder_init(&errors, G_VARIANT_TYPE("ai"));
                GVariant* entries = g_variant_get_child_value(parameters, 0);
                GVariantIter iter;
                g_variant_iter_init(&iter, entries);
                while (auto* entry = g_variant_iter_next_value(&iter))
                {
                    gint32 id{};
                    if (events)
                    {
                        const gchar* event{};
                        g_variant_get_child(entry, 0, "i", &id);
                        g_variant_get_child(entry, 1, "&s", &event);
                        quit |= id == QuitItem && std::strcmp(event, "clicked") == 0;
                        if (std::strcmp(event, "clicked") == 0)
                        {
                            if (auto action = MenuItemAction(id))
                                actions.emplace_back(*action);
                        }
                    }
                    else
                        id = g_variant_get_int32(entry);
                    if (!IsMenuItem(id))
                        g_variant_builder_add(&errors, "i", id);
                    g_variant_unref(entry);
                }
                g_variant_unref(entries);
                auto* invalidIds = g_variant_builder_end(&errors);
                reply            = events ? g_variant_new("(@ai)", invalidIds)
                                          : g_variant_new("(@ai@ai)", g_variant_new_array(G_VARIANT_TYPE_INT32, nullptr, 0),
                                                          invalidIds);
            }
            else if (std::strcmp(method, "AboutToShow") == 0)
            {
                gint32 id{};
                g_variant_get(parameters, "(i)", &id);
                if (IsMenuItem(id))
                    reply = g_variant_new("(b)", false);
            }

            if (reply == nullptr)
            {
                g_dbus_method_invocation_return_error_literal(invocation, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS,
                                                              "Unknown tray menu item or property");
                return;
            }
            g_dbus_method_invocation_return_value(invocation, reply);
            if (quit)
                static_cast<void>(self.fPlatform.PostTask(self.fQuitHandler));
            for (auto& action : actions)
            {
                auto handler = self.fMenuActionHandler;
                static_cast<void>(
                    self.fPlatform.PostTask([handler = std::move(handler), action = std::move(action)]() mutable
                                            { handler(action); }));
            }
        }

        static void WatcherAppeared(GDBusConnection*, const gchar*, const gchar*, gpointer data)
        {
            auto& self = *static_cast<Impl*>(data);
            GError* error{};
            GVariant* reply = g_dbus_connection_call_sync(self.fConnection, WatcherName, WatcherPath, WatcherInterface,
                                                          "RegisterStatusNotifierItem",
                                                          g_variant_new("(s)", self.fServiceName.c_str()), nullptr,
                                                          G_DBUS_CALL_FLAGS_NONE, 1500, nullptr, &error);
            const bool registered = reply != nullptr;
            if (reply != nullptr)
                g_variant_unref(reply);
            g_clear_error(&error);
            self.SetAvailable(registered);
        }

        static void WatcherVanished(GDBusConnection*, const gchar*, gpointer data)
        {
            static_cast<Impl*>(data)->SetAvailable(false);
        }

        static void ConnectionClosed(GDBusConnection*, gboolean, GError*, gpointer data)
        {
            auto& self = *static_cast<Impl*>(data);
            self.SetAvailable(false);
            if (self.fMainLoop != nullptr)
                g_main_loop_quit(self.fMainLoop);
        }

        void SetAvailable(bool available)
        {
            if (fAvailable.exchange(available, std::memory_order_acq_rel) == available)
                return;
            auto handler = fAvailabilityHandler;
            static_cast<void>(fPlatform.PostTask([handler = std::move(handler), available] { handler(available); }));
        }

        void Run()
        {
            GMainContext* context = g_main_context_new();
            g_main_context_push_thread_default(context);
            {
                std::lock_guard lock(fMutex);
                fMainLoop    = g_main_loop_new(context, FALSE);
                fMainContext = context;
                fReady.notify_all();
            }

            GError* error{};
            std::array<guint, ItemInterfaces.size()> registrations{};
            guint menuRegistration{};
            fConnection = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &error);
            if (fConnection != nullptr)
            {
                g_dbus_connection_set_exit_on_close(fConnection, FALSE);
                g_signal_connect(fConnection, "closed", G_CALLBACK(ConnectionClosed), this);
                for (size_t index = 0; index < ItemInterfaces.size(); ++index)
                {
                    const auto xml = std::string{"<node><interface name=\""} + ItemInterfaces[index] +
                                     ItemIntrospection;
                    GDBusNodeInfo* node = g_dbus_node_info_new_for_xml(xml.c_str(), &error);
                    if (node == nullptr)
                        break;
                    registrations[index] = g_dbus_connection_register_object(fConnection, ItemPath, node->interfaces[0],
                                                                             &VTable(), this, nullptr, &error);
                    g_dbus_node_info_unref(node);
                    if (registrations[index] == 0)
                        break;
                }
                if (std::ranges::all_of(registrations, [](guint registration) { return registration != 0; }))
                {
                    static const GDBusInterfaceVTable menuVTable{.method_call  = MenuMethodCall,
                                                                 .get_property = GetMenuProperty};
                    if (auto* node = g_dbus_node_info_new_for_xml(MenuIntrospection, &error))
                    {
                        menuRegistration = g_dbus_connection_register_object(fConnection, MenuPath, node->interfaces[0],
                                                                             &menuVTable, this, nullptr, &error);
                        g_dbus_node_info_unref(node);
                    }
                }
                if (menuRegistration != 0)
                {
                    fServiceName    = "org.freedesktop.StatusNotifierItem-" + std::to_string(getpid()) + "-1";
                    GVariant* reply = g_dbus_connection_call_sync(
                        fConnection, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
                        "RequestName", g_variant_new("(su)", fServiceName.c_str(), 4U), G_VARIANT_TYPE("(u)"),
                        G_DBUS_CALL_FLAGS_NONE, 1000, nullptr, &error);
                    guint32 nameResult{};
                    if (reply != nullptr)
                    {
                        g_variant_get(reply, "(u)", &nameResult);
                        g_variant_unref(reply);
                    }
                    if (nameResult == 1 || nameResult == 4)
                        fWatcherWatch = g_bus_watch_name_on_connection(fConnection, WatcherName,
                                                                       G_BUS_NAME_WATCHER_FLAGS_NONE, WatcherAppeared,
                                                                       WatcherVanished, this, nullptr);
                }
            }
            g_clear_error(&error);
            if (fConnection != nullptr)
                g_main_loop_run(fMainLoop);
            SetAvailable(false);
            if (fWatcherWatch != 0)
                g_bus_unwatch_name(fWatcherWatch);
            if (fConnection != nullptr)
            {
                if (menuRegistration != 0)
                    g_dbus_connection_unregister_object(fConnection, menuRegistration);
                for (const auto registration : registrations)
                    if (registration != 0)
                        g_dbus_connection_unregister_object(fConnection, registration);
                g_signal_handlers_disconnect_by_data(fConnection, this);
                g_object_unref(fConnection);
            }
            fConnection = nullptr;
            g_main_loop_unref(fMainLoop);
            fMainLoop = nullptr;
            g_main_context_pop_thread_default(context);
            {
                std::lock_guard lock(fMutex);
                fMainContext = nullptr;
                fFinished    = true;
                fReady.notify_all();
            }
            g_main_context_unref(context);
        }

        LWS::PlatformContext& fPlatform;
        std::unique_ptr<GVariant, decltype(&g_variant_unref)> fIconPixmap{nullptr, &g_variant_unref};
        std::atomic_uint32_t fViewState{};
        ActivateHandler fActivateHandler;
        QuitHandler fQuitHandler;
        MenuActionHandler fMenuActionHandler;
        AvailabilityHandler fAvailabilityHandler;
        std::atomic_bool fAvailable{};
        std::mutex fMutex;
        std::condition_variable fReady;
        GMainContext* fMainContext{};
        GMainLoop* fMainLoop{};
        GDBusConnection* fConnection{};
        guint fWatcherWatch{};
        std::string fServiceName;
        std::string fActivationToken;
        bool fFinished{};
        std::thread fThread;
    };

    StatusNotifierItem::StatusNotifierItem(LWS::PlatformContext& platform, LWS::BitmapSharedPtr icon,
                                           ActivateHandler activateHandler, QuitHandler quitHandler,
                                           MenuActionHandler menuActionHandler, AvailabilityHandler availabilityHandler)
        : fImpl(std::make_unique<Impl>(platform, std::move(icon), std::move(activateHandler), std::move(quitHandler),
                                       std::move(menuActionHandler), std::move(availabilityHandler)))
    {
    }

    StatusNotifierItem::~StatusNotifierItem() = default;

    bool StatusNotifierItem::IsAvailable() const
    {
        return fImpl->IsAvailable();
    }

    void StatusNotifierItem::UpdateViewState(const TrayViewState& state)
    {
        fImpl->UpdateViewState(state);
    }
}  // namespace OIV
