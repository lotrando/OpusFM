// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// buttoncfg – the user's own changes to the button bar, kept in
// ~/.config/opusfm/buttons.conf ($OPUSFM_BUTTONS overrides the path).
//
// The bar itself comes from the built-in defaults. This file only holds *overrides* of single slots, so every
// button that is not mentioned stays as it is:
//
//     [layout]                only when the file describes the whole bar:
//     owned = true            rows / cols / banks = size of the grid and the number of banks
//
//     [b0.3]                  bank 0, slot 3 (row by row); [b1000.2] = path column, row 2
//     label = Copy            left click: label, text colour, background (absent = unchanged)
//     fg    = #ffffff
//     bg    = rgb(28,113,216)
//     left  = copy            left click function: "id" or "id argument" (empty = none)
//     right_label / right_fg / right_bg / right
//                             the same for the right click; the button shows this look
//                             while the right mouse button is pressed
//     id "shell" runs a command: right = shell xdg-open {F}
#pragma once

#include <map>
#include <vector>
#include <string>
#include <tuple>

namespace bcfg {

struct Func {
    std::string id, arg;
    bool empty() const { return id.empty(); }
};

std::string format(const Func &f);       // "id" or "id arg"
Func parse(const std::string &text);     // inverse of format()

// One click of a button: its own look (label, colours) and its own function.
struct Side {
    bool has_label = false, has_fg = false, has_bg = false, has_func = false;
    std::string label, fg, bg;
    bool has_key = false;                // keyboard shortcut of this click (GTK accelerator, e.g. "F5")
    std::string key;
    Func func;                           // has_func with an empty id = "no function"
    bool any() const { return has_label || has_fg || has_bg || has_func || has_key; }
};

struct Override {
    Side side[2];                        // 0 = left click, 1 = right click
    bool any() const { return side[0].any() || side[1].any(); }
};

// Bank number of the column of path buttons (the first button column).
constexpr int kPathBank = 1000;

struct Config {
    // owned = false: the bar comes from the built-in set and `slots` only
    // hold changes of single buttons. owned = true: this file describes the whole bar - the
    // grid size and every button (functions of built-in buttons are kept as "base b.s").
    bool owned = false;
    int rows = 0, cols = 0, banks = 0;                 // valid when owned
    std::string ui_selected_text;                     // text colour of the selected rows (over the file type colours; "" = yellow)
    std::string ui_selected, ui_cursor, ui_active;     // colours of selected rows, the cursor row, the active panel's frame
    std::string ui_root_selected, ui_root_active;      // the same two when OpusFM runs as root ("" = red)
    std::string ui_status_bg, ui_status_fg;            // the bottom bar: background and text ("" = the theme's)
    std::string ui_caret;                              // the text cursor of the editor, viewer … ("" = the theme's)
    std::string icons_dirs, icons_files;            // "0" = hide the icons of folders / files (empty = shown)
    std::string yt_layout;                          // YouTube viewer: "top" (player above the list, default) or "side"
    std::string yt_size_top, yt_size_side;          // YouTube viewer window size "WxH" for the two layouts
    std::string status_pos;                         // "top" / "bottom": the status line of each panel (default bottom, above the address line)
    std::string path_pos;                           // "top" / "bottom": the address line of each panel (default bottom)
    std::string palette_groups;                     // "0" = the command palette as one list, without the headings
    std::string palette_chips;                      // "0" = the command palette without the buttons before its lines
    std::string active_bar;                         // "1" = the address line of the active lister (and the head of a
                                                    // module tab) in the colour of the column titles
    std::string chip_width;                         // px, the smallest width of the chips of minimised windows ("" = 250; 150 … 900)
    std::string button_height;                      // px added to the height of the bar's buttons ("" = 0; -6 … +10)
    std::string row_spacing;                        // the rows of the listers: "" normal, "compact", "tight"
    std::string fit_auto;                           // a folder that opens: "" / "1" fit the columns, "reset", "saved", "0" keep
    std::string col_saved;                          // the user's saved column widths ("saved"): Name,Size,… px, comma separated
    std::string nav_left, nav_right;                // ◀ ▶ by the path of the left / right lister: "left" (default), "right", "around", "hidden"
    std::string tab_height, tab_gap, tab_radius, tab_expand;   // tabs: "compact"/"normal"/"large", px, px, "0" = fixed width
    std::string tags_button;                        // "1": the button Edit Tags was offered once (a deleted one stays deleted)
    std::string name_underscores;                   // "1": spaces of new file names become underscores
    std::string img_wheel;                          // "browse": the image viewer's wheel goes to the previous / next picture (Ctrl + wheel zooms); else it zooms
    std::string text_wrap;                          // "1": word wrap in the text viewer / editor
    std::string yt_audio;                           // audio format of the YouTube downloads: "opus" (default), "mp3", "m4a" ...
    std::string player_title;                       // characters: width of the track title of the docked player (default 40)
    std::string player_docked;                      // "1": the audio player starts docked at the bottom
    std::string player_dock_pos;                    // the docked player: "" at the very bottom, "above" above the buttons
    std::string player_colors;                      // the player's own window: "" the colours of the system, "opusfm" of OpusFM
    std::string tox_call_bar;
    std::string tox_received, tox_per_contact;      // the folder of received files ("" = the profile's), "1" = per contact                       // "0" = no call bar by the player during a Tox call (default shown)
    std::string module_single;                      // "0" = a module may be open in more tabs (default: one tab each)
    std::string module_path;                        // "replace" = a folder opened over a module replaces it (default: a new tab)
    std::string calc_font;                          // "digital" = the calculator's display in DSEG ("" = the system's)
    std::string calc_docked;                        // "1" = the calculator opens docked in the strip of the main window
    std::string calc_lcd;                           // the colour of the digital display: "" green, yellow, red, blue
    std::string show_keys;                          // "1" = a small sign shows each shortcut used (to learn them)
    std::string settings_desc, settings_tips;       // Settings: "0" = no descriptions under the options / no help on hover
    std::string settings_tab;                       // "1" = Settings open in a tab of the lister (default: a window)
    std::string settings_size, page_size;           // "WxH" the user gave the Settings window / the Buttons window
    std::string palette;                            // the palette of the whole look ("" = the user's own colours)
    std::string buttons_3d;                         // "1" = the small buttons of the tabs and by the path raised (default flat)
    std::string force_dark;                         // "" = OpusFM is always dark (default), "0" = follows the system
    // the keys of the music player (GTK accelerator names, "<Shift>Escape"; "" = the default, "-" = off):
    // stop, previous, next, pause, dock / undock, track list
    std::string player_keys[6];
    std::string col_comment;                       // "1" = show the Comment column (user.xdg.comment)
    // The columns of the left / right lister: "name,size,mtime,…" (see FilePanel::column_key); "" = from col_owner … above.
    std::string columns_left, columns_right;
    std::string name_noext;                        // "1" = Name without the extension where the Extension column is on
    std::string column_order;
    std::string start_left, start_right;
    std::string thumbs_rows;                       // "1" = small thumbnails of pictures in the list
    std::string grid_left, grid_right;             // "1" = the lister shows the grid of thumbnails
    std::string grid_size;                         // "small", "medium" (default), "large"
    std::string size_editor, size_viewer, size_image, size_markdown;   // "WxH" px of those windows ("" = default)
    std::string syntax_scheme;                     // GtkSourceView scheme of the code views ("" = Adwaita by the theme)           // start folder of the first tab ("" = the last saved one)                      // "size,mtime,…" = the order after Name in both listers ("" = default)
    std::string col_owner, col_group;              // "1" = show the Owner / Group column of the lists
    std::string mpv_hwdec;                         // "auto-safe" (default) or "no"
    std::string up_width;                          // px, width of the ".." button (rows and strip), default 36
    std::string path_width;                        // px, width of the path / disks column, default 210; "buttons" = like one button
    std::string path_icon_dev;                     // "1" = icons of the devices on the path column (USB, CD, disk, FTP …)
    std::string path_icon_dir;                     // "1" = folder icons on the directory buttons of the path column
    std::string place_tab;                         // "0" = the path column buttons open in the current tab (default: a new tab)
    std::string apps_icon;                         // the icons of the Apps tab in px (Ctrl + wheel there; "" = by the grid size)
    std::string path_click;                        // "active" = a path button opens in the active lister only (default: left click = left lister, right click = right)
    std::string path_arrows;                       // "0" = path buttons without the ◀ ▶ parts (default on)
    std::string path_names;                        // "1" = directory buttons show the folder's own name ("Documents")
    std::string preview_mode;                      // "lister" (default: in place of the other lister) / "window"
    std::string preview_size;                      // "WxH": the size of the preview window
    std::string tray_cover;                        // the album cover as the tray icon: "hidden" (default, only while the window is hidden) / "always" / "never"
    std::string close_to_tray;                     // "1" = the window's close button hides OpusFM into the tray
    std::string path_side;                         // "left" / "right": the path / disks column beside the buttons (default left)
    std::string up_mode;                           // the ".." button: "rows" (default), "strip" or "off"
    std::string font_list, font_buttons, font_tabs, font_status;   // fonts (Pango description, e.g. "Noto Sans 11"); empty = theme default
    std::string font_code;                         // the text of the editor, viewer and preview ("" = monospace)
    std::string media_fg, media_bg;                    // look of the automatic buttons of mounted media (empty = default)
    std::string torrent_url, torrent_user;             // Transmission RPC (Settings → Services); "" = localhost
    std::string torrent_pass;                          // only without a keyring (otherwise the keyring keeps it)
    std::string torrent_sort;
    std::string torrent_cols;                          // Torrents tab: widths of the columns after Name ("" = default)
    std::string torrent_compact;                       // Torrents tab progress: "" bar, "1" circle, "none" nothing                          // Torrents tab: name (default), added, progress, speed, size
    std::string github_cols;                           // GitHub tab: widths of the columns after Name ("" = default)
    std::string github_desc;                           // GitHub tab: "0" = the names only, no descriptions
    std::string github_user, github_token;             // GitHub tab (the token only without a keyring)
    std::string github_https;                          // "1" = clone with https:// (default: SSH, your key)
    // Claude tab: the program ("" = found by itself), the e-mail for the login page, the model ("" = Claude's
    // default; opus, sonnet, haiku …), the permissions ("" = ask, "acceptEdits" = edits without asking, "plan")
    std::string claude_path, claude_email, claude_model, claude_perm;
    std::string ollama_url, ollama_model;               // Ollama tab: the server ("" = 127.0.0.1:11434), the model of new tabs
    std::string radiance_url, radiance_model, radiance_key;   // Radiance tab (OpenAI API): "" = 127.0.0.1:8000, the model, the API key
    std::string claude_effort;                          // Claude tab: --effort ("" = Claude's default; low … max)
    std::string voice_off;                          // "1": dictation (the microphones) off (Settings → Services → Speech)
    std::string voice_mode;                         // "end": written down when the recording stops; "" = after each sentence
    std::string voice_pause;                        // the seconds of silence that end a sentence ("" = 0.8)
    std::string claude_voice_model, claude_voice_lang;    // dictation: whisper.cpp model ("" = found), language ("" = system)
    std::string web_adblock;                           // "0" = no blocking of ads in the web views (default: on)
    std::string term_tab, term_zoom;                   // [terminal]: tab = "1": terminals in a lister tab; the size of the text
    std::string web_force_dark;                        // "1" = every page dark (colours inverted, pictures kept)
    std::string web_filters;                           // addresses of WebKit content blocker lists, one per line ("" = EasyList)
    std::string torrent_open;                          // Enter on a torrent: "0" = show it in its folder, else open its folder
    std::string sysdir_fg, sysdir_bg;                  // look of the system directory buttons (/boot, /etc …; empty = default)
    int path_rows = 0;                                 // rows of the path column (0 = same as rows)
    std::string preset;                                // [layout] preset: the button set it came from (simple / categories /
                                                       // author / mine; "" = the user's own from before the sets)
    bool preset_fonts = false;                         // a loaded set brings its fonts too (Simple: the system's, By Author:
                                                       // the author's, Custom: the kept ones); not saved in buttons.conf
    int prows() const { return path_rows > 0 ? path_rows : rows; }

    // Buttons that fell outside the grid when it was made smaller (bank, row, column; the path column: column 0).
    // They are kept (and saved) so that making the grid bigger again - or an accidental click on "less rows / columns" -
    // brings them back.
    std::map<std::tuple<int, int, int>, Override> hidden;
    std::map<std::pair<int, int>, Override> slots;     // (bank, slot); the path column is kPathBank

    Override *find(int bank, int slot);
    const Override *find(int bank, int slot) const;
    Override &get(int bank, int slot) { return slots[{bank, slot}]; }
    void drop(int bank, int slot) { slots.erase({bank, slot}); }

    // Owned config only. Buttons keep their row and column.
    void resize(int new_rows, int new_cols);
    void remove_bank(int bank);                        // later banks move down by one
    void set_banks(int n);                             // drops the buttons of banks that no longer exist
    void swap_slots(int bank, int a, int b);
    void swap_across(int bank_a, int a, int bank_b, int b);   // a button of one bank <-> a button of another
    void copy_across(int bank_from, int from, int bank_to, int to);
    void copy_slot(int bank, int from, int to);
    // Move/copy only one side (0 = left click, 1 = right click) between slots, also across sides.
    void swap_side(int bank, int a, int sa, int b, int sb);
    void copy_side(int bank, int from, int sf, int to, int st);
};

extern const char *const kPlayerKeyNames[6];   // buttons.conf [player_keys]: stop, prev, next, pause, dock, list
std::string path();
std::string paths_path();                // paths.conf: the path column (deleted: back from the default)
bool load(Config &out);                  // false: no file / unreadable
bool load_default(Config &out);          // the built-in default set (the one written on the first start)
bool ensure_default();                   // writes the built-in default buttons.conf when there is none (true = a new user)
bool save(const Config &in, std::string *error = nullptr);

// Button sets (Settings → Buttons → Button set): ready-made banks to switch between. Only the banks change
// (rows, columns, banks and their buttons); the path column and every other setting stay.
struct Preset { const char *id, *name; };
extern const Preset kPresets[3];         // simple, author, mine
bool load_preset(const std::string &id, Config &out);   // "mine" = the set kept in buttons-mine.conf
void use_preset(Config &cur, const Config &set);        // the banks of `set` into `cur` (and its fonts, if it has them)
bool save_mine(const Config &cur);       // the banks of `cur` into buttons-mine.conf (kept when another set is chosen)
bool has_mine();

} // namespace bcfg
