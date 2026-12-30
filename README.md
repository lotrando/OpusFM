# OpusFM

![OpusFM](docs/screenshots/logo.webp)

[![Web](https://img.shields.io/badge/web-opusfm.works-3584e4)](https://opusfm.works/)
[![Version](https://img.shields.io/badge/version-0.8.281-2ea44f)](https://opusfm.works/)
[![License](https://img.shields.io/badge/license-GPL--2.0-blue)](LICENSE)
[![GTK 4](https://img.shields.io/badge/GTK-4-4a86cf?logo=gtk&logoColor=white)](https://gtk.org/)
[![C++17](https://img.shields.io/badge/C%2B%2B-17-00599c?logo=cplusplus&logoColor=white)](https://en.cppreference.com/w/cpp/17)
[![Linux](https://img.shields.io/badge/Linux-Wayland%20%7C%20X11-f0c419?logo=linux&logoColor=black)](#installation)
[![Gentoo](https://img.shields.io/badge/Gentoo-overlay%20lotrando-54487a?logo=gentoo&logoColor=white)](#gentoo)

**Web: [opusfm.works](https://opusfm.works/)**: pictures, videos and installation.

A modern dual-panel file manager for Linux, written in GTK 4 and C++17, inspired by **Amiga Directory Opus
4.12**. Two listers side by side, each with tabs, and a button bar you can
configure completely. Built in: text viewer and editor, picture viewer, video and music player (mpv),
Markdown viewer, preview window, archives as folders, servers (SFTP, FTP, SMB, WebDAV), batch rename,
Git and GitHub, Transmission torrents, Tox chat and an application launcher.

> *OpusFM is a symphony led by a conductor who plays no instrument, but perfectly leads a philharmonic of free programs that play theirs brilliantly.*

![OpusFM: two listers, the path column and the button bar](docs/screenshots/opusfm.webp)

*Česká dokumentace: [README.cs.md](README.cs.md).*

> The documentation matches version 0.8.x (`opusfm --version`). In the program it opens with the
> *Documentation* function (F1); the file is installed to `/usr/share/opusfm/README.md`.

> **New to OpusFM?** Read the **[User Guide](docs/MANUAL.md)**: how to use it, task by task, with a keyboard cheat
> sheet and every function for buttons (installed as `/usr/share/opusfm/MANUAL.md`).

## Contents

1. [Installation](#installation)
2. [Starting](#starting)
3. [Listers and keys](#listers-and-keys)
4. [File operations](#file-operations)
5. [Thumbnails and Git status](#thumbnails-and-git-status)
6. [Comparing folders and files](#comparing-folders-and-files)
7. [Archives (AVFS)](#archives-avfs)
8. [Music tags](#music-tags)
9. [Audio CD](#audio-cd)
10. [Servers: SFTP, FTP, SMB, WebDAV](#servers-sftp-ftp-smb-webdav)
11. [Share a folder over the web](#share-a-folder-over-the-web)
12. [Built-in tools](#built-in-tools)
13. [Undo](#undo)
14. [Terminal, command line, SSH](#terminal-command-line-ssh)
15. [Applications (Apps tab)](#applications-apps-tab)
16. [Torrents (Torrents tab)](#torrents-torrents-tab)
17. [Git and GitHub](#git-and-github)
18. [Claude (Claude tab)](#claude-claude-tab)
19. [Tox chat](#tox-chat)
20. [Batch rename](#batch-rename)
21. [The button bar](#the-button-bar)
22. [File types](#file-types)
23. [Disks and media](#disks-and-media)
24. [Running as root](#running-as-root)
25. [Configuration files and variables](#configuration-files-and-variables)
26. [Architecture](#architecture)
27. [Troubleshooting](#troubleshooting)
28. [Authors](#authors)
29. [License](#license)

## Installation

### From source

```
meson setup build && ninja -C build
sudo ninja -C build install
```

Needs **GTK ≥ 4.12** and meson. Every optional part is a meson feature (`auto` by default: built when its
libraries are found); switch one off with e.g. `-Dmpv=disabled`. Without them OpusFM works, only with less.

| Meson option | What it brings | Needs |
|---|---|---|
| `mpv` | built-in player | libmpv |
| `sourceview` | syntax highlighting in the viewer and editor | GtkSourceView 5 |
| `taglib` | Edit Tags: tags and covers of music files | TagLib 2 |
| `libsecret` | passwords and tokens in the system keyring | libsecret |
| `github` | GitHub tab (your repositories, search, clone) | libsoup 3, json-glib ≥ 1.6, git |
| `torrent` | Torrents tab (Transmission over RPC) | libsoup 3, json-glib ≥ 1.6 |
| `claude` | Claude tab (an assistant working in the folder) | json-glib ≥ 1.6; the `claude` program (Claude Code) |
| `ollama` | Ollama and Radiance tabs (a local AI model) | libsoup 3, json-glib ≥ 1.6; a running Ollama server or one with the OpenAI API |
| `vte` | terminals in a tab of the lister | VTE for GTK 4 (`vte-2.91-gtk4`) |
| `webkit` | HTML pages live in the preview and the HTML viewer | WebKitGTK 6 (`webkitgtk-6.0`) |
| `tox` | Tox chat with file transfer and calls | toxcore (with toxav), PipeWire, libsoup 3, qrencode |
| `share` | sharing a folder over the web | libsoup 3 (qrencode for the QR code) |

### Gentoo

An ebuild `app-misc/OpusFM` is in the overlay **lotrando** (on opusfm.works). Once, add the overlay; then OpusFM
updates with your other packages:

```sh
sudo curl -o /etc/portage/repos.conf/lotrando.conf https://opusfm.works/lotrando.conf
sudo emaint sync -r lotrando
sudo emerge --ask app-misc/OpusFM
```

USE flags, on by default: `avfs`, `fonts`, `gif`, `github`,
`keyring`, `lto` (a smaller program), `mpv`, `share`, `sourceview`, `svg`, `taglib`, `torrent`, `vte`, `webp`,
`yt-dlp`; off by default: `avif`, `cdda` (audio CD with cdparanoia), `cdr` (burning discs), `claude`, `dseg` (the
digital calculator font), `heif`, `jpegxl`, `ollama` (the Ollama tab), `tox`, `webkit`, `whisper` (dictation).

For SFTP, FTP and SMB you need `gnome-base/gvfs` with `USE=fuse` (and `sftp` / `samba`).

### Libraries and external programs

Settings → About shows their versions and which programs are missing.

| Library | For |
|---|---|
| GTK 4, GLib / GIO, Pango, Cairo, gdk-pixbuf | windows, lists, files, networks (GVfs), D-Bus (tray icon), pictures |
| libmpv (optional) | the built-in player |
| GtkSourceView 5 (optional) | syntax colors in the editor |
| libsecret (optional) | server passwords and tokens in the keyring |
| libsoup 3, json-glib (optional) | the GitHub and Torrents tabs |
| WebKitGTK 6 (optional) | HTML pages live in the preview and the HTML viewer |
| toxcore, PipeWire, qrencode (optional) | Tox chat, its calls and the QR code of your Tox ID |
| TagLib 2 (optional) | Edit Tags, tags of ripped CDs |
| VTE for GTK 4 (optional) | terminals in a tab |

| External program | For |
|---|---|
| `mpv` | a player outside OpusFM (without libmpv) |
| `yt-dlp` | YouTube (search, play, download) |
| `whisper-cli` (whisper.cpp), `curl` | dictation and Audio to Text / SRT; the model download (Settings → Services → Speech) |
| `avfsd` | archives as folders (AVFS) |
| `kitty` (or foot, alacritty, …) | terminal |
| `ssh`, `git` | SSH, SFTP; Git functions and cloning |
| `sudo` | OpusFM as root, mounting SMB over CIFS |
| `mount.cifs` | SMB through the kernel (CIFS) |
| `udisksctl` | mounting disks and USB sticks |
| `xdg-open` | the system's default applications |
| `qfile` (Gentoo `portage-utils`) | *Version*: which package a file belongs to |
| `7z`, `zip`, `rar`, `tar`, `xz`, `zstd`, `lha` | buttons that pack and unpack archives |
| `transmission-daemon` / `-qt` / `-gtk` | the Torrents tab |
| `ffmpeg` (`ffprobe`) | Audio CD, Convert Audio / Video, the bit rate in the player |
| `cdparanoia` | reading damaged audio CDs again |
| `xorriso` (libisoburn) | burning an image to a CD, DVD or Blu-ray |

## Starting

```
opusfm [left_folder] [right_folder]
opusfm --version
opusfm --edit FILE…   (-e FILE…)  # only the editor
opusfm --view FILE…   (-v FILE…)  # only the viewer (pictures, Markdown, video, text)
opusfm --askpass [question]      # graphical password window (sudo -A, SSH_ASKPASS)
```

A folder given on the command line wins over the saved tabs of that lister. OpusFM is offered by the system as a
program that opens folders, so it can be chosen as the default one.

**Only the editor:** `opusfm --edit FILE…` (short `opusfm -e FILE…`) opens the files in the editor of OpusFM (F4) without
the file manager; a file that is not there yet opens empty and Save creates it;
with your editor font and word wrap; files of root are saved through sudo with a password window. FUGIS's Portage
settings (fugis-portage) edit `/etc/portage` with it.

**Only the viewer:** `opusfm --view FILE…` (short `opusfm -v FILE…`) opens what OpusFM itself opens for the file,
without the file manager: pictures in the image viewer (with the other pictures of the folder), Markdown in the
Markdown viewer, video and music in the player, anything else in the text viewer. The system offers OpusFM as a
program for pictures, Markdown and text files ("OpusFM viewer"). To open them from other programs (Firefox, Tox …)
in OpusFM without being asked, tick **Settings → File types → Other programs open in OpusFM: Pictures, Markdown,
Text files** (only for you; unticked, what the system had before applies again).

**Welcome and what's new:** the first start opens a welcome window (a thank you, help, links); after every update
it shows what is new in that version, once (`welcome.conf` remembers the version and the language EN / CZ); the
older versions open under *Earlier versions*. Again any time: Settings → About → *Welcome and what's new…* or the
function `welcome`.

OpusFM is **dark** also on a light desktop (XFCE, KDE …): GTK's Adwaita theme in its dark variant. Settings →
General → Behavior → *Always dark* off: the desktop's own theme.

## Listers and keys

**Ctrl+?** (or Ctrl+F1, the function `shortcuts`) opens a window with every key of OpusFM: the listers, the
window and tabs, the music player (its keys as set), the tabs, the other windows and the shortcuts of your own
buttons. The tooltips of the buttons name their keys too. F1 opens this documentation. To learn the keys:
Settings → General → Behavior → *Show the keys pressed*: a small sign just above the buttons names each
shortcut used for a moment ("Ctrl+T  New tab"), the keys of the lister too (Backspace, Alt+←, Ctrl+H …), as in
screencasts.

**Command palette** (**Ctrl+Shift+P**, the function `palette`): a box in the middle of the active lister (the lister
under it gets darker) with every function of OpusFM, your own buttons, the folders of the path column, the mounted
disks (Enter opens one; one not mounted yet is mounted) and the saved servers of Connections (Enter connects; the list
is read from the keyring in the background, never with a password window). The list is under headings: *Recently
used*, *Mounted disks*, *Servers*, *Folders*, *Functions* (Settings → Listers → Lists → *Command palette: sorted into
groups*, `palette_groups=0` in `[ui]` = one list A–Z). Type and the
list narrows (the words in any order, also from the whole description, which is the tooltip of a line); ↑ ↓ (or Tab)
choose, **Enter** or a click runs it exactly as its button would, **Esc** or a click beside it closes it. Before each
line stands the button of your bar that has this function, as big as on the bar, in its label and colours (a button
with two functions has a line for each click); the keyboard shortcut stands on the right like a key. The functions used
last come first (`~/.config/opusfm/palette-recent`). The buttons can be switched off: Settings → Listers → Lists →
*Command palette: show the buttons* (`palette_chips=0` in `[ui]`).

**Modules in tabs** (Tox, Torrents, GitHub, Apps, Claude, Ollama, Radiance): each is in one tab only; opening it again shows its tab
in either lister (Claude, Ollama, Radiance: one tab for each folder). A folder opened over a module (a path button, a
disk …) opens in a new tab, the module stays. Both can be changed in Settings → General → Modules (*One tab per
module*, *Folders open beside a module*). What a module shows in the other lister (a torrent's files, a file received in Tox, a
cloned repository, the folder of a terminal) never replaces the folder shown there: the tab that shows that folder
already is chosen, else a new tab opens. Settings is always one tab only; a web page opens a new tab every time; *Terminal Here*
opens over the list of the same tab (see [Terminal](#terminal-command-line-ssh)), other terminals in a new tab.

| Key / action | What it does |
|---|---|
| Tab | switches the active lister |
| Enter, double click | enters a folder, or opens a file according to the [file types](#file-types) |
| Left arrow | one folder up |
| Right arrow | enters the folder (or archive) under the cursor |
| Backspace, Alt+Up | one folder up, the cursor on the folder you came from |
| the `..` row | one folder up (always the first row) |
| typing | jumps to the first name that starts with what you type (letters typed within 2 s make one name) |
| Insert, Space | marks the row under the cursor (Insert moves on; Space and marking with the right button also measure the folders, several side by side); after that the arrows, PgUp / PgDn, Home / End only move the cursor and the marks stay |
| Esc | clears the marks (also a left click or another folder ends marking with the keyboard) |
| Ctrl+H | shows / hides hidden files |
| Ctrl+L | the path field; Enter goes there (`~` works, server addresses too) |
| ▾ next to ◀ ▶ (at the end of the path field when they are hidden), or the key under Esc (left of 1) | the recent folders of this tab (newest first, up to 200; 10 seen, the rest scrolls): a click goes there, a click elsewhere closes it |
| ◀ ▶ by the path, Alt+Left / Alt+Right | back / forward through the folders of the tab; where the arrows stand (left of the path, right of it, around it, hidden) is set per lister in Settings → Listers → Lists → *History arrows* (`nav_left` / `nav_right` in `[ui]`) |
| click on a column header | sorting (folders stay on top) |
| right click on a column header | the columns of **this tab**: every column with a tick; *As in Settings* goes back to Settings → Listers → Columns. A tab keeps its own columns until it is closed, also after a restart; a later change in Settings leaves it as it is |
| opening a folder | Settings → Listers → Columns → *When another folder opens in a tab*: the columns fit its longest texts (like Fit Columns, the default), the default widths (like Columns: reset, `fit_auto=reset`), **my saved widths** (`fit_auto=saved`: the widths you set, saved by a right click on the column titles → *Save these widths for every folder*, or by dragging while this is chosen; every window opens with them; kept in `columns.conf`) or stay as they are (`fit_auto=0`). **Fit Columns** makes every column exactly as wide as its content (like a double click on a column edge), **Columns: reset** spreads the columns over the whole width. Widths dragged with the mouse stay in their folder (also after a restart) until another folder opens in that tab, and they become the widths of every tab opened later; so does the sorting chosen by a click on a column title (both kept after a restart). Fit never pushes columns out of sight: a long name is cut ("…") so that Type, Git … stay in the lister |
| Ctrl+T / Ctrl+W | new / close tab |
| Ctrl+PgDn / Ctrl+PgUp | next / previous tab |
| Ctrl+, | settings |
| Ctrl+Shift+P | the command palette: find any function by typing and run it |
| F1 | this documentation |

**Tabs:** every lister has its own; they all have the same width, `+` adds one, `×` closes (in the only tab of a
lister `×` closes a module and its folder comes back). Tabs are remembered and can be reordered by dragging.
**Ctrl + drag** of a tab to a lister makes a **copy** of it. The **middle mouse button** (the wheel) on a folder opens
it in a new tab. **No folder opens twice:** a place, a typed path or a new tab of a folder that is open already in
this lister switches to its tab.

**Copy of a whole lister:** *Copy Lister* (`lister_copy`, **Ctrl+Shift+D**) makes the other lister a copy of the
active one (tabs, folders, hidden files); *Copy Lister Back* (`lister_copy_back`) does the opposite.

**The parent strip:** the narrow strip next to the list works like the parent gadget of Directory Opus:
left click = one folder up, right click = back to the previous folder.

**Selection** is separate from the cursor. With the right mouse button: press and drag selects
rows (or unselects them, if the first one was selected); a plain right click toggles one row.
*Select all / none / invert* exist for the active and the other lister.

**Status line** of a lister: number of folders and files with their total size, the selection and its size,
free space of the disk, hidden items, and in a Git repository the branch (`⎇ main ↑2 ↓1`).

**Bottom bar:** date and time, free disk space, RAM, CPU load and the kernel. It also shows **commands
running** from buttons (`Running: zip`); both listers reload when they end. Its background and text color can
be set like a button's (Settings → Look → Colors → *Bottom bar background* / *Bottom bar text*).

## File operations

| Key | Action |
|---|---|
| F5 | copy the selection into the other lister |
| F6 | move the selection into the other lister |
| F2 | rename: the name is selected (not the extension); **Tab** selects the extension, then the whole name, then the name again (Shift+Tab back); **abc / ABC / Abc** change the letters of the selected part, **a_b** turns spaces into underscores, **_ ↔ -** swaps underscores and dashes, **Clean** removes diacritics (č → c) and odd characters and makes doubled spaces / underscores / dots one, **↺** brings the name back as it was; Settings → General → *Underscores in names* turns spaces into underscores by itself (new file, new directory, rename, copy / move as); **Alt+1 … Alt+7** press them in their order without the mouse (also in Move as / Copy as); `archive.tar.gz` counts `tar.gz` as its extension. **More files selected:** one after another ("Rename (2 of 3)"): Enter renames and goes on (unchanged = left as it is), a button (abc, Abc, Clean …) clicked stays highlighted and changes the following names too, a second click switches it off (also in Copy / Move as); Cancel ends. A renamed folder open in another lister or tab is followed there (its path and tab name) |
| Shift+F6 | [batch rename](#batch-rename) |
| F7 | new folder (functions `new_file` / `new_file_edit` make a new file) |
| F8, Shift+Delete | delete for good (always asks) |
| Delete | move to the trash (asks); `empty_trash` empties it |

Operations run in the background with a progress window and Cancel; several copies wait in a queue.
**Minimize** puts the window into a strip of the main window (where the docked player is): a small chip with the name,
a little bar and the percentage; several chips share the width equally (one: the left half, two: a half each), the
name gets as much room as it needs, the bar the rest; a click on one brings its window back. Their smallest width:
Settings → Tabs & Window → Button bar → *Minimized window: minimal width* (`chip_width=`). A question (overwrite?) brings the window back by itself; when the job ends its
chip goes away. The speed and the time left are smoothed and change twice a second.
On a conflict you are asked (Overwrite / Skip / Overwrite all / Overwrite all older / Skip all / Cancel; *older* replaces only targets
older than the copied file). Folders are copied
recursively, symlinks stay symlinks, attributes are kept. Afterwards the listers read their folders again and
the cursor stays where it was. A right click on an operation's button does the opposite direction.

## Thumbnails and Git status

**Thumbnails** (Settings → Listers → Thumbnails):
- *Thumbnails in the list*: a small thumbnail (as big as the icon) instead of the icon,
- **`view_grid`** (button *Grid / List*) switches the active lister to a **grid of thumbnails** and back
  (remembered per lister). Size: *Small / Medium / Large*, right in the lister: the picture button at the end of the
  path line (shown in the grid) or **Ctrl + mouse wheel** over the grid, smoothly in steps of 16 px from 64 to 320 px (also Settings → Listers →
  Thumbnails). Selection, cursor, Enter, F5 … work as in the list.

Thumbnails are made in the background and stored in the shared cache `~/.cache/thumbnails` (used by Nautilus,
Dolphin, Thunar …), so they are instant the next time. Phone photos are turned by their EXIF data. Inside
archives they work too.

**Git column** (*Git status*, separately for the left and the right lister): **M** modified, **A** added,
**D** deleted, **R** renamed, **U** conflict, **?** untracked, **!** ignored (in color). A folder shows the most
important letter of its contents. It refreshes shortly after a change; outside a repository it is empty.

## Comparing folders and files

**`compare`** compares the folders of both listers **including subfolders** (in the background) by name,
time and size, not content. Then it selects in both listers what is **only on that side or newer**; Copy (F5)
then evens them out. The same time with a different size: selected on both sides.

**`diff`** shows the **differences of two text files** (`diff -u`): added lines green, removed red, hunks blue,
a summary on top. Which files: two selected in the active lister, one here and one selected in the other
lister, or a file of the same name in the other lister's folder.

**`checksum`**: MD5, SHA-1, SHA-256 and SHA-512 of the selected files, with a field to compare a given sum.

**`write_image`** writes a disk image (.iso, .img …) to a **USB stick or memory card**, or burns it to a
**CD, DVD or Blu-ray** (an internal or a USB disc writer): put the cursor on the image, press the button, choose the
stick or the writer in the window and confirm. Only USB / removable disks and disc writers are offered, never a
disk of the running system; a stick too small for the image is greyed out. A stick is unmounted and written with
`dd`, a disc is burned with `xorriso` (a rewritable one is erased first, the disc is ejected at the end; USE `cdr`,
dev-libs/libisoburn), both as root (the OpusFM password window asks), with a progress bar and Stop.

## Archives (AVFS)

Enter on an archive (tar, tar.gz, tar.bz2, tar.xz, zip, rar, 7z, deb, rpm …) opens it as a folder. The path
reads `/path/file.tar.gz#/folder` and the path field gets an orange frame; `..` from the archive's root returns to
the real folder. **Copying out works; writing in (move, delete, rename, new folder) is blocked.**

OpusFM mounts the FUSE daemon `avfsd` on `~/.avfs` itself when it is in `PATH` (otherwise run `mountavfs`).
`OPUSFM_AVFS` changes the mount point, `OPUSFM_AVFSD` the program; unmount with `fusermount -u ~/.avfs`.

## Music tags

**Edit Tags** (the function `tags`, a button of the second bank): the tags of the selected music files, or of the music in
the selected folders: MP3, FLAC, M4A, OGG, Opus, WAV … Title, artist, album, year, genre, track, disc, comment and the cover.
All files are selected at first: a year, genre or artist typed on the left goes into all of them; click a file (Ctrl, Shift =
more) to change only that one. *From File Names* fills the track and title from names like `01 - Title.mp3`, *Number Tracks*
numbers them. Changes are bold until **Save**; the sound itself is never touched. Needs TagLib 2 (USE `taglib`).

## Audio CD

An audio CD is the button **CD Audio** of the path column. Its tracks get the names of the songs from
[MusicBrainz](https://musicbrainz.org) (like CDDB; only the lengths of the tracks are sent; needs `curl`).
**F5 (Copy)** turns the selected tracks straight into the folder of the other lister: FLAC, MP3 (128 - 320 kbit/s or
variable), Opus, M4A, OGG or WAV, with the song, artist and album written into the files, into a new folder
*Artist - Album* with the front cover as `cover.jpg` and, when somebody scanned it, the booklet in the folder `Booklet` (needs `ffmpeg`, the cover `curl`). The button Convert Audio opens the same window. With `cdparanoia` installed, damaged places are read again and `rip.log` says how each track was read. Dragging copies plain WAV files.

## Servers: SFTP, FTP, SMB, WebDAV

Servers go through GVfs, as in GNOME's file managers, mounted as folders over GVfs FUSE, so copying,
deleting, the viewer, the editor and the player work as on a local disk.

**In the path field** (Ctrl+L) type an address and press Enter:

```
sftp://user@server/folder
sftp://user@server:2222/folder      (another port)
ssh://user@server/                  (same as sftp)
ftp://server/
smb://server/share
dav://server/path   davs://server/path
```

A GTK window asks for the password (SFTP also uses your SSH key and agent). The server then shows in the
column of media (a right click on its button disconnects it; every tab on that server closes, the only tab of a
lister goes home).

**Connections** (`connect`, Ctrl+Shift+K) is a list of saved servers: name, **group**, protocol, host, port,
user, start folder and **password**.
- **Passwords** go only into the system keyring (libsecret; needs a running keyring service such as
  gnome-keyring or KeePassXC), never into a file.
- A server is never saved over another one of the same name, and a list kept in the keyring is never written back
  as plain text; when the keyring does not take something, the window says so.
- **The list of servers** is in the keyring too, encrypted (“OpusFM: saved servers”); `connections.conf` only
  says so. Without libsecret the file stays readable only by you (0600).
- **SSH keys:** *Import ssh config* turns `~/.ssh/config` into SFTP entries; `ssh` takes the key, port, user
  and ProxyJump from the config.

## Share a folder over the web

A small file server in OpusFM: share a folder over the network – to a phone, to another computer or into a virtual
machine – in one click, without installing anything.

The function **share_web** (Network and services) shares the folder of the lister over HTTP from OpusFM itself, no
web server needed: a page with icons by type, thumbnails of pictures, sizes and dates, **sorting by a click on a column
title** (name, size, modified, type; again = the other way), a filter field, a download icon at every file and a
light / dark / like-the-system switch. **Pictures, films and music open in a window over the page** (no new
page): ← → or a swipe go to the next one of the same kind, Esc / ✕ / a click beside it closes it, the phone's Back
too; music plays on as a playlist of the folder; films can be wound (the server sends parts of a file). **A whole
folder as one ZIP**: *ZIP* in the head (the folder shown) or the icon at every folder; packed while it is sent
(nothing stored, ZIP64 for big files), the browser shows how much is left. The icons (Tabler) take the colours of your file types, the highlights the
accent of OpusFM, and an open page follows them when you switch the palette. A window shows the folder and how much is
shared, the addresses one per line with a copy key (this computer, a virtual machine as `http://10.0.2.2:port`, the
local network), a **QR code** for a phone, *Stop automatically* (never, 15 minutes, 1 hour, 4 hours) and how long it
runs; *Stop sharing* on the left, *Minimize* and *Open in the browser* on the right. **Several folders at once**, each
on its own port (a taken port: the next free one); the button again in a shared folder brings its window back.
Minimised, every sharing is a chip like a copy's, under the buttons (above the bottom bar): the path of the folder,
the address, how long it runs, the time left.
Read only, only that folder and what is under it; hidden files and links out of it are left out. By default only this
computer (and its virtual machines) can open it; *Also for the local network* lets other computers and phones in.
Closing the window stops that sharing. Parameter of the button: the first port and `lan`, e.g. `8000 lan` (empty =
8000, this computer only). Meson option / USE flag `share` (libsoup).

## Built-in tools

### Text viewer and editor

*View* (read only, F3) and *Edit* (F4) open files in **tabs**: one window of the viewer and one of the editor, a
tab for each file (a file already open: its tab comes to the front). The tab shows the name (● = unsaved changes)
and ✕, the full path on hover; a middle click closes it, tabs can be dragged. Ctrl+Tab / Ctrl+Shift+Tab (or
Ctrl+PgUp / PgDn) switch them, Esc / Ctrl+W / Close close the tab (the last one: the window). Closing the window
with unsaved files asks once for all of them. With GtkSourceView 5 the syntax is
highlighted (language from the extension, the content type and the `#!` line), with the One Dark theme or
your terminal's colors (Settings → Look). The code font (`font_code`) is used everywhere code is shown.
Word wrap is a toggle button and is remembered. Saving updates the lister that shows the file. **Find**
(Ctrl+F, F3 / Shift+F3) colors every match soft yellow and the current one orange. The color of the text
cursor: Settings → Look → Colors → *Text cursor*. A file you may not write (e.g. in `/etc`) opens and is saved through
sudo: the OpusFM password window asks once, the title shows **(root)**.

### Picture viewer

*View picture* (`@image`): zoom, drag, rotate, full screen, previous / next picture of the folder. Delete moves
the picture to the trash (asks). A picture opens at its real size (1:1); a bigger one is shrunk to fit the
window. Zoom with the + / − buttons, the keys or the mouse wheel; in Settings → Player & YouTube → *Image viewer* the wheel can
go to the previous / next picture instead (Ctrl + wheel zooms then). A big picture is moved by dragging it.

### Player (mpv)

*Play* (`@play`) uses **libmpv** inside OpusFM with your `~/.config/mpv` (`mpv.conf`, `input.conf`, scripts).
- The controls hide themselves after a moment without the mouse, in full screen too.
- The files of the folder form the playlist. **Esc** closes (leaves full screen first).
- The **volume** is remembered, music and video each its own: a new player starts as loud as the last one was left
  (over `volume=` of `mpv.conf`; kept in `~/.config/opusfm/player.conf`).
- While a video or music plays (not paused), the desktop does not lock, switch the monitors off or sleep (OpusFM asks
  for it over `org.freedesktop.ScreenSaver`, which hypridle, KDE, Xfce and GNOME obey).
- **Audio** opens in a small window with the cover (`cover`, `folder` or `front` .jpg / .png / .webp in the folder).
- Beside the title and in the preview (F9): the format and bit rate, e.g. *MP3 320 kbit/s*, *MP3 variable ~245 kbit/s*,
  *FLAC lossless 16 bit / 44.1 kHz* (needs `ffprobe` of ffmpeg).
- **Dock / Undock:** the audio player folds into a strip at the bottom of the main window (cover, title,
  controls, playlist) and the music plays on. Multimedia keys and MPRIS work. Where it docks, together with the
  bar of a Tox call (always both in one place): Settings → Player & YouTube → *Docked player and Tox call*: at the very
  bottom (one strip with the bottom bar) or above the buttons. **Ctrl+Esc** in the main window
  stops and closes the music player (also the function `player_stop` on a button).
- **The player from the keyboard** (while music plays, in the main window and in the player's window). The keys
  can be changed in **Settings → Player & YouTube → Keys** (click into a field and press the key; Backspace = the default,
  Delete = off). Without music the keys do what they did before (Ctrl+P: the Preview window). The multimedia
  keys of the keyboard go through the system (MPRIS) and work always; in text fields (the path, search) the keys
  stay the text's.
- The player in its own window: the **right button** on the cover shows what is known about the song, the list button the
  tracks, both over the cover. Its colors (and those of the video window) come from the system, or from OpusFM (Settings → Player & YouTube → *Player window colors*).

  | Key (default) | Does |
  |---|---|
  | Ctrl+Esc | stops and closes the music player |
  | Ctrl+← / Ctrl+→ | previous / next track |
  | Ctrl+Space | pause / play |
  | Ctrl+U | docks the player into the bottom bar / back into its own window (U = undock) |
  | Ctrl+P | opens / hides the track list, the playlist (arrows and Enter pick a track, Esc closes it too) |
- **Audiobooks with subtitles:** when an `.srt` lies beside the music file (same name), the player shows the sentence
  being read: at the bottom of the cover, or without a cover in the middle of an empty area with the two before it
  dimmer above it. **V** hides / shows them.
- In videos: **Audio track** and **Subtitles** lists. Decoding on the GPU where possible (`hwdec=auto-safe`).

### Markdown viewer

`.md` files open formatted (*Markdown viewer*, `@markdown`): headings, bold, italics, strike-through, code
(in the code font), lists and check lists, quotes, rules, links and tables. Links to headings scroll, links to
files open next to the shown file, web links in the browser.

### HTML page viewer

With WebKitGTK (`webkit`), HTML pages are shown live, with their CSS, JavaScript and pictures: in the preview
(it follows the cursor) and in a window of their own (*HTML page viewer*, `@html` in a file type). Links to
other local files are followed in place, web links open in your browser. The page **reloads by itself** when you save it, or a file in its
folder or the folders right under it (CSS, scripts, pictures). Esc closes the window, F5 reloads
the page, Ctrl + / Ctrl − / Ctrl 0 zoom. Double-click on an `.html` still opens your browser, unless
its file type says `@html`.

**WebKit keeps itself alive:** a page whose web process crashed is loaded again by itself (after three crashes in
a minute a page with the reason and Reload is shown). After a suspend and once a minute OpusFM checks that every
web view answers; one that hangs is ended and its page loaded again. When WebKit broke down and no web window is
left, the next one starts a fresh WebKit session (logins stay). All of it is written into `debug.log`.

**Web pages in a tab:** the function *Web page in a new tab* (`web`) opens a small browser as a tab of the
lister, with an address line, Back, Forward and Reload. Its argument is the address to open (e.g.
`https://klikadesigns.cz`); empty, you type it in the tab. Words without a dot search with DuckDuckGo.
Ctrl+L = the address line, Ctrl+R = reload, Alt+Left / Alt+Right = back / forward, Ctrl + / − / 0 = zoom.
Cookies (logins) stay after a restart, separate from your browser (`~/.local/share/opusfm/web`); the function
*Clear web data* (`web_clear`) deletes them with the cache. **Ads and trackers are blocked** with WebKit content
blocker lists, like in GNOME Web (EasyList by default, downloaded once a day; Settings → Services → Web pages,
where you can turn it off or add other lists in the JSON format of WebKit / Safari). Pages follow the dark mode
of the system (`color-scheme` 'prefer-dark' or a dark theme); *Force dark pages* in the same place makes every
page dark (colors inverted, pictures kept).

### Preview window

*Preview window* (Alt+P, or Ctrl+P while no music plays) follows the cursor of the active lister: a picture, the beginning of a text, the
contents of a folder or information about the file. Pictures (WebP too) are shown 1:1, only bigger ones are shrunk to fit, never stretched. It opens as a **tab of the other lister** (or in a window:
Settings → Listers → Lists → *Preview*); the key again, or closing the tab, ends it.

### Others

**Find files** (Ctrl+F; the results can be shown, viewed, edited, copied, moved or trashed), **Permissions and owner** (Alt+Enter), **Version** (package / `$VER:` / library /
`--version`), **Comment** (a file note like on the Amiga, stored as an extended attribute), **Directory sizes**,
**YouTube viewer** (search, play, download audio / video with `yt-dlp`, no account needed). The black place of the
player is there from the start; beside the list, the search column is as wide as its buttons and the video gets the rest; above the list, the video
is exactly as high as its width needs (16:9, no black bars) and the search and the list get the rest.

**Calculator** (the function `calculator`): the normal keys and, with *Scientific*, sin / cos / tan and their
inverses, ln, log, √, powers, n!, π, e, brackets, degrees or radians (*DEG | RAD* in its head, lit like *Scientific*).
The display is like a pocket calculator: the number you type or the result big, the expression small above it
(`2 + 3 +` shows 5).
Enter or `=` takes the result; a number typed after it starts anew, an operator goes on with it. Esc clears (and closes
when empty), *Copy* (in the head, and a small square key in front of the docked display) puts the result into the clipboard and lights in the palette's accent. The digits of the display are in a light shade of the
palette's colour, the keys in the font of the buttons (Settings → Look → Fonts and code colors → *Buttons*). The keyboard
works as well as the keys (`,` and `.` both are the decimal point; `2π`, `3(4+1)`, `200*15%` work too). The
display can use a **digital font** like a real calculator: Settings → Look → *Calculator display* → Digital (the
font DSEG, `media-fonts/dseg` from GURU; the USE flag `dseg` installs it). The digital display lights like an LCD,
with the segments that are off showing faintly behind the digits, in one of four colors: Settings → Look → *Digital
display color* (green, yellow, red, blue). **Minimize** in its head docks the calculator like the player: across the
strip above the buttons, lined up with them (the display over the path column, two keys over each button below), and
you count on there; the **↑** arrow undocks it, **✕** closes it. The calculator opens the way it was last (docked or a
window).

### Notes

**Notes** (function `notes`, Ctrl+Alt+N) is your notebook, in a window like the error report. On the left the notes
with a search (title and text), sorting (last changed, created, title) and the pinned ones at the top; on the right
the note: a title (empty = its first line), the text (write it, or click the microphone in its corner and say it),
the dates. Everything is **saved by itself** a moment after you stop typing. Tools: **Pin**, **Secret** (the
text goes encrypted into the system keyring, the file keeps only the title and the dates), **Date** (Ctrl+D),
**OpusFM** (a picture of the OpusFM window into the note), **Picture…** (from a file); pictures stand under the text,
a click opens them, ✕ removes them. Copy, save as a text file, delete. Ctrl+N a new note, Ctrl+F search, Esc closes.
A new note left empty is not kept. The notes are in `~/.config/opusfm/notes/`.

### Magnet links

The **+** of the Torrents tab adds a magnet link (one in the clipboard is already in the field). A magnet clicked
in a web page of OpusFM goes to Transmission too. *Open magnet links*
(Settings → Services → Torrents) makes OpusFM the program of the system for magnet links and .torrent files: one
clicked in Firefox, Tox … is added to Transmission (only the window with its files, see *Torrents*, opens), and a
desktop notification says what happened ("Torrent added: name"). In Firefox: Settings → Applications → *BitTorrent seed file* → *Use system default* (or
OpusFM), else Firefox only downloads the .torrent file.

## Undo

**Ctrl+Z** (or the function *Undo*, `undo`) takes back the last file operation; OpusFM remembers the last 3 while
it runs. It asks first. Copy: the new copies go to the trash; move and rename: back to where and what they were;
trash: the items come back from the trash; a new folder or file: removed while it is still empty. Only what came
new can be taken back (an overwritten file is gone), nothing is ever overwritten by Undo, and a permanent delete
(Shift+Delete) cannot be undone: Undo says so.

## Terminal, command line, SSH

**Run Script** (`script` without a parameter) runs the selected file, **Run as root** (`script_sudo`) runs it with
sudo; both ask for its parameters first (the last 8 are remembered per script: ↑ ↓ or ▾). The script runs in your
terminal, started like *Terminal Here* (`$TERMINAL`, konsole, kitty, foot …; kitty / alacritty with the class
`opusfm-terminal`, foot with the app-id `opusfm-terminal`, for the window rules of your compositor), which stays
open at the end so that the output can be read.

| Function | Key | What it does |
|---|---|---|
| Terminal in the current folder | Ctrl+Shift+T | a terminal in the active lister's folder (your `$SHELL`) |
| Command line | Ctrl+Shift+C | asks for a command, runs it in your shell in the current folder |
| SSH session | | the SSH window, then `ssh …` in a terminal window |

**SSH window** (`ssh`): the account, the address and the port (22 unless changed; ↺ 22 goes back) in fields of
their own; switches for graphical programs (`-X`), compression (`-C`), details (`-v`) and a key file (`-i`), a field
for other options. The command they make is shown above them (the copy button beside it copies it). **Keep running after disconnect**
starts the session in **tmux** (else **screen**) on the server under a name: what runs there goes on when the window
is closed or the line drops, and connecting with the same name comes back to it. **Sessions…** lists the kept
sessions running on the server (tmux and screen) with *Connect* and *End* (it asks without a password: it needs a
login with a key). The last connections are remembered (▾ next to the address).

**Terminals in a tab** (Settings → Services → Terminal, needs `vte`): terminals open in a tab of the lister, with a bar
on top: copy, paste, find, smaller / bigger text, clear, a new terminal, and the folder: the
tab shows the files again, in the folder the terminal is in (while a program runs there, in a new tab). **F5** writes
the full paths of the selected files on the command line. **Terminal Here** (Ctrl+Shift+T) opens the terminal in the
same tab over its list, like Ctrl+O of Midnight Commander: when the shell ends (`exit`, Ctrl+D) the list comes back,
in the folder the shell was in last. The right button opens a menu, Ctrl+click opens a link, dropped files write their names. All keys belong to
the program in the terminal (Tab, Esc, F-keys; F5 while a program runs) except Ctrl+Shift+C / V / A / F / K / T / L / W, Ctrl+Page Up / Down (tabs), Ctrl+Tab (the
other lister) and Ctrl + wheel. Quitting OpusFM ends what runs there.

The strip under the bar shows what runs in the terminal and how long (for `emerge` also which package, and where it is).

It is not kitty but **VTE**, the terminal inside GNOME Terminal: kitty cannot be put into another program's window.
The colors and the font are read from `~/.config/kitty/kitty.conf`, so it looks almost the same and follows its
changes (without kitty it has its own).

| | Tab in OpusFM | Kitty (its own window) |
|---|---|---|
| Good for | small things, starting something in a folder | long jobs (compiling …) |
| After OpusFM quits | what runs there ends | runs on |
| Files of the lister | F5 writes their full paths | no |
| Pictures in the terminal | no | yes |
| Big outputs | slower | faster |

With the option off the terminal is external: `$TERMINAL`, `x-terminal-emulator`, konsole, gnome-terminal, xfce4-terminal, kitty,
alacritty, foot, wezterm, lxterminal or xterm. kitty, alacritty and foot get the window class
**`opusfm-terminal`**, so a tiling window manager can float them. Hyprland:

```
windowrule = float on, match:class ^(opusfm-terminal)$
windowrule = size 1000 600, match:class ^(opusfm-terminal)$
windowrule = center on, match:class ^(opusfm-terminal)$
```

## Applications (Apps tab)

**`apps`** opens a tab with the **installed applications** (from the same `.desktop` files as your menu):
the categories in a bar on top, over the whole width and looking like the lister's column titles (All, Accessories,
Development …; a click shows one), the applications under it. Typing jumps, **Enter** starts one. The **status line**
(as in the lister) shows the selected application and its program; the whole command and its `.desktop` file are in
its tooltip. **Ctrl + wheel** makes the
icons bigger or smaller (the size is kept; `apps_icon=` in `[ui]`).

**F5 into the Apps tab** opens the files selected in the other lister **in the application under the cursor**:
select photos, put the cursor on GIMP, F5, and they open in GIMP.

A **right click** on an application → **Hide**: it is not shown any more (nothing is uninstalled; saved in
`~/.config/opusfm/apps-hidden`). **Hidden (n)** in the head shows the hidden ones dimmed; a right click → **Show again**.

## Torrents (Torrents tab)

**`torrents`** opens a tab with the torrents of **Transmission**: `transmission-daemon`, or transmission-qt /
-gtk with remote access on (*Preferences → Remote → Allow remote access*). OpusFM does not download anything
itself; it shows and controls what Transmission does (its RPC over HTTP).

- The list refreshes every 2 s: name, progress, size, speed ↓ ↑, time left and state. **Columns** like the
  lister's: Name (the ring before it, like the icon of a file), Speed (↓ ↑ and the time left), Added (date), Progress (%), Size, Ratio, Priority and Status;
  every value stands under its title. The columns after Name can be **dragged wider / narrower** at the edge of
  their title, and **Fit Columns** fits them to the longest text (*Columns: reset* = the default widths); the
  widths are remembered. In the head: **Find a torrent** (a text in the names), a list of the **trackers** (the
  site a torrent came from; *All trackers* shows all) and the **snail** (slow mode): the alternative (slow) speed limits of
  all of Transmission on / off; while it is on the button is orange and the status line says "🐌 slowed: ↓ … ↑ …";
  a right click on it sets its speeds. One torrent's own limit: right click → **Speed limit…** (0 = no limit; the
  status line of the selected torrent shows it). A click on a title sorts by it, another click the other way round (the
  arrow shows which); it is remembered. A **status line** like the lister's (in the same
  place): how many torrents, their size, how many download / seed / are paused and the speeds ↓ ↑; one selected
  torrent shows its details, several their number, size and speeds; a click into the empty space under the
  torrents, Esc or leaving the tab selects none again (the totals of all). The tab lines up with the lister opposite
  (path line, header, rows, status line).
  **Progress** (Settings → Services → Torrents): a bar under the name (two lines), a small ring before the name
  whose line goes round with the progress, or nothing; the last two give one line per torrent, as high as a lister row
  (Row spacing). The ring, the bar and the texts of the row are **green** when complete, **orange** while downloading and
  **red** on an error.
- **Choose what to download:** a torrent being added shows its files and folders with check boxes (Space or a click;
  a folder switches all its files; *All* / *None*); the folders are closed at first, a click on the arrow or the name
  (or → / ←) opens and closes them; **Download** starts only the checked ones, **Cancel** takes the
  torrent away again. A magnet link first looks for its list of files (*Download all* does not wait for it). A torrent
  with one file starts at once. Later: right click → **Choose files…**
- **Right click** on a torrent: a menu with Resume, Pause, **Choose files…**, **Verify local data** (Transmission reads the files
  again and compares them with the torrent; damaged or missing parts download again, the row shows
  "Checking … %"), **Priority: High / Normal / Low** (the higher ones get more of the line), **Seed ratio…**
  (when the selected torrents stop seeding: like Transmission's own setting, at a ratio you type, or never),
  Open folder and Remove. The **Ratio** column (after Size) shows sent / downloaded; with one torrent selected the
  status line says its ratio and when it stops.
- **Space** pauses / resumes, **Delete / F8** removes (with or without the data), **Enter** opens the torrent's
  folder in the other lister. **+** adds a magnet link.
- **F5 into the Torrents tab** adds the `.torrent` files selected in the other lister (also to a daemon on
  another computer: the file is sent over the network).

Address, user and password: **Settings → Services** (default `http://localhost:9091`; the password goes to the
keyring). When OpusFM cannot connect, the tab says why (address, 401 = wrong password, 403 = `rpc-whitelist`).

## Git and GitHub

The **Git column** shows the state of the files and the **status line** the branch with ↑ (commits ahead) and
↓ (behind). Functions for buttons, working on the repository of the active lister:

| Function | What it does |
|---|---|
| `git_pull` | `git pull --ff-only` |
| `git_push` | `git push` (all commits not on the server yet) |
| `git_commit` | asks for a message and commits the **selected files**, or the **file under the cursor**; with the cursor on `..` (nothing selected) it commits **the whole folder**: all changes, new and deleted files too |
| `git_log` | the history (graph, branches, authors) in a window |
| `git_status` | the status of the repository (branch, changed, staged and untracked files of the whole repository, whatever is selected) in a window; the Git column is read again |
| `git_diff` | changes of the selected files (or of the folder) against the last commit, in color |
| `git_publish` | puts the folder on GitHub: `git init`, everything added, first commit, a new repository with the folder's name (private / public asked), `origin`, push |

A passphrase of your SSH key is asked in a window (`opusfm-askpass`) when ssh-agent does not hold the key;
a server seen for the first time is accepted (`StrictHostKeyChecking=accept-new`).

**GitHub tab** (`github`): laid out like a lister. One line per repository (**name – description**) with columns
Language, Stars, Updated and Visibility; click a column title to sort (again = the other way round), drag its edge
to make it wider or narrower (the widths are kept). A small GitHub mark stands in front of each repository; the
**lines button** in the head (its tooltip: *Descriptions after the names*) hides the descriptions (the names only) or shows them again. The head is as
high as the path line, the status line shows the counts or the selected repository; both stand where the lister has
them (Settings).
Typing filters; **Enter clones the repository into the other lister's folder** (SSH with your key, or HTTPS) with
a progress bar and Cancel, and opens it; already cloned = just opened. **Mine / All of GitHub** searches the whole
GitHub (`file manager language:c++ stars:>100`). **+** creates a new repository (name, description, private / public; with a README) and clones it; **F2** changes
the description of a repository;
**F8 / Delete** deletes a repository on GitHub after you type its full name (`user/name`), as on the website.

User and token: **Settings → Services**. Without a token you see public repositories; a token (github.com →
Settings → Developer settings → Personal access tokens) shows the private ones and allows creating and deleting
(classic: scopes `repo`, `delete_repo`; fine-grained: *Administration: Read and write*). The token goes to the
keyring. When GitHub refuses your SSH key, the clone is repeated over HTTPS with the token (not written to
`.git/config`).

## Claude (Claude tab)

**`claude`** opens a tab with **Claude** (Claude Code) in the active lister, working in the folder of the **other**
lister (like F5: the folder stays in view there, with its Git letters and the changed files; when the other lister
shows a module, the folder of this one). You write,
Claude answers as it writes (formatted Markdown), like on claude.ai: your message in a grey bubble on the right (files
from OpusFM as small pictures or 📎 names), the answer as plain text beside Claude's orange mark; what it does (reads
a file, runs a command) is folded into one line, e.g. *Read 2 files, ran 1 command*, with the output to expand. Before it changes anything it asks in the tab: **Allow**, **Always … in this tab** or
**Do not allow**. **Copy (F5)** of files in the other lister adds them to the next message. Code in an answer is
shown in a rounded frame with the colors of the editor (Settings → Look → Fonts and code colors → *Syntax colors*), coloured already while Claude
writes it; two buttons on each block **copy** it or **save** it as a file in the folder of the tab (the name asked,
the extension of its language filled in). Enter sends,
Shift+Enter starts a new line, Esc (or the pause button) stops it. You can write while Claude works too: **Enter** puts
the message into the queue (sent when Claude is done; a click on its line above the field takes it back), **Ctrl+Enter**
sends it at once: Claude reads it after the step it is at, or after the answer it is just writing. Esc returns what was
not read yet into the field. The status line shows how much of Claude's memory the conversation takes, like VS Code
(`Context 68k / 1000k (7 %)`, in thousands of tokens). The head of the tab (as high as the path line
of the lister, like the Tox and Torrents tabs) holds the clock that lists the earlier conversations, the model of the tab (a chip like `Opus 5.5 · High`: the list of the models with what each is good for, and the
**effort**, how much Claude thinks: default / low / medium / high / extra high / max) and the permissions (ask before changes /
edit files freely / only plan); what you choose there is kept in the settings (Settings → Services → Claude: Model,
Effort, Permissions) for new tabs. Under the conversation is only the field to write in (one line, growing with
the text, like the Tox chat's) with the emoji and the microphone inside it and Send beside it. The head of
the tab shows the limits of the subscription as two small bars, 5 h and week: the fill is what is used, the line
across it how much of the time is over (the percentages and the times of the resets in its tooltip; a limit from 85 %
is orange), read when the tab opens and after every answer. The clock turns the tab into a list of the earlier conversations in the folder,
like a folder in the lister (their names, as Claude Code keeps them in `~/.claude/projects/`, the conversations of the
terminal and of VS Code too; columns Conversation, Messages, Changed, sorted by a click on a title): **Enter** opens one
with its messages and the next message goes on with it (one that is open in another tab is not opened
twice). Claude runs in one OpusFM only: a second running OpusFM says so in its Claude tab. **Delete** puts it into the trash (asks first), **Esc** or the
clock again goes back to the chat.

**Settings → Services → Claude**: the e-mail of the account (Log in opens the login page with it filled in), Log out,
Check (who is logged in, until when), **Usage** (how much of the 5-hour and the weekly limit of the subscription is
used and when they start again; it asks Haiku one word), the default model and the permissions (ask before every change / edit files
without asking / only plan). The program `claude` is found in PATH, `~/.local/bin`, `~/.claude/local` or in the
Claude Code extension of VS Code; another one can be set there. Your Claude account is used, as in a terminal.

**Dictation**: the microphone next to Send (or Ctrl+M) records you; each sentence is written into the input after a pause (Settings → Services → Speech: *Writes it down* after each sentence / all at once at the end, and how long the pause is), a second click ends it; it is written down
with **whisper.cpp** (`whisper-cli`, on this computer, also on the GPU with Vulkan), in the language of the system
or the one set in the settings. It needs `app-accessibility/whisper-cpp` (Gentoo: USE flag `whisper`) and a ggml
model in `~/.local/share/whisper`: **Settings → Services → Speech** downloads it (Large v3 turbo is the best for Czech),
shows what is missing and turns dictation on / off. Until all is there, no microphone is shown (Claude, notes, report, Tox).
A quiet recording is not written down, and the sentences Whisper makes up in silence ("Subtitles by …") are left out.

### Ollama tab (a local model)

**`ollama`** opens a tab with a **local AI model** (Ollama) in the active lister, named after the folder of the other
lister, like the Claude tab (one tab for each folder). The model runs on this computer: nothing you write leaves it.
The tab looks like the Claude tab: your message in a grey bubble on the right, the answer as it is written (formatted
Markdown, code blocks coloured with the copy and save buttons) beside a round mark in the colour of the theme. The
thinking of thinking models (qwen3, deepseek-r1 …) is folded under the line *Thought for N s*. Enter sends, Shift+Enter
starts a new line, Esc (or the pause button) stops the answer, **+** starts a new conversation (it is kept only while the
tab is open). The **model** is chosen in the head: the models Ollama has, with their size and quantisation (new ones:
`ollama pull NAME`); the choice is kept for new tabs. **Download a model** at the bottom of that choice downloads a
new one with a progress bar (Cancel stops it): a model of the Ollama library (`qwen3`, `gemma3:12b` …) or a GGUF model
of **Hugging Face** (`hf.co/USER/REPO:Q4_K_M`, or simply the address of its page or of its `.gguf` file: the
quantisation is taken from the file name); when it is there it becomes the model of the tab. Plain words there
(`qwen`, `gemma coder` …) **search Hugging Face** (Search, or Enter): a card in the tab lists its GGUF models, most
downloaded first; a click on one shows its quantisations with their sizes (Q4_K_M · 4.9 GB …), a click on one of them
downloads it. **F5** of files of the other lister puts them into the next
message: text files (up to 256 KB) as their contents, pictures (JPEG, PNG, WebP, GIF, BMP) as pictures for the models that
see them; a click on a file above the field leaves it out. The model cannot open files or run anything itself. The
status line shows the speed of the last answer (tokens/s) and how much of the context it took. The microphone (Ctrl+M)
dictates as in the Claude tab.

**Settings → Services → Ollama**: the address of the server (empty = `http://127.0.0.1:11434`), Save and Check (which
version of Ollama answers there).

**`radiance`** opens the same tab for a server with the **OpenAI API** (`/v1/chat/completions`, `/v1/models`):
[radiance](https://codeberg.org/StillDeadcode/radiance) (AMD GPUs and CPU), `llama-server` of llama.cpp, LM Studio,
vLLM … (Ollama speaks it too, at `…:11434/v1`). Everything works as in the Ollama tab (the models of the server in the
head, F5, pictures, thinking, dictation); the models of such a server are set in its own configuration (radiance:
`model: ORG/REPO` in `radiance.yaml` downloads it from Hugging Face). **Settings → Services → Radiance (OpenAI API)**:
the address (empty = `http://127.0.0.1:8000`; a `/v1` at the end is left out) and the API key when the server wants one
(`RADIANCE_API_KEY`; sent as `Authorization: Bearer`, kept in buttons.conf).

**Tools** (a switch in the head of the Radiance tab, on by default) make the model an agent: it looks at the files by
itself, in the folder of the tab and wherever you send it. Reading a file, searching inside files, finding files by name
and listing a folder run at once; writing a file, editing one (a coloured diff) and running a command first show what
they would do, with **Yes / No / Always** (Always: without asking until a new conversation). Each call is a line in the
answer (`→ read_file(path=main.cc)  ·  …`); click it for what the tool gave the model. Stop (Esc) ends it at any step;
after 30 steps it stops by itself. The model needs tool calling (radiance: `capabilities.tools`); off, the tab is only
the conversation.

## Tox chat

With Tox built in (meson `-Dtox=enabled`), **`tox`** opens a tab with your **contacts**; a click opens the
**conversation**. The contacts look like a lister (and line up with the one opposite): a head as high as the path
line (your square avatar, name and state, the buttons), a sort bar **Name · Status · Last message**, one line per
contact ("**Name** – status message", a small avatar with a dot of its state) and the status line with the number
of contacts online and the last message. A **right click on a contact**: Open chat, **Rename…** (your own name for
it, only you see it), **Copy public key**, **Contact info…** (name, state, status message, messages, the public
key), **Clear history…**, **Remove contact…** (also Delete; with or without the history).
- **Messages:** Enter sends; ✓ = delivered (Tox confirms the delivery, not the reading); typing is shown. The microphone in the field dictates the
  message (whisper.cpp, as in the Claude tab; only when it is installed); the smiley next to it opens the **emoji**
  (recent ones, search, all groups).
- **Sending files:** select them in the other lister and **Copy (F5)** into the chat tab.
- **Settings → Services → Tox** (also a click on your avatar or name in the head of the contacts): your **profile** (name, status message, state Online / Away / Busy, an avatar;
  Tox must run) and where the **received files** go: empty = in the Tox profile, or a folder of yours, optionally
  with **a folder for each contact** (named after it); the files keep their (cleaned) names, never overwriting one.
- **Pictures** show as previews; **links** can be clicked, optional link previews (off by default: the page
  would see your IP address).
- **Calls** (voice, over PipeWire), with a call bar that stays while you work. The strip under the head of the
  conversation (like the lister's column titles) shows the call with that contact: green with its time while
  you talk, amber while it rings, with the call's buttons on its right end (Answer / Decline, Mute / Hang up);
  else a hint how to send files. The call bar by the player can be turned off: Settings → Services → Tox.
- Avatars, presence, *Add contact*, *Copy my Tox ID* and a **QR code** of your Tox ID for a phone.

The profile (your Tox ID, contacts, history) is in `~/.local/share/opusfm/tox`; it is made the first time the
tab opens. When other Tox programs have profiles (qTox, uTox, toxic), the tab first offers to take one (a copy: the
same Tox ID and contacts, a password is asked when it has one; the history stays in that program) or to make a new one.
Who uses toxchat-gtk keeps its profile (`~/.local/share/toxchat-gtk`): OpusFM takes that one. A profile must never be
online in two programs at once: while the program it came from runs (qTox, toxchat-gtk …), OpusFM does not start
Tox and says why.

## Batch rename

Select files and press **Shift+F6** (or its button). It works like Total Commander's
Multi-Rename Tool: a **name mask** and an **extension mask** with marks in brackets, then **search / replace**, then
the letter case. The **?** button lists the marks; a click puts one into the mask.

| Mark | Gives | for `IMG_20250714_holiday.jpg` |
|---|---|---|
| `[N]` | the name without the extension | `IMG_20250714_holiday` |
| `[N5-]` | from the 5th character (4 removed from the left) | `20250714_holiday` |
| `[N1--4]` | up to the 4th from the end (3 removed from the right) | `IMG_20250714_holi` |
| `[N5,8]` | 8 characters from the 5th | `20250714` |
| `[N2-5]`, `[N-7-]`, `[N1]` | the 2nd to 5th, the last 7, the 1st character | |
| `[E]` | the extension (`archive.tar.gz`: `tar.gz`) | `jpg` |
| `[C]` | the counter (start, step, digits below) | `1` |
| `[C1+1:2]` | a counter of its own: from 1, step 1, 2 digits | `01`, `02` … |
| `[P]`, `[G]` | the folder of the file, the one above it | `Holiday` |
| `[Y]` `[M]` `[D]` `[h]` `[m]` `[s]` | the date and time of the last change | `2025` `07` `14` |

Example: `[P] [C1+1:2] - [N5-]` makes `Holiday 01 - 20250714_holiday.jpg`. The old `{name}` and `{n}` still work.
**Search for** takes plain text, `*` (any characters) and `?` (one character), e.g. `IMG_*_`, or a regular expression.
The **preview** shows the names **before and after side by side**: new ones green, unchanged ones gray, problems red
(`invalid name`, `duplicate`, `already exists`); names are swapped safely in two steps.

## The button bar

Below the listers is a grid of buttons (rows × columns), with several **banks** (pages). Next to it is the
**path column**: HOME, DOWNLOADS …, mounted disks on top, optional system folders (`/boot`, `/etc` …).
The folder buttons can show the **folders' own names** as they are on the disk (`Documents`, `Downloads`, the
home folder's name) in place of their labels: the **middle mouse button** (a press of the wheel) anywhere on the
column switches between the two; also Settings → Tabs & Window → Path column, or the function `path_names` on a button.
On the **first start** (no `buttons.conf` yet) the path buttons take the user's own folders from
`~/.config/user-dirs.dirs`: on a Czech system *Dokumenty*, *Stažené* … with the labels DOKUMENTY, STAŽENÉ …;
from then on the configuration is yours and nothing is read again. A button whose folder does not exist (set
for another computer, a renamed folder) says so and where to change it, instead of showing an empty list.
Every path button has a **lister icon** on each side: the left one opens the folder in the left lister, the right
one in the right lister; the name itself does the same with the left / right mouse button (Settings → Tabs & Window → Path
column → *Right click opens in the right lister* off: a click opens it in the active lister only). A folder, disk or
connection button opens its place in a **new tab**, so the folder open now is never replaced; when the place is open
in a tab already, that tab is shown (*Open places in a new tab* off: the current tab). The Permissions dialog has
presets 600 … 775, 666 and 777.

### How a button works

- **Every button has two functions**: one for the **left click**, one for the **right click**. A button with a
  second function has a **folded corner** in that function's color; while you hold the right button, the button
  shows the right function's label and colors.
- Functions work on the **active lister** (the one with the colored frame), with the **other lister** as the target.
- With nothing selected, most functions take the file **under the cursor**, once you moved the cursor there (right
  after a folder opens, F5 / F6 / Delete take nothing); Copy Back / Move Back take only what is selected there.
- Every function can have a **shortcut**, which wins over the built-in keys.

### Settings → Buttons

Click a button in the preview and edit its **left** and **right** function: label, text and background color,
function, shortcut. Drag a button to swap two, **with Ctrl** to copy it. Rows, columns and banks on top;
*Restore original* resets a button. **Button set** (top row) switches between ready-made sets: *Simple*
(one bank of 4 × 8, the set of a new user), *By Author* (the author's own banks, 7 × 10) and *Custom*.
Your own banks are kept in `buttons-mine.conf` before another set is chosen, so *Custom* brings them back; editing a
button of a ready-made set makes it Custom. A set brings its fonts too: *Simple* and *By Author* the narrow
(Roboto Condensed for the lists, buttons, tabs and bottom bar, JetBrains Mono for the editor; *Simple* 11 px, *By Author* 12 px; USE flag `fonts`, on by default; a font not
installed falls back to the system's), *Custom* the ones kept with it. Settings → Look →
*All fonts at once* sets one font for the lists, buttons, tabs and bottom bar (the editor's monospace font stays). The function `buttons_editor` opens this page in its own window from a button
(parameter: its size, e.g. `1400x1000`; empty = 2100x1310, smaller on a small screen). **Find** (in the top row, beside the banks) looks for a label or a function in all banks and the path column:
the buttons found are framed green, the list under it shows where (a click goes there). **Duplicates**
frames red the buttons that have the same function as another one (labels and colors may differ) and lists them.
Everything is saved by itself: dragging, banks and the grid size at once, the forms of the selected button (left and
right click) when you leave it (another button, another bank, closing the window; Ctrl+S saves them right away). **Undo** (Ctrl+Z) takes the changes back one by one (up to 50), **Redo**
(Ctrl+Shift+Z) does them again.

| Function type | What it does | Example |
|---|---|---|
| **Internal command** | a built-in function; the list has a heading over each group (Files, Selection, Navigation, Git and GitHub …), alphabetical within a group | `copy`, `view`, `checksum`, `git_commit` |
| **Custom command** | a shell command with placeholders | `xdg-open {F}` |
| **Shell script (sh)** | runs an sh script with arguments | `~/bin/pack.sh {A}` |

### Placeholders

Names are quoted automatically, so spaces and accents are fine.

| Placeholder | Value |
|---|---|
| `{f}` / `{F}` | name / full path of the first selected file |
| `{a}` / `{A}` | names / full paths of **all** selected files and folders |
| `{p}` | folder of the active lister |
| `{op}` | folder of the **other** lister (the target) |
| `{lp}` / `{rp}` | folder of the left / right lister |
| `{of}`, `{oF}`, `{oa}`, `{oA}` | the same for the **other** lister's selection |
| `{fE}`, `{aE}` … | without the extension |
| `{uf}`, `{ua}` … | the selection **stays** after the command |
| `{vHOME}` | an environment variable |
| `{Rs{question}{default}}` | **asks** for a text before running (inserted as typed: put it in single quotes) |
| `{Rc{question}{Label=value\|Label=value}{button}}` | offers a **choice** (a drop-down); all the choices of a button are in one window, the label is shown, the value goes into the command; the last choice is remembered; `{button}` (optional) names the OK button |

**Prefixes:** `progress:` runs in the background with a small progress window (`yt-dlp`, `rsync
--info=progress2`, `ffmpeg` …; a tall bar with the percentage inside, like a copy; a YouTube download names the
window and its chip after the video; **Minimize** or Esc puts it into the strip of the main window, like a copy); `terminalwait:` (or `terminal:`) runs in a terminal window.

```
Unpack        shell for f in {a}; do 7z x "$f" -o{op}; done
Create ZIP    shell zip -r {op}/{Rs{Name of the archive}{archive}}.zip {a}
Audio to Text shell progress:ffmpeg -y -i {F} -ar 16000 -ac 1 /tmp/a.wav && whisper-cli -m ~/.local/share/whisper/ggml-large-v3-turbo-q5_0.bin {Rc{What to make}{Text=-otxt|Subtitles=-osrt}} -l {Rc{Language}{Czech=cs|Detect=auto|English=en}{Create}} -f /tmp/a.wav -of {FE}
```

Everything is stored in `~/.config/opusfm/buttons.conf`, which can be edited by hand:

```
[layout]
rows=7
cols=8
banks=1

[b0.2]            # bank 0, button 2 (counted by rows from the left)
key=F5
label=F5 - Copy
fg=rgb(0,0,0)
bg=rgb(246,211,45)
left=copy
right_label=Copy As
right=copy_as

[b1000.0]         # 1000 = the path column (in paths.conf)
label=HOME
left=goto ~
right=goto_other ~
```

The **path column** (its folder buttons, the colors of the media and system folders) is kept in its own file,
`~/.config/opusfm/paths.conf`. **Delete it** and OpusFM writes it again at the next start, with your own folders
(`~/.config/user-dirs.dirs`: *Dokumenty*, *Stažené* … on a Czech system); the rest of `buttons.conf` stays.
An older `buttons.conf` with the column inside moves it there by itself.

## File types

**Settings → File types** is a list of rules; the first match wins. A rule matches a folder, a file, an
executable, a symlink, a hidden entry, extensions (`jpg png webp`), a name mask (`*.log`) or a MIME type
(`video/*`). It sets the **text and background color** of the row and **what opens the file**.
The default set has 42 short rules: program code, scripts, web, data and config files, texts, build files
(Makefile, meson.build, Dockerfile …) and dotfiles (`.bashrc`, `.gitignore` …) open in the built-in editor.
**Apply** puts the extensions of a rule in A–Z order and keeps a doubled one once, so a newly added one finds its
place. **Open with** offers these by name (OpusFM editor, image viewer, player …); in the file they are saved as:

| `open` | Opens |
|---|---|
| (empty) | the system's default application (pictures, video, audio and Markdown have built-in ones) |
| `@view` / `@edit` | the built-in text viewer / editor |
| `@image` | the picture viewer |
| `@play` | the player |
| `@markdown` | the Markdown viewer |
| `@html` | the HTML page viewer (WebKitGTK) |
| any other text | your command, e.g. `mpv {F}` |

## Disks and media

Mounted disks, USB sticks and servers appear **at the top of the path column** and go away when unmounted.
A **left click** on a media button opens the medium, a **right click** unmounts it (a server: disconnects). **Settings → Disks and media** sets
their colors, moves and removes path buttons, adds your folders and offers **system folders** to tick
(`/boot`, `/etc`, `/var` …, shown in capitals with one color of their own). In its lists the names are as wide as the
longest one (a tooltip shows a name that is cut).

## Running as root

*Open OpusFM as root* (or `opusfm-root`) starts a second instance through `sudo`, with a **graphical password
window**. It has its own colors (red selection and frame) and takes over the user's settings on its first start.
The letters of the windows and dialogs, the icons and the mouse cursor come from the user's GTK settings
(`~/.config/gtk-4.0/settings.ini`) at every start, so root does not get GTK's tiny default font.
It gets only the Wayland socket, not the user's runtime folder or session bus, so it cannot change the user's
desktop settings.

## Configuration files and variables

Everything is in `~/.config/opusfm/` (`$XDG_CONFIG_HOME` is respected). **Every option of every file**, with its
values and defaults, is listed in [docs/CONFIG.md](docs/CONFIG.md) (installed as `/usr/share/opusfm/CONFIG.md`).

| File | Contents | Variable |
|---|---|---|
| `state.conf` | window, tabs, column widths, hidden files, the active lister and bank | `OPUSFM_STATE` |
| `buttons.conf` | buttons, layout, colors, fonts and the options of Settings (`[ui]`) | `OPUSFM_BUTTONS` |
| `buttons-mine.conf` | your own banks, kept while a ready-made button set is chosen | (next to `buttons.conf`) |
| `filetypes.conf` | file type rules | `OPUSFM_FILETYPES` |
| `paths.conf` | the path column (its folders, the colors of media and system folders) | |
| `columns.conf` | the column widths of *My saved widths* | |
| `player.conf` | the last volume of the player, music and video | |
| `connections.conf` | saved servers (in the keyring when possible) | |
| `welcome.conf` | the last version seen in *What's new*, its language | |
| `notes/` | the notes | |
| `debug.log` | a debug log | `OPUSFM_DEBUG=0` turns it off |

**Button height** of the bar (Settings → Tabs & Window → Button bar: −6 … +10 px, 0 = the theme's; `button_height=` in
`[ui]`): lower buttons leave more room for the listers.

**Row spacing** of the listers (Settings → Listers → Lists: Normal, Compact, Very compact; `row_spacing=`
in `[ui]`): closer rows show more files at once. The ".." segments always fill the whole height of their row.

**Coloured address line of the active lister** (Settings → Listers → Lists, `active_bar=1` in `[ui]`, on by
default): the path line of the active lister, or the head of a module tab (Claude, Torrents, Tox …), gets the colour
of the column titles, so the active lister is seen at once. Nothing moves when it is switched on.

**Command palette: show the buttons** (Settings → Listers → Lists, `palette_chips=0` in `[ui]` switches it off): the
button of your bar before each line of the command palette (Ctrl+Shift+P).

**Settings** has the pages General (behavior, modules, bottom bar), Listers (lists, start folders, columns,
thumbnails), Look (fonts, colors), Tabs & Window (tabs, *3D buttons* of the tabs and the path or flat, button bar, path column, window sizes), Player & YouTube,
Buttons, File types, Disks and media, Services and About. The cards stand below each other; beside each card is an
**About** card with what the card is for and the help of each of its options (the name in bold, what it does under
it); the same help shows when the mouse rests on an option. Both can be switched off in General → Behavior
(*Descriptions of options*, *Help on hover*). **Settings in a tab** (General → Behavior) opens them in a tab of
the lister instead of a window: the pages are listed on the left, the cards stand below each other, and a change is
seen at once in the other lister. Its lister takes 70 % of the width while the Settings tab is shown; closed (or
another tab chosen) the listers get back the widths they had. File types and Buttons are right in the tab (a page
wider than the lister scrolls sideways); **Open in a window** beside Close moves the button editor into a window of
its own. The Settings tab is one only and is not kept for the next start. The Settings window and the Buttons window
remember the size you leave them in.

**Palettes** (Settings → Look → Palette): the whole look in the five colors of one of 21 built-in palettes. Your colors are mapped onto it: grouped by their hue (the oranges together, the greens …), each
group gets one color of the palette, a little lighter or darker inside the group, so what differed still differs.
It colors the buttons of every bank, the path column, disks and system folders, the file type colors, the
selection, the cursor, the frame of the active lister, the bottom bar and GTK's own accent (check boxes, switches,
tabs, suggested buttons; only their colors: sizes and flat buttons stay as they are). The text of a colored button is made black or white, whichever reads better. The colors
are written into the setup, so each can still be changed by hand. The colors you had **before the first palette**
(for a new user: the default colors of OpusFM) are kept aside (`palette-original.conf`): every palette is made from
them, so a color changed by hand while a palette is on is not kept when you choose another one. **Original colors
(before any palette)**, the first item of the list, puts them back exactly.

**Choosing a color** (buttons, file types, Settings → Look → Colors, disks): a click on a color opens a small box
right under it: the colors of the palette in use (each lighter / as is / darker), the 8 colors used last
(`colors-recent`), the color code (`#4f5c64`, `79,92,100` or any CSS color) and R / G / B sliders. Every change shows
at once; a click beside the box closes it, **Esc** gives the old color back. Settings → Look → Colors → *Recently used
colors* → **Clear** empties the colors used last.

Other variables: `OPUSFM_AVFS`, `OPUSFM_AVFSD` (archives), `OPUSFM_DOC` (the documentation file).

## Architecture

```
GtkDirectoryList (async, monitored)
  → GtkFilterListModel (hidden files)
  → GtkSortListModel (folders first + the column)
  → GtkFlattenListModel [the ".." row + the list]
  → GtkMultiSelection → GtkColumnView (or GtkGridView for thumbnails)
```

The model is lazy, so big folders stay smooth. Everything is event driven: an idle OpusFM uses no CPU.
The binary holds only OpusFM's own code (about 4 MB with every part built in); GTK, libmpv, GtkSourceView, GVfs and the rest are
shared libraries.

The sources are split by what they are (`meson.build` lists them the same way; each module folder has a README):

| Folder | Role |
|---|---|
| `src/main.cc` | the application: the window, functions of the buttons, keys, Settings, the bottom bar |
| `src/core/` | the file manager itself: a lister (`filepanel`), its tabs (`lister`), copy / move / delete (`fileops`), undo, the setup files (`buttoncfg`, `filetypes`, `state`), archives (`avfs`), servers (`connections`), commands of buttons (`shellcmd`), thumbnails, Git, palettes, the strip of minimized windows (`taskbar`), error reports, the log, the tray |
| `src/ui/` | shared parts of the look: the button bar and its editor, the file type editor, dialogs, the cards of Settings |
| `src/tools/` | built-in tools: text editor / viewer, pictures, Markdown, the player (mpv), preview, Find files, compare, checksums, batch rename, permissions, calculator, the external terminal and SSH windows, YouTube, notes, dictation, Edit Tags, Audio CD, Write image, sharing over the web |
| `src/modules/` | the optional tabs, each switched by its USE flag: `apps`, `claude`, `github`, `terminal` (VTE), `torrent`, `web` (WebKit), `tox` (with the Tox layer in `tox/lib`) |

## Troubleshooting

- **A server does not connect / no files:** check `gvfs` with FUSE and try `gio mount sftp://user@server/`.
- **An archive does not open:** you need `avfs` and access to `/dev/fuse`.
- **WebP pictures do not open:** the gdk-pixbuf loader for WebP is missing (restart OpusFM after installing it).
- **Videos open in an external mpv:** OpusFM was built without libmpv.
- **No syntax highlighting:** built without GtkSourceView 5.
- **Something does not work, or OpusFM crashed:** **Report a problem** (the function `report`, a button in
  Settings → About; after a crash OpusFM offers it by itself at the next start). Write or dictate what you were
  doing; the version, the end of the log and a picture of the OpusFM window (only the window) go with it to the
  developer at opusfm.works, where it gets a number (#42) that the release notes name when it is fixed. The dialog
  shows everything before it goes; nothing is sent without the Send button. Without a network the report waits and
  goes at the next start. The format: [docs/report-api.md](docs/report-api.md). Nothing of a report is made public.
  Reports are read by **Claude** (Claude Opus), an AI model made by Anthropic: it sorts out duplicates, finds the
  cause in the code and writes the fix. **Miroslav Klika**, the author of OpusFM, decides what is fixed first and
  tests every fix thoroughly before it is released. Step by step: [the User Guide](docs/MANUAL.md#reporting-a-problem).
- **The log:** `~/.config/opusfm/debug.log` (the run before: `debug.1.log`) records what the program does, with
  the time of day, the warnings of GTK and, after a crash, the place in the code where it happened.
- **GIF pictures are not shown:** gdk-pixbuf without its gif loader (`x11-libs/gdk-pixbuf[gif]`; the USE flag
  `gif` of OpusFM asks for it).

## Authors

OpusFM was designed, directed and tested by **Miroslav Klika** ([lotrando](https://github.com/lotrando) on GitHub), who decides what gets built and how it should
behave, and tries every version on a real system (Gentoo, Hyprland).
The code was written by **Claude** (an AI by Anthropic) from his instructions. *Opus written by Opus.*

Icons: [Tabler Icons](https://tabler.io/icons) (MIT). Code color theme after One Dark.

## License

GNU General Public License, version 2 or (at your option) any later version. See [LICENSE](LICENSE).

---

*OpusFM is an independent project and uses no code of Directory Opus.*
