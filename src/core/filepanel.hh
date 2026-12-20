// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// FilePanel – one file lister built on GTK4.
//
// Everything is plain GTK4 (GtkColumnView over a
// GtkDirectoryList), so the whole model chain is lazy and handles huge
// directories.
#pragma once

#include <gtk/gtk.h>
#include "filetypes.hh"

#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace dirsize { struct Measure; }

class FilePanel {
public:
    // Kept for the Lister's constructor calls. The old edge strips are gone: the first
    // column of the list is now the "..": click = cd .., right click = previous directory.
    enum class Edge { None, Left, Right };
    explicit FilePanel(const std::string &start_path, Edge edge = Edge::None);
    ~FilePanel();

    FilePanel(const FilePanel &) = delete;
    FilePanel &operator=(const FilePanel &) = delete;

    GtkWidget *widget() const { return root_; }

    void set_directory(GFile *dir);   // does not take ownership
    void reload();                    // re-read the current directory
    // A folder renamed: the panels in it (or deeper) go to its new name (path line, tab name)
    static void follow_renamed(GFile *before, GFile *after);
    void reveal(GFile *file);         // show the directory of `file` and put the cursor / selection on it
    void show_width_share(int pct);   // while the divider is dragged: "52 %" in the status line (-1 = the status again)
    void follow_name(const std::string &name);   // the cursor onto this entry when it appears (a rename: its new name)
    GFile *current_dir() const { return cur_; }  // not owned
    bool in_archive() const { return in_archive_; }   // browsing inside an AVFS archive
    GtkWindow *window() const { return root_ ? GTK_WINDOW(gtk_widget_get_root(root_)) : nullptr; }

    // Selected entries (without ".."). Each returned GFile is a new reference
    // the caller must unref.
    std::vector<GFile *> selected_files(bool cursor_too = true) const;   // cursor_too: nothing selected → the entry the user put the cursor on
    void go_up();                     // parent dir, re-selects the dir we left
    void toggle_hidden();
    bool show_hidden() const { return show_hidden_; }
    void set_show_hidden(bool on);
    static void set_up_width(int px);      // width of the ".." column / strip
    static void set_up_mode(int mode);
    // Text colour of the entry by the file type rules (CSS colour, "" = none). `info` needs the attributes of the list.
    static std::string rule_colour(GFileInfo *info);     // 0 = a segment per row, 1 = one strip along the lister, 2 = off
    // Icons in the Name column (Settings → General): of folders / of files.
    static inline bool show_dir_icons_ = true, show_file_icons_ = true;
    static void set_path_bottom(bool bottom);      // moves the address line of all panels at once
    // The window is closing (Quit): its widgets go away before the panels do, so from now on nothing that answers
    // late (free space, Git, sizes …) may touch them. Set by main.cc in the close-request of the main window.
    static inline bool closing_ = false;
    static void set_status_bottom(bool bottom);    // the status line: above the address line (bottom) or above the list
    static inline bool path_at_bottom_ = true;     // address line below the list (set before the panels are created)
    static inline bool status_at_bottom_ = true;   // status line just above the address line / below the list
    void relayout();                               // order of path entry, status line and list in the panel
    // ◀ ▶ by the path, separately for the left (0) and the right (1) lister: 0 = left of the path, 1 = right of it,
    // 2 = ◀ left and ▶ right of it, 3 = hidden (Alt+Left / Alt+Right still work).
    static inline int nav_pos_[2] = {0, 0};
    // the columns of a folder that opens (Settings → Listers → Columns): 1 fit to the texts (default),
    // 2 the default widths (like Columns: reset), 3 the user's saved widths (saved_widths_), 0 as they are
    static inline int auto_fit_ = 1;
    static inline int row_px_ = 33;                // about the height of a row (PgUp / PgDn), by Settings → Row spacing           // each folder that opens fits its columns (like Fit Columns)
    static void set_nav_pos(int side, int pos);
    static int nav_pos_from(const std::string &s);   // "left" / "right" / "around" / "hidden" -> 0..3
    void place_nav();                              // puts ◀ ▶ where nav_pos_ of this lister says
    static void set_icons(bool dirs, bool files);
    // The columns after Name, separately for the left (0) and the right (1) lister (Settings → Listers → Columns).
    // Order = order in the list: Size, Modified, Mode, Owner, Group, Comment, Extension, Type, Git.
    static constexpr int kColumns = 9;
    static constexpr int kGitColumn = 8;
    static inline bool show_col_[2][kColumns] = {{true, true, true, false, false, false, false, false, false},
                                                 {true, true, true, false, false, false, false, false, false}};
    static void set_columns(int side, const bool on[kColumns]);
    static inline int order_[kColumns] = {0, 1, 2, 3, 4, 5, 6, 7, 8};   // the order after Name (the same in both listers)
    static void set_order(const int order[kColumns]);
    // ---- thumbnails (thumbs.hh) ----
    static inline bool row_thumbs_ = false;       // small thumbnails of pictures in place of their icons in the list
    static void set_row_thumbs(bool on);
    static inline bool grid_side_[2] = {false, false};   // the lister shows a grid of thumbnails instead of the list
    static void set_grid(int side, bool on);
    static inline int grid_size_ = 1;             // the nearest preset: 0 = Small, 1 = Medium, 2 = Large (Apps tab too)
    static inline int grid_px_ = 160;             // the picture of a tile: 64 … 320 px, any size (Ctrl + wheel)
    static constexpr int kGridPx[3] = {96, 160, 240};   // Small / Medium / Large
    static void set_grid_size(int size);          // a preset
    static void set_grid_px(int px);              // any size: the tiles resized at once, made again a moment later
    static inline std::function<void(int px)> on_grid_size_;   // the size was changed in the lister: saved by main
    // A key of the lister was used (accel like "<Alt>Left", what it does): main shows it when "Show the keys pressed" is on.
    static inline std::function<void(const char *accel, const char *what)> on_key_used_;
    // The user dragged a column / clicked a column title: main makes these the default of the tabs opened later.
    static inline std::function<void(FilePanel *)> on_user_widths_;
    static inline std::function<void(FilePanel *)> on_user_sort_;
    static inline std::function<void(FilePanel *, GFile *dir)> on_open_tab_;   // the middle button on a folder: a new tab
    // "Saved widths" (auto_fit_ 3): every folder / tab / window opens with these; a drag in that mode saves them again.
    static inline std::vector<int> saved_widths_;
    static inline std::function<void()> on_saved_widths_;   // main writes saved_widths_ + auto_fit_ to buttons.conf
    static void use_saved_widths(const std::vector<int> &w);
    void fit_widths(int *out, bool limit_name, int pad);   // the widths Fit would give (10 columns), pad px of air        // like column_widths, but a column GTK sizes itself gives its width on screen   // remember + apply to every list tab now
    void resize_tiles();                         // the tiles shown now, to grid_px_ (no new tiles)
    void make_grid_factory();                     // the factory of the grid (new tiles when the size changes)
    bool grid_mode() const { return grid_mode_; }
    int side() const { return side_; }

    // Name without ".ext" where the Extension column is shown (Settings → Listers → Columns).
    static inline bool name_noext_ = false;
    static void set_name_noext(bool on);
    bool hide_ext_in_name() const { return name_noext_ && col_on(6); }
    // The tab's own columns (a right click on the column titles): they win over Settings until "As in Settings".
    bool col_on(int i) const { return own_cols_ ? my_col_[i] : show_col_[side_][i]; }
    std::string own_columns() const;              // "" = as in Settings; else "name,size,…" (saved with the tab)
    void set_own_columns(const std::string &keys);   // "" = back to Settings
    std::string sort_spec() const;                // the tab's sorting, "Size:d" ("" = by name, A→Z); saved with the tab
    void set_sort_spec(const std::string &spec);
    void columns_menu(double x, double y);        // the list of columns with ticks (at x, y of the list)
    static const char *column_key(int i);         // "size", "mtime", … (buttons.conf)
    static const char *column_title(int i);       // "Size", "Modified", …

    // ---- persistent state (see state.hh)
    std::string display_path() const;             // current dir as shown in the path entry
    void open_display_path(const std::string &p); // like the constructor: falls back to $HOME
    std::vector<int> column_widths() const;       // Name, Size, Modified, Mode, Owner, Group, Comment, Ext, Type (always
                                                  // in this order, whatever the order on screen); 0 = not set by the user
    void set_column_widths(const std::vector<int> &w);
    void measure_dirs(const std::string &only = "");   // sizes of the folders (`only` / the selected ones / all) into Size
    std::vector<int> fit_columns();               // every column as wide as its longest text (returns the widths)
    void spread_columns();                        // the room left over shared among the columns (Reset)
    std::vector<int> reset_columns();             // the default widths (returns them)
    // The widths are the user's for the folder shown now (dragged, or restored from the session): Settings →
    // Columns (fit / reset on a folder that opens) leaves them alone until another folder opens in this tab.
    void keep_columns_here();

    // ---- keyboard control: the cursor is separate from the selection ----
    static constexpr int kPage = 100000;          // pass ±kPage to move by one screenful
    void move_cursor_by(int delta);
    void cursor_first();
    void cursor_last();
    void select_entry(int move);                  // toggle selection of the cursor entry, then move
    void select_all();
    void select_none();
    void invert_selection();
    std::vector<GFileInfo *> entries() const;     // the shown entries without ".." (new references: unref them)
    void select_names(const std::set<std::string> &names);   // exactly these entries become selected
    bool is_loading() const;                      // the folder is still being read
    void activate_cursor();                       // like double click / Enter on the cursor entry
    void enter_cursor_dir();                      // enter the directory (or archive) under the cursor
    GFile *cursor_dir() const;                    // directory under the cursor (new ref) or nullptr
    void go_back();                               // previous directory in this lister's history
    void go_forward();                            // … and forward again (after go_back)
    void focus_path_entry();
    std::string dir_name() const;                 // short name for tab titles
    void set_dir_changed_callback(std::function<void(FilePanel *)> cb) { on_dir_changed_ = std::move(cb); }
    // true: the cursor moves without selecting. false: GTK default (selection follows cursor).
    static void set_separate_cursor(bool on) { separate_cursor_ = on; }

    // File type rules (row colours). Call again whenever the rules change.
    static void apply_file_rules(const std::vector<ftypes::Rule> &rules);
    // Called before a file is opened; returns true if it took care of it (a rule with its own command).
    static void set_open_handler(std::function<bool(FilePanel &, const std::string &path)> h) { open_handler_ = std::move(h); }

    // Typing "sftp://host/dir" (any "scheme://") into the path field: the handler connects and navigates.
    static void set_uri_handler(std::function<bool(FilePanel &, const std::string &uri)> h) { uri_handler_ = std::move(h); }
    GFile *cursor_file() const;       // the entry under the cursor (a new reference, or null)

    // ---- a Tox chat in this tab (toxpane.hh): the list is hidden and the chat is shown in its place ----
    using ChatFactory = std::function<GtkWidget *(FilePanel *, const std::string &pk)>;
    static inline ChatFactory chat_factory_;      // set by main when OpusFM is built with Tox
    void open_chat(const std::string &pk);        // "" = the list of contacts
    void close_chat();                            // back to the folder
    bool is_chat() const { return chat_ != nullptr; }
    GtkWidget *chat_widget() const { return chat_; }   // the widget shown in place of the list (chat, applications)
    const std::string &chat_pk() const { return chat_pk_; }
    void set_chat_title(const std::string &t);    // the title of the tab
    int path_row_height();                        // the height of the path line (also while a chat hides it)
    int header_row_height();                      // the height of the column titles of the list (0 = none shown)
    // a module's strip under its head (what runs, the categories …) like the column titles: their colours (class
    // column-strip, from the palette; a chosen button of it: class strip-on) and their height, set whenever it is
    // shown, so it follows Settings → Lists → row spacing like the lister; the strip's own CSS sets no height or colour
    void size_like_column_titles(GtkWidget *strip);

    void grab_list_focus();
    bool list_has_focus() const;
    void set_active(bool active);

    // Called when keyboard focus enters this panel.
    void set_focus_callback(std::function<void(FilePanel *)> cb) { on_focus_ = std::move(cb); }

private:
    int  cols_by_us_ = 0;                         // >0: the program sets the widths (not a drag of the user)
    int  sort_by_us_ = 0;                         // >0: the program sets the sorting (not a click of the user)
    std::string keep_cols_dir_;                   // the folder whose widths the user set ("" = none)
    bool keep_cols_next_ = false;                 // not loaded yet: the first folder that loads keeps them
    bool keep_cols() const;
    static void on_col_width(GObject *col, GParamSpec *, gpointer self);
    // GTK callbacks (static trampolines)
    static inline std::function<bool(FilePanel &, const std::string &)> open_handler_;
    static inline std::function<bool(FilePanel &, const std::string &)> uri_handler_;

    // Selecting with the right mouse button: press and drag to paint rows, a plain click toggles one row.
    int  row_at(double x, double y) const;               // list position under the pointer or -1
    void rsel_apply(int from, int to);
    static void on_rsel_pressed(GtkGestureClick *, int n_press, double x, double y, gpointer self);
    static void on_rsel_end(GtkGesture *, GdkEventSequence *, gpointer self);
    static void on_rsel_motion(GtkEventControllerMotion *, double x, double y, gpointer self);
    bool rsel_active_ = false, rsel_select_ = true;
    int  rsel_last_ = 0;
    static void on_activate_row(GtkColumnView *, guint position, gpointer self);
    static void on_loading_changed(GObject *, GParamSpec *, gpointer self);
    static void on_model_changed(GListModel *, guint, guint, guint, gpointer self);
    static void on_selection_changed(GtkSelectionModel *, guint, guint, gpointer self);
    static void on_path_entered(GtkEntry *, gpointer self);
    static void on_focus_enter(GtkEventControllerFocus *, gpointer self);
    static gboolean filter_visible(gpointer item, gpointer self);

    void activate_row(guint position, bool launch_files);
    GFileInfo *info_at(guint pos) const;   // new ref or nullptr
    guint n_items() const;
    int  page_size() const;
    void set_cursor(guint pos);
    void load(GFile *dir);            // like set_directory but keeps pending_select_
    void update_dotdot();
    void build_columns();
    int  text_width(const char *sample) const;   // pixels of `sample` in the monospace font
    void install_shortcuts();
    void update_status();
    void after_loaded();
    void name_cd_tracks();
    int  find_position(const char *name) const;
    void select_position(guint pos);

    GtkWidget *root_        = nullptr;  // vertical box: path | status | list
    GtkWidget *path_entry_  = nullptr;
    GtkWidget *path_row_ = nullptr, *nav_back_ = nullptr, *nav_fwd_ = nullptr;   // ◀ ▶ + the path line
    GtkWidget *grid_btn_ = nullptr;               // the size of the thumbnails, at the end of the path line (grid only)
    void grid_size_menu();
    GtkWidget *nav_hist_ = nullptr;               // ▾ (recent folders) next to ◀ ▶; inside the path when they are hidden
    void update_nav();                            // ◀ ▶ usable or not, their tooltips
    GtkWidget *list_        = nullptr;  // GtkColumnView
    GtkColumnViewColumn *col_[kColumns] = {};    // Size … Type (owned by the column view)
    bool own_cols_ = false;                       // this tab has its own columns (my_col_), not Settings'
    bool my_col_[kColumns] = {};
    void columns_changed(bool ext_before, bool git_before);   // after a change of the shown columns
    GtkColumnViewColumn *name_col_ = nullptr;
    GtkColumnViewColumn *canon(int i) const { return i == 0 ? name_col_ : (i <= kColumns ? col_[i - 1] : nullptr); }   // 0 = Name
    int side_ = 0;                                // 0 = in the left lister, 1 = in the right one
    void apply_columns();
    // Typing a name in the list: the cursor jumps to the first entry starting with what was typed (a pause of 1 s
    // starts a new word). Keys given to buttons win: they are handled by the window before the list sees them.
    bool type_ahead(guint keyval, GdkModifierType state);
    void toggle_cursor_selection(bool next, bool measure);   // Insert / Space
    bool keysel_ = false;
    std::string typed_;
    // marking with the keyboard (Insert / Space): the arrows then only move the cursor and the marks stay,
    // until Esc (clears them), a click or another folder
    bool kb_marking_ = false;
    gint64 typed_at_ = 0;
    void stop_measure();
    bool measure_tick();
    // running folder size calculations (see dirsize.hh): Space on one folder after another measures them side by side
    struct MeasureJob {
        std::shared_ptr<dirsize::Measure> m;
        std::vector<GFileInfo *> infos;           // the rows being measured (references)
        std::string dir;                          // the folder that holds them (for the size cache)
    };
    std::vector<MeasureJob> measures_;
    void measure_names(const std::set<std::string> &names);   // these folders, beside the ones still running
    std::set<std::string> rsel_dirs_;             // folders marked by a drag with the right button (measured at its end)
    guint measure_timer_ = 0;
    GtkWidget *list_row_ = nullptr;
    void apply_size_cache();
    int        col_min_[4]  = {0, 0, 0, 0};  // measured minimum widths (Name, Size, Modified, Mode)
    GtkWidget *status_      = nullptr;
    std::string free_path_;                       // free-space cache of the status line
    guint64     free_bytes_ = UINT64_MAX;
    guint64     total_bytes_ = 0;             // size of the filesystem (for "NN % used")
    gint64      free_stamp_ = 0;
    bool        free_busy_ = false;               // a question for the free space is on the way (in the background)
    std::string free_for_;                        // the folder free_bytes_ belongs to

    std::shared_ptr<int> alive_ = std::make_shared<int>(0);   // an answer that comes later sees whether the panel lives
    GtkDirectoryList  *dir_list_  = nullptr;  // owned by the model chain
    GtkFilter         *filter_    = nullptr;  // owned by the model chain
    GtkSelectionModel *selection_ = nullptr;  // owned by the column view

    GListStore  *dotdot_store_ = nullptr;  // holds the synthetic ".." row (0 or 1 items)
    GFileInfo   *dotdot_info_  = nullptr;
    bool         has_dotdot_   = false;
    bool         in_archive_   = false;
    bool         active_ = false;
    guint        restore_idle_ = 0;            // pending 'put the cursor back' callback
    guint        unsel_idle_ = 0;              // pending "drop the selection GTK made when the list got focus"
    guint        cursor_ = 0;                  // keyboard cursor (row index)
    bool         cursor_moved_ = false;    // the user put the cursor there (not only the opening of the folder)
    std::vector<std::string> back_stack_;
    bool         going_back_ = false;
    std::vector<std::string> recent_;             // the folders of this tab, newest first, each once (▾ in the path)
    void show_recent();                           // the list under the address line
    std::vector<std::string> fwd_stack_;          // where go_back came from (cleared by a new way)
    bool         going_forward_ = false;
    std::function<void(FilePanel *)> on_dir_changed_;
    static inline bool separate_cursor_ = false;
    // The "parent directory" button: one segment per row (column ".."), one strip along the lister, or none.
    static inline int up_width_ = 36;               // px, both for the segments and for the strip
    static inline int up_mode_ = 0;                 // 0 = per row, 1 = one strip, 2 = off
    static inline std::set<FilePanel *> all_panels_;
    GtkColumnViewColumn *up_col_ = nullptr;         // the ".." column (owned by the column view)
    GtkWidget *up_strip_ = nullptr;                 // the strip next to the list
    void apply_up_mode();
    bool         refocus_after_load_ = false;  // list had focus when a load started

    GtkWidget   *chat_ = nullptr;              // the chat shown in place of the list (child of root_)
    GtkWidget   *list_sw_ = nullptr, *grid_ = nullptr, *grid_sw_ = nullptr;   // the list / the grid of thumbnails
    bool         grid_mode_ = false;
    void         apply_view();
    // Git status of the entries (the Git column): `git status` in the background, again 1 s after a change
    GCancellable *git_cancel_ = nullptr;
    guint         git_timer_ = 0;
    void          refresh_git();
    void          scroll_view(guint pos, GtkListScrollFlags flags);   // in the list or the grid
    void          cursor_to_top();                // the cursor's row to the top of the list (type-ahead found it)
    void          schedule_git();
    static void   on_git_done(GObject *src, GAsyncResult *res, gpointer data);
    std::string   git_branch_;                 // "main ↑2 ↓1" of the repository of this folder ("" = none)
    std::string  chat_pk_, chat_title_;
    GFile       *cur_ = nullptr;
    bool         show_hidden_ = false;
    std::string  pending_select_;      // name to select after the next load
    std::string  follow_;              // follow_name: the entry still awaited
    gint64       follow_until_ = 0;    // … until then (monotonic µs)
    std::string  sort_keep_;           // the cursor's entry while the list is sorted anew
    double       sort_y_ = -1;         // … its row's place in the view (px from the top of the list; -1 = unknown)
    double       sort_rh_ = 0;         // … the height of a row
    int          sort_ticks_ = 0;      // frames waited for the sorted list
    double       row_height() const;   // of the list's rows (0 = none shown)
    void try_follow();
    // GTK's directory list adds a new file at once but never reads it again: a file written after it appeared
    // (a screenshot, a download) kept the size 0. A monitor of our own reads such files again (watch_dir).
    GFileMonitor *mon_ = nullptr;
    GObject *models_held_[2] = {nullptr, nullptr};   // dir_list_ and selection_, held for the same reason
    GtkSorter *cv_sorter_ = nullptr;   // the column view's sorter (held: it can outlive the panel when a tab is closed)
    guint         mon_timer_ = 0;
    std::set<std::string> mon_names_;    // files written meanwhile (read again by refresh_written)
    std::set<gpointer> refilter_hide_;   // refresh_written: out of the list for a moment (their rows are built anew)
    void watch_dir();
    void refresh_written();
    int          width_share_ = -1;    // show_width_share
    std::function<void(FilePanel *)> on_focus_;
};
