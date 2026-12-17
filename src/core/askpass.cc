// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// askpass – see askpass.hh.
#include "askpass.hh"

#include <glib.h>

namespace askpass {

std::string program() {
    std::string path;
    if (gchar *found = g_find_program_in_path("opusfm-askpass")) {
        path = found;
        g_free(found);
    } else if (gchar *exe = g_file_read_link("/proc/self/exe", nullptr)) {
        gchar *dir = g_path_get_dirname(exe);
        gchar *beside = g_build_filename(dir, "opusfm-askpass", nullptr);
        if (g_file_test(beside, G_FILE_TEST_IS_EXECUTABLE)) path = beside;
        g_free(beside);
        g_free(dir);
        g_free(exe);
    }
    return path;
}

}  // namespace askpass
