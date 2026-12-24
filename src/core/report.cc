// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "dlgframe.hh"
#include "report.hh"

#include "debuglog.hh"
#include "voice.hh"

#include <glib/gstdio.h>
#include <sys/utsname.h>

#include <algorithm>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

namespace report {

namespace {

constexpr const char *kUrl = "https://api.opusfm.works/report";   // the reports API (its own Laravel app)
constexpr size_t kLogTail = 64 * 1024;             // the end of the log that goes (bytes)

std::string g_version, g_parts;

std::string reports_dir() {
    gchar *d = g_build_filename(g_get_user_data_dir(), "opusfm", "reports", nullptr);
    std::string r = d;
    g_free(d);
    return r;
}
std::string pending_dir() { return reports_dir() + "/pending"; }

// JSON string escaping (no json-glib needed: the report works in every build)
std::string esc(const std::string &s) {
    std::string o = "\"";
    for (unsigned char c : s) {
        switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break;
            case '\t': o += "\\t"; break;
            default:
                if (c < 0x20) {
                    char b[8];
                    g_snprintf(b, sizeof b, "\\u%04x", c);
                    o += b;
                } else {
                    o += static_cast<char>(c);
                }
        }
    }
    return o + "\"";
}

std::string read_tail(const std::string &path) {
    gchar *data = nullptr;
    gsize len = 0;
    if (!g_file_get_contents(path.c_str(), &data, &len, nullptr)) return "";
    std::string s(data, len);
    g_free(data);
    if (s.size() > kLogTail) s = "[… the beginning is cut …]\n" + s.substr(s.size() - kLogTail);
    gchar *valid = g_utf8_make_valid(s.c_str(), static_cast<gssize>(s.size()));
    s = valid;
    g_free(valid);
    return s;
}

// a picture of the window (GTK renders its own widgets: no permission, nothing else of the screen) as PNG
GBytes *window_png(GtkWindow *win) {
    if (!win || !gtk_widget_get_mapped(GTK_WIDGET(win))) return nullptr;
    GtkWidget *content = gtk_window_get_child(win);      // the window itself is drawn by its surface, not as a widget
    if (!content) return nullptr;
    GdkPaintable *p = gtk_widget_paintable_new(content);
    int w = gdk_paintable_get_intrinsic_width(p), h = gdk_paintable_get_intrinsic_height(p);
    if (w <= 0 || h <= 0) { w = gtk_widget_get_width(content); h = gtk_widget_get_height(content); }
    GBytes *png = nullptr;
    if (w > 0 && h > 0) {
        GtkSnapshot *snap = gtk_snapshot_new();
        gdk_paintable_snapshot(p, snap, w, h);
        GskRenderNode *node = gtk_snapshot_free_to_node(snap);
        GskRenderer *r = gtk_native_get_renderer(GTK_NATIVE(win));
        if (node && r) {
            graphene_rect_t bounds = GRAPHENE_RECT_INIT(0, 0, static_cast<float>(w), static_cast<float>(h));
            GdkTexture *t = gsk_renderer_render_texture(r, node, &bounds);
            if (t) {
                png = gdk_texture_save_to_png_bytes(t);
                g_object_unref(t);
            }
        }
        if (node) gsk_render_node_unref(node);
    }
    g_object_unref(p);
    return png;
}

struct Dialog {
    GtkWidget *win = nullptr, *text = nullptr, *email = nullptr, *pic_check = nullptr, *pic_label = nullptr;
    GtkWidget *status = nullptr, *send = nullptr, *log_view = nullptr;
    bool after_crash = false;
    std::string log;
    GBytes *picture = nullptr;                     // PNG / JPEG of the window or from a file
    std::string picture_type = "image/png";
    int pending = 0;
    bool dead = false;
};

void release(Dialog *d) {
    if (d->dead && d->pending == 0) {
        if (d->picture) g_bytes_unref(d->picture);
        delete d;
    }
}

std::string build_json(Dialog *d) {
    GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(d->text));
    GtkTextIter a, e;
    gtk_text_buffer_get_bounds(b, &a, &e);
    gchar *t = gtk_text_buffer_get_text(b, &a, &e, FALSE);
    std::string text = t ? t : "";
    g_free(t);
    struct utsname u {};
    uname(&u);
    const char *desk = g_getenv("XDG_CURRENT_DESKTOP");
    const char *sess = g_getenv("XDG_SESSION_TYPE");
    GDateTime *now = g_date_time_new_now_local();
    gchar *iso = g_date_time_format_iso8601(now);
    g_date_time_unref(now);
    char gtkv[32];
    g_snprintf(gtkv, sizeof gtkv, "%u.%u.%u", gtk_get_major_version(), gtk_get_minor_version(), gtk_get_micro_version());

    std::string j = "{";
    j += "\"version\":" + esc(g_version);
    j += ",\"parts\":" + esc(g_parts);
    j += ",\"gtk\":" + esc(gtkv);
    j += ",\"kernel\":" + esc(std::string(u.release) + " " + u.machine);
    j += ",\"session\":" + esc(std::string(sess ? sess : "?") + " / " + (desk ? desk : "?"));
    j += std::string(",\"crashed\":") + (d->after_crash ? "true" : "false");
    j += ",\"created\":" + esc(iso ? iso : "");
    j += ",\"text\":" + esc(text);
    j += ",\"email\":" + esc(gtk_editable_get_text(GTK_EDITABLE(d->email)));
    j += ",\"log\":" + esc(d->log);
    bool pic = d->picture && gtk_check_button_get_active(GTK_CHECK_BUTTON(d->pic_check));
    if (pic) {
        gsize n = 0;
        const guint8 *bytes = static_cast<const guint8 *>(g_bytes_get_data(d->picture, &n));
        gchar *b64 = g_base64_encode(bytes, n);
        j += ",\"screenshot\":" + esc(b64);
        j += ",\"screenshot_type\":" + esc(d->picture_type);
        g_free(b64);
    }
    j += "}";
    g_free(iso);
    return j;
}

// POST of a saved report with curl (no libsoup needed); done(id, http code, message). id > 0 = taken by the server.
void post(const std::string &file, std::function<void(long, int, const std::string &)> done) {
    gchar *curl = g_find_program_in_path("curl");
    if (!curl) {
        done(0, 0, "curl is not installed (net-misc/curl)");
        return;
    }
    std::string ua = "OpusFM/" + g_version;
    std::string data = "@" + file;
    const char *argv[] = {curl, "-sS", "--max-time", "60", "-X", "POST", "-H", "Content-Type: application/json",
                          "-H", "Accept: application/json", "-A", ua.c_str(), "--data-binary", data.c_str(),
                          "-w", "\n%{http_code}", kUrl, nullptr};
    GError *e = nullptr;
    GSubprocess *p = g_subprocess_newv(argv, static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                                                                          G_SUBPROCESS_FLAGS_STDERR_MERGE), &e);
    g_free(curl);
    if (!p) {
        done(0, 0, e ? e->message : "cannot start curl");
        g_clear_error(&e);
        return;
    }
    auto *cb = new std::function<void(long, int, const std::string &)>(std::move(done));
    g_subprocess_communicate_utf8_async(p, nullptr, nullptr, [](GObject *src, GAsyncResult *res, gpointer pcb) {
        auto *cb = static_cast<std::function<void(long, int, const std::string &)> *>(pcb);
        char *out = nullptr;
        g_subprocess_communicate_utf8_finish(G_SUBPROCESS(src), res, &out, nullptr, nullptr);
        std::string o = out ? out : "";
        g_free(out);
        g_object_unref(src);
        // the last line is the HTTP code (-w); the body before it: {"id": 42, …}
        int code = 0;
        size_t nl = o.rfind('\n');
        if (nl != std::string::npos) code = std::atoi(o.c_str() + nl + 1);
        std::string body = nl != std::string::npos ? o.substr(0, nl) : o;
        long id = 0;
        size_t k = body.find("\"id\"");
        if (k != std::string::npos) {
            size_t c = body.find(':', k);
            if (c != std::string::npos) id = std::atol(body.c_str() + c + 1);
        }
        std::string msg = body.size() > 300 ? body.substr(0, 300) : body;
        if (code >= 200 && code < 300 && id <= 0) id = -1;   // taken, but no number in the answer
        (*cb)(code >= 200 && code < 300 ? id : 0, code, msg);
        delete cb;
    }, cb);
}

void remember_sent(long id, const std::string &file) {
    std::string list = reports_dir() + "/sent.txt";
    gchar *base = g_path_get_basename(file.c_str());
    std::string line = (id > 0 ? "#" + std::to_string(id) : std::string("#?")) + "  " + base + "\n";
    g_free(base);
    FILE *f = std::fopen(list.c_str(), "a");
    if (f) {
        std::fputs(line.c_str(), f);
        std::fclose(f);
    }
}

void on_send(GtkButton *, gpointer pd) {
    auto *d = static_cast<Dialog *>(pd);
    g_mkdir_with_parents(pending_dir().c_str(), 0700);
    GDateTime *now = g_date_time_new_now_local();
    gchar *stamp = g_date_time_format(now, "%Y%m%d-%H%M%S");
    g_date_time_unref(now);
    std::string file = pending_dir() + "/report-" + stamp + ".json";
    g_free(stamp);
    std::string json = build_json(d);
    if (!g_file_set_contents(file.c_str(), json.c_str(), static_cast<gssize>(json.size()), nullptr)) {
        gtk_label_set_text(GTK_LABEL(d->status), "Cannot save the report.");
        return;
    }
    dlog("report: saved %s (%zu bytes), sending", file.c_str(), json.size());
    gtk_widget_set_sensitive(d->send, FALSE);
    gtk_label_set_text(GTK_LABEL(d->status), "Sending…");
    ++d->pending;
    post(file, [d, file](long id, int code, const std::string &msg) {
        --d->pending;
        if (id != 0) {
            g_remove(file.c_str());
            remember_sent(id, file);
            dlog("report: sent, #%ld", id);
        } else {
            dlog("report: not sent (HTTP %d) %s", code, msg.c_str());
        }
        if (d->dead) {
            release(d);
            return;
        }
        if (id > 0) {
            gtk_label_set_text(GTK_LABEL(d->status), ("Thank you! Your report is #" + std::to_string(id) +
                                                      ". When it is fixed, the release notes will say so.").c_str());
            gtk_button_set_label(GTK_BUTTON(d->send), "Sent");
        } else if (id < 0) {
            gtk_label_set_text(GTK_LABEL(d->status), "Thank you! The report was sent.");
            gtk_button_set_label(GTK_BUTTON(d->send), "Sent");
        } else {
            gtk_label_set_text(GTK_LABEL(d->status),
                               ("It cannot be sent now" + (code ? " (the server answered " + std::to_string(code) + ")" : std::string(" (no connection)")) +
                                ". It is saved and goes by itself next time OpusFM starts:\n" + file).c_str());
            gtk_button_set_label(GTK_BUTTON(d->send), "Saved");
        }
    });
}

void on_pick_picture(GtkButton *, gpointer pd) {
    auto *d = static_cast<Dialog *>(pd);
    GtkFileDialog *fd = gtk_file_dialog_new();
    gtk_file_dialog_set_title(fd, "A picture for the report");
    GtkFileFilter *f = gtk_file_filter_new();
    gtk_file_filter_set_name(f, "Pictures (PNG, JPEG)");
    gtk_file_filter_add_mime_type(f, "image/png");
    gtk_file_filter_add_mime_type(f, "image/jpeg");
    GListStore *filters = g_list_store_new(GTK_TYPE_FILE_FILTER);
    g_list_store_append(filters, f);
    gtk_file_dialog_set_filters(fd, G_LIST_MODEL(filters));
    g_object_unref(filters);
    g_object_unref(f);
    gchar *pics = g_build_filename(g_get_user_special_dir(G_USER_DIRECTORY_PICTURES) ? g_get_user_special_dir(G_USER_DIRECTORY_PICTURES)
                                                                                    : g_get_home_dir(), nullptr);
    GFile *dir = g_file_new_for_path(pics);
    gtk_file_dialog_set_initial_folder(fd, dir);
    g_object_unref(dir);
    g_free(pics);
    ++d->pending;
    gtk_file_dialog_open(fd, GTK_WINDOW(d->win), nullptr, [](GObject *src, GAsyncResult *res, gpointer pd) {
        auto *d = static_cast<Dialog *>(pd);
        --d->pending;
        GFile *f = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(src), res, nullptr);
        if (d->dead) {
            if (f) g_object_unref(f);
            release(d);
            return;
        }
        if (!f) return;
        gchar *data = nullptr;
        gsize len = 0;
        char *path = g_file_get_path(f);
        if (path && g_file_get_contents(path, &data, &len, nullptr) && len < 20 * 1024 * 1024) {
            if (d->picture) g_bytes_unref(d->picture);
            d->picture = g_bytes_new_take(data, len);
            d->picture_type = g_str_has_suffix(path, ".png") || g_str_has_suffix(path, ".PNG") ? "image/png" : "image/jpeg";
            gchar *base = g_path_get_basename(path);
            gtk_check_button_set_label(GTK_CHECK_BUTTON(d->pic_check), (std::string("Attach the picture ") + base).c_str());
            g_free(base);
            gtk_check_button_set_active(GTK_CHECK_BUTTON(d->pic_check), TRUE);
            gtk_widget_set_visible(d->pic_check, TRUE);
        }
        else g_free(data);                         // too big (or unreadable)
        g_free(path);
        g_object_unref(f);
    }, d);
    g_object_unref(fd);
}

void ensure_css() {
    static bool done = false;
    if (done) return;
    done = true;
    GtkCssProvider *cp = gtk_css_provider_new();
    gtk_css_provider_load_from_string(cp,
        ".report-head { font-weight: 700; font-size: 120%; }"
        ".report-note { opacity: 0.7; font-size: 0.92em; }"
        ".report-field { border: 1px solid alpha(currentColor, 0.15); border-radius: 6px; background: alpha(currentColor, 0.05); }"
        ".report-field textview, .report-field textview text { background: transparent; }"
        ".report-log, .report-log text { font-family: monospace; font-size: 0.85em; }"
        ".report-mic { min-width: 34px; min-height: 34px; padding: 0; border-radius: 999px; opacity: 0.75; }"
        ".report-mic:hover { opacity: 1; background: alpha(currentColor, 0.1); }"
        ".report-mic.recording { opacity: 1; }");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(cp);
}

}  // namespace

GBytes *window_picture(GtkWindow *win) { return window_png(win); }

void setup(const std::string &version, const std::string &parts) {
    g_version = version;
    g_parts = parts;
}

void open(GtkWindow *parent, bool after_crash) {
    ensure_css();
    auto *d = new Dialog;
    d->after_crash = after_crash;
    d->log = read_tail(after_crash ? dbg::previous_log_path() : dbg::log_path());
    if (!after_crash) {
        if (GBytes *png = window_png(parent)) d->picture = png;   // the window as it is now, before the dialog covers it
    }

    d->win = gtk_window_new();
    dlgframe::header(GTK_WINDOW(d->win), after_crash ? "OpusFM ended unexpectedly" : "Report a problem");   // as all OpusFM windows
    g_object_set_data(G_OBJECT(d->win), "dlgframe-no-esc", GINT_TO_POINTER(1));   // its keys as before: Esc is not "close" here
    gtk_window_set_transient_for(GTK_WINDOW(d->win), parent);
    gtk_window_set_modal(GTK_WINDOW(d->win), TRUE);
    // wide: the lines of the log fit whole (about 110 characters of monospace), as wide as the main window allows
    int w = 1000;
    if (parent) {
        int pw = gtk_widget_get_width(GTK_WIDGET(parent));
        if (pw > 0) w = std::min(w, pw - 80);
    }
    gtk_window_set_default_size(GTK_WINDOW(d->win), std::max(w, 640), 640);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    for (auto set : {gtk_widget_set_margin_top, gtk_widget_set_margin_bottom, gtk_widget_set_margin_start, gtk_widget_set_margin_end})
        set(box, 16);

    GtkWidget *head = gtk_label_new(after_crash ? "OpusFM ended unexpectedly last time. Will you send a report?"
                                                : "Something does not work? Tell the developer.");
    gtk_widget_add_css_class(head, "report-head");
    gtk_label_set_xalign(GTK_LABEL(head), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(head), TRUE);
    gtk_box_append(GTK_BOX(box), head);
    GtkWidget *ask = gtk_label_new(after_crash ? "What were you doing just before it happened? Write it, or click the microphone and say it."
                                               : "What happened, and what were you doing? Write it, or click the microphone and say it.");
    gtk_label_set_xalign(GTK_LABEL(ask), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(ask), TRUE);
    gtk_box_append(GTK_BOX(box), ask);

    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    d->text = gtk_text_view_new();
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(d->text), GTK_WRAP_WORD_CHAR);
    for (auto set : {gtk_text_view_set_left_margin, gtk_text_view_set_right_margin, gtk_text_view_set_top_margin,
                     gtk_text_view_set_bottom_margin})
        set(GTK_TEXT_VIEW(d->text), 8);
    GtkWidget *tsw = gtk_scrolled_window_new();
    gtk_widget_add_css_class(tsw, "report-field");
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(tsw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(tsw), 110);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(tsw), d->text);
    gtk_widget_set_hexpand(tsw, TRUE);
    // the microphone inside the field, in its lower right corner (not stuck beside it)
    GtkWidget *field = gtk_overlay_new();
    gtk_overlay_set_child(GTK_OVERLAY(field), tsw);
    gtk_widget_set_hexpand(field, TRUE);
    if (GtkWidget *mic = voice::mic_button(GTK_TEXT_VIEW(d->text))) {
        gtk_widget_add_css_class(mic, "flat");
        gtk_widget_add_css_class(mic, "report-mic");
        gtk_widget_set_halign(mic, GTK_ALIGN_END);
        gtk_widget_set_valign(mic, GTK_ALIGN_END);
        gtk_widget_set_margin_end(mic, 6);
        gtk_widget_set_margin_bottom(mic, 6);
        gtk_overlay_add_overlay(GTK_OVERLAY(field), mic);
        gtk_text_view_set_right_margin(GTK_TEXT_VIEW(d->text), 46);   // the text does not run under it
    }
    gtk_box_append(GTK_BOX(row), field);
    gtk_box_append(GTK_BOX(box), row);

    d->email = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(d->email), "your e-mail, if you want an answer when it is fixed (not needed)");
    gtk_box_append(GTK_BOX(box), d->email);
    GtkWidget *privacy = gtk_label_new("Your e-mail is used only to answer you. It is never published or given to a third party.");
    gtk_widget_add_css_class(privacy, "dim-label");
    gtk_label_set_xalign(GTK_LABEL(privacy), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(privacy), TRUE);
    gtk_box_append(GTK_BOX(box), privacy);

    GtkWidget *prow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    d->pic_check = gtk_check_button_new_with_label("Attach a picture of the OpusFM window (only the window, nothing else)");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(d->pic_check), d->picture != nullptr);
    gtk_widget_set_visible(d->pic_check, d->picture != nullptr);
    gtk_widget_set_hexpand(d->pic_check, TRUE);
    gtk_box_append(GTK_BOX(prow), d->pic_check);
    GtkWidget *pick = gtk_button_new_with_label(d->picture ? "Another picture…" : "Attach a picture…");
    gtk_widget_set_tooltip_text(pick, "A screenshot you made (e.g. Super+Alt+S), PNG or JPEG");
    g_signal_connect(pick, "clicked", G_CALLBACK(on_pick_picture), d);
    gtk_box_append(GTK_BOX(prow), pick);
    gtk_box_append(GTK_BOX(box), prow);

    // what goes: shown before it goes
    GtkWidget *exp = gtk_expander_new("What will be sent");
    GtkWidget *what = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    GtkWidget *facts = gtk_label_new(("OpusFM " + g_version + "  ·  parts: " + (g_parts.empty() ? "-" : g_parts) +
                                      "  ·  GTK, kernel, session\nyour text, your e-mail (if any), the picture (if ticked) and the end of the log of " +
                                      (after_crash ? std::string("the crashed run:") : std::string("this run:"))).c_str());
    gtk_label_set_xalign(GTK_LABEL(facts), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(facts), TRUE);
    gtk_box_append(GTK_BOX(what), facts);
    d->log_view = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(d->log_view), FALSE);
    gtk_widget_add_css_class(d->log_view, "report-log");
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(d->log_view)), d->log.empty() ? "(no log)" : d->log.c_str(), -1);
    GtkWidget *lsw = gtk_scrolled_window_new();
    gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(lsw), 160);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(lsw), d->log_view);
    gtk_box_append(GTK_BOX(what), lsw);
    gtk_expander_set_child(GTK_EXPANDER(exp), what);
    gtk_widget_set_vexpand(exp, TRUE);
    gtk_box_append(GTK_BOX(box), exp);

    GtkWidget *note = gtk_label_new("Reports are read by Claude (Claude Opus), an AI model made by Anthropic: it sorts out "
                                    "duplicates, finds the cause in the code and writes the fix. Miroslav Klika, the author of "
                                    "OpusFM, decides what is fixed first and tests every fix thoroughly before it is released. "
                                    "Nothing of the report is made public. The log can hold names of files and folders: look at "
                                    "it above before sending. Nothing is sent without the Send button.");
    gtk_widget_add_css_class(note, "report-note");
    gtk_label_set_xalign(GTK_LABEL(note), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(note), TRUE);
    gtk_box_append(GTK_BOX(box), note);

    d->status = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(d->status), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(d->status), TRUE);
    gtk_label_set_selectable(GTK_LABEL(d->status), TRUE);
    gtk_box_append(GTK_BOX(box), d->status);

    GtkWidget *btns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(btns, GTK_ALIGN_END);
    GtkWidget *close = gtk_button_new_with_label(after_crash ? "Not now" : "Close");
    g_signal_connect_swapped(close, "clicked", G_CALLBACK(gtk_window_destroy), d->win);
    d->send = gtk_button_new_with_label("Send");
    gtk_widget_add_css_class(d->send, "suggested-action");
    g_signal_connect(d->send, "clicked", G_CALLBACK(on_send), d);
    gtk_box_append(GTK_BOX(btns), close);
    gtk_box_append(GTK_BOX(btns), d->send);
    gtk_box_append(GTK_BOX(box), btns);

    gtk_window_set_child(GTK_WINDOW(d->win), box);
    g_signal_connect(d->win, "destroy", G_CALLBACK(+[](GtkWidget *, gpointer pd) {
        auto *d = static_cast<Dialog *>(pd);
        d->dead = true;
        release(d);
    }), d);
    gtk_window_present(GTK_WINDOW(d->win));
    gtk_widget_grab_focus(d->text);
}

void send_pending() {
    GDir *dir = g_dir_open(pending_dir().c_str(), 0, nullptr);
    if (!dir) return;
    std::vector<std::string> files;
    while (const char *name = g_dir_read_name(dir))
        if (g_str_has_suffix(name, ".json")) files.push_back(pending_dir() + "/" + name);
    g_dir_close(dir);
    for (const auto &f : files)
        post(f, [f](long id, int code, const std::string &) {
            if (id != 0) {
                g_remove(f.c_str());
                remember_sent(id, f);
                dlog("report: pending %s sent, #%ld", f.c_str(), id);
            } else {
                dlog("report: pending %s still not sent (HTTP %d)", f.c_str(), code);
            }
        });
}

}  // namespace report
