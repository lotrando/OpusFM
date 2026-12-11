// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// dirsize – sizes of folders, fast: several threads walk the folders (fts, one stat per file, other file systems and
// virtual ones such as /proc are not entered). The caller (FilePanel) polls the counters and shows them in the Size column.
#pragma once

#include <glib.h>

#include <atomic>
#include <memory>
#include <string>
#include <vector>

namespace dirsize {

struct Measure {
    std::string dir;                                   // the folder that holds the entries
    std::vector<std::string> names;                    // entries to measure (names in `dir`)
    std::unique_ptr<std::atomic<guint64>[]> bytes, files;   // running totals per entry
    std::unique_ptr<std::atomic<bool>[]> done;                // entry finished
    std::unique_ptr<std::atomic<int>[]> pending;              // jobs left of an entry
    std::atomic<int> unfinished{0};
    std::atomic<bool> stop{false};
};

// Starts measuring; returns at once. Set `stop` to end it early.
std::shared_ptr<Measure> start(const std::string &dir, const std::vector<std::string> &names);

}  // namespace dirsize
