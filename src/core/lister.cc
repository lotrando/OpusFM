// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "lister.hh"

#include <cstring>

namespace {
struct CloseCtx { Lister *lister; FilePanel *panel; };
}

Lister::Lister(const std::string &start_path, FilePanel::Edge edge) : edge_(edge) {
    root_ = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_hexpand(root_, TRUE);

    notebook_ = gtk_notebook_new();
    // when the window goes (quitting), notebook_ becomes null: late callbacks do not touch a freed widget
    g_object_add_weak_pointer(G_OBJECT(notebook_), reinterpret_cast<gpointer *>(&notebook_));
    gtk_widget_set_hexpand(notebook_, TRUE);
    gtk_widget_set_vexpand(notebook_, TRUE);
    gtk_notebook_set_scrollable(GTK_NOTEBOOK(notebook_), TRUE);
    gtk_notebook_set_show_border(GTK_NOTEBOOK(notebook_), FALSE);
    gtk_widget_set_focusable(notebook_, FALSE);
    gtk_box_append(GTK_BOX(root_), notebook_);

    g_signal_connect(notebook_, "switch-page", G_CALLBACK(+[](GtkNotebook *nb, GtkWidget *page, guint, gpointer self) {
        auto *l = static_cast<Lister *>(self);
        if (!l->ready_ || l->closing_) return;
        if (page != l->plus_page_) {
            int idx = gtk_notebook_page_num(GTK_NOTEBOOK(nb), page);
            if (idx >= 0 && idx < static_cast<int>(l->tabs_.size())) { l->last_real_ = idx; l->last_panel_ = l->tabs_[idx].panel.get(); }
        }
        if (page == l->plus_page_) {
            bool clicked = g_get_monotonic_time() - l->last_press_ < 400 * 1000;
            if (clicked) g_idle_add_once([](gpointer p) { static_cast<Lister *>(p)->new_tab(); }, l);   // "+" clicked
            else g_idle_add_once([](gpointer p) {                  // reached by the wheel: back to the last real tab
                auto *q = static_cast<Lister *>(p);
                gtk_notebook_set_current_page(GTK_NOTEBOOK(q->notebook_), static_cast<int>(q->tabs_.size()) - 1);
            }, l);
            return;
        }
        g_idle_add_once([](gpointer p) { static_cast<Lister *>(p)->grab_list_focus(); }, l);
    }), this);

    // Dragging a tab changes its order: keep tabs_ in the same order as the pages.
    g_signal_connect(notebook_, "page-reordered", G_CALLBACK(+[](GtkNotebook *nb, GtkWidget *child, guint, gpointer self) {
        auto *l = static_cast<Lister *>(self);
        (void)child;
        std::vector<Tab> sorted;
        if (l->plus_page_) {                          // the "+" page stays the last one
            int last = gtk_notebook_get_n_pages(nb) - 1;
            if (gtk_notebook_page_num(nb, l->plus_page_) != last) gtk_notebook_reorder_child(nb, l->plus_page_, -1);
        }
        int n = gtk_notebook_get_n_pages(nb) - (l->plus_page_ ? 1 : 0);
        for (int i = 0; i < n; ++i) {
            GtkWidget *page = gtk_notebook_get_nth_page(nb, i);
            for (auto &t : l->tabs_)
                if (t.panel && t.panel->widget() == page) { sorted.push_back(std::move(t)); break; }
        }
        if (static_cast<int>(sorted.size()) == n) l->tabs_ = std::move(sorted);
    }), this);

    // A tab dropped here (Ctrl + drag from a tab of the other lister, or of this one) is opened as a copy.
    GtkDropTarget *drop = gtk_drop_target_new(G_TYPE_STRING, GDK_ACTION_COPY);
    g_signal_connect(drop, "drop", G_CALLBACK(+[](GtkDropTarget *, const GValue *val, double, double, gpointer self) -> gboolean {
        auto *l = static_cast<Lister *>(self);
        const char *s = G_VALUE_HOLDS_STRING(val) ? g_value_get_string(val) : nullptr;
        if (!s || strncmp(s, "opusfm-tab:", 11) != 0 || !s[11]) return FALSE;
        l->add_panel(s + 11);
        gtk_notebook_set_current_page(GTK_NOTEBOOK(l->notebook_), static_cast<int>(l->tabs_.size()) - 1);
        return TRUE;
    }), this);
    gtk_widget_add_controller(root_, GTK_EVENT_CONTROLLER(drop));

    add_panel(start_path);

    // The "+" after the last tab: an empty last page; selecting it opens a new tab (see "switch-page").
    // A mouse press on the notebook is remembered: only a press makes the "+" page a click. (The mouse
    // wheel over the tabs also switches pages: it must not open tabs by running past the last one.)
    GtkGesture *press = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(press), 0);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(press), GTK_PHASE_CAPTURE);
    g_signal_connect(press, "pressed", G_CALLBACK(+[](GtkGestureClick *, int, double, double, gpointer self) {
        auto *l = static_cast<Lister *>(self);
        l->last_press_ = g_get_monotonic_time();
        // At the moment of the press the selected page is still the real tab (the "+" page is selected only after
        // it): that is the tab a "+" click must copy.
        int i = gtk_notebook_get_current_page(GTK_NOTEBOOK(l->notebook_));
        if (i >= 0 && i < static_cast<int>(l->tabs_.size())) l->last_panel_ = l->tabs_[i].panel.get();
    }), this);
    gtk_widget_add_controller(notebook_, GTK_EVENT_CONTROLLER(press));

    // The "+" is not a tab: a flat button at the right end of the tab bar (the notebook's action widget).
    GtkWidget *plus = gtk_button_new_from_icon_name("list-add-symbolic");
    gtk_widget_add_css_class(plus, "flat");
    gtk_widget_add_css_class(plus, "tab-close");
    gtk_widget_set_tooltip_text(plus, "New tab: the marked folder, or the one you clicked (else the current one)\nCtrl+T: copy of the current tab");
    gtk_widget_set_focusable(plus, FALSE);
    gtk_widget_set_focus_on_click(plus, FALSE);
    gtk_widget_set_valign(plus, GTK_ALIGN_CENTER);
    g_signal_connect(plus, "clicked", G_CALLBACK(+[](GtkButton *, gpointer self) {
        // "+": the marked folder (right button), else the row clicked with the left button; without a folder: the current one.
        auto *lst = static_cast<Lister *>(self);
        FilePanel &p = lst->current();
        GFile *dir = nullptr;
        std::vector<GFile *> sel = p.selected_files();
        for (GFile *f : sel)
            if (!dir && g_file_query_file_type(f, G_FILE_QUERY_INFO_NONE, nullptr) == G_FILE_TYPE_DIRECTORY) dir = g_object_ref(f);
        for (GFile *f : sel) g_object_unref(f);
        lst->new_tab(dir);
        if (dir) g_object_unref(dir);
    }), this);
    gtk_notebook_set_action_widget(GTK_NOTEBOOK(notebook_), plus, GTK_PACK_END);
    ready_ = true;
}

void Lister::apply_tabs_expand() {
    // The CSS classes the tab rules of Settings hang on (the tab widget is the parent of the tab label).
    gtk_widget_add_css_class(notebook_, "opusfm-tabs");
    auto mark = [](GtkWidget *label) {
        if (GtkWidget *tab = label ? gtk_widget_get_parent(label) : nullptr) gtk_widget_add_css_class(tab, "opusfm-tab");
    };
    for (Tab &t : tabs_) mark(gtk_widget_get_parent(t.label));
    if (plus_page_) mark(gtk_notebook_get_tab_label(GTK_NOTEBOOK(notebook_), plus_page_));
    for (Tab &t : tabs_) {
        if (GtkNotebookPage *pg = gtk_notebook_get_page(GTK_NOTEBOOK(notebook_), t.panel->widget()))
            g_object_set(pg, "tab-expand", tabs_expand_ ? TRUE : FALSE, nullptr);
        gtk_label_set_width_chars(GTK_LABEL(t.label), tabs_expand_ ? 6 : 16);
        gtk_label_set_max_width_chars(GTK_LABEL(t.label), tabs_expand_ ? 60 : 16);
        gtk_widget_set_hexpand(t.label, tabs_expand_);
        if (GtkWidget *box = gtk_widget_get_parent(t.label)) gtk_widget_set_hexpand(box, tabs_expand_);
    }
}

FilePanel *Lister::add_panel(const std::string &path) {
    auto panel = std::make_unique<FilePanel>(path, edge_);
    FilePanel *raw = panel.get();

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    GtkWidget *label = gtk_label_new("");
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
    gtk_label_set_width_chars(GTK_LABEL(label), 6);           // the tabs share the width of the lister (tab-expand)
    gtk_label_set_max_width_chars(GTK_LABEL(label), 60);
    gtk_widget_set_hexpand(label, TRUE);
    gtk_widget_set_hexpand(box, TRUE);
    GtkWidget *close = gtk_button_new_from_icon_name("window-close-symbolic");
    gtk_button_set_has_frame(GTK_BUTTON(close), FALSE);
    gtk_widget_add_css_class(close, "tab-close");                // Settings → Tabs: flat (default) or 3D
    gtk_widget_set_focusable(close, FALSE);
    gtk_widget_set_focus_on_click(close, FALSE);
    gtk_widget_set_tooltip_text(close, "Close tab (Ctrl+W)");
    auto *ctx = new CloseCtx{this, raw};
    g_object_set_data_full(G_OBJECT(close), "ctx", ctx, [](gpointer p) { delete static_cast<CloseCtx *>(p); });
    g_signal_connect(close, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer) {
        auto *c = static_cast<CloseCtx *>(g_object_get_data(G_OBJECT(b), "ctx"));
        c->lister->close_panel(c->panel);
    }), nullptr);
    gtk_box_append(GTK_BOX(box), label);
    gtk_box_append(GTK_BOX(box), close);

    // Ctrl + drag of the tab: a copy of the tab (same folder) appears in the lister it is dropped on.
    // Without Ctrl the drag stays the notebook's own: it changes the order of the tabs.
    GtkDragSource *drag = gtk_drag_source_new();
    gtk_drag_source_set_actions(drag, GDK_ACTION_COPY);
    g_signal_connect_data(drag, "prepare", G_CALLBACK(+[](GtkDragSource *src, double, double, gpointer p) -> GdkContentProvider * {
        auto *c = static_cast<CloseCtx *>(p);
        GdkModifierType st = gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(src));
        if (!(st & GDK_CONTROL_MASK)) return nullptr;
        std::string text = "opusfm-tab:" + c->panel->display_path();
        return gdk_content_provider_new_typed(G_TYPE_STRING, text.c_str());
    }), new CloseCtx{this, raw}, +[](gpointer p, GClosure *) { delete static_cast<CloseCtx *>(p); }, GConnectFlags(0));
    gtk_widget_add_controller(label, GTK_EVENT_CONTROLLER(drag));

    raw->set_focus_callback([this](FilePanel *p) { last_panel_ = p; if (on_focus_) on_focus_(this); });
    raw->set_dir_changed_callback([this](FilePanel *p) { update_tab_label(p); });
    raw->set_active(active_);
    if (!col_widths_.empty()) raw->set_column_widths(col_widths_);
    if (!default_sort_.empty()) raw->set_sort_spec(default_sort_);

    if (plus_page_) gtk_notebook_insert_page(GTK_NOTEBOOK(notebook_), raw->widget(), box, static_cast<int>(tabs_.size()));
    else gtk_notebook_append_page(GTK_NOTEBOOK(notebook_), raw->widget(), box);
    gtk_notebook_set_tab_reorderable(GTK_NOTEBOOK(notebook_), raw->widget(), TRUE);
    // The tabs share the whole width of the lister (the "+" page keeps its small size).
    tabs_.push_back({std::move(panel), label});
    apply_tabs_expand();
    update_tab_label(raw);
    return raw;
}

int Lister::index_of(const FilePanel *p) const {
    for (size_t i = 0; i < tabs_.size(); ++i)
        if (tabs_[i].panel.get() == p) return static_cast<int>(i);
    return -1;
}

void Lister::update_tab_label(FilePanel *p) {
    int i = index_of(p);
    if (i >= 0) gtk_label_set_text(GTK_LABEL(tabs_[i].label), p->dir_name().c_str());
}

FilePanel &Lister::current() {
    int i = notebook_ ? gtk_notebook_get_current_page(GTK_NOTEBOOK(notebook_)) : -1;
    if (i < 0 || i >= static_cast<int>(tabs_.size())) {      // "+" page selected: the tab that was active before
        int j = last_panel_ ? index_of(last_panel_) : -1;
        i = j >= 0 ? j : ((last_real_ >= 0 && last_real_ < static_cast<int>(tabs_.size())) ? last_real_ : 0);
    }
    return *tabs_[i].panel;
}

void Lister::new_tab(GFile *dir) {
    if (dir && select_dir_tab(dir, false)) {             // that folder has a tab already: it is chosen, not opened twice
        grab_list_focus();
        return;
    }
    std::string path;
    if (!dir && col_widths_.empty()) col_widths_ = current().column_widths();   // nothing set yet: the current tab's
    GFile *src = dir ? dir : current().current_dir();
    if (char *p = g_file_get_path(src)) { path = p; g_free(p); }
    add_panel(path);
    gtk_notebook_set_current_page(GTK_NOTEBOOK(notebook_), static_cast<int>(tabs_.size()) - 1);
    grab_list_focus();
}

bool Lister::has_chat_tab(const std::string &pk) const {
    for (const Tab &t : tabs_)
        if (t.panel && t.panel->is_chat() && t.panel->chat_pk() == pk) return true;
    return false;
}

bool Lister::select_chat_tab(const std::function<bool(const std::string &pk)> &match) {
    for (size_t i = 0; i < tabs_.size(); ++i)
        if (tabs_[i].panel && tabs_[i].panel->is_chat() && match(tabs_[i].panel->chat_pk())) {
            gtk_notebook_set_current_page(GTK_NOTEBOOK(notebook_), static_cast<int>(i));
            return true;
        }
    return false;
}

bool Lister::select_dir_tab(GFile *dir, bool inside) {
    auto shows = [&](const Tab &t) {
        if (!t.panel || t.panel->is_chat()) return false;
        GFile *cur = t.panel->current_dir();
        return cur && (g_file_equal(cur, dir) || (inside && g_file_has_prefix(cur, dir)));
    };
    int now = index_of(&current());
    if (now >= 0 && shows(tabs_[now])) return true;
    for (size_t i = 0; i < tabs_.size(); ++i)
        if (shows(tabs_[i])) {
            gtk_notebook_set_current_page(GTK_NOTEBOOK(notebook_), static_cast<int>(i));
            return true;
        }
    return false;
}

std::vector<FilePanel *> Lister::dir_tabs(const std::function<bool(GFile *dir)> &inside) const {
    std::vector<FilePanel *> out;
    for (const Tab &t : tabs_)
        if (t.panel && !t.panel->is_chat())
            if (GFile *cur = t.panel->current_dir(); cur && inside(cur)) out.push_back(t.panel.get());
    return out;
}

bool Lister::close_chat_tab(const std::string &pk) {
    for (const Tab &t : tabs_)
        if (t.panel && t.panel->is_chat() && t.panel->chat_pk() == pk) {
            close_panel(t.panel.get());
            return true;
        }
    return false;
}

bool Lister::close_tab_of(FilePanel *p) {
    if (index_of(p) < 0) return false;
    if (tabs_.size() > 1) close_panel(p);
    else if (p->is_chat()) {
        p->close_chat();
        grab_list_focus();
    }
    return true;
}

void Lister::close_panel(FilePanel *p) {
    if (tabs_.size() <= 1) {
        close_tab_of(p);                          // the only tab stays; a module in it goes and its folder is back
        return;
    }
    int i = index_of(p);
    if (i < 0) return;
    closing_ = true;       // GTK would select the "+" page after the last tab: choose the neighbour ourselves
    if (gtk_notebook_get_current_page(GTK_NOTEBOOK(notebook_)) == i)
        gtk_notebook_set_current_page(GTK_NOTEBOOK(notebook_), i > 0 ? i - 1 : 1);
    gtk_notebook_remove_page(GTK_NOTEBOOK(notebook_), i);
    tabs_.erase(tabs_.begin() + i);
    closing_ = false;
    grab_list_focus();
}

void Lister::close_tab() { close_panel(&current()); }

void Lister::next_tab() {
    int n = static_cast<int>(tabs_.size());
    gtk_notebook_set_current_page(GTK_NOTEBOOK(notebook_), (gtk_notebook_get_current_page(GTK_NOTEBOOK(notebook_)) + 1) % n);
}

void Lister::prev_tab() {
    int n = static_cast<int>(tabs_.size());
    gtk_notebook_set_current_page(GTK_NOTEBOOK(notebook_), (gtk_notebook_get_current_page(GTK_NOTEBOOK(notebook_)) + n - 1) % n);
}

void Lister::set_active(bool active) {
    active_ = active;
    for (auto &t : tabs_) t.panel->set_active(active);
}

bool Lister::list_has_focus() const {
    for (const auto &t : tabs_)
        if (t.panel->list_has_focus()) return true;
    return false;
}

std::vector<Lister::TabInfo> Lister::tab_infos() const {
    std::vector<TabInfo> out;
    for (const auto &t : tabs_) out.push_back({t.panel->display_path(), t.panel->show_hidden(), t.panel->own_columns(), t.panel->sort_spec()});
    return out;
}

int Lister::current_index() const {
    int i = gtk_notebook_get_current_page(GTK_NOTEBOOK(notebook_));
    return i < 0 || i >= static_cast<int>(tabs_.size()) ? 0 : i;
}

void Lister::restore_tabs(const std::vector<TabInfo> &tabs, int current) {
    if (tabs.empty()) return;
    tabs_[0].panel->set_show_hidden(tabs[0].hidden);
    tabs_[0].panel->set_own_columns(tabs[0].cols);
    tabs_[0].panel->set_sort_spec(tabs[0].sort.empty() ? "Name:a" : tabs[0].sort);   // the re-used tab: its old sorting goes
    tabs_[0].panel->open_display_path(tabs[0].path);
    for (size_t i = 1; i < tabs.size(); ++i) {
        FilePanel *p = add_panel(tabs[i].path);
        p->set_show_hidden(tabs[i].hidden);
        p->set_own_columns(tabs[i].cols);
        p->set_sort_spec(tabs[i].sort.empty() ? "Name:a" : tabs[i].sort);   // its own, not the default of new tabs
    }
    if (current < 0 || current >= static_cast<int>(tabs_.size())) current = 0;
    gtk_notebook_set_current_page(GTK_NOTEBOOK(notebook_), current);
}

void Lister::apply_column_widths(const std::vector<int> &w) {
    col_widths_ = w;
    for (auto &t : tabs_) t.panel->set_column_widths(w);
}

void Lister::restore_column_widths(const std::vector<int> &w) {
    apply_column_widths(w);
    for (auto &t : tabs_) t.panel->keep_columns_here();
}

void Lister::copy_from(const Lister &other) {
    if (&other == this) return;
    std::vector<TabInfo> infos = other.tab_infos();
    int cur = other.current_index();
    if (infos.empty()) return;
    while (tabs_.size() > 1) close_panel(tabs_.back().panel.get());     // keep one tab, it is re-used below
    restore_tabs(infos, cur);
}

void Lister::reload_all() {
    for (auto &t : tabs_) t.panel->reload();
}
