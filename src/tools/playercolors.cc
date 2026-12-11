// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "playercolors.hh"

#include <gtk/gtk.h>

#include <cstring>
#include <initializer_list>
#include <map>
#include <string>

namespace playercolors {

namespace {

using Names = std::map<std::string, std::string>;

GtkCssProvider *g_css = nullptr;
bool g_system = true;
guint g_timer = 0;
std::string g_portal;                    // the accent of the desktop ("" = none)

// The named colours of a CSS file and of the files it imports: "@define-color name value;" and "--name: value;".
void read_css(const std::string &path, Names &out, int depth = 0) {
    gchar *raw = nullptr;
    if (depth > 4 || !g_file_get_contents(path.c_str(), &raw, nullptr, nullptr)) return;
    std::string t = raw;
    g_free(raw);
    for (size_t a; (a = t.find("/*")) != std::string::npos;) {
        size_t b = t.find("*/", a + 2);
        t.erase(a, b == std::string::npos ? std::string::npos : b + 2 - a);
    }
    for (char &c : t)
        if (c == '{' || c == '}' || c == '\n' || c == '\r' || c == '\t') c = c == '{' || c == '}' ? ';' : ' ';
    gchar **st = g_strsplit(t.c_str(), ";", -1);
    for (gchar **s = st; *s; ++s) {
        std::string l = g_strstrip(*s);
        if (l.compare(0, 7, "@import") == 0) {
            size_t a = l.find_first_of("\"'"), b = a == std::string::npos ? a : l.find(l[a], a + 1);
            std::string f;
            if (b != std::string::npos) f = l.substr(a + 1, b - a - 1);
            else if ((a = l.find("url(")) != std::string::npos && (b = l.find(')', a)) != std::string::npos) f = l.substr(a + 4, b - a - 4);
            if (f.compare(0, 7, "file://") == 0) f.erase(0, 7);
            if (f.empty()) continue;
            gchar *dir = g_path_get_dirname(path.c_str());
            gchar *full = g_canonicalize_filename(f.c_str(), dir);
            read_css(full, out, depth + 1);
            g_free(full);
            g_free(dir);
        } else if (l.compare(0, 14, "@define-color ") == 0) {
            l.erase(0, 14);
            l.erase(0, l.find_first_not_of(' '));
            size_t sp = l.find(' ');
            if (sp == std::string::npos) continue;
            std::string v = l.substr(sp + 1);
            out[l.substr(0, sp)] = g_strstrip(v.data());
        } else if (l.compare(0, 2, "--") == 0) {
            size_t c = l.find(':');
            if (c == std::string::npos) continue;
            std::string v = l.substr(c + 1), k = l.substr(2, c - 2);
            for (char &ch : k)
                if (ch == '-') ch = '_';
            out[g_strstrip(k.data())] = g_strstrip(v.data());
        }
    }
    g_strfreev(st);
}

// The first of `keys` that is a colour (a "@name" is followed); "" = none.
std::string find(const Names &n, std::initializer_list<const char *> keys) {
    for (const char *k : keys) {
        std::string name = k;
        for (int i = 0; i < 8; ++i) {
            auto it = n.find(name);
            if (it == n.end()) break;
            std::string v = it->second.c_str();
            GdkRGBA c;
            if (gdk_rgba_parse(&c, v.c_str()) && c.alpha > 0.5) {
                c.alpha = 1;
                gchar *s = gdk_rgba_to_string(&c);
                std::string r = s;
                g_free(s);
                return r;
            }
            if (v.empty() || v[0] != '@') break;
            name = v.substr(1);
        }
    }
    return "";
}

// Text that can be read on `bg`.
std::string on(const std::string &bg) {
    GdkRGBA c;
    if (!gdk_rgba_parse(&c, bg.c_str())) return "";
    return 0.299 * c.red + 0.587 * c.green + 0.114 * c.blue > 0.55 ? "#1a1a1a" : "#f5f5f5";
}

void load() {
    if (!g_system) { gtk_css_provider_load_from_string(g_css, ""); return; }
    Names gtk, bar, wal;
    const std::string conf = g_get_user_config_dir(), cache = g_get_user_cache_dir();
    read_css(conf + "/gtk-4.0/gtk.css", gtk);
    const char *desk = g_getenv("XDG_CURRENT_DESKTOP");
    if (!desk || (!std::strstr(desk, "GNOME") && !std::strstr(desk, "KDE"))) {   // these two have their own
        read_css(conf + "/waybar/colors.css", bar);
        read_css(cache + "/wal/colors.css", wal);
    }
    std::string bg, fg, accent, accent_fg;
    if (!(bg = find(gtk, {"window_bg_color", "theme_bg_color", "theme_bg_color_breeze"})).empty())
        fg = find(gtk, {"window_fg_color", "theme_fg_color", "theme_fg_color_breeze"});
    else if (!(bg = find(bar, {"surface_container", "surface", "background"})).empty())
        fg = find(bar, {"on_surface", "on_background", "foreground"});
    else if (!(bg = find(wal, {"background"})).empty())
        fg = find(wal, {"foreground"});
    if (!bg.empty() && fg.empty()) fg = on(bg);
    if (!(accent = find(gtk, {"accent_bg_color", "accent_color", "theme_selected_bg_color", "theme_selected_bg_color_breeze"})).empty())
        accent_fg = find(gtk, {"accent_fg_color", "theme_selected_fg_color", "theme_selected_fg_color_breeze"});
    else if (!(accent = find(bar, {"primary", "accent"})).empty())
        accent_fg = find(bar, {"on_primary"});
    else if ((accent = find(wal, {"color4"})).empty())
        accent = g_portal;
    if (!accent.empty() && accent_fg.empty()) accent_fg = on(accent);
    if (accent.empty()) { accent = "@theme_selected_bg_color"; accent_fg = "@theme_selected_fg_color"; }
    if (bg.empty()) { bg = "mix(@theme_bg_color, " + accent + ", 0.12)"; fg = "@theme_fg_color"; }

    std::string css =
        "@define-color player_bg " + bg + ";\n@define-color player_fg " + fg + ";\n"
        "@define-color player_accent " + accent + ";\n@define-color player_accent_fg " + accent_fg + ";\n"
        "@define-color player_bar mix(@player_bg, @player_accent, 0.10);\n"
        "window.player-win { background: @player_bg; color: @player_fg; }\n"
        ".player-win .osd { background: @player_bar; color: @player_fg; border-color: alpha(@player_fg, 0.12); box-shadow: none; text-shadow: none; }\n"
        ".player-win .osd label, .player-win .osd image { color: @player_fg; text-shadow: none; -gtk-icon-shadow: none; }\n"
        ".player-win .osd button { background: none; color: @player_fg; border-color: transparent; box-shadow: none; text-shadow: none; -gtk-icon-shadow: none; }\n"
        ".player-win .osd button:hover { background: alpha(@player_accent, 0.25); }\n"
        ".player-win .osd button:active, .player-win .osd button:checked { background: alpha(@player_accent, 0.40); }\n"
        ".player-win scale trough { background: alpha(@player_fg, 0.22); border-color: transparent; box-shadow: none; }\n"
        ".player-win scale highlight { background: @player_accent; border-color: transparent; }\n"
        ".player-win scale slider { background: @player_accent; border-color: transparent; box-shadow: none; }\n"
        ".player-win .player-sheet { background: alpha(@player_bg, 0.78); color: @player_fg; }\n"
        ".player-win .player-sheet label { color: @player_fg; }\n"
        ".player-win .player-sheet list { color: @player_fg; }\n"
        ".player-win .player-sheet list row:hover { background: alpha(@player_accent, 0.20); }\n"
        ".player-win .player-sheet list row:selected { background: @player_accent; }\n"
        ".player-win .player-sheet list row:selected label { color: @player_accent_fg; }\n";
    gtk_css_provider_load_from_string(g_css, css.c_str());
}

void changed() {                         // a switch of the palette writes several files: once, after the last
    if (g_timer) g_source_remove(g_timer);
    g_timer = g_timeout_add(400, [](gpointer) -> gboolean {
        g_timer = 0;
        load();
        return G_SOURCE_REMOVE;
    }, nullptr);
}

void set_portal(GVariant *v) {           // (ddd), maybe in variants; a value outside 0 - 1 = no accent
    g_variant_ref(v);
    while (g_variant_is_of_type(v, G_VARIANT_TYPE_VARIANT)) {
        GVariant *in = g_variant_get_variant(v);
        g_variant_unref(v);
        v = in;
    }
    if (g_variant_is_of_type(v, G_VARIANT_TYPE("(ddd)"))) {
        double r, g, b;
        g_variant_get(v, "(ddd)", &r, &g, &b);
        auto ok = [](double x) { return x >= 0 && x <= 1; };
        g_portal.clear();
        if (ok(r) && ok(g) && ok(b)) {
            char s[16];
            g_snprintf(s, sizeof s, "#%02x%02x%02x", int(r * 255 + 0.5), int(g * 255 + 0.5), int(b * 255 + 0.5));
            g_portal = s;
        }
        changed();
    }
    g_variant_unref(v);
}

const char *const BUS = "org.freedesktop.portal.Desktop", *const OBJ = "/org/freedesktop/portal/desktop",
           *const IFACE = "org.freedesktop.portal.Settings", *const LOOK = "org.freedesktop.appearance";

void watch() {
    const std::string conf = g_get_user_config_dir(), cache = g_get_user_cache_dir();
    for (const std::string &d : {conf + "/gtk-4.0", conf + "/waybar", cache + "/wal"}) {
        if (!g_file_test(d.c_str(), G_FILE_TEST_IS_DIR)) continue;
        GFile *f = g_file_new_for_path(d.c_str());
        GFileMonitor *m = g_file_monitor_directory(f, G_FILE_MONITOR_NONE, nullptr, nullptr);
        g_object_unref(f);
        if (m) g_signal_connect(m, "changed", G_CALLBACK(+[](GFileMonitor *, GFile *file, GFile *, GFileMonitorEvent, gpointer) {
            gchar *p = g_file_get_path(file);
            if (p && g_str_has_suffix(p, ".css")) changed();
            g_free(p);
        }), nullptr);                                    // kept as long as the program runs
    }
    g_bus_get(G_BUS_TYPE_SESSION, nullptr, [](GObject *, GAsyncResult *res, gpointer) {
        GDBusConnection *c = g_bus_get_finish(res, nullptr);
        if (!c) return;
        g_dbus_connection_signal_subscribe(c, BUS, IFACE, "SettingChanged", OBJ, LOOK, G_DBUS_SIGNAL_FLAGS_NONE,
            [](GDBusConnection *, const gchar *, const gchar *, const gchar *, const gchar *, GVariant *a, gpointer) {
                if (!g_variant_is_of_type(a, G_VARIANT_TYPE("(ssv)"))) return;
                const gchar *key = nullptr;
                g_variant_get_child(a, 1, "&s", &key);
                if (g_strcmp0(key, "accent-color") != 0) return;
                GVariant *v = g_variant_get_child_value(a, 2);
                set_portal(v);
                g_variant_unref(v);
            }, nullptr, nullptr);
        g_dbus_connection_call(c, BUS, OBJ, IFACE, "Read", g_variant_new("(ss)", LOOK, "accent-color"), nullptr,
                               G_DBUS_CALL_FLAGS_NONE, 3000, nullptr, [](GObject *o, GAsyncResult *r, gpointer) {
            GVariant *a = g_dbus_connection_call_finish(G_DBUS_CONNECTION(o), r, nullptr);
            if (!a) return;
            GVariant *v = g_variant_get_child_value(a, 0);
            set_portal(v);
            g_variant_unref(v);
            g_variant_unref(a);
        }, nullptr);                                     // the connection is kept (the signal)
    }, nullptr);
}

}  // namespace

void set_system(bool on) {
    g_system = on;
    if (g_css) load();
}

void use() {
    bool first = !g_css;
    if (first) {
        g_css = gtk_css_provider_new();
        gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(g_css),
                                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);   // over OpusFM's own
    }
    load();
    if (first) watch();
}

}  // namespace playercolors
