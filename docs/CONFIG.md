# OpusFM – all configuration options

Everything OpusFM remembers lives in `~/.config/opusfm/` (`$XDG_CONFIG_HOME/opusfm` when that variable is set).
The files are plain text (the GLib "key file" format: `[section]`, then `key=value`). Almost everything here can be
changed in **Settings**; editing a file by hand is for what Settings does not offer, or for copying a setup to
another computer. Quit OpusFM before you edit a file by hand: it writes its files again when it quits.

An empty value or a missing key always means **the default**.

| File | What it holds |
|---|---|
| `buttons.conf` | the button bar and almost all options of Settings (`[ui]`, `[torrent]`, `[github]` …) |
| `paths.conf` | the path column beside the buttons (its folder buttons, colors of media and system folders) |
| `filetypes.conf` | file type rules: colors in the lists and what opens a file |
| `state.conf` | the window, the open tabs, column widths, the status bar items |
| `connections.conf` | only a note: the saved servers are kept encrypted in the system keyring |
| `debug.log`, `debug.1.log` | the log of this run and of the run before (for error reports) |
| `palette-original.conf` | your own colors, kept while a palette is used (My colors puts them back) |
| `notes/` | the notes (Notes, Ctrl+Alt+N): `<id>.note` each (title, dates, pinned, secret, text), its pictures in `<id>/`; the text of a secret note is in the keyring |
| `running` | a mark while OpusFM runs (found at the start = the last run did not quit normally) |

Colors are written as CSS colors: `#ff8800`, `rgb(255,136,0)`, `rgba(53,132,228,0.35)`.
Fonts are Pango descriptions: `Roboto Condensed 12px`, `JetBrains Mono Semi-Bold 14px`, `Noto Sans 11`.
Window sizes are `WIDTHxHEIGHT` in pixels, e.g. `1000x700`.

---

## buttons.conf

The first start writes the default bar and options into this file; from then on it is yours.
`$OPUSFM_BUTTONS` points OpusFM to another file.

### [layout] – the size of the button bar

| Key | Values | Meaning |
|---|---|---|
| `owned` | `true` | the file describes the whole bar (always so after the first start) |
| `rows` | number | rows of buttons in a bank (default 7) |
| `cols` | number | columns of buttons in a bank (default 9) |
| `banks` | number | how many banks (pages) of buttons (default 2) |
| `path_rows` | number | rows of the path column (0 = as many as `rows`); kept in paths.conf |

### [bB.S] – one button

`B` is the bank (0, 1, …), `S` the slot counted row by row from 0. `[b0.3]` = bank 0, row 0, the fourth button.
The path column is bank 1000 (in paths.conf). `[hB.R.C]` keeps a button that fell outside the grid when the bar was
made smaller (bank, row, column): making the bar bigger again brings it back.

| Key | Meaning |
|---|---|
| `label` | the text of the button |
| `fg`, `bg` | text color, background |
| `left` | what the left click does: an internal function (`copy`, `view` …), with an argument after a space, or `shell <command>` |
| `key` | the keyboard shortcut of the left click (GTK names: `F5`, `<Control>t`, `<Shift>F6`) |
| `right_label`, `right_fg`, `right_bg`, `right`, `right_key` | the same for the right click; the button shows this look while the right button is held |

The list of internal functions and the placeholders of commands (`{F}`, `{a}`, `{Rs{question}{default}}` …) are in
README.md, chapters "The button bar" and "Placeholders". The button editor (Settings → Buttons, or a middle click on a
button) writes all of this for you.

### [ui] – look and behavior

**Colors** (Settings → Look)

| Key | Default | Meaning |
|---|---|---|
| `selected` | blue, see the file | background of selected rows |
| `selected_text` | yellow | text of selected rows (over the file type colors) |
| `cursor` | blue, see the file | the cursor row |
| `active` | light blue | the frame of the active lister |
| `root_selected`, `root_active` | red | the same two while OpusFM runs as root |
| `status_bg`, `status_fg` | the theme's | the bottom bar: background and text |
| `caret` | the theme's | the text cursor of the editor, viewer and entries |
| `force_dark` | always dark | `0` = follow the system's light / dark choice |

**Fonts** (Settings → Look)

| Key | Meaning |
|---|---|
| `font_list` | the lists of files (also the Torrents, GitHub, Tox and Claude tabs) |
| `font_buttons` | the button bar |
| `font_tabs` | the tabs |
| `font_status` | the status lines and the bottom bar |
| `font_code` | the text viewer, editor and preview (default monospace) |
| `calc_font` | the calculator's display: `digital` = DSEG seven-segment digits (USE `dseg`), empty = the system's |
| `syntax_scheme` | colors of the code in the editor / viewer (a GtkSourceView scheme, e.g. `opusfm-one-dark`) |

**Listers** (Settings → Listers)

| Key | Values | Meaning |
|---|---|---|
| `columns_left`, `columns_right` | `name,size,mtime,mode,owner,group,ext,type,comment,git` | the columns of each lister |
| `column_order` | the same names | the order of the columns after Name in both listers |
| `col_owner`, `col_group`, `col_comment` | `1` | older switches of single columns (used when `columns_…` is empty) |
| `name_noext` | `1` | Name without the extension when the Extension column is shown |
| `fit_auto` | `1` (default) / `reset` / `0` | a folder that opens: fit the columns to it / back to the saved widths / keep them |
| `row_spacing` | empty (normal) / `compact` / `tight` | the space between rows |
| `icons_dirs`, `icons_files` | `0` = hidden | icons of folders / of files in the lists |
| `thumbs_rows` | `1` | small thumbnails of pictures in the rows |
| `grid_left`, `grid_right` | `1` | the lister shows a grid of thumbnails |
| `grid_size` | `small` / `medium` (default) / `large`, or px `64` … `320` | the size of those thumbnails (Ctrl + mouse wheel in the grid sets any size) |
| `start_left`, `start_right` | a folder, `~` = home | the start folder of each lister (empty = the last one) |
| `status_pos` | `top` / `bottom` (default) | the status line of each lister |
| `path_pos` | `top` / `bottom` (default) | the path line of each lister |
| `nav_left`, `nav_right` | `left` (default) / `right` / `around` / `hidden` | the ◀ ▶ arrows by the path of the left / right lister |
| `up_mode` | `rows` (default) / `strip` / `off` | the ".." button: in the rows, a strip beside them, or none |
| `up_width` | pixels (default 36) | the width of the ".." button |

**Tabs and window** (Settings → General and Tabs & Window)

| Key | Values | Meaning |
|---|---|---|
| `tab_height` | `compact` / `normal` / `large` | the height of the tabs |
| `tab_gap`, `tab_radius` | pixels | the gap between tabs, the rounding of their corners |
| `tab_expand` | `0` = fixed width | tabs share the whole width |
| `buttons_3d` | `1` | the small buttons of the tabs (✕ +) and by the path (◀ ▶ ▾) raised; default flat |
| `module_single` | `0` | a module (Tox, Torrents, GitHub, Apps, Claude) may be open in more tabs (default: one tab each) |
| `module_path` | `replace` | a folder opened over a module replaces it (default: the folder opens in a new tab) |
| `close_to_tray` | `1` | the window's close button hides OpusFM into the tray |
| `tray_cover` | `hidden` (default) / `always` / `never` | the album cover of the playing song as the tray icon |
| `show_keys` | `1` | a small sign shows each shortcut you use (to learn them) |
| `settings_desc` | `0` | Settings without the short descriptions under the options |
| `settings_tips` | `0` | Settings without the help on hover |
| `palette` | a palette name | the palette of the whole look (Settings → Look → Palette); empty = your own colors |
| `settings_tab` | `1` | Settings open in a tab of the lister (Buttons then in a window of its own) |
| `button_height` | −6 … +10 | pixels added to the height of the bar's buttons (0 = the theme's) |
| `chip_width` | 150 … 900 | the smallest width of a chip of a minimized window in px (250 when not set) |

**The path column** (beside the buttons; Settings → Tabs & Window)

| Key | Values | Meaning |
|---|---|---|
| `path_side` | `left` (default) / `right` | which side of the buttons |
| `path_width` | pixels (default 210) | its width |
| `path_icon_dev` | `1` | icons of the devices (USB, CD, disk, FTP …) |
| `path_icon_dir` | `1` | folder icons on the folder buttons |
| `path_arrows` | `0` | folder buttons without the ◀ ▶ parts |
| `path_names` | `1` | folder buttons show the folder's own name ("Documents"); a middle click on the column switches it |

**Viewers and windows** (Settings → Tabs & Window; the preview: Listers)

| Key | Values | Meaning |
|---|---|---|
| `size_editor`, `size_viewer`, `size_image`, `size_markdown` | `WxH` | the size of those windows |
| `text_wrap` | `1` | word wrap in the text viewer / editor |
| `preview_mode` | `lister` (default) / `window` | the preview (Alt+P) in place of the other lister, or in a window |
| `preview_size` | `WxH` | the size of the preview window |

**Player** (Settings → Player & YouTube)

| Key | Values | Meaning |
|---|---|---|
| `player_docked` | `1` | the audio player starts docked at the bottom of the window |
| `player_dock` | empty (very bottom) / `above` | the docked player (and the Tox call bar) below or above the buttons |
| `player_title` | characters (default 40) | the width of the song title in the docked player |
| `mpv_hwdec` | `auto-safe` (default) / `no` | hardware video decoding |

**YouTube** (Settings → Player & YouTube)

| Key | Values | Meaning |
|---|---|---|
| `yt_layout` | `top` (default) / `side` | the viewer: the player above the list or beside it |
| `yt_size_top`, `yt_size_side` | `WxH` | the window size for each layout |
| `yt_audio` | `opus` (default), `mp3`, `m4a` … | the audio format of downloads |

### [player_keys] – keys of the music player

Keys `stop`, `prev`, `next`, `pause`, `dock`, `list` (stop, previous, next, pause, dock / undock, the track list).
Values are GTK key names (`<Control>space`, `<Shift>Escape`); empty = the default, `-` = no key.
Settings → Player & YouTube shows the defaults.

### [media], [sysdirs] – colors of the automatic buttons (kept in paths.conf)

`fg`, `bg`: the buttons of mounted media (USB, CD, servers) and of the system folders (`/boot`, `/etc` …).

### [torrent] – the Torrents tab (Settings → Services)

| Key | Meaning |
|---|---|
| `url` | the address of Transmission's RPC (empty = `http://localhost:9091/transmission/rpc`) |
| `user` | the user name |
| `password` | only when there is no keyring (otherwise the keyring keeps it) |
| `open` | Enter on a torrent: `0` = show it in its folder, otherwise open its folder |
| `sort` | `name`, `added`, `progress`, `speed`, `size`, `status`, `priority`; `-` before it = the other way round |
| `columns` | the widths of the columns after Name (dragged in the tab) |
| `compact` | the progress: empty = a bar, `1` = a ring, `none` = nothing |

### [github] – the GitHub tab (Settings → Services)

| Key | Meaning |
|---|---|
| `user` | your GitHub user name |
| `token` | only when there is no keyring (otherwise the keyring keeps it) |
| `https` | `1` = clone with https:// (default: SSH with your key) |

### [claude] – the Claude tab (Settings → Services)

| Key | Meaning |
|---|---|
| `path` | the `claude` program (empty = found in PATH) |
| `email` | the e-mail filled in on the login page |
| `model` | empty = Claude's default; `opus`, `sonnet`, `haiku` … |
| `permissions` | empty = ask before changes, `acceptEdits` = edit without asking, `plan` = only plan |
| `effort` | empty = the default; `low`, `medium`, `high`, `xhigh`, `max` |
| `voice_model` | the whisper.cpp model for dictation (empty = found by itself) |
| `voice_language` | the language of dictation (empty = the system's) |

### [tox] – the Tox chat (Settings → Services)

| Key | Meaning |
|---|---|
| `call_bar` | `0` = no call bar by the player during a call |
| `received` | the folder for received files (empty = the profile's folder) |
| `per_contact` | `1` = a subfolder for each contact |

Your name, status and avatar are kept in the Tox profile itself (`~/.local/share/toxchat-gtk/`, or `$TOXCHAT_DIR`).

### [web] – web views (HTML viewer, YouTube)

| Key | Meaning |
|---|---|
| `adblock` | `0` = no blocking of ads (default: on) |
| `filters` | addresses of content blocker lists, one per line (empty = EasyList) |
| `force_dark` | `1` = every page dark (colors inverted, pictures kept) |

---

## paths.conf

The path column: its buttons (`[b1000.N]`, the same keys as a button above), `[layout] path_rows`, and
`[media]` / `[sysdirs]` colors. Delete the file and the default comes back, with your own folders (Documents,
Downloads … from `~/.config/user-dirs.dirs`).

---

## filetypes.conf

One section per rule, `[rule000]`, `[rule001]` …; the first rule that matches wins (Settings → File types sets the
order).

| Key | Meaning |
|---|---|
| `name` | the name of the rule |
| `match` | `directory`, `file`, `executable`, `symlink`, `hidden`, `extension`, `glob` (name mask), `mime` |
| `pattern` | for `extension`: `jpg png gif`; for `glob`: `*.tar.*`; for `mime`: `image/*` |
| `fg`, `bg` | the colors of the name in the lists |
| `open` | what Enter / double click does: `@view`, `@edit`, `@play` (mpv), `@image`, `@markdown`, `@html`, or a command with placeholders (`gimp {F}`); empty = the system's application |

`$OPUSFM_FILETYPES` points OpusFM to another file.

---

## state.conf

Written by OpusFM when it quits; you rarely need to touch it. `$OPUSFM_STATE` points to another file.

| Section / key | Meaning |
|---|---|
| `[general] remember` | `false` = do not keep the tabs and the window between runs |
| `[general] show_clock`, `show_disk`, `show_ram`, `show_cpu`, `show_kernel` | the items of the bottom bar |
| `[window] width`, `height`, `maximized` | the window |
| `[window] ratio` | the share of the left lister (0.5 = half) |
| `[window] active`, `bank` | the active lister (0 left, 1 right) and the shown bank of buttons |
| `[left]` / `[right]` `tabs` | the folders of the tabs, separated by `;` |
| `[left]` / `[right]` `hidden`, `current`, `columns` | hidden files per tab (`1;0;`), the active tab, the column widths |
| `[left]` / `[right]` `tab_columns` | the tabs' own columns (a right click on the column titles): `-;name,size,mtime;` (`-` = as in Settings) |

---

## Other places

| Where | What |
|---|---|
| system keyring | passwords of servers, the GitHub token, the Transmission password |
| `~/.config/mpv/mpv.conf` | read by the built-in player (except options about windows) |
| `~/.config/gtk-4.0/settings.ini` | GTK's own settings (fonts, icons, cursor); used for root too |
| `~/.local/share/toxchat-gtk/` | the Tox profile and chat history |

## Environment variables

| Variable | Meaning |
|---|---|
| `OPUSFM_BUTTONS`, `OPUSFM_FILETYPES`, `OPUSFM_STATE` | other paths of those files |
| `OPUSFM_DEBUG=0` | no debug.log |
| `OPUSFM_DOC` | the documentation file opened by Help (default README.md / README.cs.md by the system language) |
| `OPUSFM_AVFS`, `OPUSFM_AVFSD` | the AVFS folder (default `~/.avfs`) and the `avfsd` program (archives as folders) |
| `TOXCHAT_DIR` | another folder of the Tox profile |
| `TERMINAL` | the terminal for commands of buttons (otherwise found by itself) |
| `OPUSFM_SEED_DIR` | set by `opusfm-root`: the root instance copies your settings on its first start |
