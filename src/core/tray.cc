// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// tray – StatusNotifierItem + dbusmenu over GDBus (see tray.hh).
#include "tray.hh"

#include <gio/gio.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <unistd.h>

#include <cstdint>
#include <memory>

namespace tray {

namespace {

const char *const kItemPath = "/StatusNotifierItem";
const char *const kMenuPath = "/MenuBar";

const char *const kItemXml =
    "<node>"
    " <interface name='org.kde.StatusNotifierItem'>"
    "  <property name='Category' type='s' access='read'/>"
    "  <property name='Id' type='s' access='read'/>"
    "  <property name='Title' type='s' access='read'/>"
    "  <property name='Status' type='s' access='read'/>"
    "  <property name='WindowId' type='i' access='read'/>"
    "  <property name='IconName' type='s' access='read'/>"
    "  <property name='IconPixmap' type='a(iiay)' access='read'/>"
    "  <property name='OverlayIconName' type='s' access='read'/>"
    "  <property name='OverlayIconPixmap' type='a(iiay)' access='read'/>"
    "  <property name='AttentionIconName' type='s' access='read'/>"
    "  <property name='AttentionIconPixmap' type='a(iiay)' access='read'/>"
    "  <property name='AttentionMovieName' type='s' access='read'/>"
    "  <property name='IconThemePath' type='s' access='read'/>"
    "  <property name='ToolTip' type='(sa(iiay)ss)' access='read'/>"
    "  <property name='ItemIsMenu' type='b' access='read'/>"
    "  <property name='Menu' type='o' access='read'/>"
    "  <method name='ContextMenu'><arg name='x' type='i' direction='in'/><arg name='y' type='i' direction='in'/></method>"
    "  <method name='Activate'><arg name='x' type='i' direction='in'/><arg name='y' type='i' direction='in'/></method>"
    "  <method name='SecondaryActivate'><arg name='x' type='i' direction='in'/><arg name='y' type='i' direction='in'/></method>"
    "  <method name='Scroll'><arg name='delta' type='i' direction='in'/><arg name='orientation' type='s' direction='in'/></method>"
    "  <signal name='NewTitle'/>"
    "  <signal name='NewIcon'/>"
    "  <signal name='NewAttentionIcon'/>"
    "  <signal name='NewOverlayIcon'/>"
    "  <signal name='NewToolTip'/>"
    "  <signal name='NewStatus'><arg name='status' type='s'/></signal>"
    " </interface>"
    "</node>";

const char *const kMenuXml =
    "<node>"
    " <interface name='com.canonical.dbusmenu'>"
    "  <property name='Version' type='u' access='read'/>"
    "  <property name='TextDirection' type='s' access='read'/>"
    "  <property name='Status' type='s' access='read'/>"
    "  <property name='IconThemePath' type='as' access='read'/>"
    "  <method name='GetLayout'>"
    "   <arg name='parentId' type='i' direction='in'/>"
    "   <arg name='recursionDepth' type='i' direction='in'/>"
    "   <arg name='propertyNames' type='as' direction='in'/>"
    "   <arg name='revision' type='u' direction='out'/>"
    "   <arg name='layout' type='(ia{sv}av)' direction='out'/>"
    "  </method>"
    "  <method name='GetGroupProperties'>"
    "   <arg name='ids' type='ai' direction='in'/>"
    "   <arg name='propertyNames' type='as' direction='in'/>"
    "   <arg name='properties' type='a(ia{sv})' direction='out'/>"
    "  </method>"
    "  <method name='GetProperty'>"
    "   <arg name='id' type='i' direction='in'/>"
    "   <arg name='name' type='s' direction='in'/>"
    "   <arg name='value' type='v' direction='out'/>"
    "  </method>"
    "  <method name='Event'>"
    "   <arg name='id' type='i' direction='in'/>"
    "   <arg name='eventId' type='s' direction='in'/>"
    "   <arg name='data' type='v' direction='in'/>"
    "   <arg name='timestamp' type='u' direction='in'/>"
    "  </method>"
    "  <method name='EventGroup'>"
    "   <arg name='events' type='a(isvu)' direction='in'/>"
    "   <arg name='idErrors' type='ai' direction='out'/>"
    "  </method>"
    "  <method name='AboutToShow'>"
    "   <arg name='id' type='i' direction='in'/>"
    "   <arg name='needUpdate' type='b' direction='out'/>"
    "  </method>"
    "  <method name='AboutToShowGroup'>"
    "   <arg name='ids' type='ai' direction='in'/>"
    "   <arg name='updatesNeeded' type='ai' direction='out'/>"
    "   <arg name='idErrors' type='ai' direction='out'/>"
    "  </method>"
    "  <signal name='ItemsPropertiesUpdated'>"
    "   <arg name='updatedProps' type='a(ia{sv})'/>"
    "   <arg name='removedProps' type='a(ias)'/>"
    "  </signal>"
    "  <signal name='LayoutUpdated'><arg name='revision' type='u'/><arg name='parent' type='i'/></signal>"
    "  <signal name='ItemActivationRequested'><arg name='id' type='i'/><arg name='timestamp' type='u'/></signal>"
    " </interface>"
    "</node>";

// One menu item; id = index in g_nodes (0 = the invisible root).
struct Node {
    std::string label;
    bool separator = false, enabled = true;
    std::vector<int> kids;
    std::function<void()> action;
};

struct State {
    GDBusConnection *conn = nullptr;
    std::string bus_name;
    guint own_id = 0, watch_id = 0;
    bool registered = false;
    std::function<std::vector<MenuEntry>()> build;
    std::function<void()> activate, middle;
    std::vector<Node> nodes;
    guint32 revision = 1;
    // the icon: the OpusFM icon, or a picture (the cover of the music that plays)
    int pix_w = 0, pix_h = 0;
    std::vector<std::uint8_t> pix;           // ARGB32, network byte order (what the standard wants)
    std::string tooltip;
};
State *g = nullptr;

// ---- the menu ----------------------------------------------------------------------------------------

int add_node(const MenuEntry &e) {
    Node n;
    n.label = e.label;
    n.separator = e.separator;
    n.enabled = e.enabled;
    n.action = e.action;
    g->nodes.push_back(n);
    int id = static_cast<int>(g->nodes.size()) - 1;
    for (const MenuEntry &c : e.children) {
        int kid = add_node(c);
        g->nodes[id].kids.push_back(kid);
    }
    return id;
}

void rebuild_nodes() {
    g->nodes.clear();
    g->nodes.push_back(Node{});                       // 0 = root
    std::vector<MenuEntry> top = g->build ? g->build() : std::vector<MenuEntry>{};
    for (const MenuEntry &e : top) {
        int id = add_node(e);
        g->nodes[0].kids.push_back(id);
    }
}

GVariant *node_props(int id) {
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE("a{sv}"));
    if (id > 0 && id < static_cast<int>(g->nodes.size())) {
        const Node &n = g->nodes[id];
        if (n.separator) {
            g_variant_builder_add(&b, "{sv}", "type", g_variant_new_string("separator"));
        } else {
            g_variant_builder_add(&b, "{sv}", "label", g_variant_new_string(n.label.c_str()));
            g_variant_builder_add(&b, "{sv}", "enabled", g_variant_new_boolean(n.enabled));
            if (!n.kids.empty()) g_variant_builder_add(&b, "{sv}", "children-display", g_variant_new_string("submenu"));
        }
        g_variant_builder_add(&b, "{sv}", "visible", g_variant_new_boolean(TRUE));
    } else if (id == 0) {
        g_variant_builder_add(&b, "{sv}", "children-display", g_variant_new_string("submenu"));
    }
    return g_variant_builder_end(&b);
}

GVariant *node_layout(int id, int depth) {
    GVariantBuilder kids;
    g_variant_builder_init(&kids, G_VARIANT_TYPE("av"));
    if (depth != 0 && id >= 0 && id < static_cast<int>(g->nodes.size()))
        for (int k : g->nodes[id].kids) g_variant_builder_add(&kids, "v", node_layout(k, depth < 0 ? -1 : depth - 1));
    return g_variant_new("(i@a{sv}av)", id, node_props(id), &kids);
}

void run_later(int id) {
    if (id <= 0 || id >= static_cast<int>(g->nodes.size()) || !g->nodes[id].action) return;
    // after the D-Bus reply, outside of the call (the action may rebuild the menu)
    auto *fn = new std::function<void()>(g->nodes[id].action);
    g_idle_add_full(G_PRIORITY_DEFAULT, [](gpointer p) -> gboolean {
        (*static_cast<std::function<void()> *>(p))();
        return G_SOURCE_REMOVE;
    }, fn, [](gpointer p) { delete static_cast<std::function<void()> *>(p); });
}

void menu_method(GDBusConnection *, const char *, const char *, const char *, const char *method,
                 GVariant *params, GDBusMethodInvocation *inv, gpointer) {
    if (g_strcmp0(method, "GetLayout") == 0) {
        gint32 parent = 0, depth = -1;
        g_variant_get(params, "(ii@as)", &parent, &depth, nullptr);
        g_dbus_method_invocation_return_value(inv, g_variant_new("(u@(ia{sv}av))", g->revision, node_layout(parent, depth)));
    } else if (g_strcmp0(method, "GetGroupProperties") == 0) {
        GVariant *ids = g_variant_get_child_value(params, 0);
        GVariantBuilder b;
        g_variant_builder_init(&b, G_VARIANT_TYPE("a(ia{sv})"));
        gsize n = g_variant_n_children(ids);
        if (n == 0) {
            for (int i = 1; i < static_cast<int>(g->nodes.size()); ++i) g_variant_builder_add(&b, "(i@a{sv})", i, node_props(i));
        } else {
            for (gsize i = 0; i < n; ++i) {
                gint32 id = 0;
                g_variant_get_child(ids, i, "i", &id);
                g_variant_builder_add(&b, "(i@a{sv})", id, node_props(id));
            }
        }
        g_variant_unref(ids);
        g_dbus_method_invocation_return_value(inv, g_variant_new("(a(ia{sv}))", &b));
    } else if (g_strcmp0(method, "GetProperty") == 0) {
        gint32 id = 0;
        const char *name = nullptr;
        g_variant_get(params, "(i&s)", &id, &name);
        GVariant *props = node_props(id);
        GVariant *v = g_variant_lookup_value(props, name, nullptr);
        g_variant_unref(g_variant_ref_sink(props));
        GVariant *ret = g_variant_new("(v)", v ? v : g_variant_new_string(""));
        if (v) g_variant_unref(v);                           // g_variant_new took its own reference
        g_dbus_method_invocation_return_value(inv, ret);
    } else if (g_strcmp0(method, "Event") == 0) {
        gint32 id = 0;
        const char *ev = nullptr;
        g_variant_get(params, "(i&svu)", &id, &ev, nullptr, nullptr);
        if (g_strcmp0(ev, "clicked") == 0) run_later(id);
        g_dbus_method_invocation_return_value(inv, nullptr);
    } else if (g_strcmp0(method, "EventGroup") == 0) {
        GVariant *evs = g_variant_get_child_value(params, 0);
        gsize n = g_variant_n_children(evs);
        for (gsize i = 0; i < n; ++i) {
            gint32 id = 0;
            const char *ev = nullptr;
            g_variant_get_child(evs, i, "(i&svu)", &id, &ev, nullptr, nullptr);
            if (g_strcmp0(ev, "clicked") == 0) run_later(id);
        }
        g_variant_unref(evs);
        g_dbus_method_invocation_return_value(inv, g_variant_new("(@ai)", g_variant_new_array(G_VARIANT_TYPE_INT32, nullptr, 0)));
    } else if (g_strcmp0(method, "AboutToShow") == 0) {
        g_dbus_method_invocation_return_value(inv, g_variant_new("(b)", FALSE));
    } else if (g_strcmp0(method, "AboutToShowGroup") == 0) {
        g_dbus_method_invocation_return_value(inv, g_variant_new("(@ai@ai)", g_variant_new_array(G_VARIANT_TYPE_INT32, nullptr, 0),
                                                                 g_variant_new_array(G_VARIANT_TYPE_INT32, nullptr, 0)));
    } else {
        g_dbus_method_invocation_return_dbus_error(inv, "org.freedesktop.DBus.Error.UnknownMethod", "Unknown method");
    }
}

GVariant *menu_property(GDBusConnection *, const char *, const char *, const char *, const char *prop, GError **, gpointer) {
    if (g_strcmp0(prop, "Version") == 0) return g_variant_new_uint32(3);
    if (g_strcmp0(prop, "TextDirection") == 0) return g_variant_new_string("ltr");
    if (g_strcmp0(prop, "Status") == 0) return g_variant_new_string("normal");
    if (g_strcmp0(prop, "IconThemePath") == 0) return g_variant_new_strv(nullptr, 0);
    return nullptr;
}

// ---- the item (the icon) -------------------------------------------------------------------------------

GVariant *empty_pixmaps() { return g_variant_new_array(G_VARIANT_TYPE("(iiay)"), nullptr, 0); }

GVariant *icon_pixmaps() {
    if (g->pix.empty()) return empty_pixmaps();
    GVariant *data = g_variant_new_fixed_array(G_VARIANT_TYPE_BYTE, g->pix.data(), g->pix.size(), 1);
    GVariant *one = g_variant_new("(ii@ay)", g->pix_w, g->pix_h, data);
    return g_variant_new_array(G_VARIANT_TYPE("(iiay)"), &one, 1);
}

GVariant *item_property(GDBusConnection *, const char *, const char *, const char *, const char *prop, GError **, gpointer) {
    if (g_strcmp0(prop, "Category") == 0) return g_variant_new_string("ApplicationStatus");
    if (g_strcmp0(prop, "Id") == 0) return g_variant_new_string("opusfm");
    if (g_strcmp0(prop, "Title") == 0) return g_variant_new_string("OpusFM");
    if (g_strcmp0(prop, "Status") == 0) return g_variant_new_string("Active");
    if (g_strcmp0(prop, "WindowId") == 0) return g_variant_new_int32(0);
    if (g_strcmp0(prop, "IconName") == 0) return g_variant_new_string(g->pix.empty() ? "opusfm" : "");   // the cover wins
    if (g_strcmp0(prop, "IconPixmap") == 0) return icon_pixmaps();
    if (g_strcmp0(prop, "OverlayIconName") == 0 || g_strcmp0(prop, "AttentionIconName") == 0 ||
        g_strcmp0(prop, "AttentionMovieName") == 0 || g_strcmp0(prop, "IconThemePath") == 0)
        return g_variant_new_string("");
    if (g_strcmp0(prop, "OverlayIconPixmap") == 0 || g_strcmp0(prop, "AttentionIconPixmap") == 0) return empty_pixmaps();
    if (g_strcmp0(prop, "ToolTip") == 0)
        return g_variant_new("(s@a(iiay)ss)", "", empty_pixmaps(), "OpusFM", g->tooltip.c_str());
    if (g_strcmp0(prop, "ItemIsMenu") == 0) return g_variant_new_boolean(FALSE);
    if (g_strcmp0(prop, "Menu") == 0) return g_variant_new_object_path(kMenuPath);
    return nullptr;
}

void call_later(const std::function<void()> &fn) {
    if (!fn) return;
    auto *copy = new std::function<void()>(fn);
    g_idle_add_full(G_PRIORITY_DEFAULT, [](gpointer p) -> gboolean {
        (*static_cast<std::function<void()> *>(p))();
        return G_SOURCE_REMOVE;
    }, copy, [](gpointer p) { delete static_cast<std::function<void()> *>(p); });
}

void item_method(GDBusConnection *, const char *, const char *, const char *, const char *method,
                 GVariant *, GDBusMethodInvocation *inv, gpointer) {
    if (g_strcmp0(method, "Activate") == 0) call_later(g->activate);
    else if (g_strcmp0(method, "SecondaryActivate") == 0) call_later(g->middle);
    g_dbus_method_invocation_return_value(inv, nullptr);    // ContextMenu / Scroll: nothing (the menu is served by dbusmenu)
}

void emit_item(const char *signal) {
    if (!g || !g->conn) return;
    g_dbus_connection_emit_signal(g->conn, nullptr, kItemPath, "org.kde.StatusNotifierItem", signal, nullptr, nullptr);
}

// ---- the bus -------------------------------------------------------------------------------------------

void register_with_watcher() {
    if (!g->conn) return;
    g_dbus_connection_call(g->conn, "org.kde.StatusNotifierWatcher", "/StatusNotifierWatcher",
                           "org.kde.StatusNotifierWatcher", "RegisterStatusNotifierItem",
                           g_variant_new("(s)", g->bus_name.c_str()), nullptr, G_DBUS_CALL_FLAGS_NONE, -1, nullptr,
                           [](GObject *src, GAsyncResult *res, gpointer) {
                               GError *err = nullptr;
                               GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
                               if (r) { g_variant_unref(r); if (g) g->registered = true; }
                               if (err) {
                                   g_printerr("opusfm: tray: %s\n", err->message);
                                   g_error_free(err);
                               }
                           }, nullptr);
}

void on_bus(GDBusConnection *conn, const char *, gpointer) {
    g->conn = conn;
    static const GDBusInterfaceVTable item_vt = {item_method, item_property, nullptr, {nullptr}};
    static const GDBusInterfaceVTable menu_vt = {menu_method, menu_property, nullptr, {nullptr}};
    GDBusNodeInfo *item = g_dbus_node_info_new_for_xml(kItemXml, nullptr);
    GDBusNodeInfo *menu = g_dbus_node_info_new_for_xml(kMenuXml, nullptr);
    if (item) {
        g_dbus_connection_register_object(conn, kItemPath, item->interfaces[0], &item_vt, nullptr, nullptr, nullptr);
        g_dbus_node_info_unref(item);
    }
    if (menu) {
        g_dbus_connection_register_object(conn, kMenuPath, menu->interfaces[0], &menu_vt, nullptr, nullptr, nullptr);
        g_dbus_node_info_unref(menu);
    }
}

void on_name(GDBusConnection *, const char *, gpointer) {
    // The tray host (Waybar, KDE …) may start before or after OpusFM: register whenever it appears.
    g->watch_id = g_bus_watch_name(G_BUS_TYPE_SESSION, "org.kde.StatusNotifierWatcher", G_BUS_NAME_WATCHER_FLAGS_NONE,
                                   [](GDBusConnection *, const char *, const char *, gpointer) { register_with_watcher(); },
                                   [](GDBusConnection *, const char *, gpointer) { if (g) g->registered = false; },
                                   nullptr, nullptr);
}

}  // namespace

void start(std::function<std::vector<MenuEntry>()> build_menu, std::function<void()> activate, std::function<void()> middle) {
    if (g) return;
    g = new State;
    g->build = std::move(build_menu);
    g->activate = std::move(activate);
    g->middle = std::move(middle);
    rebuild_nodes();
    g->bus_name = "org.kde.StatusNotifierItem-" + std::to_string(getpid()) + "-1";
    g->own_id = g_bus_own_name(G_BUS_TYPE_SESSION, g->bus_name.c_str(), G_BUS_NAME_OWNER_FLAGS_NONE,
                               on_bus, on_name, nullptr, nullptr, nullptr);
}

void menu_changed() {
    if (!g) return;
    rebuild_nodes();
    ++g->revision;
    if (g->conn)
        g_dbus_connection_emit_signal(g->conn, nullptr, kMenuPath, "com.canonical.dbusmenu", "LayoutUpdated",
                                      g_variant_new("(ui)", g->revision, 0), nullptr);
}

void set_cover(const std::string &image_file) {
    if (!g) return;
    g->pix.clear();
    g->pix_w = g->pix_h = 0;
    if (!image_file.empty()) {
        GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_scale(image_file.c_str(), 64, 64, TRUE, nullptr);
        if (pb) {
            GdkPixbuf *a = gdk_pixbuf_add_alpha(pb, FALSE, 0, 0, 0);       // always 4 bytes per pixel (RGBA)
            g_object_unref(pb);
            if (a) {
                int w = gdk_pixbuf_get_width(a), h = gdk_pixbuf_get_height(a), rs = gdk_pixbuf_get_rowstride(a);
                const guint8 *px = gdk_pixbuf_read_pixels(a);
                g->pix.resize(static_cast<size_t>(w) * h * 4);
                for (int y = 0; y < h; ++y)
                    for (int x = 0; x < w; ++x) {
                        const guint8 *s = px + y * rs + x * 4;                        // R G B A
                        std::uint8_t *d = g->pix.data() + (static_cast<size_t>(y) * w + x) * 4;   // A R G B
                        d[0] = s[3]; d[1] = s[0]; d[2] = s[1]; d[3] = s[2];
                    }
                g->pix_w = w;
                g->pix_h = h;
                g_object_unref(a);
            }
        }
    }
    emit_item("NewIcon");
}

void set_tooltip(const std::string &text) {
    if (!g || g->tooltip == text) return;
    g->tooltip = text;
    emit_item("NewToolTip");
}

bool available() { return g && g->registered; }

}  // namespace tray
