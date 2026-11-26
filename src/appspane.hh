// appspane – the installed applications (.desktop files) as a tab of a lister: icons, categories as folders,
// Enter / double click starts an application, Copy (F5) into the tab opens the files selected in the other lister
// with the application under the cursor ("open with", but you see where they go).
#pragma once

#include <gtk/gtk.h>

#include <string>
#include <vector>

class FilePanel;

namespace appspane {

constexpr const char *kPrefix = "@apps";          // FilePanel::chat_pk() of an applications tab ("@apps/Graphics" …)

bool is_apps(const std::string &pk);
GtkWidget *create(FilePanel *panel, const std::string &pk);   // pk = "@apps" or "@apps/<category>"
void open_files(FilePanel *apps, const std::vector<std::string> &paths, GtkWindow *parent);

}  // namespace appspane
