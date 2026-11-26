// debuglog – a tiny trace written to ~/.config/opusfm/debug.log (OPUSFM_DEBUG=0 switches it off).
#pragma once

#include <glib.h>
#include <glib/gstdio.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>

inline void dlog(const char *fmt, ...) {
    static FILE *f = nullptr;
    static bool tried = false;
    if (!tried) {
        tried = true;
        const char *off = g_getenv("OPUSFM_DEBUG");
        if (!(off && off[0] == '0')) {
            gchar *dir = g_build_filename(g_get_user_config_dir(), "opusfm", nullptr);
            g_mkdir_with_parents(dir, 0700);
            gchar *path = g_build_filename(dir, "debug.log", nullptr);
            f = std::fopen(path, "w");
            g_free(path);
            g_free(dir);
        }
    }
    if (!f) return;
    std::fprintf(f, "%.3f ", g_get_monotonic_time() / 1e6);
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(f, fmt, ap);
    va_end(ap);
    std::fputc('\n', f);
    std::fflush(f);
}
