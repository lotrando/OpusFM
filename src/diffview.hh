// diffview – the differences of two text files (diff -u), coloured: added lines green, removed red.
#pragma once

#include <gtk/gtk.h>

#include <string>

namespace diffview {

void open(GtkWindow *parent, const std::string &a, const std::string &b);

}  // namespace diffview
