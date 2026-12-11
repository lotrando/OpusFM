// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// checksum – see checksum.hh. The look follows the Version window (dlgframe variant B, a table that scrolls).
#include "checksum.hh"
#include "dlgframe.hh"

#include <gio/gio.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <map>

namespace checksum {

namespace {

const GChecksumType kTypes[] = {G_CHECKSUM_MD5, G_CHECKSUM_SHA1, G_CHECKSUM_SHA256, G_CHECKSUM_SHA512};
const char *const kNames[] = {"MD5", "SHA-1", "SHA-256", "SHA-512", nullptr};
const char *const kTools[] = {"md5sum", "sha1sum", "sha256sum", "sha512sum"};

struct Row {
    std::string path, name;
    bool is_file = true;
    std::string sum;          // lower-case hex, "" = not (yet) computed
    std::string error;
};

struct Dlg {
    GtkWidget *win = nullptr, *algo = nullptr, *expect = nullptr, *copy = nullptr, *status = nullptr;
    std::vector<Row> rows;
    std::vector<GtkWidget *> sum_labels, mark_labels;
    GCancellable *cancel = nullptr;    // of the running job
    int gen = 0;                       // a job of an older generation is ignored (the algorithm was changed)
    ~Dlg() { if (cancel) g_object_unref(cancel); }
};

// Progress of a running job: the thread sets it, a timer shows it.
struct Job {
    Dlg *d;
    int gen;
    GChecksumType type;
    std::vector<Row> rows;
    GCancellable *cancel;
    std::atomic<int> done{0};
};

std::string hash_file(const std::string &path, GChecksumType type, GCancellable *c, std::string &err) {
    GFile *f = g_file_new_for_path(path.c_str());
    GError *e = nullptr;
    GFileInputStream *in = g_file_read(f, c, &e);
    g_object_unref(f);
    if (!in) {
        err = e ? e->message : "cannot read";
        if (e) g_error_free(e);
        return "";
    }
    GChecksum *cs = g_checksum_new(type);
    std::vector<guchar> buf(1024 * 1024);
    gssize n;
    while ((n = g_input_stream_read(G_INPUT_STREAM(in), buf.data(), buf.size(), c, &e)) > 0)
        g_checksum_update(cs, buf.data(), n);
    std::string out;
    if (n < 0) {
        err = e ? e->message : "read error";
        if (e) g_error_free(e);
    } else {
        out = g_checksum_get_string(cs);
    }
    g_checksum_free(cs);
    g_object_unref(in);
    return out;
}

std::string clean(const char *s) {          // a pasted sum: no spaces, lower case, only the first word
    std::string out;
    for (const char *p = s; p && *p; ++p) {
        if (g_ascii_isspace(*p)) { if (!out.empty()) break; continue; }
        out += g_ascii_tolower(*p);
    }
    return out;
}

void show(Dlg *d) {
    std::string want = clean(gtk_editable_get_text(GTK_EDITABLE(d->expect)));
    std::map<std::string, std::vector<size_t>> same;        // files with the same contents
    for (size_t i = 0; i < d->rows.size(); ++i)
        if (!d->rows[i].sum.empty()) same[d->rows[i].sum].push_back(i);
    int matches = 0;
    for (size_t i = 0; i < d->rows.size(); ++i) {
        const Row &r = d->rows[i];
        GtkLabel *s = GTK_LABEL(d->sum_labels[i]), *m = GTK_LABEL(d->mark_labels[i]);
        gtk_widget_remove_css_class(GTK_WIDGET(m), "cs-ok");
        gtk_widget_remove_css_class(GTK_WIDGET(m), "cs-bad");
        if (!r.is_file) { gtk_label_set_text(s, "(a folder)"); gtk_label_set_text(m, ""); continue; }
        if (!r.error.empty()) { gtk_label_set_text(s, r.error.c_str()); gtk_label_set_text(m, ""); continue; }
        gtk_label_set_text(s, r.sum.empty() ? "…" : r.sum.c_str());
        std::string mark;
        if (!r.sum.empty() && !want.empty()) {
            if (r.sum == want) { mark = "✓ matches"; ++matches; gtk_widget_add_css_class(GTK_WIDGET(m), "cs-ok"); }
            else { mark = "✗ differs"; gtk_widget_add_css_class(GTK_WIDGET(m), "cs-bad"); }
        } else if (!r.sum.empty() && same[r.sum].size() > 1) {
            size_t other = same[r.sum][0] == i ? same[r.sum][1] : same[r.sum][0];
            mark = "= " + d->rows[other].name;
        }
        gtk_label_set_text(m, mark.c_str());
    }
    if (!want.empty() && gtk_widget_get_sensitive(d->copy))
        gtk_label_set_text(GTK_LABEL(d->status), matches ? (std::to_string(matches) + (matches == 1 ? " file matches." : " files match.")).c_str()
                                                         : "No file matches the given sum.");
}

void compute(Dlg *d) {
    if (d->cancel) { g_cancellable_cancel(d->cancel); g_object_unref(d->cancel); }
    d->cancel = g_cancellable_new();
    ++d->gen;
    for (Row &r : d->rows) { r.sum.clear(); r.error.clear(); }
    gtk_widget_set_sensitive(d->copy, FALSE);
    show(d);
    guint sel = gtk_drop_down_get_selected(GTK_DROP_DOWN(d->algo));
    auto *job = new Job{d, d->gen, kTypes[std::min<guint>(sel, 3)], d->rows, G_CANCELLABLE(g_object_ref(d->cancel))};
    gtk_label_set_text(GTK_LABEL(d->status), "Computing…");

    // the progress line, twice a second, while the job runs (the job keeps a reference to itself through the task)
    GTask *task = g_task_new(nullptr, nullptr, [](GObject *, GAsyncResult *res, gpointer) {
        auto *j = static_cast<Job *>(g_task_get_task_data(G_TASK(res)));
        if (!j || g_cancellable_is_cancelled(j->cancel) || j->gen != j->d->gen) return;
        Dlg *dd = j->d;
        dd->rows = j->rows;
        gtk_widget_set_sensitive(dd->copy, TRUE);
        int errors = 0;
        for (const Row &r : dd->rows) errors += !r.error.empty();
        gtk_label_set_text(GTK_LABEL(dd->status), errors ? (std::to_string(errors) + " file(s) could not be read.").c_str() : "");
        show(dd);
    }, nullptr);
    g_task_set_task_data(task, job, [](gpointer p) {
        auto *j = static_cast<Job *>(p);
        g_object_unref(j->cancel);
        delete j;
    });
    g_object_ref(task);                        // for the progress timer
    g_timeout_add_full(G_PRIORITY_DEFAULT, 500, [](gpointer p) -> gboolean {
        GTask *t = G_TASK(p);
        if (g_task_get_completed(t)) return G_SOURCE_REMOVE;
        auto *j = static_cast<Job *>(g_task_get_task_data(t));
        if (g_cancellable_is_cancelled(j->cancel) || j->gen != j->d->gen) return G_SOURCE_REMOVE;
        int n = 0;
        for (const Row &r : j->rows) n += r.is_file;
        std::string s = "Computing… " + std::to_string(j->done.load()) + " / " + std::to_string(n);
        gtk_label_set_text(GTK_LABEL(j->d->status), s.c_str());
        return G_SOURCE_CONTINUE;
    }, task, g_object_unref);
    g_task_run_in_thread(task, [](GTask *t, gpointer, gpointer data, GCancellable *) {
        auto *j = static_cast<Job *>(data);
        for (Row &r : j->rows) {
            if (g_cancellable_is_cancelled(j->cancel)) break;
            if (!r.is_file) continue;
            r.sum = hash_file(r.path, j->type, j->cancel, r.error);
            ++j->done;
        }
        g_task_return_boolean(t, TRUE);
    });
    g_object_unref(task);
}

// The sums as `sha256sum` writes them ("sum  name"), so `sha256sum -c` can check them later.
void copy_sums(Dlg *d) {
    std::string text;
    for (const Row &r : d->rows)
        if (!r.sum.empty()) text += r.sum + "  " + r.name + "\n";
    gdk_clipboard_set_text(gtk_widget_get_clipboard(d->win), text.c_str());
    guint sel = gtk_drop_down_get_selected(GTK_DROP_DOWN(d->algo));
    std::string s = std::string("Copied (the format of ") + kTools[std::min<guint>(sel, 3)] + ").";
    gtk_label_set_text(GTK_LABEL(d->status), s.c_str());
}

// ---- saving: SHA256SUMS (MD5SUMS …) next to the files, or a file of your choice; the format of sha256sum

const char *const kSumsFile[] = {"MD5SUMS", "SHA1SUMS", "SHA256SUMS", "SHA512SUMS"};

std::string sums_text(Dlg *d) {
    std::string text;
    for (const Row &r : d->rows)
        if (!r.sum.empty()) text += r.sum + "  " + r.name + "\n";
    return text;
}

guint algo_of(Dlg *d) { return std::min<guint>(gtk_drop_down_get_selected(GTK_DROP_DOWN(d->algo)), 3); }

std::string files_dir(Dlg *d) {
    if (d->rows.empty()) return "";
    gchar *dir = g_path_get_dirname(d->rows.front().path.c_str());
    std::string s = dir;
    g_free(dir);
    return s;
}

void write_sums(Dlg *d, const std::string &path) {
    std::string text = sums_text(d);
    GError *e = nullptr;
    std::string s;
    if (g_file_set_contents(path.c_str(), text.c_str(), static_cast<gssize>(text.size()), &e)) {
        s = "Saved: " + path + "   (check: " + kTools[algo_of(d)] + " -c in the folder of the files)";
    } else {
        s = std::string("Not saved: ") + (e ? e->message : "?");
        if (e) g_error_free(e);
    }
    gtk_label_set_text(GTK_LABEL(d->status), s.c_str());
}

bool nothing_yet(Dlg *d) {
    if (!sums_text(d).empty()) return false;
    gtk_label_set_text(GTK_LABEL(d->status), "No sums yet (the files are still being read).");
    return true;
}

// Next to the files (the folder of the first one); an existing file is replaced only after asking.
void save_here(Dlg *d) {
    if (nothing_yet(d)) return;
    std::string dir = files_dir(d);
    gchar *p = g_build_filename(dir.c_str(), kSumsFile[algo_of(d)], nullptr);
    std::string path = p;
    g_free(p);
    if (!g_file_test(path.c_str(), G_FILE_TEST_EXISTS)) { write_sums(d, path); return; }
    GtkAlertDialog *a = gtk_alert_dialog_new("%s already exists", kSumsFile[algo_of(d)]);
    gtk_alert_dialog_set_detail(a, ("Replace " + path + "?").c_str());
    const char *buttons[] = {"Cancel", "Replace", nullptr};
    gtk_alert_dialog_set_buttons(a, buttons);
    gtk_alert_dialog_set_cancel_button(a, 0);
    gtk_alert_dialog_set_default_button(a, 1);
    struct Ask { Dlg *d; std::string path; };
    gtk_alert_dialog_choose(a, GTK_WINDOW(d->win), nullptr, [](GObject *src, GAsyncResult *res, gpointer q) {
        auto *ask = static_cast<Ask *>(q);
        int b = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(src), res, nullptr);
        if (b == 1) write_sums(ask->d, ask->path);
        delete ask;
    }, new Ask{d, path});
    g_object_unref(a);
}

// A file of your choice (the dialog starts in the folder of the files, with the usual name).
void save_as(Dlg *d) {
    if (nothing_yet(d)) return;
    GtkFileDialog *fd = gtk_file_dialog_new();
    gtk_file_dialog_set_title(fd, "Save the checksums");
    gtk_file_dialog_set_initial_name(fd, kSumsFile[algo_of(d)]);
    GFile *dir = g_file_new_for_path(files_dir(d).c_str());
    gtk_file_dialog_set_initial_folder(fd, dir);
    g_object_unref(dir);
    gtk_file_dialog_save(fd, GTK_WINDOW(d->win), nullptr, [](GObject *src, GAsyncResult *res, gpointer q) {
        GFile *f = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(src), res, nullptr);
        if (!f) return;                                   // cancelled
        if (char *p = g_file_get_path(f)) {
            write_sums(static_cast<Dlg *>(q), p);
            g_free(p);
        }
        g_object_unref(f);
    }, d);
    g_object_unref(fd);
}

GtkWidget *cell(const std::string &text, bool dim, bool expand, PangoEllipsizeMode ell = PANGO_ELLIPSIZE_END) {
    GtkWidget *l = gtk_label_new(text.c_str());
    gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(l), ell);
    gtk_widget_set_hexpand(l, expand);
    if (dim) gtk_widget_add_css_class(l, "cs-dim");
    return l;
}

}  // namespace

void open(GtkWindow *parent, const std::vector<std::string> &paths) {
    static bool css_done = false;
    if (!css_done) {
        css_done = true;
        GtkCssProvider *cp = gtk_css_provider_new();
        gtk_css_provider_load_from_string(cp,
            ".cs-table { border: 1px solid alpha(currentColor, 0.18); border-radius: 6px; }"
            ".cs-head { padding: 4px 8px; background: alpha(currentColor, 0.06); border-bottom: 1px solid alpha(currentColor, 0.12); }"
            ".cs-row { padding: 3px 8px; }"
            ".cs-dim { opacity: 0.65; }"
            ".cs-ok { color: #57e389; } .cs-bad { color: #f66151; }");
        gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_unref(cp);
    }
    if (paths.empty()) return;
    auto *d = new Dlg;
    for (const auto &p : paths) {
        Row r;
        r.path = p;
        gchar *b = g_path_get_basename(p.c_str());
        r.name = b;
        g_free(b);
        r.is_file = !g_file_test(p.c_str(), G_FILE_TEST_IS_DIR);
        d->rows.push_back(r);
    }

    d->win = gtk_window_new();
    dlgframe::header(GTK_WINDOW(d->win), "Checksum");
    if (parent) gtk_window_set_transient_for(GTK_WINDOW(d->win), parent);
    gtk_window_set_modal(GTK_WINDOW(d->win), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(d->win), 900, -1);

    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_top(box, 14);
    gtk_widget_set_margin_bottom(box, 6);
    gtk_widget_set_margin_start(box, 14);
    gtk_widget_set_margin_end(box, 14);

    GtkWidget *top = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(top), 10);
    gtk_grid_set_row_spacing(GTK_GRID(top), 6);
    GtkWidget *la = gtk_label_new("Checksum");
    gtk_label_set_xalign(GTK_LABEL(la), 1.0f);
    d->algo = gtk_drop_down_new_from_strings(kNames);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(d->algo), 2);   // SHA-256
    gtk_widget_set_halign(d->algo, GTK_ALIGN_START);
    GtkWidget *le = gtk_label_new("Compare with");
    gtk_label_set_xalign(GTK_LABEL(le), 1.0f);
    d->expect = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(d->expect), "paste the sum from the web page (optional)");
    gtk_widget_set_hexpand(d->expect, TRUE);
    gtk_grid_attach(GTK_GRID(top), la, 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(top), d->algo, 1, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(top), le, 0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(top), d->expect, 1, 1, 1, 1);
    gtk_box_append(GTK_BOX(box), top);

    GtkWidget *table = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(table, "cs-table");
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(grid), 16);
    auto add_row = [&](int r, GtkWidget *a, GtkWidget *b, GtkWidget *c, const char *css) {
        for (GtkWidget *w : {a, b, c}) gtk_widget_add_css_class(w, css);
        gtk_grid_attach(GTK_GRID(grid), a, 0, r, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), b, 1, r, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), c, 2, r, 1, 1);
    };
    add_row(0, cell("Name", true, false), cell("Checksum", true, true), cell("", true, false), "cs-head");
    for (size_t i = 0; i < d->rows.size(); ++i) {
        GtkWidget *n = cell(d->rows[i].name, false, false, PANGO_ELLIPSIZE_MIDDLE);
        gtk_widget_set_size_request(n, 200, -1);
        GtkWidget *s = cell("…", false, true, PANGO_ELLIPSIZE_MIDDLE);
        gtk_widget_add_css_class(s, "monospace");
        gtk_label_set_selectable(GTK_LABEL(s), TRUE);
        GtkWidget *m = cell("", false, false);
        gtk_widget_set_size_request(m, 110, -1);
        d->sum_labels.push_back(s);
        d->mark_labels.push_back(m);
        add_row(static_cast<int>(i) + 1, n, s, m, "cs-row");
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
    gtk_widget_add_css_class(d->status, "cs-dim");
    gtk_box_append(GTK_BOX(box), d->status);
    gtk_box_append(GTK_BOX(outer), box);

    GtkWidget *row = dlgframe::button_row();
    GtkWidget *close = gtk_button_new_with_label("Close");
    d->copy = gtk_button_new_with_label("Copy the sums");
    gtk_widget_set_tooltip_text(d->copy, "To the clipboard as \"sum  name\" lines (like sha256sum)");
    gtk_widget_add_css_class(d->copy, "suggested-action");
    GtkWidget *save = gtk_button_new_with_label("Save next to files");
    gtk_widget_set_tooltip_text(save, "SHA256SUMS (MD5SUMS …) in the folder of the files, for sha256sum -c");
    GtkWidget *save_as_btn = gtk_button_new_with_label("Save as…");
    gtk_widget_set_tooltip_text(save_as_btn, "Choose where and under which name");
    gtk_box_append(GTK_BOX(row), close);
    gtk_box_append(GTK_BOX(row), save_as_btn);
    gtk_box_append(GTK_BOX(row), save);
    gtk_box_append(GTK_BOX(row), d->copy);
    g_signal_connect(save, "clicked", G_CALLBACK(+[](GtkButton *, gpointer p) { save_here(static_cast<Dlg *>(p)); }), d);
    g_signal_connect(save_as_btn, "clicked", G_CALLBACK(+[](GtkButton *, gpointer p) { save_as(static_cast<Dlg *>(p)); }), d);
    gtk_box_append(GTK_BOX(outer), row);
    gtk_window_set_child(GTK_WINDOW(d->win), outer);

    g_signal_connect_swapped(close, "clicked", G_CALLBACK(gtk_window_close), d->win);
    g_signal_connect(d->copy, "clicked", G_CALLBACK(+[](GtkButton *, gpointer p) { copy_sums(static_cast<Dlg *>(p)); }), d);
    g_signal_connect(d->algo, "notify::selected", G_CALLBACK(+[](GObject *, GParamSpec *, gpointer p) { compute(static_cast<Dlg *>(p)); }), d);
    g_signal_connect(d->expect, "changed", G_CALLBACK(+[](GtkEditable *, gpointer p) {
        auto *dd = static_cast<Dlg *>(p);
        // a pasted sum tells its kind by its length: 32 = MD5, 40 = SHA-1, 64 = SHA-256, 128 = SHA-512
        size_t len = clean(gtk_editable_get_text(GTK_EDITABLE(dd->expect))).size();
        guint want = len == 32 ? 0 : len == 40 ? 1 : len == 64 ? 2 : len == 128 ? 3 : G_MAXUINT;
        if (want != G_MAXUINT && want != gtk_drop_down_get_selected(GTK_DROP_DOWN(dd->algo)))
            gtk_drop_down_set_selected(GTK_DROP_DOWN(dd->algo), want);   // computes again, then shows
        else
            show(dd);
    }), d);
    GtkEventController *k = gtk_event_controller_key_new();
    g_signal_connect(k, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey *, guint kv, guint, GdkModifierType, gpointer w) -> gboolean {
        if (kv != GDK_KEY_Escape) return FALSE;
        gtk_window_close(GTK_WINDOW(w));
        return TRUE;
    }), d->win);
    gtk_widget_add_controller(d->win, k);
    g_signal_connect(d->win, "destroy", G_CALLBACK(+[](GtkWidget *, gpointer p) {
        auto *dd = static_cast<Dlg *>(p);
        if (dd->cancel) g_cancellable_cancel(dd->cancel);   // the running job stops and writes nothing
        delete dd;
    }), d);

    gtk_window_present(GTK_WINDOW(d->win));
    compute(d);
}

}  // namespace checksum
