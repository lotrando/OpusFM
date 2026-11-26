#include "batchrename.hh"
#include "dlgframe.hh"

#include <algorithm>
#include <cstdio>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace batchrename {

namespace {

struct Opts {
    std::string search, replace, tmpl;
    bool regex = false;
    int start = 1, step = 1, width = 1, case_mode = 0;      // 0 keep, 1 lower, 2 UPPER, 3 Capitalize Words
};

struct Dlg {
    GtkWidget *win = nullptr, *search = nullptr, *replace = nullptr, *regex = nullptr, *tmpl = nullptr;
    GtkWidget *start = nullptr, *step = nullptr, *width = nullptr, *casemode = nullptr;
    GtkWidget *list = nullptr, *status = nullptr, *ok = nullptr;
    GtkTextBuffer *buf = nullptr;
    std::string dir;
    std::vector<std::string> names, result;
    bool valid = false;
    std::function<void()> done;
};

std::string replace_all(const std::string &s, const std::string &from, const std::string &to) {
    if (from.empty()) return s;
    std::string out;
    size_t pos = 0;
    for (;;) {
        size_t f = s.find(from, pos);
        if (f == std::string::npos) { out += s.substr(pos); break; }
        out += s.substr(pos, f - pos) + to;
        pos = f + from.size();
    }
    return out;
}

std::string change_case(const std::string &s, int mode) {
    if (mode == 1) { gchar *r = g_utf8_strdown(s.c_str(), -1); std::string o = r; g_free(r); return o; }
    if (mode == 2) { gchar *r = g_utf8_strup(s.c_str(), -1); std::string o = r; g_free(r); return o; }
    if (mode != 3) return s;
    std::string out;
    bool start = true;
    for (const gchar *p = s.c_str(); *p; p = g_utf8_next_char(p)) {
        gunichar c = g_utf8_get_char(p);
        gunichar r = start ? g_unichar_toupper(c) : g_unichar_tolower(c);
        char buf[8] = {0};
        g_unichar_to_utf8(r, buf);
        out += buf;
        start = (c == ' ' || c == '_' || c == '-' || c == '.');
    }
    return out;
}

// The new name of `old` (the `index`-th file); *err is set for an invalid regular expression.
std::string compute(const Opts &o, const std::string &old, int index, std::string *err) {
    std::string s = old;
    if (!o.search.empty()) {
        if (o.regex) {
            GError *e = nullptr;
            GRegex *re = g_regex_new(o.search.c_str(), G_REGEX_DEFAULT, G_REGEX_MATCH_DEFAULT, &e);
            if (!re) {
                *err = e ? e->message : "bad regular expression";
                if (e) g_error_free(e);
                return old;
            }
            gchar *r = g_regex_replace(re, s.c_str(), -1, 0, o.replace.c_str(), G_REGEX_MATCH_DEFAULT, &e);
            g_regex_unref(re);
            if (r) { s = r; g_free(r); }
            else { *err = e ? e->message : "replacement failed"; if (e) g_error_free(e); return old; }
        } else {
            s = replace_all(s, o.search, o.replace);
        }
    }
    size_t dot = s.rfind('.');
    std::string base = (dot != std::string::npos && dot > 0) ? s.substr(0, dot) : s;
    std::string ext = (dot != std::string::npos && dot > 0) ? s.substr(dot) : "";
    if (!o.tmpl.empty()) {
        char num[32];
        std::snprintf(num, sizeof num, "%0*d", std::max(1, o.width), o.start + index * o.step);
        base = replace_all(replace_all(o.tmpl, "{name}", base), "{n}", num);
    }
    return change_case(base, o.case_mode) + ext;
}

Opts read_opts(Dlg *d) {
    Opts o;
    o.search = gtk_editable_get_text(GTK_EDITABLE(d->search));
    o.replace = gtk_editable_get_text(GTK_EDITABLE(d->replace));
    o.tmpl = gtk_editable_get_text(GTK_EDITABLE(d->tmpl));
    o.regex = gtk_check_button_get_active(GTK_CHECK_BUTTON(d->regex));
    o.start = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(d->start));
    o.step = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(d->step));
    o.width = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(d->width));
    o.case_mode = static_cast<int>(gtk_drop_down_get_selected(GTK_DROP_DOWN(d->casemode)));
    return o;
}

void update(Dlg *d) {
    Opts o = read_opts(d);
    std::string err, text;
    d->result.clear();
    std::set<std::string> old_names(d->names.begin(), d->names.end()), used;
    int changed = 0, problems = 0;
    for (size_t i = 0; i < d->names.size(); ++i) {
        std::string n = compute(o, d->names[i], static_cast<int>(i), &err);
        d->result.push_back(n);
        std::string mark;
        if (n.empty() || n == "." || n == ".." || n.find('/') != std::string::npos) mark = "   [invalid name]";
        else if (used.count(n)) mark = "   [duplicate]";
        else if (n != d->names[i]) {
            gchar *full = g_build_filename(d->dir.c_str(), n.c_str(), nullptr);
            if (g_file_test(full, G_FILE_TEST_EXISTS) && !old_names.count(n)) mark = "   [already exists]";
            g_free(full);
        }
        used.insert(n);
        if (!mark.empty()) ++problems;
        if (n != d->names[i]) ++changed;
        text += d->names[i] + (n != d->names[i] ? "   ->   " + n : "   (unchanged)") + mark + "\n";
    }
    gtk_text_buffer_set_text(d->buf, text.c_str(), static_cast<gint>(text.size()));
    d->valid = err.empty() && problems == 0 && changed > 0;
    std::string st = !err.empty() ? "Regular expression: " + err
                   : problems ? std::to_string(problems) + " name(s) cannot be used"
                   : changed ? std::to_string(changed) + " file(s) will be renamed" : "Nothing to rename";
    gtk_label_set_text(GTK_LABEL(d->status), st.c_str());
    gtk_widget_set_sensitive(d->ok, d->valid);
}

void on_changed(GtkWidget *, gpointer p) { update(static_cast<Dlg *>(p)); }
void on_dropdown(GObject *, GParamSpec *, gpointer p) { update(static_cast<Dlg *>(p)); }

void on_rename(GtkWidget *, gpointer p) {
    auto *d = static_cast<Dlg *>(p);
    if (!d->valid) return;
    // Two steps (old -> temporary -> new) so that swapped or shifted names do not collide.
    std::vector<std::string> temp(d->names.size());
    std::string error;
    for (size_t i = 0; i < d->names.size() && error.empty(); ++i) {
        if (d->result[i] == d->names[i]) continue;
        temp[i] = ".opusfm-rename-" + std::to_string(i) + "-" + std::to_string(g_get_monotonic_time());
        gchar *from = g_build_filename(d->dir.c_str(), d->names[i].c_str(), nullptr);
        gchar *to = g_build_filename(d->dir.c_str(), temp[i].c_str(), nullptr);
        GFile *a = g_file_new_for_path(from), *b = g_file_new_for_path(to);
        GError *e = nullptr;
        if (!g_file_move(a, b, G_FILE_COPY_NONE, nullptr, nullptr, nullptr, &e)) {
            error = d->names[i] + ": " + (e ? e->message : "cannot rename");
            temp[i].clear();
        }
        if (e) g_error_free(e);
        g_object_unref(a);
        g_object_unref(b);
        g_free(from);
        g_free(to);
    }
    for (size_t i = 0; i < d->names.size(); ++i) {
        if (temp[i].empty()) continue;
        gchar *from = g_build_filename(d->dir.c_str(), temp[i].c_str(), nullptr);
        // After an error the files already moved to a temporary name go back to their old name.
        gchar *to = g_build_filename(d->dir.c_str(), (error.empty() ? d->result[i] : d->names[i]).c_str(), nullptr);
        GFile *a = g_file_new_for_path(from), *b = g_file_new_for_path(to);
        GError *e = nullptr;
        if (!g_file_move(a, b, G_FILE_COPY_NONE, nullptr, nullptr, nullptr, &e) && error.empty())
            error = d->result[i] + ": " + (e ? e->message : "cannot rename");
        if (e) g_error_free(e);
        g_object_unref(a);
        g_object_unref(b);
        g_free(from);
        g_free(to);
    }
    auto done = d->done;
    if (!error.empty()) {
        gtk_label_set_text(GTK_LABEL(d->status), ("Error: " + error).c_str());
        if (done) done();
        return;                                         // the dialog stays open to show the error
    }
    gtk_window_destroy(GTK_WINDOW(d->win));
    if (done) done();
}

void on_cancel(GtkWidget *, gpointer p) { gtk_window_destroy(GTK_WINDOW(static_cast<Dlg *>(p)->win)); }

gboolean on_key(GtkEventControllerKey *, guint kv, guint, GdkModifierType, gpointer p) {
    if (kv != GDK_KEY_Escape) return FALSE;
    gtk_window_destroy(GTK_WINDOW(static_cast<Dlg *>(p)->win));
    return TRUE;
}

void on_destroy(GtkWidget *, gpointer p) { delete static_cast<Dlg *>(p); }

GtkWidget *entry_with(Dlg *d, const char *text) {
    GtkWidget *e = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(e), text);
    gtk_widget_set_hexpand(e, TRUE);
    g_signal_connect(e, "changed", G_CALLBACK(on_changed), d);
    return e;
}

GtkWidget *spin_with(Dlg *d, double min, double max, double value) {
    GtkWidget *s = gtk_spin_button_new_with_range(min, max, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(s), value);
    g_signal_connect(s, "value-changed", G_CALLBACK(on_changed), d);
    return s;
}

}  // namespace

void open(GtkWindow *parent, const std::string &dir, const std::vector<std::string> &names, std::function<void()> done) {
    if (names.empty()) return;
    auto *d = new Dlg;
    d->dir = dir;
    d->names = names;
    d->done = std::move(done);

    d->win = gtk_window_new();
    dlgframe::header(GTK_WINDOW(d->win), "Batch rename");
    gtk_window_set_modal(GTK_WINDOW(d->win), TRUE);
    if (parent) gtk_window_set_transient_for(GTK_WINDOW(d->win), parent);
    gtk_window_set_default_size(GTK_WINDOW(d->win), 760, 620);

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
    auto caption = [&](const char *t, int row) {
        GtkWidget *l = gtk_label_new(t);
        gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
        gtk_grid_attach(GTK_GRID(grid), l, 0, row, 1, 1);
    };
    d->search = entry_with(d, "");
    d->replace = entry_with(d, "");
    d->regex = gtk_check_button_new_with_label("Regular expression (replacement may use \\1, \\2 ...)");
    g_signal_connect(d->regex, "toggled", G_CALLBACK(on_changed), d);
    d->tmpl = entry_with(d, "");
    gtk_editable_set_text(GTK_EDITABLE(d->tmpl), "");
    d->start = spin_with(d, 0, 999999, 1);
    d->step = spin_with(d, 1, 9999, 1);
    d->width = spin_with(d, 1, 10, 1);
    static const char *const cases[] = {"Keep", "lower case", "UPPER CASE", "Capitalize Words", nullptr};
    d->casemode = gtk_drop_down_new_from_strings(cases);
    g_signal_connect(d->casemode, "notify::selected", G_CALLBACK(on_dropdown), d);

    caption("Search for", 0);        gtk_grid_attach(GTK_GRID(grid), d->search, 1, 0, 3, 1);
    caption("Replace with", 1);      gtk_grid_attach(GTK_GRID(grid), d->replace, 1, 1, 3, 1);
    gtk_grid_attach(GTK_GRID(grid), d->regex, 1, 2, 3, 1);
    caption("Name template", 3);     gtk_grid_attach(GTK_GRID(grid), d->tmpl, 1, 3, 3, 1);
    GtkWidget *hint = gtk_label_new("{name} = the name without extension, {n} = counter. Empty = keep the name. The extension is kept.");
    gtk_label_set_xalign(GTK_LABEL(hint), 0.0f);
    gtk_widget_add_css_class(hint, "dim-label");
    gtk_grid_attach(GTK_GRID(grid), hint, 1, 4, 3, 1);
    caption("Counter: start", 5);    gtk_grid_attach(GTK_GRID(grid), d->start, 1, 5, 1, 1);
    GtkWidget *step_label = gtk_label_new("step");
    gtk_label_set_xalign(GTK_LABEL(step_label), 1.0f);
    gtk_grid_attach(GTK_GRID(grid), step_label, 2, 5, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), d->step, 3, 5, 1, 1);
    caption("Digits", 6);            gtk_grid_attach(GTK_GRID(grid), d->width, 1, 6, 1, 1);
    caption("Letters", 7);           gtk_grid_attach(GTK_GRID(grid), d->casemode, 1, 7, 3, 1);

    GtkWidget *list = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(list), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(list), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(list), TRUE);
    d->buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(list));
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), list);
    gtk_widget_set_vexpand(scroll, TRUE);
    gtk_widget_set_size_request(scroll, -1, 220);

    d->status = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(d->status), 0.0f);
    GtkWidget *row = dlgframe::button_row();
    GtkWidget *cancel = gtk_button_new_with_label("Cancel");
    d->ok = gtk_button_new_with_label("Rename");
    gtk_widget_add_css_class(d->ok, "suggested-action");
    gtk_box_append(GTK_BOX(row), cancel);
    gtk_box_append(GTK_BOX(row), d->ok);

    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(box, 14);
    gtk_widget_set_margin_bottom(box, 6);
    gtk_widget_set_margin_start(box, 14);
    gtk_widget_set_margin_end(box, 14);
    gtk_widget_set_vexpand(box, TRUE);
    gtk_box_append(GTK_BOX(box), grid);
    gtk_box_append(GTK_BOX(box), scroll);
    gtk_box_append(GTK_BOX(box), d->status);
    gtk_box_append(GTK_BOX(outer), box);
    gtk_box_append(GTK_BOX(outer), row);
    gtk_window_set_child(GTK_WINDOW(d->win), outer);

    g_signal_connect(cancel, "clicked", G_CALLBACK(on_cancel), d);
    g_signal_connect(d->ok, "clicked", G_CALLBACK(on_rename), d);
    GtkEventController *keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(on_key), d);
    gtk_widget_add_controller(d->win, keys);
    g_signal_connect(d->win, "destroy", G_CALLBACK(on_destroy), d);

    update(d);
    gtk_window_present(GTK_WINDOW(d->win));
    gtk_widget_grab_focus(d->search);
}

}  // namespace batchrename
