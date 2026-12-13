// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// fileops – file operations (copy, move, delete, trash, rename, mkdir).
//
// Copy/move/delete run in a worker thread with a progress window, a Cancel
// button and interactive prompts (overwrite? skip on error?).
#pragma once

#include <memory>
#include <utility>
#include <gtk/gtk.h>
#include <functional>
#include <string>
#include <vector>

namespace fileops {

enum class Kind { Copy, Move, Delete, Trash };

// Asks for confirmation, then runs the job in the background.
// Takes ownership of the references in `sources`; `dest_dir` is borrowed
// (needed for Copy/Move only). `on_finished` runs on the main thread.
void start(Kind kind, std::vector<GFile *> sources, GFile *dest_dir,
           GtkWindow *parent, std::function<void()> on_finished = {});

// Copies one file or folder under a new name (Copy As); no confirmation, the name question was it. Borrows `src`
// and `dest_dir`. The target may be the same folder (a duplicate) as long as the name differs.
// kind = Kind::Move: Move As (the original is gone afterwards; in the same folder it is a rename).
void copy_as(GFile *src, const std::string &new_name, GFile *dest_dir, GtkWindow *parent,
             std::function<void()> on_finished = {}, Kind kind = Kind::Copy);

// Both borrow their GFile arguments.
void make_directory(GFile *parent_dir, GtkWindow *parent, std::function<void()> on_done = {});
void rename_file(GFile *file, GtkWindow *parent, std::function<void(const std::string &new_name)> on_done = {});
// Several files one by one ("Rename (2 of 3)"): Enter renames and goes on, Cancel ends; `on_done` after each.
void rename_files(const std::vector<GFile *> &files, GtkWindow *parent, std::function<void(const std::string &new_name)> on_done = {});

// Called (from an idle callback) after any dialog of this module has closed,
// so the application can put keyboard focus back where it belongs.
void set_dialog_closed_hook(std::function<void()> hook);
// After a rename (F2): the file as it was and as it is (the listers inside a renamed folder go along)
void set_renamed_hook(std::function<void(GFile *before, GFile *after)> hook);

// The letters buttons (abc, ABC …) switched on for a row of files: mode of the button, part of the name; in their order.
using NameOps = std::vector<std::pair<int, int>>;

// Asks for a line of text; `cb` runs only when the user confirms a non-empty answer (allow_empty: also an empty one).
void prompt_text(GtkWindow *parent, const char *title, const char *prompt, const char *initial,
                 std::function<void(const std::string &)> cb, bool allow_empty = false,
                 const std::string &history = "",    // history: remembers the answers (↑ ↓, ▾); "" = no
                 std::shared_ptr<NameOps> ops = nullptr);   // a row of file names: shared by its questions

// Settings → General: spaces typed into a file name become underscores (new file / folder, rename, copy as, move as).
void set_underscores(bool on);
bool underscores();

// The remembered answers of a question (newest first, as prompt_text's `history` keeps them) / remember one more.
std::vector<std::string> history_load(const std::string &key);
void history_save(const std::string &key, const std::string &answer);

// A message with an icon of its kind (Auto: told by the words of `title`: "Cannot …" = Error …); `mono`: the detail
// is the output of a program (git …) in a monospace font.
enum class MsgKind { Auto, Info, Success, Warning, Error };
void show_message(GtkWindow *parent, const std::string &title, const std::string &detail,
                  MsgKind kind = MsgKind::Auto, bool mono = false);

// A question in the common dialog look (for the viewers): `wtitle` in the title bar, `question` in the window,
// the buttons at the bottom right. `cb` gets the index of the chosen button (Esc / ✕ = `cancel_idx`).
void ask(GtkWindow *parent, const std::string &wtitle, const std::string &question,
         const std::vector<std::string> &buttons, int cancel_idx, int default_idx, std::function<void(int)> cb);

// The same look with a widget of the caller in the window (e.g. choices of a button: {Rc{…}{…}} of shellcmd).
void ask_with(GtkWindow *parent, const std::string &wtitle, const std::string &question, GtkWidget *body,
              const std::vector<std::string> &buttons, int cancel_idx, int default_idx, std::function<void(int)> cb);

} // namespace fileops
