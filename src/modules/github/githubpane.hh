// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// githubpane – your GitHub repositories as a tab of a lister (the GitHub REST API, libsoup + json-glib):
// name, description, language, stars, last push; typing filters; Enter clones the repository into the folder of
// the other lister (SSH with your key, or HTTPS), or opens it there when it is already cloned.
#pragma once

#include <gtk/gtk.h>

#include <functional>
#include <string>

class FilePanel;

namespace githubpane {

constexpr const char *kPrefix = "@github";        // FilePanel::chat_pk() of a GitHub tab

bool available();
bool is_github(const std::string &pk);
GtkWidget *create(FilePanel *panel, const std::string &pk);

// The account: user name (public repositories without a token) and a token (all your repositories, private too);
// ssh = clone with git@github.com:… (your SSH key), otherwise https://.
void set_account(const std::string &user, const std::string &token, bool ssh);

// Every open GitHub tab loads your repositories again (after Publish: the new one is in the list).
void refresh_all();

// The sort bar's column widths ("lang,stars,updated,visibility"; "" = the defaults) and whether the descriptions
// show after the names; save is called when the user changes them.
void set_view(const std::string &widths, bool show_desc, std::function<void(const std::string &, bool)> save);

// F2 in the tab: changes the description of the selected repository on GitHub.
void describe_selected(FilePanel *tab);

// F8 in the tab: deletes the selected repository on GitHub (asks for its full name first).
void delete_selected(FilePanel *tab);

// A new, empty repository of the account (needs the token; for Publish); done(ok, ssh url, https url, message).
void create_repo(const std::string &name, bool priv, const std::string &description,
                 std::function<void(bool, const std::string &, const std::string &, const std::string &)> done);

// other_dir(tab) = the folder of the lister without the tab ("" = none); open_dir(tab, dir) shows a folder there.
void setup(std::function<std::string(FilePanel *tab)> other_dir, std::function<void(FilePanel *tab, const std::string &dir)> open_dir);

}  // namespace githubpane
