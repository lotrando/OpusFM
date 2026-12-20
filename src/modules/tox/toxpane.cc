// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// toxpane – see toxpane.hh. Everything runs in the GTK main thread: toxcore is turned by a g_timeout (as in
// toxchat-gtk), the audio of a call has its own PipeWire threads that never touch Tox.
#include "toxpane.hh"
#include "stripes.hh"
#include "sizefmt.hh"

#ifndef HAVE_TOX

namespace toxpane {
bool available() { return false; }
void setup(std::function<void(FilePanel *, const std::string &)>, std::function<void()>) {}
GtkWidget *call_bar() { return nullptr; }
void set_call_bar_shown(bool) {}
void set_received(const std::string &, bool) {}
void set_profile_opener(std::function<void()>) {}
bool profile(std::string *, std::string *, int *) { return false; }
std::string set_profile(const std::string &, const std::string &, int) { return "This OpusFM was built without Tox."; }
std::string set_avatar(const std::string &) { return "This OpusFM was built without Tox."; }
GtkWidget *create(FilePanel *, const std::string &) { return nullptr; }
void send_files(FilePanel *, const std::vector<std::string> &, GtkWindow *) {}
}  // namespace toxpane

#else

#include "dlgframe.hh"
#include "fileops.hh"
#include "voice.hh"
#include "emojibtn.hh"
#include "debuglog.hh"
#include "filepanel.hh"
#include "lib/audio.hpp"
#include "lib/core.hpp"
#include "lib/history.hpp"
#include "lib/linkfetch.hpp"
#include "lib/store.hpp"
#include "imageview.hh"

#include <algorithm>
#include <ctime>
#include <unistd.h>
#include <glib/gstdio.h>
#include <qrencode.h>
#include <map>
#include <memory>
#include <set>

namespace toxpane {

namespace {
std::function<void()> g_profile_opener;                // set_profile_opener: a click on the own avatar / name

struct View {
    FilePanel *panel = nullptr;
    std::string pk;                         // "" = the contacts
    GtkWidget *root = nullptr;
    // contacts (laid out like a lister: head, sort bar, rows, status line)
    GtkWidget *list = nullptr, *self_line = nullptr, *reqs = nullptr;
    GtkWidget *head = nullptr, *body = nullptr, *status = nullptr;
    // conversation: a strip like the lister's column titles (a hint; the state of a call with this contact)
    GtkWidget *strip = nullptr, *strip_btns = nullptr;   // strip_btns: the call's buttons on the strip's right end
    GtkColumnViewColumn *strip_col = nullptr;
    // conversation
    GtkWidget *title = nullptr, *sub = nullptr, *call_btn = nullptr, *msgs = nullptr, *scroller = nullptr;
    GtkWidget *typing = nullptr, *entry = nullptr;
    GtkWidget *chat_status = nullptr, *chat_in = nullptr;   // the status line of a conversation, the input row
    int chat_count = 0;                     // messages shown in the conversation
    GtkWidget *av_slot = nullptr;           // the avatar of the contact (conversation) / own avatar (contacts)
    std::map<uint64_t, GtkWidget *> xfer;   // transfer uid → its bubble
    std::map<uint64_t, GtkWidget *> ticks;  // message id → its time line (✓ when delivered)
    guint typing_off = 0;
    bool typing_sent = false;
};

struct Svc {
    std::unique_ptr<tc::Core> core;
    std::unique_ptr<tc::History> hist;
    std::unique_ptr<tc::Aliases> aliases;
    std::unique_ptr<tc::PendingRequests> reqs;
    std::unique_ptr<tc::Settings> settings;     // settings.tsv of the profile (link previews: the same switch as in toxchat-gtk)
    std::unique_ptr<tc::CallAudio> audio;
    std::string dir, error;
    bool asking = false;
    // Tox profiles of other programs offered the first time (no own profile yet); "new" = the user wants a new one
    struct Foreign { std::string proc, client, path; };
    std::vector<Foreign> offer;
    bool want_new = false;
    std::set<View *> views;
    std::map<std::pair<uint32_t, uint32_t>, uint64_t> receipt_to_mid;
    std::map<uint32_t, int> unread;
    std::map<uint32_t, bool> typing;
    guint tick = 0;
    // the call strip
    GtkWidget *bar = nullptr;
    tc::CallState prev = tc::CallState::Idle;
    int64_t call_started_ms = 0;
    bool local_action = false;
    int ringing = -1;                    // the contact whose call rings now (Tox forgets it when the call ends)
    guint pump = 0, clock = 0;
    GtkWidget *clock_label = nullptr;
    std::function<void(FilePanel *, const std::string &)> reveal;
    std::function<void()> raise;
};

Svc &S() {
    static Svc s;
    return s;
}

void rebuild(View *v);
void refresh_contacts();

// ---- small helpers -----------------------------------------------------------------------------

std::string pk_of(uint32_t id) { return S().core->friend_info(id).pk_hex; }

std::string name_of(const tc::Friend &f) {
    std::string a = S().aliases ? S().aliases->get(f.pk_hex) : "";
    return a.empty() ? f.display_name() : a;
}

bool friend_by_pk(const std::string &pk, tc::Friend *out) {
    if (!S().core) return false;
    for (const tc::Friend &f : S().core->friends())
        if (f.pk_hex == pk) { if (out) *out = f; return true; }
    return false;
}

std::string fmt_time(int64_t ts) {
    GDateTime *dt = g_date_time_new_from_unix_local(ts);
    if (!dt) return "";
    GDateTime *now = g_date_time_new_now_local();
    bool today = g_date_time_get_year(dt) == g_date_time_get_year(now) &&
                 g_date_time_get_day_of_year(dt) == g_date_time_get_day_of_year(now);
    gchar *s = g_date_time_format(dt, today ? "%H:%M" : "%d.%m. %H:%M");
    std::string r = s ? s : "";
    g_free(s);
    g_date_time_unref(now);
    g_date_time_unref(dt);
    return r;
}

std::string fmt_size(uint64_t b) {
    gchar *s = ::fmt_size(b);   // the common one (sizefmt.hh)
    std::string r = s;
    g_free(s);
    return r;
}

GtkWidget *label(const std::string &text, const char *css = nullptr, float x = 0.0f) {
    GtkWidget *l = gtk_label_new(text.c_str());
    gtk_label_set_xalign(GTK_LABEL(l), x);
    if (css) gtk_widget_add_css_class(l, css);
    return l;
}

GtkWindow *window_of(GtkWidget *w) {
    GtkRoot *r = w ? gtk_widget_get_root(w) : nullptr;
    return r && GTK_IS_WINDOW(r) ? GTK_WINDOW(r) : nullptr;
}

bool app_active() {
    GApplication *app = g_application_get_default();
    if (!app || !GTK_IS_APPLICATION(app)) return false;
    GtkWindow *w = gtk_application_get_active_window(GTK_APPLICATION(app));
    return w && gtk_widget_get_visible(GTK_WIDGET(w)) && gtk_window_is_active(w);
}

void notify(const std::string &id, const std::string &title, const std::string &body, bool urgent = false) {
    GApplication *app = g_application_get_default();
    if (!app) return;
    GNotification *n = g_notification_new(title.c_str());
    g_notification_set_body(n, body.c_str());
    if (urgent) g_notification_set_priority(n, G_NOTIFICATION_PRIORITY_URGENT);
    g_application_send_notification(app, id.c_str(), n);
    g_object_unref(n);
}

// A chat of this contact that the user is looking at right now.
bool watching(uint32_t id) {
    if (!app_active()) return false;
    std::string pk = pk_of(id);
    for (View *v : S().views)
        if (v->pk == pk && gtk_widget_get_mapped(v->root)) return true;
    return false;
}

void ensure_css() {
    static bool done = false;
    if (done) return;
    done = true;
    GtkCssProvider *cp = gtk_css_provider_new();
    gtk_css_provider_load_from_string(cp,
        ".tox-pane { padding: 0; }"
        ".tox-head { padding: 6px 10px; border-bottom: 1px solid alpha(currentColor, 0.15); }"
        ".tox-head button image { -gtk-icon-size: 18px; }"         /* all icons of the header equally big and clear */
        ".tox-head button.flat { opacity: 0.9; }"
        ".tox-title { font-weight: 700; font-size: 115%; }"
        ".tox-dim { opacity: 0.65; }"
        ".tox-bubble { padding: 6px 10px; border-radius: 10px; margin: 3px 10px; }"
        ".tox-in { background: alpha(currentColor, 0.08); }"
        /* .tox-out (your own messages): the palette's colour, main.cc */
        ".tox-meta { font-size: 85%; opacity: 0.6; }"
        ".tox-input { padding: 6px 10px 10px 10px; border-top: 1px solid alpha(currentColor, 0.15); }"
        ".tox-input entry { min-height: 44px; }"
        ".tox-send { min-width: 52px; padding: 0; border-radius: 6px; }"
        /* Tox's own colour (a module, not the file manager): green Send and the green frame of the active panel */
        "button.tox-send, button.tox-send.suggested-action { background: #26a269; color: white; }"
        "button.tox-send:hover { background: #2ec27e; }"
        "button.tox-send:active { background: #1f8a58; }"
        ".pane.active.tox-module { border-color: #33d17a; }"
        /* the strip of a conversation during a call with this contact: green (ringing: amber) */
        ".tox-strip.calling > header > button { background: alpha(#26a269, 0.45); }"
        ".tox-strip.ringing > header > button { background: alpha(#e5a50a, 0.40); }"
        ".tox-strip-btn { min-height: 0; padding: 2px 10px; }"
        ".tox-input entry.with-mic { padding-right: 46px; }"
        ".tox-input entry.with-emoji { padding-right: 46px; }"
        ".tox-input entry.with-mic-emoji { padding-right: 86px; }"
        /* the emoji chooser: smaller emoji than GTK's (x-large), more of them in sight */

        ".tox-input .voice-mic.tox-mic { min-width: 36px; min-height: 34px; border-radius: 6px; opacity: 0.75; }"
        ".tox-input .voice-mic.tox-mic:hover { opacity: 1; background: alpha(currentColor, 0.1); }"
        ".tox-input .voice-mic.tox-mic.recording { opacity: 1; }"
        ".tox-dot-on { color: #57e389; } .tox-dot-away { color: #f6d32d; } .tox-dot-off { color: alpha(currentColor, 0.35); }"
        ".tox-badge { background: #e01b24; color: white; border-radius: 9px; padding: 0 6px; font-weight: 700; }"
        ".tox-call { padding: 4px 10px; background: alpha(#26a269, 0.30); }"
        ".tox-call.ringing { background: alpha(#e5a50a, 0.35); }"
        ".tox-row { padding: 6px 10px; }"
        ".tox-presence { min-width: 10px; min-height: 10px; border-radius: 9999px; border: 2px solid @theme_bg_color; }"
        ".tox-presence.on { background: #22C55E; } .tox-presence.away { background: #F59E0B; }"
        ".tox-presence.busy { background: #EF4444; } .tox-presence.off { background: alpha(currentColor, 0.35); }"
        ".tox-initial { border-radius: 9999px; color: #FFFFFF; }"
        ".tox-av0 { background: #0D9488; } .tox-av1 { background: #6366F1; } .tox-av2 { background: #EC4899; } .tox-av3 { background: #D97706; }"
        ".tox-av4 { background: #059669; } .tox-av5 { background: #3B82F6; } .tox-av6 { background: #8B5CF6; } .tox-av7 { background: #DC2626; }"
        ".tox-qr { border-radius: 6px; }"
        ".tox-image { border-radius: 8px; }"
        ".tox-link-card { background: alpha(#000000, 0.22); border-radius: 8px; margin-top: 6px; }"
        ".tox-link-body { padding: 8px 10px; }"
        /* the contacts like a lister: the head as high as the path line, one line per contact */
        ".tox-lhead { padding: 0 10px; border-bottom: none; }"
        ".tox-lhead .tox-lname { font-weight: 700; }"
        "list.tox-list > row { padding: 0; min-height: 0; }"
        ".tox-lrow { padding-left: 0; padding-right: 0; }"
        ".tox-initial.square { border-radius: 5px; }"
        ".tox-presence.small { min-width: 6px; min-height: 6px; border-width: 1px; }"
        ".tox-state-on { color: #57e389; } .tox-state-away { color: #f6d32d; } .tox-state-busy { color: #f66151; }"
        ".tox-state-off { opacity: 0.55; }");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(cp);
    // the icons (Tabler, as symbolic SVG: they take the colour of the text) are installed with the README
    GtkIconTheme *th = gtk_icon_theme_get_for_display(gdk_display_get_default());
#ifdef OPUSFM_DOCDIR
    gtk_icon_theme_add_search_path(th, OPUSFM_DOCDIR "/icons");
#endif
    gtk_icon_theme_add_search_path(th, "/usr/share/opusfm/icons");
}

// Our own icons (Tabler, opusfm-<name>-symbolic, installed with OpusFM): the same in every theme and in every
// tab (Tox, Git / GitHub, Torrents, Apps).
std::string theme_icon(const char *name) { return std::string("opusfm-") + name + "-symbolic"; }

// A flat button with an icon and a tooltip; `text` = also a word next to the icon.
GtkWidget *icon_button(const char *icon, const char *tip, const char *text = nullptr) {
    GtkWidget *b = gtk_button_new();
    std::string name = theme_icon(icon);
    if (text) {
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        GtkWidget *img = gtk_image_new_from_icon_name(name.c_str());
        gtk_box_append(GTK_BOX(row), img);
        gtk_box_append(GTK_BOX(row), gtk_label_new(text));
        gtk_button_set_child(GTK_BUTTON(b), row);
    } else {
        gtk_button_set_icon_name(GTK_BUTTON(b), name.c_str());
    }
    gtk_widget_set_tooltip_text(b, tip);
    gtk_widget_set_valign(b, GTK_ALIGN_CENTER);
    return b;
}

GtkWidget *icon(const char *name, int px = 16) {
    GtkWidget *img = gtk_image_new_from_icon_name(theme_icon(name).c_str());
    gtk_image_set_pixel_size(GTK_IMAGE(img), px);
    return img;
}

// ---- avatars (as in toxchat-gtk): the picture of the contact in a circle, else its initial in a colour ----

// A square cut of the picture at twice the size (sharp on HiDPI) as a cairo surface, cached by path, time and size.
cairo_surface_t *avatar_surface(const std::string &path, int size) {
    static std::map<std::string, cairo_surface_t *> cache;
    GStatBuf st;
    if (g_stat(path.c_str(), &st) != 0) return nullptr;
    const std::string key = path + "|" + std::to_string(static_cast<long long>(st.st_mtime)) + "|" + std::to_string(size);
    auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    if (cache.size() > 64) {
        for (auto &kv : cache) if (kv.second) cairo_surface_destroy(kv.second);
        cache.clear();
    }
    cairo_surface_t *out = nullptr;
    GdkPixbuf *pix = gdk_pixbuf_new_from_file(path.c_str(), nullptr);
    if (pix) {
        const int w = gdk_pixbuf_get_width(pix), h = gdk_pixbuf_get_height(pix), side = std::min(w, h);
        GdkPixbuf *sq = gdk_pixbuf_new_subpixbuf(pix, (w - side) / 2, (h - side) / 2, side, side);
        GdkPixbuf *scaled = gdk_pixbuf_scale_simple(sq, size * 2, size * 2, GDK_INTERP_BILINEAR);
        if (scaled) {
            const int sw = gdk_pixbuf_get_width(scaled), sh = gdk_pixbuf_get_height(scaled);
            const int nch = gdk_pixbuf_get_n_channels(scaled), srs = gdk_pixbuf_get_rowstride(scaled);
            const guchar *src = gdk_pixbuf_read_pixels(scaled);
            out = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, sw, sh);
            if (cairo_surface_status(out) == CAIRO_STATUS_SUCCESS) {
                cairo_surface_flush(out);
                guchar *dst = cairo_image_surface_get_data(out);
                const int drs = cairo_image_surface_get_stride(out);
                for (int y = 0; y < sh; y++) {
                    const guchar *sp = src + static_cast<ptrdiff_t>(y) * srs;
                    auto *dp = reinterpret_cast<uint32_t *>(dst + static_cast<ptrdiff_t>(y) * drs);
                    for (int x = 0; x < sw; x++, sp += nch) {
                        const uint32_t a = nch == 4 ? sp[3] : 255;
                        const uint32_t r = sp[0] * a / 255, gg = sp[1] * a / 255, bb = sp[2] * a / 255;
                        dp[x] = (a << 24) | (r << 16) | (gg << 8) | bb;
                    }
                }
                cairo_surface_mark_dirty(out);
            } else {
                cairo_surface_destroy(out);
                out = nullptr;
            }
            g_object_unref(scaled);
        }
        g_object_unref(sq);
        g_object_unref(pix);
    }
    cache[key] = out;
    return out;
}

void draw_avatar(GtkDrawingArea *area, cairo_t *cr, int w, int h, gpointer data) {
    auto *sf = static_cast<cairo_surface_t *>(data);
    if (g_object_get_data(G_OBJECT(area), "square")) {       // a rounded square (the own avatar in the contacts' head)
        double r = 5;
        cairo_new_sub_path(cr);
        cairo_arc(cr, w - r, r, r, -G_PI / 2, 0);
        cairo_arc(cr, w - r, h - r, r, 0, G_PI / 2);
        cairo_arc(cr, r, h - r, r, G_PI / 2, G_PI);
        cairo_arc(cr, r, r, r, G_PI, 3 * G_PI / 2);
        cairo_close_path(cr);
    } else {
        cairo_arc(cr, w / 2.0, h / 2.0, std::min(w, h) / 2.0, 0, 2 * G_PI);
    }
    cairo_clip(cr);
    cairo_scale(cr, static_cast<double>(w) / cairo_image_surface_get_width(sf), static_cast<double>(h) / cairo_image_surface_get_height(sf));
    cairo_set_source_surface(cr, sf, 0, 0);
    cairo_paint(cr);
}

// pk "" + is_self = the own avatar. `dot`: the presence dot in the corner.
GtkWidget *make_avatar(const std::string &pk, const std::string &name, int size, bool dot, bool online = false,
                       tc::Presence presence = tc::Presence::Online, bool is_self = false, bool square = false) {
    GtkWidget *overlay = gtk_overlay_new();
    gtk_widget_set_size_request(overlay, size, size);
    gtk_widget_set_halign(overlay, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(overlay, GTK_ALIGN_CENTER);
    std::string path;
    if (S().core) path = is_self ? S().core->self_avatar_path() : S().core->avatar_path(pk);
    cairo_surface_t *surf = path.empty() ? nullptr : avatar_surface(path, size);
    GtkWidget *base;
    if (surf) {
        base = gtk_drawing_area_new();
        gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(base), size);
        gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(base), size);
        if (square) g_object_set_data(G_OBJECT(base), "square", GINT_TO_POINTER(1));
        gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(base), draw_avatar, cairo_surface_reference(surf),
                                       [](gpointer p) { cairo_surface_destroy(static_cast<cairo_surface_t *>(p)); });
    } else {                                               // the initial; the colour by the key (the same every run)
        const std::string &seed = pk.empty() ? name : pk;
        guint h = 5381;
        for (unsigned char c : seed) h = h * 33 + c;
        std::string initial = "?";
        if (!name.empty()) {
            gchar *up = g_utf8_strup(name.c_str(), g_utf8_next_char(name.c_str()) - name.c_str());
            if (up) initial = up;
            g_free(up);
        }
        base = gtk_label_new(initial.c_str());
        gtk_widget_add_css_class(base, "tox-initial");
        if (square) gtk_widget_add_css_class(base, "square");
        gtk_widget_add_css_class(base, ("tox-av" + std::to_string(h % 8)).c_str());
        PangoAttrList *attrs = pango_attr_list_new();
        pango_attr_list_insert(attrs, pango_attr_size_new(static_cast<int>(size * 0.42 * PANGO_SCALE)));
        pango_attr_list_insert(attrs, pango_attr_weight_new(PANGO_WEIGHT_BOLD));
        gtk_label_set_attributes(GTK_LABEL(base), attrs);
        pango_attr_list_unref(attrs);
    }
    gtk_widget_set_size_request(base, size, size);
    gtk_overlay_set_child(GTK_OVERLAY(overlay), base);
    if (dot) {
        GtkWidget *d = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        gtk_widget_add_css_class(d, "tox-presence");
        gtk_widget_add_css_class(d, !online ? "off" : presence == tc::Presence::Away ? "away"
                                                   : presence == tc::Presence::Busy ? "busy" : "on");
        const int ds = size < 26 ? 7 : 12;                 // a tiny dot on a small (lister) avatar
        if (size < 26) gtk_widget_add_css_class(d, "small");
        gtk_widget_set_size_request(d, ds, ds);
        gtk_widget_set_halign(d, GTK_ALIGN_END);
        gtk_widget_set_valign(d, GTK_ALIGN_END);
        gtk_overlay_add_overlay(GTK_OVERLAY(overlay), d);
    }
    return overlay;
}

void set_slot(GtkWidget *slot, GtkWidget *child) {
    if (!slot) return;
    while (GtkWidget *c = gtk_widget_get_first_child(slot)) gtk_box_remove(GTK_BOX(slot), c);
    gtk_box_append(GTK_BOX(slot), child);
}

// ---- the QR code of the own Tox ID (to be scanned by the phone) ----

struct QrData {
    std::vector<bool> modules;
    int n = 0;
};

void draw_qr(GtkDrawingArea *, cairo_t *cr, int w, int h, gpointer data) {
    auto *d = static_cast<QrData *>(data);
    cairo_set_source_rgb(cr, 1, 1, 1);           // white with a quiet zone: the readers need the contrast
    cairo_paint(cr);
    const int quiet = 2;
    const double cell = static_cast<double>(std::min(w, h)) / (d->n + 2 * quiet);
    cairo_set_source_rgb(cr, 0, 0, 0);
    for (int y = 0; y < d->n; y++)
        for (int x = 0; x < d->n; x++)
            if (d->modules[static_cast<size_t>(y) * d->n + x])
                cairo_rectangle(cr, (x + quiet) * cell, (y + quiet) * cell, cell + 0.5, cell + 0.5);
    cairo_fill(cr);
}

void show_qr(GtkWindow *parent) {
    if (!S().core) return;
    const std::string text = "tox:" + S().core->address_hex();
    GtkWidget *win = gtk_window_new();
    dlgframe::header(GTK_WINDOW(win), "My Tox ID");
    if (parent) gtk_window_set_transient_for(GTK_WINDOW(win), parent);
    gtk_window_set_modal(GTK_WINDOW(win), TRUE);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    for (auto set : {gtk_widget_set_margin_top, gtk_widget_set_margin_start, gtk_widget_set_margin_end}) set(box, 16);
    gtk_widget_set_margin_bottom(box, 6);
    gtk_box_append(GTK_BOX(box), label("Scan it with the Tox app of the phone to add yourself.", "tox-dim", 0.5f));
    QRcode *q = QRcode_encodeString(text.c_str(), 0, QR_ECLEVEL_M, QR_MODE_8, 1);
    if (q) {
        auto *d = new QrData;
        d->n = q->width;
        d->modules.resize(static_cast<size_t>(q->width) * q->width);
        for (int i = 0; i < q->width * q->width; i++) d->modules[static_cast<size_t>(i)] = q->data[i] & 1;
        QRcode_free(q);
        GtkWidget *area = gtk_drawing_area_new();
        gtk_widget_set_size_request(area, 320, 320);
        gtk_widget_set_halign(area, GTK_ALIGN_CENTER);
        gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(area), 320);
        gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(area), 320);
        gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(area), draw_qr, d, [](gpointer p) { delete static_cast<QrData *>(p); });
        gtk_widget_add_css_class(area, "tox-qr");
        gtk_widget_set_overflow(area, GTK_OVERFLOW_HIDDEN);
        gtk_box_append(GTK_BOX(box), area);
    } else {
        gtk_box_append(GTK_BOX(box), label("The QR code could not be made.", "tox-dim", 0.5f));
    }
    GtkWidget *id = label(S().core->address_hex(), "tox-dim", 0.5f);
    gtk_label_set_selectable(GTK_LABEL(id), TRUE);
    gtk_label_set_wrap(GTK_LABEL(id), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(id), PANGO_WRAP_CHAR);
    gtk_label_set_max_width_chars(GTK_LABEL(id), 40);
    gtk_widget_add_css_class(id, "monospace");
    gtk_box_append(GTK_BOX(box), id);
    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_append(GTK_BOX(outer), box);
    GtkWidget *row = dlgframe::button_row();
    GtkWidget *close = gtk_button_new_with_label("Close");
    g_signal_connect_swapped(close, "clicked", G_CALLBACK(gtk_window_destroy), win);
    gtk_box_append(GTK_BOX(row), close);
    gtk_box_append(GTK_BOX(outer), row);
    gtk_window_set_child(GTK_WINDOW(win), outer);
    gtk_window_present(GTK_WINDOW(win));
}

// ---- starting Tox ---------------------------------------------------------------------------------

bool name_has_owner(const char *name) {
    GDBusConnection *c = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
    if (!c) return false;
    GVariant *r = g_dbus_connection_call_sync(c, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
                                              "NameHasOwner", g_variant_new("(s)", name), G_VARIANT_TYPE("(b)"),
                                              G_DBUS_CALL_FLAGS_NONE, 2000, nullptr, nullptr);
    gboolean has = FALSE;
    if (r) { g_variant_get(r, "(b)", &has); g_variant_unref(r); }
    g_object_unref(c);
    return has;
}

gboolean tick_cb(gpointer) {
    Svc &s = S();
    if (!s.core) { s.tick = 0; return G_SOURCE_REMOVE; }
    s.core->iterate();
    s.core->save_if_dirty();
    s.tick = g_timeout_add(std::max<uint32_t>(5, s.core->interval_ms()), tick_cb, nullptr);
    return G_SOURCE_REMOVE;          // the next turn is planned with the current interval of toxcore
}

void on_message(uint32_t id, const std::string &raw);
void on_receipt(uint32_t id, uint32_t receipt);
void on_transfer(const tc::Transfer &t);
void on_typing(uint32_t id, bool typing);
void on_call_changed();
void refresh_headers(uint32_t id);

// Where the received files go (Settings → Services → Tox)
std::string g_recv_dir;                            // "" = the Tox profile's attachments
bool g_recv_per_contact = false;

std::string received_dir_for(const std::string &pk) {
    Svc &s = S();
    if (!s.core || (g_recv_dir.empty() && !g_recv_per_contact)) return "";   // the old way: attachments/<number>
    std::string base = g_recv_dir.empty() ? s.core->attachments_dir() : g_recv_dir;
    if (base.rfind("~/", 0) == 0) base = std::string(g_get_home_dir()) + base.substr(1);
    if (!g_recv_per_contact) return base;
    tc::Friend f;
    std::string name = friend_by_pk(pk, &f) ? name_of(f) : pk.substr(0, 12);
    for (char &c : name)                                    // a folder name: no slashes, no control characters
        if (c == '/' || c == '\\' || static_cast<unsigned char>(c) < 0x20) c = '_';
    if (name.empty() || name[0] == '.') name = "_" + name;
    return base + "/" + name;
}

void wire() {
    S().core->received_dir = received_dir_for;
    tc::Callbacks &cb = S().core->cb;
    cb.self_connection = [](bool) { refresh_contacts(); };
    cb.friend_changed = [](uint32_t id) { refresh_contacts(); refresh_headers(id); };
    cb.message = on_message;
    cb.read_receipt = on_receipt;
    cb.typing = on_typing;
    cb.transfer = on_transfer;
    cb.avatar_changed = [](uint32_t id) { refresh_contacts(); refresh_headers(id); };
    cb.request = [](const std::string &pk, const std::string &msg) {
        if (friend_by_pk(pk, nullptr)) return;
        if (S().reqs->add(pk, msg)) {
            refresh_contacts();
            notify("tox-req-" + pk.substr(0, 8), "Tox: friend request", msg.empty() ? pk.substr(0, 16) + "…" : msg);
        }
    };
    cb.call_changed = on_call_changed;
    cb.call_audio = [](const int16_t *pcm, size_t n) { if (S().audio) S().audio->play(pcm, n); };
}

void shutdown_cb(GApplication *, gpointer) {
    Svc &s = S();
    if (!s.core) return;
    if (s.core->call_state() != tc::CallState::Idle) s.core->call_hangup();
    if (s.audio) { s.audio->stop_ring(); s.audio->stop(); }
    s.core->save();
}

bool open_profile(const std::string &pass, GtkWindow *parent);

// The profile has a password (toxencryptsave): ask for it.
void ask_password(GtkWindow *parent, bool wrong) {
    Svc &s = S();
    s.asking = true;
    GtkWidget *win = gtk_window_new();
    dlgframe::header(GTK_WINDOW(win), "Tox profile");
    if (parent) gtk_window_set_transient_for(GTK_WINDOW(win), parent);
    gtk_window_set_modal(GTK_WINDOW(win), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(win), 420, -1);
    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    for (auto set : {gtk_widget_set_margin_top, gtk_widget_set_margin_start, gtk_widget_set_margin_end}) set(box, 14);
    gtk_widget_set_margin_bottom(box, 6);
    gtk_box_append(GTK_BOX(box), label(wrong ? "Wrong password. Password of the Tox profile:" : "Password of the Tox profile:"));
    GtkWidget *pw = gtk_password_entry_new();
    gtk_password_entry_set_show_peek_icon(GTK_PASSWORD_ENTRY(pw), TRUE);
    gtk_box_append(GTK_BOX(box), pw);
    gtk_box_append(GTK_BOX(outer), box);
    GtkWidget *row = dlgframe::button_row();
    GtkWidget *cancel = gtk_button_new_with_label("Cancel");
    GtkWidget *ok = gtk_button_new_with_label("Unlock");
    gtk_widget_add_css_class(ok, "suggested-action");
    gtk_box_append(GTK_BOX(row), cancel);
    gtk_box_append(GTK_BOX(row), ok);
    gtk_box_append(GTK_BOX(outer), row);
    gtk_window_set_child(GTK_WINDOW(win), outer);
    gtk_window_set_default_widget(GTK_WINDOW(win), ok);
    g_object_set_data(G_OBJECT(win), "pw", pw);
    g_signal_connect(pw, "activate", G_CALLBACK(+[](GtkPasswordEntry *, gpointer b) {
        gtk_widget_activate(GTK_WIDGET(b));
    }), ok);
    g_signal_connect(win, "destroy", G_CALLBACK(+[](GtkWidget *, gpointer) { S().asking = false; }), nullptr);
    g_signal_connect_swapped(cancel, "clicked", G_CALLBACK(gtk_window_destroy), win);
    g_signal_connect(ok, "clicked", G_CALLBACK(+[](GtkButton *, gpointer w) {
        GtkWidget *e = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(w), "pw"));
        std::string pass = gtk_editable_get_text(GTK_EDITABLE(e));
        GtkWindow *par = gtk_window_get_transient_for(GTK_WINDOW(w));
        gtk_window_destroy(GTK_WINDOW(w));
        S().asking = false;
        if (open_profile(pass, par))
            for (View *v : std::set<View *>(S().views)) rebuild(v);
    }), win);
    gtk_window_present(GTK_WINDOW(win));
    gtk_widget_grab_focus(pw);
}

bool open_profile(const std::string &pass, GtkWindow *parent) {
    Svc &s = S();
    tc::Options o;
    o.profile_path = s.dir + "/profile.tox";
    o.passphrase = pass;
    auto core = std::make_unique<tc::Core>(o);
    if (!core->ok()) {
        if (core->error_kind() == tc::ErrorKind::NeedPassphrase || core->error_kind() == tc::ErrorKind::WrongPassphrase) {
            ask_password(parent, core->error_kind() == tc::ErrorKind::WrongPassphrase);
            s.error = "The Tox profile is locked with a password.";
            return false;
        }
        s.error = "Tox could not be started: " + core->error();
        return false;
    }
    s.error.clear();
    s.core = std::move(core);
    s.hist = std::make_unique<tc::History>(s.dir + "/history");
    s.aliases = std::make_unique<tc::Aliases>(s.dir);
    s.reqs = std::make_unique<tc::PendingRequests>(s.dir);
    s.settings = std::make_unique<tc::Settings>(s.dir);
    s.audio = std::make_unique<tc::CallAudio>();
    if (s.core->name().empty()) {
        const char *real = g_get_real_name();
        s.core->set_name(real && *real && std::string(real) != "Unknown" ? real : g_get_user_name());
    }
    wire();
    s.core->bootstrap_default();
    s.tick = g_timeout_add(20, tick_cb, nullptr);
    g_timeout_add_seconds(20, [](gpointer) -> gboolean {            // reconnect when the network was gone
        if (S().core && !S().core->connected()) S().core->bootstrap_default();
        return G_SOURCE_CONTINUE;
    }, nullptr);
    g_timeout_add_seconds(60, [](gpointer) -> gboolean {
        if (S().core) S().core->save();
        return G_SOURCE_CONTINUE;
    }, nullptr);
    if (GApplication *app = g_application_get_default())
        g_signal_connect(app, "shutdown", G_CALLBACK(shutdown_cb), nullptr);
    return true;
}

// A process of this name (its comm, as ps shows it) runs, other than OpusFM itself.
bool process_running(const std::string &comm) {
    GDir *d = g_dir_open("/proc", 0, nullptr);
    if (!d) return false;
    std::string me = std::to_string(getpid());
    bool found = false;
    while (const char *n = g_dir_read_name(d)) {
        if (!g_ascii_isdigit(n[0]) || me == n) continue;
        gchar *c = nullptr;
        if (g_file_get_contents((std::string("/proc/") + n + "/comm").c_str(), &c, nullptr, nullptr)) {
            g_strchomp(c);
            found = comm == c;
        }
        g_free(c);
        if (found) break;
    }
    g_dir_close(d);
    return found;
}

// The Tox profiles of other Tox programs: qTox (~/.config/tox/<name>.tox, also its Flatpak), uTox (tox_save.tox),
// toxic (toxic_profile.tox).
std::vector<Svc::Foreign> foreign_profiles() {
    std::vector<Svc::Foreign> out;
    auto scan = [&out](const std::string &dir, bool flatpak) {
        GDir *d = g_dir_open(dir.c_str(), 0, nullptr);
        if (!d) return;
        std::vector<std::string> names;
        while (const char *n = g_dir_read_name(d))
            if (g_str_has_suffix(n, ".tox")) names.push_back(n);
        g_dir_close(d);
        std::sort(names.begin(), names.end());
        for (const std::string &n : names) {
            std::string path = dir + "/" + n;
            if (!g_file_test(path.c_str(), G_FILE_TEST_IS_REGULAR)) continue;
            if (n == "toxic_profile.tox") out.push_back({"toxic", "toxic", path});
            else if (n == "tox_save.tox") out.push_back({"utox", "uTox", path});
            else out.push_back({"qtox", std::string("qTox") + (flatpak ? " (Flatpak)" : "") + ": " + n.substr(0, n.size() - 4), path});
        }
    };
    scan(std::string(g_get_user_config_dir()) + "/tox", false);
    scan(std::string(g_get_home_dir()) + "/.var/app/io.github.qtox.qTox/config/tox", true);
    return out;
}

bool start(GtkWindow *parent) {
    Svc &s = S();
    if (s.core) return true;
    if (s.asking) return false;
    // The profile: $TOXCHAT_DIR; else that of toxchat-gtk when there is one (the same Tox ID in both programs);
    // else OpusFM's own folder (a new profile is made there the first time).
    bool shared = false;
    if (s.dir.empty()) {
        const char *d = g_getenv("TOXCHAT_DIR");
        std::string tc = std::string(g_get_user_data_dir()) + "/toxchat-gtk";
        if (d && *d) s.dir = d;
        else if (g_file_test((tc + "/profile.tox").c_str(), G_FILE_TEST_EXISTS)) { s.dir = tc; shared = true; }
        else s.dir = std::string(g_get_user_data_dir()) + "/opusfm/tox";
    } else {
        shared = s.dir.size() >= 12 && s.dir.compare(s.dir.size() - 12, 12, "/toxchat-gtk") == 0;
    }
    // No own profile yet: the profiles of other Tox programs are offered first (the view shows the choice).
    s.offer.clear();
    bool have = g_file_test((s.dir + "/profile.tox").c_str(), G_FILE_TEST_EXISTS);
    if (!have && !shared && !s.want_new && !g_getenv("TOXCHAT_DIR")) {
        s.offer = foreign_profiles();
        if (!s.offer.empty()) { s.error.clear(); return false; }
    }
    // The program the profile came from (or is shared with) must not run with it: one Tox ID online twice makes
    // both lose their connections and messages.
    std::string proc, client;
    if (shared) { proc = "toxchat-gtk"; client = "Tox Chat (toxchat-gtk)"; }
    else {
        gchar *t = nullptr;
        if (g_file_get_contents((s.dir + "/imported_from").c_str(), &t, nullptr, nullptr)) {
            gchar **f = g_strsplit(g_strchomp(t), "\t", 2);
            if (f[0] && f[1]) { proc = f[0]; client = f[1]; }
            g_strfreev(f);
        }
        g_free(t);
    }
    if (!proc.empty() && (process_running(proc) || (shared && name_has_owner("cz.privatni.ToxChat")))) {
        s.error = client + " is running and uses the same Tox profile (the same Tox ID). One profile must not run in "
                  "two programs at once: quit " + client + ", then try again here.";
        return false;
    }
    return open_profile("", parent);
}

// ---- the conversation -------------------------------------------------------------------------------


// Whoever is at the end of the conversation stays there, whatever changes later: a bubble that gets its real height
// a moment after it was added, a link preview or a picture that arrives, the "typing…" line, a taller window …
// (a time limit after opening or sending was not enough: the last bubble ended behind the input panel). Scrolled
// up to read older messages: left alone until scrolled to the end again.
// To the end, after the layout in progress: set inside it (the "changed" of a new size) the scrollbar went to the
// end but the content stayed where it was (the log showed value = end while an old message was on the screen). The
// viewport is told to place its content again.
void pin_to_end(GtkAdjustment *adj) {
    if (g_object_get_data(G_OBJECT(adj), "opusfm-pin")) return;   // one is on the way
    g_object_set_data(G_OBJECT(adj), "opusfm-pin", GINT_TO_POINTER(1));
    g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, [](gpointer p) -> gboolean {
        auto *adj = GTK_ADJUSTMENT(p);
        g_object_set_data(G_OBJECT(adj), "opusfm-pin", nullptr);
        if (g_object_get_data(G_OBJECT(adj), "opusfm-at-end")) {
            double end = gtk_adjustment_get_upper(adj) - gtk_adjustment_get_page_size(adj);
            g_object_set_data(G_OBJECT(adj), "opusfm-moving", GINT_TO_POINTER(1));
            gtk_adjustment_set_value(adj, end);
            g_object_set_data(G_OBJECT(adj), "opusfm-moving", nullptr);
            if (auto *vp = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(adj), "opusfm-viewport")))
                gtk_widget_queue_allocate(vp);
        }
        return G_SOURCE_REMOVE;
    }, g_object_ref(adj), g_object_unref);
}

void keep_at_end(GtkWidget *scroller) {
    GtkAdjustment *a = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroller));
    g_object_set_data(G_OBJECT(a), "opusfm-at-end", GINT_TO_POINTER(1));
    g_object_set_data(G_OBJECT(a), "opusfm-viewport", gtk_scrolled_window_get_child(GTK_SCROLLED_WINDOW(scroller)));
    // Only the user leaves the end: the wheel / touchpad, the scrollbar, the keys. Every other move up is GTK's own
    // (a conversation built again after Contacts → back starts at its top): put back to the end.
    auto user_now = +[](gpointer adj) {
        g_object_set_data(G_OBJECT(adj), "opusfm-user", GSIZE_TO_POINTER(static_cast<gsize>(g_get_monotonic_time() / 1000)));
    };
    GtkEventController *wheel = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
    gtk_event_controller_set_propagation_phase(wheel, GTK_PHASE_CAPTURE);
    g_signal_connect_swapped(wheel, "scroll-begin", G_CALLBACK(user_now), a);
    g_signal_connect(wheel, "scroll", G_CALLBACK(+[](GtkEventControllerScroll *, double, double, gpointer adj) -> gboolean {
        g_object_set_data(G_OBJECT(adj), "opusfm-user", GSIZE_TO_POINTER(static_cast<gsize>(g_get_monotonic_time() / 1000)));
        return FALSE;
    }), a);
    gtk_widget_add_controller(scroller, wheel);
    GtkGesture *bar = gtk_gesture_click_new();              // the scrollbar pressed / dragged
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(bar), GTK_PHASE_CAPTURE);
    g_signal_connect(bar, "pressed", G_CALLBACK(+[](GtkGestureClick *, int, double, double, gpointer adj) {
        g_object_set_data(G_OBJECT(adj), "opusfm-user", GSIZE_TO_POINTER(static_cast<gsize>(g_get_monotonic_time() / 1000)));
        g_object_set_data(G_OBJECT(adj), "opusfm-dragging", GINT_TO_POINTER(1));
    }), a);
    g_signal_connect(bar, "released", G_CALLBACK(+[](GtkGestureClick *, int, double, double, gpointer adj) {
        g_object_set_data(G_OBJECT(adj), "opusfm-dragging", nullptr);
    }), a);
    gtk_widget_add_controller(gtk_scrolled_window_get_vscrollbar(GTK_SCROLLED_WINDOW(scroller)), GTK_EVENT_CONTROLLER(bar));
    GtkEventController *keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey *, guint, guint, GdkModifierType,
                                                         gpointer adj) -> gboolean {
        g_object_set_data(G_OBJECT(adj), "opusfm-user", GSIZE_TO_POINTER(static_cast<gsize>(g_get_monotonic_time() / 1000)));
        return FALSE;
    }), a);
    gtk_widget_add_controller(scroller, keys);
    g_signal_connect(a, "value-changed", G_CALLBACK(+[](GtkAdjustment *adj, gpointer) {
        if (g_object_get_data(G_OBJECT(adj), "opusfm-moving")) return;   // our own move to the end
        double end = gtk_adjustment_get_upper(adj) - gtk_adjustment_get_page_size(adj);
        bool at = gtk_adjustment_get_value(adj) >= end - 4;
        gsize last = GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(adj), "opusfm-user"));
        gsize now = static_cast<gsize>(g_get_monotonic_time() / 1000);
        bool user = g_object_get_data(G_OBJECT(adj), "opusfm-dragging") || (last && now - last < 1500);
        if (user) {                                              // the user: where they went is where they want to be
            g_object_set_data(G_OBJECT(adj), "opusfm-at-end", GINT_TO_POINTER(at));
        } else if (!at && g_object_get_data(G_OBJECT(adj), "opusfm-at-end")) {   // GTK moved it: back to the end
            pin_to_end(adj);
        }
    }), nullptr);
    g_signal_connect(a, "changed", G_CALLBACK(+[](GtkAdjustment *adj, gpointer) {   // the size of the content / view
        if (!g_object_get_data(G_OBJECT(adj), "opusfm-at-end")) return;
        pin_to_end(adj);                                   // after this layout, not inside it
    }), nullptr);
}

// The conversation stays at its end while new bubbles get their size (a bubble, a link preview or a picture
// grows the list only after the next layout): every growth within 1.5 s scrolls down again.
void stick_bottom(View *v) {
    if (!v->scroller) return;
    GtkAdjustment *a = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(v->scroller));
    gulong id = GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(a), "opusfm-stick"));
    if (!id) {
        id = g_signal_connect(a, "changed", G_CALLBACK(+[](GtkAdjustment *adj, gpointer) {
            if (g_object_get_data(G_OBJECT(adj), "opusfm-stick-on")) pin_to_end(adj);   // after the layout
        }), nullptr);
        g_object_set_data(G_OBJECT(a), "opusfm-stick", GSIZE_TO_POINTER(id));
    }
    g_object_set_data(G_OBJECT(a), "opusfm-stick-on", GINT_TO_POINTER(1));
    guint old = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(a), "opusfm-stick-timer"));
    if (old) g_source_remove(old);
    guint t = g_timeout_add_full(G_PRIORITY_DEFAULT, 1500, [](gpointer p) -> gboolean {
        auto *adj = G_OBJECT(p);
        g_object_set_data(adj, "opusfm-stick-on", nullptr);
        g_object_set_data(adj, "opusfm-stick-timer", nullptr);
        return G_SOURCE_REMOVE;
    }, g_object_ref(a), g_object_unref);
    g_object_set_data(G_OBJECT(a), "opusfm-stick-timer", GUINT_TO_POINTER(t));
}

// To the end, at every frame until the height of the conversation has stayed the same for a few frames: a new bubble
// gets its real height only in a later layout (otherwise its lower part stays behind the input panel).
void scroll_bottom(View *v) {
    if (!v->scroller) return;
    // sent / opened: to the end, and stay there (keep_at_end)
    g_object_set_data(G_OBJECT(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(v->scroller))), "opusfm-at-end",
                      GINT_TO_POINTER(1));
    stick_bottom(v);
    auto *sw = v->scroller;
    if (g_object_get_data(G_OBJECT(sw), "opusfm-tick")) {               // already running: count again
        g_object_set_data(G_OBJECT(sw), "opusfm-calm", GINT_TO_POINTER(0));
        return;
    }
    g_object_set_data(G_OBJECT(sw), "opusfm-calm", GINT_TO_POINTER(0));
    guint id = gtk_widget_add_tick_callback(sw, [](GtkWidget *w, GdkFrameClock *, gpointer) -> gboolean {
        GtkAdjustment *a = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(w));
        double end = gtk_adjustment_get_upper(a) - gtk_adjustment_get_page_size(a);
        double last = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "opusfm-last-upper"));
        int calm = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "opusfm-calm"));
        calm = static_cast<int>(gtk_adjustment_get_upper(a)) == static_cast<int>(last) ? calm + 1 : 0;
        g_object_set_data(G_OBJECT(w), "opusfm-last-upper", GINT_TO_POINTER(static_cast<int>(gtk_adjustment_get_upper(a))));
        g_object_set_data(G_OBJECT(w), "opusfm-calm", GINT_TO_POINTER(calm));
        if (gtk_adjustment_get_value(a) < end) gtk_adjustment_set_value(a, end);
        if (calm < 6) return G_SOURCE_CONTINUE;                         // 6 frames without growing: done
        g_object_set_data(G_OBJECT(w), "opusfm-tick", nullptr);
        return G_SOURCE_REMOVE;
    }, nullptr, nullptr);
    g_object_set_data(G_OBJECT(sw), "opusfm-tick", GUINT_TO_POINTER(id));
}

void on_reveal_clicked(GtkButton *b, gpointer vp) {
    auto *v = static_cast<View *>(vp);
    const char *path = static_cast<const char *>(g_object_get_data(G_OBJECT(b), "path"));
    if (path && S().reveal) S().reveal(v->panel, path);
}

void on_cancel_xfer(GtkButton *b, gpointer) {
    guint64 uid = *static_cast<guint64 *>(g_object_get_data(G_OBJECT(b), "uid"));
    if (S().core) S().core->cancel_transfer(uid);
}

// ---- links and their previews (the code of toxchat-gtk) ----

using tc::valid_utf8;

// The text with its http(s) links as <a href>: a click opens them in the browser.
std::string markup_with_links(const std::string &raw) {
    const std::string text = valid_utf8(raw);
    std::string out;
    size_t pos = 0;
    for (const auto &u : tc::find_urls(text)) {
        gchar *pre = g_markup_escape_text(text.substr(pos, u.start - pos).c_str(), -1);
        gchar *shown = g_markup_escape_text(u.url.c_str(), -1);
        gchar *href = g_markup_escape_text(tc::url_to_ascii(u.url).c_str(), -1);
        out += std::string(pre) + "<a href=\"" + href + "\">" + shown + "</a>";
        g_free(pre);
        g_free(shown);
        g_free(href);
        pos = u.end;
    }
    gchar *tail = g_markup_escape_text(text.substr(pos).c_str(), -1);
    out += tail;
    g_free(tail);
    return out;
}

struct PreviewState {
    bool done = false, ok = false;
    tc::LinkPreview p;
    std::vector<GWeakRef *> waiters;
};
std::map<std::string, std::shared_ptr<PreviewState>> g_preview_cache;   // one download per address and run

void open_uri(GtkWidget *from, const std::string &uri) {
    GtkUriLauncher *l = gtk_uri_launcher_new(uri.c_str());
    gtk_uri_launcher_launch(l, window_of(from), nullptr, nullptr, nullptr);
    g_object_unref(l);
}

void on_card_click(GtkGestureClick *g, int, double, double, gpointer) {
    GtkWidget *w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g));
    open_uri(w, static_cast<const char *>(g_object_get_data(G_OBJECT(g), "url")));
}

void fill_preview_card(GtkWidget *card, const tc::LinkPreview &p, const std::string &url) {
    while (GtkWidget *c = gtk_widget_get_first_child(card)) gtk_box_remove(GTK_BOX(card), c);
    if (p.image) {
        GError *err = nullptr;
        GdkTexture *tex = gdk_texture_new_from_bytes(p.image, &err);
        if (err) g_error_free(err);
        if (tex) {
            GtkWidget *pic = gtk_picture_new_for_paintable(GDK_PAINTABLE(tex));
            gtk_picture_set_content_fit(GTK_PICTURE(pic), GTK_CONTENT_FIT_COVER);
            gtk_picture_set_can_shrink(GTK_PICTURE(pic), TRUE);
            gtk_widget_set_size_request(pic, 320, 160);
            gtk_widget_add_css_class(pic, "tox-link-image");
            gtk_box_append(GTK_BOX(card), pic);
            g_object_unref(tex);
        }
    }
    GtkWidget *body = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_add_css_class(body, "tox-link-body");
    if (!p.og.site.empty()) gtk_box_append(GTK_BOX(body), label(p.og.site, "tox-dim"));
    if (!p.og.title.empty()) {
        GtkWidget *t = label(p.og.title, "tox-title");
        gtk_label_set_wrap(GTK_LABEL(t), TRUE);
        gtk_label_set_wrap_mode(GTK_LABEL(t), PANGO_WRAP_WORD_CHAR);
        gtk_label_set_lines(GTK_LABEL(t), 2);
        gtk_label_set_ellipsize(GTK_LABEL(t), PANGO_ELLIPSIZE_END);
        gtk_label_set_max_width_chars(GTK_LABEL(t), 44);
        gtk_box_append(GTK_BOX(body), t);
    }
    if (!p.og.description.empty()) {
        GtkWidget *d = label(p.og.description, "tox-dim");
        gtk_label_set_wrap(GTK_LABEL(d), TRUE);
        gtk_label_set_wrap_mode(GTK_LABEL(d), PANGO_WRAP_WORD_CHAR);
        gtk_label_set_lines(GTK_LABEL(d), 3);
        gtk_label_set_ellipsize(GTK_LABEL(d), PANGO_ELLIPSIZE_END);
        gtk_label_set_max_width_chars(GTK_LABEL(d), 44);
        gtk_box_append(GTK_BOX(body), d);
    }
    gtk_box_append(GTK_BOX(card), body);
    gtk_widget_set_visible(card, TRUE);
    GtkGesture *click = gtk_gesture_click_new();
    g_object_set_data_full(G_OBJECT(click), "url", g_strdup(url.c_str()), g_free);
    g_signal_connect(click, "released", G_CALLBACK(on_card_click), nullptr);
    gtk_widget_add_controller(card, GTK_EVENT_CONTROLLER(click));
    gtk_widget_set_cursor_from_name(card, "pointer");
    gtk_widget_set_tooltip_text(card, url.c_str());
}

// The card is created hidden and filled when the preview is downloaded. A failure = it stays hidden (the link stays).
void attach_link_preview(GtkWidget *bubble_box, const std::string &text) {
    if (!S().settings || !S().settings->link_previews()) return;
    auto urls = tc::find_urls(valid_utf8(text));
    if (urls.empty()) return;
    const std::string url = urls[0].url;
    GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(card, "tox-link-card");
    gtk_widget_set_overflow(card, GTK_OVERFLOW_HIDDEN);
    gtk_widget_set_visible(card, FALSE);
    gtk_box_append(GTK_BOX(bubble_box), card);
    auto it = g_preview_cache.find(url);
    if (it != g_preview_cache.end()) {
        if (it->second->done) {
            if (it->second->ok) fill_preview_card(card, it->second->p, url);
        } else {
            auto *w = new GWeakRef;
            g_weak_ref_init(w, card);
            it->second->waiters.push_back(w);
        }
        return;
    }
    auto st = std::make_shared<PreviewState>();
    g_preview_cache[url] = st;
    auto *w = new GWeakRef;
    g_weak_ref_init(w, card);
    st->waiters.push_back(w);
    tc::fetch_link_preview(url, [st, url](bool ok, tc::LinkPreview p, const std::string &) {
        st->done = true;
        st->ok = ok;
        st->p = p;
        for (GWeakRef *wr : st->waiters) {
            if (GtkWidget *c = GTK_WIDGET(g_weak_ref_get(wr))) {
                if (ok) fill_preview_card(c, st->p, url);
                g_object_unref(c);
            }
            g_weak_ref_clear(wr);
            delete wr;
        }
        st->waiters.clear();
    });
}

void on_picture_click(GtkGestureClick *g, int, double, double, gpointer) {
    GtkWidget *w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g));
    const char *path = static_cast<const char *>(g_object_get_data(G_OBJECT(g), "path"));
    if (path) imageview::open(window_of(w), path);
}

// A received / sent picture as a picture (at most 320 px), a click opens the image viewer of OpusFM.
GtkWidget *picture_of(const std::string &path) {
    GError *err = nullptr;
    GdkTexture *tex = gdk_texture_new_from_filename(path.c_str(), &err);
    if (err) g_error_free(err);
    if (!tex) return nullptr;
    int w = gdk_texture_get_width(tex), h = gdk_texture_get_height(tex);
    double scale = std::min(1.0, 320.0 / std::max(1, std::max(w, h)));
    GtkWidget *pic = gtk_picture_new_for_paintable(GDK_PAINTABLE(tex));
    g_object_unref(tex);
    gtk_picture_set_content_fit(GTK_PICTURE(pic), GTK_CONTENT_FIT_FILL);
    gtk_picture_set_can_shrink(GTK_PICTURE(pic), TRUE);
    gtk_widget_set_size_request(pic, std::max(60, static_cast<int>(w * scale)), std::max(40, static_cast<int>(h * scale)));
    gtk_widget_set_halign(pic, GTK_ALIGN_START);
    gtk_widget_add_css_class(pic, "tox-image");
    gtk_widget_set_overflow(pic, GTK_OVERFLOW_HIDDEN);
    gtk_widget_set_cursor_from_name(pic, "pointer");
    gtk_widget_set_tooltip_text(pic, "Open in the image viewer");
    GtkGesture *click = gtk_gesture_click_new();
    g_object_set_data_full(G_OBJECT(click), "path", g_strdup(path.c_str()), g_free);
    g_signal_connect(click, "released", G_CALLBACK(on_picture_click), nullptr);
    gtk_widget_add_controller(pic, GTK_EVENT_CONTROLLER(click));
    return pic;
}

// One message or file as a bubble; `running` = a transfer in progress (done of e.size bytes).
// `previews`: a link in the text may get its preview card (only the last messages of the history get one).
GtkWidget *bubble(View *v, const tc::HistoryEntry &e, uint64_t uid = 0, uint64_t done = 0, bool running = false,
                  bool previews = true) {
    GtkWidget *b = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
    gtk_widget_add_css_class(b, "tox-bubble");
    gtk_widget_add_css_class(b, e.outgoing ? "tox-out" : "tox-in");
    gtk_widget_set_halign(b, e.outgoing ? GTK_ALIGN_END : GTK_ALIGN_START);
    if (e.kind == tc::HistoryEntry::Kind::Text) {
        GtkWidget *t = label("");
        gtk_label_set_markup(GTK_LABEL(t), markup_with_links(e.text).c_str());   // the links can be clicked
        gtk_label_set_wrap(GTK_LABEL(t), TRUE);
        gtk_label_set_wrap_mode(GTK_LABEL(t), PANGO_WRAP_WORD_CHAR);
        gtk_label_set_max_width_chars(GTK_LABEL(t), 70);
        gtk_label_set_selectable(GTK_LABEL(t), TRUE);
        gtk_box_append(GTK_BOX(b), t);
        if (previews) attach_link_preview(b, e.text);
    } else if (e.kind == tc::HistoryEntry::Kind::Call) {          // a missed call: the phone of the call buttons
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        gtk_box_append(GTK_BOX(row), icon("call"));
        gtk_box_append(GTK_BOX(row), label(e.text));
        gtk_box_append(GTK_BOX(b), row);
    } else {
        if (e.kind == tc::HistoryEntry::Kind::Image && !running && e.file_state == tc::HistoryEntry::FileState::Ok &&
            !e.path.empty())
            if (GtkWidget *pic = picture_of(e.path)) gtk_box_append(GTK_BOX(b), pic);
        GtkWidget *nrow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        gtk_box_append(GTK_BOX(nrow), icon(e.kind == tc::HistoryEntry::Kind::Image ? "photo" : "attach"));
        GtkWidget *n = label(e.text);
        gtk_label_set_ellipsize(GTK_LABEL(n), PANGO_ELLIPSIZE_MIDDLE);
        gtk_label_set_max_width_chars(GTK_LABEL(n), 60);
        gtk_box_append(GTK_BOX(nrow), n);
        if (!running && e.file_state == tc::HistoryEntry::FileState::Ok && !e.path.empty() &&
            g_file_test(e.path.c_str(), G_FILE_TEST_EXISTS)) {          // a small icon next to the name: show in the lister
            GtkWidget *show = icon_button("folder-open", "Show in the other lister");
            gtk_widget_add_css_class(show, "flat");
            g_object_set_data_full(G_OBJECT(show), "path", g_strdup(e.path.c_str()), g_free);
            g_signal_connect(show, "clicked", G_CALLBACK(on_reveal_clicked), v);
            gtk_box_append(GTK_BOX(nrow), show);
        }
        gtk_box_append(GTK_BOX(b), nrow);
        std::string info = fmt_size(e.size);
        if (running) info = fmt_size(done) + " of " + info;
        else if (e.file_state == tc::HistoryEntry::FileState::Failed) info += " · failed" + (e.note.empty() ? "" : ": " + e.note);
        else if (e.file_state == tc::HistoryEntry::FileState::Canceled) info += " · cancelled";
        gtk_box_append(GTK_BOX(b), label(info, "tox-meta"));
        if (running) {
            GtkWidget *bar = gtk_progress_bar_new();
            gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(bar), e.size ? static_cast<double>(done) / static_cast<double>(e.size) : 0.0);
            gtk_widget_set_size_request(bar, 240, -1);
            stripes::set(bar, true);                  // only running transfers have a bar
            gtk_box_append(GTK_BOX(b), bar);
            GtkWidget *c = icon_button("close", "Cancel the transfer", "Cancel");
            gtk_widget_set_halign(c, GTK_ALIGN_START);
            auto *u = static_cast<guint64 *>(g_malloc(sizeof(guint64)));
            *u = uid;
            g_object_set_data_full(G_OBJECT(c), "uid", u, g_free);
            g_signal_connect(c, "clicked", G_CALLBACK(on_cancel_xfer), nullptr);
            gtk_box_append(GTK_BOX(b), c);
        }
    }
    std::string meta = fmt_time(e.ts);
    // one tick = delivered (Tox confirms the delivery, it knows nothing of reading); nothing yet = on the way
    if (e.outgoing && e.kind == tc::HistoryEntry::Kind::Text && e.delivered) meta += "  ✓";
    GtkWidget *m = label(meta, "tox-meta", e.outgoing ? 1.0f : 0.0f);
    gtk_box_append(GTK_BOX(b), m);
    if (e.outgoing && e.mid && !e.delivered) v->ticks[e.mid] = m;
    return b;
}

void update_chat_status(View *v);

void append(View *v, GtkWidget *w) {
    gtk_box_append(GTK_BOX(v->msgs), w);
    scroll_bottom(v);
    ++v->chat_count;
    update_chat_status(v);
}

// The status line of a conversation (like the lister's and the other modules'): the messages, the contact, Tox.
void update_chat_status(View *v) {
    if (!v->chat_status || !S().core) return;
    tc::Friend f;
    std::string who = friend_by_pk(v->pk, &f) ? name_of(f) + (f.online ? " online" : " offline") : "unknown contact";
    std::string t = std::to_string(v->chat_count) + (v->chat_count == 1 ? " message" : " messages") + "  ·  " + who +
                    "  ·  Tox " + (S().core->connected() ? "connected" : "connecting…");
    gtk_label_set_text(GTK_LABEL(v->chat_status), t.c_str());
}

// The status line at the top (under the head) or at the bottom (under the input), as Settings put the lister's.
void arrange_chat(View *v) {
    if (!v->chat_status || !v->chat_in) return;
    GtkWidget *box = v->root;
    if (FilePanel::status_at_bottom_) {
        gtk_box_reorder_child_after(GTK_BOX(box), v->chat_status, v->chat_in);
        gtk_widget_set_margin_top(v->chat_status, 0);
        gtk_widget_set_margin_bottom(v->chat_status, 6);
    } else {
        gtk_box_reorder_child_after(GTK_BOX(box), v->chat_status, gtk_widget_get_first_child(box));   // under the head
        gtk_widget_set_margin_top(v->chat_status, 0);
        gtk_widget_set_margin_bottom(v->chat_status, 0);
    }
}

void set_typing_state(View *v, bool on) {
    tc::Friend f;
    if (!S().core || !friend_by_pk(v->pk, &f)) return;
    if (v->typing_sent == on) return;
    v->typing_sent = on;
    S().core->set_typing(f.id, on);
}

void send_text(View *v) {
    tc::Friend f;
    if (!S().core || !friend_by_pk(v->pk, &f)) return;
    std::string text = gtk_editable_get_text(GTK_EDITABLE(v->entry));
    while (!text.empty() && g_ascii_isspace(text.back())) text.pop_back();
    if (text.empty()) return;
    uint32_t receipt = 0;
    std::string err = S().core->send_message(f.id, text, &receipt);
    if (!err.empty()) {
        gtk_label_set_text(GTK_LABEL(v->sub), err.c_str());
        return;
    }
    tc::HistoryEntry e;
    e.ts = static_cast<int64_t>(time(nullptr));
    e.outgoing = true;
    e.text = text;
    e.mid = static_cast<uint64_t>(g_get_real_time() / 1000);
    S().receipt_to_mid[{f.id, receipt}] = e.mid;
    S().hist->append(v->pk, e);
    for (View *o : S().views)                            // the same chat may be open in both listers
        if (o->pk == v->pk && o->msgs) append(o, bubble(o, e));
    gtk_editable_set_text(GTK_EDITABLE(v->entry), "");
    set_typing_state(v, false);
}

void update_header(View *v) {
    if (!v->title) return;
    tc::Friend f;
    if (!friend_by_pk(v->pk, &f)) {
        gtk_label_set_text(GTK_LABEL(v->title), "Unknown contact");
        return;
    }
    std::string nm = name_of(f);
    gtk_label_set_text(GTK_LABEL(v->title), nm.c_str());
    set_slot(v->av_slot, make_avatar(f.pk_hex, nm, 24, true, f.online, f.presence));
    std::string sub = !f.online ? "offline" : f.presence == tc::Presence::Away ? "away" : f.presence == tc::Presence::Busy ? "busy" : "online";
    if (S().typing[f.id]) sub = "typing…";
    else if (!f.status_message.empty()) sub += " · " + f.status_message;
    gtk_label_set_text(GTK_LABEL(v->sub), sub.c_str());
    if (v->call_btn) gtk_widget_set_sensitive(v->call_btn, f.online && S().core->av_available() &&
                                              S().core->call_state() == tc::CallState::Idle);
    v->panel->set_chat_title("Tox: " + nm);
    update_chat_status(v);
}

void refresh_headers(uint32_t id) {
    if (!S().core) return;
    std::string pk = pk_of(id);
    for (View *v : S().views)
        if (v->pk == pk) update_header(v);
}

void on_entry_changed(GtkEditable *e, gpointer vp) {
    auto *v = static_cast<View *>(vp);
    bool any = gtk_editable_get_text(e)[0] != '\0';
    set_typing_state(v, any);
    if (v->typing_off) g_source_remove(v->typing_off);
    v->typing_off = any ? g_timeout_add_seconds(4, [](gpointer p) -> gboolean {
        auto *vv = static_cast<View *>(p);
        vv->typing_off = 0;
        set_typing_state(vv, false);
        return G_SOURCE_REMOVE;
    }, v) : 0;
}

void on_back(GtkButton *, gpointer vp) { static_cast<View *>(vp)->panel->open_chat(""); }
void on_folder(GtkButton *, gpointer vp) { static_cast<View *>(vp)->panel->close_chat(); }
void on_send(GtkWidget *, gpointer vp) { send_text(static_cast<View *>(vp)); }
void on_call(GtkButton *, gpointer vp) {
    auto *v = static_cast<View *>(vp);
    tc::Friend f;
    if (!S().core || !friend_by_pk(v->pk, &f)) return;
    S().local_action = true;
    std::string err = S().core->call(f.id);
    if (!err.empty()) gtk_label_set_text(GTK_LABEL(v->sub), err.c_str());
}

GtkWidget *header_button(const char *ic, const char *tip, GCallback cb, View *v) {
    GtkWidget *b = icon_button(ic, tip);
    gtk_widget_add_css_class(b, "flat");
    g_signal_connect(b, "clicked", cb, v);
    return b;
}

// Clear history: the conversation with this contact is deleted from the history (asks first).
void on_clear(GtkButton *, gpointer vp) {
    auto *v = static_cast<View *>(vp);
    std::string pk = v->pk;
    fileops::ask(window_of(v->root), "Clear history", "Delete the whole conversation with this contact from the history?\n"
                 "Received files stay where they are.", {"Cancel", "Clear"}, 0, 0, [pk](int idx) {
        if (idx != 1 || !S().hist) return;
        S().hist->remove(pk);
        for (View *o : std::set<View *>(S().views))
            if (o->pk == pk) rebuild(o);
        refresh_contacts();
    });
}

// The strip of a conversation: the hint, or (green) the call with this contact: who calls whom, its time, muted.
std::string elapsed();
void on_answer(GtkButton *, gpointer);
void on_hangup(GtkButton *, gpointer);
void on_mute(GtkButton *, gpointer);
void update_strip(View *v) {
    if (!v->strip_col || v->pk.empty()) return;
    Svc &s = S();
    std::string text = "Copy (F5) in the other lister sends the selected files to this contact";
    bool call = false, ringing = false;
    if (s.core && s.core->call_state() != tc::CallState::Idle && s.core->call_friend() >= 0) {
        tc::Friend f = s.core->friend_info(static_cast<uint32_t>(s.core->call_friend()));
        if (f.pk_hex == v->pk) {
            tc::CallState st = s.core->call_state();
            call = true;
            ringing = st != tc::CallState::Active;
            text = st == tc::CallState::Incoming ? "📞  " + name_of(f) + " is calling you…"
                 : st == tc::CallState::Outgoing ? "📞  Calling " + name_of(f) + "…"
                 : "📞  Call with " + name_of(f) + "  ·  " + elapsed() + (s.audio && s.audio->muted() ? "  ·  muted" : "");
        }
    }
    gtk_column_view_column_set_title(v->strip_col, text.c_str());
    // the buttons of this state of the call, built anew only when the state changes (the time ticks every second:
    // a button built anew under the pointer would lose the click)
    int key = !call ? 0 : 1 + static_cast<int>(s.core->call_state()) * 2 + (s.audio && s.audio->muted() ? 1 : 0);
    if (v->strip_btns && GPOINTER_TO_INT(g_object_get_data(G_OBJECT(v->strip_btns), "state")) != key + 1) {
        g_object_set_data(G_OBJECT(v->strip_btns), "state", GINT_TO_POINTER(key + 1));
        while (GtkWidget *c = gtk_widget_get_first_child(v->strip_btns)) gtk_box_remove(GTK_BOX(v->strip_btns), c);
        if (call) {
            auto btn = [&](const char *ic, const char *t, GCallback cb, const char *css) {
                GtkWidget *b = icon_button(ic, t, t);
                gtk_widget_add_css_class(b, "tox-strip-btn");
                if (css) gtk_widget_add_css_class(b, css);
                gtk_widget_set_focusable(b, FALSE);
                g_signal_connect(b, "clicked", cb, nullptr);
                gtk_box_append(GTK_BOX(v->strip_btns), b);
            };
            tc::CallState st = s.core->call_state();
            if (st == tc::CallState::Incoming) {
                btn("call-end", "Decline", G_CALLBACK(on_hangup), "destructive-action");
                btn("call", "Answer", G_CALLBACK(on_answer), "suggested-action");
            } else if (st == tc::CallState::Outgoing) {
                btn("call-end", "Cancel", G_CALLBACK(on_hangup), "destructive-action");
            } else {
                bool m = s.audio && s.audio->muted();
                btn(m ? "mic-off" : "mic", m ? "Muted" : "Mute", G_CALLBACK(on_mute), nullptr);
                btn("call-end", "Hang up", G_CALLBACK(on_hangup), "destructive-action");
            }
        }
    }
    if (call && !ringing) gtk_widget_add_css_class(v->strip, "calling");
    else gtk_widget_remove_css_class(v->strip, "calling");
    if (ringing) gtk_widget_add_css_class(v->strip, "ringing");
    else gtk_widget_remove_css_class(v->strip, "ringing");
}

void build_chat(View *v) {
    // one line, as low as the contacts' head (the path line of the lister): ‹ contacts, a small avatar, the name,
    // its state; the buttons
    GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_add_css_class(head, "tox-head");
    gtk_widget_add_css_class(head, "tox-lhead");
    gtk_box_append(GTK_BOX(head), header_button("contacts", "Contacts", G_CALLBACK(on_back), v));
    v->av_slot = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_valign(v->av_slot, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(head), v->av_slot);
    v->title = label("", "tox-lname");
    gtk_box_append(GTK_BOX(head), v->title);
    v->sub = label("", "tox-dim");
    gtk_label_set_ellipsize(GTK_LABEL(v->sub), PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(v->sub, TRUE);
    gtk_box_append(GTK_BOX(head), v->sub);
    g_signal_connect(head, "map", G_CALLBACK(+[](GtkWidget *w, gpointer p) {
        auto *v = static_cast<View *>(p);
        if (v->panel) gtk_widget_set_size_request(w, -1, v->panel->path_row_height());
    }), v);
    v->call_btn = header_button("call", "Voice call", G_CALLBACK(on_call), v);
    gtk_box_append(GTK_BOX(head), v->call_btn);
    gtk_box_append(GTK_BOX(head), header_button("trash", "Clear history", G_CALLBACK(on_clear), v));
    gtk_box_append(GTK_BOX(head), header_button("folder", "Close the chat: this tab shows a folder again", G_CALLBACK(on_folder), v));
    gtk_box_append(GTK_BOX(v->root), head);
    {   // the strip under the head, like the lister's column titles (no columns): a hint, or the call with this contact
        GtkSelectionModel *empty = GTK_SELECTION_MODEL(gtk_no_selection_new(G_LIST_MODEL(gtk_string_list_new(nullptr))));
        v->strip = gtk_column_view_new(empty);
        gtk_widget_add_css_class(v->strip, "tox-strip");
        gtk_widget_set_focusable(v->strip, FALSE);
        gtk_widget_set_vexpand(v->strip, FALSE);
        v->strip_col = gtk_column_view_column_new("", gtk_signal_list_item_factory_new());
        gtk_column_view_column_set_expand(v->strip_col, TRUE);
        gtk_column_view_append_column(GTK_COLUMN_VIEW(v->strip), v->strip_col);
        g_object_unref(v->strip_col);
        // the call's buttons laid over the strip's right end (Answer / Decline, Mute / Hang up)
        GtkWidget *ov = gtk_overlay_new();
        gtk_widget_set_margin_top(ov, 4);                    // the lister's gap between the path line and the list
        gtk_overlay_set_child(GTK_OVERLAY(ov), v->strip);
        v->strip_btns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
        gtk_widget_set_halign(v->strip_btns, GTK_ALIGN_END);
        gtk_widget_set_valign(v->strip_btns, GTK_ALIGN_CENTER);
        gtk_widget_set_margin_end(v->strip_btns, 8);
        gtk_overlay_add_overlay(GTK_OVERLAY(ov), v->strip_btns);
        gtk_box_append(GTK_BOX(v->root), ov);
        update_strip(v);
    }

    v->msgs = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_valign(v->msgs, GTK_ALIGN_END);
    gtk_widget_set_margin_top(v->msgs, 6);
    gtk_widget_set_margin_bottom(v->msgs, 12);              // the last bubble keeps a gap above the input panel
    v->scroller = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(v->scroller), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(v->scroller), v->msgs);
    // the viewport would scroll to a focused bubble (their text can be selected, so they take the focus): somewhere
    // in the middle of the conversation when it is opened again
    if (GtkWidget *vp = gtk_scrolled_window_get_child(GTK_SCROLLED_WINDOW(v->scroller)); vp && GTK_IS_VIEWPORT(vp))
        gtk_viewport_set_scroll_to_focus(GTK_VIEWPORT(vp), FALSE);
    gtk_widget_set_vexpand(v->scroller, TRUE);
    gtk_box_append(GTK_BOX(v->root), v->scroller);
    keep_at_end(v->scroller);

    v->typing = label("typing…", "tox-dim");
    gtk_widget_set_margin_start(v->typing, 12);
    gtk_widget_set_visible(v->typing, FALSE);
    gtk_box_append(GTK_BOX(v->root), v->typing);

    GtkWidget *in = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_add_css_class(in, "tox-input");
    v->entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(v->entry), "Message (Enter sends) · F5 in the other lister sends the selected files here");
    gtk_widget_set_hexpand(v->entry, TRUE);
    g_signal_connect(v->entry, "activate", G_CALLBACK(on_send), v);
    g_signal_connect(v->entry, "changed", G_CALLBACK(on_entry_changed), v);
    // dictation (whisper.cpp), when it is there: the microphone inside the field at its right end (like the error
    // report's), flat and with the field's corners; the blue Send stays beside the field
    GtkWidget *field = gtk_overlay_new();
    gtk_widget_set_hexpand(field, TRUE);
    gtk_overlay_set_child(GTK_OVERLAY(field), v->entry);
    if (GtkWidget *mic = voice::mic_button(GTK_EDITABLE(v->entry))) {
        gtk_widget_add_css_class(mic, "flat");
        gtk_widget_add_css_class(mic, "tox-mic");
        gtk_widget_set_halign(mic, GTK_ALIGN_END);
        gtk_widget_set_valign(mic, GTK_ALIGN_CENTER);
        gtk_widget_set_margin_end(mic, 5);
        gtk_overlay_add_overlay(GTK_OVERLAY(field), mic);
        gtk_widget_add_css_class(v->entry, "with-mic");   // the text does not run under it
    }
    {   // emoji: GTK's chooser (recent ones, search, all groups), the one picked goes in at the cursor (emojibtn)
        GtkWidget *emo = emojibtn::button([v](const char *text) {
            if (!v->entry) return;
            int pos = gtk_editable_get_position(GTK_EDITABLE(v->entry));
            gtk_editable_insert_text(GTK_EDITABLE(v->entry), text, -1, &pos);
            gtk_editable_set_position(GTK_EDITABLE(v->entry), pos);
        }, [v] {
            if (v->entry) gtk_widget_grab_focus(v->entry);
        });
        gtk_widget_add_css_class(emo, "tox-mic");             // the same look as the microphone
        gtk_widget_set_halign(emo, GTK_ALIGN_END);
        gtk_widget_set_valign(emo, GTK_ALIGN_CENTER);
        bool mic = gtk_widget_has_css_class(v->entry, "with-mic");
        gtk_widget_set_margin_end(emo, mic ? 5 + 36 + 2 : 5);    // left of the microphone
        gtk_overlay_add_overlay(GTK_OVERLAY(field), emo);
        gtk_widget_add_css_class(v->entry, mic ? "with-mic-emoji" : "with-emoji");
    }
    gtk_box_append(GTK_BOX(in), field);
    GtkWidget *send = icon_button("send", "Send (Enter)");
    gtk_widget_add_css_class(send, "suggested-action");
    gtk_widget_add_css_class(send, "tox-send");
    gtk_widget_set_valign(send, GTK_ALIGN_FILL);
    g_signal_connect(send, "clicked", G_CALLBACK(on_send), v);
    gtk_box_append(GTK_BOX(in), send);
    gtk_box_append(GTK_BOX(v->root), in);
    v->chat_in = in;
    // the status line, like the lister's and the other modules' (Torrents, GitHub)
    v->chat_status = gtk_label_new("");
    gtk_widget_add_css_class(v->chat_status, "pane-status");
    gtk_label_set_xalign(GTK_LABEL(v->chat_status), 0.5f);
    gtk_widget_set_hexpand(v->chat_status, TRUE);
    gtk_label_set_ellipsize(GTK_LABEL(v->chat_status), PANGO_ELLIPSIZE_END);
    gtk_label_set_width_chars(GTK_LABEL(v->chat_status), 1);
    gtk_widget_set_margin_start(v->chat_status, 6);
    gtk_widget_set_margin_end(v->chat_status, 6);
    gtk_box_append(GTK_BOX(v->root), v->chat_status);
    arrange_chat(v);
    g_object_set_data(G_OBJECT(v->root), "focus", v->entry);

    {
        std::vector<tc::HistoryEntry> hist = S().hist->load(v->pk, 200);
        for (size_t i = 0; i < hist.size(); ++i)   // link previews only for the last ~20 messages
            gtk_box_append(GTK_BOX(v->msgs), bubble(v, hist[i], 0, 0, false, i + 20 >= hist.size()));
        v->chat_count = static_cast<int>(hist.size());
    }
    tc::Friend f;
    if (friend_by_pk(v->pk, &f)) {
        S().unread[f.id] = 0;
        gtk_widget_set_visible(v->typing, S().typing[f.id]);
    }
    update_header(v);
    scroll_bottom(v);
}

// ---- the contacts ------------------------------------------------------------------------------------

void on_contact(GtkListBox *, GtkListBoxRow *row, gpointer vp) {
    const char *pk = static_cast<const char *>(g_object_get_data(G_OBJECT(row), "pk"));
    if (pk) static_cast<View *>(vp)->panel->open_chat(pk);
}

void on_copy_id(GtkButton *b, gpointer) {
    if (!S().core) return;
    gdk_clipboard_set_text(gtk_widget_get_clipboard(GTK_WIDGET(b)), S().core->address_hex().c_str());
    gtk_widget_set_tooltip_text(GTK_WIDGET(b), "Copied to the clipboard");
}

void on_add(GtkButton *b, gpointer) {
    GtkWindow *w = window_of(GTK_WIDGET(b));
    fileops::prompt_text(w, "Add a contact", "Tox ID of the contact (76 characters):", "", [w](const std::string &id) {
        std::string clean;
        for (char c : id) if (g_ascii_isxdigit(c)) clean += c;
        std::string err = S().core ? S().core->add_friend(clean, "Hi, it's me (OpusFM).") : "Tox is not running.";
        if (!err.empty()) fileops::show_message(w, "Add a contact", err);
        else S().core->save();
        refresh_contacts();
    });
}

void on_accept_req(GtkButton *b, gpointer) {
    const char *pk = static_cast<const char *>(g_object_get_data(G_OBJECT(b), "pk"));
    if (!pk || !S().core) return;
    std::string err = S().core->accept_request(pk);
    if (err.empty()) { S().reqs->remove(pk); S().core->save(); }
    else fileops::show_message(window_of(GTK_WIDGET(b)), "Friend request", err);
    refresh_contacts();
}

void on_decline_req(GtkButton *b, gpointer) {
    const char *pk = static_cast<const char *>(g_object_get_data(G_OBJECT(b), "pk"));
    if (pk) S().reqs->remove(pk);
    refresh_contacts();
}

// ---- the contacts, laid out like a lister (as the Torrents tab): the head as high as the path line, a sort bar
// like the lister's header, one line per contact as high as a lister row, the status line at the bottom.

struct ContactColumn { const char *title, *sort; int width; };
const ContactColumn kContactColumns[] = {
    {"Name", "name", 0},
    {"Status", "status", 110},
    {"Last message", "last", 150},
};
constexpr int kContactCols = 3;
constexpr int kCellStart = 9, kCellEnd = 8;        // like the header's buttons (see torrentpane)
std::string g_contact_sort = "status";             // the column; "-" before it = the other way round

// online first (online, away, busy), then offline
int presence_rank(const tc::Friend &f) {
    if (!f.online) return 3;
    return f.presence == tc::Presence::Online ? 0 : f.presence == tc::Presence::Away ? 1 : 2;
}
const char *presence_word(const tc::Friend &f) {
    if (!f.online) return "offline";
    return f.presence == tc::Presence::Away ? "away" : f.presence == tc::Presence::Busy ? "busy" : "online";
}
const char *presence_class(const tc::Friend &f) {
    if (!f.online) return "tox-state-off";
    return f.presence == tc::Presence::Away ? "tox-state-away" : f.presence == tc::Presence::Busy ? "tox-state-busy" : "tox-state-on";
}

void on_contact_sort(GtkSorter *sorter, GtkSorterChange, gpointer) {
    GtkColumnViewColumn *col = gtk_column_view_sorter_get_primary_sort_column(GTK_COLUMN_VIEW_SORTER(sorter));
    if (!col) return;
    auto *id = static_cast<const char *>(g_object_get_data(G_OBJECT(col), "sort-id"));
    if (!id) return;
    bool asc = gtk_column_view_sorter_get_primary_sort_order(GTK_COLUMN_VIEW_SORTER(sorter)) == GTK_SORT_ASCENDING;
    std::string order = asc ? id : std::string("-") + id;
    if (order == g_contact_sort) return;
    g_contact_sort = order;
    refresh_contacts();
}

void contact_sort_setup(GtkSignalListItemFactory *, GObject *, gpointer) {}

GtkWidget *contact_sort_bar() {
    GtkSelectionModel *empty = GTK_SELECTION_MODEL(gtk_no_selection_new(G_LIST_MODEL(gtk_string_list_new(nullptr))));
    GtkWidget *cv = gtk_column_view_new(empty);
    gtk_widget_set_focusable(cv, FALSE);
    gtk_widget_set_vexpand(cv, FALSE);
    bool asc = g_contact_sort.empty() || g_contact_sort[0] != '-';
    std::string key = asc ? g_contact_sort : g_contact_sort.substr(1);
    GtkColumnViewColumn *start = nullptr;
    for (const ContactColumn &c : kContactColumns) {
        GtkListItemFactory *f = gtk_signal_list_item_factory_new();
        g_signal_connect(f, "setup", G_CALLBACK(contact_sort_setup), nullptr);
        GtkColumnViewColumn *col = gtk_column_view_column_new(c.title, f);
        g_object_set_data(G_OBJECT(col), "sort-id", const_cast<char *>(c.sort));
        gtk_column_view_column_set_sorter(col, GTK_SORTER(gtk_custom_sorter_new(nullptr, nullptr, nullptr)));
        if (c.width == 0) gtk_column_view_column_set_expand(col, TRUE);
        else gtk_column_view_column_set_fixed_width(col, c.width);
        gtk_column_view_append_column(GTK_COLUMN_VIEW(cv), col);
        if (key == c.sort) start = col;
        g_object_unref(col);
    }
    if (start) gtk_column_view_sort_by_column(GTK_COLUMN_VIEW(cv), start, asc ? GTK_SORT_ASCENDING : GTK_SORT_DESCENDING);
    g_signal_connect(gtk_column_view_get_sorter(GTK_COLUMN_VIEW(cv)), "changed", G_CALLBACK(on_contact_sort), nullptr);
    return cv;
}

// One cell under a column: its width, the header's insets.
GtkWidget *contact_cell(GtkWidget *row, int col, const std::string &text, const char *css) {
    GtkWidget *l = gtk_label_new(text.c_str());
    gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
    gtk_label_set_single_line_mode(GTK_LABEL(l), TRUE);
    gtk_label_set_width_chars(GTK_LABEL(l), 1);
    gtk_label_set_max_width_chars(GTK_LABEL(l), 1);
    gtk_widget_set_margin_start(l, kCellStart);
    gtk_widget_set_margin_end(l, kCellEnd);
    gtk_widget_set_size_request(l, kContactColumns[col].width - kCellStart - kCellEnd, -1);
    if (css) gtk_widget_add_css_class(l, css);
    gtk_box_append(GTK_BOX(row), l);
    return l;
}

// The rows in the order of the lister's rows (the path line and the status line at the top or the bottom).
void arrange_contacts(View *v) {
    if (!v->head || !v->status || !v->body) return;
    GtkWidget *prev = nullptr;
    auto put = [&](GtkWidget *w) {
        gtk_box_reorder_child_after(GTK_BOX(v->root), w, prev);
        prev = w;
    };
    if (!FilePanel::path_at_bottom_) put(v->head);
    if (!FilePanel::status_at_bottom_) put(v->status);
    put(v->body);
    if (FilePanel::status_at_bottom_) put(v->status);
    if (FilePanel::path_at_bottom_) put(v->head);
    gtk_widget_set_margin_bottom(v->status, gtk_widget_get_next_sibling(v->status) ? 0 : 6);
}

void fill_contacts(View *v) {
    Svc &s = S();
    if (!v->list) return;
    // the head: own (square) avatar, name – status message · state (as the contacts are shown)
    std::string state = !s.core->connected() ? "connecting…"
                       : s.core->presence() == tc::Presence::Away ? "away"
                       : s.core->presence() == tc::Presence::Busy ? "busy" : "online";
    std::string msg = s.core->status_message();
    std::string self = s.core->name() + (msg.empty() ? "" : "  –  " + msg) + "  ·  " + state;
    gtk_label_set_text(GTK_LABEL(v->self_line), self.c_str());
    set_slot(v->av_slot, make_avatar("", s.core->name(), 24, false, s.core->connected(), s.core->presence(), true, true));

    while (GtkWidget *c = gtk_widget_get_first_child(v->reqs)) gtk_box_remove(GTK_BOX(v->reqs), c);
    for (const auto &r : s.reqs->list()) {
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_widget_add_css_class(row, "tox-row");
        GtkWidget *t = label("Friend request: " + (r.msg.empty() ? r.pk.substr(0, 16) + "…" : r.msg));
        gtk_label_set_ellipsize(GTK_LABEL(t), PANGO_ELLIPSIZE_END);
        gtk_widget_set_hexpand(t, TRUE);
        gtk_box_append(GTK_BOX(row), t);
        GtkWidget *no = gtk_button_new_with_label("Decline");
        GtkWidget *yes = gtk_button_new_with_label("Accept");
        gtk_widget_add_css_class(yes, "suggested-action");
        for (GtkWidget *bt : {no, yes}) g_object_set_data_full(G_OBJECT(bt), "pk", g_strdup(r.pk.c_str()), g_free);
        g_signal_connect(no, "clicked", G_CALLBACK(on_decline_req), nullptr);
        g_signal_connect(yes, "clicked", G_CALLBACK(on_accept_req), nullptr);
        gtk_box_append(GTK_BOX(row), no);
        gtk_box_append(GTK_BOX(row), yes);
        gtk_box_append(GTK_BOX(v->reqs), row);
    }

    gtk_list_box_remove_all(GTK_LIST_BOX(v->list));
    std::vector<tc::Friend> fr = s.core->friends();
    std::map<std::string, tc::HistoryEntry> lasts;              // the last message of each contact
    for (const tc::Friend &f : fr) {
        tc::HistoryEntry e;
        if (s.hist->last(f.pk_hex, &e)) lasts[f.pk_hex] = e;
    }
    bool asc = g_contact_sort.empty() || g_contact_sort[0] != '-';
    std::string key = asc ? g_contact_sort : g_contact_sort.substr(1);
    auto by_name = [](const tc::Friend &a, const tc::Friend &b) {
        return g_utf8_collate(name_of(a).c_str(), name_of(b).c_str());
    };
    std::stable_sort(fr.begin(), fr.end(), [&](const tc::Friend &a, const tc::Friend &b) {
        int c = 0;
        if (key == "status") c = presence_rank(a) - presence_rank(b);
        else if (key == "last") {
            int64_t ta = lasts.count(a.pk_hex) ? lasts[a.pk_hex].ts : 0, tb = lasts.count(b.pk_hex) ? lasts[b.pk_hex].ts : 0;
            c = ta > tb ? -1 : ta < tb ? 1 : 0;             // ascending: the newest first
        }
        if (c == 0 && key != "name") return by_name(a, b) < 0;   // the same state / time: by name
        if (key == "name") c = by_name(a, b);
        return asc ? c < 0 : c > 0;
    });
    for (const tc::Friend &f : fr) {
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        gtk_widget_add_css_class(row, "tox-lrow");
        // Name: the avatar as big as a lister icon with a tiny dot of the state, "Name – status message"
        GtkWidget *name_cell = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_widget_set_margin_start(name_cell, kCellStart);
        gtk_widget_set_margin_end(name_cell, kCellEnd);
        gtk_widget_set_hexpand(name_cell, TRUE);
        gtk_box_append(GTK_BOX(name_cell), make_avatar(f.pk_hex, name_of(f), 20, true, f.online, f.presence));
        std::string sub = s.typing[f.id] ? "typing…" : f.status_message;
        gchar *n = g_markup_escape_text(name_of(f).c_str(), -1);
        gchar *m = g_markup_escape_text(sub.c_str(), -1);
        std::string markup = std::string("<b>") + n + "</b>" + (sub.empty() ? "" : std::string("  –  <span alpha=\"65%\">") + m + "</span>");
        g_free(n);
        g_free(m);
        GtkWidget *nl = gtk_label_new(nullptr);
        gtk_label_set_markup(GTK_LABEL(nl), markup.c_str());
        gtk_label_set_xalign(GTK_LABEL(nl), 0.0f);
        gtk_label_set_ellipsize(GTK_LABEL(nl), PANGO_ELLIPSIZE_END);
        gtk_label_set_single_line_mode(GTK_LABEL(nl), TRUE);
        gtk_label_set_width_chars(GTK_LABEL(nl), 1);
        gtk_widget_set_hexpand(nl, TRUE);
        gtk_box_append(GTK_BOX(name_cell), nl);
        if (int u = s.unread[f.id]) {
            GtkWidget *bd = label(std::to_string(u), "tox-badge");
            gtk_widget_set_valign(bd, GTK_ALIGN_CENTER);
            gtk_box_append(GTK_BOX(name_cell), bd);
        }
        gtk_box_append(GTK_BOX(row), name_cell);
        contact_cell(row, 1, presence_word(f), presence_class(f));
        std::string last;
        if (lasts.count(f.pk_hex)) last = fmt_time(lasts[f.pk_hex].ts);
        contact_cell(row, 2, last, "tox-dim");
        GtkWidget *lr = gtk_list_box_row_new();
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(lr), row);
        g_object_set_data_full(G_OBJECT(lr), "pk", g_strdup(f.pk_hex.c_str()), g_free);
        gtk_list_box_append(GTK_LIST_BOX(v->list), lr);
    }
    if (fr.empty())
        gtk_list_box_append(GTK_LIST_BOX(v->list), label("No contacts yet. Add one with its Tox ID.", "tox-dim", 0.5f));

    // the status line: the newest message of all the contacts (more may come here later)
    if (v->status) {
        const tc::Friend *who = nullptr;
        const tc::HistoryEntry *newest = nullptr;
        for (const tc::Friend &f : fr) {
            auto it = lasts.find(f.pk_hex);
            if (it != lasts.end() && (!newest || it->second.ts > newest->ts)) { newest = &it->second; who = &f; }
        }
        int online = 0;
        for (const tc::Friend &f : fr) online += f.online ? 1 : 0;
        std::string st = std::to_string(fr.size()) + (fr.size() == 1 ? " contact" : " contacts") + "  ·  " +
                         std::to_string(online) + " online";
        if (newest && who) {
            std::string text = newest->kind == tc::HistoryEntry::Kind::Text || newest->kind == tc::HistoryEntry::Kind::Call
                                   ? newest->text : "File: " + newest->text;
            for (char &ch : text) if (ch == '\n') ch = ' ';
            st += "  ·  last: " + std::string(newest->outgoing ? "you → " + name_of(*who) : name_of(*who)) + ": " + text +
                  "  (" + fmt_time(newest->ts) + ")";
        }
        gtk_label_set_text(GTK_LABEL(v->status), st.c_str());
    }
}

// ---- the menu of a contact (right click; Delete removes) ----

void contact_rename(GtkWindow *w, const std::string &pk) {
    tc::Friend f;
    if (!friend_by_pk(pk, &f)) return;
    std::string now = S().aliases ? S().aliases->get(pk) : "";
    fileops::prompt_text(w, "Rename the contact",
                         ("Your own name for " + f.display_name() + " (only you see it; empty = its own name):").c_str(),
                         (now.empty() ? f.display_name() : now).c_str(), [pk](const std::string &alias) {
        if (!S().aliases) return;
        tc::Friend g;
        bool own = friend_by_pk(pk, &g) && alias == g.display_name();   // its own name again = no alias
        S().aliases->set(pk, own ? "" : alias);
        refresh_contacts();
        for (View *o : S().views)
            if (o->pk == pk) update_header(o);
    }, true);
}

void contact_info(GtkWindow *w, const std::string &pk) {
    tc::Friend f;
    if (!friend_by_pk(pk, &f)) return;
    std::string alias = S().aliases ? S().aliases->get(pk) : "";
    std::vector<tc::HistoryEntry> hist = S().hist ? S().hist->load(pk, 100000) : std::vector<tc::HistoryEntry>{};
    std::string d = "Name:  " + (f.name.empty() ? std::string("(none sent yet)") : f.name) + "\n";
    if (!alias.empty()) d += "Your name for it:  " + alias + "\n";
    d += std::string("State:  ") + (!f.online ? "offline" : f.presence == tc::Presence::Away ? "online, away"
                                                : f.presence == tc::Presence::Busy ? "online, busy" : "online") + "\n";
    if (!f.status_message.empty()) d += "Status message:  " + f.status_message + "\n";
    d += "Messages in the history:  " + std::to_string(hist.size()) + "\n";
    if (!hist.empty()) {
        d += "First message:  " + fmt_time(hist.front().ts) + "\n";
        d += "Last message:  " + fmt_time(hist.back().ts) + "\n";
    }
    d += "\nPublic key:\n" + f.pk_hex;
    fileops::show_message(w, "Contact: " + name_of(f), d);
}

void contact_remove(GtkWindow *w, const std::string &pk) {
    tc::Friend f;
    if (!friend_by_pk(pk, &f)) return;
    fileops::ask(w, "Remove the contact", "Remove " + name_of(f) + " from your contacts?\n"
                 "To talk again, one of you must send a friend request.",
                 {"Cancel", "Remove", "Remove with the history"}, 0, 0, [pk](int idx) {
        if (idx == 0 || !S().core) return;
        tc::Friend g;
        if (!friend_by_pk(pk, &g)) return;
        S().core->remove_friend(g.id);
        S().core->save();
        if (S().aliases) S().aliases->set(pk, "");
        if (idx == 2 && S().hist) S().hist->remove(pk);
        for (View *o : std::set<View *>(S().views))
            if (o->pk == pk) o->panel->open_chat("");   // its open chat: back to the contacts
        refresh_contacts();
    });
}

void contact_clear(GtkWindow *w, const std::string &pk) {
    fileops::ask(w, "Clear history", "Delete the whole conversation with this contact from the history?\n"
                 "Received files stay where they are.", {"Cancel", "Clear"}, 0, 0, [pk](int idx) {
        if (idx != 1 || !S().hist) return;
        S().hist->remove(pk);
        for (View *o : std::set<View *>(S().views))
            if (o->pk == pk) rebuild(o);
        refresh_contacts();
    });
}

struct ContactMenuItem { const char *label; void (*run)(View *, const std::string &pk); };
const ContactMenuItem kContactMenu[] = {
    {"Open chat", [](View *v, const std::string &pk) { v->panel->open_chat(pk); }},
    {"Rename…", [](View *v, const std::string &pk) { contact_rename(window_of(v->root), pk); }},
    {"Copy public key", [](View *v, const std::string &pk) {
        gdk_clipboard_set_text(gtk_widget_get_clipboard(v->root), pk.c_str());
    }},
    {"Contact info…", [](View *v, const std::string &pk) { contact_info(window_of(v->root), pk); }},
    {"Clear history…", [](View *v, const std::string &pk) { contact_clear(window_of(v->root), pk); }},
    {"Remove contact…", [](View *v, const std::string &pk) { contact_remove(window_of(v->root), pk); }},
};

void on_contact_menu(GtkGestureClick *g, int, double x, double y, gpointer p) {
    auto *v = static_cast<View *>(p);
    GtkListBoxRow *row = gtk_list_box_get_row_at_y(GTK_LIST_BOX(v->list), static_cast<int>(y));
    const char *pk = row ? static_cast<const char *>(g_object_get_data(G_OBJECT(row), "pk")) : nullptr;
    if (!pk) return;
    gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED);
    gtk_list_box_select_row(GTK_LIST_BOX(v->list), row);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *pop = gtk_popover_new();
    for (guint i = 0; i < G_N_ELEMENTS(kContactMenu); ++i) {
        GtkWidget *b = gtk_button_new_with_label(kContactMenu[i].label);
        gtk_widget_add_css_class(b, "flat");
        if (GtkWidget *l = gtk_button_get_child(GTK_BUTTON(b)); l && GTK_IS_LABEL(l)) gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
        g_object_set_data(G_OBJECT(b), "item", GUINT_TO_POINTER(i));
        g_object_set_data_full(G_OBJECT(b), "pk", g_strdup(pk), g_free);
        g_object_set_data(G_OBJECT(b), "pop", pop);
        g_signal_connect(b, "clicked", G_CALLBACK(+[](GtkButton *btn, gpointer vp) {
            auto *v = static_cast<View *>(vp);
            guint i = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(btn), "item"));
            std::string pk = static_cast<const char *>(g_object_get_data(G_OBJECT(btn), "pk"));
            gtk_popover_popdown(GTK_POPOVER(g_object_get_data(G_OBJECT(btn), "pop")));
            if (i < G_N_ELEMENTS(kContactMenu)) kContactMenu[i].run(v, pk);
        }), v);
        gtk_box_append(GTK_BOX(box), b);
    }
    gtk_popover_set_child(GTK_POPOVER(pop), box);
    gtk_popover_set_has_arrow(GTK_POPOVER(pop), FALSE);
    gtk_widget_set_halign(pop, GTK_ALIGN_START);
    // the menu hangs on the box round the list: a list box with a child that is no row never ends its own destruction
    graphene_point_t in{static_cast<float>(x), static_cast<float>(y)}, out;
    if (!v->body || !gtk_widget_compute_point(v->list, v->body, &in, &out)) {
        g_object_ref_sink(pop);
        g_object_unref(pop);
        return;
    }
    gtk_widget_set_parent(pop, v->body);
    GdkRectangle at{static_cast<int>(out.x), static_cast<int>(out.y), 1, 1};
    gtk_popover_set_pointing_to(GTK_POPOVER(pop), &at);
    g_signal_connect(pop, "closed", G_CALLBACK(+[](GtkPopover *pp, gpointer) {
        g_idle_add_once([](gpointer w) {
            gtk_widget_unparent(GTK_WIDGET(w));
            g_object_unref(w);
        }, g_object_ref(pp));
    }), nullptr);
    gtk_popover_popup(GTK_POPOVER(pop));
}

void on_previews_toggled(GtkCheckButton *b, gpointer) {
    if (!S().settings) return;
    S().settings->set_link_previews(gtk_check_button_get_active(b));
    for (View *o : std::set<View *>(S().views))       // the open chats show (or hide) the cards
        if (!o->pk.empty()) rebuild(o);
}

void build_contacts(View *v) {
    // the head: where the lister has its path line, as high as it (measured when shown)
    GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_add_css_class(head, "tox-head");
    gtk_widget_add_css_class(head, "tox-lhead");
    v->av_slot = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_valign(v->av_slot, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(head), v->av_slot);
    GtkWidget *title = label("Tox", "tox-lname");
    gtk_box_append(GTK_BOX(head), title);
    v->self_line = label("", "tox-dim");
    gtk_label_set_ellipsize(GTK_LABEL(v->self_line), PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(v->self_line, TRUE);
    gtk_box_append(GTK_BOX(head), v->self_line);
    // the own avatar, "Tox" and the own name: a click opens the profile (name, status, state, avatar) in Settings
    for (GtkWidget *w : {v->av_slot, title, v->self_line}) {
        gtk_widget_set_cursor_from_name(w, "pointer");
        gtk_widget_set_tooltip_text(w, "Your profile: name, status message, state, avatar (Settings → Services → Tox)");
        GtkGesture *click = gtk_gesture_click_new();
        g_signal_connect(click, "released", G_CALLBACK(+[](GtkGestureClick *, int, double, double, gpointer) {
            if (g_profile_opener) g_profile_opener();
        }), nullptr);
        gtk_widget_add_controller(w, GTK_EVENT_CONTROLLER(click));
    }
    GtkWidget *copy = icon_button("copy", "Copy my Tox ID", "My Tox ID");
    gtk_widget_add_css_class(copy, "flat");
    g_signal_connect(copy, "clicked", G_CALLBACK(on_copy_id), nullptr);
    gtk_box_append(GTK_BOX(head), copy);
    GtkWidget *qr = icon_button("qrcode", "My Tox ID as a QR code (to scan with the phone)");
    gtk_widget_add_css_class(qr, "flat");
    g_signal_connect(qr, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer) { show_qr(window_of(GTK_WIDGET(b))); }), nullptr);
    gtk_box_append(GTK_BOX(head), qr);
    GtkWidget *lp = gtk_check_button_new_with_label("Link previews");
    gtk_widget_set_tooltip_text(lp, "Show a preview (title, picture) of links in messages.\n"
                                    "The web site then sees your IP address.");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(lp), S().settings && S().settings->link_previews());
    gtk_widget_set_valign(lp, GTK_ALIGN_CENTER);
    g_signal_connect(lp, "toggled", G_CALLBACK(on_previews_toggled), nullptr);
    gtk_box_append(GTK_BOX(head), lp);
    GtkWidget *add = icon_button("user-plus", "Add a contact by its Tox ID");
    gtk_widget_add_css_class(add, "flat");
    g_signal_connect(add, "clicked", G_CALLBACK(on_add), nullptr);
    gtk_box_append(GTK_BOX(head), add);
    gtk_box_append(GTK_BOX(head), header_button("folder", "Close the contacts: this tab shows a folder again", G_CALLBACK(on_folder), v));
    g_signal_connect(head, "map", G_CALLBACK(+[](GtkWidget *w, gpointer p) {
        auto *v = static_cast<View *>(p);
        if (v->panel) gtk_widget_set_size_request(w, -1, v->panel->path_row_height());
    }), v);
    v->head = head;
    gtk_box_set_spacing(GTK_BOX(v->root), 4);            // the gap between the rows of the lister
    gtk_box_append(GTK_BOX(v->root), head);

    // the body: the sort bar, friend requests and the contacts in one block (like the lister's header and rows)
    v->body = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_vexpand(v->body, TRUE);
    gtk_box_append(GTK_BOX(v->body), contact_sort_bar());
    v->reqs = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_append(GTK_BOX(v->body), v->reqs);
    v->list = gtk_list_box_new();
    gtk_widget_add_css_class(v->list, "tox-list");
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(v->list), TRUE);
    g_signal_connect(v->list, "row-activated", G_CALLBACK(on_contact), v);
    {   // the menu of a contact: right click; Delete on a selected contact removes it (asks first)
        GtkGesture *rc = gtk_gesture_click_new();
        gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(rc), GDK_BUTTON_SECONDARY);
        g_signal_connect(rc, "pressed", G_CALLBACK(on_contact_menu), v);
        gtk_widget_add_controller(v->list, GTK_EVENT_CONTROLLER(rc));
        GtkEventController *kc = gtk_event_controller_key_new();
        g_signal_connect(kc, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey *, guint kv, guint, GdkModifierType,
                                                           gpointer p) -> gboolean {
            auto *v = static_cast<View *>(p);
            if (kv != GDK_KEY_Delete && kv != GDK_KEY_KP_Delete) return FALSE;
            GtkListBoxRow *row = gtk_list_box_get_selected_row(GTK_LIST_BOX(v->list));
            const char *pk = row ? static_cast<const char *>(g_object_get_data(G_OBJECT(row), "pk")) : nullptr;
            if (!pk) return FALSE;
            contact_remove(window_of(v->root), pk);
            return TRUE;
        }), v);
        gtk_widget_add_controller(v->list, kc);
    }
    GtkWidget *sw = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), v->list);
    gtk_widget_set_vexpand(sw, TRUE);
    gtk_box_append(GTK_BOX(v->body), sw);
    gtk_box_append(GTK_BOX(v->root), v->body);

    // the status line, like the lister's
    v->status = gtk_label_new("");
    gtk_widget_add_css_class(v->status, "pane-status");
    gtk_label_set_xalign(GTK_LABEL(v->status), 0.5f);
    gtk_widget_set_hexpand(v->status, TRUE);
    gtk_label_set_ellipsize(GTK_LABEL(v->status), PANGO_ELLIPSIZE_END);
    gtk_label_set_width_chars(GTK_LABEL(v->status), 1);
    gtk_widget_set_margin_start(v->status, 6);
    gtk_widget_set_margin_end(v->status, 6);
    gtk_box_append(GTK_BOX(v->root), v->status);
    arrange_contacts(v);

    g_object_set_data(G_OBJECT(v->root), "focus", v->list);
    v->panel->set_chat_title("Tox");
    fill_contacts(v);
}

void refresh_contacts() {
    if (!S().core) return;
    for (View *v : S().views)
        if (v->pk.empty()) fill_contacts(v);
}

void on_retry(GtkButton *, gpointer vp) {
    auto *v = static_cast<View *>(vp);
    if (start(window_of(v->root)))
        for (View *o : std::set<View *>(S().views)) rebuild(o);
    else
        rebuild(v);
}

// The content of a view by the state of Tox: not running (why + "Try again"), contacts or a conversation.
void rebuild(View *v) {
    while (GtkWidget *c = gtk_widget_get_first_child(v->root)) gtk_box_remove(GTK_BOX(v->root), c);
    v->list = v->self_line = v->reqs = v->title = v->sub = v->call_btn = v->msgs = v->scroller = v->typing = v->entry = nullptr;
    v->head = v->body = v->status = v->strip = v->strip_btns = nullptr;
    v->chat_status = v->chat_in = nullptr;
    v->chat_count = 0;
    v->strip_col = nullptr;
    gtk_box_set_spacing(GTK_BOX(v->root), 0);           // the conversation has no gaps (the contacts: 4, like the lister)
    v->av_slot = nullptr;
    v->xfer.clear();
    v->ticks.clear();
    g_object_set_data(G_OBJECT(v->root), "focus", nullptr);
    if (!S().core && !S().asking && !S().offer.empty()) {
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
        gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
        gtk_widget_set_vexpand(box, TRUE);
        GtkWidget *l = label("Tox profiles of other Tox programs were found on this computer. OpusFM can take one "
                             "(a copy: the same Tox ID and contacts; the history stays in that program), or make "
                             "a new profile. A profile locked with a password asks for it.", nullptr, 0.5f);
        gtk_label_set_wrap(GTK_LABEL(l), TRUE);
        gtk_label_set_max_width_chars(GTK_LABEL(l), 70);
        gtk_box_append(GTK_BOX(box), l);
        for (size_t i = 0; i < S().offer.size(); ++i) {
            GtkWidget *b = gtk_button_new_with_label(("Use the profile of " + S().offer[i].client).c_str());
            gtk_widget_set_tooltip_text(b, S().offer[i].path.c_str());
            gtk_widget_set_halign(b, GTK_ALIGN_CENTER);
            g_object_set_data(G_OBJECT(b), "idx", GSIZE_TO_POINTER(i));
            g_signal_connect(b, "clicked", G_CALLBACK(+[](GtkButton *btn, gpointer vp) {
                auto *v = static_cast<View *>(vp);
                Svc &s = S();
                size_t i = GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(btn), "idx"));
                if (i >= s.offer.size()) return;
                Svc::Foreign f = s.offer[i];
                g_mkdir_with_parents(s.dir.c_str(), 0700);
                GFile *from = g_file_new_for_path(f.path.c_str());
                GFile *to = g_file_new_for_path((s.dir + "/profile.tox").c_str());
                GError *e = nullptr;
                bool ok = g_file_copy(from, to, G_FILE_COPY_NONE, nullptr, nullptr, nullptr, &e);
                g_object_unref(from);
                g_object_unref(to);
                if (!ok) {
                    fileops::show_message(window_of(v->root), "Tox", std::string("Cannot copy the profile: ") + (e ? e->message : "?"));
                    if (e) g_error_free(e);
                    return;
                }
                g_chmod((s.dir + "/profile.tox").c_str(), 0600);
                std::string mark = f.proc + "\t" + (f.proc == "qtox" ? "qTox" : f.client) + "\n";
                g_file_set_contents((s.dir + "/imported_from").c_str(), mark.c_str(), -1, nullptr);
                s.offer.clear();
                on_retry(nullptr, v);
            }), v);
            gtk_box_append(GTK_BOX(box), b);
        }
        GtkWidget *nb = gtk_button_new_with_label("Make a new profile");
        gtk_widget_set_halign(nb, GTK_ALIGN_CENTER);
        g_signal_connect(nb, "clicked", G_CALLBACK(+[](GtkButton *, gpointer vp) {
            S().want_new = true;
            S().offer.clear();
            on_retry(nullptr, static_cast<View *>(vp));
        }), v);
        gtk_box_append(GTK_BOX(box), nb);
        gtk_box_append(GTK_BOX(v->root), box);
        v->panel->set_chat_title("Tox");
        return;
    }
    if (!S().core) {
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
        gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
        gtk_widget_set_vexpand(box, TRUE);
        GtkWidget *l = label(S().asking ? "Waiting for the password of the Tox profile…"
                                        : S().error.empty() ? "Tox is not running." : S().error, nullptr, 0.5f);
        gtk_label_set_wrap(GTK_LABEL(l), TRUE);
        gtk_box_append(GTK_BOX(box), l);
        GtkWidget *b = gtk_button_new_with_label("Try again");
        gtk_widget_set_halign(b, GTK_ALIGN_CENTER);
        g_signal_connect(b, "clicked", G_CALLBACK(on_retry), v);
        gtk_box_append(GTK_BOX(box), b);
        gtk_box_append(GTK_BOX(v->root), box);
        v->panel->set_chat_title("Tox");
        return;
    }
    if (v->pk.empty()) build_contacts(v);
    else build_chat(v);
}

// ---- events from Tox ---------------------------------------------------------------------------------

// A line from the contact into its conversation (a message, a missed call): stored, shown, counted as unread and
// announced when the conversation is not in sight.
void incoming_line(uint32_t id, const std::string &text, bool missed_call = false) {
    Svc &s = S();
    tc::HistoryEntry e;
    e.ts = static_cast<int64_t>(time(nullptr));
    e.text = text;
    if (missed_call) e.kind = tc::HistoryEntry::Kind::Call;
    std::string pk = pk_of(id);
    s.hist->append(pk, e);
    s.typing[id] = false;
    for (View *v : s.views)
        if (v->pk == pk && v->msgs) {
            append(v, bubble(v, e));
            gtk_widget_set_visible(v->typing, FALSE);
            update_header(v);
        }
    if (!watching(id)) {
        s.unread[id]++;
        const std::string name = name_of(s.core->friend_info(id));
        if (missed_call) notify("tox-call-missed", "Tox: missed call", name);
        else notify("tox-msg-" + std::to_string(id), name, e.text);
    }
    refresh_contacts();
}

void on_message(uint32_t id, const std::string &text) {
    incoming_line(id, text);
}

void on_receipt(uint32_t id, uint32_t receipt) {
    Svc &s = S();
    auto it = s.receipt_to_mid.find({id, receipt});
    if (it == s.receipt_to_mid.end()) return;
    uint64_t mid = it->second;
    s.receipt_to_mid.erase(it);
    s.hist->mark_delivered(pk_of(id), mid);
    for (View *v : s.views) {
        auto t = v->ticks.find(mid);
        if (t == v->ticks.end()) continue;
        std::string txt = gtk_label_get_text(GTK_LABEL(t->second));
        if (txt.find("✓") == std::string::npos) txt += "  ✓";   // delivered: the one tick
        gtk_label_set_text(GTK_LABEL(t->second), txt.c_str());
        v->ticks.erase(t);
    }
}

void on_typing(uint32_t id, bool typing) {
    S().typing[id] = typing;
    std::string pk = pk_of(id);
    for (View *v : S().views)
        if (v->pk == pk && v->typing) gtk_widget_set_visible(v->typing, typing);
    refresh_contacts();
}

void on_transfer(const tc::Transfer &t) {
    Svc &s = S();
    tc::HistoryEntry e;
    e.ts = static_cast<int64_t>(time(nullptr));
    e.outgoing = t.outgoing;
    e.kind = t.image ? tc::HistoryEntry::Kind::Image : tc::HistoryEntry::Kind::File;
    e.text = t.name;
    e.path = t.path;
    e.size = t.size;
    e.note = t.note;
    e.file_state = t.state == tc::Transfer::State::Failed     ? tc::HistoryEntry::FileState::Failed
                   : t.state == tc::Transfer::State::Canceled ? tc::HistoryEntry::FileState::Canceled
                                                              : tc::HistoryEntry::FileState::Ok;
    bool running = t.state == tc::Transfer::State::Running;
    if (!running) s.hist->append(t.pk_hex, e);           // the end of a transfer goes to the history
    for (View *v : s.views) {
        if (v->pk != t.pk_hex || !v->msgs) continue;
        GtkWidget *fresh = bubble(v, e, t.uid, t.done, running);
        auto old = v->xfer.find(t.uid);
        if (old != v->xfer.end()) {
            gtk_box_insert_child_after(GTK_BOX(v->msgs), fresh, old->second);
            gtk_box_remove(GTK_BOX(v->msgs), old->second);
        } else {
            append(v, fresh);
        }
        if (running) v->xfer[t.uid] = fresh;
        else v->xfer.erase(t.uid);
    }
    if (!running && !t.outgoing && t.state == tc::Transfer::State::Finished && !watching(t.friend_id)) {
        s.unread[t.friend_id]++;
        notify("tox-file-" + std::to_string(t.uid), name_of(s.core->friend_info(t.friend_id)), "File: " + t.name);
        refresh_contacts();
    }
}

// ---- the call strip ---------------------------------------------------------------------------------

std::string elapsed() {
    int64_t secs = (g_get_monotonic_time() / 1000 - S().call_started_ms) / 1000;
    char buf[16];
    g_snprintf(buf, sizeof buf, "%02d:%02d", static_cast<int>(secs / 60), static_cast<int>(secs % 60));
    return buf;
}

void stop_call_timers() {
    Svc &s = S();
    if (s.clock) { g_source_remove(s.clock); s.clock = 0; }
    if (s.pump) { g_source_remove(s.pump); s.pump = 0; }
}

void on_answer(GtkButton *, gpointer) {
    S().local_action = true;
    std::string err = S().core->call_answer();
    if (!err.empty()) notify("tox-call-err", "Tox call", err);
}
void on_hangup(GtkButton *, gpointer) {
    S().local_action = true;
    S().core->call_hangup();
}
void rebuild_bar();
void on_mute(GtkButton *, gpointer) {
    S().audio->set_muted(!S().audio->muted());
    g_idle_add_once([](gpointer) { rebuild_bar(); }, nullptr);   // the button shows the new state (built anew)
}

bool g_bar_shown = true;                           // Settings: the call bar shown during a call

void rebuild_bar() {
    Svc &s = S();
    if (!s.bar) return;
    while (GtkWidget *c = gtk_widget_get_first_child(s.bar)) gtk_box_remove(GTK_BOX(s.bar), c);
    s.clock_label = nullptr;
    tc::CallState st = s.core ? s.core->call_state() : tc::CallState::Idle;
    gtk_widget_set_visible(s.bar, st != tc::CallState::Idle && g_bar_shown);
    for (View *v : s.views) update_strip(v);             // the strips of the conversations show the call too
    if (st == tc::CallState::Idle) return;
    if (st == tc::CallState::Active) gtk_widget_remove_css_class(s.bar, "ringing");
    else gtk_widget_add_css_class(s.bar, "ringing");
    tc::Friend f = s.core->friend_info(static_cast<uint32_t>(s.core->call_friend()));
    gtk_box_append(GTK_BOX(s.bar), make_avatar(f.pk_hex, name_of(f), 28, false));
    GtkWidget *nm = label(name_of(f), "tox-title");
    gtk_box_append(GTK_BOX(s.bar), nm);
    s.clock_label = label(st == tc::CallState::Incoming ? "incoming call…" : st == tc::CallState::Outgoing ? "calling…" : elapsed(), "tox-dim");
    gtk_widget_set_hexpand(s.clock_label, TRUE);
    gtk_box_append(GTK_BOX(s.bar), s.clock_label);
    auto btn = [&](const char *ic, const char *t, GCallback cb, const char *css) {
        GtkWidget *b = icon_button(ic, t, t);
        if (css) gtk_widget_add_css_class(b, css);
        g_signal_connect(b, "clicked", cb, nullptr);
        gtk_box_append(GTK_BOX(s.bar), b);
    };
    if (st == tc::CallState::Incoming) {
        btn("call-end", "Decline", G_CALLBACK(on_hangup), "destructive-action");
        btn("call", "Answer", G_CALLBACK(on_answer), "suggested-action");
    } else if (st == tc::CallState::Outgoing) {
        btn("call-end", "Cancel", G_CALLBACK(on_hangup), "destructive-action");
    } else {
        btn(s.audio->muted() ? "mic-off" : "mic", s.audio->muted() ? "Muted" : "Mute", G_CALLBACK(on_mute), nullptr);
        btn("call-end", "Hang up", G_CALLBACK(on_hangup), "destructive-action");
    }
}

void on_call_changed() {
    Svc &s = S();
    tc::CallState st = s.core->call_state();
    if (st == s.prev) return;
    tc::CallState prev = s.prev;
    s.prev = st;
    switch (st) {
    case tc::CallState::Incoming: {
        s.local_action = false;
        s.ringing = s.core->call_friend();
        s.audio->start_ring();
        if (s.raise) s.raise();
        notify("tox-call", name_of(s.core->friend_info(static_cast<uint32_t>(s.core->call_friend()))),
               "Incoming voice call (OpusFM)", true);
        break;
    }
    case tc::CallState::Outgoing:
        s.audio->start_ring();                       // the ringing tone
        break;
    case tc::CallState::Active: {
        s.audio->stop_ring();
        if (GApplication *app = g_application_get_default()) g_application_withdraw_notification(app, "tox-call");
        s.call_started_ms = g_get_monotonic_time() / 1000;
        std::string err = s.audio->start();
        if (!err.empty()) notify("tox-call-err", "Tox call: sound", err);
        stop_call_timers();
        s.clock = g_timeout_add_seconds(1, [](gpointer) -> gboolean {
            if (S().clock_label) gtk_label_set_text(GTK_LABEL(S().clock_label), elapsed().c_str());
            for (View *v : S().views) update_strip(v);
            return G_SOURCE_CONTINUE;
        }, nullptr);
        s.pump = g_timeout_add(10, [](gpointer) -> gboolean {        // the microphone → Tox
            int16_t buf[tc::kAudioFrame];
            while (S().audio->pop_frame(buf)) S().core->call_send_audio(buf, tc::kAudioFrame);
            return G_SOURCE_CONTINUE;
        }, nullptr);
        break;
    }
    case tc::CallState::Idle:
        s.audio->stop_ring();
        s.audio->stop();
        stop_call_timers();
        if (GApplication *app = g_application_get_default()) g_application_withdraw_notification(app, "tox-call");
        if (prev == tc::CallState::Incoming && !s.local_action && s.ringing >= 0)   // also kept in the conversation
            incoming_line(static_cast<uint32_t>(s.ringing), "Missed call", true);
        s.ringing = -1;
        s.local_action = false;
        break;
    }
    rebuild_bar();
    for (View *v : s.views) update_header(v);
}

}  // namespace

bool available() { return true; }

void setup(std::function<void(FilePanel *, const std::string &)> reveal, std::function<void()> raise) {
    S().reveal = std::move(reveal);
    S().raise = std::move(raise);
}

void set_profile_opener(std::function<void()> open) { g_profile_opener = std::move(open); }

void set_received(const std::string &dir, bool per_contact) {
    g_recv_dir = dir;
    g_recv_per_contact = per_contact;
}

bool profile(std::string *name, std::string *status, int *presence) {
    Svc &s = S();
    if (!s.core) return false;
    *name = s.core->name();
    *status = s.core->status_message();
    *presence = static_cast<int>(s.core->presence());
    return true;
}

std::string set_profile(const std::string &name, const std::string &status, int presence) {
    Svc &s = S();
    if (!s.core) return "Tox is not running: open the Tox tab first.";
    s.core->set_name(name);
    s.core->set_status_message(status);
    s.core->set_presence(presence == 1 ? tc::Presence::Away : presence == 2 ? tc::Presence::Busy : tc::Presence::Online);
    s.core->save();
    refresh_contacts();                               // the head of the contacts shows it
    return "";
}

std::string set_avatar(const std::string &path) {
    Svc &s = S();
    if (!s.core) return "Tox is not running: open the Tox tab first.";
    std::string err = s.core->set_self_avatar(path);
    if (err.empty()) { s.core->save(); refresh_contacts(); }
    return err;
}

void set_call_bar_shown(bool on) {
    g_bar_shown = on;
    rebuild_bar();
}

GtkWidget *call_bar() {
    ensure_css();
    Svc &s = S();
    if (!s.bar) {
        s.bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
        gtk_widget_add_css_class(s.bar, "tox-call");
        gtk_widget_set_visible(s.bar, FALSE);
    }
    return s.bar;
}

GtkWidget *create(FilePanel *panel, const std::string &pk) {
    ensure_css();
    auto *v = new View;
    v->panel = panel;
    v->pk = pk;
    v->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(v->root, "tox-pane");
    S().views.insert(v);
    g_signal_connect(v->root, "destroy", G_CALLBACK(+[](GtkWidget *, gpointer p) {
        auto *vv = static_cast<View *>(p);
        if (vv->typing_off) g_source_remove(vv->typing_off);
        S().views.erase(vv);
        delete vv;
    }), v);
    // When a chat is looked at, its unread messages are read.
    g_signal_connect(v->root, "map", G_CALLBACK(+[](GtkWidget *, gpointer p) {
        auto *vv = static_cast<View *>(p);
        tc::Friend f;
        if (!vv->pk.empty() && friend_by_pk(vv->pk, &f) && S().unread[f.id]) {
            S().unread[f.id] = 0;
            refresh_contacts();
        }
    }), v);
    // the frame of the active panel while it shows Tox: green (a module, not the file manager; Claude: its colour)
    auto mark = +[](GtkWidget *w, bool on) {
        for (GtkWidget *a = gtk_widget_get_parent(w); a; a = gtk_widget_get_parent(a))
            if (gtk_widget_has_css_class(a, "pane")) {
                if (on) gtk_widget_add_css_class(a, "tox-module");
                else gtk_widget_remove_css_class(a, "tox-module");
                return;
            }
    };
    static void (*mark_fn)(GtkWidget *, bool) = mark;
    g_signal_connect(v->root, "map", G_CALLBACK(+[](GtkWidget *w, gpointer) { mark_fn(w, true); }), nullptr);
    g_signal_connect(v->root, "unmap", G_CALLBACK(+[](GtkWidget *w, gpointer) { mark_fn(w, false); }), nullptr);
    start(window_of(panel->widget()));
    rebuild(v);
    return v->root;
}

void send_files(FilePanel *chat, const std::vector<std::string> &paths, GtkWindow *parent) {
    Svc &s = S();
    if (!s.core) { fileops::show_message(parent, "Tox", s.error.empty() ? "Tox is not running." : s.error); return; }
    tc::Friend f;
    if (chat->chat_pk().empty() || !friend_by_pk(chat->chat_pk(), &f)) {
        fileops::show_message(parent, "Tox", "Open a conversation in that tab first (click a contact), then copy into it.");
        return;
    }
    std::string why;
    int sent = 0, skipped = 0;
    for (const std::string &p : paths) {
        if (g_file_test(p.c_str(), G_FILE_TEST_IS_DIR)) { ++skipped; continue; }
        tc::Transfer t;
        std::string err = s.core->send_file(f.id, p, &t);
        if (err.empty()) ++sent;
        else if (why.empty()) {
            gchar *b = g_path_get_basename(p.c_str());
            why = std::string(b) + ": " + err;
            g_free(b);
        }
    }
    if (!why.empty() || skipped) {
        std::string msg = sent ? std::to_string(sent) + " file(s) sent.\n" : std::string();   // "0 sent" says nothing
        if (!why.empty()) msg += why + "\n";
        if (skipped) msg += "Folders are not sent (pack them first).";
        while (!msg.empty() && msg.back() == '\n') msg.pop_back();
        fileops::show_message(parent, "Tox: " + name_of(f), msg);
    }
}

}  // namespace toxpane

#endif  // HAVE_TOX
