// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "dlgframe.hh"
#include "preview.hh"
#include "sizefmt.hh"
#include "syntaxtheme.hh"
#include "mdview.hh"
#include "webview.hh"
#include "audioinfo.hh"
#include "avfs.hh"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#ifdef HAVE_GTKSOURCEVIEW
#include <gtksourceview/gtksource.h>
#endif

namespace preview {

namespace {

constexpr size_t kMaxText = 96 * 1024;
constexpr int kMaxEntries = 400;

struct Preview {
    GtkWidget *win = nullptr, *stack = nullptr, *pic = nullptr, *text = nullptr;
    GtkWidget *content = nullptr, *title = nullptr;   // in a lister: the whole preview and its name line
    GtkWidget *slot = nullptr;                         // in a lister: the GtkStack it was added to
    GtkWidget *web = nullptr;                          // the live HTML page of the stack (WebKitGTK), made on the first .html
    GtkWidget *md = nullptr;                           // the formatted Markdown page of the stack (the last .md shown)
    std::function<void()> on_closed;
    std::function<void(int, int)> save_size;
    GtkTextBuffer *buf = nullptr;
    guint timer = 0;
    std::string shown;                    // path currently shown
    std::function<std::string()> current;
};

Preview *g_preview = nullptr;

// Syntax colours (GtkSourceView, like the editor): the language of `path` ("" = plain text: folder lists, file info).
void set_language(Preview *p, const std::string &path, const std::string &text) {
#ifdef HAVE_GTKSOURCEVIEW
    GtkSourceBuffer *sb = GTK_SOURCE_BUFFER(p->buf);
    GtkSourceLanguage *lang = nullptr;
    if (!path.empty()) {
        GtkSourceLanguageManager *lm = gtk_source_language_manager_get_default();
        gchar *base = g_path_get_basename(path.c_str());
        gboolean uncertain = FALSE;
        gchar *ct = g_content_type_guess(path.c_str(), reinterpret_cast<const guchar *>(text.data()),
                                         text.size() < 4096 ? text.size() : 4096, &uncertain);
        lang = gtk_source_language_manager_guess_language(lm, base, ct);
        if (!lang && text.compare(0, 2, "#!") == 0) {                 // a script without an extension: its "#!" line
            std::string first = text.substr(0, text.find('\n'));
            const char *id = nullptr;
            if (first.find("python") != std::string::npos) id = "python3";
            else if (first.find("perl") != std::string::npos) id = "perl";
            else if (first.find("ruby") != std::string::npos) id = "ruby";
            else if (first.find("node") != std::string::npos) id = "js";
            else if (first.find("sh") != std::string::npos) id = "sh";
            if (id) lang = gtk_source_language_manager_get_language(lm, id);
        }
        // JSON that the name calls something else (composer.lock is JSON, Cargo.lock is TOML): the content decides
        if (!lang || g_strcmp0(gtk_source_language_get_id(lang), "toml") == 0 || g_strcmp0(gtk_source_language_get_id(lang), "ini") == 0) {
            size_t i = text.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;   // a BOM
            while (i < text.size() && g_ascii_isspace(text[i])) ++i;
            if (i < text.size() && text[i] == '{')
                if (GtkSourceLanguage *json = gtk_source_language_manager_get_language(lm, "json")) lang = json;
        }
        g_free(ct);
        g_free(base);
    }
    gtk_source_buffer_set_language(sb, lang);
#else
    (void)p; (void)path; (void)text;
#endif
}

void set_text(Preview *p, const std::string &s, const std::string &path = "") {
    set_language(p, path, s);
    gtk_text_buffer_set_text(p->buf, s.c_str(), static_cast<gint>(s.size()));
    gtk_stack_set_visible_child_name(GTK_STACK(p->stack), "text");
}

std::string info_text(const std::string &path, GFileInfo *info) {
    std::string s;
    gchar *name = g_path_get_basename(path.c_str());
    s += std::string(name) + "\n\n";
    g_free(name);
    if (info) {
        const char *ct = g_file_info_get_content_type(info);
        gchar *desc = ct ? g_content_type_get_description(ct) : nullptr;
        if (desc) s += std::string("Type:      ") + desc + "\n";
        if (ct) s += std::string("MIME:      ") + ct + "\n";
        gchar *size = fmt_size(static_cast<guint64>(g_file_info_get_size(info)));
        s += std::string("Size:      ") + size + "\n";
        g_free(size);
        GDateTime *utc = g_file_info_get_modification_date_time(info);   // GLib gives it in UTC
        GDateTime *dt = utc ? g_date_time_to_local(utc) : nullptr;
        if (utc) g_date_time_unref(utc);
        if (dt) {
            gchar *t = g_date_time_format(dt, "%d.%m.%Y %H:%M:%S");
            s += std::string("Modified:  ") + t + "\n";
            g_free(t);
            g_date_time_unref(dt);
        }
    }
    s += "\nPath:      " + path + "\n";
    return s;
}

bool read_text(const std::string &path, std::string *out) {
    std::FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::vector<char> buf(kMaxText);
    size_t n = std::fread(buf.data(), 1, buf.size(), f);
    bool more = n == buf.size() && std::fgetc(f) != EOF;
    std::fclose(f);
    if (n > 0 && std::memchr(buf.data(), 0, std::min<size_t>(n, 8192))) return false;       // binary
    gchar *valid = g_utf8_make_valid(buf.data(), static_cast<gssize>(n));
    *out = valid;
    g_free(valid);
    if (more) *out += "\n\n[... only the beginning of the file is shown]";
    return true;
}

// The contents of an archive (through AVFS, like opening it as a folder): every entry with its size, folders first
// level by level, at most kMaxEntries lines.
void list_tree(GFile *dir, const std::string &prefix, std::vector<std::string> &out, int depth) {
    if (depth > 12 || static_cast<int>(out.size()) >= kMaxEntries) return;
    GFileEnumerator *en = g_file_enumerate_children(dir, "standard::name,standard::type,standard::size",
                                                    G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, nullptr, nullptr);
    if (!en) return;
    std::vector<std::pair<std::string, goffset>> files, dirs;
    while (GFileInfo *e = g_file_enumerator_next_file(en, nullptr, nullptr)) {
        if (g_file_info_get_file_type(e) == G_FILE_TYPE_DIRECTORY) dirs.push_back({g_file_info_get_name(e), 0});
        else files.push_back({g_file_info_get_name(e), g_file_info_get_size(e)});
        g_object_unref(e);
    }
    g_object_unref(en);
    std::sort(dirs.begin(), dirs.end());
    std::sort(files.begin(), files.end());
    for (const auto &d : dirs) {
        if (static_cast<int>(out.size()) >= kMaxEntries) return;
        out.push_back(std::string(10, ' ') + "  " + prefix + d.first + "/");
        GFile *sub = g_file_get_child(dir, d.first.c_str());
        list_tree(sub, prefix + d.first + "/", out, depth + 1);
        g_object_unref(sub);
    }
    for (const auto &f : files) {
        if (static_cast<int>(out.size()) >= kMaxEntries) return;
        char *s = fmt_size(f.second);
        std::string sz = s;
        g_free(s);
        if (sz.size() < 10) sz = std::string(10 - sz.size(), ' ') + sz;
        out.push_back(sz + "  " + prefix + f.first);
    }
}

void show(Preview *p, const std::string &path) {
    p->shown = path;
    if (path.empty()) {
        set_text(p, "(nothing selected)");
        if (p->win) dlgframe::set_title(GTK_WINDOW(p->win), "Preview - OpusFM");
        if (p->title) gtk_label_set_text(GTK_LABEL(p->title), "Preview");
        return;
    }
    gchar *base = g_path_get_basename(path.c_str());
    std::string title = std::string(base) + " - preview";
    if (p->title) gtk_label_set_text(GTK_LABEL(p->title), base);
    g_free(base);
    if (p->win) dlgframe::set_title(GTK_WINDOW(p->win), title.c_str());

    GFile *f = g_file_new_for_path(path.c_str());
    GFileInfo *info = g_file_query_info(f, "standard::type,standard::size,standard::content-type,time::modified",
                                        G_FILE_QUERY_INFO_NONE, nullptr, nullptr);
    g_object_unref(f);
    const char *ct = info ? g_file_info_get_content_type(info) : nullptr;

    bool archive = false;
    {
        gchar *bn = g_path_get_basename(path.c_str());
        archive = bn && avfs::is_archive_name(bn);
        g_free(bn);
    }
    if (info && g_file_info_get_file_type(info) == G_FILE_TYPE_DIRECTORY) {
        std::string s = "Folder: " + path + "\n\n";
        GFile *dir = g_file_new_for_path(path.c_str());
        GFileEnumerator *en = g_file_enumerate_children(dir, "standard::name,standard::type", G_FILE_QUERY_INFO_NONE,
                                                        nullptr, nullptr);
        std::vector<std::string> names;
        if (en) {
            while (GFileInfo *e = g_file_enumerator_next_file(en, nullptr, nullptr)) {
                std::string n = g_file_info_get_name(e);
                if (g_file_info_get_file_type(e) == G_FILE_TYPE_DIRECTORY) n += "/";
                names.push_back(n);
                g_object_unref(e);
                if (static_cast<int>(names.size()) >= kMaxEntries) break;
            }
            g_object_unref(en);
        }
        std::sort(names.begin(), names.end());
        for (const auto &n : names) s += n + "\n";
        if (static_cast<int>(names.size()) >= kMaxEntries) s += "...\n";
        set_text(p, s);
    } else if (archive) {                                         // an archive: its contents
        std::string why;
        if (avfs::ensure_mounted(&why)) {
            // Read in a thread: a big archive (a compressed tar, an image) can take a while, OpusFM stays usable.
            set_text(p, "Reading the archive…");
            struct ArcJob { Preview *p; std::string path, vpath; std::string text; };
            auto *job = new ArcJob{p, path, avfs::open_path(path), ""};
            GTask *task = g_task_new(nullptr, nullptr, [](GObject *, GAsyncResult *res, gpointer) {
                auto *j = static_cast<ArcJob *>(g_task_get_task_data(G_TASK(res)));
                // still the same preview, still on this archive (the cursor may have moved on meanwhile)
                if (j && g_preview == j->p && j->p->shown == j->path) set_text(j->p, j->text);
            }, nullptr);
            g_task_set_task_data(task, job, [](gpointer d) { delete static_cast<ArcJob *>(d); });
            g_task_run_in_thread(task, [](GTask *t, gpointer, gpointer data, GCancellable *) {
                auto *j = static_cast<ArcJob *>(data);
                GFile *root = g_file_new_for_path(j->vpath.c_str());
                std::vector<std::string> lines;
                list_tree(root, "", lines, 0);
                g_object_unref(root);
                for (const auto &l : lines) j->text += l + "\n";
                if (static_cast<int>(lines.size()) >= kMaxEntries) j->text += "...\n";
                if (lines.empty()) j->text = "(empty, or the archive cannot be read)\n";
                g_task_return_boolean(t, TRUE);
            });
            g_object_unref(task);
        } else {
            set_text(p, info_text(path, info) + "\n\n(" + why + ")");
        }
    } else if (webview::is_html(path) && webview::available()) { // HTML: the live page
        if (!p->web) {
            p->web = webview::widget();
            gtk_stack_add_named(GTK_STACK(p->stack), p->web, "web");
        }
        // shown once loaded: no flash of the previous page
        webview::load(p->web, path, [p, path] {
            if (g_preview == p && p->shown == path) gtk_stack_set_visible_child_name(GTK_STACK(p->stack), "web");
        });
    } else if (mdview::is_markdown(path)) {                      // Markdown: formatted, like the Markdown viewer
        if (p->md) gtk_stack_remove(GTK_STACK(p->stack), p->md);
        p->md = mdview::widget(path);
        if (p->md) {
            gtk_stack_add_named(GTK_STACK(p->stack), p->md, "md");
            gtk_stack_set_visible_child_name(GTK_STACK(p->stack), "md");
        } else {
            set_text(p, info_text(path, info));
        }
    } else if (ct && g_str_has_prefix(ct, "image/")) {
        // Read by gdk-pixbuf in a thread, like the image viewer: its loaders know WebP, AVIF, HEIC … (GTK's own only
        // PNG, JPEG, TIFF), and the turn of a photo (EXIF) is applied. Big pictures are read at most 2560 px.
        struct PicJob { Preview *p; std::string path; GdkTexture *tex = nullptr; };
        auto *job = new PicJob{p, path};
        GTask *task = g_task_new(nullptr, nullptr, [](GObject *, GAsyncResult *res, gpointer) {
            auto *j = static_cast<PicJob *>(g_task_get_task_data(G_TASK(res)));
            if (!j || g_preview != j->p || j->p->shown != j->path) return;   // the cursor moved on meanwhile
            if (j->tex) gtk_picture_set_paintable(GTK_PICTURE(j->p->pic), GDK_PAINTABLE(j->tex));
            else gtk_picture_set_filename(GTK_PICTURE(j->p->pic), j->path.c_str());   // GTK's own loader, last try
            gtk_stack_set_visible_child_name(GTK_STACK(j->p->stack), "image");
        }, nullptr);
        g_task_set_task_data(task, job, [](gpointer d) {
            auto *j = static_cast<PicJob *>(d);
            if (j->tex) g_object_unref(j->tex);
            delete j;
        });
        g_task_run_in_thread(task, [](GTask *t, gpointer, gpointer data, GCancellable *) {
            auto *j = static_cast<PicJob *>(data);
            int w = 0, h = 0;
            bool big = gdk_pixbuf_get_file_info(j->path.c_str(), &w, &h) && (w > 2560 || h > 2560);
            GdkPixbuf *pb = big ? gdk_pixbuf_new_from_file_at_size(j->path.c_str(), 2560, 2560, nullptr)
                                : gdk_pixbuf_new_from_file(j->path.c_str(), nullptr);
            if (pb) {
                if (GdkPixbuf *o = gdk_pixbuf_apply_embedded_orientation(pb)) { g_object_unref(pb); pb = o; }
                GBytes *bytes = gdk_pixbuf_read_pixel_bytes(pb);
                j->tex = gdk_memory_texture_new(gdk_pixbuf_get_width(pb), gdk_pixbuf_get_height(pb),
                                                gdk_pixbuf_get_has_alpha(pb) ? GDK_MEMORY_R8G8B8A8 : GDK_MEMORY_R8G8B8,
                                                bytes, static_cast<gsize>(gdk_pixbuf_get_rowstride(pb)));
                g_bytes_unref(bytes);
                g_object_unref(pb);
            }
            g_task_return_boolean(t, TRUE);
        });
        g_object_unref(task);
    } else if (ct && g_str_has_prefix(ct, "audio/") && !std::strstr(ct, "mpegurl") && !std::strstr(ct, "scpls")) {
        std::string head = info_text(path, info);                // music: its format and bit rate, read in a thread
        set_text(p, head);
        audioinfo::probe(path, [p, path, head](const audioinfo::Info &a) {
            if (!a.ok || g_preview != p || p->shown != path) return;
            size_t at = head.find("\nPath:");
            set_text(p, at == std::string::npos ? head + "\n" + a.lines : head.substr(0, at) + "\n" + a.lines + head.substr(at));
        });
    } else {
        std::string content;
        if (read_text(path, &content)) set_text(p, content, path);       // with the syntax colours of its language
        else set_text(p, info_text(path, info));
    }
    if (info) g_object_unref(info);
}

gboolean on_tick(gpointer pp) {
    auto *p = static_cast<Preview *>(pp);
    if (p != g_preview) return G_SOURCE_REMOVE;
    std::string now = p->current ? p->current() : std::string();
    if (now != p->shown) show(p, now);
    return G_SOURCE_CONTINUE;
}

gboolean on_key(GtkEventControllerKey *, guint kv, guint, GdkModifierType, gpointer p) {
    if (kv != GDK_KEY_Escape) return FALSE;
    gtk_window_close(GTK_WINDOW(static_cast<Preview *>(p)->win));
    return TRUE;
}

void on_destroy(GtkWidget *, gpointer pp) {
    auto *p = static_cast<Preview *>(pp);
    if (p->timer) g_source_remove(p->timer);
    if (g_preview == p) g_preview = nullptr;
    auto done = std::move(p->on_closed);
    delete p;
    if (done) done();
}

// The picture / text stack, the same in the window and in a lister.
void build_stack(Preview *p) {
    p->pic = gtk_picture_new();
    gtk_picture_set_can_shrink(GTK_PICTURE(p->pic), TRUE);
    gtk_picture_set_content_fit(GTK_PICTURE(p->pic), GTK_CONTENT_FIT_SCALE_DOWN);   // 1:1, only a bigger one shrinks
#ifdef HAVE_GTKSOURCEVIEW
    {   // the same look as the built-in editor: syntax colours, line numbers, the light / dark scheme of the theme
        GtkSourceBuffer *sb = gtk_source_buffer_new(nullptr);
        gtk_source_buffer_set_highlight_syntax(sb, TRUE);
        GtkSettings *st = gtk_settings_get_default();
        gboolean prefer = FALSE;
        gchar *theme = nullptr;
        g_object_get(st, "gtk-application-prefer-dark-theme", &prefer, "gtk-theme-name", &theme, nullptr);
        bool dark = prefer;
        if (theme) {
            gchar *low = g_ascii_strdown(theme, -1);
            if (std::strstr(low, "dark")) dark = true;
            g_free(low);
        }
        g_free(theme);
        if (GtkSourceStyleScheme *scheme = syntaxtheme::scheme(dark)) gtk_source_buffer_set_style_scheme(sb, scheme);
        p->text = gtk_source_view_new_with_buffer(sb);
        g_object_unref(sb);
        gtk_source_view_set_show_line_numbers(GTK_SOURCE_VIEW(p->text), TRUE);
    }
#else
    p->text = gtk_text_view_new();
#endif
    gtk_text_view_set_editable(GTK_TEXT_VIEW(p->text), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(p->text), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(p->text), TRUE);
    gtk_widget_add_css_class(p->text, "opusfm-code");   // Settings → Fonts → Editor and viewer
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(p->text), 8);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(p->text), 6);
    p->buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(p->text));
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), p->text);
    p->stack = gtk_stack_new();
    gtk_widget_set_vexpand(p->stack, TRUE);
    gtk_stack_add_named(GTK_STACK(p->stack), scroll, "text");
    gtk_stack_add_named(GTK_STACK(p->stack), p->pic, "image");
}

}  // namespace

bool is_open() { return g_preview != nullptr; }
bool is_in_lister() { return g_preview && g_preview->slot; }

void close() {
    if (!g_preview) return;
    if (g_preview->win) {
        gtk_window_close(GTK_WINDOW(g_preview->win));
    } else if (g_preview->slot && g_preview->content) {
        gtk_stack_remove(GTK_STACK(g_preview->slot), g_preview->content);     // destroys it: on_destroy cleans up
    }
}

void open_in(GtkWidget *slot, std::function<std::string()> current, std::function<void()> on_closed, bool name_at_bottom) {
    if (g_preview) { close(); return; }
    auto *p = new Preview;
    g_preview = p;
    p->current = std::move(current);
    p->on_closed = std::move(on_closed);
    p->slot = slot;
    build_stack(p);
    p->content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_add_css_class(p->content, "pane");                // looks like a lister (frame, colours)
    p->title = gtk_label_new("Preview");
    gtk_widget_add_css_class(p->title, "pane-status");
    gtk_label_set_ellipsize(GTK_LABEL(p->title), PANGO_ELLIPSIZE_MIDDLE);
    gtk_widget_set_margin_start(p->title, 6);
    gtk_widget_set_margin_end(p->title, 6);
    if (name_at_bottom) {                                          // where the panels have their status line
        gtk_widget_set_margin_bottom(p->title, 6);
        gtk_box_append(GTK_BOX(p->content), p->stack);
        gtk_box_append(GTK_BOX(p->content), p->title);
    } else {
        gtk_widget_set_margin_top(p->title, 6);
        gtk_box_append(GTK_BOX(p->content), p->title);
        gtk_box_append(GTK_BOX(p->content), p->stack);
    }
    g_signal_connect(p->content, "destroy", G_CALLBACK(on_destroy), p);
    gtk_stack_add_named(GTK_STACK(slot), p->content, "preview");
    gtk_stack_set_visible_child_name(GTK_STACK(slot), "preview");
    show(p, p->current ? p->current() : std::string());
    p->timer = g_timeout_add(350, on_tick, p);
}

void toggle(GtkWindow *parent, std::function<std::string()> current, int width, int height,
            std::function<void(int, int)> save_size) {
    if (g_preview) {
        close();
        return;
    }
    auto *p = new Preview;
    g_preview = p;
    p->current = std::move(current);
    p->save_size = std::move(save_size);

    p->win = gtk_window_new();
    if (parent) gtk_window_set_transient_for(GTK_WINDOW(p->win), parent);
    gtk_window_set_default_size(GTK_WINDOW(p->win), width > 100 ? width : 520, height > 100 ? height : 620);
    dlgframe::header(GTK_WINDOW(p->win), "Preview - OpusFM");   // the title bar of all OpusFM windows
    g_object_set_data(G_OBJECT(p->win), "dlgframe-no-esc", GINT_TO_POINTER(1));   // its keys as before: Esc is not "close" here
    // the size is remembered (the position is up to the compositor on Wayland)
    g_signal_connect(p->win, "close-request", G_CALLBACK(+[](GtkWindow *w, gpointer pp) -> gboolean {
        auto *q = static_cast<Preview *>(pp);
        if (q->save_size) q->save_size(gtk_widget_get_width(GTK_WIDGET(w)), gtk_widget_get_height(GTK_WIDGET(w)));
        return FALSE;
    }), p);

    build_stack(p);
    gtk_window_set_child(GTK_WINDOW(p->win), p->stack);

    GtkEventController *keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(on_key), p);
    gtk_widget_add_controller(p->win, keys);
    g_signal_connect(p->win, "destroy", G_CALLBACK(on_destroy), p);

    show(p, p->current ? p->current() : std::string());
    p->timer = g_timeout_add(350, on_tick, p);
    gtk_window_present(GTK_WINDOW(p->win));
    // The preview follows the cursor of the file manager, so the keyboard stays in the main window.
    if (parent) {
        g_object_ref(parent);
        g_idle_add_once(+[](gpointer w) {
            gtk_window_present(GTK_WINDOW(w));
            g_object_unref(w);
        }, parent);
    }
}

}  // namespace preview
