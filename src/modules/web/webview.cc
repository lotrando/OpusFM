// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "webview.hh"
#include "dlgframe.hh"
#include "winsize.hh"
#include "filepanel.hh"
#include "debuglog.hh"

#include <algorithm>
#include <cstring>
#include <ctime>
#include <glib/gstdio.h>
#include <string>
#include <vector>

#ifdef HAVE_WEBKIT
#include <webkit/webkit.h>
#include <libsoup/soup.h>
#include <map>
#endif

// The freeze of report #23: Hyprland (0.54) leaves a window "suspended" (= not seen by anybody) when its monitor
// disconnects and comes back, also while the user works in it; WebKit then draws no page of the window. So WebKit,
// which asks through this function of GTK, gets ours (the program's symbols win over those of the libraries): never
// suspended. A window that is really not seen draws nothing anyway: it gets no frames from the compositor.
extern "C" __attribute__((visibility("default"), used)) GdkToplevelState gdk_toplevel_get_state(GdkToplevel *t) {
    GdkToplevelState st{};
    g_object_get(t, "state", &st, nullptr);
    return static_cast<GdkToplevelState>(st & ~GDK_TOPLEVEL_STATE_SUSPENDED);
}

namespace webview {

bool is_html(const std::string &path) {
    const char *dot = std::strrchr(path.c_str(), '.');
    if (!dot) return false;
    return g_ascii_strcasecmp(dot, ".html") == 0 || g_ascii_strcasecmp(dot, ".htm") == 0 ||
           g_ascii_strcasecmp(dot, ".xhtml") == 0;
}

bool is_web(const std::string &pk) {
    return pk == kPrefix || pk.rfind(std::string(kPrefix) + ":", 0) == 0;
}

std::string pk_for(const std::string &address) {
    return address.empty() ? std::string(kPrefix) : std::string(kPrefix) + ":" + address;
}

#ifndef HAVE_WEBKIT

bool available() { return false; }
void open(GtkWindow *, const std::string &) {}
GtkWidget *widget() { return nullptr; }
GtkWidget *create(FilePanel *, const std::string &) { return nullptr; }
void clear_data(std::function<void(bool)> done) { if (done) done(false); }
void set_adblock(bool, const std::vector<std::string> &) {}
void set_force_dark(bool) {}
void on_magnet(std::function<void(const std::string &)>) {}
std::string adblock_state() { return "This OpusFM was built without WebKitGTK."; }
void load(GtkWidget *, const std::string &, std::function<void()>) {}

#else

namespace {

std::function<void(const std::string &)> g_magnet;

// A magnet link: to Transmission (main), not to the system and not into the page.
bool take_magnet(WebKitPolicyDecision *d, const char *uri) {
    if (!uri || !g_str_has_prefix(uri, "magnet:") || !g_magnet) return false;
    g_magnet(uri);
    webkit_policy_decision_ignore(d);
    return true;
}

// Pages of the local disk stay in the view; http(s), mailto and the rest go to the system.
gboolean on_policy(WebKitWebView *, WebKitPolicyDecision *d, WebKitPolicyDecisionType type, gpointer) {
    if (type != WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION && type != WEBKIT_POLICY_DECISION_TYPE_NEW_WINDOW_ACTION)
        return FALSE;
    WebKitNavigationAction *a = webkit_navigation_policy_decision_get_navigation_action(WEBKIT_NAVIGATION_POLICY_DECISION(d));
    const char *uri = webkit_uri_request_get_uri(webkit_navigation_action_get_request(a));
    if (!uri) return FALSE;
    if (take_magnet(d, uri)) return TRUE;
    bool local = g_str_has_prefix(uri, "file:") || g_str_has_prefix(uri, "about:") || g_str_has_prefix(uri, "data:");
    if (local && type == WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION) return FALSE;    // follow it here
    if (!local) g_app_info_launch_default_for_uri(uri, nullptr, nullptr);
    webkit_policy_decision_ignore(d);
    return TRUE;
}

// Dark pages (prefers-color-scheme: dark) when the system is dark: WebKit asks GTK, and plain GTK 4 does not
// know the desktop's color-scheme. Dark = color-scheme 'prefer-dark' (gsettings) or a theme named "…dark".
// OpusFM's own look stays: the theme is dark already in both cases.
void follow_dark_mode() {
    bool dark = false;
    if (GSettingsSchemaSource *src = g_settings_schema_source_get_default())
        if (GSettingsSchema *sc = g_settings_schema_source_lookup(src, "org.gnome.desktop.interface", TRUE)) {
            if (g_settings_schema_has_key(sc, "color-scheme")) {
                GSettings *gs = g_settings_new("org.gnome.desktop.interface");
                gchar *v = g_settings_get_string(gs, "color-scheme");
                dark = v && std::strcmp(v, "prefer-dark") == 0;
                g_free(v);
                g_object_unref(gs);
            }
            g_settings_schema_unref(sc);
        }
    GtkSettings *st = gtk_settings_get_default();
    if (!st) return;
    if (!dark) {
        gchar *theme = nullptr;
        g_object_get(st, "gtk-theme-name", &theme, nullptr);
        if (theme) {
            gchar *low = g_ascii_strdown(theme, -1);
            dark = std::strstr(low, "dark") != nullptr;
            g_free(low);
            g_free(theme);
        }
    }
    if (!dark) return;
    g_object_set(st, "gtk-application-prefer-dark-theme", TRUE, nullptr);
    // GTK 4.20+: the newer setting (GTK_INTERFACE_COLOR_SCHEME_DARK = 2), which newer WebKit may read instead
    if (g_object_class_find_property(G_OBJECT_GET_CLASS(st), "gtk-interface-color-scheme"))
        g_object_set(st, "gtk-interface-color-scheme", 2, nullptr);
}

// The one session of OpusFM: kept on the disk, so logins stay after a restart. After WebKit has broken down
// (g_broken: a web process crashed or hung, e.g. after a suspend) and no web view is open any more, the next view
// gets a new session (the old one may hold a dead network process); logins stay, the cookies are on the disk.
WebKitNetworkSession *g_session = nullptr;
bool g_broken = false;

WebKitNetworkSession *session() {
    WebKitNetworkSession *&s = g_session;
    if (s) return s;
    follow_dark_mode();
    // The web process sandbox sees only the opened .html file itself: the videos, pictures and sounds next to a
    // local page could not be read ("Resource not found", a black video). The home and the mounted disks, read
    // only; allowed once, before the first web process starts.
    static bool sandbox_paths = false;
    if (!sandbox_paths) {
        sandbox_paths = true;
        WebKitWebContext *ctx = webkit_web_context_get_default();
        for (const char *p : {g_get_home_dir(), "/media", "/run/media", "/mnt"})
            if (p && g_file_test(p, G_FILE_TEST_IS_DIR) && strcmp(p, "/") != 0)
                webkit_web_context_add_path_to_sandbox(ctx, p, TRUE);
    }
    gchar *data = g_build_filename(g_get_user_data_dir(), "opusfm", "web", nullptr);
    gchar *cache = g_build_filename(g_get_user_cache_dir(), "opusfm", "web", nullptr);
    g_mkdir_with_parents(data, 0700);
    g_mkdir_with_parents(cache, 0700);
    s = webkit_network_session_new(data, cache);
    gchar *cookies = g_build_filename(data, "cookies.sqlite", nullptr);
    WebKitCookieManager *cm = webkit_network_session_get_cookie_manager(s);
    webkit_cookie_manager_set_persistent_storage(cm, cookies, WEBKIT_COOKIE_PERSISTENT_STORAGE_SQLITE);
    webkit_cookie_manager_set_accept_policy(cm, WEBKIT_COOKIE_POLICY_ACCEPT_NO_THIRD_PARTY);
    g_free(cookies);
    g_free(data);
    g_free(cache);
    return s;
}

// ---- blocking of ads (content filters)

struct Adblock {
    bool on = true;
    std::vector<std::string> urls;
    int gen = 0;                                        // results of an older setting are dropped
    std::map<std::string, WebKitUserContentFilter *> filters;   // url -> the compiled list
    std::string error;
    WebKitUserContentFilterStore *store = nullptr;
    SoupSession *soup = nullptr;
    std::vector<GtkWidget *> views;                     // every live web view gets the filters
};
Adblock g_ab;

std::string filters_dir() {
    gchar *d = g_build_filename(g_get_user_data_dir(), "opusfm", "web", "filters", nullptr);
    std::string s = d;
    g_free(d);
    g_mkdir_with_parents(s.c_str(), 0700);
    return s;
}

std::string list_id(const std::string &url) {
    gchar *h = g_compute_checksum_for_string(G_CHECKSUM_SHA1, url.c_str(), -1);
    std::string s = std::string("list-") + h;
    g_free(h);
    return s;
}

bool g_force_dark = false;

const char *kDarkCss =
    "html { filter: invert(1) hue-rotate(180deg) !important; background: #fff !important; }"
    "img, video, picture, canvas, iframe, embed, object, svg image,"
    " [style*='background-image'] { filter: invert(1) hue-rotate(180deg) !important; }";

void apply_dark(GtkWidget *wv) {
    WebKitUserContentManager *m = webkit_web_view_get_user_content_manager(WEBKIT_WEB_VIEW(wv));
    webkit_user_content_manager_remove_all_style_sheets(m);
    if (!g_force_dark) return;
    WebKitUserStyleSheet *ss = webkit_user_style_sheet_new(kDarkCss, WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
                                                           WEBKIT_USER_STYLE_LEVEL_USER, nullptr, nullptr);
    webkit_user_content_manager_add_style_sheet(m, ss);
    webkit_user_style_sheet_unref(ss);
}

void apply_filters(GtkWidget *wv) {
    apply_dark(wv);
    WebKitUserContentManager *m = webkit_web_view_get_user_content_manager(WEBKIT_WEB_VIEW(wv));
    webkit_user_content_manager_remove_all_filters(m);
    if (!g_ab.on) return;
    for (auto &[url, f] : g_ab.filters) webkit_user_content_manager_add_filter(m, f);
}

void apply_all() {
    for (GtkWidget *v : g_ab.views) apply_filters(v);
}

void got_filter(const std::string &url, int gen, WebKitUserContentFilter *f, const std::string &err) {
    if (gen != g_ab.gen) { if (f) webkit_user_content_filter_unref(f); return; }
    if (f) {
        auto it = g_ab.filters.find(url);
        if (it != g_ab.filters.end()) webkit_user_content_filter_unref(it->second);
        g_ab.filters[url] = f;
        apply_all();
    } else if (!err.empty()) {
        g_ab.error = err;
    }
}

struct FJob { std::string url, id; int gen; };

// The compiled list from the store (a download failed, or the list is fresh): used as it is.
void load_compiled(FJob *j, const std::string &why) {
    webkit_user_content_filter_store_load(g_ab.store, j->id.c_str(), nullptr, [](GObject *src, GAsyncResult *res, gpointer p) {
        auto *j = static_cast<FJob *>(p);
        GError *e = nullptr;
        WebKitUserContentFilter *f = webkit_user_content_filter_store_load_finish(WEBKIT_USER_CONTENT_FILTER_STORE(src), res, &e);
        std::string err;
        if (!f) err = j->url + ": " + (e ? e->message : "not available");
        if (e) g_error_free(e);
        got_filter(j->url, j->gen, f, err);
        delete j;
    }, j);
    (void)why;
}

void fetch_list(const std::string &url) {
    auto *j = new FJob{url, list_id(url), g_ab.gen};
    std::string json = filters_dir() + "/" + j->id + ".json";
    GStatBuf st;
    bool fresh = g_stat(json.c_str(), &st) == 0 && time(nullptr) - st.st_mtime < 24 * 3600;
    if (fresh) { load_compiled(j, "fresh"); return; }
    if (!g_ab.soup) g_ab.soup = soup_session_new_with_options("user-agent", "OpusFM", "timeout", 60, nullptr);
    SoupMessage *msg = soup_message_new("GET", url.c_str());
    if (!msg) { g_ab.error = url + ": not a valid address"; delete j; return; }
    soup_session_send_and_read_async(g_ab.soup, msg, G_PRIORITY_LOW, nullptr, [](GObject *src, GAsyncResult *res, gpointer p) {
        auto *j = static_cast<FJob *>(p);
        GError *e = nullptr;
        GBytes *body = soup_session_send_and_read_finish(SOUP_SESSION(src), res, &e);
        SoupMessage *m = soup_session_get_async_result_message(SOUP_SESSION(src), res);
        guint code = m ? soup_message_get_status(m) : 0;
        if (e) g_error_free(e);
        if (!body || code != 200 || g_bytes_get_size(body) < 2) {
            if (body) g_bytes_unref(body);
            load_compiled(j, "download failed");            // the last good list, if any
            return;
        }
        std::string json = filters_dir() + "/" + j->id + ".json";
        g_file_set_contents(json.c_str(), static_cast<const char *>(g_bytes_get_data(body, nullptr)),
                            static_cast<gssize>(g_bytes_get_size(body)), nullptr);
        webkit_user_content_filter_store_save(g_ab.store, j->id.c_str(), body, nullptr, [](GObject *src, GAsyncResult *res, gpointer p) {
            auto *j = static_cast<FJob *>(p);
            GError *e = nullptr;
            WebKitUserContentFilter *f = webkit_user_content_filter_store_save_finish(WEBKIT_USER_CONTENT_FILTER_STORE(src), res, &e);
            std::string err;
            if (!f) err = j->url + ": " + (e ? e->message : "cannot be compiled");
            if (e) g_error_free(e);
            got_filter(j->url, j->gen, f, err);
            delete j;
        }, j);
        g_bytes_unref(body);
    }, j);
    g_object_unref(msg);
}

bool g_ab_started = false;

// The lists of the setting: loaded / downloaded when the first web view is made (or the setting changes).
void start_adblock() {
    g_ab_started = true;
    ++g_ab.gen;
    for (auto &[url, f] : g_ab.filters) webkit_user_content_filter_unref(f);
    g_ab.filters.clear();
    g_ab.error.clear();
    apply_all();
    if (!g_ab.on) return;
    if (!g_ab.store) g_ab.store = webkit_user_content_filter_store_new(filters_dir().c_str());
    std::vector<std::string> urls = g_ab.urls;
    if (urls.empty()) urls.push_back(kDefaultFilter);
    for (const std::string &u : urls) fetch_list(u);
}

// ---- WebKit's health: a crashed web process reloads its page; a hung one (after a suspend, after hours of
// standing) is ended and reloaded; everything goes into debug.log.

const char *reason_text(WebKitWebProcessTerminationReason r) {
    switch (r) {
    case WEBKIT_WEB_PROCESS_CRASHED: return "crashed";
    case WEBKIT_WEB_PROCESS_EXCEEDED_MEMORY_LIMIT: return "exceeded the memory limit";
    case WEBKIT_WEB_PROCESS_TERMINATED_BY_API: return "ended by OpusFM (it did not respond)";
    }
    return "ended";
}

void on_terminated(WebKitWebView *wv, WebKitWebProcessTerminationReason why, gpointer) {
    const gchar *uri = webkit_web_view_get_uri(wv);
    dlog("webkit: the web process %s (%s)", reason_text(why), uri ? uri : "-");
    g_broken = true;
    // a page that keeps crashing is not reloaded for ever: 3 times in a minute, then a page with the reason
    gint64 now = g_get_monotonic_time();
    auto first = GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(wv), "crash-t0"));
    int count = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(wv), "crash-n"));
    if (first == 0 || now / 1000000 - static_cast<gint64>(first) > 60) { first = static_cast<gsize>(now / 1000000); count = 0; }
    ++count;
    g_object_set_data(G_OBJECT(wv), "crash-t0", GSIZE_TO_POINTER(first));
    g_object_set_data(G_OBJECT(wv), "crash-n", GINT_TO_POINTER(count));
    if (count > 3) {
        std::string page = std::string("<html><body style='font-family:sans-serif;background:#242424;color:#ddd;padding:40px'>"
                                       "<h2>The page stopped working</h2><p>WebKit's process ") + reason_text(why) +
                           " several times in a row.</p><p><a style='color:#78aeed' href='" + (uri ? uri : "about:blank") +
                           "'>Reload</a></p></body></html>";
        webkit_web_view_load_alternate_html(wv, page.c_str(), uri ? uri : "about:blank", nullptr);
        return;
    }
    g_timeout_add_once(500, [](gpointer p) {           // WebKit starts a new web process for the reload
        auto *v = static_cast<WebKitWebView *>(p);
        if (gtk_widget_get_parent(GTK_WIDGET(v))) webkit_web_view_reload(v);
        g_object_unref(v);
    }, g_object_ref(wv));
}

// A web process that does not answer is ended: on_terminated then reloads its page.
void check_views(const char *why) {
    for (GtkWidget *w : g_ab.views) {
        auto *wv = WEBKIT_WEB_VIEW(w);
        if (webkit_web_view_get_is_web_process_responsive(wv)) continue;
        const gchar *uri = webkit_web_view_get_uri(wv);
        dlog("webkit: no answer from the web process (%s, %s): ended, the page reloads", why, uri ? uri : "-");
        webkit_web_view_terminate_web_process(wv);
    }
}

void rebuild_tabs();                                    // the browser tabs get new views (below)

// After a suspend WebKit's network process may hang: a page does not react, and a new tab stays empty (report #13).
// So after a wake-up: a new network session, the browser tabs rebuilt on it (same address), the other views checked.
void on_wake(const char *how) {
    static gint64 last = 0;
    gint64 now = g_get_monotonic_time();
    if (last && now - last < 30 * G_USEC_PER_SEC) return;   // logind and the clocks may both notice it
    last = now;
    dlog("webkit: the computer woke up (%s): a new network session, %zu web view(s)", how, g_ab.views.size());
    if (g_session) {                                    // the open views keep the old one until they are rebuilt
        g_object_unref(g_session);
        g_session = nullptr;
    }
    g_broken = false;
    rebuild_tabs();
    // the other web processes need a moment to come back: then the ones that do not answer are ended
    g_timeout_add_seconds_once(5, [](gpointer) { check_views("after a suspend"); }, nullptr);
}

// A suspend found by the clocks (works however the computer is put to sleep, with or without logind):
// CLOCK_BOOTTIME runs on during a suspend, CLOCK_MONOTONIC (GLib's) stands still.
gint64 boot_minus_mono() {
    timespec ts{};
    clock_gettime(CLOCK_BOOTTIME, &ts);
    return static_cast<gint64>(ts.tv_sec) * G_USEC_PER_SEC + ts.tv_nsec / 1000 - g_get_monotonic_time();
}

void check_sleep() {
    static gint64 gap = boot_minus_mono();
    gint64 g = boot_minus_mono();
    bool slept = g - gap > 20 * G_USEC_PER_SEC;
    gap = g;
    if (slept) on_wake("found by the clocks");
}

// Diagnostics of report #13 / #20 (a web view frozen in the morning, no suspend: a night with the screen locked and
// the monitor off). Once a minute every view is asked a JS question (the web process answers?) and every shown view
// waits for a frame (requestAnimationFrame: WebKit still draws?). Only changes are logged: a late answer, no answer,
// and "draws again after N s"; every 30 minutes one line per view.
struct Diag {
    int id = 0;
    gint64 js_sent = 0, js_ok = 0, raf_sent = 0, raf_ok = 0;   // monotonic µs, 0 = none
    bool js_told = false, raf_told = false;                    // "no answer" already logged
};
std::map<GtkWidget *, Diag> g_diag;

double secs(gint64 us) { return static_cast<double>(us) / G_USEC_PER_SEC; }

const char *view_uri(GtkWidget *w) {
    const gchar *u = webkit_web_view_get_uri(WEBKIT_WEB_VIEW(w));
    return u ? u : "-";
}

void diag_add(GtkWidget *wv) {
    static int next = 0;
    g_diag[wv].id = ++next;
    g_signal_connect(wv, "notify::is-web-process-responsive", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer) {
        auto *w = GTK_WIDGET(o);
        auto it = g_diag.find(w);
        dlog("webkit: view #%d: the web process %s (%s)", it != g_diag.end() ? it->second.id : 0,
             webkit_web_view_get_is_web_process_responsive(WEBKIT_WEB_VIEW(w)) ? "answers again" : "stopped answering",
             view_uri(w));
    }), nullptr);
}

void diag_answer(GtkWidget *w, bool frame, bool ok, const char *err) {
    auto it = g_diag.find(w);
    if (it == g_diag.end()) return;
    Diag &d = it->second;
    gint64 now = g_get_monotonic_time();
    gint64 &sent = frame ? d.raf_sent : d.js_sent;
    bool &told = frame ? d.raf_told : d.js_told;
    double dt = sent ? secs(now - sent) : 0;
    if (!ok)
        dlog("webkit: view #%d: %s failed after %.1f s: %s", d.id, frame ? "the frame wait" : "the JS question", dt,
             err ? err : "?");
    else if (told || dt > (frame ? 5.0 : 2.0))
        dlog("webkit: view #%d %s after %.1f s (%s)", d.id, frame ? "draws again" : "answered JS", dt, view_uri(w));
    if (ok) (frame ? d.raf_ok : d.js_ok) = now;
    sent = 0;
    told = false;
}

// The state of a window as the compositor says it (gdk_toplevel_get_state here is ours, without "suspended").
GdkToplevelState real_state(GdkSurface *s) {
    GdkToplevelState st{};
    g_object_get(s, "state", &st, nullptr);
    return st;
}

// The freeze of reports #13 / #20 / #21 / #22: a monitor that sleeps for long disconnects and comes back. When GDK
// then says "leave-monitor" without a new "enter-monitor", WebKit takes the window for shown nowhere: every page of
// it stands still and a new tab stays empty, for ever. So WebKit is told again which monitor the window is on (to a
// window that is all right it changes nothing).
void tell_monitor(const char *why) {
    std::vector<GdkSurface *> done;
    for (GtkWidget *w : g_ab.views) {
        if (!gtk_widget_get_mapped(w)) continue;
        GtkNative *n = gtk_widget_get_native(w);
        GdkSurface *s = n ? gtk_native_get_surface(n) : nullptr;
        if (!s || !GDK_IS_TOPLEVEL(s) || std::find(done.begin(), done.end(), s) != done.end()) continue;
        done.push_back(s);
        GdkDisplay *d = gtk_widget_get_display(w);
        GListModel *all = gdk_display_get_monitors(d);
        GdkMonitor *m = gdk_display_get_monitor_at_surface(d, s);
        bool known = false;                             // not one that has just gone
        for (guint i = 0; m && i < g_list_model_get_n_items(all); ++i) {
            auto *x = static_cast<GdkMonitor *>(g_list_model_get_item(all, i));
            known = known || x == m;
            g_object_unref(x);
        }
        if (known) g_object_ref(m);
        else m = static_cast<GdkMonitor *>(g_list_model_get_item(all, 0));
        if (!m) continue;                               // no monitor at all now
        const char *c = gdk_monitor_get_connector(m);
        dlog("webkit: %s: the window is on %s%s, window state %x", why, c ? c : "?", known ? "" : " (guessed)",
             static_cast<unsigned>(real_state(s)));
        g_signal_emit_by_name(s, "enter-monitor", m);
        g_object_unref(m);
    }
}

void diag_check(bool ask) {
    bool stuck = false;
    gint64 now = g_get_monotonic_time();
    for (auto &[key, d] : g_diag) {
        GtkWidget *w = key;                             // not const: g_object_ref below
        bool shown = gtk_widget_get_mapped(w);
        if (d.js_sent && !d.js_told && now - d.js_sent > 10 * G_USEC_PER_SEC) {
            dlog("webkit: view #%d: no JS answer for %.0f s (%s)", d.id, secs(now - d.js_sent), view_uri(w));
            d.js_told = true;
        }
        if (d.raf_sent && !d.raf_told && now - d.raf_sent > 30 * G_USEC_PER_SEC) {
            dlog("webkit: view #%d: no frame drawn for %.0f s, %s (%s)", d.id, secs(now - d.raf_sent),
                 gtk_widget_get_mapped(w) ? "shown" : "hidden now", view_uri(w));
            d.raf_told = true;
            stuck = stuck || gtk_widget_get_mapped(w);
        }
        if (!ask) continue;
        if (!d.js_sent) {
            d.js_sent = now;
            webkit_web_view_evaluate_javascript(WEBKIT_WEB_VIEW(w), "1", -1, nullptr, nullptr, nullptr,
                [](GObject *src, GAsyncResult *res, gpointer) {
                    GError *e = nullptr;
                    JSCValue *v = webkit_web_view_evaluate_javascript_finish(WEBKIT_WEB_VIEW(src), res, &e);
                    diag_answer(GTK_WIDGET(src), false, v != nullptr, e ? e->message : nullptr);
                    if (v) g_object_unref(v);
                    if (e) g_error_free(e);
                    g_object_unref(src);
                }, g_object_ref(w));
        }
        if (shown && !d.raf_sent) {                     // a hidden view draws nothing: not asked
            d.raf_sent = now;
            webkit_web_view_call_async_javascript_function(WEBKIT_WEB_VIEW(w),
                "return await new Promise(function (r) { requestAnimationFrame(function () { r(1); }); });", -1,
                nullptr, nullptr, nullptr, nullptr, [](GObject *src, GAsyncResult *res, gpointer) {
                    GError *e = nullptr;
                    JSCValue *v = webkit_web_view_call_async_javascript_function_finish(WEBKIT_WEB_VIEW(src), res, &e);
                    diag_answer(GTK_WIDGET(src), true, v != nullptr, e ? e->message : nullptr);
                    if (v) g_object_unref(v);
                    if (e) g_error_free(e);
                    g_object_unref(src);
                }, g_object_ref(w));
        }
    }
    if (stuck) tell_monitor("a shown page does not draw");
}

void diag_summary() {
    gint64 now = g_get_monotonic_time();
    for (auto &[w, d] : g_diag)
        dlog("webkit: view #%d %s, responsive %d, last JS answer %.0f s ago, last frame %.0f s ago%s (%s)", d.id,
             gtk_widget_get_mapped(w) ? "shown" : "hidden", webkit_web_view_get_is_web_process_responsive(WEBKIT_WEB_VIEW(w)),
             d.js_ok ? secs(now - d.js_ok) : -1.0, d.raf_ok ? secs(now - d.raf_ok) : -1.0,
             d.raf_sent ? ", waiting for one" : "", view_uri(w));
}

// After a suspend (logind's PrepareForSleep false, or the clocks) and once a minute while views are open.
void start_watch() {
    static bool started = false;
    if (started) return;
    started = true;
    check_sleep();                                      // the starting point of the clocks
    if (GDBusConnection *sys = g_bus_get_sync(G_BUS_TYPE_SYSTEM, nullptr, nullptr)) {
        g_dbus_connection_signal_subscribe(sys, "org.freedesktop.login1", "org.freedesktop.login1.Manager",
            "PrepareForSleep", "/org/freedesktop/login1", nullptr, G_DBUS_SIGNAL_FLAGS_NONE,
            [](GDBusConnection *, const gchar *, const gchar *, const gchar *, const gchar *, GVariant *params, gpointer) {
                gboolean sleeping = FALSE;
                g_variant_get(params, "(b)", &sleeping);
                if (!sleeping) on_wake("logind");
            }, nullptr, nullptr);
        // the connection stays for the whole run (the subscription needs it)
    }
    if (GdkDisplay *d = gdk_display_get_default())      // a monitor came or went: when it has settled
        g_signal_connect(gdk_display_get_monitors(d), "items-changed",
                         G_CALLBACK(+[](GListModel *, guint, guint gone, guint come, gpointer) {
            dlog("webkit: monitors changed (-%u +%u)", gone, come);
            for (guint s : {2u, 10u})
                g_timeout_add_seconds_once(s, [](gpointer) { tell_monitor("after a change of monitors"); }, nullptr);
        }), nullptr);
    g_timeout_add_seconds(10, [](gpointer) -> gboolean {
        static int tick = 0;
        check_sleep();
        ++tick;
        diag_check(tick % 6 == 0);
        if (tick % 180 == 0) diag_summary();
        if (tick % 6 == 0 && !g_ab.views.empty()) check_views("check of every minute");
        return G_SOURCE_CONTINUE;
    }, nullptr);
}

GtkWidget *make_view() {
    if (g_session) check_sleep();                       // a view opened right after a wake-up: fresh at once
    if (g_broken && g_ab.views.empty() && g_session) {  // WebKit broke down and no view is left: a fresh session
        dlog("webkit: a new network session (the old one broke down)");
        g_object_unref(g_session);
        g_session = nullptr;
        g_broken = false;
    }
    start_watch();
    GtkWidget *wv = GTK_WIDGET(g_object_new(WEBKIT_TYPE_WEB_VIEW, "network-session", session(), nullptr));
    g_signal_connect(wv, "web-process-terminated", G_CALLBACK(on_terminated), nullptr);
    g_signal_connect(wv, "load-failed", G_CALLBACK(+[](WebKitWebView *, WebKitLoadEvent, gchar *uri, GError *e,
                                                       gpointer) -> gboolean {
        if (e && (g_error_matches(e, WEBKIT_NETWORK_ERROR, WEBKIT_NETWORK_ERROR_CANCELLED) ||
                  g_error_matches(e, WEBKIT_POLICY_ERROR, WEBKIT_POLICY_ERROR_FRAME_LOAD_INTERRUPTED_BY_POLICY_CHANGE)))
            return FALSE;                               // a new click before the page was there, a download: normal
        dlog("webkit: loading %s failed: %s", uri ? uri : "-", e ? e->message : "?");
        return FALSE;                                   // WebKit shows its own error page
    }), nullptr);
    if (!g_ab_started) start_adblock();
    g_ab.views.push_back(wv);
    diag_add(wv);
    apply_filters(wv);
    g_signal_connect(wv, "destroy", G_CALLBACK(+[](GtkWidget *w, gpointer) {
        auto &v = g_ab.views;
        v.erase(std::remove(v.begin(), v.end(), w), v.end());
        g_diag.erase(w);
    }), nullptr);
    g_signal_connect(wv, "decide-policy", G_CALLBACK(on_policy), nullptr);
    gtk_widget_set_hexpand(wv, TRUE);
    gtk_widget_set_vexpand(wv, TRUE);
    return wv;
}

// Auto reload: the folder of the page and its direct subfolders (css/, js/, img/ ...) are watched;
// a saved file there reloads the page (after 300 ms of quiet, editors write in several steps).
struct Watch {
    GtkWidget *view = nullptr;
    std::vector<GFileMonitor *> mons;
    guint timer = 0;
};

void watch_free(gpointer p) {
    auto *w = static_cast<Watch *>(p);
    if (w->timer) g_source_remove(w->timer);
    for (GFileMonitor *m : w->mons) {
        g_file_monitor_cancel(m);
        g_object_unref(m);
    }
    delete w;
}

void on_changed(GFileMonitor *, GFile *file, GFile *, GFileMonitorEvent ev, gpointer p) {
    if (ev != G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT && ev != G_FILE_MONITOR_EVENT_CREATED &&
        ev != G_FILE_MONITOR_EVENT_MOVED_IN && ev != G_FILE_MONITOR_EVENT_RENAMED)
        return;
    if (file) {
        gchar *b = g_file_get_basename(file);
        bool junk = !b || b[0] == '.' || g_str_has_suffix(b, "~") || std::strstr(b, ".swp") || g_str_has_prefix(b, "#");
        g_free(b);
        if (junk) return;                             // backups and swap files of editors
    }
    auto *w = static_cast<Watch *>(p);
    if (w->timer) g_source_remove(w->timer);
    w->timer = g_timeout_add(300, +[](gpointer q) -> gboolean {
        auto *w = static_cast<Watch *>(q);
        w->timer = 0;
        webkit_web_view_reload(WEBKIT_WEB_VIEW(w->view));
        return G_SOURCE_REMOVE;
    }, w);
}

void add_monitor(Watch *w, GFile *dir) {
    GFileMonitor *m = g_file_monitor_directory(dir, G_FILE_MONITOR_WATCH_MOVES, nullptr, nullptr);
    if (!m) return;
    g_signal_connect(m, "changed", G_CALLBACK(on_changed), w);
    w->mons.push_back(m);
}

// (Re)starts watching the folder of `path` for the view (replaces the watch of the previous page).
void watch(GtkWidget *view, const std::string &path) {
    auto *w = new Watch;
    w->view = view;
    gchar *d = g_path_get_dirname(path.c_str());
    GFile *dir = g_file_new_for_path(d);
    g_free(d);
    add_monitor(w, dir);
    if (GFileEnumerator *en = g_file_enumerate_children(dir, G_FILE_ATTRIBUTE_STANDARD_NAME "," G_FILE_ATTRIBUTE_STANDARD_TYPE,
                                                        G_FILE_QUERY_INFO_NONE, nullptr, nullptr)) {
        int n = 0;
        while (GFileInfo *fi = g_file_enumerator_next_file(en, nullptr, nullptr)) {
            const char *name = g_file_info_get_name(fi);
            if (g_file_info_get_file_type(fi) == G_FILE_TYPE_DIRECTORY && name && name[0] != '.' && n < 32) {
                GFile *sub = g_file_get_child(dir, name);
                add_monitor(w, sub);
                g_object_unref(sub);
                ++n;
            }
            g_object_unref(fi);
        }
        g_object_unref(en);
    }
    g_object_unref(dir);
    g_object_set_data_full(G_OBJECT(view), "opusfm-watch", w, watch_free);   // frees the previous one
}

std::string uri_of(const std::string &path) {
    std::string u;
    if (gchar *s = g_filename_to_uri(path.c_str(), nullptr, nullptr)) { u = s; g_free(s); }
    return u;
}

}  // namespace

bool available() { return true; }

GtkWidget *widget() { return make_view(); }

void load(GtkWidget *w, const std::string &path, std::function<void()> ready) {
    if (!w) return;
    std::string u = uri_of(path);
    if (u.empty()) return;
    if (!g_object_get_data(G_OBJECT(w), "opusfm-ready-hooked")) {
        g_object_set_data(G_OBJECT(w), "opusfm-ready-hooked", GINT_TO_POINTER(1));
        g_signal_connect(w, "load-changed", G_CALLBACK(+[](WebKitWebView *v, WebKitLoadEvent ev, gpointer) {
            if (ev != WEBKIT_LOAD_FINISHED) return;
            auto *fn = static_cast<std::function<void()> *>(g_object_steal_data(G_OBJECT(v), "opusfm-ready"));
            if (!fn) return;
            (*fn)();
            delete fn;
        }), nullptr);
    }
    if (ready)
        g_object_set_data_full(G_OBJECT(w), "opusfm-ready", new std::function<void()>(std::move(ready)),
                               [](gpointer p) { delete static_cast<std::function<void()> *>(p); });
    else
        g_object_set_data(G_OBJECT(w), "opusfm-ready", nullptr);
    webkit_web_view_load_uri(WEBKIT_WEB_VIEW(w), u.c_str());
    watch(w, path);
}

void on_magnet(std::function<void(const std::string &)> fn) { g_magnet = std::move(fn); }

void set_force_dark(bool on) {
    if (on == g_force_dark) return;
    g_force_dark = on;
    for (GtkWidget *v : g_ab.views) {                      // the open pages at once
        apply_dark(v);
        webkit_web_view_reload(WEBKIT_WEB_VIEW(v));
    }
}

void set_adblock(bool on, const std::vector<std::string> &urls) {
    bool changed = on != g_ab.on || urls != g_ab.urls;
    g_ab.on = on;
    g_ab.urls = urls;
    if (changed && g_ab_started) start_adblock();       // otherwise when the first web view is made
}

std::string adblock_state() {
    if (!g_ab.on) return "Off.";
    if (!g_ab_started) return "On (the lists load with the first web page).";
    std::string s = "On: " + std::to_string(g_ab.filters.size()) + " list(s) active.";
    if (!g_ab.error.empty()) s += "  Problem: " + g_ab.error;
    return s;
}

void clear_data(std::function<void(bool)> done) {
    WebKitWebsiteDataManager *m = webkit_network_session_get_website_data_manager(session());
    auto *d = new std::function<void(bool)>(std::move(done));
    webkit_website_data_manager_clear(m, WEBKIT_WEBSITE_DATA_ALL, 0, nullptr,
        [](GObject *src, GAsyncResult *res, gpointer p) {
            auto *d = static_cast<std::function<void(bool)> *>(p);
            gboolean ok = webkit_website_data_manager_clear_finish(WEBKIT_WEBSITE_DATA_MANAGER(src), res, nullptr);
            if (*d) (*d)(ok);
            delete d;
        }, d);
}

// ---- the browser tab ----

namespace {

struct Tab {
    FilePanel *panel = nullptr;
    GtkWidget *root = nullptr, *view = nullptr, *entry = nullptr, *back = nullptr, *fwd = nullptr;
};

std::vector<Tab *> g_tabs;                              // the open browser tabs

// What was typed -> an address: a path, an address with or without https://, or a search.
std::string to_uri(std::string t) {
    while (!t.empty() && g_ascii_isspace(t.back())) t.pop_back();
    while (!t.empty() && g_ascii_isspace(t.front())) t.erase(0, 1);
    if (t.empty()) return "";
    if (t[0] == '/' || t[0] == '~') {
        if (t[0] == '~') t = std::string(g_get_home_dir()) + t.substr(1);
        return uri_of(t);
    }
    if (t.find("://") != std::string::npos || t.rfind("about:", 0) == 0) return t;
    bool word = t.find(' ') != std::string::npos || (t.find('.') == std::string::npos && t.rfind("localhost", 0) != 0);
    if (word) {
        gchar *q = g_uri_escape_string(t.c_str(), nullptr, TRUE);
        std::string u = std::string("https://duckduckgo.com/?q=") + q;
        g_free(q);
        return u;
    }
    return (t.rfind("localhost", 0) == 0 ? "http://" : "https://") + t;
}

void tab_go(Tab *t, const std::string &typed) {
    std::string u = to_uri(typed);
    if (u.empty()) return;
    webkit_web_view_load_uri(WEBKIT_WEB_VIEW(t->view), u.c_str());
    gtk_widget_grab_focus(t->view);
}

void tab_buttons(Tab *t) {
    gtk_widget_set_sensitive(t->back, webkit_web_view_can_go_back(WEBKIT_WEB_VIEW(t->view)));
    gtk_widget_set_sensitive(t->fwd, webkit_web_view_can_go_forward(WEBKIT_WEB_VIEW(t->view)));
}

// In the tab every link stays in the tab (a new window too).
gboolean tab_policy(WebKitWebView *wv, WebKitPolicyDecision *d, WebKitPolicyDecisionType type, gpointer) {
    if (type != WEBKIT_POLICY_DECISION_TYPE_NEW_WINDOW_ACTION && type != WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION)
        return FALSE;
    WebKitNavigationAction *a = webkit_navigation_policy_decision_get_navigation_action(WEBKIT_NAVIGATION_POLICY_DECISION(d));
    const char *uri = webkit_uri_request_get_uri(webkit_navigation_action_get_request(a));
    if (take_magnet(d, uri)) return TRUE;
    if (type != WEBKIT_POLICY_DECISION_TYPE_NEW_WINDOW_ACTION) return FALSE;
    if (uri && *uri) webkit_web_view_load_uri(wv, uri);
    webkit_policy_decision_ignore(d);
    return TRUE;
}

GtkWidget *icon_btn(const char *icon, const char *tip) {
    GtkWidget *b = gtk_button_new_from_icon_name(icon);
    gtk_widget_set_tooltip_text(b, tip);
    gtk_widget_set_focus_on_click(b, FALSE);
    return b;
}

// The web view of a tab. The tab holds a reference of it: when the tab closes, its box has dropped the view
// already, and its handlers must still be disconnected from a valid object (report #13: "invalid class pointer").
void attach_view(Tab *t) {
    t->view = GTK_WIDGET(g_object_ref_sink(make_view()));
    g_signal_handlers_disconnect_by_func(t->view, reinterpret_cast<gpointer>(on_policy), nullptr);   // links stay here
    g_signal_connect(t->view, "decide-policy", G_CALLBACK(tab_policy), nullptr);
    gtk_box_append(GTK_BOX(t->root), t->view);
    // the address line and the title of the tab follow the page
    g_signal_connect(t->view, "notify::uri", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer p) {
        auto *t = static_cast<Tab *>(p);
        const char *u = webkit_web_view_get_uri(WEBKIT_WEB_VIEW(o));
        GtkRoot *root = gtk_widget_get_root(t->entry);
        GtkWidget *foc = root ? gtk_root_get_focus(root) : nullptr;
        bool typing = foc && (foc == t->entry || gtk_widget_is_ancestor(foc, t->entry));
        if (!typing)                                 // not while the user types an address
            gtk_editable_set_text(GTK_EDITABLE(t->entry), u ? u : "");
        tab_buttons(t);
    }), t);
    g_signal_connect(t->view, "notify::title", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer p) {
        const char *ti = webkit_web_view_get_title(WEBKIT_WEB_VIEW(o));
        std::string s = ti && *ti ? ti : "Web";
        if (g_utf8_strlen(s.c_str(), -1) > 40) {
            gchar *cut = g_utf8_substring(s.c_str(), 0, 39);
            s = std::string(cut) + "…";
            g_free(cut);
        }
        static_cast<Tab *>(p)->panel->set_chat_title(s);
    }), t);
    g_signal_connect(t->view, "load-changed", G_CALLBACK(+[](WebKitWebView *, WebKitLoadEvent, gpointer p) {
        tab_buttons(static_cast<Tab *>(p));
    }), t);
}

void detach_view(Tab *t) {
    if (!t->view) return;
    g_signal_handlers_disconnect_by_data(t->view, t);
    if (gtk_widget_get_parent(t->view) == t->root) gtk_box_remove(GTK_BOX(t->root), t->view);
    g_object_unref(t->view);                            // the last reference: the view and its web process go
    t->view = nullptr;
}

// After a wake-up: every browser tab gets a new view (on the new network session) with the same page.
void rebuild_tabs() {
    std::vector<Tab *> tabs = g_tabs;
    for (Tab *t : tabs) {
        const gchar *u = t->view ? webkit_web_view_get_uri(WEBKIT_WEB_VIEW(t->view)) : nullptr;
        std::string uri = u ? u : "";
        bool focus = t->view && gtk_widget_has_focus(t->view);
        detach_view(t);
        attach_view(t);
        if (!uri.empty()) webkit_web_view_load_uri(WEBKIT_WEB_VIEW(t->view), uri.c_str());
        if (focus) gtk_widget_grab_focus(t->view);
        dlog("webkit: browser tab rebuilt (%s)", uri.empty() ? "-" : uri.c_str());
    }
}

}  // namespace

GtkWidget *create(FilePanel *panel, const std::string &pk) {
    auto *t = new Tab;
    g_tabs.push_back(t);
    t->panel = panel;
    t->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_hexpand(t->root, TRUE);
    gtk_widget_set_vexpand(t->root, TRUE);

    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_set_margin_start(bar, 4);
    gtk_widget_set_margin_end(bar, 4);
    gtk_widget_set_margin_top(bar, 4);
    gtk_widget_set_margin_bottom(bar, 4);
    t->back = icon_btn("go-previous-symbolic", "Back (Alt+Left)");
    t->fwd = icon_btn("go-next-symbolic", "Forward (Alt+Right)");
    GtkWidget *reload = icon_btn("view-refresh-symbolic", "Reload (Ctrl+R)");
    t->entry = gtk_entry_new();
    gtk_widget_set_hexpand(t->entry, TRUE);
    gtk_entry_set_placeholder_text(GTK_ENTRY(t->entry), "Address or search (Ctrl+L)");
    gtk_entry_set_input_purpose(GTK_ENTRY(t->entry), GTK_INPUT_PURPOSE_URL);
    gtk_box_append(GTK_BOX(bar), t->back);
    gtk_box_append(GTK_BOX(bar), t->fwd);
    gtk_box_append(GTK_BOX(bar), reload);
    gtk_box_append(GTK_BOX(bar), t->entry);
    gtk_box_append(GTK_BOX(t->root), bar);

    attach_view(t);

    g_signal_connect(t->back, "clicked", G_CALLBACK(+[](GtkButton *, gpointer p) {
        webkit_web_view_go_back(WEBKIT_WEB_VIEW(static_cast<Tab *>(p)->view));
    }), t);
    g_signal_connect(t->fwd, "clicked", G_CALLBACK(+[](GtkButton *, gpointer p) {
        webkit_web_view_go_forward(WEBKIT_WEB_VIEW(static_cast<Tab *>(p)->view));
    }), t);
    g_signal_connect(reload, "clicked", G_CALLBACK(+[](GtkButton *, gpointer p) {
        webkit_web_view_reload(WEBKIT_WEB_VIEW(static_cast<Tab *>(p)->view));
    }), t);
    g_signal_connect(t->entry, "activate", G_CALLBACK(+[](GtkEntry *e, gpointer p) {
        tab_go(static_cast<Tab *>(p), gtk_editable_get_text(GTK_EDITABLE(e)));
    }), t);

    GtkEventController *key = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(key, GTK_PHASE_CAPTURE);
    g_signal_connect(key, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey *, guint kv, guint, GdkModifierType m, gpointer p) -> gboolean {
        auto *t = static_cast<Tab *>(p);
        WebKitWebView *v = WEBKIT_WEB_VIEW(t->view);
        bool ctrl = (m & GDK_CONTROL_MASK) != 0;
        bool alt = (m & GDK_ALT_MASK) != 0;
        if (ctrl && (kv == GDK_KEY_l || kv == GDK_KEY_L)) {
            gtk_widget_grab_focus(t->entry);
            gtk_editable_select_region(GTK_EDITABLE(t->entry), 0, -1);
            return TRUE;
        }
        if (ctrl && (kv == GDK_KEY_r || kv == GDK_KEY_R)) { webkit_web_view_reload(v); return TRUE; }
        if (alt && kv == GDK_KEY_Left) { webkit_web_view_go_back(v); return TRUE; }
        if (alt && kv == GDK_KEY_Right) { webkit_web_view_go_forward(v); return TRUE; }
        if (ctrl && (kv == GDK_KEY_plus || kv == GDK_KEY_equal || kv == GDK_KEY_KP_Add)) {
            webkit_web_view_set_zoom_level(v, webkit_web_view_get_zoom_level(v) * 1.1); return TRUE;
        }
        if (ctrl && (kv == GDK_KEY_minus || kv == GDK_KEY_KP_Subtract)) {
            webkit_web_view_set_zoom_level(v, webkit_web_view_get_zoom_level(v) / 1.1); return TRUE;
        }
        if (ctrl && (kv == GDK_KEY_0 || kv == GDK_KEY_KP_0)) { webkit_web_view_set_zoom_level(v, 1.0); return TRUE; }
        return FALSE;
    }), t);
    gtk_widget_add_controller(t->root, key);

    g_signal_connect(t->root, "destroy", G_CALLBACK(+[](GtkWidget *, gpointer p) {
        auto *t = static_cast<Tab *>(p);
        detach_view(t);                                 // the view is held by the tab: still valid here
        g_tabs.erase(std::remove(g_tabs.begin(), g_tabs.end(), t), g_tabs.end());
        delete t;
    }), t);

    panel->set_chat_title("Web");
    std::string addr = pk.size() > std::strlen(kPrefix) + 1 ? pk.substr(std::strlen(kPrefix) + 1) : "";
    if (!addr.empty()) {
        gtk_editable_set_text(GTK_EDITABLE(t->entry), addr.c_str());
        tab_go(t, addr);
    } else {
        g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, +[](gpointer w) -> gboolean {
            if (gtk_widget_get_root(GTK_WIDGET(w))) gtk_widget_grab_focus(GTK_WIDGET(w));
            return G_SOURCE_REMOVE;
        }, g_object_ref(t->entry), g_object_unref);
    }
    return t->root;
}

void open(GtkWindow *parent, const std::string &path) {
    std::string u = uri_of(path);
    if (u.empty()) return;
    GtkWidget *win = gtk_window_new();
    gchar *base = g_path_get_basename(path.c_str());
    std::string title = std::string(base) + " - HTML";
    g_free(base);
    dlgframe::header(GTK_WINDOW(win), title.c_str());
    // the size of the Markdown viewer (70 % x 85 % of the monitor, or Settings → Window sizes → Markdown)
    int w = 1200, h = 800;
    if (GdkDisplay *dpy = gdk_display_get_default()) {
        GdkMonitor *mon = nullptr;
        if (parent)
            if (GdkSurface *surf = gtk_native_get_surface(GTK_NATIVE(parent))) mon = gdk_display_get_monitor_at_surface(dpy, surf);
        if (!mon) mon = GDK_MONITOR(g_list_model_get_item(gdk_display_get_monitors(dpy), 0));   // new reference
        else g_object_ref(mon);
        if (mon) {
            GdkRectangle geo;
            gdk_monitor_get_geometry(mon, &geo);
            if (geo.width > 0) w = geo.width * 70 / 100;
            if (geo.height > 0) h = geo.height * 85 / 100;
            g_object_unref(mon);
        }
    }
    winsize::get(winsize::Markdown, w, h, &w, &h);
    gtk_window_set_default_size(GTK_WINDOW(win), w, h);
    if (parent) gtk_window_set_transient_for(GTK_WINDOW(win), parent);

    GtkWidget *wv = make_view();
    gtk_window_set_child(GTK_WINDOW(win), wv);
    webkit_web_view_load_uri(WEBKIT_WEB_VIEW(wv), u.c_str());
    watch(wv, path);

    // Capture phase: the page would otherwise take the keys.
    GtkEventController *key = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(key, GTK_PHASE_CAPTURE);
    g_signal_connect(key, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey *, guint kv, guint, GdkModifierType m, gpointer p) -> gboolean {
        GtkWidget *win = GTK_WIDGET(p);
        WebKitWebView *v = WEBKIT_WEB_VIEW(gtk_window_get_child(GTK_WINDOW(win)));
        bool ctrl = (m & GDK_CONTROL_MASK) != 0;
        if (kv == GDK_KEY_Escape) { gtk_window_destroy(GTK_WINDOW(win)); return TRUE; }
        if (kv == GDK_KEY_F5) { webkit_web_view_reload(v); return TRUE; }
        if (ctrl && (kv == GDK_KEY_plus || kv == GDK_KEY_equal || kv == GDK_KEY_KP_Add)) {
            webkit_web_view_set_zoom_level(v, webkit_web_view_get_zoom_level(v) * 1.1); return TRUE;
        }
        if (ctrl && (kv == GDK_KEY_minus || kv == GDK_KEY_KP_Subtract)) {
            webkit_web_view_set_zoom_level(v, webkit_web_view_get_zoom_level(v) / 1.1); return TRUE;
        }
        if (ctrl && (kv == GDK_KEY_0 || kv == GDK_KEY_KP_0)) { webkit_web_view_set_zoom_level(v, 1.0); return TRUE; }
        return FALSE;
    }), win);
    gtk_widget_add_controller(win, key);
    gtk_window_present(GTK_WINDOW(win));
}

#endif  // HAVE_WEBKIT

}  // namespace webview
