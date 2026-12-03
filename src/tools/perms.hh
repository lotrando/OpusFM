// perms – change the mode (chmod) and the owner / group (chown) of the selected files.
#pragma once

#include <gtk/gtk.h>

#include <functional>
#include <string>
#include <vector>

namespace perms {

// `paths`: full paths of the selected entries. `done` runs after the change (reload the lister).
void open(GtkWindow *parent, const std::vector<std::string> &paths, std::function<void()> done);

}  // namespace perms
