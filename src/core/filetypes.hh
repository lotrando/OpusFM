// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// filetypes – rules that decide how an entry of a lister looks (row colours) and
// what opens it. Kept in ~/.config/opusfm/filetypes.conf ($OPUSFM_FILETYPES
// overrides the path). The rules are tried from the top; the first one that matches wins.
//
//     [rule003]
//     name    = Images
//     match   = extension        directory file executable symlink hidden extension glob mime
//     pattern = jpg png webp     (extension / glob / mime only; separated by space or comma)
//     fg      = #ffffff          text colour of the whole row   (absent = theme default)
//     bg      = rgba(98,160,234,0.2)
//     open    = feh {F}          command that opens it; absent = the system's default program
//                                (placeholders as in the button editor: {f} {F} {a} {A} ...)
#pragma once

#include <gio/gio.h>

#include <string>
#include <vector>

namespace ftypes {

enum class Match { Directory, File, Executable, Symlink, Hidden, Extension, Glob, Mime };

const char *match_id(Match m);                       // "extension", ...
const char *match_title(Match m);                    // "Extension", "MIME type", ...
bool parse_match(const std::string &id, Match &out);
bool needs_pattern(Match m);                         // Extension, Glob, Mime
constexpr int kMatchCount = 8;

struct Rule {
    std::string name;
    Match match = Match::Extension;
    std::string pattern;
    std::string fg, bg;           // CSS colours, "" = unchanged
    std::string open;             // "" = the system's default program
};

// What the rules look at.
struct Info {
    std::string name, content_type;
    bool is_dir = false, is_link = false, is_hidden = false, is_exec = false;
};

Info info_from(GFileInfo *info);                     // needs standard::name, ::type, ::is-symlink,
                                                     // ::is-hidden, ::fast-content-type, unix::mode
Info classify(const std::string &path);              // queries the file itself

bool matches(const Rule &r, const Info &i);
int find_rule(const std::vector<Rule> &rules, const Info &i);   // -1 = none

std::vector<Rule> defaults();

std::string path();
bool load(std::vector<Rule> &out);                   // false: no file / unreadable
bool save(const std::vector<Rule> &rules, std::string *error = nullptr);

// Bumped whenever the active rules change (cached row classifications become stale).
unsigned generation();
void bump_generation();

} // namespace ftypes
