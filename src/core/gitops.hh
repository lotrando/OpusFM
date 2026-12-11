// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// gitops – Git on the folder of a lister: pull, push, commit (the selected files, or all changes), log and diff
// in a window. Runs `git` in the background; SSH passphrases are asked with opusfm-askpass (SSH_ASKPASS).
#pragma once

#include <gtk/gtk.h>

#include <functional>
#include <string>
#include <vector>

namespace gitops {

// `done` runs after the command (the lister reads the folder again).
void pull(GtkWindow *parent, const std::string &dir, std::function<void()> done);
void push(GtkWindow *parent, const std::string &dir, std::function<void()> done);
void commit(GtkWindow *parent, const std::string &dir, const std::vector<std::string> &files, std::function<void()> done);
void log(GtkWindow *parent, const std::string &dir);
// `git status` of the whole repository in a window.
void status(GtkWindow *parent, const std::string &dir);
void diff(GtkWindow *parent, const std::string &dir, const std::vector<std::string> &files);

// `git clone --progress url target` in the background. `progress(line)` gets the progress lines of git
// ("Receiving objects:  45% (1200/2650), 3.20 MiB | 1.10 MiB/s"); `done(ok, message)` at the end (message: what
// git wrote when it failed). `token` (may be empty): an HTTPS clone of GitHub gets it as a header for this one
// command only (it is not written into the repository's config). Returns a job id for cancel().
using Job = unsigned;
Job clone(const std::string &url, const std::string &target, const std::string &token,
          std::function<void(const std::string &)> progress, std::function<void(bool, const std::string &)> done);
void cancel(Job job);

// Run git with `args` in `dir` (no window): done(exit status, output).
void run(const std::string &dir, const std::vector<std::string> &args, std::function<void(int, const std::string &)> done);

}  // namespace gitops
