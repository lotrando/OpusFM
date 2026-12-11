// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// mpvview – a window with an embedded mpv player (libmpv render API in a GtkGLArea). mpv reads the
// user's own configuration (~/.config/mpv: mpv.conf, input.conf, scripts), so it behaves like mpv.
// Without libmpv at build time (HAVE_LIBMPV) the file is played by an external `mpv` window instead.
#pragma once

#include <gtk/gtk.h>

#include <functional>
#include <string>

namespace mpvview {

// Plays `path`; the other media files of its directory form the playlist (next / previous).
void open(GtkWindow *parent, const std::string &path);

// Plays a web address inside `host` (a box of `window`, e.g. the YouTube viewer); the next call there reuses the player.
// Without libmpv it opens the external mpv window.
void play_embedded(GtkWindow *window, GtkWidget *host, const std::string &url);

// The box of the main window that takes the docked audio player (a bar at the bottom). Optional.
void set_dock_host(GtkWidget *box);

// Hardware decoding of video: "auto-safe" (default; the user's mpv.conf still wins), "no" = software only.
void set_hwdec(const std::string &mode);

// The audio player remembers whether it was docked: the next one starts that way, also after a restart.
void set_prefer_docked(bool docked);
// The docked player: width of the track title in characters (fixed, so the buttons do not move with the title).
void set_title_width(int chars);
void on_dock_change(std::function<void(bool docked)> hook);

bool embedded();      // true: built with libmpv

// The music that plays now (the last audio player that was opened), for the tray icon.
struct NowPlaying {
    bool active = false, paused = false;
    std::string title, cover;          // cover: picture file of the album ("" = none)
};
NowPlaying now_playing();
void control(const std::string &what);   // "play_pause", "next", "prev", "stop", "dock" (dock <-> window), "list"
void on_playing_change(std::function<void()> hook);
// A key pressed in the music player's window: true = it was one of the player's keys (main: Settings → Player → Keys)
void set_key_hook(std::function<bool(guint keyval, GdkModifierType state)> hook);         // called when the music starts, stops, pauses or changes

}  // namespace mpvview
