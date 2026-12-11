// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// mpris – see mpris.hh. Plain GDBus, no extra library; the player state comes from mpvview::now_playing().
#include "mpris.hh"
#include "mpvview.hh"

#include <gio/gio.h>

#include <string>

namespace mpris {

namespace {

const char *const kPath = "/org/mpris/MediaPlayer2";
const char *const kXml =
    "<node>"
    " <interface name='org.mpris.MediaPlayer2'>"
    "  <method name='Raise'/>"
    "  <method name='Quit'/>"
    "  <property name='CanQuit' type='b' access='read'/>"
    "  <property name='CanRaise' type='b' access='read'/>"
    "  <property name='HasTrackList' type='b' access='read'/>"
    "  <property name='Identity' type='s' access='read'/>"
    "  <property name='DesktopEntry' type='s' access='read'/>"
    "  <property name='SupportedUriSchemes' type='as' access='read'/>"
    "  <property name='SupportedMimeTypes' type='as' access='read'/>"
    " </interface>"
    " <interface name='org.mpris.MediaPlayer2.Player'>"
    "  <method name='Next'/>"
    "  <method name='Previous'/>"
    "  <method name='Pause'/>"
    "  <method name='PlayPause'/>"
    "  <method name='Stop'/>"
    "  <method name='Play'/>"
    "  <method name='Seek'><arg name='Offset' type='x' direction='in'/></method>"
    "  <method name='SetPosition'><arg name='TrackId' type='o' direction='in'/><arg name='Position' type='x' direction='in'/></method>"
    "  <method name='OpenUri'><arg name='Uri' type='s' direction='in'/></method>"
    "  <signal name='Seeked'><arg name='Position' type='x'/></signal>"
    "  <property name='PlaybackStatus' type='s' access='read'/>"
    "  <property name='Rate' type='d' access='read'/>"
    "  <property name='Metadata' type='a{sv}' access='read'/>"
    "  <property name='Volume' type='d' access='read'/>"
    "  <property name='Position' type='x' access='read'/>"
    "  <property name='MinimumRate' type='d' access='read'/>"
    "  <property name='MaximumRate' type='d' access='read'/>"
    "  <property name='CanGoNext' type='b' access='read'/>"
    "  <property name='CanGoPrevious' type='b' access='read'/>"
    "  <property name='CanPlay' type='b' access='read'/>"
    "  <property name='CanPause' type='b' access='read'/>"
    "  <property name='CanSeek' type='b' access='read'/>"
    "  <property name='CanControl' type='b' access='read'/>"
    " </interface>"
    "</node>";

GDBusConnection *g_conn = nullptr;
std::function<void()> g_raise;

const char *status() {
    mpvview::NowPlaying np = mpvview::now_playing();
    return !np.active ? "Stopped" : np.paused ? "Paused" : "Playing";
}

GVariant *metadata() {
    mpvview::NowPlaying np = mpvview::now_playing();
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE("a{sv}"));
    if (!np.active) {
        g_variant_builder_add(&b, "{sv}", "mpris:trackid", g_variant_new_object_path("/org/mpris/MediaPlayer2/TrackList/NoTrack"));
        return g_variant_builder_end(&b);
    }
    g_variant_builder_add(&b, "{sv}", "mpris:trackid", g_variant_new_object_path("/org/opusfm/track/current"));
    g_variant_builder_add(&b, "{sv}", "xesam:title", g_variant_new_string(np.title.empty() ? "OpusFM" : np.title.c_str()));
    if (!np.cover.empty())
        if (gchar *uri = g_filename_to_uri(np.cover.c_str(), nullptr, nullptr)) {
            g_variant_builder_add(&b, "{sv}", "mpris:artUrl", g_variant_new_string(uri));
            g_free(uri);
        }
    return g_variant_builder_end(&b);
}

GVariant *get_prop(GDBusConnection *, const char *, const char *, const char *iface, const char *prop, GError **, gpointer) {
    bool active = mpvview::now_playing().active;
    if (g_strcmp0(iface, "org.mpris.MediaPlayer2") == 0) {
        if (g_strcmp0(prop, "CanQuit") == 0) return g_variant_new_boolean(FALSE);
        if (g_strcmp0(prop, "CanRaise") == 0) return g_variant_new_boolean(TRUE);
        if (g_strcmp0(prop, "HasTrackList") == 0) return g_variant_new_boolean(FALSE);
        if (g_strcmp0(prop, "Identity") == 0) return g_variant_new_string("OpusFM");
        if (g_strcmp0(prop, "DesktopEntry") == 0) return g_variant_new_string("org.example.OpusFM");
        if (g_strcmp0(prop, "SupportedUriSchemes") == 0 || g_strcmp0(prop, "SupportedMimeTypes") == 0)
            return g_variant_new_strv(nullptr, 0);
        return nullptr;
    }
    if (g_strcmp0(prop, "PlaybackStatus") == 0) return g_variant_new_string(status());
    if (g_strcmp0(prop, "Rate") == 0 || g_strcmp0(prop, "MinimumRate") == 0 || g_strcmp0(prop, "MaximumRate") == 0)
        return g_variant_new_double(1.0);
    if (g_strcmp0(prop, "Metadata") == 0) return metadata();
    if (g_strcmp0(prop, "Volume") == 0) return g_variant_new_double(1.0);
    if (g_strcmp0(prop, "Position") == 0) return g_variant_new_int64(0);
    if (g_strcmp0(prop, "CanGoNext") == 0 || g_strcmp0(prop, "CanGoPrevious") == 0 || g_strcmp0(prop, "CanPlay") == 0 ||
        g_strcmp0(prop, "CanPause") == 0)
        return g_variant_new_boolean(active);
    if (g_strcmp0(prop, "CanSeek") == 0) return g_variant_new_boolean(FALSE);
    if (g_strcmp0(prop, "CanControl") == 0) return g_variant_new_boolean(TRUE);
    return nullptr;
}

void call_method(GDBusConnection *, const char *, const char *, const char *, const char *m, GVariant *,
                 GDBusMethodInvocation *inv, gpointer) {
    mpvview::NowPlaying np = mpvview::now_playing();
    if (g_strcmp0(m, "Raise") == 0) { if (g_raise) g_raise(); }
    else if (g_strcmp0(m, "Next") == 0) mpvview::control("next");
    else if (g_strcmp0(m, "Previous") == 0) mpvview::control("prev");
    else if (g_strcmp0(m, "PlayPause") == 0) mpvview::control("play_pause");
    else if (g_strcmp0(m, "Pause") == 0) { if (np.active && !np.paused) mpvview::control("play_pause"); }
    else if (g_strcmp0(m, "Play") == 0) { if (np.active && np.paused) mpvview::control("play_pause"); }
    else if (g_strcmp0(m, "Stop") == 0) mpvview::control("stop");
    // Quit, Seek, SetPosition, OpenUri: not offered (CanQuit / CanSeek are false)
    g_dbus_method_invocation_return_value(inv, nullptr);
}

void on_bus(GDBusConnection *conn, const char *, gpointer) {
    g_conn = conn;
    static const GDBusInterfaceVTable vt = {call_method, get_prop, nullptr, {nullptr}};
    GDBusNodeInfo *node = g_dbus_node_info_new_for_xml(kXml, nullptr);
    if (!node) return;
    for (int i = 0; node->interfaces[i]; ++i)
        g_dbus_connection_register_object(conn, kPath, node->interfaces[i], &vt, nullptr, nullptr, nullptr);
    g_dbus_node_info_unref(node);
}

}  // namespace

void start(std::function<void()> raise) {
    static bool started = false;
    if (started) return;
    started = true;
    g_raise = std::move(raise);
    // One OpusFM owns the name; a second instance (root) simply does not take it.
    g_bus_own_name(G_BUS_TYPE_SESSION, "org.mpris.MediaPlayer2.opusfm", G_BUS_NAME_OWNER_FLAGS_DO_NOT_QUEUE,
                   on_bus, nullptr, nullptr, nullptr, nullptr);
}

void changed() {
    if (!g_conn) return;
    bool active = mpvview::now_playing().active;
    GVariantBuilder ch;
    g_variant_builder_init(&ch, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&ch, "{sv}", "PlaybackStatus", g_variant_new_string(status()));
    g_variant_builder_add(&ch, "{sv}", "Metadata", metadata());
    for (const char *p : {"CanGoNext", "CanGoPrevious", "CanPlay", "CanPause"})
        g_variant_builder_add(&ch, "{sv}", p, g_variant_new_boolean(active));
    g_dbus_connection_emit_signal(g_conn, nullptr, kPath, "org.freedesktop.DBus.Properties", "PropertiesChanged",
                                  g_variant_new("(sa{sv}@as)", "org.mpris.MediaPlayer2.Player", &ch, g_variant_new_strv(nullptr, 0)), nullptr);
}

}  // namespace mpris
