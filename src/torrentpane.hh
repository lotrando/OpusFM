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

// F8 in the tab: removes the selected torrents (asks: with or without the data).
void remove_selected(FilePanel *tab);

// Copy (F5) into the tab: adds the .torrent files (other files are skipped, with a message).
void add_files(FilePanel *tab, const std::vector<std::string> &paths, GtkWindow *parent);

}  // namespace torrentpane
