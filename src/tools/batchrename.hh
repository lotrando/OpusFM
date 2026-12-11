// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// batchrename – rename the selected files at once (also F2 with more than one selected), like Total Commander's
// Multi-Rename Tool: a name mask and an extension mask ([N] [N5-] [N1--4] [N5,8] [E] [C] [C1+1:2] [P] [G] [Y] [M] [D]
// [h] [m] [s]; the old {name} {n} too), search / replace (plain, with * ? wildcards, or a regular expression) and a
// letter case, with a live preview of the names before and after side by side.
#pragma once

#include <gtk/gtk.h>

#include <functional>
#include <string>
#include <vector>

namespace batchrename {

// `dir`: directory of the files, `names`: their names (without path). `done` runs after renaming.
void open(GtkWindow *parent, const std::string &dir, const std::vector<std::string> &names, std::function<void()> done);

}  // namespace batchrename
