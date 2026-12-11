// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "findfiles.hh"
#include "sizefmt.hh"
#include "dlgframe.hh"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace findfiles {

namespace {

namespace fs = std::filesystem;

constexpr size_t kMaxHits = 5000;

struct Hit { std::string path; bool dir; uintmax_t size; };

// Shared between the window and the search thread (it may outlive the window for a moment).
struct Shared {
    std::string root, mask, text;
    bool recurse = true, case_sens = false, hidden = false;
    std::atomic<bool> cancel{false}, done{false}, truncated{false};
    std::atomic<size_t> scanned{0}, found{0};
    std::mutex mu;
    std::vector<Hit> pending;
};

std::string lower(const std::string &s) {
    gchar *r = g_utf8_strdown(s.c_str(), -1);
    std::string o = r;
    g_free(r);
    return o;
}

bool file_contains(Shared &s, const std::string &path, const std::string &needle) {
    FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::string buf, tail;
    char chunk[65536];
    bool found = false;
    size_t n;
    while (!s.cancel && (n = std::fread(chunk, 1, sizeof chunk, f)) > 0) {
        buf = tail;
        buf.append(chunk, n);
        if (!s.case_sens)
            for (char &c : buf) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
        if (memmem(buf.data(), buf.size(), needle.data(), needle.size())) { found = true; break; }
        size_t keep = needle.size() > 1 ? needle.size() - 1 : 0;
        tail = buf.size() > keep ? buf.substr(buf.size() - keep) : buf;
    }
    std::fclose(f);
    return found;
}

void run(std::shared_ptr<Shared> s) {
    std::vector<GPatternSpec *> specs;
    {
        std::string m = s->mask.empty() ? "*" : s->mask;
        if (!s->case_sens) m = lower(m);
        size_t pos = 0;
        while (pos <= m.size()) {
            size_t e = m.find_first_of(";,", pos);
            std::string part = m.substr(pos, e == std::string::npos ? std::string::npos : e - pos);
            size_t b = part.find_first_not_of(" \t"), z = part.find_last_not_of(" \t");
            if (b != std::string::npos) specs.push_back(g_pattern_spec_new(part.substr(b, z - b + 1).c_str()));
            if (e == std::string::npos) break;
            pos = e + 1;
        }
        if (specs.empty()) specs.push_back(g_pattern_spec_new("*"));
    }
    std::string needle = s->case_sens ? s->text : lower(s->text);
    for (char &c : needle) if (!s->case_sens && c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);

    std::error_code ec;
    fs::recursive_directory_iterator it(s->root, fs::directory_options::skip_permission_denied, ec), end;
    for (; !ec && it != end && !s->cancel; it.increment(ec)) {
        std::error_code e2;
        const fs::directory_entry &e = *it;
        std::string name = e.path().filename().string();
        fs::file_status st = e.symlink_status(e2);
        bool is_dir = !e2 && st.type() == fs::file_type::directory;
        bool regular = !e2 && st.type() == fs::file_type::regular;
        if (!s->hidden && !name.empty() && name[0] == '.') { if (is_dir) it.disable_recursion_pending(); continue; }
        if (!s->recurse && is_dir) it.disable_recursion_pending();
        ++s->scanned;
        std::string cmp = s->case_sens ? name : lower(name);
        bool ok = false;
        for (GPatternSpec *sp : specs) if (g_pattern_spec_match_string(sp, cmp.c_str())) { ok = true; break; }
        if (!ok) continue;
        if (!needle.empty()) {
            if (!regular || !file_contains(*s, e.path().string(), needle)) continue;
        }
        uintmax_t size = regular ? e.file_size(e2) : 0;
        {
            std::lock_guard<std::mutex> g(s->mu);
            s->pending.push_back({e.path().string(), is_dir, e2 ? 0 : size});
        }
        if (++s->found >= kMaxHits) { s->truncated = true; break; }
    }
    for (GPatternSpec *sp : specs) g_pattern_spec_free(sp);
    s->done = true;
}

struct Dlg {
    GtkWidget *win = nullptr, *mask = nullptr, *text = nullptr, *dir = nullptr;
    GtkWidget *sub = nullptr, *cs = nullptr, *hid = nullptr, *go = nullptr, *list = nullptr, *status = nullptr;
    std::shared_ptr<Shared> job;
    guint timer = 0;
    std::string root;
    Actions act;
};

std::string size_text(uintmax_t b) {
    gchar *s = fmt_size(static_cast<guint64>(b));
    std::string o = s;
    g_free(s);
    return o;
}

void add_hits(Dlg *d, std::vector<Hit> &hits) {
    for (const auto &h : hits) {
        std::string rel = h.path;
        if (rel.compare(0, d->root.size(), d->root) == 0) {
            rel = rel.substr(d->root.size());
            if (!rel.empty() && rel[0] == '/') rel = rel.substr(1);
        }
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
        GtkWidget *l = gtk_label_new((h.dir ? rel + "/" : rel).c_str());
        gtk_label_set_xalign(GTK_LABEL(l), 0);
        gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_MIDDLE);
        gtk_widget_set_hexpand(l, TRUE);
        gtk_widget_set_margin_start(l, 6);
        gtk_box_append(GTK_BOX(row), l);
        GtkWidget *sz = gtk_label_new(h.dir ? "<DIR>" : size_text(h.size).c_str());
        gtk_widget_set_margin_end(sz, 6);
        gtk_widget_add_css_class(sz, "dim-label");
        gtk_box_append(GTK_BOX(row), sz);
        GtkWidget *r = gtk_list_box_row_new();
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(r), row);
        g_object_set_data_full(G_OBJECT(r), "path", g_strdup(h.path.c_str()), g_free);
        gtk_list_box_append(GTK_LIST_BOX(d->list), r);
    }
}

void set_status(Dlg *d, bool running) {
    auto &j = *d->job;
    char buf[160];
    std::snprintf(buf, sizeof buf, "%s  %zu found, %zu items checked%s",
                  running ? "Searching..." : "Done.", j.found.load(), j.scanned.load(),
                  j.truncated ? " (stopped at the limit of 5000 results)" : "");
    gtk_label_set_text(GTK_LABEL(d->status), buf);
}

gboolean on_tick(gpointer data) {
    auto *d = static_cast<Dlg *>(data);
    std::vector<Hit> hits;
    {
        std::lock_guard<std::mutex> g(d->job->mu);
        hits.swap(d->job->pending);
    }
    add_hits(d, hits);
    bool finished = d->job->done;
    if (finished) {                                     // one more drain: the thread may have added after the swap
        std::vector<Hit> rest;
        { std::lock_guard<std::mutex> g(d->job->mu); rest.swap(d->job->pending); }
        add_hits(d, rest);
    }
    set_status(d, !finished);
    if (finished) {
        gtk_button_set_label(GTK_BUTTON(d->go), "Search");
        d->timer = 0;
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

void stop(Dlg *d) {
    if (d->job) d->job->cancel = true;
}

void on_search(GtkButton *, gpointer data) {
    auto *d = static_cast<Dlg *>(data);
    if (d->job && !d->job->done) { stop(d); return; }          // the button is "Stop" while searching
    auto j = std::make_shared<Shared>();
    j->root = gtk_editable_get_text(GTK_EDITABLE(d->dir));
    if (j->root.size() > 1 && j->root.back() == '/') j->root.pop_back();
    if (j->root.rfind("~/", 0) == 0) j->root = std::string(g_get_home_dir()) + j->root.substr(1);
    if (!g_file_test(j->root.c_str(), G_FILE_TEST_IS_DIR)) {
        gtk_label_set_text(GTK_LABEL(d->status), "The folder does not exist.");
        return;
    }
    j->mask = gtk_editable_get_text(GTK_EDITABLE(d->mask));
    j->text = gtk_editable_get_text(GTK_EDITABLE(d->text));
    j->recurse = gtk_check_button_get_active(GTK_CHECK_BUTTON(d->sub));
    j->case_sens = gtk_check_button_get_active(GTK_CHECK_BUTTON(d->cs));
    j->hidden = gtk_check_button_get_active(GTK_CHECK_BUTTON(d->hid));
    if (d->job) d->job->cancel = true;
    d->job = j;
    d->root = j->root;
    while (GtkListBoxRow *r = gtk_list_box_get_row_at_index(GTK_LIST_BOX(d->list), 0)) gtk_list_box_remove(GTK_LIST_BOX(d->list), GTK_WIDGET(r));
    gtk_button_set_label(GTK_BUTTON(d->go), "Stop");
    std::thread([j] { run(j); }).detach();
    if (!d->timer) d->timer = g_timeout_add(150, on_tick, d);
    set_status(d, true);
}

void on_activate(GtkListBox *, GtkListBoxRow *row, gpointer data) {
    auto *d = static_cast<Dlg *>(data);
    const char *p = static_cast<const char *>(g_object_get_data(G_OBJECT(row), "path"));
    if (p && d->act.reveal) d->act.reveal(p);
}

void collect_selected(GtkListBox *, GtkListBoxRow *row, gpointer data) {
    auto *out = static_cast<std::vector<std::string> *>(data);
    if (const char *p = static_cast<const char *>(g_object_get_data(G_OBJECT(row), "path"))) out->push_back(p);
}

void on_action(GtkButton *b, gpointer data) {
    auto *d = static_cast<Dlg *>(data);
    std::vector<std::string> paths;
    gtk_list_box_selected_foreach(GTK_LIST_BOX(d->list), collect_selected, &paths);
    if (paths.empty()) {
        gtk_label_set_text(GTK_LABEL(d->status), "Select one or more results first (Ctrl / Shift click).");
        return;
    }
    switch (GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "act"))) {
    case 0: if (d->act.reveal) d->act.reveal(paths[0]); break;
    case 1: if (d->act.view) d->act.view(paths); break;
    case 2: if (d->act.copy) d->act.copy(paths); break;
    case 3: if (d->act.move) d->act.move(paths); break;
    case 4: if (d->act.trash) d->act.trash(paths); break;
    case 5: if (d->act.edit) d->act.edit(paths); break;
    }
}

GtkWidget *labeled(GtkWidget *grid, int row, const char *text, GtkWidget *w) {
    GtkWidget *l = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    gtk_grid_attach(GTK_GRID(grid), l, 0, row, 1, 1);
    gtk_widget_set_hexpand(w, TRUE);
    gtk_grid_attach(GTK_GRID(grid), w, 1, row, 1, 1);
    return w;
}

}  // namespace

void open(GtkWindow *parent, const std::string &dir, Actions actions) {
    auto *d = new Dlg;
    d->act = std::move(actions);
    d->root = dir;
    d->win = gtk_window_new();
    dlgframe::header(GTK_WINDOW(d->win), "Find files");
    gtk_window_set_transient_for(GTK_WINDOW(d->win), parent);
    gtk_window_set_default_size(GTK_WINDOW(d->win), 780, 780);   // square: more results in sight
    g_object_set_data_full(G_OBJECT(d->win), "dlg", d, [](gpointer p) {
        auto *dd = static_cast<Dlg *>(p);
        if (dd->job) dd->job->cancel = true;
        if (dd->timer) g_source_remove(dd->timer);
        delete dd;
    });

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_top(box, 14);
    gtk_widget_set_margin_bottom(box, 14);
    gtk_widget_set_margin_start(box, 14);
    gtk_widget_set_margin_end(box, 14);
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
    d->mask = labeled(grid, 0, "Name (a mask, several: *.jpg; *.png)", gtk_entry_new());
    gtk_editable_set_text(GTK_EDITABLE(d->mask), "*");
    d->text = labeled(grid, 1, "Text inside the files (optional)", gtk_entry_new());
    d->dir = labeled(grid, 2, "Start in the folder", gtk_entry_new());
    gtk_editable_set_text(GTK_EDITABLE(d->dir), dir.c_str());
    gtk_box_append(GTK_BOX(box), grid);

    GtkWidget *opts = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);
    d->sub = gtk_check_button_new_with_label("Subfolders");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(d->sub), TRUE);
    d->cs = gtk_check_button_new_with_label("Case sensitive");
    d->hid = gtk_check_button_new_with_label("Hidden items");
    gtk_box_append(GTK_BOX(opts), d->sub);
    gtk_box_append(GTK_BOX(opts), d->cs);
    gtk_box_append(GTK_BOX(opts), d->hid);
    d->go = gtk_button_new_with_label("Search");
    gtk_widget_add_css_class(d->go, "suggested-action");
    gtk_widget_set_hexpand(d->go, TRUE);
    gtk_widget_set_halign(d->go, GTK_ALIGN_END);
    g_signal_connect(d->go, "clicked", G_CALLBACK(on_search), d);
    gtk_box_append(GTK_BOX(opts), d->go);
    gtk_box_append(GTK_BOX(box), opts);

    d->list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(d->list), GTK_SELECTION_MULTIPLE);
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(d->list), FALSE);   // a click selects, a double click acts
    g_signal_connect(d->list, "row-activated", G_CALLBACK(on_activate), d);
    GtkWidget *sw = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), d->list);
    gtk_widget_set_vexpand(sw, TRUE);
    gtk_box_append(GTK_BOX(box), sw);

    d->status = gtk_label_new("Double click a result to show it in the lister.");
    gtk_label_set_xalign(GTK_LABEL(d->status), 0);
    gtk_box_append(GTK_BOX(box), d->status);

    // Actions on the selected results (Ctrl / Shift click selects more of them) and Close: all in one row
    GtkWidget *acts = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    struct Act { const char *label, *tip; int id; };
    for (Act a : {Act{"Show in lister", "The first selected one in the active lister (also a double click)", 0},
                  Act{"View", "In the viewer (F3), each in its window", 1},
                  Act{"Edit", "In the editor (F4), each in its window", 5},
                  Act{"Copy", "To the folder of the other lister", 2},
                  Act{"Move", "To the folder of the other lister", 3},
                  Act{"Trash", "Into the trash", 4}}) {
        GtkWidget *b = gtk_button_new_with_label(a.label);
        gtk_widget_set_tooltip_text(b, a.tip);
        g_object_set_data(G_OBJECT(b), "act", GINT_TO_POINTER(a.id));
        g_signal_connect(b, "clicked", G_CALLBACK(on_action), d);
        gtk_box_append(GTK_BOX(acts), b);
    }
    GtkWidget *gap = gtk_label_new("");
    gtk_widget_set_hexpand(gap, TRUE);
    gtk_box_append(GTK_BOX(acts), gap);
    GtkWidget *close = gtk_button_new_with_label("Close");
    g_signal_connect_swapped(close, "clicked", G_CALLBACK(gtk_window_destroy), d->win);
    gtk_box_append(GTK_BOX(acts), close);
    gtk_box_append(GTK_BOX(box), acts);

    for (GtkWidget *e : {d->mask, d->text, d->dir}) gtk_entry_set_activates_default(GTK_ENTRY(e), TRUE);   // Enter = Search
    gtk_window_set_child(GTK_WINDOW(d->win), box);
    gtk_window_set_default_widget(GTK_WINDOW(d->win), d->go);
    {   // Esc closes the window
        GtkEventController *k = gtk_event_controller_key_new();
        g_signal_connect(k, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey *, guint kv, guint, GdkModifierType, gpointer w) -> gboolean {
            if (kv != GDK_KEY_Escape) return FALSE;
            gtk_window_destroy(GTK_WINDOW(w));
            return TRUE;
        }), d->win);
        gtk_widget_add_controller(d->win, k);
    }
    gtk_window_present(GTK_WINDOW(d->win));
    gtk_widget_grab_focus(d->mask);
}

}  // namespace findfiles
