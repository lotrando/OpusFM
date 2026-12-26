// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
//
// The tools of the agent in the Radiance tab: the model reads, searches and lists folders by itself; it writes,
// edits and runs commands after the user said yes. Each tool gives back text, also when it fails (the model reads
// what went wrong and tries otherwise). Relative paths are of the folder of the tab.
#pragma once

#include <gio/gio.h>

#include <string>

namespace agenttools {

struct Call { std::string id, name, args; };       // args: the JSON text the model wrote

const char *schema();                              // the tools for the request (a JSON array, the OpenAI API)
std::string system_prompt(const std::string &dir);
bool needs_ok(const std::string &name);            // write_file, edit_file, run_command
std::string short_args(const std::string &args);   // path=main.py, start_line=40

// What the user says yes to: a title and Pango markup (the lines of a new file, the diff of an edit, the command).
// error: it cannot be done (no such text in the file …): the model gets it without a question.
struct Preview { std::string title, markup, error; };
Preview preview(const Call &c, const std::string &dir);

// Does it (in a thread: it may search a big tree or run a command for two minutes; cancel stops it).
std::string run(const Call &c, const std::string &dir, GCancellable *cancel);

}  // namespace agenttools
