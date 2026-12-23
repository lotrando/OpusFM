// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// Lister – one side of the dual-panel window: tabs (each a FilePanel) plus
// narrow clickable strips on the left and right edge that act as "cd ..",
// like the parent gadgets of Directory Opus on the Amiga.
#pragma once

#include "filepanel.hh"

#include <functional>
#include <memory>
#include <string>
#include <vector>

class Lister {
public:
    // `edge`: the outer window edge this lister sits on (left lister = Left, right = Right).
    explicit Lister(const std::string &start_path, FilePanel::Edge edge = FilePanel::Edge::None);

    Lister(const Lister &) = delete;
    Lister &operator=(const Lister &) = delete;

    GtkWidget *widget() const { return root_; }
    FilePanel &current();

    void new_tab(GFile *dir = nullptr);    // default: duplicate the current directory; a folder open already: its tab
    void close_tab();
    bool close_chat_tab(const std::string &pk);
    bool close_tab_of(FilePanel *p);         // this tab (the only one: back to its folder); false = not in this lister
    bool has_chat_tab(const std::string &pk) const;
    // Selects the first tab whose special tab (module) `match` accepts; false = none here.
    bool select_chat_tab(const std::function<bool(const std::string &pk)> &match);  // a special tab with this pk is open here  // closes the special tab with this pk (e.g. "@preview"); false = none
    // Selects the tab (not a module) showing `dir` (`inside`: or a folder inside it, e.g. on a disk or a server);
    // the current tab first. false = none here.
    bool select_dir_tab(GFile *dir, bool inside);
    // The tabs (not modules) for which `inside` says yes, e.g. those showing a server that is being disconnected.
    std::vector<FilePanel *> dir_tabs(const std::function<bool(GFile *dir)> &inside) const;
    int tab_count() const { return static_cast<int>(tabs_.size()); }
    static inline bool tabs_expand_ = true;      // tabs share the width of the lister
    void apply_tabs_expand();                   // after a change of tabs_expand_
    void next_tab();
    void prev_tab();

    // ---- persistent state (see state.hh)
    struct TabInfo { std::string path; bool hidden; std::string cols; std::string sort = ""; };   // cols: the tab's own columns ("" = Settings); sort: FilePanel::sort_spec
    std::vector<TabInfo> tab_infos() const;
    int current_index() const;
    // Makes this lister a copy of `other` (the same tabs, folders, hidden-file flags, selected tab).
    void copy_from(const Lister &other);
    void reload_all();                       // reloads every tab (e.g. after the file type rules changed)
    // Replaces the start tab by the saved ones; `current` = tab to select.
    void restore_tabs(const std::vector<TabInfo> &tabs, int current);
    // The widths for the session: the last ones the user set (dragged, fit, reset, restored), else the current tab's.
    std::vector<int> column_widths() { return col_widths_.empty() ? current().column_widths() : col_widths_; }
    void set_default_widths(const std::vector<int> &w) { col_widths_ = w; }   // for the tabs opened later
    // The sorting of the tabs opened later (the last one clicked in any tab; "" = by name). Shared by both listers.
    static inline std::string default_sort_;
    void apply_column_widths(const std::vector<int> &w);
    void restore_column_widths(const std::vector<int> &w);   // from the session: kept in the folders reopened
    void fit_columns() { apply_column_widths(current().fit_columns()); }      // all tabs get the widths of this one
    void reset_columns() { apply_column_widths(current().reset_columns()); }   // all tabs, and tabs opened later

    // Gear button in front of the "+" button.
    void set_settings_callback(std::function<void()> cb) { on_settings_ = std::move(cb); }

    void set_active(bool active);
    void grab_list_focus() { if (notebook_) current().grab_list_focus(); }   // not after the window has gone (quitting)
    bool alive() const { return notebook_ != nullptr; }   // false once the window has gone (quitting)
    bool list_has_focus() const;
    void set_focus_callback(std::function<void(Lister *)> cb) { on_focus_ = std::move(cb); }

private:
    struct Tab {
        std::unique_ptr<FilePanel> panel;
        GtkWidget *label;
    };

    FilePanel *add_panel(const std::string &path);
    void close_panel(FilePanel *p);
    void update_tab_label(FilePanel *p);
    int  index_of(const FilePanel *p) const;

    GtkWidget *root_ = nullptr;
    GtkWidget *notebook_ = nullptr;
    std::vector<Tab> tabs_;
    FilePanel::Edge edge_ = FilePanel::Edge::None;
    bool ready_ = false;
    FilePanel *last_panel_ = nullptr;  // the tab the user last worked in (focus or selection), also while the "+" page is selected
    int last_real_ = 0;                // the last selected real tab (the "+" page is selected for a moment when it is clicked)
    GtkWidget *plus_page_ = nullptr;   // the last page: an empty page whose tab is the "+" button
    gint64 last_press_ = 0;            // time of the last mouse press on the notebook (monotonic, µs)
    bool closing_ = false;             // a tab is being closed: do not take the "+" page for a click
    bool active_ = false;
    std::vector<int> col_widths_;
    std::function<void(Lister *)> on_focus_;
    std::function<void()> on_settings_;
};
