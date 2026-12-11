// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// torrentpane – the torrents of a Transmission daemon as a tab of a lister (its RPC over HTTP, JSON).
// The list (name, progress, speeds, time left) refreshes every 2 s; Space pauses / resumes, Delete removes,
// Enter shows the download folder in the other lister; Copy (F5) of .torrent files into the tab adds them.
// Built only with libsoup-3.0 + json-glib-1.0 (meson option "torrent"); otherwise available() is false.
#pragma once

#include <gtk/gtk.h>

#include <functional>
#include <string>
#include <vector>

class FilePanel;

namespace torrentpane {

constexpr const char *kPrefix = "@torrents";      // FilePanel::chat_pk() of a torrents tab

bool available();
bool is_torrents(const std::string &pk);
GtkWidget *create(FilePanel *panel, const std::string &pk);

// Where the daemon is: the address (http://localhost:9091 = default; without a path /transmission/rpc is added),
// user and password.
void set_server(const std::string &url, const std::string &user, const std::string &password);

// Reads the address and the password again (the keyring may have been locked when OpusFM started): called by the
// Reload button of the tab and after a refused password (401).
void on_reconnect(std::function<void()> fn);

// Enter on a torrent: `open_dir(tab, folder)` shows its folder (main: in the lister without the tab).
void setup(std::function<void(FilePanel *tab, const std::string &dir)> open_dir);

// The order of the list: "name" (default), "added", "progress", "speed", "size"; `save` is called when the user
// picks another one in the tab (main keeps it in buttons.conf).
void set_sort(const std::string &order, std::function<void(const std::string &)> save);

// The widths of the columns after Name ("170,140,150,160"; "" = the defaults); `save` gets them when a column is
// dragged wider / narrower or fitted (main keeps them in buttons.conf).
void set_columns(const std::string &widths, std::function<void(const std::string &)> save);
// Fit Columns / Columns: reset on a Torrents tab; false = `tab` is not one (the lister's own columns then).
bool fit_columns(FilePanel *tab);
bool reset_columns(FilePanel *tab);

// The progress of the torrents (Settings → Services → Torrents): "" a bar under the name (two lines), "1" a small
// circle before the name, "none" nothing; the last two give one line per torrent, as high as a row of the lister.
// Applies at once to the open tabs too.
void set_progress(const std::string &mode);

// F8 in the tab: removes the selected torrents (asks: with or without the data).
void remove_selected(FilePanel *tab);

// Copy (F5) into the tab: adds the .torrent files (other files are skipped, with a message).
void add_files(FilePanel *tab, const std::vector<std::string> &paths, GtkWindow *parent);

// A magnet link, the address of a .torrent or a .torrent file to the daemon, without a tab: a window with its files
// to choose from (`parent` null = OpusFM has no window), then done(ok, message) on the main thread; message "" =
// nothing to say (cancelled). The torrents tab shows it with its next refresh.
void add_link(const std::string &link, GtkWindow *parent, std::function<void(bool ok, const std::string &msg)> done);

// All of it, waiting for the answer (opusfm "magnet:…" where no window can be shown).
bool add_link_sync(const std::string &link, std::string *msg);

}  // namespace torrentpane
