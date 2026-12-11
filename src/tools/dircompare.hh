// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// dircompare – compares the folders of the two listers, the subfolders too (in a thread).
// What differs is found by name, time and size (not by the contents): only on one side, newer, or the same time
// with another size. The result says which top-level entries of each side are to be selected (a folder is selected
// when something inside it is new or newer on that side), so that Copy (F5) brings the other side up to date.
#pragma once

#include <functional>
#include <set>
#include <string>
#include <vector>

namespace dircompare {

struct Result {
    std::set<std::string> left, right;        // the top-level names to select
    int only_l = 0, only_r = 0;               // entries only on one side (anywhere in the tree)
    int newer_l = 0, newer_r = 0;             // files newer on that side
    int size_only = 0;                        // the same time, another size
    int folders = 0;                          // folders compared
    std::string error;
};

// `left` / `right`: the folders; `top_l` / `top_r`: the names shown in the listers (hidden files as they are shown).
// `done` runs in the main thread.
void run(const std::string &left, const std::string &right, std::vector<std::string> top_l,
         std::vector<std::string> top_r, std::function<void(const Result &)> done);

}  // namespace dircompare
