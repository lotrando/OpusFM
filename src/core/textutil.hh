// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// textutil – small text helpers used by several parts of OpusFM, written once here instead of a copy in each file.
#pragma once

#include <glib.h>

#include <string>

#include "sizefmt.hh"

namespace textutil {

// true when s ends with suffix ("photo.jpg" ends with ".jpg")
inline bool ends_with(const std::string &s, const std::string &suffix) {
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// lower case of the English letters A–Z only (file extensions, patterns); other characters stay as they are
inline std::string lower_ascii(const std::string &s) {
    char *l = g_ascii_strdown(s.c_str(), -1);
    std::string r = l;
    g_free(l);
    return r;
}

// "~" and "~/…" → the home folder; anything else (also "~name") stays as it is
inline std::string expand_home(const std::string &p) {
    if (p == "~") return g_get_home_dir();
    if (p.rfind("~/", 0) == 0) return std::string(g_get_home_dir()) + p.substr(1);
    return p;
}

// the extension of a file in lower case ("Song.FLAC" → "flac"); only the name after the last "/" counts,
// and a name starting with a dot (".bashrc") has none
inline std::string lower_ext(const std::string &path) {
    size_t slash = path.rfind('/');
    size_t start = slash == std::string::npos ? 0 : slash + 1;
    size_t dot = path.rfind('.');
    if (dot == std::string::npos || dot <= start) return "";
    return lower_ascii(path.substr(dot + 1));
}

// a size as text: "512 B", "1.2 MB" (see sizefmt.hh); a negative number counts as 0
inline std::string size_text(double bytes) {
    char *s = fmt_size(static_cast<guint64>(bytes < 0 ? 0 : bytes));
    std::string r = s;
    g_free(s);
    return r;
}

// a length of time in microseconds as a clock: "4:05", "1:02:03"; a negative time counts as 0
inline std::string clock_text(gint64 us) {
    long sec = static_cast<long>((us < 0 ? 0 : us) / G_USEC_PER_SEC);
    char b[32];
    if (sec >= 3600) g_snprintf(b, sizeof b, "%ld:%02ld:%02ld", sec / 3600, sec / 60 % 60, sec % 60);
    else g_snprintf(b, sizeof b, "%ld:%02ld", sec / 60, sec % 60);
    return b;
}

} // namespace textutil
