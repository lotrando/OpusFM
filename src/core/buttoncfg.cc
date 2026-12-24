// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "buttoncfg.hh"

#include <glib.h>
#include <glib/gstdio.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace bcfg {

std::string format(const Func &f) {
    if (f.id.empty()) return "";
    return f.arg.empty() ? f.id : f.id + " " + f.arg;
}

Func parse(const std::string &text) {
    Func f;
    size_t b = text.find_first_not_of(" \t");
    if (b == std::string::npos) return f;
    size_t sp = text.find_first_of(" \t", b);
    f.id = text.substr(b, sp == std::string::npos ? std::string::npos : sp - b);
    if (sp != std::string::npos) {
        size_t a = text.find_first_not_of(" \t", sp);
        if (a != std::string::npos) f.arg = text.substr(a);
    }
    return f;
}

Override *Config::find(int bank, int slot) {
    auto it = slots.find({bank, slot});
    return it == slots.end() ? nullptr : &it->second;
}

const Override *Config::find(int bank, int slot) const {
    auto it = slots.find({bank, slot});
    return it == slots.end() ? nullptr : &it->second;
}

const char *const kPlayerKeyNames[6] = {"stop", "prev", "next", "pause", "dock", "list"};

std::string path() {
    if (const char *e = g_getenv("OPUSFM_BUTTONS"); e && *e) return e;
    gchar *p = g_build_filename(g_get_user_config_dir(), "opusfm", "buttons.conf", nullptr);
    std::string s = p;
    g_free(p);
    return s;
}

void Config::resize(int new_rows, int new_cols) {
    if (new_rows < 1) new_rows = 1;
    if (new_cols < 1) new_cols = 1;
    std::map<std::pair<int, int>, Override> out;
    for (auto &[key, o] : slots) {
        int bank = key.first, slot = key.second;
        if (bank == kPathBank) {                       // one column: slot = row
            if (slot < std::max(new_rows, path_rows)) out[{bank, slot}] = o;
            else if (o.any()) hidden[{bank, slot, 0}] = o;
            continue;
        }
        int r = cols > 0 ? slot / cols : 0, c = cols > 0 ? slot % cols : slot;
        if (r < new_rows && c < new_cols) out[{bank, r * new_cols + c}] = o;
        else if (o.any()) hidden[{bank, r, c}] = o;    // kept out of sight, not deleted
    }
    // Hidden buttons that fit into the new grid come back (unless the place is taken by a button now).
    for (auto it = hidden.begin(); it != hidden.end();) {
        auto [bank, r, c] = it->first;
        bool fits, path = bank == kPathBank;
        int slot;
        if (path) { slot = r; fits = slot < std::max(new_rows, path_rows); }
        else { slot = r * new_cols + c; fits = r < new_rows && c < new_cols; }
        if (fits) {
            auto cur = out.find({bank, slot});
            if (cur == out.end() || !cur->second.any()) { out[{bank, slot}] = it->second; it = hidden.erase(it); continue; }
        }
        ++it;
    }
    slots = std::move(out);
    rows = new_rows;
    cols = new_cols;
}

void Config::remove_bank(int bank) {
    std::map<std::pair<int, int>, Override> out;
    for (auto &[key, o] : slots) {
        if (key.first == kPathBank || key.first < bank) out[key] = o;
        else if (key.first > bank) out[{key.first - 1, key.second}] = o;
    }
    slots = std::move(out);
    if (banks > 1) --banks;
}

void Config::set_banks(int n) {
    if (n < 1) n = 1;
    for (auto it = slots.begin(); it != slots.end();) {
        if (it->first.first != kPathBank && it->first.first >= n) it = slots.erase(it);
        else ++it;
    }
    banks = n;
}

void Config::swap_slots(int bank, int a, int b) {
    if (a == b) return;
    Override oa = slots.count({bank, a}) ? slots[{bank, a}] : Override{};
    Override ob = slots.count({bank, b}) ? slots[{bank, b}] : Override{};
    slots[{bank, a}] = ob;
    slots[{bank, b}] = oa;
}

void Config::swap_across(int bank_a, int a, int bank_b, int b) {
    if (bank_a == bank_b) { swap_slots(bank_a, a, b); return; }
    Override oa = slots.count({bank_a, a}) ? slots[{bank_a, a}] : Override{};
    Override ob = slots.count({bank_b, b}) ? slots[{bank_b, b}] : Override{};
    slots[{bank_a, a}] = ob;
    slots[{bank_b, b}] = oa;
}

void Config::copy_across(int bank_from, int from, int bank_to, int to) {
    if (bank_from == bank_to && from == to) return;
    slots[{bank_to, to}] = slots.count({bank_from, from}) ? slots[{bank_from, from}] : Override{};
}

void Config::copy_slot(int bank, int from, int to) {
    if (from == to) return;
    slots[{bank, to}] = slots.count({bank, from}) ? slots[{bank, from}] : Override{};
}

void Config::swap_side(int bank, int a, int sa, int b, int sb) {
    if (a == b && sa == sb) return;
    Side x = slots[{bank, a}].side[sa];
    Side y = slots[{bank, b}].side[sb];
    slots[{bank, a}].side[sa] = y;
    slots[{bank, b}].side[sb] = x;
}

void Config::copy_side(int bank, int from, int sf, int to, int st) {
    if (from == to && sf == st) return;
    Side x = slots[{bank, from}].side[sf];
    slots[{bank, to}].side[st] = x;
}

namespace {

bool has(GKeyFile *kf, const char *group, const char *key) { return g_key_file_has_key(kf, group, key, nullptr); }

std::string get(GKeyFile *kf, const char *group, const char *key) {
    gchar *v = g_key_file_get_string(kf, group, key, nullptr);
    std::string s = v ? v : "";
    g_free(v);
    return s;
}

} // namespace

// Default layout, written as buttons.conf on the first start (the user can then edit it freely).
static const char *kDefaultText = R"CFG([layout]
owned=true
rows=7
cols=10
banks=2
path_rows=20

[ui]
selected=rgba(82,121,111,0.35)
selected_text=rgb(202,210,197)
cursor=rgba(82,121,111,0.35)
active=rgb(149,183,174)
status_bg=rgb(41,54,61)
status_fg=rgb(255,255,255)
caret=rgb(149,183,174)
font_list=Roboto Condensed, Medium 11px
font_buttons=Roboto Condensed, Medium 11px
font_tabs=Roboto Condensed, Medium 11px
font_status=Roboto Condensed, Medium 11px
font_code=JetBrains Mono Semi-Bold 11px
up_mode=off
up_width=28
path_width=buttons
path_side=left
close_to_tray=1
mpv_hwdec=auto-safe
col_owner=1
player_docked=1
palette=Ash Gray, Dark Slate, Dark Sea Green
player_dock=above
player_title=50
yt_layout=side
img_wheel=browse
text_wrap=1
path_pos=top
active_bar=1
fit_auto=saved
col_saved=0,0,0,0,0,0,0,0,0,0
row_spacing=tight
button_height=-3
nav_left=right
status_pos=bottom
tab_height=compact
tab_gap=5
tab_radius=3
tab_expand=1
col_group=1
col_comment=1
columns_left=name,size,mtime,mode,ext,type,git
columns_right=name,size,mtime,mode,owner,group,ext,type
column_order=ext,size,mtime,mode,owner,group,type,comment
name_noext=0
start_left=~
start_right=/
thumbs_rows=1
grid_left=0
grid_right=0
grid_size=small
path_arrows=0
path_names=1
path_icon_dev=1
path_icon_dir=1
syntax_scheme=opusfm-one-dark
icons_dirs=1
icons_files=1

[terminal]
tab=1

[web]
force_dark=1

[claude]
voice_pause=0.5

[media]
fg=rgb(255,255,255)
bg=rgb(59,78,88)

[sysdirs]
fg=rgb(255,255,255)
bg=rgb(47,62,70)

[b0.0]
key=F2
label=F2 - Rename
fg=rgb(255,255,255)
bg=rgb(53,79,82)
left=rename
right_key=<Shift>F2
right_label=Batch Rename
right_fg=rgb(255,255,255)
right_bg=rgb(79,92,100)
right=batch_rename

[b0.1]
key=F3
label=F3 - View
fg=rgb(152,185,176)
left=view

[b0.2]
key=F4
label=F4 - Edit
fg=rgb(0,0,0)
bg=rgb(168,194,174)
left=edit
right_label=New File Edit
right_fg=rgb(210,217,206)
right_bg=rgb(79,92,100)
right=new_file_edit

[b0.3]
key=F5
label=F5 - Copy
fg=rgb(255,255,255)
bg=rgb(76,112,103)
left=copy
right_label=Copy As
right_fg=rgb(152,185,176)
right_bg=rgb(79,92,100)
right=copy_as

[b0.4]
key=F6
label=F6 - Move
fg=rgb(0,0,0)
bg=rgb(114,156,123)
left=move
right_label=Move As
right_fg=rgb(153,184,160)
right_bg=rgb(79,92,100)
right=move_as

[b0.5]
key=F7
label=F7 - New Dir
fg=rgb(0,0,0)
bg=rgb(88,130,119)
left=mkdir
right_label=New File
right_fg=rgb(150,183,187)
right_bg=rgb(79,92,100)
right=new_file

[b0.6]
label=F8 - Delete
fg=rgb(255,255,255)
bg=rgb(35,46,52)
left=delete
right_label=Move to Trash
right_fg=rgb(194,203,188)
right_bg=rgb(79,92,100)
right=trash

[b0.7]
key=F9
label=F9 - Preview
fg=rgb(255,255,255)
bg=rgb(72,94,107)
left=preview
right_label=Image Viewer
right_fg=rgb(255,255,255)
right_bg=rgb(79,92,100)
right=image

[b0.8]
key=F10
label=F10 - Fit
fg=rgb(0,0,0)
bg=rgb(202,209,198)
left=columns_fit
right_label=Reset Columns
right_fg=rgb(255,255,255)
right_bg=rgb(79,92,100)
right=columns_reset

[b0.9]
label=GitHub
fg=rgb(0,0,0)
bg=rgb(101,148,136)
left=github

[b0.10]
label=Select All
fg=rgb(152,185,176)
bg=rgb(65,97,101)
left=select_all
right_label=Select All Other
right_fg=rgb(150,183,187)
right_bg=rgb(79,92,100)
right=select_all_other

[b0.11]
label=Select None
fg=rgb(150,183,187)
bg=rgb(65,97,101)
left=select_none
right_label=Select None Other
right_fg=rgb(150,183,187)
right_bg=rgb(79,92,100)
right=select_none_other

[b0.12]
label=Invert Selection
fg=rgb(255,255,255)
bg=rgb(63,94,86)
left=select_invert
right_label=Invert Other
right_fg=rgb(152,185,176)
right_bg=rgb(79,92,100)
right=select_invert_other

[b0.13]
label=Hidden
fg=rgb(178,190,171)
left=hidden
right_label=Hidden Other
right_fg=rgb(210,217,206)
right_bg=rgb(79,92,100)
right=hidden_other

[b0.14]
label=Reload
fg=rgb(0,0,0)
bg=rgb(101,148,136)
left=reload
right_label=Reload Other
right_fg=rgb(152,185,176)
right_bg=rgb(79,92,100)
right=reload_other

[b0.15]
label=Parent
fg=rgb(150,183,187)
left=up
right_label=Parent Other
right_fg=rgb(150,183,187)
right_bg=rgb(79,92,100)
right=up_other

[b0.16]
label=Grid / List
fg=rgb(153,184,160)
bg=rgb(79,92,100)
left=view_grid

[b0.17]
label=Git Publish
fg=rgb(255,255,255)
bg=rgb(63,94,86)
left=git_publish

[b0.18]
label=Git Push
fg=rgb(255,255,255)
bg=rgb(63,94,86)
left=git_push

[b0.19]
label=Claude
fg=rgb(0,0,0)
bg=rgb(178,190,171)
left=claude

[b0.20]
label=New Tab
fg=rgb(150,183,187)
left=tab_new
right_label=Close Tab
right_fg=rgb(150,183,187)
right_bg=rgb(79,92,100)
right=tab_close

[b0.21]
label=Next Tab
fg=rgb(150,183,187)
left=tab_next
right_label=Previous Tab
right_fg=rgb(150,183,187)
right_bg=rgb(79,92,100)
right=tab_prev

[b0.22]
label=Swap Panels
fg=rgb(151,173,185)
left=swap
right_label=Switch Lister
right_fg=rgb(255,255,255)
right_bg=rgb(79,92,100)
right=switch_lister

[b0.23]
label=Mirror Panel
fg=rgb(151,173,185)
left=mirror
right_label=Mirror Back
right_fg=rgb(255,255,255)
right_bg=rgb(79,92,100)
right=mirror_back

[b0.24]
label=Copy Lister
fg=rgb(151,173,185)
left=lister_copy
right_label=Copy Lister Back
right_fg=rgb(255,255,255)
right_bg=rgb(79,92,100)
right=lister_copy_back

[b0.25]
label=Directory Sizes
fg=rgb(152,185,176)
left=dirsize

[b0.26]
key=<Control>f
label=Find
fg=rgb(152,185,176)
bg=rgb(59,78,88)
left=find

[b0.27]
label=Git Commit
fg=rgb(255,255,255)
bg=rgb(63,94,86)
left=git_commit

[b0.28]
label=Git Log
fg=rgb(255,255,255)
bg=rgb(63,94,86)
left=git_log
right_label=Git Status
right_fg=rgb(152,185,176)
right_bg=rgb(79,92,100)
right=git_status

[b0.29]
label=Tox
fg=rgb(0,0,0)
bg=rgb(88,130,119)
left=tox

[b0.30]
label=Permissions
fg=rgb(0,0,0)
bg=rgb(194,203,188)
left=perms

[b0.31]
label=Comment
fg=rgb(255,255,255)
bg=rgb(41,61,63)
left=comment
right_label=Version
right_fg=rgb(255,255,255)
right_bg=rgb(79,92,100)
right=version

[b0.32]
label=Checksum
fg=rgb(0,0,0)
bg=rgb(218,223,216)
left=checksum

[b0.33]
label=Diff Text
fg=rgb(150,183,187)
bg=rgb(22,26,29)
left=diff
right_label=Compare
right_fg=rgb(194,203,188)
right_bg=rgb(79,92,100)
right=compare

[b0.34]
label=Markdown
fg=rgb(152,185,176)
left=markdown
right_label=Documentation
right_fg=rgb(152,185,176)
right_bg=rgb(79,92,100)
right=documentation

[b0.35]
label=Play
fg=rgb(0,0,0)
bg=rgb(114,156,123)
left=play
right_label=Play URL
right_fg=rgb(153,184,160)
right_bg=rgb(79,92,100)
right=play_url

[b0.36]
label=Symlink
fg=rgb(0,0,0)
bg=rgb(202,209,198)
left=symlink

[b0.37]
label=Git Pull
fg=rgb(255,255,255)
bg=rgb(63,94,86)
left=git_pull

[b0.38]
label=Git Diff
fg=rgb(255,255,255)
bg=rgb(63,94,86)
left=git_diff

[b0.39]
label=Transmission
fg=rgb(255,255,255)
bg=rgb(47,62,70)
left=torrents

[b0.40]
label=ZIP Recursive
fg=rgb(0,0,0)
bg=rgb(150,182,157)
left=shell zip -r {op}/{Rs{Name of the archive}{archive}}.zip {a}

[b0.41]
label=RAR Recursive
fg=rgb(0,0,0)
bg=rgb(150,182,157)
left=shell rar a -r {op}/{Rs{Name of the archive}{archive}}.rar {a}

[b0.42]
label=7Z Recursive
fg=rgb(0,0,0)
bg=rgb(150,182,157)
left=shell 7z a {op}/{Rs{Name of the archive}{archive}}.7z {a}

[b0.43]
label=TAR.GZ
fg=rgb(0,0,0)
bg=rgb(150,182,157)
left=shell tar czf {op}/{Rs{Name of the archive}{archive}}.tar.gz {a}

[b0.44]
label=TAR.XZ
fg=rgb(0,0,0)
bg=rgb(150,182,157)
left=shell tar cJf {op}/{Rs{Name of the archive}{archive}}.tar.xz {a}

[b0.45]
label=TAR.ZST
fg=rgb(0,0,0)
bg=rgb(150,182,157)
left=shell tar --zstd -cf {op}/{Rs{Name of the archive}{archive}}.tar.zst {a}

[b0.46]
label=LHA
fg=rgb(0,0,0)
bg=rgb(150,182,157)
left=shell lha a {op}/{Rs{Name of the archive}{archive}}.lha {a}
right=

[b0.47]
label=Undo
fg=rgb(194,203,188)
bg=rgb(79,92,100)
left=undo

[b0.48]
label=Browser
fg=rgb(255,255,255)
bg=rgb(59,78,88)
left=web https://opusfm.works
right_label=Clear Webdata
right_fg=rgb(255,255,255)
right_bg=rgb(79,92,100)
right=web_clear

[b0.49]
label=Notes
fg=rgb(255,255,255)
bg=rgb(63,94,86)
left=notes

[b0.50]
label=ZIP Separate
fg=rgb(0,0,0)
bg=rgb(150,182,157)
left=shell for f in {a}; do zip -r {op}/"${f%.*}.zip" "$f"; done

[b0.51]
label=RAR Separate
fg=rgb(0,0,0)
bg=rgb(150,182,157)
left=shell for f in {a}; do rar a -r {op}/"${f%.*}.rar" "$f"; done

[b0.52]
label=7Z Separate
fg=rgb(0,0,0)
bg=rgb(150,182,157)
left=shell for f in {a}; do 7z a {op}/"${f%.*}.7z" "$f"; done

[b0.53]
label=TAR.GZ Separate
fg=rgb(0,0,0)
bg=rgb(150,182,157)
left=shell for f in {a}; do tar czf {op}/"${f%.*}.tar.gz" "$f"; done

[b0.54]
label=Unpack LHA
fg=rgb(255,255,255)
bg=rgb(63,94,86)
left=shell for f in {a}; do (cd {op} && lha x "$f"); done
right_label=Unpack LHA to Folders
right_fg=rgb(152,185,176)
right_bg=rgb(79,92,100)
right=shell for f in {a}; do d={op}/"$(basename "${f%.*}")"; mkdir -p "$d" && (cd "$d" && lha x "$f"); done

[b0.55]
label=Unpack
fg=rgb(255,255,255)
bg=rgb(63,94,86)
left=shell for f in {a}; do 7z x "$f" -o{op}; done
right_label=Unpack to Folders
right_fg=rgb(152,185,176)
right_bg=rgb(79,92,100)
right=shell for f in {a}; do mkdir -p {op}/"${f%.*}" && 7z x "$f" -o{op}/"${f%.*}"; done

[b0.56]
label=YT Viewer
fg=rgb(0,0,0)
bg=rgb(194,203,188)
left=youtube

[b0.57]
label=Connections
fg=rgb(0,0,0)
bg=rgb(99,141,108)
left=connect

[b0.58]
label=Calculator
fg=rgb(0,0,0)
bg=rgb(132,169,140)
left=calculator

[b0.59]
key=<Control>comma
label=Settings
fg=rgb(153,184,160)
bg=rgb(79,92,100)
left=settings
right_label=Buttons Editor
right=buttons_editor 2100x1310

[b0.60]
label=Terminal Here
fg=rgb(151,173,185)
bg=rgb(22,26,29)
left=terminal
right_label=Terminal Here as Root
right_fg=rgb(255,255,255)
right_bg=rgb(79,92,100)
right=terminal_root

[b0.61]
label=Command Line
fg=rgb(151,173,185)
bg=rgb(22,26,29)
left=cmdline
right_label=OpusFM as Root
right_fg=rgb(194,203,188)
right_bg=rgb(79,92,100)
right=as_root

[b0.62]
label=SSH
fg=rgb(255,255,255)
bg=rgb(22,30,33)
left=ssh

[b0.63]
label=Run SH
fg=rgb(152,185,176)
bg=rgb(22,26,29)
left=script
right_label=Run SH as ROOT
right_fg=rgb(194,203,188)
right_bg=rgb(79,92,100)
right=script_sudo

[b0.64]
label=Run Python
fg=rgb(210,217,206)
bg=rgb(22,26,29)
left=shell python3 {F}
right=

[b0.65]
label=YT Opus Audio
fg=rgb(0,0,0)
bg=rgb(210,217,206)
left=shell progress: yt-dlp -f bestaudio --extract-audio --audio-format opus '{Rs{YouTube URL (audio)}{}}'

[b0.66]
label=YT MKV Video
fg=rgb(0,0,0)
bg=rgb(210,217,206)
left=shell progress: yt-dlp -f 'bv*+ba/b' --merge-output-format mkv '{Rs{YouTube URL (video)}{}}'

[b0.67]
label=YT MP4 Video
fg=rgb(0,0,0)
bg=rgb(210,217,206)
left=shell progress: yt-dlp -f 'bv*+ba/b' --merge-output-format mp4 '{Rs{YouTube URL (video)}{}}'

[b0.68]
label=Apps
fg=rgb(255,255,255)
bg=rgb(77,115,119)
left=apps

[b0.69]
label=Quit
fg=rgb(194,203,188)
bg=rgb(22,26,29)
left=quit
right_label=Error Report
right_fg=rgb(246,97,81)
right_bg=rgb(79,92,100)
right=report

[b1.0]
label=Copy Back
fg=rgb(255,255,255)
bg=rgb(76,112,103)
left=copy_back

[b1.1]
label=Move Back
fg=rgb(0,0,0)
bg=rgb(114,156,123)
left=move_back

[b1.2]
label=Error Report
fg=rgb(194,203,188)
bg=rgb(79,92,100)
left=report

[b1.3]
label=Empty Trash
fg=rgb(255,255,255)
bg=rgb(35,46,52)
left=empty_trash

[b1.4]
label=Edit Path
fg=rgb(150,183,187)
left=enter_path

[b1.5]
label=Path Names
fg=rgb(150,183,187)
left=path_names

[b1.6]
label=Previous Bank
fg=rgb(150,183,187)
left=bank_prev

[b1.7]
label=Next Bank
fg=rgb(150,183,187)
left=bank_next

[b1.8]
label=HTML Viewer
fg=rgb(152,185,176)
left=html

[b1.9]
left=

[b1.10]
label=Shortcuts
fg=rgb(153,184,160)
bg=rgb(79,92,100)
left=shortcuts

[b1.11]
label=Saved Servers
fg=rgb(0,0,0)
bg=rgb(99,141,108)
left=connections

[b1.12]
label=Stop Player
fg=rgb(0,0,0)
bg=rgb(114,156,123)
left=player_stop

[b1.13]
label=Audio to Text
fg=rgb(0,0,0)
bg=rgb(226,230,223)
left=shell progress:ffmpeg -y -i {F} -ar 16000 -ac 1 /tmp/opusfm-whisper-$$.wav && whisper-cli -m ~/.local/share/whisper/ggml-large-v3-turbo-q5_0.bin -mc 0 -sns --vad -vm ~/.local/share/whisper/ggml-silero-v5.1.2.bin -l cs -f /tmp/opusfm-whisper-$$.wav -otxt -of {FE}; rm -f /tmp/opusfm-whisper-$$.wav

[b1.14]
label=Audio to SRT
fg=rgb(0,0,0)
bg=rgb(226,230,223)
left=shell progress:T={Rc{What to make}{Text (.txt)=-otxt|Subtitles (.srt)=-osrt|Text and subtitles=-otxt -osrt}}; L={Rc{Language of the recording}{Czech=cs|Detect automatically=auto|English=en|Slovak=sk|German=de|Polish=pl|French=fr|Spanish=es|Italian=it|Russian=ru|Japanese=ja|Korean=ko|Chinese=zh}{Create}}; S=.$L; [ "$L" = auto ] && S=; ffmpeg -y -i {F} -ar 16000 -ac 1 /tmp/opusfm-whisper-$$.wav && whisper-cli -m ~/.local/share/whisper/ggml-large-v3-turbo-q5_0.bin -mc 0 -sns --vad -vm ~/.local/share/whisper/ggml-silero-v5.1.2.bin $T -l $L -f /tmp/opusfm-whisper-$$.wav -of {FE}"$S"; rm -f /tmp/opusfm-whisper-$$.wav

[b1.15]
label=Convert Audio
fg=rgb(0,0,0)
bg=rgb(226,230,223)
left=shell progress:F={Rc{Format}{MP3=mp3|Opus=opus|OGG (Vorbis)=ogg|M4A (AAC)=m4a|FLAC (lossless)=flac}}; Q={Rc{Quality}{128 kbit/s=128k|192 kbit/s=192k|256 kbit/s=256k|320 kbit/s=320k|Variable (the best)=v}{Convert}}; case $F$Q in flac*) set_q=;; mp3v) set_q="-q:a 0";; oggv) set_q="-q:a 7";; m4av) set_q="-q:a 2";; opusv) set_q="-b:a 160k";; *) set_q="-b:a $Q";; esac; for f in {A}; do d=$(dirname "$f"); case "$f" in */gvfs/cdda:*) d={op};; esac; o="$d/$(basename "${f%.*}").$F"; [ "$f" = "$o" ] && o="$d/$(basename "${f%.*}") $Q.$F"; ffmpeg -nostdin -y -i "$f" $set_q "$o" || exit 1; done

[b1.16]
label=Convert Video
fg=rgb(0,0,0)
bg=rgb(226,230,223)
left=shell progress:R={Rc{Resolution}{Original=ih|1080p=1080|720p=720|480p=480}{Convert}}; N=.${R}p; [ "$R" = ih ] && N=; ffmpeg -y -i {F} -vf scale=-2:$R -c:v libx264 -crf 23 -c:a aac {FE}$N.mp4

[b1.17]
label=Convert IMG
fg=rgb(0,0,0)
bg=rgb(226,230,223)
left=shell progress:F={Rc{Format}{WebP=webp|JPG=jpg|PNG=png}}; W={Rc{Largest side}{Original=0|800 px=800|1280 px=1280|1920 px=1920|2560 px=2560}}; Q={Rc{Quality}{Small for web=75|Balanced=82|High=90}{Convert}}; for f in {A}; do S=-$W; G=$W; [ "$W" = 0 ] && S= && G=100000; o="${f%.*}$S.$F"; [ "$o" = "$f" ] && o="${f%.*}-web.$F"; X=; [ "$F" = jpg ] && X="-background white -flatten -interlace Plane"; magick "${f}[0]" -auto-orient -resize "${G}x${G}>" -strip $X -define webp:method=6 -quality $Q "$o"; done

[b1.18]
label=Edit Tags
fg=rgb(0,0,0)
bg=rgb(226,230,223)
left=tags

[b1000.0]
label=HOME
fg=rgb(152,185,176)
left=goto ~
right=goto_other ~

[b1000.1]
label=DESKTOP
fg=rgb(153,184,160)
left=goto ~/Desktop
right=goto_other ~/Desktop

[b1000.2]
label=DOWNLOADS
fg=rgb(210,217,206)
left=goto ~/Downloads
right=goto_other ~/Downloads

[b1000.3]
label=DOCUMENTS
fg=rgb(151,173,185)
left=goto ~/Documents
right=goto_other ~/Documents

[b1000.4]
label=MUSIC
fg=rgb(151,173,185)
left=goto ~/Music
right=goto_other ~/Music

[b1000.5]
label=PICTURES
fg=rgb(151,173,185)
left=goto ~/Pictures
right=goto_other ~/Pictures

[b1000.6]
label=VIDEOS
fg=rgb(151,173,185)
left=goto ~/Videos
right=goto_other ~/Videos

[b1000.7]
label=PUBLIC
fg=rgb(151,173,185)
left=goto ~/Public
right=goto_other ~/Public

[b1000.8]
label=TRASH
fg=rgb(153,184,160)
bg=rgb(22,26,29)
left=goto ~/.local/share/Trash/files
right=goto_other ~/.local/share/Trash/files

[b1000.9]
label=ROOT
fg=rgb(255,255,255)
bg=rgb(47,62,70)
left=goto /
right=goto_other /

[b1000.10]
label=BOOT
left=goto /boot
right=goto_other /boot

[b1000.11]
label=DEV
left=goto /dev
right=goto_other /dev

[b1000.12]
label=ETC
left=goto /etc
right=goto_other /etc

[b1000.13]
label=MNT
left=goto /mnt
right=goto_other /mnt

[b1000.14]
label=OPT
left=goto /opt
right=goto_other /opt

[b1000.15]
label=PROC
left=goto /proc
right=goto_other /proc

[b1000.16]
label=RUN
left=goto /run
right=goto_other /run

[b1000.17]
label=TMP
left=goto /tmp
right=goto_other /tmp

[b1000.18]
label=USR
left=goto /usr
right=goto_other /usr

[b1000.19]
label=VAR
left=goto /var
right=goto_other /var

[h1000.5.0]
label=DOWNLOADS
fg=rgb(151,173,185)
left=goto ~/Downloads
right=goto_other ~/Downloads
)CFG";

namespace {
void replace_all(std::string &s, const std::string &from, const std::string &to) {
    for (size_t at = s.find(from); at != std::string::npos; at = s.find(from, at + to.size())) s.replace(at, from.size(), to);
}

// The default with the user's own folders (~/.config/user-dirs.dirs: "Dokumenty", "Stažené" … on a Czech system)
// in place of ~/Documents, ~/Downloads …; the label is the folder's name in capitals (DOKUMENTY). A folder the
// system does not know (or set to the home folder itself) keeps the default.
std::string default_with_user_dirs() {
    std::string text = kDefaultText;
    struct Dir { GUserDirectory which; const char *rel, *label; };
    const Dir dirs[] = {
        {G_USER_DIRECTORY_DESKTOP, "~/Desktop", "DESKTOP"},
        {G_USER_DIRECTORY_DOWNLOAD, "~/Downloads", "DOWNLOADS"},
        {G_USER_DIRECTORY_DOCUMENTS, "~/Documents", "DOCUMENTS"},
        {G_USER_DIRECTORY_MUSIC, "~/Music", "MUSIC"},
        {G_USER_DIRECTORY_PICTURES, "~/Pictures", "PICTURES"},
        {G_USER_DIRECTORY_VIDEOS, "~/Videos", "VIDEOS"},
        {G_USER_DIRECTORY_PUBLIC_SHARE, "~/Public", "PUBLIC"},
    };
    std::string home = g_get_home_dir();
    while (home.size() > 1 && home.back() == '/') home.pop_back();
    for (const Dir &d : dirs) {
        const char *p = g_get_user_special_dir(d.which);
        if (!p || !*p) continue;
        std::string full = p;
        while (full.size() > 1 && full.back() == '/') full.pop_back();
        if (full == home) continue;                     // "disabled" in user-dirs.dirs
        std::string rel = full.rfind(home + "/", 0) == 0 ? "~" + full.substr(home.size()) : full;
        if (rel == d.rel) continue;                     // the English name: nothing to change
        gchar *base = g_path_get_basename(full.c_str());
        gchar *up = g_utf8_strup(base, -1);
        replace_all(text, std::string(" ") + d.rel + "\n", " " + rel + "\n");      // goto / goto_other <dir>
        replace_all(text, std::string("label=") + d.label + "\n", std::string("label=") + up + "\n");
        g_free(up);
        g_free(base);
    }
    return text;
}
}  // namespace

bool ensure_default() {
    std::string file = path();
    if (g_file_test(file.c_str(), G_FILE_TEST_EXISTS)) return false;   // the user's own configuration: it wins
    gchar *dir = g_path_get_dirname(file.c_str());
    g_mkdir_with_parents(dir, 0700);
    g_free(dir);
    std::string text = default_with_user_dirs();
    g_file_set_contents(file.c_str(), text.c_str(), -1, nullptr);
    Config c, set;                              // a new user starts with the simple set (the author's is one click away)
    if (!load(c)) return true;
    if (load_preset("simple", set)) use_preset(c, set);
    c.show_keys = "1";                          // a new user sees the keys he presses (he learns the shortcuts)
    c.settings_tab = "1";                       // and gets Settings in a tab of the lister
    save(c);
    return true;
}

namespace {
const char *const kOvKeys[2][4] = {{"label", "fg", "bg", "left"}, {"right_label", "right_fg", "right_bg", "right"}};
const char *const kOvHot[2] = {"key", "right_key"};

const char *const kOldConvertAudio =
    R"cmd(progress:F={Rc{Format}{MP3=mp3|Opus=opus|OGG (Vorbis)=ogg|M4A (AAC)=m4a|FLAC (lossless)=flac}}; Q={Rc{Quality}{Low=128k|Medium=192k|High=320k}{Convert}}; ffmpeg -y -i {F} -b:a $Q {FE}.$F)cmd";
const char *const kNewConvertAudio =
    R"cmd(progress:F={Rc{Format}{MP3=mp3|Opus=opus|OGG (Vorbis)=ogg|M4A (AAC)=m4a|FLAC (lossless)=flac}}; Q={Rc{Quality}{128 kbit/s=128k|192 kbit/s=192k|256 kbit/s=256k|320 kbit/s=320k|Variable (the best)=v}{Convert}}; case $F$Q in flac*) set_q=;; mp3v) set_q="-q:a 0";; oggv) set_q="-q:a 7";; m4av) set_q="-q:a 2";; opusv) set_q="-b:a 160k";; *) set_q="-b:a $Q";; esac; for f in {A}; do d=$(dirname "$f"); case "$f" in */gvfs/cdda:*) d={op};; esac; o="$d/$(basename "${f%.*}").$F"; [ "$f" = "$o" ] && o="$d/$(basename "${f%.*}") $Q.$F"; ffmpeg -nostdin -y -i "$f" $set_q "$o" || exit 1; done)cmd";

Override read_override(GKeyFile *kf, const char *group) {
    Override o;
    for (int s = 0; s < 2; ++s) {
        Side &sd = o.side[s];
        if ((sd.has_key = has(kf, group, kOvHot[s]))) {
            sd.key = get(kf, group, kOvHot[s]);
            if (sd.key.empty()) sd.has_key = false;
        }
        if ((sd.has_label = has(kf, group, kOvKeys[s][0]))) sd.label = get(kf, group, kOvKeys[s][0]);
        if ((sd.has_fg = has(kf, group, kOvKeys[s][1])))    sd.fg = get(kf, group, kOvKeys[s][1]);
        if ((sd.has_bg = has(kf, group, kOvKeys[s][2])))    sd.bg = get(kf, group, kOvKeys[s][2]);
        if ((sd.has_func = has(kf, group, kOvKeys[s][3])))  sd.func = parse(get(kf, group, kOvKeys[s][3]));
        // Convert Audio as it was before 0.8.241 (saved unchanged): the new one (bit rates, all selected files, from a CD)
        if (sd.has_func && sd.func.arg == kOldConvertAudio) sd.func.arg = kNewConvertAudio;
    }
    return o;
}

void write_override(GKeyFile *kf, const std::string &g, const Override &o) {
    for (int s = 0; s < 2; ++s) {
        const Side &sd = o.side[s];
        if (sd.has_key && !sd.key.empty()) g_key_file_set_string(kf, g.c_str(), kOvHot[s], sd.key.c_str());
        if (sd.has_label) g_key_file_set_string(kf, g.c_str(), kOvKeys[s][0], sd.label.c_str());
        if (sd.has_fg)    g_key_file_set_string(kf, g.c_str(), kOvKeys[s][1], sd.fg.c_str());
        if (sd.has_bg)    g_key_file_set_string(kf, g.c_str(), kOvKeys[s][2], sd.bg.c_str());
        if (sd.has_func)  g_key_file_set_string(kf, g.c_str(), kOvKeys[s][3], format(sd.func).c_str());
    }
}
}  // namespace

namespace {
void parse(GKeyFile *kf, Config &out);
}

std::string paths_path() {
    gchar *dir = g_path_get_dirname(path().c_str());   // next to buttons.conf
    gchar *p = g_build_filename(dir, "paths.conf", nullptr);
    std::string s = p;
    g_free(p);
    g_free(dir);
    return s;
}

namespace {
// The path column (its buttons, their hidden parts, its rows, the colours of the media and system folders) lives
// in paths.conf: deleted, it comes back from the default with the user's own folders.
bool has_paths(const Config &c) {
    for (const auto &[key, o] : c.slots)
        if (key.first == kPathBank && o.any()) return true;
    return false;
}

void take_paths(Config &to, const Config &from) {
    for (auto it = to.slots.begin(); it != to.slots.end();)
        it = it->first.first == kPathBank ? to.slots.erase(it) : std::next(it);
    for (auto it = to.hidden.begin(); it != to.hidden.end();)
        it = std::get<0>(it->first) == kPathBank ? to.hidden.erase(it) : std::next(it);
    for (const auto &[key, o] : from.slots)
        if (key.first == kPathBank) to.slots[key] = o;
    for (const auto &[key, o] : from.hidden)
        if (std::get<0>(key) == kPathBank) to.hidden[key] = o;
    to.path_rows = from.path_rows;
    to.media_fg = from.media_fg;
    to.media_bg = from.media_bg;
    to.sysdir_fg = from.sysdir_fg;
    to.sysdir_bg = from.sysdir_bg;
}

bool parse_text(const std::string &text, Config &out) {
    GKeyFile *kf = g_key_file_new();
    bool ok = g_key_file_load_from_data(kf, text.c_str(), text.size(), G_KEY_FILE_NONE, nullptr);
    if (ok) parse(kf, out);
    g_key_file_free(kf);
    return ok;
}
}  // namespace

// Once: the button Edit Tags into the first empty place behind Convert Audio (a set from before 0.8.241).
static void add_tags_button(Config &c) {
    if (!c.owned || !c.tags_button.empty()) return;
    for (const auto &s : c.slots)
        if (s.second.side[0].func.id == "tags") return;
    for (const auto &s : c.slots) {
        if (s.first.first == kPathBank || s.second.side[0].label != "Convert Audio") continue;
        Override o = s.second;
        o.side[0].label = "Edit Tags";
        o.side[0].func = Func{"tags", ""};
        o.side[0].has_key = false;
        o.side[1] = Side{};
        for (int i = s.first.second + 1; i < c.rows * c.cols; ++i)
            if (!c.find(s.first.first, i) || !c.find(s.first.first, i)->any()) {
                c.tags_button = "1";
                c.slots[{s.first.first, i}] = o;         // ends the loop: the set has changed
                return;
            }
        return;
    }
}

bool load(Config &out) {
    GKeyFile *kf = g_key_file_new();
    if (!g_key_file_load_from_file(kf, path().c_str(), G_KEY_FILE_NONE, nullptr)) {
        g_key_file_free(kf);
        return false;
    }
    parse(kf, out);
    g_key_file_free(kf);
    add_tags_button(out);

    gchar *text = nullptr;
    if (g_file_get_contents(paths_path().c_str(), &text, nullptr, nullptr)) {
        Config pc;
        pc.owned = out.owned;                          // empty slots count in an owned set
        parse_text(text, pc);
        take_paths(out, pc);
    } else if (!has_paths(out)) {
        // no paths.conf (deleted): the default column with the user's folders (Dokumenty, Stažené …)
        Config def;
        if (load_default(def)) take_paths(out, def);
        save(out);
    } else {
        save(out);                                     // an older buttons.conf: its column moves into paths.conf
    }
    g_free(text);
    return true;
}

bool load_default(Config &out) {
    return parse_text(default_with_user_dirs(), out);
}

namespace {
void parse(GKeyFile *kf, Config &out) {
    if (g_key_file_has_group(kf, "layout")) {
        GError *e = nullptr;
        bool owned = g_key_file_get_boolean(kf, "layout", "owned", &e);
        if (e) g_error_free(e);
        else out.owned = owned;                        // paths.conf has no "owned": the caller's stays
        auto geti = [&](const char *k, int def) {
            GError *er = nullptr;
            int v = g_key_file_get_integer(kf, "layout", k, &er);
            if (er) { g_error_free(er); return def; }
            return v;
        };
        out.rows = std::max(1, geti("rows", 1));
        out.cols = std::max(1, geti("cols", 1));
        out.banks = std::max(1, geti("banks", 1));
        out.path_rows = std::max(0, geti("path_rows", 0));
        out.preset = get(kf, "layout", "preset");
    }

    out.ui_selected = get(kf, "ui", "selected");
    out.ui_selected_text = get(kf, "ui", "selected_text");
    out.ui_cursor = get(kf, "ui", "cursor");
    out.ui_active = get(kf, "ui", "active");
    out.ui_root_selected = get(kf, "ui", "root_selected");
    out.ui_root_active = get(kf, "ui", "root_active");
    out.ui_status_bg = get(kf, "ui", "status_bg");
    out.ui_status_fg = get(kf, "ui", "status_fg");
    out.ui_caret = get(kf, "ui", "caret");
    out.font_list = get(kf, "ui", "font_list");
    out.font_buttons = get(kf, "ui", "font_buttons");
    out.font_tabs = get(kf, "ui", "font_tabs");
    out.font_status = get(kf, "ui", "font_status");
    out.font_code = get(kf, "ui", "font_code");
    out.up_mode = get(kf, "ui", "up_mode");
    out.up_width = get(kf, "ui", "up_width");
    out.path_width = get(kf, "ui", "path_width");
    out.path_side = get(kf, "ui", "path_side");
    out.close_to_tray = get(kf, "ui", "close_to_tray");
    out.tray_cover = get(kf, "ui", "tray_cover");
    out.preview_mode = get(kf, "ui", "preview_mode");
    out.preview_size = get(kf, "ui", "preview_size");
    out.mpv_hwdec = get(kf, "ui", "mpv_hwdec");
    out.col_owner = get(kf, "ui", "col_owner");
    out.player_docked = get(kf, "ui", "player_docked");
    out.force_dark = get(kf, "ui", "force_dark");
    out.show_keys = get(kf, "ui", "show_keys");
    out.settings_desc = get(kf, "ui", "settings_desc");
    out.settings_tips = get(kf, "ui", "settings_tips");
    out.settings_tab = get(kf, "ui", "settings_tab");
    out.settings_size = get(kf, "ui", "settings_size");
    out.page_size = get(kf, "ui", "page_size");
    out.palette = get(kf, "ui", "palette");
    out.buttons_3d = get(kf, "ui", "buttons_3d");
    out.calc_font = get(kf, "ui", "calc_font");
    out.calc_lcd = get(kf, "ui", "calc_lcd");
    out.calc_docked = get(kf, "ui", "calc_docked");
    out.module_single = get(kf, "ui", "module_single");
    out.module_path = get(kf, "ui", "module_path");
    out.tox_call_bar = get(kf, "tox", "call_bar");
    out.tox_received = get(kf, "tox", "received");
    out.tox_per_contact = get(kf, "tox", "per_contact");
    out.player_dock_pos = get(kf, "ui", "player_dock");
    out.player_colors = get(kf, "ui", "player_colors");
    for (int i = 0; i < 6; ++i) out.player_keys[i] = get(kf, "player_keys", kPlayerKeyNames[i]);
    out.player_title = get(kf, "ui", "player_title");
    out.yt_audio = get(kf, "ui", "yt_audio");
    out.yt_layout = get(kf, "ui", "yt_layout");
    out.text_wrap = get(kf, "ui", "text_wrap");
    out.tags_button = get(kf, "ui", "tags_button");
    out.name_underscores = get(kf, "ui", "name_underscores");
    out.img_wheel = get(kf, "ui", "img_wheel");
    out.path_pos = get(kf, "ui", "path_pos");
    out.active_bar = get(kf, "ui", "active_bar");
    out.palette_chips = get(kf, "ui", "palette_chips");
    out.palette_groups = get(kf, "ui", "palette_groups");
    out.nav_left = get(kf, "ui", "nav_left");
    out.fit_auto = get(kf, "ui", "fit_auto");
    out.col_saved = get(kf, "ui", "col_saved");
    out.row_spacing = get(kf, "ui", "row_spacing");
    out.button_height = get(kf, "ui", "button_height");
    out.chip_width = get(kf, "ui", "chip_width");
    out.nav_right = get(kf, "ui", "nav_right");
    out.status_pos = get(kf, "ui", "status_pos");
    out.tab_height = get(kf, "ui", "tab_height");
    out.tab_gap = get(kf, "ui", "tab_gap");
    out.tab_radius = get(kf, "ui", "tab_radius");
    out.tab_expand = get(kf, "ui", "tab_expand");
    out.yt_size_top = get(kf, "ui", "yt_size_top");
    out.yt_size_side = get(kf, "ui", "yt_size_side");
    out.col_group = get(kf, "ui", "col_group");
    out.col_comment = get(kf, "ui", "col_comment");
    out.columns_left = get(kf, "ui", "columns_left");
    out.columns_right = get(kf, "ui", "columns_right");
    out.column_order = get(kf, "ui", "column_order");
    out.name_noext = get(kf, "ui", "name_noext");
    out.start_left = get(kf, "ui", "start_left");
    out.start_right = get(kf, "ui", "start_right");
    out.thumbs_rows = get(kf, "ui", "thumbs_rows");
    out.grid_left = get(kf, "ui", "grid_left");
    out.grid_right = get(kf, "ui", "grid_right");
    out.grid_size = get(kf, "ui", "grid_size");
    out.path_arrows = get(kf, "ui", "path_arrows");
    out.path_click = get(kf, "ui", "path_click");
    out.place_tab = get(kf, "ui", "place_tab");
    out.apps_icon = get(kf, "ui", "apps_icon");
    out.path_names = get(kf, "ui", "path_names");
    out.path_icon_dev = get(kf, "ui", "path_icon_dev");
    out.path_icon_dir = get(kf, "ui", "path_icon_dir");
    out.size_editor = get(kf, "ui", "size_editor");
    out.size_viewer = get(kf, "ui", "size_viewer");
    out.size_image = get(kf, "ui", "size_image");
    out.size_markdown = get(kf, "ui", "size_markdown");
    out.syntax_scheme = get(kf, "ui", "syntax_scheme");
    out.icons_dirs = get(kf, "ui", "icons_dirs");
    out.icons_files = get(kf, "ui", "icons_files");
    out.media_fg = get(kf, "media", "fg");
    out.media_bg = get(kf, "media", "bg");
    out.sysdir_fg = get(kf, "sysdirs", "fg");
    out.torrent_url = get(kf, "torrent", "url");
    out.torrent_user = get(kf, "torrent", "user");
    out.torrent_pass = get(kf, "torrent", "password");
    out.torrent_open = get(kf, "torrent", "open");
    out.term_tab = get(kf, "terminal", "tab");
    out.term_zoom = get(kf, "terminal", "zoom");
    out.web_adblock = get(kf, "web", "adblock");
    out.web_filters = get(kf, "web", "filters");
    out.web_force_dark = get(kf, "web", "force_dark");
    out.torrent_sort = get(kf, "torrent", "sort");
    out.torrent_cols = get(kf, "torrent", "columns");
    out.torrent_compact = get(kf, "torrent", "compact");
    out.github_user = get(kf, "github", "user");
    out.github_token = get(kf, "github", "token");
    out.github_https = get(kf, "github", "https");
    out.github_cols = get(kf, "github", "columns");
    out.github_desc = get(kf, "github", "descriptions");
    out.claude_path = get(kf, "claude", "path");
    out.claude_email = get(kf, "claude", "email");
    out.claude_model = get(kf, "claude", "model");
    out.claude_perm = get(kf, "claude", "permissions");
    out.claude_effort = get(kf, "claude", "effort");
    out.ollama_url = get(kf, "ollama", "url");
    out.ollama_model = get(kf, "ollama", "model");
    out.radiance_url = get(kf, "radiance", "url");
    out.radiance_model = get(kf, "radiance", "model");
    out.radiance_key = get(kf, "radiance", "key");
    out.claude_voice_model = get(kf, "claude", "voice_model");
    out.voice_off = get(kf, "claude", "voice_off");
    out.voice_mode = get(kf, "claude", "voice_mode");
    out.voice_pause = get(kf, "claude", "voice_pause");
    out.claude_voice_lang = get(kf, "claude", "voice_language");
    out.sysdir_bg = get(kf, "sysdirs", "bg");

    gsize n = 0;
    gchar **groups = g_key_file_get_groups(kf, &n);
    for (gsize i = 0; i < n; ++i) {
        int bank = 0, slot = 0, hb = 0, hr = 0, hc = 0;
        char tail = 0;
        if (std::sscanf(groups[i], "h%d.%d.%d%c", &hb, &hr, &hc, &tail) == 3 && hb >= 0 && hr >= 0 && hc >= 0) {
            Override ho = read_override(kf, groups[i]);
            if (ho.any()) out.hidden[{hb, hr, hc}] = ho;
            continue;
        }
        if (std::sscanf(groups[i], "b%d.%d%c", &bank, &slot, &tail) != 2 || bank < 0 || slot < 0) continue;
        Override o = read_override(kf, groups[i]);
        if (o.any() || out.owned) out.slots[{bank, slot}] = o;
    }
    g_strfreev(groups);
}
}  // namespace

bool save(const Config &in, std::string *error) {
    GKeyFile *kf = g_key_file_new();
    if (in.owned) {
        g_key_file_set_boolean(kf, "layout", "owned", TRUE);
        g_key_file_set_integer(kf, "layout", "rows", in.rows);
        g_key_file_set_integer(kf, "layout", "cols", in.cols);
        g_key_file_set_integer(kf, "layout", "banks", in.banks);
        if (!in.preset.empty()) g_key_file_set_string(kf, "layout", "preset", in.preset.c_str());
    }
    if (!in.ui_selected.empty()) g_key_file_set_string(kf, "ui", "selected", in.ui_selected.c_str());
    if (!in.ui_selected_text.empty()) g_key_file_set_string(kf, "ui", "selected_text", in.ui_selected_text.c_str());
    if (!in.ui_cursor.empty())   g_key_file_set_string(kf, "ui", "cursor", in.ui_cursor.c_str());
    if (!in.ui_active.empty())   g_key_file_set_string(kf, "ui", "active", in.ui_active.c_str());
    if (!in.ui_root_selected.empty()) g_key_file_set_string(kf, "ui", "root_selected", in.ui_root_selected.c_str());
    if (!in.ui_root_active.empty())   g_key_file_set_string(kf, "ui", "root_active", in.ui_root_active.c_str());
    if (!in.ui_status_bg.empty()) g_key_file_set_string(kf, "ui", "status_bg", in.ui_status_bg.c_str());
    if (!in.ui_status_fg.empty()) g_key_file_set_string(kf, "ui", "status_fg", in.ui_status_fg.c_str());
    if (!in.ui_caret.empty()) g_key_file_set_string(kf, "ui", "caret", in.ui_caret.c_str());
    if (!in.font_list.empty())    g_key_file_set_string(kf, "ui", "font_list", in.font_list.c_str());
    if (!in.font_buttons.empty()) g_key_file_set_string(kf, "ui", "font_buttons", in.font_buttons.c_str());
    if (!in.font_tabs.empty())    g_key_file_set_string(kf, "ui", "font_tabs", in.font_tabs.c_str());
    if (!in.font_status.empty())  g_key_file_set_string(kf, "ui", "font_status", in.font_status.c_str());
    if (!in.font_code.empty())    g_key_file_set_string(kf, "ui", "font_code", in.font_code.c_str());
    if (!in.up_mode.empty())      g_key_file_set_string(kf, "ui", "up_mode", in.up_mode.c_str());
    if (!in.up_width.empty())     g_key_file_set_string(kf, "ui", "up_width", in.up_width.c_str());
    if (!in.path_width.empty())   g_key_file_set_string(kf, "ui", "path_width", in.path_width.c_str());
    if (!in.path_side.empty())    g_key_file_set_string(kf, "ui", "path_side", in.path_side.c_str());
    if (!in.close_to_tray.empty()) g_key_file_set_string(kf, "ui", "close_to_tray", in.close_to_tray.c_str());
    if (!in.tray_cover.empty())   g_key_file_set_string(kf, "ui", "tray_cover", in.tray_cover.c_str());
    if (!in.preview_mode.empty()) g_key_file_set_string(kf, "ui", "preview_mode", in.preview_mode.c_str());
    if (!in.preview_size.empty()) g_key_file_set_string(kf, "ui", "preview_size", in.preview_size.c_str());
    if (!in.mpv_hwdec.empty())    g_key_file_set_string(kf, "ui", "mpv_hwdec", in.mpv_hwdec.c_str());
    if (!in.col_owner.empty())    g_key_file_set_string(kf, "ui", "col_owner", in.col_owner.c_str());
    if (!in.player_docked.empty()) g_key_file_set_string(kf, "ui", "player_docked", in.player_docked.c_str());
    if (!in.force_dark.empty()) g_key_file_set_string(kf, "ui", "force_dark", in.force_dark.c_str());
    if (!in.show_keys.empty()) g_key_file_set_string(kf, "ui", "show_keys", in.show_keys.c_str());
    if (!in.settings_desc.empty()) g_key_file_set_string(kf, "ui", "settings_desc", in.settings_desc.c_str());
    if (!in.settings_tips.empty()) g_key_file_set_string(kf, "ui", "settings_tips", in.settings_tips.c_str());
    if (!in.settings_tab.empty()) g_key_file_set_string(kf, "ui", "settings_tab", in.settings_tab.c_str());
    if (!in.settings_size.empty()) g_key_file_set_string(kf, "ui", "settings_size", in.settings_size.c_str());
    if (!in.page_size.empty()) g_key_file_set_string(kf, "ui", "page_size", in.page_size.c_str());
    if (!in.palette.empty()) g_key_file_set_string(kf, "ui", "palette", in.palette.c_str());
    if (!in.buttons_3d.empty()) g_key_file_set_string(kf, "ui", "buttons_3d", in.buttons_3d.c_str());
    if (!in.calc_font.empty()) g_key_file_set_string(kf, "ui", "calc_font", in.calc_font.c_str());
    if (!in.calc_lcd.empty()) g_key_file_set_string(kf, "ui", "calc_lcd", in.calc_lcd.c_str());
    if (!in.calc_docked.empty()) g_key_file_set_string(kf, "ui", "calc_docked", in.calc_docked.c_str());
    if (!in.module_single.empty()) g_key_file_set_string(kf, "ui", "module_single", in.module_single.c_str());
    if (!in.module_path.empty()) g_key_file_set_string(kf, "ui", "module_path", in.module_path.c_str());
    if (!in.tox_call_bar.empty()) g_key_file_set_string(kf, "tox", "call_bar", in.tox_call_bar.c_str());
    if (!in.tox_received.empty()) g_key_file_set_string(kf, "tox", "received", in.tox_received.c_str());
    if (!in.tox_per_contact.empty()) g_key_file_set_string(kf, "tox", "per_contact", in.tox_per_contact.c_str());
    if (!in.player_dock_pos.empty()) g_key_file_set_string(kf, "ui", "player_dock", in.player_dock_pos.c_str());
    if (!in.player_colors.empty()) g_key_file_set_string(kf, "ui", "player_colors", in.player_colors.c_str());
    for (int i = 0; i < 6; ++i)
        if (!in.player_keys[i].empty())
            g_key_file_set_string(kf, "player_keys", kPlayerKeyNames[i], in.player_keys[i].c_str());
    if (!in.player_title.empty()) g_key_file_set_string(kf, "ui", "player_title", in.player_title.c_str());
    if (!in.yt_audio.empty())     g_key_file_set_string(kf, "ui", "yt_audio", in.yt_audio.c_str());
    if (!in.yt_layout.empty())    g_key_file_set_string(kf, "ui", "yt_layout", in.yt_layout.c_str());
    if (!in.tags_button.empty()) g_key_file_set_string(kf, "ui", "tags_button", in.tags_button.c_str());
    if (!in.name_underscores.empty()) g_key_file_set_string(kf, "ui", "name_underscores", in.name_underscores.c_str());
    if (!in.img_wheel.empty())    g_key_file_set_string(kf, "ui", "img_wheel", in.img_wheel.c_str());
    if (!in.text_wrap.empty())    g_key_file_set_string(kf, "ui", "text_wrap", in.text_wrap.c_str());
    if (!in.path_pos.empty())     g_key_file_set_string(kf, "ui", "path_pos", in.path_pos.c_str());
    if (!in.active_bar.empty())   g_key_file_set_string(kf, "ui", "active_bar", in.active_bar.c_str());
    if (!in.palette_chips.empty()) g_key_file_set_string(kf, "ui", "palette_chips", in.palette_chips.c_str());
    if (!in.palette_groups.empty()) g_key_file_set_string(kf, "ui", "palette_groups", in.palette_groups.c_str());
    if (!in.fit_auto.empty())     g_key_file_set_string(kf, "ui", "fit_auto", in.fit_auto.c_str());
    if (!in.col_saved.empty())    g_key_file_set_string(kf, "ui", "col_saved", in.col_saved.c_str());
    if (!in.row_spacing.empty())  g_key_file_set_string(kf, "ui", "row_spacing", in.row_spacing.c_str());
    if (!in.button_height.empty()) g_key_file_set_string(kf, "ui", "button_height", in.button_height.c_str());
    if (!in.chip_width.empty())   g_key_file_set_string(kf, "ui", "chip_width", in.chip_width.c_str());
    if (!in.nav_left.empty())     g_key_file_set_string(kf, "ui", "nav_left", in.nav_left.c_str());
    if (!in.nav_right.empty())    g_key_file_set_string(kf, "ui", "nav_right", in.nav_right.c_str());
    if (!in.status_pos.empty())   g_key_file_set_string(kf, "ui", "status_pos", in.status_pos.c_str());
    if (!in.tab_height.empty())   g_key_file_set_string(kf, "ui", "tab_height", in.tab_height.c_str());
    if (!in.tab_gap.empty())      g_key_file_set_string(kf, "ui", "tab_gap", in.tab_gap.c_str());
    if (!in.tab_radius.empty())   g_key_file_set_string(kf, "ui", "tab_radius", in.tab_radius.c_str());
    if (!in.tab_expand.empty())   g_key_file_set_string(kf, "ui", "tab_expand", in.tab_expand.c_str());
    if (!in.yt_size_top.empty())  g_key_file_set_string(kf, "ui", "yt_size_top", in.yt_size_top.c_str());
    if (!in.yt_size_side.empty()) g_key_file_set_string(kf, "ui", "yt_size_side", in.yt_size_side.c_str());
    if (!in.col_group.empty())    g_key_file_set_string(kf, "ui", "col_group", in.col_group.c_str());
    if (!in.col_comment.empty())  g_key_file_set_string(kf, "ui", "col_comment", in.col_comment.c_str());
    if (!in.columns_left.empty())  g_key_file_set_string(kf, "ui", "columns_left", in.columns_left.c_str());
    if (!in.columns_right.empty()) g_key_file_set_string(kf, "ui", "columns_right", in.columns_right.c_str());
    if (!in.column_order.empty())  g_key_file_set_string(kf, "ui", "column_order", in.column_order.c_str());
    if (!in.name_noext.empty())    g_key_file_set_string(kf, "ui", "name_noext", in.name_noext.c_str());
    if (!in.start_left.empty())    g_key_file_set_string(kf, "ui", "start_left", in.start_left.c_str());
    if (!in.start_right.empty())   g_key_file_set_string(kf, "ui", "start_right", in.start_right.c_str());
    if (!in.thumbs_rows.empty())   g_key_file_set_string(kf, "ui", "thumbs_rows", in.thumbs_rows.c_str());
    if (!in.grid_left.empty())     g_key_file_set_string(kf, "ui", "grid_left", in.grid_left.c_str());
    if (!in.grid_right.empty())    g_key_file_set_string(kf, "ui", "grid_right", in.grid_right.c_str());
    if (!in.grid_size.empty())     g_key_file_set_string(kf, "ui", "grid_size", in.grid_size.c_str());
    if (!in.path_arrows.empty())   g_key_file_set_string(kf, "ui", "path_arrows", in.path_arrows.c_str());
    if (!in.path_click.empty())    g_key_file_set_string(kf, "ui", "path_click", in.path_click.c_str());
    if (!in.place_tab.empty())     g_key_file_set_string(kf, "ui", "place_tab", in.place_tab.c_str());
    if (!in.apps_icon.empty())     g_key_file_set_string(kf, "ui", "apps_icon", in.apps_icon.c_str());
    if (!in.path_names.empty())    g_key_file_set_string(kf, "ui", "path_names", in.path_names.c_str());
    if (!in.path_icon_dev.empty()) g_key_file_set_string(kf, "ui", "path_icon_dev", in.path_icon_dev.c_str());
    if (!in.path_icon_dir.empty()) g_key_file_set_string(kf, "ui", "path_icon_dir", in.path_icon_dir.c_str());
    if (!in.size_editor.empty())   g_key_file_set_string(kf, "ui", "size_editor", in.size_editor.c_str());
    if (!in.size_viewer.empty())   g_key_file_set_string(kf, "ui", "size_viewer", in.size_viewer.c_str());
    if (!in.size_image.empty())    g_key_file_set_string(kf, "ui", "size_image", in.size_image.c_str());
    if (!in.size_markdown.empty()) g_key_file_set_string(kf, "ui", "size_markdown", in.size_markdown.c_str());
    if (!in.syntax_scheme.empty()) g_key_file_set_string(kf, "ui", "syntax_scheme", in.syntax_scheme.c_str());
    if (!in.icons_dirs.empty())   g_key_file_set_string(kf, "ui", "icons_dirs", in.icons_dirs.c_str());
    if (!in.icons_files.empty())  g_key_file_set_string(kf, "ui", "icons_files", in.icons_files.c_str());
    if (!in.torrent_url.empty()) g_key_file_set_string(kf, "torrent", "url", in.torrent_url.c_str());
    if (!in.torrent_user.empty()) g_key_file_set_string(kf, "torrent", "user", in.torrent_user.c_str());
    if (!in.torrent_pass.empty()) g_key_file_set_string(kf, "torrent", "password", in.torrent_pass.c_str());
    if (!in.torrent_open.empty()) g_key_file_set_string(kf, "torrent", "open", in.torrent_open.c_str());
    if (!in.term_tab.empty()) g_key_file_set_string(kf, "terminal", "tab", in.term_tab.c_str());
    if (!in.term_zoom.empty()) g_key_file_set_string(kf, "terminal", "zoom", in.term_zoom.c_str());
    if (!in.web_adblock.empty()) g_key_file_set_string(kf, "web", "adblock", in.web_adblock.c_str());
    if (!in.web_filters.empty()) g_key_file_set_string(kf, "web", "filters", in.web_filters.c_str());
    if (!in.web_force_dark.empty()) g_key_file_set_string(kf, "web", "force_dark", in.web_force_dark.c_str());
    if (!in.torrent_sort.empty()) g_key_file_set_string(kf, "torrent", "sort", in.torrent_sort.c_str());
    if (!in.torrent_cols.empty()) g_key_file_set_string(kf, "torrent", "columns", in.torrent_cols.c_str());
    if (!in.torrent_compact.empty()) g_key_file_set_string(kf, "torrent", "compact", in.torrent_compact.c_str());
    if (!in.github_user.empty()) g_key_file_set_string(kf, "github", "user", in.github_user.c_str());
    if (!in.github_token.empty()) g_key_file_set_string(kf, "github", "token", in.github_token.c_str());
    if (!in.github_https.empty()) g_key_file_set_string(kf, "github", "https", in.github_https.c_str());
    if (!in.github_cols.empty()) g_key_file_set_string(kf, "github", "columns", in.github_cols.c_str());
    if (!in.github_desc.empty()) g_key_file_set_string(kf, "github", "descriptions", in.github_desc.c_str());
    if (!in.claude_path.empty())  g_key_file_set_string(kf, "claude", "path", in.claude_path.c_str());
    if (!in.claude_email.empty()) g_key_file_set_string(kf, "claude", "email", in.claude_email.c_str());
    if (!in.claude_model.empty()) g_key_file_set_string(kf, "claude", "model", in.claude_model.c_str());
    if (!in.claude_perm.empty())  g_key_file_set_string(kf, "claude", "permissions", in.claude_perm.c_str());
    if (!in.claude_effort.empty()) g_key_file_set_string(kf, "claude", "effort", in.claude_effort.c_str());
    if (!in.ollama_url.empty()) g_key_file_set_string(kf, "ollama", "url", in.ollama_url.c_str());
    if (!in.ollama_model.empty()) g_key_file_set_string(kf, "ollama", "model", in.ollama_model.c_str());
    if (!in.radiance_url.empty()) g_key_file_set_string(kf, "radiance", "url", in.radiance_url.c_str());
    if (!in.radiance_model.empty()) g_key_file_set_string(kf, "radiance", "model", in.radiance_model.c_str());
    if (!in.radiance_key.empty()) g_key_file_set_string(kf, "radiance", "key", in.radiance_key.c_str());
    if (!in.claude_voice_model.empty()) g_key_file_set_string(kf, "claude", "voice_model", in.claude_voice_model.c_str());
    if (in.voice_off == "1") g_key_file_set_string(kf, "claude", "voice_off", "1");
    if (in.voice_mode == "end") g_key_file_set_string(kf, "claude", "voice_mode", "end");
    if (!in.voice_pause.empty()) g_key_file_set_string(kf, "claude", "voice_pause", in.voice_pause.c_str());
    if (!in.claude_voice_lang.empty())  g_key_file_set_string(kf, "claude", "voice_language", in.claude_voice_lang.c_str());
    // the path column goes into paths.conf (pk), the rest stays in buttons.conf
    GKeyFile *pk = g_key_file_new();
    g_key_file_set_comment(pk, nullptr, nullptr,
                           " OpusFM: the path column (folder buttons, media and system folder colors).\n"
                           " Delete this file and it comes back with your own folders (~/.config/user-dirs.dirs).",
                           nullptr);
    if (in.path_rows > 0) g_key_file_set_integer(pk, "layout", "path_rows", in.path_rows);
    if (!in.media_fg.empty()) g_key_file_set_string(pk, "media", "fg", in.media_fg.c_str());
    if (!in.media_bg.empty()) g_key_file_set_string(pk, "media", "bg", in.media_bg.c_str());
    if (!in.sysdir_fg.empty()) g_key_file_set_string(pk, "sysdirs", "fg", in.sysdir_fg.c_str());
    if (!in.sysdir_bg.empty()) g_key_file_set_string(pk, "sysdirs", "bg", in.sysdir_bg.c_str());
    for (const auto &[key, o] : in.slots) {
        if (!o.any() && !in.owned) continue;
        if (key.first == kPathBank && !o.any()) continue;   // an empty row of the column: nothing to keep
        std::string g = "b" + std::to_string(key.first) + "." + std::to_string(key.second);
        write_override(key.first == kPathBank ? pk : kf, g, o);
    }
    for (const auto &[key, o] : in.hidden) {
        if (!o.any()) continue;
        std::string g = "h" + std::to_string(std::get<0>(key)) + "." + std::to_string(std::get<1>(key)) + "." +
                        std::to_string(std::get<2>(key));
        write_override(std::get<0>(key) == kPathBank ? pk : kf, g, o);
    }

    auto write = [&](GKeyFile *k, const std::string &file) {
        gsize len = 0;
        gchar *data = g_key_file_to_data(k, &len, nullptr);
        gchar *dir = g_path_get_dirname(file.c_str());
        g_mkdir_with_parents(dir, 0700);
        g_free(dir);
        GError *err = nullptr;
        bool ok = g_file_set_contents(file.c_str(), data, static_cast<gssize>(len), &err);
        g_free(data);
        if (!ok) {
            if (error && err) *error = err->message;
            if (err) g_error_free(err);
        }
        return ok;
    };
    bool ok = write(kf, path());
    ok = write(pk, paths_path()) && ok;
    g_key_file_free(kf);
    g_key_file_free(pk);
    return ok;
}

// ---- button sets ----
const Preset kPresets[3] = {{"simple", "Simple"}, {"author", "By Author"}, {"mine", "Custom"}};

namespace {
// The ready-made sets are made of the buttons of the author's set (look, keys, right click and all):
// {bank, slot} of the author's set per place, row by row; {-1, -1} = an empty place.
struct Src { int bank, slot; };
const std::vector<Src> kSimple = {
    {0, 0}, {0, 1}, {0, 2}, {0, 3}, {0, 4}, {0, 5}, {0, 6}, {0, 7},          // F2 … F9
    {0, 10}, {0, 11}, {0, 12}, {0, 13}, {0, 14}, {0, 15}, {0, 16}, {0, 47},  // selection, hidden, reload, parent, grid, undo
    {0, 20}, {0, 21}, {0, 22}, {0, 23}, {0, 24}, {0, 25}, {0, 26}, {0, 8},   // tabs, swap, mirror, sizes, find, fit
    {0, 60}, {0, 61}, {0, 40}, {0, 55}, {0, 30}, {0, 36}, {0, 59}, {0, 69},  // terminal, command line, zip, unpack …
};
std::string mine_path() {
    gchar *dir = g_path_get_dirname(path().c_str());
    gchar *p = g_build_filename(dir, "buttons-mine.conf", nullptr);
    std::string r = p;
    g_free(dir);
    g_free(p);
    return r;
}

bool build_set(const std::vector<std::vector<Src>> &banks, int rows, int cols, Config &out) {
    Config author;
    if (!load_default(author)) return false;
    out = Config{};
    out.owned = true;
    out.rows = rows;
    out.cols = cols;
    out.banks = static_cast<int>(banks.size());
    for (int b = 0; b < out.banks; ++b)
        for (int i = 0; i < static_cast<int>(banks[b].size()); ++i) {
            Src s = banks[b][i];
            Override o{};
            if (s.bank >= 0) {
                auto it = author.slots.find({s.bank, s.slot});
                if (it != author.slots.end()) o = it->second;
            }
            out.slots[{b, i}] = o;
        }
    return true;
}
}  // namespace

bool has_mine() { return g_file_test(mine_path().c_str(), G_FILE_TEST_EXISTS); }

bool load_preset(const std::string &id, Config &out) {
    bool ok = false;
    if (id == "simple") ok = build_set({kSimple}, 4, 8, out);
    else if (id == "author") ok = load_default(out);
    else if (id == "mine") {
        gchar *text = nullptr;
        if (g_file_get_contents(mine_path().c_str(), &text, nullptr, nullptr)) {
            out = Config{};
            ok = parse_text(text, out) && out.owned;
            out.preset_fonts = ok && std::strstr(text, "\nfonts=") != nullptr;   // kept since the sets have fonts
        }
        g_free(text);
    }
    if (!ok) return false;
    out.preset = id;
    if (id == "simple" || id == "author") {     // narrow Roboto Condensed (more text on a button, also on a small screen),
        const std::string px = id == "simple" ? "11px" : "12px";   // JetBrains Mono for code; the author's a bit bigger
        out.font_list = out.font_buttons = out.font_tabs = out.font_status = "Roboto Condensed, Medium " + px;
        out.font_code = "JetBrains Mono Semi-Bold " + px;   // a font not installed falls back to the system's
        out.preset_fonts = true;
    }
    return true;
}

void use_preset(Config &cur, const Config &set) {
    for (auto it = cur.slots.begin(); it != cur.slots.end();)
        it = it->first.first != kPathBank ? cur.slots.erase(it) : std::next(it);
    for (auto it = cur.hidden.begin(); it != cur.hidden.end();)
        it = std::get<0>(it->first) != kPathBank ? cur.hidden.erase(it) : std::next(it);
    for (const auto &[key, o] : set.slots)
        if (key.first != kPathBank) cur.slots[key] = o;
    for (const auto &[key, o] : set.hidden)
        if (std::get<0>(key) != kPathBank) cur.hidden[key] = o;
    cur.owned = true;
    cur.rows = set.rows;
    cur.cols = set.cols;
    cur.banks = set.banks;
    cur.preset = set.preset;
    if (set.preset == "author") cur.calc_font = "digital";   // the author's calculator display (DSEG, if installed)
    if (set.preset_fonts) {
        cur.font_list = set.font_list;
        cur.font_buttons = set.font_buttons;
        cur.font_tabs = set.font_tabs;
        cur.font_status = set.font_status;
        cur.font_code = set.font_code;
    }
}

bool save_mine(const Config &cur) {
    GKeyFile *kf = g_key_file_new();
    g_key_file_set_comment(kf, nullptr, nullptr, " OpusFM: your own button banks, kept when another button set was chosen "
                                                 "(Settings → Buttons → Button set → Custom brings them back).", nullptr);
    g_key_file_set_boolean(kf, "layout", "owned", TRUE);
    g_key_file_set_integer(kf, "layout", "rows", cur.rows);
    g_key_file_set_integer(kf, "layout", "cols", cur.cols);
    g_key_file_set_integer(kf, "layout", "banks", cur.banks);
    g_key_file_set_boolean(kf, "layout", "fonts", TRUE);   // the fonts below come back with Custom
    const std::pair<const char *, const std::string *> fonts[] = {{"font_list", &cur.font_list},
        {"font_buttons", &cur.font_buttons}, {"font_tabs", &cur.font_tabs}, {"font_status", &cur.font_status},
        {"font_code", &cur.font_code}};
    for (const auto &[k, v] : fonts) g_key_file_set_string(kf, "ui", k, v->c_str());
    for (const auto &[key, o] : cur.slots)
        if (key.first != kPathBank) write_override(kf, "b" + std::to_string(key.first) + "." + std::to_string(key.second), o);
    for (const auto &[key, o] : cur.hidden)
        if (std::get<0>(key) != kPathBank && o.any())
            write_override(kf, "h" + std::to_string(std::get<0>(key)) + "." + std::to_string(std::get<1>(key)) + "." +
                               std::to_string(std::get<2>(key)), o);
    gsize len = 0;
    gchar *data = g_key_file_to_data(kf, &len, nullptr);
    bool ok = g_file_set_contents(mine_path().c_str(), data, static_cast<gssize>(len), nullptr);
    g_free(data);
    g_key_file_free(kf);
    return ok;
}

} // namespace bcfg

