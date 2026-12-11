// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// shellcmd – the commands of the buttons and file types: a shell command template with placeholders
// ({f} {F} {a} {A} {p} {op} {Rs{question}{default}} …), run quietly, in a terminal or with a progress window.
#pragma once

#include "filepanel.hh"

#include <functional>
#include <string>
#include <vector>

namespace shellcmd {

// What the commands may do. Filled in by the application.
struct Env {
    std::function<FilePanel &()> active, other;
    std::function<FilePanel &(int)> side;                 // 0 = left, 1 = right
    std::function<void()> file_copy, file_move, file_delete, file_trash, make_dir, rename;
    std::function<void()> quit, switch_lister;
    std::function<void()> perms, find, dirsize, copy_as, move_as;                    // permissions / owner dialog, file search (optional)
    std::function<void()> new_tab, close_tab, next_tab, prev_tab, fit_columns, reset_columns;
    std::function<void(const std::string &, const std::string &)> info;   // title, text
    std::function<void(const std::string &path)> open_file;               // rule-aware "open" (optional)
    std::function<void(const std::string &name, bool started)> command_state;   // a started command runs / has ended (optional)
    // "tab: cmd": the command in a terminal tab of OpusFM (VTE); false = not possible (then an outside terminal)
    std::function<bool(const std::string &cmd, const std::string &workdir)> run_in_tab;
};

// An action that runs a shell command template with the {F} {f} {a} {A} ... placeholders. Returns an empty function and sets *why for unsupported placeholders.
std::function<void()> shell_action(const Env &env, const std::string &command,
                                   const std::string &terminal, std::string *why);

// Like shell_action, but the command always works on this one file ({f} {F} {a} {A} = `file`),
// whatever is selected in the lister. Used to open a file with its file type rule.
std::function<void()> shell_action_on(const Env &env, const std::string &command, const std::string &terminal,
                                      const std::string &file, std::string *why);

// A ready shell command with the progress window (it shows the "NN%" of the output); both listers are read again at the end.
// `fail_title`: what the message says when it fails, with only the lines of the output that start with "! " in it.
void run_progress(const Env &env, const std::string &cmd, const std::string &workdir, const std::string &name,
                  const std::string &fail_title = "");

} // namespace shellcmd
