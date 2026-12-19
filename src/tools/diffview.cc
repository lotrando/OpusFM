// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// diffview – see diffview.hh. `diff -u` (diffutils) runs in the background; its output is coloured in a text view.
#include "diffview.hh"
#include "dlgframe.hh"

#include <gio/gio.h>

namespace diffview {

namespace {

constexpr gsize kMaxOutput = 8 * 1024 * 1024;   // more is cut (a diff that big is not read by a person anyway)

struct Dlg {
    GtkWidget *win = nullptr, *view = nullptr, *summary = nullptr;
    GCancellable *cancel = nullptr;
    ~Dlg() { if (cancel) g_object_unref(cancel); }
};

std::string base(const std::string &p) {
    gchar *b = g_path_get_basename(p.c_str());
    std::string s = b;
    g_free(b);
    return s;
}

void show_output(Dlg *d, const std::string &out, int status) {
    GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(d->view));
    GtkTextTagTable *tt = gtk_text_buffer_get_tag_table(buf);
    if (!gtk_text_tag_table_lookup(tt, "add")) {
        gtk_text_buffer_create_tag(buf, "add", "foreground", "#8ff0a4", "paragraph-background", "rgba(38,162,105,0.22)", nullptr);
        gtk_text_buffer_create_tag(buf, "del", "foreground", "#ffa6a6", "paragraph-background", "rgba(224,27,36,0.20)", nullptr);
        gtk_text_buffer_create_tag(buf, "hunk", "foreground", "#99c1f1", "weight", PANGO_WEIGHT_BOLD, nullptr);
        gtk_text_buffer_create_tag(buf, "head", "weight", PANGO_WEIGHT_BOLD, nullptr);
    }
    int added = 0, removed = 0, hunks = 0;
    GtkTextIter end;
    size_t pos = 0;
    while (pos < out.size()) {
        size_t nl = out.find('\n', pos);
        std::string line = out.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos + 1);
        pos = nl == std::string::npos ? out.size() : nl + 1;
        const char *tag = nullptr;
        if (line.rfind("+++", 0) == 0 || line.rfind("---", 0) == 0) tag = "head";
        else if (line.rfind("@@", 0) == 0) { tag = "hunk"; ++hunks; }
        else if (!line.empty() && line[0] == '+') { tag = "add"; ++added; }
        else if (!line.empty() && line[0] == '-') { tag = "del"; ++removed; }
        gchar *valid = g_utf8_make_valid(line.c_str(), static_cast<gssize>(line.size()));
        gtk_text_buffer_get_end_iter(buf, &end);
        if (tag) gtk_text_buffer_insert_with_tags_by_name(buf, &end, valid, -1, tag, nullptr);
        else gtk_text_buffer_insert(buf, &end, valid, -1);
        g_free(valid);
    }
    std::string sum;
    if (status == 0) sum = "The files are the same.";
    else if (out.find("Binary files") == 0 || (status == 2 && out.find("Binary") != std::string::npos))
        sum = "Binary files: they differ (the contents cannot be shown as text).";
    else if (status == 2) sum = "diff failed: " + (out.empty() ? std::string("is diffutils installed?") : out.substr(0, 200));
    else sum = "+" + std::to_string(added) + " / −" + std::to_string(removed) + " lines in " + std::to_string(hunks) + " place(s)";
    if (out.size() >= kMaxOutput) sum += " (the output was cut)";
    gtk_label_set_text(GTK_LABEL(d->summary), sum.c_str());
}

}  // namespace

void open(GtkWindow *parent, const std::string &a, const std::string &b) {
    auto *d = new Dlg;
    d->cancel = g_cancellable_new();
    d->win = gtk_window_new();
    dlgframe::header(GTK_WINDOW(d->win), ("Differences: " + base(a) + " ↔ " + base(b)).c_str());
    if (parent) gtk_window_set_transient_for(GTK_WINDOW(d->win), parent);
    gtk_window_set_default_size(GTK_WINDOW(d->win), 1100, 760);

    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    for (auto set : {gtk_widget_set_margin_top, gtk_widget_set_margin_start, gtk_widget_set_margin_end}) set(box, 12);
    GtkWidget *files = gtk_label_new(("−  " + a + "\n+  " + b).c_str());
    gtk_label_set_xalign(GTK_LABEL(files), 0.0f);
    gtk_label_set_selectable(GTK_LABEL(files), TRUE);
    gtk_label_set_ellipsize(GTK_LABEL(files), PANGO_ELLIPSIZE_MIDDLE);
    gtk_box_append(GTK_BOX(box), files);
    d->summary = gtk_label_new("Comparing…");
    gtk_label_set_xalign(GTK_LABEL(d->summary), 0.0f);
    gtk_widget_add_css_class(d->summary, "heading");
    gtk_box_append(GTK_BOX(box), d->summary);
    d->view = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(d->view), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(d->view), TRUE);
    gtk_widget_add_css_class(d->view, "opusfm-code");   // the font of Settings → Fonts → Editor and viewer
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(d->view), 6);
    GtkWidget *sw = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), d->view);
    gtk_widget_set_vexpand(sw, TRUE);
    gtk_box_append(GTK_BOX(box), sw);
    gtk_box_append(GTK_BOX(outer), box);
    GtkWidget *row = dlgframe::button_row();
    GtkWidget *close = gtk_button_new_with_label("Close");
    g_signal_connect_swapped(close, "clicked", G_CALLBACK(gtk_window_close), d->win);
    gtk_box_append(GTK_BOX(row), close);
    gtk_box_append(GTK_BOX(outer), row);
    gtk_window_set_child(GTK_WINDOW(d->win), outer);
    GtkEventController *k = gtk_event_controller_key_new();
    g_signal_connect(k, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey *, guint kv, guint, GdkModifierType, gpointer w) -> gboolean {
        if (kv != GDK_KEY_Escape) return FALSE;
        gtk_window_close(GTK_WINDOW(w));
        return TRUE;
    }), d->win);
    gtk_widget_add_controller(d->win, k);
    g_signal_connect(d->win, "destroy", G_CALLBACK(+[](GtkWidget *, gpointer p) {
        auto *dd = static_cast<Dlg *>(p);
        g_cancellable_cancel(dd->cancel);            // a diff still running: its result goes nowhere
        delete dd;
    }), d);
    gtk_window_present(GTK_WINDOW(d->win));

    // diff -u, the names as labels; stdout and stderr together (diff writes its trouble to stderr)
    std::string la = "a/" + base(a), lb = "b/" + base(b);
    const char *argv[] = {"diff", "-u", "--label", la.c_str(), "--label", lb.c_str(), a.c_str(), b.c_str(), nullptr};
    GError *err = nullptr;
    GSubprocess *sp = g_subprocess_newv(argv, static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                                        G_SUBPROCESS_FLAGS_STDERR_MERGE), &err);
    if (!sp) {
        std::string why = err ? err->message : "?";
        if (err) g_error_free(err);
        gtk_label_set_text(GTK_LABEL(d->summary), ("diff could not be started (diffutils): " + why).c_str());
        return;
    }
    struct Run { Dlg *d; GCancellable *cancel; GString *out; GInputStream *in; GSubprocess *sp; };
    auto *r = new Run{d, G_CANCELLABLE(g_object_ref(d->cancel)), g_string_new(nullptr),
                      g_subprocess_get_stdout_pipe(sp), sp};
    // read the output piece by piece (async), at most kMaxOutput
    struct Reader {
        static void next(Run *r) {
            auto *buf = static_cast<char *>(g_malloc(65536));
            g_object_set_data_full(G_OBJECT(r->sp), "buf", buf, g_free);
            g_input_stream_read_async(r->in, buf, 65536, G_PRIORITY_DEFAULT, r->cancel, done_read, r);
        }
        static void done_read(GObject *src, GAsyncResult *res, gpointer p) {
            auto *r = static_cast<Run *>(p);
            gssize n = g_input_stream_read_finish(G_INPUT_STREAM(src), res, nullptr);
            if (n > 0 && !g_cancellable_is_cancelled(r->cancel)) {
                auto *buf = static_cast<char *>(g_object_get_data(G_OBJECT(r->sp), "buf"));
                if (r->out->len < kMaxOutput) g_string_append_len(r->out, buf, n);
                if (r->out->len < kMaxOutput) { next(r); return; }
                g_subprocess_force_exit(r->sp);
            } else if (g_cancellable_is_cancelled(r->cancel)) {
                g_subprocess_force_exit(r->sp);          // the window is closed: nobody reads diff's output any more
            }
            g_subprocess_wait_async(r->sp, nullptr, waited, r);
        }
        static void waited(GObject *, GAsyncResult *, gpointer p) {
            auto *r = static_cast<Run *>(p);
            if (!g_cancellable_is_cancelled(r->cancel)) {
                int status = g_subprocess_get_if_exited(r->sp) ? g_subprocess_get_exit_status(r->sp) : 1;
                show_output(r->d, std::string(r->out->str, r->out->len), status);
            }
            g_string_free(r->out, TRUE);
            g_object_unref(r->cancel);
            g_object_unref(r->sp);
            delete r;
        }
    };
    Reader::next(r);
}

}  // namespace diffview
