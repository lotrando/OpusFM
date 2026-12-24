# OpusFM – User Guide

This guide explains how to **use** OpusFM, task by task: what you see, how to move around, how to work with files,
and how to make OpusFM your own. For the complete list of features see the README; for every option of the
configuration files see [CONFIG.md](CONFIG.md).

> **Tip:** you do not have to remember everything. **Ctrl+?** shows every key of OpusFM, the tooltip of every
> button names its key, and Settings → General → Behavior → *Show the keys pressed* shows each shortcut you use
> for a moment, to learn them.

## Contents

1. [A first look](#1-a-first-look)
2. [Moving around](#2-moving-around)
3. [Selecting files](#3-selecting-files)
4. [Working with files](#4-working-with-files)
5. [Renaming](#5-renaming)
6. [Archives, servers and disks](#6-archives-servers-and-disks)
7. [Viewing, editing and playing](#7-viewing-editing-and-playing)
8. [Finding and comparing](#8-finding-and-comparing)
9. [Tools](#9-tools)
10. [Modules: tabs that are not folders](#10-modules-tabs-that-are-not-folders)
11. [The button bar](#11-the-button-bar)
12. [Making OpusFM your own: Settings](#12-making-opusfm-your-own-settings)
13. [Safety nets: undo, reporting a problem, logs](#13-safety-nets-undo-reporting-a-problem-logs)
14. [Keyboard cheat sheet](#14-keyboard-cheat-sheet)
15. [Appendix: all functions for buttons](#15-appendix-all-functions-for-buttons)

---

## 1. A first look

The very first start opens a **welcome window** (a thank you, help, links); after every update it shows once what is
new. It comes back any time: Settings → About → *Welcome and what's new…*.

- **Messages** (errors, warnings, done) have a sign of their kind in the grey card beside the text; the output of
  git is in the editor's font.
- **Two listers.** OpusFM always shows two folders side by side. The **active** lister has a colored frame;
  most functions work on it, and the **other** lister is the target (copy, move …). **Tab** switches between them,
  a click into a lister makes it active. While you **drag the divider** between them, each lister's status line shows
  its share of the width (`Width 50 %`).
- **Tabs.** Every lister has its own tabs (folders, or modules such as Torrents). **+** adds one, **✕** closes one,
  tabs can be dragged; **Ctrl + drag** of a tab onto a lister makes a copy of it.
- **The path line** shows the folder; you can type into it (**Ctrl+L**). **◀ ▶** go back and forward through the
  folders of the tab, **▾** lists the recent ones.
- **The list** of files with columns. The narrow **".." strip** on the left of every row goes one folder up
  (left click) or back to the previous folder (right click).
- **The status line** of each lister: folders and files with their size, the selection, the free space, hidden
  files, and in a Git repository the branch (`⎇ main ↑2 ↓1`).
- **The path column** (left of the buttons): your folders (HOME, DOCUMENTS …), mounted disks and servers on top.
- **The button bar:** a grid of buttons in several **banks** (pages). Every button has a function on the left
  and another on the right click.
- **The bottom bar:** date and time, free disk space, RAM, CPU and the kernel; it also shows commands running
  from buttons. A click on it switches the button bank.

## 2. Moving around

### With the keyboard

| Key | Does |
|---|---|
| ↑ ↓, PgUp / PgDn, Home / End | move the cursor |
| Enter | enter the folder, or open the file (by its [file type](#file-types)) |
| → | enter the folder (or archive) under the cursor |
| ← , Backspace, Alt+↑ | one folder up (the cursor lands on the folder you came from) |
| typing letters | jump to the first name that starts with them |
| **Alt+← / Alt+→** | **back / forward** through the folders of this tab |
| **the key under Esc** (`~` or `;`) | the list of the **recent folders** of this tab |
| Ctrl+L | type a path (`~` works, server addresses too); Enter goes there |
| Ctrl+H | hidden files on / off |
| Tab | the other lister |
| Ctrl+T / Ctrl+W | new tab / close tab |
| Ctrl+PgUp / Ctrl+PgDn | previous / next tab |
| **Ctrl+Shift+P** | **the command palette**: type what you want to do, Enter runs it |

**The command palette** (Ctrl+Shift+P) knows every function of OpusFM, your own buttons, the folders of the path
column, the mounted disks and your saved servers, sorted under headings. Type a part of the name ("copy", "git", "home"), choose with ↑ ↓ and press Enter: it runs exactly as its button
would. Before each line stands your button that has it, on the right its key. Esc closes it. The functions used last
come first.

### With the mouse

- **Double click** a folder or file to open it.
- The **".." strip**: left click = one folder up, right click = back to the previous folder.
- **◀ ▶ ▾** by the path: back, forward, recent folders. Their place (left of the path, right, around, hidden) is
  set per lister in Settings → Listers → Lists (*History arrows*).
- **Path column:** a folder button has a small lister icon on each side: the left one opens the folder in the
  left lister, the right one in the right lister. A click on the name: left button = left lister, right button =
  right lister. The **middle button** anywhere on the column switches between your labels (DOCUMENTS) and the
  folders' own names (Documents).
- **Column titles:** a click sorts (folders stay on top; the entry under the cursor stays where it was on the
  screen), a **right click** chooses the columns of **this tab**
  only (*As in Settings* goes back to the default).

### Tabs and listers

- A tab remembers its folder, its history, hidden files, its sorting and its own columns, also after a restart.
- The **middle button** (the wheel) on a folder opens it in a new tab. A folder never opens twice in one lister: a
  place, a typed path or a new tab of a folder that is open already switches to its tab.
- **✕** (Ctrl+W) on the only tab of a lister closes a module there (Apps, Claude, Tox …) and its folder comes back.
- **Ctrl+Shift+D** makes the other lister a copy of the active one (all tabs); *Copy Lister Back* does the opposite.
- **Mirror** opens this folder in the other lister; **Swap** exchanges the folders of both listers.

## 3. Selecting files

The **selection** (marked files) is separate from the **cursor** (the row you are on).

| How | Does |
|---|---|
| Space / Insert | mark the row under the cursor (Insert moves on; Space on a folder also measures its size) |
| right mouse button, drag | paint the rows selected (or unselected, when the first one was selected) |
| right click | mark / unmark one row |
| Esc | clear the marks |
| *Select all / none / invert* buttons | for the active or the other lister |

With **nothing selected**, most functions take the file **under the cursor**, once you have moved the cursor there
(arrows, typing, a click): right after a folder is opened F5 / F6 / Delete copy nothing ("Nothing selected").
**Copy Back / Move Back** take only what is selected in the other lister.

## 4. Working with files

| Key | Does |
|---|---|
| **F5** | **copy** the selection into the other lister |
| **F6** | **move** it there |
| F7 | new folder (the functions `new_file` / `new_file_edit` make a new file) |
| **Delete** | move to the **trash** (asks) |
| F8, Shift+Delete | **delete for good** (always asks) |
| Ctrl+Z | **undo** the last file operation |

- Copies run in the background with a **progress window** (a bar for the file and one for the whole job) and
  **Cancel**. Several copies wait in a queue.
- On a conflict OpusFM asks: Overwrite / Skip / Overwrite all / **Overwrite all older** (only targets older than
  the copied file) / Skip all / Cancel.
- **Minimize** puts the progress window into a **strip of the main window** (where the docked player is): a small
  chip with the name, a little bar and the percentage. The chips share the width equally (one: the left half, two:
  a half each; their smallest width in Settings → Tabs & Window → Button bar); a click on one brings its window back. A question
  (overwrite?) brings the window back by itself.
- A **right click** on the Copy / Move button does the opposite direction (from the other lister here).

## 5. Renaming

### F2: one file, or several one after another

The name is selected without its extension, so you can type the new name at once.

- **Tab** selects the **extension**, Tab again the **whole name**, again the name (Shift+Tab goes back).
- The buttons **abc / ABC / Abc** (bottom left, opposite Cancel and OK) change the letters of the **selected part**
  (lower, UPPER, Capitalize Words); with Tab you choose the part first. Nothing selected: the name without its
  extension.
- **a_b** turns spaces into underscores, **_ ↔ -** swaps underscores and dashes, **Clean** removes diacritics
  (č → c) and odd characters, **↺** brings the name back as it was. **Alt+1 … Alt+7** press these buttons without
  the mouse. Settings → General → *Underscores in names* turns spaces into underscores by itself.
- `archive.tar.gz` counts `tar.gz` as its extension.
- **Several files selected:** they come **one after another** ("Rename (2 of 3)"). Type the new name and press
  **Enter**: the next file comes. Enter on an unchanged name leaves the file as it is; **Cancel / Esc** ends the row
  (the files renamed so far stay renamed). A letters button (abc, Abc, Clean …) stays on, highlighted, for the next
  files too, also in Copy as / Move as; a second click switches it off.

### Many files by a pattern: Shift+F6

The **batch rename** works like Total Commander's Multi-Rename Tool. You build the new name from **marks**:

| Mark | Gives (for `IMG_20250714_holiday.jpg`) |
|---|---|
| `[N]` | the name without the extension: `IMG_20250714_holiday` |
| `[N5-]` | the name **from its 5th character** (the 5th included) to the end: `20250714_holiday` – so the first 4 are left out |
| `[N1--4]` | from the 1st character to the **4th from the end**: `IMG_20250714_holi` – the last 3 are left out |
| `[N5,8]` | **8 characters** starting at the 5th: `20250714` |
| `[E]` | the extension: `jpg` |
| `[C]` / `[C1+1:2]` | a counter / a counter from 1, step 1, 2 digits: `01`, `02` … |
| `[P]` / `[G]` | the name of the folder of the file / of the folder above it |
| `[Y]` `[M]` `[D]` `[h]` `[m]` `[s]` | the date and time of the last change |

**How to read a mark:** `N` is the *Name*, the numbers say **which characters of it to keep** (counted from 1;
a minus counts from the end). You do not delete, you **pick what stays**, and you can put your own text around it:
`Photo [N5-]` gives `Photo 20250714_holiday`.

1. Write the **Name mask** (the **?** button lists all marks; a click puts one in).
2. Optionally change the **Extension** mask (`[E]` keeps it; `jpg` makes every file `.jpg`).
3. Optionally **Search for / Replace with**: plain text, `*` (any characters) and `?` (one character), e.g.
   `IMG_*_`, or a regular expression.
4. Choose the **counter** (start, step, digits) and the **letters** (lower, UPPER, Capitalize Words).
5. Check the **preview**: the names **before** (left) and **after** (right). New names are green, unchanged gray,
   problems red with the reason (invalid name, duplicate, already exists). **Rename** is possible only when all is
   well. Example: `[P] [C1+1:2] - [N5-]` → `Holiday 01 - 20250714_holiday.jpg`.

Names are swapped safely (through temporary names), so `a ↔ b` works too.

## 6. Archives, servers and disks

### Archives

**Enter** on an archive (zip, tar.gz, 7z, rar, deb, rpm …) opens it **as a folder**. The path line gets an orange
frame. Copying out works; writing into an archive is blocked. Buttons such as *Create ZIP* or *Unpack* pack and
unpack (they run `zip`, `7z`, `tar` …).

### Servers (SFTP, FTP, SMB, WebDAV)

- **Quick:** type an address into the path line (Ctrl+L): `sftp://user@server/folder`, `ftp://server/`,
  `smb://server/share`, `dav://server/path`. A window asks for the password (SFTP also uses your SSH key).
- **Saved servers:** **Connections** (Ctrl+Shift+K): a list of servers with name, group, protocol, host, port,
  user, start folder and password. *New*, *Save*, *Delete*, *Import ssh config*, *Import FileZilla*; **Connect**
  opens the server in the active lister. Passwords (and the whole list) are kept encrypted in the system keyring.
- A connected server shows at the top of the path column; a **right click** on its button disconnects it. Copying, the viewer, the editor
  and the player work on a server like on a local disk.

### Disks and USB sticks

Mounted disks appear at the **top of the path column** and disappear when unmounted. A **left click** opens the disk,
a **right click** unmounts it. Settings → Disks and media sets their colors and offers system folders (`/etc`, `/var` …) as
buttons.

## 7. Viewing, editing and playing

What opens a file on **Enter** is decided by its [file type](#file-types). Besides that:

| Key / button | Opens |
|---|---|
| **F3** (*View*) | the text viewer |
| **F4** (*Edit*) | the text editor |
| *View picture* | the picture viewer |
| *Play* | the player (mpv) |
| *Markdown* / *HTML Viewer* | the formatted Markdown / a live HTML page |
| **Alt+P** | the **preview** of the file under the cursor (as a tab of the other lister) |

### Text viewer and editor (F3 / F4)

- Each has **one window with tabs**, a tab for each file; opening a file again brings its tab to the front.
- A tab shows the name (**●** = unsaved changes) and **✕**; a middle click closes it, tabs can be dragged.
- **Ctrl+Tab / Ctrl+Shift+Tab** switch tabs, **Esc / Ctrl+W** close one (the last one closes the window).
- **Ctrl+S** saves, **Ctrl+F** finds (F3 / Shift+F3 next / previous; every match is marked), **Wrap** wraps long
  lines. Closing the window with unsaved files asks once for all of them.
- Code is colored by its language (One Dark, or your terminal's colors: Settings → Look).

### Pictures

A picture opens at its real size (1:1), a bigger one shrunk to fit. Zoom (+ / −, the wheel), drag, rotate, full
screen, previous / next picture of the folder; Delete moves the picture to the trash. Settings → Player & YouTube → *Image viewer* can
make the wheel go to the previous / next picture instead (Ctrl + wheel zooms then).

### Player (mpv)

- Video and music play **inside OpusFM** with your mpv settings. The files of the folder are the playlist.
- **Music** can be **docked** into the bottom of the main window (cover, title, controls) and plays on while you
  work. While music plays: **Ctrl+Space** pause, **Ctrl+← / Ctrl+→** previous / next, **Ctrl+U** dock / undock,
  **Ctrl+P** the track list, **Ctrl+Esc** stop. The keys can be changed in Settings → Player & YouTube → Keys.
- In the video window: Space pause, F full screen, Esc close; lists of audio tracks and subtitles.

### Preview (Alt+P)

Opens as a tab of the other lister (or a window: Settings → Listers → Lists → *Preview*) and follows the cursor: a picture, the
beginning of a text, a live HTML page, the contents of a folder. Alt+P again closes it.

### YouTube (Ctrl+Alt+Y)

Search YouTube (or paste an address of a video, a playlist, a channel), **double click** plays the video in the
black area of the window. **Player: above / beside** switches the layout. **YT … Audio** / **YT … Video** download
the selected videos into the folder of the active lister; the progress window carries the title of the video and
can be minimized into the strip.

### Web pages

*Web page in a new tab* opens a small browser as a lister tab (Ctrl+L address, Ctrl+R reload, Alt+← / →
back / forward). Ads are blocked; logins stay. If WebKit crashes (e.g. after a suspend) it recovers by itself.

## 8. Finding and comparing

### Find files (Ctrl+F)

Search the folder of the active lister (and its subfolders) by **name** (with `*` and `?`) and / or by **text
inside** the files. The results can be **shown in the lister**, **viewed**, **edited** (several at once, as editor
tabs), **copied**, **moved** or **trashed**.

### Compare folders

*Compare* compares the folders of both listers including subfolders by name, time and size, and **selects** what is
only on one side or newer. Then **F5** evens them out.

### Differences of two text files

*Diff Text* shows what differs between two files: two selected here, one here and one in the other lister, or a
file of the same name in the other lister's folder. Added lines green, removed red.

### Checksums

*Checksum* computes MD5, SHA-1, SHA-256 and SHA-512 of the selected files and compares them with a sum you paste.

## 9. Tools

| Tool | How | What for |
|---|---|---|
| **Notes** | Ctrl+Alt+N | your notebook (see below) |
| **Calculator** | button | normal and scientific; Enter computes, Esc clears; **Minimize** docks it above the buttons |
| **Edit Tags** | button | the tags and covers of music files, many at once |
| **CD Audio** | the path column | an audio CD: song names from MusicBrainz, F5 rips the tracks to FLAC, MP3, Opus … |
| **Write image** | button (`write_image`) | an .iso / .img to a USB stick or memory card, or burned to a CD / DVD / Blu-ray |
| **Share over the web** | button (`share_web`) | the folder as a web page for a phone or another computer (QR code; read only) |
| **Permissions** | Alt+Enter | chmod / chown with checkboxes |
| **Directory Sizes** | button, or Space on a folder | the real size of folders |
| **Version** | button | the package / version of a program or library |
| **Comment** | button | a note on a file, like on the Amiga (shown in the Comment column) |
| **Terminal Here** | Ctrl+Shift+T | your terminal in the current folder, or a tab of the lister (Settings → Services → Terminal) |
| **Command Line** | Ctrl+Shift+C | run one command in the current folder |
| **SSH** | button | an SSH session in a terminal |
| **Run SH / Run as root** | buttons | run the selected script (asks for its parameters) |
| **Open as root** | button | a second OpusFM as root (asks for the password; red frame) |

### Notes (Ctrl+Alt+N)

- **On the left:** your notes, **pinned** ones on top. Search (title and text), sort (last changed, created,
  title), **+** (Ctrl+N) a new note.
- **On the right:** the title (empty = the first line of the text), the dates, and the text. Write, or click the
  **microphone** in the corner and speak (dictation needs whisper.cpp).
- **Saved by itself** a moment after you stop typing.
- **Pin** keeps a note on top; **Secret** keeps its text encrypted in the system keyring; **Date** (Ctrl+D)
  inserts the date and time; **OpusFM** adds a picture of the OpusFM window; **Picture…** adds a picture from a file.
- Copy the note, save it as a text file, delete it. A new note left empty is not kept.

## 10. Modules: tabs that are not folders

Some functions open a **module** in a lister tab instead of a folder. A module is laid out like a lister (a head as
high as the path line, columns, a status line). By default each module is in **one tab only**: opening it again
shows its tab (Claude: one tab for each folder it works in); a folder opened over a module (a path button, a disk)
opens in a **new** tab and the module stays (both: Settings → General → Modules). Settings is always one tab only;
a web page opens a new tab every time; **Terminal Here** opens over the list of the same tab, other terminals in a
new tab. **✕** of the tab (Ctrl+W) closes a module; in the only tab of a lister its
folder comes back.

### Apps

The installed applications by category; typing jumps, **Enter** starts one. **F5 into the Apps tab** opens the
files selected in the other lister **with the application under the cursor** (photos → GIMP). A **right click →
Hide** takes an application out of the tab (nothing is uninstalled); **Hidden (n)** in the head shows them dimmed,
a right click → **Show again** brings one back.

### Torrents

The torrents of **Transmission** (the daemon, or transmission-qt / -gtk with remote access on). Columns, sorting,
search, a list of trackers, **the snail** (slow speed limits on / off; right click sets them).
- **Space** pause / resume, **Delete** remove, **Enter** opens the torrent's folder in the other lister, **+** adds
  a magnet link.
- A torrent being added shows its files: check **what to download**. Later: right click → **Choose files…**
- **Right click** on a torrent: resume, pause, choose files, verify the data, priority, its own speed limit,
  **Seed ratio…** (when it stops seeding), open folder, remove. The **Ratio** column shows sent / downloaded.
- **F5 into the tab** adds `.torrent` files selected in the other lister. Magnet links clicked in Firefox can go to
  OpusFM (Settings → Services → Torrents).

### GitHub

Your repositories (or **All of GitHub** search) with language, stars, last update and visibility. Typing filters,
**Enter clones** the repository into the other lister's folder (or opens it), **+** creates a new repository,
**F2** edits the description, **Delete** deletes a repository (you type its name to confirm). User and token:
Settings → Services. Git functions for buttons (pull, push, commit, log, status, diff, publish) work on the folder
of the active lister; the **Git column** shows the state of each file (M, A, D, ?, …).

#### Git in a nutshell (and the Git buttons)

**Three places for your files:**

1. **The working folder** (e.g. `~/MyProject`): the files as you see and change them. Git notices what changed.
2. **A commit:** a saved version of the project on your computer, with a description, like "saving a game". You
   can always go back to it.
3. **GitHub:** a copy of your commits on the internet. Commits get there only with **push**.

So the way is always: change files → **commit** (save on your computer) → **push** (send to GitHub).

**The same in a terminal:**

```sh
git add .          # take ALL changes in this folder and below it
git commit -m "…"  # save them as one version with a description
git push           # send the new versions to GitHub
```

`git add .` in the top folder of a repository takes really everything that changed or is new, except what
`.gitignore` names.

**`.gitignore`, the "never" list:** a plain text file in the top folder of the repository. Whatever it names, git
does not see at all, not even with `git add .`: build folders (`builddir/`), private notes, raw pictures with
personal things. Put such folders in it before your first `git add .`, otherwise they go to GitHub.

**The buttons of OpusFM** work in the repository of the active lister, from its top folder or any folder inside it
(git finds the repository by itself; outside it they do nothing):

| Button | Is the same as |
|---|---|
| **Git Commit**, nothing selected | `git add -A` + `git commit -m "…"`: all changes, like `git add .` |
| **Git Commit**, files selected | only the selected files and folders (of the folder you are in) |
| **Git Push** | `git push`: all your new commits, no matter from which folder |
| **Git Pull** | `git pull`: what is new on GitHub comes to you |
| **Git Log** | the list of the saved versions |
| **Git Status** | what changed, what is new, on which branch you are |
| **Git Diff** | the changes since the last commit (of the selected files, or of the folder) |

A good habit: **Git Status** (or the Git column) first, to see what would go into the commit; then **Git Commit**
with a short description of what changed; then **Git Push**.

### Claude

Claude (Claude Code) as an assistant in a tab of the active lister, working **in the folder of the other
lister** (like F5; when the other lister shows a module, in the folder of this one). Write and press Enter (Shift+Enter =
new line, Esc stops), or **dictate** (microphone, Ctrl+M). Before Claude changes anything it asks: **Allow**,
**Always in this tab**, or **Do not allow**. **F5** of files into the tab adds them to your message. The head shows
the model, the effort, the permissions and the limits of your subscription; the clock lists earlier conversations.

### Ollama

A local AI model (Ollama) in a tab of the active lister: nothing you write leaves the computer. Write and press Enter
(Shift+Enter = new line, Esc stops), or **dictate** (microphone, Ctrl+M). The **model** is chosen in the head (the models
Ollama has; **Download a model** at its bottom gets a new one from the Ollama library or from Hugging Face:
`hf.co/USER/REPO:Q4_K_M` or the address of the model's page or `.gguf` file; plain words search Hugging Face and
list its GGUF models with their sizes). **F5** of files into the tab puts them into your message: text files as
their contents, pictures for the models that see them; the model cannot open files or run anything itself. The
thinking of thinking models is folded under *Thought for N s*; **+** starts a new conversation. The status line shows
the speed (tokens/s) and the context. Ollama must run (`rc-service ollama start`); another address: Settings →
Services → Ollama.

**Radiance** (the function `radiance`) is the same tab for a server with the OpenAI API: radiance, llama-server of
llama.cpp, LM Studio, vLLM … Its address (default `http://127.0.0.1:8000`) and API key: Settings → Services → Radiance.

### Tox

A private chat without servers. The contacts look like a lister; a click opens a conversation.
- **Enter** sends; ✓ = delivered; the smiley opens emoji, the microphone dictates.
- **F5 into a conversation** sends the files selected in the other lister.
- **Calls** (voice): the strip under the head shows a call with its buttons (answer, decline, mute, hang up).
- **Right click** on a contact: rename, copy its key, info, clear history, remove.
- Your profile (name, status, avatar) and where received files go: Settings → Services → Tox, or simply **click
  your avatar or name** in the head of the contacts.

### Web

See [Web pages](#web-pages).

## 11. The button bar

### How a button works

- Every button has **two functions**: **left click** and **right click**. A button with a right-click function
  has a **folded corner** in that function's color; while you hold the right button, it shows that function.
- Functions work on the **active lister**; the **other** lister is the target.
- Every function can have its own **keyboard shortcut** (it wins over the built-in keys).
- There are several **banks** (pages of buttons): a click on the bottom bar, or *Next / Previous Bank* buttons,
  switch them.

### Editing buttons (Settings → Buttons)

Click a button in the preview and set its **left** and **right** function: label, text and background color,
function and shortcut. **Drag** a button to swap two, **Ctrl + drag** to copy one. Rows, columns and banks on
top. **Find** looks for a label or function in all banks; **Duplicates** shows buttons with the same function.
Everything is **saved by itself**; **Undo** (Ctrl+Z) and **Redo** (Ctrl+Shift+Z) take changes back and again.

**Button set** (the top row) switches between ready-made sets: *Simple* (one bank of 4 × 8, what a new user gets),
*By Author* (the author's own banks) and *Custom* (yours: kept aside while another set is chosen, so it always comes
back). A set brings its fonts too.

A function is one of:

- an **internal command** (a list sorted in groups; see the [appendix](#15-appendix-all-functions-for-buttons)),
- a **custom command** in the shell, with placeholders, e.g. `xdg-open {F}`,
- a **shell script** with arguments.

| Placeholder | Means |
|---|---|
| `{f}` / `{F}` | name / full path of the first selected file |
| `{a}` / `{A}` | names / full paths of **all** selected files |
| `{p}` / `{op}` | folder of the active / the **other** lister |
| `{of}` `{oF}` `{oa}` `{oA}` | the same for the other lister's selection |
| `{fE}` `{aE}` … | without the extension |
| `{Rs{question}{default}}` | **asks** for a text before running |
| `{Rc{question}{Label=value\|Label=value}}` | offers a **choice** in a drop-down; the last choice is remembered |

Prefixes: `progress:` runs in the background with a progress window (it can be minimized), `terminal:` /
`terminalwait:` run in a terminal. Example: `Create ZIP` = `shell zip -r {op}/{Rs{Name of the archive}{archive}}.zip {a}`.

## 12. Making OpusFM your own: Settings

**Ctrl+,** opens Settings. Every option has a short name with a small description under it and the same help when
the mouse rests on it (both can be switched off in General → Behavior). With **Settings in a tab** (General →
Behavior) Settings open as a tab of the lister instead of a window, so you see every change at once in the other
lister.

### General

- **Behavior:** *Always dark* (also on a light desktop), *Remember window and tabs*, *Close to the tray*,
  *Underscores in names*, *Show the keys pressed*, *Descriptions of options*, *Help on hover*, *Settings in a tab*.
- **Modules:** *One tab per module*, *Folders open beside a module*.
- **Bottom bar:** which items it shows (date and time, disk, RAM, CPU, kernel).

### Listers

- **Lists:** the ".." button (in every row, a strip, or off) and its width, where the **path line** and the
  **status line** stand (above / below the list), the ◀ ▶ history arrows of each lister, **row spacing** (Normal,
  Compact, Very compact), the preview (a tab or a window), icons of folders and files; *Coloured address line of
  the active lister*; the command palette (its buttons, its headings).
- **Start folders** of the left and right lister (empty = where you ended).
- **Columns** of each lister and their order; *Name without extension*; what happens when a folder opens (fit the
  columns to the texts, default widths, **my saved widths**, keep). A tab can still have its own columns (right click on the titles).
- **Thumbnails:** small thumbnails in the list; the size of the **grid** of thumbnails (also right in the lister:
  the picture button by the path, or **Ctrl + mouse wheel** over the grid). The grid itself is switched by the
  button *Grid / List*.

### Look

- **Palette:** the whole look in the five colors of one of 21 palettes: buttons, path column, file colors,
  selection, frame, bottom bar and GTK's accent. The colors you had before the first palette (for a new user: the
  default colors of OpusFM) are kept aside; **Original colors (before any palette)**, the first item of the list,
  brings them back exactly. After choosing a palette you can still change single buttons by hand, but choosing
  another palette starts again from those original colors.
- **Fonts and code colors:** the fonts of the lists, buttons, tabs, the status line and code; the colors of code;
  the calculator display (system font or a digital one).
- **Colors:** selected files and their text, the frame of the active lister, the root colors, the bottom bar, the
  text cursor.
- **Choosing a color** (here, on buttons, file types and disks): a click on a color opens a small box under it with
  the colors of your palette, the ones used last, the color code and R / G / B sliders. It changes at once; Esc
  gives the old color back. *Recently used colors* → **Clear** empties the colors used last.

### Tabs & Window

- **Tabs:** height, gap, rounded corners, *3D buttons* (raised ✕ + ◀ ▶ ▾ instead of flat), tabs over the whole width.
- **Button bar:** the height of the buttons; the smallest width of a minimized window's chip.
- **Path column:** left or right of the buttons, its width, *Open places in a new tab*, *Right click opens in the
  right lister*, lister icons, device icons, folder icons, folder names as on the disk.
- **Window sizes** of the editor, viewer, picture viewer and Markdown viewer.

### Player & YouTube

Video decoding (GPU or processor), the width of the song title, where the docked player and the Tox call bar stand,
the album cover in the tray; the YouTube layout and the format of audio downloads; the **keys of the music player**.

### Buttons

The button editor (see [The button bar](#11-the-button-bar)).

### File types

A list of **rules**; the first one that matches a file wins. A rule matches folders, files, executables, links,
hidden entries, **extensions** (`jpg png`), a **name mask** (`*.log`) or a **MIME type** (`video/*`). It sets the
**colors** of the row and **what opens the file** on Enter:

| Open with | Opens |
|---|---|
| (empty) | the system's default application |
| `@view` / `@edit` | the built-in viewer / editor |
| `@image`, `@play`, `@markdown`, `@html` | the picture viewer, the player, the Markdown viewer, the HTML viewer |
| anything else | your command, e.g. `gimp {F}` |

### Disks and media

The colors of the disk buttons, moving and removing path buttons, adding your own folders, and **system folders**
to tick (`/boot`, `/etc`, `/var` …).

### Services

- **Torrents:** the address, user and password of Transmission; the look of the progress; magnet links.
- **Web pages:** ad blocking and its lists, dark pages.
- **GitHub:** user and token, clone with SSH or HTTPS.
- **Claude:** the program, the account, the model, effort, permissions; the limits of your subscription.
- **Ollama:** the address of the server; Check says which version answers there.
- **Radiance (OpenAI API):** the address of the server and its API key; Check says how many models it has.
- **Speech:** dictation on / off, the Whisper model (downloaded here), the language, after each sentence or at the
  end, and how long a pause ends a sentence.
- **Terminal:** terminals in a tab of the lister instead of a terminal window.
- **Tox:** your profile (name, status message, state), where received files go (a folder for each contact), the
  call bar during a call.

Passwords and tokens always go into the **system keyring**, never into a file.

### About

The version, the built-in parts and the libraries, and the **Report a problem…** button (see
[Reporting a problem](#reporting-a-problem)).

## 13. Safety nets: undo, reporting a problem, logs

- **Undo (Ctrl+Z):** takes back the last file operation (OpusFM remembers the last 3): copies go to the trash,
  moves and renames go back, trashed files come back, a new empty folder or file is removed. It asks first and never
  overwrites anything. A permanent delete (Shift+Delete) cannot be undone.

### Reporting a problem

When something does not work, OpusFM crashes or the window freezes, tell the developer straight from OpusFM.
It takes a minute and needs no account, no setup and no mail program.

**How to open it**

- the **right mouse button on Quit** in the default button bar (its second half is **Error Report**), or the
  function `report` on any button of your own,
- Settings → About → **Report a problem…**,
- by itself: when the last run of OpusFM ended by a crash or a freeze, the next start opens the dialog
  ("OpusFM ended unexpectedly"). *Not now* closes it and nothing is sent.

**What you fill in**

1. **What happened**, and what you were doing just before. Write it, or click the **microphone** and say it
   (shown when dictation works on your computer, the same as in the Claude tab). Any language is fine.
2. **Your e-mail**, if you want to know when it is fixed. It is not needed; without it the report is anonymous.
   It is used only to answer you, never published or given to a third party.
3. **A picture** (optional): *Attach a picture of the OpusFM window* takes a picture of the OpusFM window only,
   nothing else of your screen. *Attach a picture…* adds a screenshot you made yourself (PNG or JPEG), useful after
   a crash, when the window is gone.

**What is sent.** Open *What will be sent* to see all of it: the version of OpusFM, its built-in parts, GTK, the
kernel and the desktop, and the end of the log (`debug.log`, with the log of the previous run after a crash). The
log can hold names of your files and folders; look at it before you send. **Nothing leaves without the Send
button.**

**After sending** OpusFM shows the number of your report, e.g. *"Thank you! Your report is #42"*. When the same bug
was already reported by someone else, your report is joined to that one, so the developer sees how many people it
hits. Without a connection the report is saved (`~/.local/share/opusfm/reports/pending/`) and goes by itself at the
next start of OpusFM.

**Who reads it.** Reports go to the OpusFM server (`api.opusfm.works`) and **nothing of them is made public**.
They are read by Claude (Claude Opus), an AI model made by Anthropic: it sorts out duplicates, finds the cause in the
code and writes the fix. Miroslav Klika, the author of OpusFM, decides what is fixed first and tests every fix
thoroughly before it is released. When the bug is fixed and you left your e-mail, you get one mail: *"your report
#42 is fixed in 0.8.x"* with how to update. The release notes name the fixed reports too ("Fixed #42 …").

**Even small things count:** a button that does something odd, a slow folder, an idea. Everybody works differently,
so your report finds what the developer never would.

### When something goes wrong

- **The log:** `~/.config/opusfm/debug.log` (this run) and `debug.1.log` (the run before).
- **A frozen window:** when the window does not answer for 10 seconds (a USB stick or a server that hangs), a
  watchdog inside OpusFM writes into the log what OpusFM was waiting for, at once and onto the disk, so it survives
  even a hard restart; the next start offers the report. While it is still frozen you can also run
  `tools/opusfm-freeze.sh` from the sources in a terminal: it writes a fuller report (with sudo) into your home folder.
- **Where your settings are:** `~/.config/opusfm/` – `buttons.conf` (buttons and most options), `paths.conf` (the
  path column), `filetypes.conf`, `state.conf` (window and tabs), `notes/`. Every option is described in
  [CONFIG.md](CONFIG.md).

## 14. Keyboard cheat sheet

**Listers**

| Key | Does | Key | Does |
|---|---|---|---|
| F5 / F6 | copy / move | Tab | the other lister |
| F2 / Shift+F6 | rename / batch rename | Space / Insert | mark |
| F7 | new folder | Esc | clear the marks |
| F8 / Shift+Delete | delete for good | letters | jump to a name |
| Delete | to the trash | key under Esc | recent folders |
| Ctrl+Z | undo | Alt+← / Alt+→ | back / forward |
| F3 / F4 | view / edit | Alt+↑, Backspace | parent folder |
| Ctrl+H | hidden files | Ctrl+L | edit the path |
| Alt+Enter | permissions | Ctrl+Shift+D | copy the lister |

**Window and tabs**

| Key | Does | Key | Does |
|---|---|---|---|
| Ctrl+T / Ctrl+W | new / close tab | Ctrl+PgUp / PgDn | previous / next tab |
| Ctrl+F | find files | Alt+P | preview |
| Ctrl+, | Settings | F1 | documentation |
| Ctrl+? | all keys | Ctrl+Shift+T | terminal |
| Ctrl+Shift+C | command line | Ctrl+Shift+K | connections |
| Ctrl+Alt+Y | YouTube | Ctrl+Alt+N | notes |
| Ctrl+Shift+P | command palette | | |

**Music player** (while music plays; changeable)

| Key | Does | Key | Does |
|---|---|---|---|
| Ctrl+Space | pause / play | Ctrl+← / Ctrl+→ | previous / next |
| Ctrl+U | dock / undock | Ctrl+P | track list |
| Ctrl+Esc | stop and close | | |

**Other windows**

| Where | Keys |
|---|---|
| editor, viewer | Ctrl+S save, Ctrl+F find, F3 / Shift+F3 next / previous, Ctrl+Tab next tab, Esc / Ctrl+W close the tab |
| player window | Space pause, F full screen, Esc close |
| web | Ctrl+L address, Ctrl+R / F5 reload, Alt+← / → back / forward, Ctrl + / − / 0 zoom |
| rename (F2) | Tab: name → extension → all; abc / ABC / Abc letters, Alt+1 … Alt+7 the buttons; several files: Enter = the next one |
| grid of thumbnails | Ctrl + mouse wheel: bigger / smaller |
| Torrents | Space pause / resume, Delete remove, Enter open the folder |
| GitHub | Enter clone, F2 description, Delete delete |
| Claude | Enter send (while Claude works: into the queue), Ctrl+Enter send at once, Shift+Enter new line, Esc stop, Ctrl+M dictate |
| Ollama, Radiance | Enter send, Shift+Enter new line, Esc stop, Ctrl+M dictate |
| notes | Ctrl+N new, Ctrl+F search, Ctrl+D date, Esc close |
| calculator | Enter result, Esc clear |

## 15. Appendix: all functions for buttons

These are the **internal commands** you can put on a button (Settings → Buttons → Internal command). Many already
are on the default buttons; the rest you can add where you like.


**Files**

| Function | What it does |
|---|---|
| `copy` | Copy: selected files → the other lister (F5) |
| `copy_back` | Copy Back: selected files of the OTHER lister → here |
| `copy_as` | Copy as... (with a new name) |
| `move` | Move: selected files → the other lister (F6) |
| `move_as` | Move as... (with a new name) |
| `move_back` | Move Back: selected files of the OTHER lister → here |
| `delete` | Delete |
| `trash` | Move to trash |
| `empty_trash` | Empty the trash (asks first; deletes for good) |
| `mkdir` | Make directory |
| `new_file` | New file (asks for the name; an empty file in the active lister) |
| `new_file_edit` | New file and open it in the editor (F4) |
| `rename` | Rename |
| `batch_rename` | Batch rename the selected files |
| `symlink` | Make symbolic link (active → other) |
| `perms` | Permissions and owner (chmod, chown) |
| `undo` | Undo the last file operation (Ctrl+Z; the last 3: copy, move, trash, rename, new) |

**Selection**

| Function | What it does |
|---|---|
| `select_all` | Select all (active) |
| `select_none` | Select none (active) |
| `select_invert` | Invert selection (active) |
| `select_all_other` | Select all (other) |
| `select_none_other` | Select none (other) |
| `select_invert_other` | Invert selection (other) |

**Navigation**

| Function | What it does |
|---|---|
| `up` | Parent directory (active) |
| `up_other` | Parent directory (other) |
| `goto` | Go to directory (active) |
| `goto_other` | Go to directory (other) |
| `enter_path` | Edit the path |
| `mirror` | Mirror: the other lister opens this folder |
| `mirror_back` | Mirror Back: this lister opens the folder of the OTHER |
| `swap` | Swap the directories of both panels |
| `reload` | Reload (active) |
| `reload_other` | Reload (other) |
| `hidden` | Hidden files on/off (active) |
| `hidden_other` | Hidden files on/off (other) |

**Tabs, listers and view**

| Function | What it does |
|---|---|
| `tab_new` | New tab |
| `tab_close` | Close tab |
| `tab_next` | Next tab |
| `tab_prev` | Previous tab |
| `switch_lister` | Switch to the other lister |
| `lister_copy` | Copy Lister: the other lister gets all my tabs |
| `lister_copy_back` | Copy Lister Back: I get all tabs of the OTHER lister |
| `columns_fit` | Columns: fit to the longest text |
| `columns_reset` | Columns: default widths |
| `view_grid` | The active lister: list / grid of thumbnails (switches) |
| `path_names` | Path buttons: the folder names as on the disk / their own labels (switches) |
| `preview` | Preview window on / off (Alt+P; Ctrl+P while no music plays) |
| `bank_next` | Next button bank |
| `bank_prev` | Previous button bank |

**Information and comparing**

| Function | What it does |
|---|---|
| `version` | Version of the selected files (package, $VER:, library, --version) |
| `comment` | Edit the comment of the selected files (like an Amiga file note) |
| `checksum` | Checksums of the selected files (MD5, SHA-1, SHA-256, SHA-512; compare with a given sum) |
| `tags` | Edit the tags of the selected music files (title, artist, album, year, genre, cover; many at once) |
| `write_image` | Write the disk image under the cursor (.iso, .img) to a USB stick / memory card, or burn it to a CD / DVD / Blu-ray |
| `compare` | Compare the folders of both listers (the subfolders too): selects what is only on one side or newer |
| `diff` | Differences of two text files (two selected, or the same name in the other lister) |
| `dirsize` | Folder sizes (selected entries or the whole folder) |
| `find` | Find files (name, text inside) |

**Viewers and player**

| Function | What it does |
|---|---|
| `view` | View file(s) in the built-in viewer |
| `edit` | Edit file(s) in the built-in editor |
| `markdown` | Markdown viewer (formatted) |
| `html` | HTML page viewer (live, WebKitGTK) |
| `image` | View picture in the built-in image viewer |
| `play` | Play in the built-in mpv window |
| `play_url` | Play a web address (YouTube ...) in the built-in player |
| `player_stop` | Stop and close the music player (also Ctrl+Esc: Settings → Player & YouTube → Keys) |
| `youtube` | YouTube: search, play, download |

**Git and GitHub**

| Function | What it does |
|---|---|
| `git_pull` | Git: pull (the repository of the active lister) |
| `git_push` | Git: push (the repository of the active lister) |
| `git_commit` | Git: commit the selected files (none selected = all changes), asks for the message |
| `git_log` | Git: history of the repository in a window |
| `git_status` | Git: status of the whole repository in a window (the selection does not matter), the Git column read again |
| `git_diff` | Git: changes of the selected files (or of the folder) against the last commit |
| `git_publish` | Git: put the folder of the active lister on GitHub (init, first commit, new repository, push) |
| `github` | Your GitHub repositories in a new tab (Enter clones one into the other lister; Settings → Services) |

**Network and services**

| Function | What it does |
|---|---|
| `web` | Web page in a new tab (WebKitGTK) |
| `web_clear` | Clear web data (cookies, logins, cache of the web tabs) |
| `share_web` | Share the folder of the lister over the web (a page with sorting and thumbnails; a phone by the QR code). Parameter: the first port and `lan`, e.g. `8000 lan` |
| `connect` | Connections: saved servers and connecting (SFTP, FTP, SMB, WebDAV ...) |
| `connections` | Saved servers (name, host, port, user, folder) |
| `ssh` | SSH session in a terminal window |
| `tox` | Tox chat: the contacts in a new tab (Copy into a chat tab sends files, calls) |
| `torrents` | Torrents of Transmission in a new tab (F5 of .torrent files into it adds them; Settings → Services) |

**Terminal and programs**

| Function | What it does |
|---|---|
| `terminal` | Terminal in the current folder |
| `terminal_root` | Terminal as root in the current folder (sudo) |
| `cmdline` | Command line (run a command in the current folder) |
| `script_sudo` | Run the selected script as root (sudo, in a terminal) |
| `apps` | Applications in a new tab (Enter starts; F5 into it opens files with the one under the cursor) |
| `claude` | Claude: an assistant in a tab, working in the folder of the other lister (F5 adds files; Settings → Services) |
| `ollama` | Ollama: a local AI model in a tab, nothing leaves the computer (F5 puts files into the message; Settings → Services) |
| `radiance` | Radiance: a local AI model of a server with the OpenAI API (radiance, llama-server …) in a tab (Settings → Services) |
| `calculator` | Calculator (normal and scientific: sin, cos, ln, √, powers …; Enter computes, Esc clears) |
| `notes` | Notes: your notebook (written or dictated, pictures, pinned and secret notes; sorted, searched) |
| `as_root` | Open OpusFM as root (sudo) |

**OpusFM**

| Function | What it does |
|---|---|
| `settings` | Settings window |
| `buttons_editor` | Button editor (the Buttons page of Settings in its own window). Parameter: its size, e.g. `1400x1000` |
| `welcome` | Welcome and what's new (the window of the first start and of a new version) |
| `documentation` | Documentation (what OpusFM can do) |
| `shortcuts` | Keyboard shortcuts: every key of OpusFM in one window (Ctrl+? / Ctrl+F1) |
| `palette` | Command palette: find a function by typing and run it (Ctrl+Shift+P) |
| `report` | Report a problem: what happened (written or dictated), the log and a picture of the window to the developer |
| `quit` | Quit |

**Other**

| Function | What it does |
|---|---|
| `shell` | Run a command |
| `script` | Run an sh script |
