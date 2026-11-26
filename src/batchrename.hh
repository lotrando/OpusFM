// batchrename – rename the selected files at once: search / replace (plain or regular expression),
// a name template ({name}, {n} = counter) and a letter case, with a live preview of the result.
#pragma once

#include <gtk/gtk.h>

#include <functional>
#include <string>
#include <vector>

namespace batchrename {

// `dir`: directory of the files, `names`: their names (without path). `done` runs after renaming.
void open(GtkWindow *parent, const std::string &dir, const std::vector<std::string> &names, std::function<void()> done);

}  // namespace batchrename
