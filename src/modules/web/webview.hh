// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// webview – HTML pages shown live (WebKitGTK 6, optional: meson -Dwebkit=disabled builds without it).
// Links to the web open in the system browser; links inside the local files are followed in place.
#pragma once

#include <gtk/gtk.h>

#include <functional>
#include <string>
#include <vector>

class FilePanel;

namespace webview {

bool available();                                   // false: built without WebKitGTK
bool is_html(const std::string &path);              // by the file name (.html, .htm, .xhtml)

void open(GtkWindow *parent, const std::string &path);   // a window (Esc closes, F5 reloads, Ctrl +/-/0 zoom)

// A web browser as a tab of a lister: pk = "@web" or "@web:<address>" (FilePanel::chat_pk()).
// An address line with Back, Forward and Reload; every link stays in the tab. Ctrl+L = the address line,
// Ctrl+R = reload, Alt+Left / Alt+Right = back / forward.
constexpr const char *kPrefix = "@web";
bool is_web(const std::string &pk);
std::string pk_for(const std::string &address);     // "@web:" + the address ("" = an empty page)

// All web views share one session: cookies (logins) in ~/.local/share/opusfm/web/cookies.sqlite, the rest of
// the site data there too, the cache in ~/.cache/opusfm/web. clear_data deletes it all; done(ok) afterwards.
void clear_data(std::function<void(bool)> done);

// Blocking of ads: WebKit content blocker lists (JSON, the format of Safari / GNOME Web), downloaded once a day
// into ~/.local/share/opusfm/web/filters and compiled by WebKit. urls empty = EasyList (minimal).
constexpr const char *kDefaultFilter = "https://easylist-downloads.adblockplus.org/easylist_min_content_blocker.json";
void set_adblock(bool on, const std::vector<std::string> &urls);
std::string adblock_state();

// Force dark pages: every page gets inverted colours (pictures and videos inverted back), also pages without
// a dark mode of their own.
void set_force_dark(bool on);

// A magnet link clicked in a page: given to fn (main: to Transmission) instead of the system.
void on_magnet(std::function<void(const std::string &uri)> fn);                        // a line for Settings: how many lists are active, errors

// For the preview: an empty page widget (nullptr without WebKitGTK) and loading a file into it.
GtkWidget *widget();
GtkWidget *create(FilePanel *panel, const std::string &pk);   // the tab (nullptr without WebKitGTK)
// ready (optional) is called once the page has loaded (or failed), e.g. to show it only then.
void load(GtkWidget *w, const std::string &path, std::function<void()> ready = {});

}  // namespace webview
