// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "dlgframe.hh"
#include "mpvview.hh"

#include "debuglog.hh"
#include "closebtn.hh"
#include "audiocd.hh"
#include "audioinfo.hh"
#include "playercolors.hh"

#include <glib/gstdio.h>

#include <algorithm>
#include <cmath>
#include <clocale>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <cstring>
#include <map>
#include <string>
#include <utility>
#include <vector>

#ifdef HAVE_LIBMPV
#include <dlfcn.h>
#include <mpv/client.h>
#include <mpv/render_gl.h>
#include <array>
#include <set>
#include <tuple>
#endif

namespace mpvview {

#ifndef HAVE_LIBMPV

bool embedded() { return false; }

void set_dock_host(GtkWidget *) {}
void set_hwdec(const std::string &) {}
void set_prefer_docked(bool) {}
void set_title_width(int) {}
void on_dock_change(std::function<void(bool)>) {}
NowPlaying now_playing() { return NowPlaying{}; }
void control(const std::string &) {}
void on_playing_change(std::function<void()>) {}
void set_key_hook(std::function<bool(guint, GdkModifierType)>) {}

void open(GtkWindow *, const std::string &path) {
    const char *argv[] = {"mpv", path.c_str(), nullptr};
    GError *err = nullptr;
    if (!g_spawn_async(nullptr, const_cast<char **>(argv), nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, &err)) {
        dlog("mpv: cannot start: %s", err ? err->message : "?");
        if (err) g_error_free(err);
    }
}

void play_embedded(GtkWindow *parent, GtkWidget *, const std::string &url) { open(parent, url); }

#else

bool embedded() { return true; }

namespace {

void remember_volume(bool audio, double v);   // below: the last volume of music / video
void flush_volume();

struct Player {
    GtkWidget *win = nullptr, *area = nullptr, *seek = nullptr, *vol = nullptr, *time = nullptr, *play = nullptr;
    mpv_handle *h = nullptr;
    mpv_render_context *rc = nullptr;
    std::vector<std::string> files;
    int start = 0;
    GtkWidget *revealer = nullptr;       // the control bar, laid over the picture
    guint hide_timer = 0;
    bool over_bar = false;
    double last_x = -1, last_y = -1;     // last pointer position (GTK repeats it after layout changes)
    bool updating = false, fullscreen = false, closed = false;
    double duration = 0;
    GtkWidget *info = nullptr;           // "3 / 12  file name" in the top bar
    GtkWidget *top_rev = nullptr;        // the top bar (revealer)
    GtkWidget *list = nullptr;           // audio: list of the tracks
    GtkWidget *list_btn = nullptr;       // audio: button that opens the track list (a popover)
    GtkWidget *list_pop = nullptr;
    GtkWidget *list_sw = nullptr;        // the scrolled list: in the popover (docked) or in list_rev (the window)
    GtkWidget *list_rev = nullptr;       // slides up from the bottom of the cover, edge to edge
    bool audio = false;                  // audio file: small window with a track list, bars stay visible
    double vol_wait = -1;                // the saved volume set at the start: changes are saved only once mpv shows it
    GtkWidget *bar = nullptr;            // the control row (moves between the window and the dock)
    GtkWidget *dock_box = nullptr;       // audio: the docked player: cover, title, [bar], Undock, close
    GtkWidget *bar_slot = nullptr;       // the place of `bar` in dock_box
    GtkWidget *dock_title = nullptr;
    GtkWidget *dock_btn = nullptr;       // "Dock" button of the window's control row
    GtkWidget *close_btn = nullptr;      // "Close" button of the control row (hidden while docked)
    bool docked = false;
    GtkWidget *host = nullptr;           // embedded in another window (YouTube viewer): the box that holds the picture
    int64_t pos = -1, count = 0;
    std::string title;
    std::string artist;                    // from the tags ("" = none)
    GtkWidget *page = nullptr;             // audio: about the song (a revealer over the cover, the right button)
    GtkWidget *page_box = nullptr, *page_grid = nullptr, *page_lyrics = nullptr;
    bool page_alone = false;               // no cover: the page is hidden when it is not shown
    std::string tech;                      // the format, bit rate … of the file ("Label:  value" lines)
    std::string cue_file, cue_album;       // the CUE sheet itself (a mended copy of it may be played)
    std::string cue_artist;                // the artist of the whole CUE sheet (its tracks may not name theirs)
    std::string chap_artist;               // the artist of the track of a CUE sheet
    std::string quality_of;                // audio: the file whose format and bit rate are shown
    GtkWidget *quality = nullptr, *dock_quality = nullptr;
    std::vector<std::string> chap_titles;  // a file with chapters (CUE album image): the track list shows these
    int64_t chapter = -1;
    std::string cover;                     // audio: the picture of the album ("" = none), for the tray icon
    bool paused = false;
    double margin_top = -1, margin_bottom = -1;   // video: room kept for the bars (video-margin-ratio-*), as set
    // audio: subtitles (an audiobook with its .srt beside it), shown by OpusFM over the cover / in an empty area
    GtkWidget *subs = nullptr, *sub_now = nullptr, *sub_prev = nullptr;
    std::string sub_cur;                   // the sentence shown
    std::vector<std::string> sub_hist;     // the two before it (shown without a cover)
    bool sub_has = false;                  // this file has subtitles (a sentence came)
    bool sub_visible = true;               // mpv's sub-visibility (V)
};

Player *g_cur_audio = nullptr;             // the audio player the tray icon shows and controls
std::function<void()> g_play_hook;
void notify_play() { if (g_play_hook) g_play_hook(); }

extern std::set<Player *> g_live;

// While a video or music plays, the desktop must not lock, switch the monitors off or sleep: OpusFM asks for it over
// org.freedesktop.ScreenSaver (hypridle, KDE, Xfce, GNOME's proxy). mpv cannot do it itself here, it has no window.
// Short synchronous calls: no answer can come after the pause / close it belongs to.
void update_inhibit() {
    static guint32 cookie = 0;
    static bool held = false;                    // an inhibit is held (its cookie may be any number)
    bool playing = false;
    for (Player *q : g_live)
        if (q->h && !q->closed && !q->paused) { playing = true; break; }
    if (playing == held) return;
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
    if (!bus) return;
    GError *err = nullptr;
    GVariant *r = g_dbus_connection_call_sync(bus, "org.freedesktop.ScreenSaver", "/org/freedesktop/ScreenSaver",
                                              "org.freedesktop.ScreenSaver", playing ? "Inhibit" : "UnInhibit",
                                              playing ? g_variant_new("(ss)", "OpusFM", "Playing a video or music")
                                                      : g_variant_new("(u)", cookie),
                                              playing ? G_VARIANT_TYPE("(u)") : nullptr,
                                              G_DBUS_CALL_FLAGS_NO_AUTO_START, 1000, nullptr, &err);
    if (playing && r) { g_variant_get(r, "(u)", &cookie); held = true; }
    else if (!playing) held = false;
    dlog("mpv: no sleep while playing %s%s%s%s", playing ? "on" : "off", err ? " (" : "", err ? err->message : "",
         err ? ")" : "");
    if (r) g_variant_unref(r);
    g_clear_error(&err);
    g_object_unref(bus);
}

void fill_page(Player *p);
// Music: "MP3 320 kbit/s", "FLAC lossless …" beside the title.
void show_quality(Player *p) {
    if (!p->audio || p->pos < 0 || p->pos >= (int64_t)p->files.size() || p->files[p->pos] == p->quality_of) return;
    std::string path = p->quality_of = p->files[p->pos];
    auto put = [](Player *q, const std::string &t) {
        for (GtkWidget *l : {q->quality, q->dock_quality})
            if (l) {
                gtk_label_set_text(GTK_LABEL(l), t.c_str());
                gtk_widget_set_visible(l, !t.empty());
            }
    };
    p->tech.clear();
    if (path.empty() || path[0] != '/') { put(p, ""); return; }
    audioinfo::probe(path, [p, path, put](const audioinfo::Info &a) {
        if (!g_live.count(p) || p->quality_of != path) return;
        put(p, a.brief);
        p->tech = a.lines;
        fill_page(p);
    });
}

void update_info(Player *p) {
    std::string t = p->title;
    bool chap = p->chap_titles.size() > 1;
    if (chap && p->chapter >= 0 && p->chapter < (int64_t)p->chap_titles.size()) t = p->chap_titles[p->chapter];
    if (!p->audio && p->count > 1 && p->pos >= 0) t = std::to_string(p->pos + 1) + " / " + std::to_string(p->count) + "   " + t;
    show_quality(p);
    if (p->audio && p->pos >= 0 && p->pos < (int64_t)p->files.size()) {      // a track of an audio CD: the song's name
        std::string cd = audiocd::track_name(p->files[p->pos]);
        if (!cd.empty()) t = cd;
    }
    std::string top = t;                             // music: "Artist - Title" at the top of the window
    if (p->audio) {
        std::string song = p->pos >= 0 && p->pos < (int64_t)p->files.size() ? audiocd::song(p->files[p->pos]) : "";
        if (!song.empty()) top = song;
        else {
            const std::string &who = !p->chap_artist.empty() ? p->chap_artist : !p->cue_artist.empty() ? p->cue_artist : p->artist;
            if (chap && t.size() > 4 && g_ascii_isdigit(t[0]) && g_ascii_isdigit(t[1]) && t[2] == ' ') top = t.substr(4);   // "01  Title"
            if (!who.empty() && !top.empty() && top.find(who) == std::string::npos) top = who + " - " + top;
        }
    }
    if (p->info) gtk_label_set_text(GTK_LABEL(p->info), top.c_str());
    if (p->dock_title) gtk_label_set_text(GTK_LABEL(p->dock_title), t.c_str());
    int64_t sel = chap ? p->chapter : p->pos;
    if (p->list && sel >= 0) {
        GtkListBoxRow *row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(p->list), static_cast<int>(sel));
        if (row && row != gtk_list_box_get_selected_row(GTK_LIST_BOX(p->list))) {
            p->updating = true;
            gtk_list_box_select_row(GTK_LIST_BOX(p->list), row);
            p->updating = false;
        }
    }
    std::string w = (top.empty() ? std::string("OpusFM player") : top + " - OpusFM player");
    dlgframe::set_title(GTK_WINDOW(p->win), w.c_str());
    fill_page(p);
    if (p == g_cur_audio) notify_play();
}

// Music, the right button on the cover: what is known about the song, over the cover.
void fill_page(Player *p) {
    if (!p->page || !p->h || !gtk_revealer_get_reveal_child(GTK_REVEALER(p->page))) return;
    std::map<std::string, std::string> tag;
    mpv_node n;
    if (mpv_get_property(p->h, "metadata", MPV_FORMAT_NODE, &n) >= 0) {
        if (n.format == MPV_FORMAT_NODE_MAP && n.u.list)
            for (int i = 0; i < n.u.list->num; ++i)
                if (n.u.list->values[i].format == MPV_FORMAT_STRING && n.u.list->values[i].u.string) {
                    gchar *k = g_ascii_strdown(n.u.list->keys[i], -1);
                    tag[k] = n.u.list->values[i].u.string;
                    g_free(k);
                }
        mpv_free_node_contents(&n);
    }
    std::string path = p->pos >= 0 && p->pos < (int64_t)p->files.size() ? p->files[p->pos] : "";
    std::string title = tag["title"].empty() ? p->title : tag["title"], artist = tag["artist"], album = tag["album"], track = tag["track"];
    if (p->chap_titles.size() > 1 && p->chapter >= 0 && p->chapter < (int64_t)p->chap_titles.size()) {   // a CUE sheet
        title = p->chap_titles[p->chapter];
        if (title.size() > 4 && title[2] == ' ') title.erase(0, 4);
        track = std::to_string(p->chapter + 1) + "/" + std::to_string(p->chap_titles.size());
        if (!p->cue_album.empty()) album = p->cue_album;
    }
    if (!p->chap_artist.empty()) artist = p->chap_artist;
    else if (!p->cue_artist.empty()) artist = p->cue_artist;
    if (std::string song = audiocd::song(path); !song.empty()) {                                          // an audio CD
        size_t d = song.find(" - ");
        if (d != std::string::npos) artist = song.substr(0, d);
        title = d == std::string::npos ? song : song.substr(d + 3);
        album = audiocd::album(path);
    }

    while (GtkWidget *w = gtk_widget_get_first_child(p->page_grid)) gtk_grid_remove(GTK_GRID(p->page_grid), w);
    int y = 0;
    auto row = [&](const char *name, const std::string &val) {
        if (val.empty() || !g_utf8_validate(val.c_str(), -1, nullptr)) return;
        GtkWidget *a = gtk_label_new(name), *b = gtk_label_new(val.c_str());
        gtk_widget_add_css_class(a, "dim-label");
        gtk_label_set_xalign(GTK_LABEL(a), 0);
        gtk_label_set_yalign(GTK_LABEL(a), 0);
        gtk_label_set_xalign(GTK_LABEL(b), 0);
        gtk_label_set_wrap(GTK_LABEL(b), TRUE);
        gtk_label_set_wrap_mode(GTK_LABEL(b), PANGO_WRAP_WORD_CHAR);
        gtk_widget_set_hexpand(b, TRUE);
        if (!y) gtk_widget_add_css_class(b, "title-3");
        if (!y) gtk_widget_set_valign(a, GTK_ALIGN_CENTER);
        gtk_grid_attach(GTK_GRID(p->page_grid), a, 0, y, 1, 1);
        gtk_grid_attach(GTK_GRID(p->page_grid), b, 1, y++, 1, 1);
    };
    row("Title", title);
    row("Artist", artist);
    row("Album", album);
    if (tag["album_artist"] != artist) row("Album artist", tag["album_artist"]);
    row("Track", track);
    row("Disc", tag["disc"]);
    row("Year", tag["date"].empty() ? tag["year"] : tag["date"]);
    row("Genre", tag["genre"]);
    row("Composer", tag["composer"]);
    row("Comment", tag["comment"]);
    gchar **ls = g_strsplit(p->tech.c_str(), "\n", -1);
    for (gchar **l = ls; *l; ++l) {
        gchar *colon = std::strchr(*l, ':');
        if (!colon) continue;
        std::string k(*l, colon - *l), val = colon + 1;
        val.erase(0, val.find_first_not_of(' '));
        if (k != "Title" && k != "Artist" && k != "Album") row(k.c_str(), val);
    }
    g_strfreev(ls);
    std::string file = p->cue_file.empty() ? path : p->cue_file, home = g_get_home_dir();   // the whole path, the home as ~
    if (file.compare(0, home.size() + 1, home + "/") == 0) file.replace(0, home.size(), "~");
    row("File", file);
    std::string lyrics;
    for (auto &[k, val] : tag)
        if (lyrics.empty() && (k.compare(0, 6, "lyrics") == 0 || k == "unsyncedlyrics")) lyrics = val;
    if (!g_utf8_validate(lyrics.c_str(), -1, nullptr)) lyrics.clear();
    gtk_label_set_text(GTK_LABEL(p->page_lyrics), lyrics.c_str());
    gtk_widget_set_visible(p->page_lyrics, !lyrics.empty());
}

bool list_open(Player *p) { return p->list_rev && gtk_revealer_get_reveal_child(GTK_REVEALER(p->list_rev)); }

// ---- Music with subtitles: mpv reads the .srt (sub-auto), but draws nothing without a picture, so OpusFM shows
// the text itself (mpv's sub-text). With a cover: the sentence at its bottom; without one: an empty area with the
// sentence in the middle and the two before it dimmer above it. V (mpv's key) hides / shows them.
void fit_window(Player *p);

bool subs_shown(Player *p) { return p->subs && p->sub_has && p->sub_visible; }

// The subtitles step aside while the track list or the page about the song lies over the cover.
void place_subs(Player *p) {
    if (!p->subs) return;
    bool sheet = list_open(p) || (p->page && gtk_revealer_get_reveal_child(GTK_REVEALER(p->page)));
    gtk_widget_set_visible(p->subs, subs_shown(p) && !sheet);
    bool refit = false;
    int width = subs_shown(p) ? 640 : -1;                // with subtitles the window is a bit wider: longer lines
    int old_w = -1;
    gtk_widget_get_size_request(p->page_box, &old_w, nullptr);
    if (width != old_w) { gtk_widget_set_size_request(p->page_box, width, -1); refit = true; }
    if (p->page_alone) {                                 // no cover: the empty area is there only for them
        bool want = subs_shown(p) || sheet;
        if (want != gtk_widget_get_visible(p->page_box)) { gtk_widget_set_visible(p->page_box, want); refit = true; }
    }
    if (refit && !p->docked) fit_window(p);
}

void show_sub_lines(Player *p) {
    std::string prev;
    for (const std::string &s : p->sub_hist) prev += (prev.empty() ? "" : "\n") + s;
    gtk_label_set_text(GTK_LABEL(p->sub_now), p->sub_cur.c_str());
    gtk_label_set_text(GTK_LABEL(p->sub_prev), prev.c_str());
    gtk_widget_set_visible(p->sub_prev, p->page_alone && !prev.empty());
}

void set_sub_text(Player *p, const std::string &t) {
    if (!p->subs || t.empty() || t == p->sub_cur) return;   // between two sentences the last one stays
    if (!p->sub_cur.empty()) {
        p->sub_hist.push_back(p->sub_cur);
        if (p->sub_hist.size() > 2) p->sub_hist.erase(p->sub_hist.begin());
    }
    p->sub_cur = t;
    show_sub_lines(p);
    if (!p->sub_has) { p->sub_has = true; place_subs(p); }
}

void clear_subs(Player *p, bool all) {                      // all: another file (it may have none); else a seek
    if (!p->subs) return;
    p->sub_hist.clear();
    if (all) { p->sub_cur.clear(); p->sub_has = false; }
    show_sub_lines(p);
    if (all) place_subs(p);
}

// The track list in the player's own window: over the cover, from its bottom edge up.
void reveal_list(Player *p, bool on) {
    if (!p->list_rev || on == list_open(p)) return;
    if (on) {                                                // both are see-through: never one over the other
        gtk_revealer_set_reveal_child(GTK_REVEALER(p->page), FALSE);
        gtk_widget_set_can_target(p->page, FALSE);
    }
    if (p->page_alone) gtk_widget_set_visible(p->page_box, on || gtk_revealer_get_reveal_child(GTK_REVEALER(p->page)) || subs_shown(p));
    gtk_revealer_set_reveal_child(GTK_REVEALER(p->list_rev), on);
    gtk_widget_set_can_target(p->list_rev, on);
    place_subs(p);
    if (!on) gtk_widget_grab_focus(p->area);
}

// The list moves between the popover of its button (docked) and the window.
void place_list(Player *p) {
    if (!p->list_rev || !p->list_sw) return;
    g_object_ref(p->list_sw);
    gtk_revealer_set_child(GTK_REVEALER(p->list_rev), nullptr);
    gtk_popover_set_child(GTK_POPOVER(p->list_pop), nullptr);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(p->list_sw), !p->docked);   // as high as the tracks need
    gtk_widget_set_vexpand(p->list_sw, p->docked);
    if (p->docked) gtk_widget_remove_css_class(p->list_sw, "player-sheet");
    else gtk_widget_add_css_class(p->list_sw, "player-sheet");           // the cover shows through
    gtk_widget_set_size_request(p->list_sw, p->docked ? 420 : -1, p->docked ? 320 : -1);
    if (p->docked) gtk_popover_set_child(GTK_POPOVER(p->list_pop), p->list_sw);
    else gtk_revealer_set_child(GTK_REVEALER(p->list_rev), p->list_sw);
    g_object_unref(p->list_sw);
}

void toggle_page(Player *p) {
    if (list_open(p)) { reveal_list(p, false); return; }     // the list goes first
    bool on = !gtk_revealer_get_reveal_child(GTK_REVEALER(p->page));
    if (p->page_alone) gtk_widget_set_visible(p->page_box, on || subs_shown(p));
    gtk_revealer_set_reveal_child(GTK_REVEALER(p->page), on);
    gtk_widget_set_can_target(p->page, on);
    place_subs(p);
    fill_page(p);
}

// `pic`: the cover (nullptr = none). The page lies over it and does not change the size of the window.
GtkWidget *build_page(Player *p, GtkWidget *pic) {
    p->page_grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(p->page_grid), 18);
    gtk_grid_set_row_spacing(GTK_GRID(p->page_grid), 6);
    p->page_lyrics = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(p->page_lyrics), 0);
    gtk_label_set_wrap(GTK_LABEL(p->page_lyrics), TRUE);
    GtkWidget *in = gtk_box_new(GTK_ORIENTATION_VERTICAL, 16);
    gtk_widget_set_margin_start(in, 20);
    gtk_widget_set_margin_end(in, 20);
    gtk_widget_set_margin_top(in, 16);
    gtk_widget_set_margin_bottom(in, 16);
    gtk_box_append(GTK_BOX(in), p->page_grid);
    gtk_box_append(GTK_BOX(in), p->page_lyrics);
    GtkWidget *sw = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), in);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(sw), TRUE);
    gtk_widget_add_css_class(sw, "player-sheet");        // the cover shows through
    p->page = gtk_revealer_new();
    gtk_widget_set_valign(p->page, GTK_ALIGN_END);
    gtk_revealer_set_transition_type(GTK_REVEALER(p->page), GTK_REVEALER_TRANSITION_TYPE_SLIDE_UP);
    gtk_revealer_set_child(GTK_REVEALER(p->page), sw);
    gtk_widget_set_can_target(p->page, FALSE);
    p->page_alone = !pic;
    if (!pic) {
        pic = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_widget_set_size_request(pic, -1, 300);
    }
    p->page_box = gtk_overlay_new();
    gtk_overlay_set_child(GTK_OVERLAY(p->page_box), pic);
    {   // the subtitles: under the page and the list (they step aside for them: place_subs)
        static bool css = false;
        if (!css) {
            css = true;
            GtkCssProvider *cp = gtk_css_provider_new();
            gtk_css_provider_load_from_string(cp,
                "label.player-sub { font-size: 1.3em; font-weight: 600; }"
                "label.player-sub-prev { opacity: 0.5; }"
                "box.player-subs-cover { background: rgba(0,0,0,0.62); color: white; border-radius: 8px;"
                " padding: 6px 12px; }");
            gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                                       GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
            g_object_unref(cp);
        }
        p->sub_prev = gtk_label_new("");
        p->sub_now = gtk_label_new("");
        for (GtkWidget *l : {p->sub_prev, p->sub_now}) {
            gtk_label_set_wrap(GTK_LABEL(l), TRUE);
            gtk_label_set_wrap_mode(GTK_LABEL(l), PANGO_WRAP_WORD_CHAR);
            gtk_label_set_justify(GTK_LABEL(l), GTK_JUSTIFY_CENTER);
            gtk_label_set_xalign(GTK_LABEL(l), 0.5f);
        }
        // a long sentence (a whole paragraph of the book) must not run out of the area: the lines are limited
        gtk_label_set_lines(GTK_LABEL(p->sub_prev), 3);
        gtk_label_set_ellipsize(GTK_LABEL(p->sub_prev), PANGO_ELLIPSIZE_START);   // the end of what was said
        gtk_label_set_lines(GTK_LABEL(p->sub_now), pic ? 4 : 7);
        gtk_label_set_ellipsize(GTK_LABEL(p->sub_now), PANGO_ELLIPSIZE_END);
        gtk_widget_add_css_class(p->sub_prev, "player-sub-prev");
        gtk_widget_add_css_class(p->sub_now, "player-sub");
        gtk_widget_set_visible(p->sub_prev, FALSE);
        p->subs = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
        gtk_box_append(GTK_BOX(p->subs), p->sub_prev);
        gtk_box_append(GTK_BOX(p->subs), p->sub_now);
        gtk_widget_set_margin_start(p->subs, 14);
        gtk_widget_set_margin_end(p->subs, 14);
        gtk_widget_set_margin_top(p->subs, 12);
        gtk_widget_set_margin_bottom(p->subs, 12);
        gtk_widget_set_valign(p->subs, pic ? GTK_ALIGN_END : GTK_ALIGN_CENTER);
        if (pic) gtk_widget_add_css_class(p->subs, "player-subs-cover");          // readable over any picture
        gtk_widget_set_can_target(p->subs, FALSE);
        gtk_widget_set_visible(p->subs, FALSE);
        gtk_overlay_add_overlay(GTK_OVERLAY(p->page_box), p->subs);
        gtk_overlay_set_clip_overlay(GTK_OVERLAY(p->page_box), p->subs, TRUE);
    }
    gtk_overlay_add_overlay(GTK_OVERLAY(p->page_box), p->page);
    p->list_rev = gtk_revealer_new();
    gtk_revealer_set_transition_type(GTK_REVEALER(p->list_rev), GTK_REVEALER_TRANSITION_TYPE_SLIDE_UP);
    gtk_widget_set_valign(p->list_rev, GTK_ALIGN_END);
    gtk_widget_set_can_target(p->list_rev, FALSE);
    g_signal_connect(p->list_rev, "notify::child-revealed", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer pp) {
        auto *q = static_cast<Player *>(pp);             // open: the keys and the view at the track that plays
        if (!gtk_revealer_get_child_revealed(GTK_REVEALER(o)) || !list_open(q)) return;
        GtkListBoxRow *r = gtk_list_box_get_selected_row(GTK_LIST_BOX(q->list));
        if (r) gtk_widget_grab_focus(GTK_WIDGET(r));
    }), p);
    gtk_overlay_add_overlay(GTK_OVERLAY(p->page_box), p->list_rev);
    gtk_widget_set_visible(p->page_box, !p->page_alone);
    for (GtkWidget *w : {p->page_box, p->top_rev}) {
        GtkGesture *g = gtk_gesture_click_new();
        gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(g), GDK_BUTTON_SECONDARY);
        gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(g), GTK_PHASE_CAPTURE);
        g_signal_connect(g, "pressed", G_CALLBACK(+[](GtkGestureClick *g, int, double, double, gpointer pp) {
            gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED);
            toggle_page(static_cast<Player *>(pp));
        }), p);
        gtk_widget_add_controller(w, GTK_EVENT_CONTROLLER(g));
    }
    return p->page_box;
}

std::set<Player *> g_live;

void show_controls(Player *p);

void *get_proc(void *, const char *name) {
    using Fn = void *(*)(const char *);
    static void *egl = dlopen("libEGL.so.1", RTLD_LAZY);
    static Fn egl_gpa = egl ? reinterpret_cast<Fn>(dlsym(egl, "eglGetProcAddress")) : nullptr;
    static void *gl = dlopen("libGL.so.1", RTLD_LAZY);
    static Fn glx_gpa = gl ? reinterpret_cast<Fn>(dlsym(gl, "glXGetProcAddressARB")) : nullptr;
    void *p = egl_gpa ? egl_gpa(name) : nullptr;
    if (!p && glx_gpa) p = glx_gpa(name);
    if (!p && gl) p = dlsym(gl, name);
    return p;
}

void command(Player *p, std::initializer_list<const char *> args) {
    if (!p->h) return;
    std::vector<const char *> v(args);
    v.push_back(nullptr);
    mpv_command(p->h, v.data());
}

std::string clock_text(double s) {
    if (s < 0) s = 0;
    int t = static_cast<int>(s + 0.5);
    char buf[32];
    if (t >= 3600) std::snprintf(buf, sizeof buf, "%d:%02d:%02d", t / 3600, (t / 60) % 60, t % 60);
    else std::snprintf(buf, sizeof buf, "%d:%02d", t / 60, t % 60);
    return buf;
}

void set_fullscreen(Player *p, bool on) {
    if (p->fullscreen == on) return;
    p->fullscreen = on;
    if (on) gtk_window_fullscreen(GTK_WINDOW(p->win));
    else gtk_window_unfullscreen(GTK_WINDOW(p->win));
}

// Frees mpv: the render context first (needs the GL context), then the player.
void shutdown(Player *p) {
    if (p->closed) return;
    p->closed = true;
    flush_volume();                              // a change of the last second is not lost
    if (p->hide_timer) { g_source_remove(p->hide_timer); p->hide_timer = 0; }
    if (p->rc) {
        gtk_gl_area_make_current(GTK_GL_AREA(p->area));
        mpv_render_context_free(p->rc);
        p->rc = nullptr;
    }
    if (p->h) {
        mpv_terminate_destroy(p->h);
        p->h = nullptr;
    }
    update_inhibit();                            // the last one playing: the desktop may sleep again
}

void handle_events(Player *p) {
    while (p->h) {
        mpv_event *ev = mpv_wait_event(p->h, 0);
        if (ev->event_id == MPV_EVENT_NONE) break;
        if (ev->event_id == MPV_EVENT_SHUTDOWN) {
            gtk_window_close(GTK_WINDOW(p->win));
            return;
        }
        if (ev->event_id == MPV_EVENT_SEEK) clear_subs(p, false);   // the sentences before are other ones now
        if (ev->event_id != MPV_EVENT_PROPERTY_CHANGE) continue;
        auto *prop = static_cast<mpv_event_property *>(ev->data);
        if (!prop) continue;
        switch (ev->reply_userdata) {
        case 13:  // sub-text: the sentence of the subtitles now (music: shown by us)
            if (prop->format == MPV_FORMAT_STRING && prop->data) set_sub_text(p, *static_cast<char **>(prop->data));
            break;
        case 14:  // sub-visibility (V)
            if (prop->format == MPV_FORMAT_FLAG) { p->sub_visible = *static_cast<int *>(prop->data) != 0; place_subs(p); }
            break;
        case 1:   // time-pos
            if (prop->format == MPV_FORMAT_DOUBLE) {
                double t = *static_cast<double *>(prop->data);
                p->updating = true;
                gtk_range_set_value(GTK_RANGE(p->seek), t);
                p->updating = false;
                std::string s = clock_text(t) + " / " + clock_text(p->duration);
                // a fixed place: only grows (to "1:00:00 / 1:20:00"), never shrinks while it plays
                int need = static_cast<int>(g_utf8_strlen(s.c_str(), -1));
                if (need > gtk_label_get_width_chars(GTK_LABEL(p->time))) gtk_label_set_width_chars(GTK_LABEL(p->time), need);
                gtk_label_set_text(GTK_LABEL(p->time), s.c_str());
            }
            break;
        case 2:   // duration
            if (prop->format == MPV_FORMAT_DOUBLE) {
                p->duration = *static_cast<double *>(prop->data);
                gtk_range_set_range(GTK_RANGE(p->seek), 0, p->duration > 0 ? p->duration : 1);
            }
            break;
        case 3:   // pause
            if (prop->format == MPV_FORMAT_FLAG) {
                gtk_button_set_icon_name(GTK_BUTTON(p->play), *static_cast<int *>(prop->data)
                                                                  ? "media-playback-start-symbolic"
                                                                  : "media-playback-pause-symbolic");
                p->paused = *static_cast<int *>(prop->data) != 0;
                update_inhibit();
                if (p == g_cur_audio) notify_play();
            }
            break;
        case 4:   // volume
            if (prop->format == MPV_FORMAT_DOUBLE) {
                p->updating = true;
                double v = *static_cast<double *>(prop->data);
                gtk_range_set_value(GTK_RANGE(p->vol), v);
                p->updating = false;
                // mpv.conf's volume comes first: nothing is saved until the saved volume set at the start shows
                if (p->vol_wait >= 0 && std::fabs(v - p->vol_wait) < 0.01) p->vol_wait = -1;
                else if (p->vol_wait < 0 && !p->host) remember_volume(p->audio, v);
            }
            break;
        case 5:   // media-title
            if (prop->format == MPV_FORMAT_STRING && prop->data) {
                p->title = *static_cast<char **>(prop->data);
                update_info(p);
            }
            break;
        case 11:  // the artist in the tags (none: no data)
            p->artist = prop->format == MPV_FORMAT_STRING && prop->data ? *static_cast<char **>(prop->data) : "";
            update_info(p);
            break;
        case 12:  // the same of the track of a CUE sheet
            p->chap_artist = prop->format == MPV_FORMAT_STRING && prop->data ? *static_cast<char **>(prop->data) : "";
            update_info(p);
            break;
        case 7:   // playlist-pos
            if (prop->format == MPV_FORMAT_INT64) {
                if (*static_cast<int64_t *>(prop->data) != p->pos) clear_subs(p, true);   // another file
                p->pos = *static_cast<int64_t *>(prop->data);
                update_info(p);
            }
            break;
        case 8:   // playlist-count
            if (prop->format == MPV_FORMAT_INT64) { p->count = *static_cast<int64_t *>(prop->data); update_info(p); }
            break;
        case 9:   // chapter-list: the tracks of a CUE sheet
            if (prop->format == MPV_FORMAT_NODE && prop->data) {
                auto *n = static_cast<mpv_node *>(prop->data);
                std::vector<std::string> titles;
                if (n->format == MPV_FORMAT_NODE_ARRAY && n->u.list) {
                    for (int i = 0; i < n->u.list->num; ++i) {
                        std::string t;
                        mpv_node &it = n->u.list->values[i];
                        if (it.format == MPV_FORMAT_NODE_MAP && it.u.list)
                            for (int k = 0; k < it.u.list->num; ++k)
                                if (it.u.list->keys[k] && std::string(it.u.list->keys[k]) == "title" &&
                                    it.u.list->values[k].format == MPV_FORMAT_STRING && it.u.list->values[k].u.string)
                                    t = it.u.list->values[k].u.string;
                        char num[16];
                        std::snprintf(num, sizeof num, "%02d  ", i + 1);
                        titles.push_back(num + (t.empty() ? std::string("Track ") + std::to_string(i + 1) : t));
                    }
                }
                p->chap_titles = titles;
                if (p->list && titles.size() > 1) {            // the list shows the tracks instead of the files
                    while (GtkWidget *c = gtk_widget_get_first_child(p->list)) gtk_list_box_remove(GTK_LIST_BOX(p->list), c);
                    for (const std::string &t : titles) {
                        GtkWidget *l = gtk_label_new(t.c_str());
                        gtk_label_set_xalign(GTK_LABEL(l), 0);
                        gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
                        gtk_widget_set_margin_start(l, 8);
                        gtk_widget_set_margin_end(l, 8);
                        gtk_widget_set_margin_top(l, 3);
                        gtk_widget_set_margin_bottom(l, 3);
                        gtk_list_box_append(GTK_LIST_BOX(p->list), l);
                    }
                }
                update_info(p);
            }
            break;
        case 10:  // chapter
            if (prop->format == MPV_FORMAT_INT64) { p->chapter = *static_cast<int64_t *>(prop->data); update_info(p); }
            else p->chapter = -1;
            break;
        case 6:   // fullscreen
            if (prop->format == MPV_FORMAT_FLAG) set_fullscreen(p, *static_cast<int *>(prop->data) != 0);
            break;
        default: break;
        }
    }
}

void on_wakeup(void *ctx) {           // any thread
    g_idle_add(+[](gpointer q) -> gboolean {
        auto *p = static_cast<Player *>(q);
        if (g_live.count(p)) handle_events(p);
        return G_SOURCE_REMOVE;
    }, ctx);
}

void on_update(void *ctx) {           // any thread: a new frame is ready
    g_idle_add(+[](gpointer q) -> gboolean {
        auto *p = static_cast<Player *>(q);
        if (g_live.count(p) && !p->closed) gtk_gl_area_queue_render(GTK_GL_AREA(p->area));
        return G_SOURCE_REMOVE;
    }, ctx);
}

void start_playback(Player *p) {
    if (p->files.empty()) return;
    command(p, {"loadfile", p->files[0].c_str(), "replace"});
    for (size_t i = 1; i < p->files.size(); ++i) command(p, {"loadfile", p->files[i].c_str(), "append"});
    if (p->start > 0) {
        int64_t index = p->start;
        mpv_set_property(p->h, "playlist-pos", MPV_FORMAT_INT64, &index);
    }
}

void on_realize(GtkWidget *w, gpointer pp) {
    auto *p = static_cast<Player *>(pp);
    gtk_gl_area_make_current(GTK_GL_AREA(w));
    if (gtk_gl_area_get_error(GTK_GL_AREA(w)) || p->rc || !p->h) return;
    mpv_opengl_init_params init{get_proc, nullptr};
    mpv_render_param params[] = {
        {MPV_RENDER_PARAM_API_TYPE, const_cast<char *>(MPV_RENDER_API_TYPE_OPENGL)},
        {MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &init},
        {MPV_RENDER_PARAM_INVALID, nullptr}};
    if (mpv_render_context_create(&p->rc, p->h, params) < 0) {
        dlog("mpv: cannot create the render context");
        p->rc = nullptr;
        return;
    }
    mpv_render_context_set_update_callback(p->rc, on_update, p);
    start_playback(p);
}

// A video in a window: the picture sits between the top bar and the control row, so they never cover it (with
// the GTK theme the bars are taller than the black bands of a 16:9 video in the 1100 x 680 window). The room is
// the bars' own height, kept also while they are hidden (the picture does not jump). Full screen: the whole screen.
void keep_room_for_bars(Player *p) {
    if (p->audio || !p->h) return;
    int h = gtk_widget_get_height(p->area);
    if (h <= 0) return;
    double top = 0, bottom = 0;
    if (!p->fullscreen) {
        int mn = 0, nat = 0;
        if (GtkWidget *t = gtk_revealer_get_child(GTK_REVEALER(p->top_rev))) {
            gtk_widget_measure(t, GTK_ORIENTATION_VERTICAL, -1, &mn, &nat, nullptr, nullptr);
            top = nat;
        }
        gtk_widget_measure(p->bar, GTK_ORIENTATION_VERTICAL, -1, &mn, &nat, nullptr, nullptr);
        bottom = nat;
        top = std::min(top / h, 0.25);
        bottom = std::min(bottom / h, 0.25);
    }
    if (std::abs(top - p->margin_top) < 0.001 && std::abs(bottom - p->margin_bottom) < 0.001) return;
    p->margin_top = top;
    p->margin_bottom = bottom;
    mpv_set_property(p->h, "video-margin-ratio-top", MPV_FORMAT_DOUBLE, &top);
    mpv_set_property(p->h, "video-margin-ratio-bottom", MPV_FORMAT_DOUBLE, &bottom);
}

gboolean on_render(GtkGLArea *area, GdkGLContext *, gpointer pp) {
    auto *p = static_cast<Player *>(pp);
    if (!p->rc || p->closed) return TRUE;
    keep_room_for_bars(p);
    using GetInt = void (*)(unsigned, int *);
    static GetInt get_integerv = reinterpret_cast<GetInt>(get_proc(nullptr, "glGetIntegerv"));
    int fbo = 0;
    if (get_integerv) get_integerv(0x8CA6, &fbo);        // GL_FRAMEBUFFER_BINDING
    int scale = gtk_widget_get_scale_factor(GTK_WIDGET(area));
    mpv_opengl_fbo f{fbo, gtk_widget_get_width(GTK_WIDGET(area)) * scale,
                     gtk_widget_get_height(GTK_WIDGET(area)) * scale, 0};
    int flip = 1;
    mpv_render_param params[] = {{MPV_RENDER_PARAM_OPENGL_FBO, &f},
                                 {MPV_RENDER_PARAM_FLIP_Y, &flip},
                                 {MPV_RENDER_PARAM_INVALID, nullptr}};
    mpv_render_context_render(p->rc, params);
    return TRUE;
}

// GDK key -> the name mpv's input system knows ("" = none).
std::string mpv_key(guint kv, GdkModifierType st) {
    std::string k;
    bool special = true;
    switch (kv) {
    case GDK_KEY_space: k = "SPACE"; break;
    case GDK_KEY_Return: case GDK_KEY_KP_Enter: k = "ENTER"; break;
    case GDK_KEY_Escape: k = "ESC"; break;
    case GDK_KEY_BackSpace: k = "BS"; break;
    case GDK_KEY_Tab: k = "TAB"; break;
    case GDK_KEY_Left: k = "LEFT"; break;
    case GDK_KEY_Right: k = "RIGHT"; break;
    case GDK_KEY_Up: k = "UP"; break;
    case GDK_KEY_Down: k = "DOWN"; break;
    case GDK_KEY_Page_Up: k = "PGUP"; break;
    case GDK_KEY_Page_Down: k = "PGDWN"; break;
    case GDK_KEY_Home: k = "HOME"; break;
    case GDK_KEY_End: k = "END"; break;
    case GDK_KEY_Insert: k = "INS"; break;
    case GDK_KEY_Delete: k = "DEL"; break;
    default:
        special = false;
        if (kv >= GDK_KEY_F1 && kv <= GDK_KEY_F12) { k = "F" + std::to_string(kv - GDK_KEY_F1 + 1); special = true; }
        else if (gunichar u = gdk_keyval_to_unicode(kv)) {
            if (u <= 32) return "";
            char buf[8] = {0};
            g_unichar_to_utf8(u, buf);
            k = buf;
        } else return "";
    }
    std::string mods;
    if (st & GDK_CONTROL_MASK) mods += "Ctrl+";
    if (st & GDK_ALT_MASK) mods += "Alt+";
    if (special && (st & GDK_SHIFT_MASK)) mods += "Shift+";
    return mods + k;
}

void dock(Player *p);
void show_list(Player *p);
std::function<bool(guint, GdkModifierType)> g_key_hook;   // the player's keys (main: Settings → Player → Keys)

gboolean on_key(GtkEventControllerKey *, guint kv, guint, GdkModifierType st, gpointer pp) {
    auto *p = static_cast<Player *>(pp);
    if ((st & GDK_CONTROL_MASK) && (kv == GDK_KEY_w || kv == GDK_KEY_W)) {
        gtk_window_close(GTK_WINDOW(p->win));
        return TRUE;
    }
    // the music player: the same keys as in the main window (Settings → Player → Keys; main decides)
    if (p->audio && p == g_cur_audio && g_key_hook && g_key_hook(kv, st)) return TRUE;
    if (p->list_pop && gtk_widget_get_visible(p->list_pop)) return FALSE;   // the track list has the keys (Esc closes it)
    if (list_open(p)) {                  // the list in the window: Esc closes it, the arrows and Enter are its own
        if (kv == GDK_KEY_Escape) { reveal_list(p, false); return TRUE; }
        for (guint k : {GDK_KEY_Up, GDK_KEY_Down, GDK_KEY_Page_Up, GDK_KEY_Page_Down, GDK_KEY_Home, GDK_KEY_End,
                        GDK_KEY_Return, GDK_KEY_KP_Enter})
            if (kv == k) return FALSE;
    }
    if (kv == GDK_KEY_Escape && !(st & (GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_SHIFT_MASK))) {
        // Esc: leaves full screen first, then closes the player (like every other OpusFM window).
        if (p->fullscreen) command(p, {"set", "fullscreen", "no"});
        else gtk_window_close(GTK_WINDOW(p->win));
        return TRUE;
    }
    show_controls(p);
    std::string k = mpv_key(kv, st);
    if (k.empty()) return FALSE;
    command(p, {"keypress", k.c_str()});
    return TRUE;
}

void send_mouse(Player *p, double x, double y) {
    int s = gtk_widget_get_scale_factor(p->area);
    std::string xs = std::to_string(static_cast<int>(x * s)), ys = std::to_string(static_cast<int>(y * s));
    command(p, {"mouse", xs.c_str(), ys.c_str()});
}

gboolean on_hide_timer(gpointer pp) {
    auto *p = static_cast<Player *>(pp);
    if (!g_live.count(p)) return G_SOURCE_REMOVE;
    p->hide_timer = 0;
    if (!p->over_bar && !p->closed && !(p->audio && !p->fullscreen)) {
        gtk_revealer_set_reveal_child(GTK_REVEALER(p->revealer), FALSE);
        if (p->top_rev) gtk_revealer_set_reveal_child(GTK_REVEALER(p->top_rev), FALSE);
        gtk_widget_set_cursor_from_name(p->area, "none");
    }
    return G_SOURCE_REMOVE;
}

// Shows the bar and the mouse pointer; they disappear again after 2.5 s without movement.
void show_controls(Player *p) {
    gtk_revealer_set_reveal_child(GTK_REVEALER(p->revealer), TRUE);
    if (p->top_rev) gtk_revealer_set_reveal_child(GTK_REVEALER(p->top_rev), TRUE);
    gtk_widget_set_cursor_from_name(p->area, nullptr);
    if (p->hide_timer) g_source_remove(p->hide_timer);
    p->hide_timer = g_timeout_add(2500, on_hide_timer, p);
}

void on_bar_enter(GtkEventControllerMotion *, double, double, gpointer pp) {
    auto *p = static_cast<Player *>(pp);
    p->over_bar = true;
    if (gtk_revealer_get_reveal_child(GTK_REVEALER(p->revealer))) show_controls(p);
}

void on_bar_leave(GtkEventControllerMotion *, gpointer pp) {
    auto *p = static_cast<Player *>(pp);
    p->over_bar = false;
    // Leaving because the bar just slid away must not bring it back.
    if (gtk_revealer_get_reveal_child(GTK_REVEALER(p->revealer))) show_controls(p);
}

void on_motion(GtkEventControllerMotion *, double x, double y, gpointer pp) {
    auto *p = static_cast<Player *>(pp);
    bool moved = p->last_x < 0 || std::abs(x - p->last_x) >= 1.0 || std::abs(y - p->last_y) >= 1.0;
    p->last_x = x;
    p->last_y = y;
    if (!moved) return;                       // the same position again: not a real movement
    send_mouse(p, x, y);
    show_controls(p);
}

void on_pressed(GtkGestureClick *g, int n, double x, double y, gpointer pp) {
    auto *p = static_cast<Player *>(pp);
    if (p->host) gtk_widget_grab_focus(p->area);       // in the YouTube viewer a click on the picture gives it the keys
    guint b = gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(g));
    int s = gtk_widget_get_scale_factor(p->area);
    std::string xs = std::to_string(static_cast<int>(x * s)), ys = std::to_string(static_cast<int>(y * s));
    const char *btn = b == 3 ? "2" : (b == 2 ? "1" : "0");
    command(p, {"mouse", xs.c_str(), ys.c_str(), btn, n >= 2 ? "double" : "single"});
}

gboolean on_scroll(GtkEventControllerScroll *, double, double dy, gpointer pp) {
    auto *p = static_cast<Player *>(pp);
    if (dy < 0) command(p, {"keypress", "WHEEL_UP"});
    else if (dy > 0) command(p, {"keypress", "WHEEL_DOWN"});
    return TRUE;
}

gboolean on_seek(GtkRange *, GtkScrollType, double value, gpointer pp) {
    auto *p = static_cast<Player *>(pp);
    std::string v = std::to_string(value);
    command(p, {"seek", v.c_str(), "absolute"});
    return FALSE;
}

void on_volume(GtkRange *r, gpointer pp) {
    auto *p = static_cast<Player *>(pp);
    if (p->updating || !p->h) return;
    double v = gtk_range_get_value(r);
    mpv_set_property(p->h, "volume", MPV_FORMAT_DOUBLE, &v);
}

// A file with chapters (an album image with a CUE sheet): the buttons jump between the tracks (chapters).
bool has_chapters(Player *p) {
    int64_t ch = 0;
    return p->h && mpv_get_property(p->h, "chapters", MPV_FORMAT_INT64, &ch) >= 0 && ch > 1;
}
void on_btn_prev(GtkButton *, gpointer pp) {
    auto *p = static_cast<Player *>(pp);
    if (has_chapters(p)) command(p, {"add", "chapter", "-1"});
    else command(p, {"playlist-prev"});
}
void on_btn_next(GtkButton *, gpointer pp) {
    auto *p = static_cast<Player *>(pp);
    if (has_chapters(p)) command(p, {"add", "chapter", "1"});
    else command(p, {"playlist-next"});
}
void on_btn_play(GtkButton *, gpointer pp) { command(static_cast<Player *>(pp), {"cycle", "pause"}); }
void on_btn_full(GtkButton *, gpointer pp) { command(static_cast<Player *>(pp), {"cycle", "fullscreen"}); }

// Audio: the window follows its content (no empty space): for a moment it is not resizable, so GTK
// fits it to what is inside; then the user can resize it again.
void fit_window(Player *p) {
    gtk_window_set_resizable(GTK_WINDOW(p->win), FALSE);
    g_timeout_add_once(300, +[](gpointer pp) {
        auto *q = static_cast<Player *>(pp);
        if (g_live.count(q)) gtk_window_set_resizable(GTK_WINDOW(q->win), TRUE);
    }, p);
}

GtkWidget *tool_button(const char *icon, const char *tip, GCallback cb, Player *p) {
    GtkWidget *b = gtk_button_new_from_icon_name(icon);
    gtk_button_set_has_frame(GTK_BUTTON(b), FALSE);
    gtk_widget_set_focusable(b, FALSE);
    gtk_widget_set_focus_on_click(b, FALSE);
    gtk_widget_set_tooltip_text(b, tip);
    g_signal_connect(b, "clicked", cb, p);
    return b;
}

// ---- dock: the audio player folded into the bottom of the main window ----

// ---- the last volume, music and video each its own (~/.config/opusfm/player.conf [volume] audio= / video=) ----
// It wins over mpv.conf's volume=, so every player starts as loud as the last one was left.

std::string volume_path() {
    gchar *p = g_build_filename(g_get_user_config_dir(), "opusfm", "player.conf", nullptr);
    std::string s = p;
    g_free(p);
    return s;
}

double saved_volume(bool audio) {        // -1 = none saved yet
    GKeyFile *kf = g_key_file_new();
    double v = -1;
    if (g_key_file_load_from_file(kf, volume_path().c_str(), G_KEY_FILE_NONE, nullptr)) {
        GError *err = nullptr;
        double d = g_key_file_get_double(kf, "volume", audio ? "audio" : "video", &err);
        if (!err && d >= 0 && d <= 130) v = d;
        g_clear_error(&err);
    }
    g_key_file_free(kf);
    return v;
}

double g_vol_pending[2] = {-1, -1};     // [video, audio]: waiting to be written
guint g_vol_timer = 0;

gboolean write_volume(gpointer) {
    g_vol_timer = 0;
    std::string path = volume_path();
    GKeyFile *kf = g_key_file_new();
    g_key_file_load_from_file(kf, path.c_str(), G_KEY_FILE_KEEP_COMMENTS, nullptr);
    for (int a = 0; a < 2; ++a)
        if (g_vol_pending[a] >= 0) g_key_file_set_double(kf, "volume", a ? "audio" : "video", g_vol_pending[a]);
    g_vol_pending[0] = g_vol_pending[1] = -1;
    gchar *dir = g_path_get_dirname(path.c_str());
    g_mkdir_with_parents(dir, 0700);
    g_free(dir);
    if (!g_key_file_save_to_file(kf, path.c_str(), nullptr)) dlog("mpv: the volume could not be saved to %s", path.c_str());
    g_key_file_free(kf);
    return G_SOURCE_REMOVE;
}

void flush_volume() {
    if (!g_vol_timer) return;
    g_source_remove(g_vol_timer);
    write_volume(nullptr);
}

void remember_volume(bool audio, double v) {   // written a second after the last change (a drag gives many)
    g_vol_pending[audio ? 1 : 0] = v;
    if (g_vol_timer) g_source_remove(g_vol_timer);
    g_vol_timer = g_timeout_add(1000, write_volume, nullptr);
}

std::string g_hwdec = "auto-safe";
int g_title_chars = 40;                // docked: the title is always this wide (Settings → General)
GtkWidget *g_dock_host = nullptr;      // box of the main window (set by set_dock_host)
bool g_prefer_docked = false;          // the last audio player was docked: the next one starts docked
std::function<void(bool)> g_dock_hook;  // told when it changes (the main program saves it)

void sync_dock_host() {
    if (g_dock_host) gtk_widget_set_visible(g_dock_host, gtk_widget_get_first_child(g_dock_host) != nullptr);
}

void dock(Player *p) {
    if (!g_dock_host || !p->audio || p->docked || !p->dock_box) return;
    reveal_list(p, false);
    p->docked = true;
    place_list(p);
    g_prefer_docked = true;
    if (g_dock_hook) g_dock_hook(true);
    g_object_ref(p->bar);
    gtk_revealer_set_child(GTK_REVEALER(p->revealer), nullptr);
    gtk_box_append(GTK_BOX(p->bar_slot), p->bar);
    g_object_unref(p->bar);
    if (p->dock_btn) gtk_widget_set_visible(p->dock_btn, FALSE);
    if (p->close_btn) gtk_widget_set_visible(p->close_btn, FALSE);
    gtk_box_append(GTK_BOX(g_dock_host), p->dock_box);
    sync_dock_host();
    gtk_widget_set_visible(p->win, FALSE);
}

// The track list (Ctrl+P while music plays, P = playlist): the popover of the list button in the dock, over the cover in the window.
void show_list(Player *p) {
    if (!p->list_btn) return;
    if (p->list_pop && gtk_widget_get_visible(p->list_pop)) {   // the same key again: the list goes (a toggle)
        gtk_popover_popdown(GTK_POPOVER(p->list_pop));
        return;
    }
    if (!p->docked) {
        gtk_window_present(GTK_WINDOW(p->win));
        show_controls(p);
        reveal_list(p, !list_open(p));
        return;
    }
    gtk_menu_button_popup(GTK_MENU_BUTTON(p->list_btn));
}

void undock(Player *p) {
    if (!p->docked) return;
    if (p->list_pop) gtk_popover_popdown(GTK_POPOVER(p->list_pop));
    p->docked = false;
    place_list(p);
    g_prefer_docked = false;
    if (g_dock_hook) g_dock_hook(false);
    g_object_ref(p->bar);
    gtk_box_remove(GTK_BOX(p->bar_slot), p->bar);
    gtk_revealer_set_child(GTK_REVEALER(p->revealer), p->bar);
    g_object_unref(p->bar);
    if (p->dock_btn) gtk_widget_set_visible(p->dock_btn, TRUE);
    if (p->close_btn) gtk_widget_set_visible(p->close_btn, TRUE);
    if (g_dock_host && gtk_widget_get_parent(p->dock_box) == g_dock_host) gtk_box_remove(GTK_BOX(g_dock_host), p->dock_box);
    sync_dock_host();
    gtk_window_present(GTK_WINDOW(p->win));
    gtk_widget_grab_focus(p->area);
    show_controls(p);
}

void on_btn_dock(GtkButton *, gpointer pp) { dock(static_cast<Player *>(pp)); }
void on_btn_undock(GtkButton *, gpointer pp) { undock(static_cast<Player *>(pp)); }
void on_btn_close_dock(GtkButton *, gpointer pp) { gtk_window_destroy(GTK_WINDOW(static_cast<Player *>(pp)->win)); }

// The docked form of the player: [thumbnail] [title] [controls] [Undock] [close].
void build_dock_box(Player *p, const std::string &cover) {
    p->dock_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    g_object_ref_sink(p->dock_box);
    gtk_widget_add_css_class(p->dock_box, "player-dock");
    auto undock_click = [](Player *q, GtkWidget *w) {
        GtkGesture *g = gtk_gesture_click_new();
        g_signal_connect(g, "released", G_CALLBACK(+[](GtkGestureClick *, int, double, double, gpointer pp) {
            undock(static_cast<Player *>(pp));
        }), q);
        gtk_widget_add_controller(w, GTK_EVENT_CONTROLLER(g));
        gtk_widget_set_cursor_from_name(w, "pointer");
    };
    if (!cover.empty()) {             // docked: only a 32 x 32 thumbnail of the cover
        // A GtkImage with a pixel size: a GtkPicture would ask for the full size of the picture.
        GError *err = nullptr;
        GdkTexture *tex = gdk_texture_new_from_filename(cover.c_str(), &err);
        if (err) g_error_free(err);
        if (tex) {
            GtkWidget *pic = gtk_image_new_from_paintable(GDK_PAINTABLE(tex));
            g_object_unref(tex);
            gtk_image_set_pixel_size(GTK_IMAGE(pic), 32);
            gtk_widget_set_size_request(pic, 32, 32);
            gtk_widget_set_hexpand(pic, FALSE);
            gtk_widget_set_vexpand(pic, FALSE);
            gtk_widget_set_halign(pic, GTK_ALIGN_CENTER);
            gtk_widget_set_valign(pic, GTK_ALIGN_CENTER);
            undock_click(p, pic);
            gtk_widget_set_tooltip_text(pic, "Undock (Ctrl+U)");
            gtk_box_append(GTK_BOX(p->dock_box), pic);
        }
    }
    p->dock_title = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(p->dock_title), 0);
    gtk_label_set_ellipsize(GTK_LABEL(p->dock_title), PANGO_ELLIPSIZE_END);
    // A fixed width: a shorter or longer title does not move the buttons beside it.
    gtk_label_set_width_chars(GTK_LABEL(p->dock_title), g_title_chars);
    gtk_label_set_max_width_chars(GTK_LABEL(p->dock_title), g_title_chars);
    undock_click(p, p->dock_title);
    gtk_box_append(GTK_BOX(p->dock_box), p->dock_title);
    p->dock_quality = gtk_label_new("");
    gtk_widget_add_css_class(p->dock_quality, "dim-label");
    gtk_widget_set_visible(p->dock_quality, FALSE);
    gtk_box_append(GTK_BOX(p->dock_box), p->dock_quality);
    p->bar_slot = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_hexpand(p->bar_slot, TRUE);
    gtk_box_append(GTK_BOX(p->dock_box), p->bar_slot);
    // Undock and Close in an "osd" box like the control row: the same dark background under the pointer.
    GtkWidget *tail = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(tail, "osd");
    gtk_widget_add_css_class(tail, "player-tail");
    gtk_widget_set_valign(tail, GTK_ALIGN_CENTER);
    GtkWidget *ub = tool_button("go-up-symbolic", "Undock (Ctrl+U)", G_CALLBACK(on_btn_undock), p);   // the Dock arrow, pointing up
    gtk_box_append(GTK_BOX(tail), ub);
    GtkWidget *cb = tool_button("window-close-symbolic", "Stop and close the player (Ctrl+Esc)", G_CALLBACK(on_btn_close_dock), p);
    gtk_box_append(GTK_BOX(tail), cb);
    gtk_box_append(GTK_BOX(p->dock_box), tail);
}

gboolean on_close(GtkWindow *, gpointer pp) {
    shutdown(static_cast<Player *>(pp));
    return FALSE;
}

void on_destroy(GtkWidget *, gpointer pp) {
    auto *p = static_cast<Player *>(pp);
    shutdown(p);
    if (p->dock_box) {
        if (g_dock_host && gtk_widget_get_parent(p->dock_box) == g_dock_host) gtk_box_remove(GTK_BOX(g_dock_host), p->dock_box);
        g_object_unref(p->dock_box);
        sync_dock_host();
    }
    g_live.erase(p);
    bool was_cur = p == g_cur_audio;
    if (was_cur) g_cur_audio = nullptr;
    delete p;
    if (was_cur) notify_play();
}

// PERFORMER "…" or TITLE "…" (`what` with the space) at the head of a CUE sheet (before its first FILE); "" = none, or a text not in UTF-8.
std::string cue_head(const std::string &cue, const char *what) {
    gchar *text = nullptr;
    if (!g_file_get_contents(cue.c_str(), &text, nullptr, nullptr)) return "";
    std::string who;
    gchar **lines = g_strsplit_set(text, "\r\n", -1);
    for (gchar **l = lines; *l; ++l) {
        std::string s = g_str_has_prefix(*l, "\xEF\xBB\xBF") ? *l + 3 : *l;
        s.erase(0, s.find_first_not_of(" \t"));
        if (g_ascii_strncasecmp(s.c_str(), "FILE ", 5) == 0) break;
        if (g_ascii_strncasecmp(s.c_str(), what, std::strlen(what)) != 0) continue;
        who = s.substr(std::strlen(what));
        size_t a = who.find('"'), b = who.rfind('"');
        if (a != std::string::npos && b > a) who = who.substr(a + 1, b - a - 1);
        break;
    }
    g_strfreev(lines);
    g_free(text);
    return g_utf8_validate(who.c_str(), -1, nullptr) ? who : "";
}

// A CUE sheet often names a file that does not exist ("CDImage.wav" while the image is CDImage.flac). Then a copy of the
// sheet with the real file (absolute path) is written to the temp folder and played instead.
std::string resolve_cue(const std::string &cue) {
    gchar *text = nullptr;
    gsize len = 0;
    if (!g_file_get_contents(cue.c_str(), &text, &len, nullptr)) return cue;
    std::string data(text, len);
    g_free(text);
    gchar *dir = g_path_get_dirname(cue.c_str());
    std::string d = dir;
    g_free(dir);

    size_t fpos = std::string::npos;
    for (size_t i = 0; i + 5 <= data.size();) {
        size_t eol = data.find('\n', i);
        std::string line = data.substr(i, eol == std::string::npos ? std::string::npos : eol - i);
        size_t a = line.find_first_not_of(" \t");
        if (a != std::string::npos && g_ascii_strncasecmp(line.c_str() + a, "FILE ", 5) == 0) { fpos = i; break; }
        if (eol == std::string::npos) break;
        i = eol + 1;
    }
    if (fpos == std::string::npos) return cue;
    size_t eol = data.find('\n', fpos);
    std::string line = data.substr(fpos, eol == std::string::npos ? std::string::npos : eol - fpos);
    size_t q1 = line.find('"'), q2 = q1 == std::string::npos ? q1 : line.find('"', q1 + 1);
    if (q1 == std::string::npos || q2 == std::string::npos) return cue;
    std::string ref = line.substr(q1 + 1, q2 - q1 - 1);
    std::string full = g_path_is_absolute(ref.c_str()) ? ref : d + "/" + ref;
    if (g_file_test(full.c_str(), G_FILE_TEST_EXISTS)) return cue;       // fine as it is

    auto stem = [](const std::string &n) { size_t dot = n.rfind('.'); return dot == std::string::npos ? n : n.substr(0, dot); };
    gchar *rb = g_path_get_basename(ref.c_str());
    gchar *cb = g_path_get_basename(cue.c_str());
    std::string stems[2] = {stem(rb), stem(cb)};
    g_free(rb);
    g_free(cb);
    std::string found;
    for (const std::string &st : stems) {
        for (const char *ext : {"flac", "ape", "wv", "wav", "tta", "m4a", "alac", "ogg", "opus", "mp3"}) {
            std::string cand = d + "/" + st + "." + ext;
            if (g_file_test(cand.c_str(), G_FILE_TEST_EXISTS)) { found = cand; break; }
        }
        if (!found.empty()) break;
    }
    if (found.empty()) return cue;
    std::string fixed = data.substr(0, fpos) + data.substr(fpos, 0) + line.substr(0, q1 + 1) + found + line.substr(q2) +
                        (eol == std::string::npos ? "" : data.substr(eol));
    gchar *tmp = g_build_filename(g_get_tmp_dir(), "opusfm-cue.cue", nullptr);
    std::string out = tmp;
    g_free(tmp);
    if (!g_file_set_contents(out.c_str(), fixed.data(), (gssize)fixed.size(), nullptr)) return cue;
    dlog("cue: %s names %s, playing %s", cue.c_str(), ref.c_str(), found.c_str());
    return out;
}

// Media files of the directory (audio/video), in natural name order; sets p->start to `path`.
void list_media(Player *p, const std::string &path) {
    gchar *dirname = g_path_get_dirname(path.c_str());
    gchar *base = g_path_get_basename(path.c_str());
    std::vector<std::pair<std::string, std::string>> found;
    GFile *dir = g_file_new_for_path(dirname);
    GFileEnumerator *en = g_file_enumerate_children(dir, "standard::name,standard::content-type,standard::is-hidden",
                                                    G_FILE_QUERY_INFO_NONE, nullptr, nullptr);
    if (en) {
        while (GFileInfo *info = g_file_enumerator_next_file(en, nullptr, nullptr)) {
            const char *name = g_file_info_get_name(info);
            const char *ct = g_file_info_get_content_type(info);
            bool media = ct && (g_str_has_prefix(ct, "video/") || g_str_has_prefix(ct, "audio/"));
            bool self = name && std::string(name) == base;
            if (name && found.size() < 500 && (self || (media && !g_file_info_get_is_hidden(info)))) {
                gchar *key = g_utf8_collate_key_for_filename(name, -1);
                gchar *full = g_build_filename(dirname, name, nullptr);
                found.emplace_back(key, full);
                g_free(key);
                g_free(full);
            }
            g_object_unref(info);
        }
        g_object_unref(en);
    }
    g_object_unref(dir);
    std::sort(found.begin(), found.end());
    for (auto &f : found) p->files.push_back(f.second);
    if (p->files.empty()) p->files.push_back(path);
    for (size_t i = 0; i < p->files.size(); ++i)
        if (p->files[i] == path) p->start = static_cast<int>(i);
    g_free(dirname);
    g_free(base);
}

// Audio / subtitle track menus of the video window: the list is built from mpv's track-list every time the
// menu is opened; a click selects the track (aid / sid), "Off" switches the subtitles off.
struct TrackMenu { Player *p; GtkWidget *box, *pop; std::string type, prop; };
struct TrackPick { TrackMenu *menu; std::string id; };

std::string track_str(Player *p, int64_t i, const char *k) {
    std::string key = "track-list/" + std::to_string(i) + "/" + k;
    char *v = mpv_get_property_string(p->h, key.c_str());
    std::string s = v ? v : "";
    if (v) mpv_free(v);
    return s;
}

void track_menu_fill(GtkMenuButton *, gpointer data) {
    auto *tm = static_cast<TrackMenu *>(data);
    while (GtkWidget *c = gtk_widget_get_first_child(tm->box)) gtk_box_remove(GTK_BOX(tm->box), c);
    auto add = [tm](const std::string &text, bool on, const std::string &id) {
        GtkWidget *b = gtk_button_new_with_label(((on ? "\u25CF  " : "     ") + text).c_str());
        gtk_button_set_has_frame(GTK_BUTTON(b), FALSE);
        if (GtkWidget *l = gtk_button_get_child(GTK_BUTTON(b)); l && GTK_IS_LABEL(l)) gtk_label_set_xalign(GTK_LABEL(l), 0);
        gtk_widget_set_focusable(b, FALSE);
        g_signal_connect_data(b, "clicked", G_CALLBACK(+[](GtkButton *, gpointer d) {
            auto *pick = static_cast<TrackPick *>(d);
            mpv_set_property_string(pick->menu->p->h, pick->menu->prop.c_str(), pick->id.c_str());
            gtk_popover_popdown(GTK_POPOVER(pick->menu->pop));
        }), new TrackPick{tm, id}, +[](gpointer d, GClosure *) { delete static_cast<TrackPick *>(d); }, GConnectFlags(0));
        gtk_box_append(GTK_BOX(tm->box), b);
    };
    int64_t n = 0;
    mpv_get_property(tm->p->h, "track-list/count", MPV_FORMAT_INT64, &n);
    bool any = false, none_on = true;
    std::vector<std::tuple<std::string, bool, std::string>> rows;
    for (int64_t i = 0; i < n; ++i) {
        if (track_str(tm->p, i, "type") != tm->type) continue;
        std::string id = track_str(tm->p, i, "id"), lang = track_str(tm->p, i, "lang"),
                    title = track_str(tm->p, i, "title"), codec = track_str(tm->p, i, "codec");
        bool sel = track_str(tm->p, i, "selected") == "yes";
        std::string text = id;
        if (!lang.empty()) text += "  " + lang;
        if (!title.empty()) text += "  " + title;
        if (!codec.empty()) text += "  (" + codec + ")";
        if (sel) none_on = false;
        rows.emplace_back(text, sel, id);
        any = true;
    }
    if (tm->type == "sub") add("Off", none_on, "no");
    for (auto &r : rows) add(std::get<0>(r), std::get<1>(r), std::get<2>(r));
    if (!any) gtk_box_append(GTK_BOX(tm->box), gtk_label_new("(none)"));
}

GtkWidget *track_button(Player *p, const char *icon, const char *tip, const char *type, const char *prop) {
    GtkWidget *btn = gtk_menu_button_new();
    if (icon && *icon == '=') gtk_menu_button_set_label(GTK_MENU_BUTTON(btn), icon + 1);   // "=CC": a text instead of an icon
    else gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(btn), icon);
    gtk_menu_button_set_direction(GTK_MENU_BUTTON(btn), GTK_ARROW_UP);
    gtk_menu_button_set_has_frame(GTK_MENU_BUTTON(btn), FALSE);
    gtk_widget_set_focusable(btn, FALSE);
    gtk_widget_set_tooltip_text(btn, tip);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *pop = gtk_popover_new();
    gtk_popover_set_child(GTK_POPOVER(pop), box);
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(btn), pop);
    auto *tm = new TrackMenu{p, box, pop, type, prop};
    gtk_menu_button_set_create_popup_func(GTK_MENU_BUTTON(btn), track_menu_fill, tm,
                                          +[](gpointer d) { delete static_cast<TrackMenu *>(d); });
    // the bars must not hide under an open menu
    g_signal_connect(pop, "notify::visible", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer d) {
        auto *q = static_cast<Player *>(d);
        bool vis = gtk_widget_get_visible(GTK_WIDGET(o));
        q->over_bar = vis;
        if (!vis) show_controls(q);
    }), p);
    return btn;
}

// The user's ~/.config/mpv/mpv.conf is applied option by option, except the options that would open a
// window of their own (vo=gpu, fullscreen, geometry, ...): the picture must stay in our GtkGLArea.
// List options written as "name-append=value" (also -add, -pre, -remove, -toggle, -clr) are not options of their own for
// libmpv: they are queued and applied with the change-list command once the player is initialised.
std::vector<std::array<std::string, 3>> g_list_ops;

void apply_list_ops(mpv_handle *h) {
    for (const auto &op : g_list_ops) {
        const char *argv[] = {"change-list", op[0].c_str(), op[1].c_str(), op[2].c_str(), nullptr};
        int rc = mpv_command(h, argv);
        if (rc < 0) dlog("mpv: %s-%s=%s not applied (%s)", op[0].c_str(), op[1].c_str(), op[2].c_str(), mpv_error_string(rc));
    }
    g_list_ops.clear();
}

void apply_user_config(mpv_handle *h) {
    g_list_ops.clear();
    static const char *const skip[] = {"vo", "gpu-context", "gpu-api", "wid", "force-window", "fs", "fullscreen",
                                       "geometry", "autofit", "autofit-larger", "autofit-smaller", "ontop", "border",
                                       "title", "screen", "fs-screen", "x11-name", "native-fs", "keepaspect-window",
                                       "window-maximized", "window-minimized", "window-scale", "snap-window",
                                       "force-window-position", "hidpi-window-scale", "idle", "osd-on-seek-x"};
    gchar *dir = g_build_filename(g_get_user_config_dir(), "mpv", nullptr);
    gchar *conf = g_build_filename(dir, "mpv.conf", nullptr);
    gchar *input = g_build_filename(dir, "input.conf", nullptr);
    gchar *data = nullptr;
    if (g_file_test(input, G_FILE_TEST_EXISTS)) mpv_set_option_string(h, "input-conf", input);
    if (g_file_get_contents(conf, &data, nullptr, nullptr)) {
        gchar **lines = g_strsplit(data, "\n", -1);
        for (gchar **l = lines; *l; ++l) {
            std::string line = g_strstrip(*l);
            if (line.empty() || line[0] == '#') continue;
            if (line[0] == '[') break;                       // profiles and auto-profiles start here
            std::string key = line, val = "yes";
            size_t eq = line.find('=');
            if (eq != std::string::npos) {
                key = line.substr(0, eq);
                val = line.substr(eq + 1);
                gchar *k = g_strstrip(g_strdup(key.c_str()));
                gchar *v = g_strstrip(g_strdup(val.c_str()));
                key = k;
                val = v;
                g_free(k);
                g_free(v);
                if (val.size() >= 2 && ((val.front() == '"' && val.back() == '"') || (val.front() == '\'' && val.back() == '\'')))
                    val = val.substr(1, val.size() - 2);
            } else if (key.rfind("no-", 0) == 0) {
                key = key.substr(3);
                val = "no";
            }
            bool skipped = false;
            for (const char *x : skip) if (key == x) skipped = true;
            if (skipped) continue;
            int rc = mpv_set_option_string(h, key.c_str(), val.c_str());
            if (rc < 0) {
                for (const char *sfx : {"append", "add", "pre", "remove", "toggle", "clr"}) {
                    std::string s = std::string("-") + sfx;
                    if (key.size() > s.size() && key.compare(key.size() - s.size(), s.size(), s) == 0) {
                        g_list_ops.push_back({key.substr(0, key.size() - s.size()), sfx, val});
                        rc = 0;
                        break;
                    }
                }
            }
            if (rc < 0) dlog("mpv: option %s=%s not applied (%s)", key.c_str(), val.c_str(), mpv_error_string(rc));
        }
        g_strfreev(lines);
        g_free(data);
    }
    g_free(input);
    g_free(conf);
    g_free(dir);
}

}  // namespace

// host != nullptr: the picture and the controls go to that box of `parent` (the YouTube viewer) instead of a window of their own.
void open_impl(GtkWindow *parent, const std::string &path, GtkWidget *host) {
    // A web address goes to the video window that is already open (one window for the whole YouTube browsing).
    if (host) {
        for (Player *q : g_live) {
            if (q->host != host || q->closed || !q->h) continue;
            q->files.assign(1, path);
            command(q, {"loadfile", path.c_str(), "replace"});
            return;
        }
    } else if (path.rfind("http://", 0) == 0 || path.rfind("https://", 0) == 0) {
        for (Player *q : g_live) {
            if (q->audio || q->closed || !q->h || q->host) continue;
            q->files.assign(1, path);
            command(q, {"loadfile", path.c_str(), "replace"});
            gtk_window_present(GTK_WINDOW(q->win));
            return;
        }
    }
    setlocale(LC_NUMERIC, "C");                  // libmpv refuses to start with another numeric locale
    mpv_handle *h = mpv_create();
    if (!h) { dlog("mpv: mpv_create failed"); return; }
    mpv_set_option_string(h, "config", "no");                    // mpv.conf is applied by apply_user_config()
    mpv_set_option_string(h, "vo", "libmpv");
    mpv_set_option_string(h, "input-default-bindings", "yes");
    mpv_set_option_string(h, "terminal", "no");
    if (g_hwdec != "no") {                                       // GPU decoding; mpv falls back to software itself
        int rc = mpv_set_option_string(h, "hwdec", g_hwdec.c_str());
        if (rc < 0) { dlog("mpv: hwdec=%s not accepted (%s)", g_hwdec.c_str(), mpv_error_string(rc)); mpv_set_option_string(h, "hwdec", "auto"); }
    }
    apply_user_config(h);                                        // ~/.config/mpv/mpv.conf and input.conf
    mpv_set_option_string(h, "vo", "libmpv");
    if (mpv_initialize(h) < 0) { dlog("mpv: mpv_initialize failed"); mpv_terminate_destroy(h); return; }
    apply_list_ops(h);

    Player *p = new Player;
    p->h = h;
    g_live.insert(p);
    if (path.rfind("http://", 0) == 0 || path.rfind("https://", 0) == 0) p->files.push_back(path);   // a stream (yt-dlp)
    else if (path.size() > 4 && g_ascii_strcasecmp(path.c_str() + path.size() - 4, ".cue") == 0) {
        p->cue_file = path;
        p->cue_artist = cue_head(path, "PERFORMER ");
        p->cue_album = cue_head(path, "TITLE ");
        p->files.push_back(resolve_cue(path));    // a CUE sheet is the whole album: its tracks are chapters
        p->start = 0;
    }
    else list_media(p, path);

    mpv_observe_property(h, 1, "time-pos", MPV_FORMAT_DOUBLE);
    mpv_observe_property(h, 2, "duration", MPV_FORMAT_DOUBLE);
    mpv_observe_property(h, 3, "pause", MPV_FORMAT_FLAG);
    mpv_observe_property(h, 4, "volume", MPV_FORMAT_DOUBLE);
    mpv_observe_property(h, 5, "media-title", MPV_FORMAT_STRING);
    mpv_observe_property(h, 11, "metadata/by-key/Artist", MPV_FORMAT_STRING);
    mpv_observe_property(h, 12, "chapter-metadata/by-key/performer", MPV_FORMAT_STRING);
    mpv_observe_property(h, 6, "fullscreen", MPV_FORMAT_FLAG);
    mpv_observe_property(h, 7, "playlist-pos", MPV_FORMAT_INT64);
    mpv_observe_property(h, 8, "playlist-count", MPV_FORMAT_INT64);
    mpv_observe_property(h, 9, "chapter-list", MPV_FORMAT_NODE);
    mpv_observe_property(h, 10, "chapter", MPV_FORMAT_INT64);
    mpv_observe_property(h, 13, "sub-text", MPV_FORMAT_STRING);       // music: the subtitles are shown by us
    mpv_observe_property(h, 14, "sub-visibility", MPV_FORMAT_FLAG);
    mpv_set_wakeup_callback(h, on_wakeup, p);

    // Audio file: a small player with the track list; a cover (cover / folder / front .jpg .png) is shown if there is one.
    bool has_cover = false;
    std::string cover_file;
    {
        gchar *ct = g_content_type_guess(path.c_str(), nullptr, 0, nullptr);
        p->audio = ct && g_str_has_prefix(ct, "audio/");
        if (path.size() > 4 && g_ascii_strcasecmp(path.c_str() + path.size() - 4, ".cue") == 0) p->audio = true;   // CUE sheet: an album image
        g_free(ct);
        if (p->audio) {
            gchar *dirname = g_path_get_dirname(path.c_str());
            // cover / folder / front (.jpg .jpeg .png .webp), upper or lower case
            if (GDir *d = g_dir_open(dirname, 0, nullptr)) {
                while (const gchar *name = g_dir_read_name(d)) {
                    gchar *low = g_ascii_strdown(name, -1);
                    for (const char *n : {"cover", "folder", "front"})
                        for (const char *e : {"jpg", "jpeg", "png", "webp"}) {
                            gchar *want = g_strdup_printf("%s.%s", n, e);
                            if (!has_cover && g_strcmp0(low, want) == 0) {
                                gchar *full = g_build_filename(dirname, name, nullptr);
                                cover_file = full;
                                has_cover = true;
                                g_free(full);
                            }
                            g_free(want);
                        }
                    g_free(low);
                }
                g_dir_close(d);
            }
            g_free(dirname);
        }
    }

    if (!host) {                                 // the last volume of music / video (the YouTube viewer keeps mpv's)
        double v = saved_volume(p->audio);
        if (v >= 0 && mpv_set_property(h, "volume", MPV_FORMAT_DOUBLE, &v) >= 0) p->vol_wait = v;
    }

    if (p->audio) {                              // a new audio player replaces the running one
        std::vector<Player *> old;
        for (Player *q : g_live) if (q != p && q->audio) old.push_back(q);
        for (Player *q : old) gtk_window_destroy(GTK_WINDOW(q->win));
    }

    if (host) {
        p->win = GTK_WIDGET(parent);             // full screen, title and Esc act on the viewer's window
        p->host = host;
        p->audio = false;
    } else {
        p->win = gtk_window_new();
        if (parent) gtk_window_set_transient_for(GTK_WINDOW(p->win), parent);
        playercolors::use();                     // music and video alike: the colours of the desktop (one switch for both)
        gtk_widget_add_css_class(p->win, "player-win");
        if (p->audio) gtk_window_set_default_size(GTK_WINDOW(p->win), 480, -1);
        else gtk_window_set_default_size(GTK_WINDOW(p->win), 1100, 680);
        // the title bar of all OpusFM windows (on Hyprland inside the window: no gap while it is dragged)
        dlgframe::header(GTK_WINDOW(p->win), "OpusFM player");
        g_object_set_data(G_OBJECT(p->win), "dlgframe-no-esc", GINT_TO_POINTER(1));   // its keys as before: Esc is not "close" here
    }

    p->area = gtk_gl_area_new();
    gtk_gl_area_set_auto_render(GTK_GL_AREA(p->area), FALSE);
    gtk_widget_set_hexpand(p->area, TRUE);
    gtk_widget_set_vexpand(p->area, !p->audio);
    if (p->audio) gtk_widget_set_size_request(p->area, 1, 1);
    gtk_widget_set_focusable(p->area, TRUE);
    g_signal_connect(p->area, "realize", G_CALLBACK(on_realize), p);
    g_signal_connect(p->area, "render", G_CALLBACK(on_render), p);

    GtkEventController *motion = gtk_event_controller_motion_new();
    g_signal_connect(motion, "motion", G_CALLBACK(on_motion), p);
    gtk_widget_add_controller(p->area, motion);
    GtkGesture *click = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), 0);
    g_signal_connect(click, "pressed", G_CALLBACK(on_pressed), p);
    gtk_widget_add_controller(p->area, GTK_EVENT_CONTROLLER(click));
    GtkEventController *wheel = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
    g_signal_connect(wheel, "scroll", G_CALLBACK(on_scroll), p);
    gtk_widget_add_controller(p->area, wheel);

    // Bottom row: previous, play / pause, next, position, time, volume, full screen.
    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    p->bar = bar;
    gtk_widget_set_margin_start(bar, 6);
    gtk_widget_set_margin_end(bar, 6);
    // the tooltips name the keys; music: also the ones of the main window (Settings → Player → Keys, the defaults)
    p->play = tool_button("media-playback-pause-symbolic",
                          p->audio ? "Play / pause (Space; in the main window Ctrl+Space)" : "Play / pause (Space)",
                          G_CALLBACK(on_btn_play), p);
    p->seek = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 1, 1);
    gtk_scale_set_draw_value(GTK_SCALE(p->seek), FALSE);
    gtk_widget_set_hexpand(p->seek, TRUE);
    gtk_widget_set_size_request(p->seek, 90, -1);
    gtk_widget_set_focusable(p->seek, FALSE);
    g_signal_connect(p->seek, "change-value", G_CALLBACK(on_seek), p);
    p->time = gtk_label_new("0:00 / 0:00");
    // the time must not change its width every second (the window was laid out again: the booklet jumped):
    // digits of one width (tabular figures) and a fixed number of characters
    gtk_widget_add_css_class(p->time, "mpv-time");
    gtk_label_set_width_chars(GTK_LABEL(p->time), 13);           // "00:00 / 00:00"
    gtk_label_set_xalign(GTK_LABEL(p->time), 1.0f);
    {
        static bool css = false;
        if (!css) {
            css = true;
            GtkCssProvider *cp = gtk_css_provider_new();
            gtk_css_provider_load_from_string(cp, "label.mpv-time { font-feature-settings: \"tnum\"; }");
            gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                                       GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
            g_object_unref(cp);
        }
    }
    p->vol = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 130, 5);
    gtk_scale_set_draw_value(GTK_SCALE(p->vol), FALSE);
    gtk_widget_set_size_request(p->vol, 110, -1);
    gtk_widget_set_focusable(p->vol, FALSE);
    g_signal_connect(p->vol, "value-changed", G_CALLBACK(on_volume), p);
    gtk_box_append(GTK_BOX(bar), tool_button("media-skip-backward-symbolic",
                                               p->audio ? "Previous track (Ctrl+←)" : "Previous file",
                                               G_CALLBACK(on_btn_prev), p));
    gtk_box_append(GTK_BOX(bar), p->play);
    gtk_box_append(GTK_BOX(bar), tool_button("media-skip-forward-symbolic",
                                               p->audio ? "Next track (Ctrl+→)" : "Next file",
                                               G_CALLBACK(on_btn_next), p));
    gtk_box_append(GTK_BOX(bar), p->seek);
    gtk_box_append(GTK_BOX(bar), p->time);
    gtk_box_append(GTK_BOX(bar), gtk_image_new_from_icon_name("audio-volume-high-symbolic"));
    gtk_box_append(GTK_BOX(bar), p->vol);
    if (p->audio) {
        p->list_btn = gtk_menu_button_new();
        gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(p->list_btn), "view-list-symbolic");
        gtk_menu_button_set_direction(GTK_MENU_BUTTON(p->list_btn), GTK_ARROW_UP);
        gtk_menu_button_set_has_frame(GTK_MENU_BUTTON(p->list_btn), FALSE);   // like the other buttons of the row
        gtk_widget_set_focusable(p->list_btn, FALSE);
        gtk_widget_set_tooltip_text(p->list_btn, "Track list (Ctrl+P)");
        gtk_box_append(GTK_BOX(bar), p->list_btn);
        GtkGesture *lg = gtk_gesture_click_new();        // in the window the list opens over the cover, not in the popover
        gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(lg), GTK_PHASE_CAPTURE);
        g_signal_connect(lg, "pressed", G_CALLBACK(+[](GtkGestureClick *g, int, double, double, gpointer pp) {
            auto *q = static_cast<Player *>(pp);
            if (q->docked) return;
            gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED);
            show_list(q);
        }), p);
        gtk_widget_add_controller(p->list_btn, GTK_EVENT_CONTROLLER(lg));
        if (g_dock_host) {
            p->dock_btn = tool_button("go-down-symbolic", "Dock into the main window (Ctrl+U)",
                                      G_CALLBACK(on_btn_dock), p);
            gtk_box_append(GTK_BOX(bar), p->dock_btn);
        }
    }
    else {
        gtk_box_append(GTK_BOX(bar), track_button(p, "audio-x-generic-symbolic", "Audio track", "audio", "aid"));
        gtk_box_append(GTK_BOX(bar), track_button(p, "=CC", "Subtitles", "sub", "sid"));
        gtk_box_append(GTK_BOX(bar), tool_button("view-fullscreen-symbolic", "Full screen (F)", G_CALLBACK(on_btn_full), p));
    }

    if (!host) {                                  // small close icon, like the docked bar (no title bar on tiling compositors)
        GtkWidget *x = tool_button("window-close-symbolic", "Close (Esc)", G_CALLBACK(+[](GtkButton *, gpointer pp) {
            gtk_window_close(GTK_WINDOW(static_cast<Player *>(pp)->win));
        }), p);
        gtk_box_append(GTK_BOX(bar), x);
        p->close_btn = x;
    }
    gtk_widget_add_css_class(bar, "osd");
    gtk_widget_add_css_class(bar, "player-bar");
    for (GtkWidget *c = gtk_widget_get_first_child(bar); c; c = gtk_widget_get_next_sibling(c))
        gtk_widget_set_valign(c, GTK_ALIGN_CENTER);      // the buttons keep their own height
    gtk_widget_set_margin_start(bar, 0);
    gtk_widget_set_margin_end(bar, 0);
    GtkEventController *bar_motion = gtk_event_controller_motion_new();
    g_signal_connect(bar_motion, "enter", G_CALLBACK(on_bar_enter), p);
    g_signal_connect(bar_motion, "leave", G_CALLBACK(on_bar_leave), p);
    gtk_widget_add_controller(bar, bar_motion);

    p->revealer = gtk_revealer_new();
    gtk_revealer_set_transition_type(GTK_REVEALER(p->revealer), GTK_REVEALER_TRANSITION_TYPE_SLIDE_UP);
    gtk_revealer_set_reveal_child(GTK_REVEALER(p->revealer), TRUE);
    gtk_widget_set_halign(p->revealer, GTK_ALIGN_FILL);
    gtk_widget_set_valign(p->revealer, GTK_ALIGN_END);
    gtk_revealer_set_child(GTK_REVEALER(p->revealer), bar);

    // Top bar: track number and title; it hides together with the controls.
    p->top_rev = gtk_revealer_new();
    gtk_revealer_set_transition_type(GTK_REVEALER(p->top_rev), GTK_REVEALER_TRANSITION_TYPE_SLIDE_DOWN);
    gtk_revealer_set_reveal_child(GTK_REVEALER(p->top_rev), TRUE);
    gtk_widget_set_halign(p->top_rev, GTK_ALIGN_FILL);
    gtk_widget_set_valign(p->top_rev, GTK_ALIGN_START);
    p->info = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(p->info), 0);
    gtk_label_set_ellipsize(GTK_LABEL(p->info), PANGO_ELLIPSIZE_MIDDLE);
    gtk_widget_set_hexpand(p->info, TRUE);
    gtk_widget_set_margin_start(p->info, 14);
    gtk_widget_set_margin_end(p->info, 14);
    gtk_widget_set_margin_top(p->info, 8);
    gtk_widget_set_margin_bottom(p->info, 8);
    GtkWidget *info_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(info_box, "osd");
    gtk_box_append(GTK_BOX(info_box), p->info);
    if (p->audio) {
        p->quality = gtk_label_new("");
        gtk_widget_add_css_class(p->quality, "dim-label");
        gtk_widget_set_margin_end(p->quality, 14);
        gtk_widget_set_visible(p->quality, FALSE);
        gtk_box_append(GTK_BOX(info_box), p->quality);
    }
    gtk_revealer_set_child(GTK_REVEALER(p->top_rev), info_box);
    gtk_widget_set_can_target(p->top_rev, FALSE);
    if (p->audio) { gtk_widget_set_can_target(p->top_rev, TRUE); gtk_widget_set_valign(p->top_rev, GTK_ALIGN_FILL); gtk_widget_set_valign(p->revealer, GTK_ALIGN_FILL); }

    GtkWidget *content = p->area;
    if (p->audio) {
        // Audio: a track list below a (cover) picture; the bars stay on, the list leaves room for them.
        p->list = gtk_list_box_new();
        gtk_list_box_set_selection_mode(GTK_LIST_BOX(p->list), GTK_SELECTION_SINGLE);
        for (size_t i = 0; i < p->files.size(); ++i) {
            gchar *base = g_path_get_basename(p->files[i].c_str());
            std::string txt = audiocd::track_name(p->files[i]);
            if (txt.empty()) txt = base;
            g_free(base);
            GtkWidget *l = gtk_label_new(txt.c_str());
            gtk_label_set_xalign(GTK_LABEL(l), 0);
            gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
            gtk_widget_set_margin_start(l, 8);
            gtk_widget_set_margin_end(l, 8);
            gtk_widget_set_margin_top(l, 3);
            gtk_widget_set_margin_bottom(l, 3);
            gtk_list_box_append(GTK_LIST_BOX(p->list), l);
        }
        g_signal_connect(p->list, "row-activated", G_CALLBACK(+[](GtkListBox *, GtkListBoxRow *r, gpointer pp) {
            auto *q = static_cast<Player *>(pp);
            int64_t idx = gtk_list_box_row_get_index(r);
            if (q->chap_titles.size() > 1) mpv_set_property(q->h, "chapter", MPV_FORMAT_INT64, &idx);   // a track of the CUE
            else mpv_set_property(q->h, "playlist-pos", MPV_FORMAT_INT64, &idx);
            if (q->list_pop) gtk_popover_popdown(GTK_POPOVER(q->list_pop));
            reveal_list(q, false);
        }), p);
        GtkWidget *sw = gtk_scrolled_window_new();
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), p->list);
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
        p->list_sw = sw;
        // Docked, the list is a popover of the list button; in the window it lies over the cover (place_list).
        p->list_pop = gtk_popover_new();
        gtk_menu_button_set_popover(GTK_MENU_BUTTON(p->list_btn), p->list_pop);
        {   // the player's keys inside the open list too: Ctrl+P again hides it, Ctrl+arrows change the track …
            GtkEventController *lk = gtk_event_controller_key_new();
            gtk_event_controller_set_propagation_phase(lk, GTK_PHASE_CAPTURE);
            g_signal_connect(lk, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey *, guint kv, guint, GdkModifierType st,
                                                               gpointer) -> gboolean {
                return g_key_hook && g_key_hook(kv, st);
            }), nullptr);
            gtk_widget_add_controller(p->list_pop, lk);
        }
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_box_append(GTK_BOX(box), p->top_rev);
        if (has_cover) {   // the cover is drawn by GTK itself, so it does not depend on mpv
            GtkWidget *pic = gtk_picture_new_for_filename(cover_file.c_str());
            gtk_picture_set_can_shrink(GTK_PICTURE(pic), TRUE);
            gtk_picture_set_content_fit(GTK_PICTURE(pic), GTK_CONTENT_FIT_CONTAIN);
            gtk_widget_set_size_request(pic, -1, 300);
            gtk_box_append(GTK_BOX(box), build_page(p, pic));
        }
        else gtk_box_append(GTK_BOX(box), build_page(p, nullptr));
        place_list(p);
        gtk_box_append(GTK_BOX(box), p->area);
        gtk_box_append(GTK_BOX(box), p->revealer);
        content = box;
    }

    if (p->audio && g_dock_host) build_dock_box(p, has_cover ? cover_file : std::string());
    if (p->audio) {                                   // the tray icon follows the newest music player
        p->cover = has_cover ? cover_file : std::string();
        g_cur_audio = p;
        notify_play();
    }

    GtkWidget *overlay = gtk_overlay_new();
    gtk_overlay_set_child(GTK_OVERLAY(overlay), content);
    if (!p->audio) {
        gtk_overlay_add_overlay(GTK_OVERLAY(overlay), p->revealer);
        gtk_overlay_add_overlay(GTK_OVERLAY(overlay), p->top_rev);
    }
    if (host) {
        gtk_widget_set_vexpand(overlay, TRUE);
        gtk_box_append(GTK_BOX(host), overlay);
        GtkEventController *hkeys = gtk_event_controller_key_new();      // the keys work while the picture has the focus
        g_signal_connect(hkeys, "key-pressed", G_CALLBACK(on_key), p);
        gtk_widget_add_controller(p->area, hkeys);
        g_signal_connect(p->win, "destroy", G_CALLBACK(on_destroy), p);
        show_controls(p);
        return;
    }
    gtk_window_set_child(GTK_WINDOW(p->win), overlay);

    GtkEventController *keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(on_key), p);
    gtk_widget_add_controller(p->win, keys);

    g_signal_connect(p->win, "close-request", G_CALLBACK(on_close), p);
    g_signal_connect(p->win, "destroy", G_CALLBACK(on_destroy), p);
    if (p->audio) gtk_window_set_resizable(GTK_WINDOW(p->win), FALSE);
    if (p->audio && g_prefer_docked && g_dock_host) {
        // Starts docked: the area is realized without showing the window (the playback starts on "realize").
        gtk_widget_realize(p->area);
        dock(p);
        update_info(p);
        return;
    }
    gtk_window_present(GTK_WINDOW(p->win));
    if (p->audio) fit_window(p);
    gtk_widget_grab_focus(p->area);
    show_controls(p);
}

void open(GtkWindow *parent, const std::string &path) { open_impl(parent, path, nullptr); }
void play_embedded(GtkWindow *parent, GtkWidget *host, const std::string &url) { open_impl(parent, url, host); }

void set_prefer_docked(bool docked) { g_prefer_docked = docked; }

void set_title_width(int chars) {
    g_title_chars = chars < 10 ? 10 : chars > 120 ? 120 : chars;
    for (Player *p : g_live)
        if (p->dock_title) {
            gtk_label_set_width_chars(GTK_LABEL(p->dock_title), g_title_chars);
            gtk_label_set_max_width_chars(GTK_LABEL(p->dock_title), g_title_chars);
        }
}
void on_dock_change(std::function<void(bool)> hook) { g_dock_hook = std::move(hook); }

NowPlaying now_playing() {
    NowPlaying n;
    Player *p = g_cur_audio;
    if (!p || !g_live.count(p)) return n;
    n.active = true;
    n.paused = p->paused;
    n.cover = p->cover;
    n.title = p->title;
    if (p->chap_titles.size() > 1 && p->chapter >= 0 && p->chapter < (int64_t)p->chap_titles.size()) n.title = p->chap_titles[p->chapter];
    return n;
}

void control(const std::string &what) {
    Player *p = g_cur_audio;
    if (!p || !g_live.count(p)) return;
    if (what == "play_pause") command(p, {"cycle", "pause"});
    else if (what == "next") on_btn_next(nullptr, p);
    else if (what == "prev") on_btn_prev(nullptr, p);
    else if (what == "stop") gtk_window_destroy(GTK_WINDOW(p->win));
    else if (what == "dock") p->docked ? undock(p) : dock(p);   // docked <-> its own window
    else if (what == "list") show_list(p);
}

void on_playing_change(std::function<void()> hook) { g_play_hook = std::move(hook); }
void set_key_hook(std::function<bool(guint, GdkModifierType)> hook) { g_key_hook = std::move(hook); }

void set_hwdec(const std::string &mode) { g_hwdec = mode.empty() ? "auto-safe" : mode; }

void set_dock_host(GtkWidget *box) {
    g_dock_host = box;
    if (box) g_object_add_weak_pointer(G_OBJECT(box), reinterpret_cast<gpointer *>(&g_dock_host));
}

#endif  // HAVE_LIBMPV

}  // namespace mpvview
