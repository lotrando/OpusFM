// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "state.hh"

#include <glib.h>
#include <glib/gstdio.h>   // g_mkdir_with_parents

#include <algorithm>

namespace ostate {

namespace {

const char *kSides[2] = {"left", "right"};

std::vector<std::string> get_strings(GKeyFile *kf, const char *group, const char *key) {
    std::vector<std::string> out;
    gsize n = 0;
    gchar **v = g_key_file_get_string_list(kf, group, key, &n, nullptr);
    if (!v) return out;
    for (gsize i = 0; i < n; ++i) out.emplace_back(v[i]);
    g_strfreev(v);
    return out;
}

std::vector<int> get_ints(GKeyFile *kf, const char *group, const char *key) {
    std::vector<int> out;
    gsize n = 0;
    gint *v = g_key_file_get_integer_list(kf, group, key, &n, nullptr);
    if (!v) return out;
    out.assign(v, v + n);
    g_free(v);
    return out;
}

int get_int(GKeyFile *kf, const char *group, const char *key, int def) {
    GError *err = nullptr;
    int v = g_key_file_get_integer(kf, group, key, &err);
    if (err) { g_error_free(err); return def; }
    return v;
}

} // namespace

std::string path() {
    if (const char *e = g_getenv("OPUSFM_STATE"); e && *e) return e;
    gchar *p = g_build_filename(g_get_user_config_dir(), "opusfm", "state.conf", nullptr);
    std::string s = p;
    g_free(p);
    return s;
}

bool load(Data &out) {
    GKeyFile *kf = g_key_file_new();
    if (!g_key_file_load_from_file(kf, path().c_str(), G_KEY_FILE_NONE, nullptr)) {
        g_key_file_free(kf);
        return false;
    }

    GError *rerr = nullptr;
    gboolean rem = g_key_file_get_boolean(kf, "general", "remember", &rerr);
    if (rerr) g_error_free(rerr); else out.remember = rem;
    auto flag = [&](const char *key, bool &dst) {
        GError *e = nullptr;
        gboolean v = g_key_file_get_boolean(kf, "general", key, &e);
        if (e) g_error_free(e); else dst = v;
    };
    flag("show_clock", out.show_clock);
    flag("show_disk", out.show_disk);
    flag("show_ram", out.show_ram);
    flag("show_cpu", out.show_cpu);
    flag("show_kernel", out.show_kernel);
    if (!out.remember) { g_key_file_free(kf); return true; }

    out.width  = std::clamp(get_int(kf, "window", "width",  out.width),  300, 16000);
    out.height = std::clamp(get_int(kf, "window", "height", out.height), 200, 16000);
    GError *err = nullptr;
    gboolean max = g_key_file_get_boolean(kf, "window", "maximized", &err);
    if (err) g_error_free(err); else out.maximized = max;
    err = nullptr;
    double r = g_key_file_get_double(kf, "window", "ratio", &err);
    if (err) g_error_free(err); else out.ratio = std::clamp(r, 0.1, 0.9);
    out.active = get_int(kf, "window", "active", 0) == 1 ? 1 : 0;
    out.bank   = std::max(0, get_int(kf, "window", "bank", 0));
    if (gchar *v = g_key_file_get_string(kf, "window", "sort", nullptr)) { out.sort = v; g_free(v); }

    for (int i = 0; i < 2; ++i) {
        Side &s = out.side[i];
        s.tabs = get_strings(kf, kSides[i], "tabs");
        s.hidden = get_ints(kf, kSides[i], "hidden");
        s.hidden.resize(s.tabs.size(), 0);
        s.tab_columns = get_strings(kf, kSides[i], "tab_columns");
        for (auto &c : s.tab_columns) if (c == "-") c.clear();
        s.tab_columns.resize(s.tabs.size());
        s.tab_sort = get_strings(kf, kSides[i], "tab_sort");
        for (auto &c : s.tab_sort) if (c == "-") c.clear();
        s.tab_sort.resize(s.tabs.size());
        s.current = get_int(kf, kSides[i], "current", 0);
        if (s.current < 0 || s.current >= static_cast<int>(s.tabs.size())) s.current = 0;
        s.columns = get_ints(kf, kSides[i], "columns");
        if (s.columns.size() < 4 || s.columns.size() > 10) s.columns.clear();   // 4 = an older file (Name … Mode)
        for (int &w : s.columns) w = std::clamp(w, 0, 5000);
    }
    g_key_file_free(kf);
    return true;
}

bool save(const Data &in, std::string *error) {
    GKeyFile *kf = g_key_file_new();
    g_key_file_set_boolean(kf, "general", "remember", in.remember);
    g_key_file_set_boolean(kf, "general", "show_clock", in.show_clock);
    g_key_file_set_boolean(kf, "general", "show_disk", in.show_disk);
    g_key_file_set_boolean(kf, "general", "show_ram", in.show_ram);
    g_key_file_set_boolean(kf, "general", "show_cpu", in.show_cpu);
    g_key_file_set_boolean(kf, "general", "show_kernel", in.show_kernel);
    if (in.remember) {
        g_key_file_set_integer(kf, "window", "width", in.width);
        g_key_file_set_integer(kf, "window", "height", in.height);
        g_key_file_set_boolean(kf, "window", "maximized", in.maximized);
        g_key_file_set_double(kf, "window", "ratio", in.ratio);
        g_key_file_set_integer(kf, "window", "active", in.active);
        g_key_file_set_integer(kf, "window", "bank", in.bank);
        if (!in.sort.empty()) g_key_file_set_string(kf, "window", "sort", in.sort.c_str());
    }

    for (int i = 0; i < 2 && in.remember; ++i) {
        const Side &s = in.side[i];
        if (s.tabs.empty()) continue;
        std::vector<const gchar *> t;
        for (const auto &p : s.tabs) t.push_back(p.c_str());
        g_key_file_set_string_list(kf, kSides[i], "tabs", t.data(), t.size());
        g_key_file_set_integer_list(kf, kSides[i], "hidden", const_cast<gint *>(s.hidden.data()), s.hidden.size());
        bool own = false;
        for (const auto &c : s.tab_columns) own = own || !c.empty();
        if (own) {                                     // only when a tab has its own columns
            std::vector<std::string> keep;
            for (size_t k = 0; k < s.tabs.size(); ++k)
                keep.push_back(k < s.tab_columns.size() && !s.tab_columns[k].empty() ? s.tab_columns[k] : "-");
            std::vector<const gchar *> cv;
            for (const auto &c : keep) cv.push_back(c.c_str());
            g_key_file_set_string_list(kf, kSides[i], "tab_columns", cv.data(), cv.size());
        }
        bool sorted = false;
        for (const auto &c : s.tab_sort) sorted = sorted || !c.empty();
        if (sorted) {                                  // only when a tab is not sorted by name
            std::vector<std::string> keep;
            for (size_t k = 0; k < s.tabs.size(); ++k)
                keep.push_back(k < s.tab_sort.size() && !s.tab_sort[k].empty() ? s.tab_sort[k] : "-");
            std::vector<const gchar *> sv;
            for (const auto &c : keep) sv.push_back(c.c_str());
            g_key_file_set_string_list(kf, kSides[i], "tab_sort", sv.data(), sv.size());
        }
        g_key_file_set_integer(kf, kSides[i], "current", s.current);
        if (s.columns.size() >= 4 && s.columns.size() <= 10)
            g_key_file_set_integer_list(kf, kSides[i], "columns", const_cast<gint *>(s.columns.data()), s.columns.size());
    }

    gsize len = 0;
    gchar *data = g_key_file_to_data(kf, &len, nullptr);
    g_key_file_free(kf);

    std::string file = path();
    gchar *dir = g_path_get_dirname(file.c_str());
    g_mkdir_with_parents(dir, 0700);
    g_free(dir);

    GError *err = nullptr;
    // Atomic replace: a crash while saving must not leave a half-written file.
    bool ok = g_file_set_contents(file.c_str(), data, static_cast<gssize>(len), &err);
    g_free(data);
    if (!ok) {
        if (error && err) *error = err->message;
        if (err) g_error_free(err);
    }
    return ok;
}

} // namespace ostate
