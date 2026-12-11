// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// version – see version.hh.
#include "version.hh"
#include "dlgframe.hh"

#include <gio/gio.h>

#include <cstring>
#include <memory>

namespace version {

namespace {

struct Result {
    std::string path, name;
    bool exec = false;                   // a program: `--version` can be asked
    std::string version, source;         // what was found and where it came from
    std::string comment;                 // the comment the file has now (user.xdg.comment)
};

struct Dlg {
    GtkWidget *win = nullptr, *run = nullptr, *save = nullptr, *status = nullptr;
    std::vector<Result> rows;
    std::vector<GtkWidget *> ver_labels, src_labels, note_labels;
    GCancellable *cancel = nullptr;
    bool busy = false;
    ~Dlg() { if (cancel) g_object_unref(cancel); }
};

std::string first_version(const std::string &text) {
    GRegex *re = g_regex_new("[0-9]+(\\.[0-9]+)+[0-9a-z.+_-]*", G_REGEX_DEFAULT, G_REGEX_MATCH_DEFAULT, nullptr);
    std::string out;
    GMatchInfo *mi = nullptr;
    if (re && g_regex_match(re, text.c_str(), G_REGEX_MATCH_DEFAULT, &mi)) {
        gchar *m = g_match_info_fetch(mi, 0);
        if (m) out = m;
        g_free(m);
    }
    if (mi) g_match_info_free(mi);
    if (re) g_regex_unref(re);
    return out;
}

// Runs a command without a shell, stdin closed, at most `secs` seconds; stdout + stderr.
std::string run(const std::vector<std::string> &args, int secs, bool *ok = nullptr) {
    std::vector<const char *> av;
    for (const auto &a : args) av.push_back(a.c_str());
    av.push_back(nullptr);
    GSubprocess *sp = g_subprocess_newv(av.data(), static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDIN_PIPE |
                                        G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_MERGE), nullptr);
    if (ok) *ok = false;
    if (!sp) return "";
    // A program that does not end in time is stopped: the timer (in the main loop) cancels the wait, then force_exit.
    GCancellable *c = g_cancellable_new();
    g_timeout_add_seconds_full(G_PRIORITY_DEFAULT, static_cast<guint>(secs), [](gpointer p) -> gboolean {
        g_cancellable_cancel(G_CANCELLABLE(p));
        return G_SOURCE_REMOVE;
    }, g_object_ref(c), g_object_unref);
    char *out = nullptr;
    bool done = g_subprocess_communicate_utf8(sp, "", c, &out, nullptr, nullptr);
    if (!done) g_subprocess_force_exit(sp);
    if (ok) *ok = done && g_subprocess_get_successful(sp);
    std::string s = out ? out : "";
    g_free(out);
    g_object_unref(sp);
    g_object_unref(c);
    return s;
}

// The version of one file from the sources that need nothing to run: the package, $VER:, the library name.
void find_static(Result &r) {
    std::vector<std::string> found, from;
    // 1) shared library: libfoo.so.1.2.3
    {
        size_t so = r.name.find(".so.");
        if (so != std::string::npos) {
            std::string v = r.name.substr(so + 4);
            if (!v.empty() && g_ascii_isdigit(v[0])) { found.push_back(v); from.push_back("library name"); }
        }
    }
    // 2) Amiga: a "$VER: name 1.2 (date)" string inside the file (read up to 8 MB)
    {
        GFile *f = g_file_new_for_path(r.path.c_str());
        GFileInputStream *in = g_file_read(f, nullptr, nullptr);
        if (in) {
            std::string data;
            std::vector<char> buf(256 * 1024);
            gssize n;
            while (data.size() < 8u * 1024 * 1024 &&
                   (n = g_input_stream_read(G_INPUT_STREAM(in), buf.data(), buf.size(), nullptr, nullptr)) > 0)
                data.append(buf.data(), static_cast<size_t>(n));
            g_object_unref(in);
            size_t at = data.find("$VER:");
            if (at != std::string::npos) {
                size_t e = at + 5;
                while (e < data.size() && e - at < 160 && data[e] != '\0' && data[e] != '\n' && data[e] != '\r') ++e;
                std::string v = data.substr(at + 5, e - at - 5);
                while (!v.empty() && v.front() == ' ') v.erase(0, 1);
                gchar *valid = g_utf8_make_valid(v.c_str(), static_cast<gssize>(v.size()));
                if (*valid) { found.push_back(valid); from.push_back("$VER:"); }
                g_free(valid);
            }
        }
        g_object_unref(f);
    }
    // 3) Gentoo: the package that installed the file (qfile from app-portage/portage-utils)
    if (gchar *q = g_find_program_in_path("qfile")) {
        g_free(q);
        bool ok = false;
        std::string out = run({"qfile", "-qvC", r.path}, 10, &ok);   // -q only the atom, -v with its version, -C no colour codes
        size_t nl = out.find('\n');
        if (nl != std::string::npos) out = out.substr(0, nl);
        while (!out.empty() && (out.back() == ' ' || out.back() == '\r')) out.pop_back();
        if (ok && !out.empty()) { found.push_back(out); from.push_back("Gentoo package"); }
    }
    for (size_t i = 0; i < found.size(); ++i) {
        r.version += (i ? "  ·  " : "") + found[i];
        r.source += (i ? ", " : "") + from[i];
    }
}

// The program itself: `path --version` (runs it!).
void find_exec(Result &r) {
    std::string out = run({r.path, "--version"}, 3);
    std::string v = first_version(out);
    if (v.empty()) return;
    r.version += (r.version.empty() ? "" : "  ·  ") + v;
    r.source += std::string(r.source.empty() ? "" : ", ") + "--version";
}

void show_rows(Dlg *d) {
    for (size_t i = 0; i < d->rows.size(); ++i) {
        const Result &r = d->rows[i];
        gtk_label_set_text(GTK_LABEL(d->ver_labels[i]), r.version.empty() ? "—" : r.version.c_str());
        gtk_label_set_text(GTK_LABEL(d->src_labels[i]), r.source.c_str());
        gtk_label_set_text(GTK_LABEL(d->note_labels[i]), r.comment.c_str());
    }
}

// Looks the versions up in a thread; `exec` = also run the programs with --version.
void look_up(Dlg *d, bool exec) {
    if (d->busy) return;
    d->busy = true;
    gtk_label_set_text(GTK_LABEL(d->status), exec ? "Asking the programs…" : "Looking up the versions…");
    gtk_widget_set_sensitive(d->run, FALSE);
    gtk_widget_set_sensitive(d->save, FALSE);
    struct Job { Dlg *d; std::vector<Result> rows; bool exec; GCancellable *cancel; };
    auto *job = new Job{d, d->rows, exec, G_CANCELLABLE(g_object_ref(d->cancel))};
    GTask *task = g_task_new(nullptr, nullptr, [](GObject *, GAsyncResult *res, gpointer) {
        auto *j = static_cast<Job *>(g_task_get_task_data(G_TASK(res)));
        if (!j || g_cancellable_is_cancelled(j->cancel)) return;       // the dialog is gone
        Dlg *dd = j->d;
        dd->rows = j->rows;
        dd->busy = false;
        show_rows(dd);
        bool any_exec = false, any_found = false;
        for (const auto &r : dd->rows) { any_exec |= r.exec; any_found |= !r.version.empty(); }
        gtk_widget_set_sensitive(dd->run, any_exec && !j->exec);
        gtk_widget_set_sensitive(dd->save, any_found);
        gtk_label_set_text(GTK_LABEL(dd->status), any_found ? "" : "No version found.");
    }, nullptr);
    g_task_set_task_data(task, job, [](gpointer p) {
        auto *j = static_cast<Job *>(p);
        g_object_unref(j->cancel);
        delete j;
    });
    g_task_run_in_thread(task, [](GTask *t, gpointer, gpointer data, GCancellable *) {
        auto *j = static_cast<Job *>(data);
        for (auto &r : j->rows) {
            if (g_cancellable_is_cancelled(j->cancel)) break;
            if (j->exec) { if (r.exec) find_exec(r); }
            else find_static(r);
        }
        g_task_return_boolean(t, TRUE);
    });
    g_object_unref(task);
}

// The found version becomes the file's comment (user.xdg.comment), like an Amiga file note.
void save_comments(Dlg *d) {
    int saved = 0, failed = 0;
    std::string why;
    for (size_t i = 0; i < d->rows.size(); ++i) {
        Result &r = d->rows[i];
        if (r.version.empty()) continue;
        GFile *f = g_file_new_for_path(r.path.c_str());
        GError *err = nullptr;
        if (g_file_set_attribute_string(f, "xattr::xdg.comment", r.version.c_str(), G_FILE_QUERY_INFO_NONE, nullptr, &err)) {
            r.comment = r.version;
            ++saved;
        } else {
            ++failed;
            if (err && why.empty()) why = err->message;
        }
        if (err) g_error_free(err);
        g_object_unref(f);
    }
    show_rows(d);
    std::string s = std::to_string(saved) + (saved == 1 ? " comment saved" : " comments saved");
    if (failed) s += ", " + std::to_string(failed) + " not saved (" + why + " – the file system may not keep comments)";
    gtk_label_set_text(GTK_LABEL(d->status), s.c_str());
}

GtkWidget *cell(const std::string &text, bool dim, bool expand, PangoEllipsizeMode ell = PANGO_ELLIPSIZE_END) {
    GtkWidget *l = gtk_label_new(text.c_str());
    gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(l), ell);
    gtk_label_set_selectable(GTK_LABEL(l), FALSE);
    gtk_widget_set_hexpand(l, expand);
    if (dim) gtk_widget_add_css_class(l, "ver-dim");
    return l;
}

}  // namespace

void open(GtkWindow *parent, const std::vector<std::string> &paths) {
    static bool css_done = false;
    if (!css_done) {
        css_done = true;
        GtkCssProvider *cp = gtk_css_provider_new();
        gtk_css_provider_load_from_string(cp,
            ".ver-table { border: 1px solid alpha(currentColor, 0.18); border-radius: 6px; }"
            ".ver-head { padding: 4px 8px; background: alpha(currentColor, 0.06); border-bottom: 1px solid alpha(currentColor, 0.12); }"
            ".ver-row { padding: 3px 8px; }"
            ".ver-dim { opacity: 0.65; }");
        gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_unref(cp);
    }
    if (paths.empty()) return;
    auto *d = new Dlg;
    d->cancel = g_cancellable_new();
    for (const auto &p : paths) {
        Result r;
        r.path = p;
        gchar *b = g_path_get_basename(p.c_str());
        r.name = b;
        g_free(b);
        GFile *f = g_file_new_for_path(p.c_str());
        GFileInfo *fi = g_file_query_info(f, "standard::type,unix::mode,xattr::xdg.comment", G_FILE_QUERY_INFO_NONE, nullptr, nullptr);
        if (fi) {
            guint32 mode = g_file_info_get_attribute_uint32(fi, "unix::mode");
            r.exec = g_file_info_get_file_type(fi) == G_FILE_TYPE_REGULAR && (mode & 0111) != 0;
            if (const char *c = g_file_info_get_attribute_string(fi, "xattr::xdg.comment")) r.comment = c;
            g_object_unref(fi);
        }
        g_object_unref(f);
        d->rows.push_back(r);
    }

    d->win = gtk_window_new();
    dlgframe::header(GTK_WINDOW(d->win), "Version");
    if (parent) gtk_window_set_transient_for(GTK_WINDOW(d->win), parent);
    gtk_window_set_modal(GTK_WINDOW(d->win), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(d->win), 820, -1);

    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_top(box, 14);
    gtk_widget_set_margin_bottom(box, 6);
    gtk_widget_set_margin_start(box, 14);
    gtk_widget_set_margin_end(box, 14);

    // the table: Name | Version | From | Comment, about 10 rows, then it scrolls
    GtkWidget *table = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(table, "ver-table");
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(grid), 16);
    auto add_row = [&](int r, GtkWidget *a, GtkWidget *b, GtkWidget *c, GtkWidget *e, const char *css) {
        for (GtkWidget *w : {a, b, c, e}) gtk_widget_add_css_class(w, css);
        gtk_grid_attach(GTK_GRID(grid), a, 0, r, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), b, 1, r, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), c, 2, r, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), e, 3, r, 1, 1);
    };
    add_row(0, cell("Name", true, true), cell("Version", true, true), cell("From", true, false), cell("Comment", true, true), "ver-head");
    for (size_t i = 0; i < d->rows.size(); ++i) {
        const Result &r = d->rows[i];
        GtkWidget *n = cell(r.name, false, true, PANGO_ELLIPSIZE_MIDDLE);
        gtk_widget_set_size_request(n, 180, -1);
        GtkWidget *v = cell("…", false, true);
        gtk_label_set_selectable(GTK_LABEL(v), TRUE);
        GtkWidget *s = cell("", true, false);
        GtkWidget *c = cell(r.comment, true, true);
        d->ver_labels.push_back(v);
        d->src_labels.push_back(s);
        d->note_labels.push_back(c);
        add_row(static_cast<int>(i) + 1, n, v, s, c, "ver-row");
    }
    GtkWidget *sw = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(sw), TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(sw), 300);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), grid);
    gtk_box_append(GTK_BOX(table), sw);
    gtk_box_append(GTK_BOX(box), table);
    d->status = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(d->status), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(d->status), TRUE);
    gtk_widget_add_css_class(d->status, "ver-dim");
    gtk_box_append(GTK_BOX(box), d->status);
    gtk_box_append(GTK_BOX(outer), box);

    GtkWidget *row = dlgframe::button_row();
    GtkWidget *close = gtk_button_new_with_label("Close");
    d->run = gtk_button_new_with_label("Ask the programs (--version)");
    gtk_widget_set_tooltip_text(d->run, "Runs the selected programs with --version. Only for programs you trust.");
    d->save = gtk_button_new_with_label("Save as comment");
    gtk_widget_set_tooltip_text(d->save, "Stores the version as the file's comment (user.xdg.comment), like an Amiga file note");
    gtk_widget_add_css_class(d->save, "suggested-action");
    gtk_box_append(GTK_BOX(row), close);
    gtk_box_append(GTK_BOX(row), d->run);
    gtk_box_append(GTK_BOX(row), d->save);
    gtk_box_append(GTK_BOX(outer), row);
    gtk_window_set_child(GTK_WINDOW(d->win), outer);

    g_signal_connect_swapped(close, "clicked", G_CALLBACK(gtk_window_close), d->win);
    g_signal_connect(d->run, "clicked", G_CALLBACK(+[](GtkButton *, gpointer p) { look_up(static_cast<Dlg *>(p), true); }), d);
    g_signal_connect(d->save, "clicked", G_CALLBACK(+[](GtkButton *, gpointer p) { save_comments(static_cast<Dlg *>(p)); }), d);
    GtkEventController *k = gtk_event_controller_key_new();
    g_signal_connect(k, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey *, guint kv, guint, GdkModifierType, gpointer w) -> gboolean {
        if (kv != GDK_KEY_Escape) return FALSE;
        gtk_window_close(GTK_WINDOW(w));
        return TRUE;
    }), d->win);
    gtk_widget_add_controller(d->win, k);
    g_signal_connect(d->win, "destroy", G_CALLBACK(+[](GtkWidget *, gpointer p) {
        auto *dd = static_cast<Dlg *>(p);
        g_cancellable_cancel(dd->cancel);       // a look-up still running writes nothing into the closed window
        delete dd;
    }), d);

    gtk_window_present(GTK_WINDOW(d->win));
    look_up(d, false);
}

}  // namespace version
