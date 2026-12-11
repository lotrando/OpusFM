// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// syntaxtheme – see syntaxtheme.hh.
#include "syntaxtheme.hh"

#include <gio/gio.h>
#include <glib/gstdio.h>
#ifdef HAVE_GTKSOURCEVIEW
#include <gtksourceview/gtksource.h>
#endif

#include <map>

namespace syntaxtheme {

namespace {
std::string g_choice;

std::string styles_dir() {
    return std::string(g_get_user_data_dir()) + "/gtksourceview-5/styles";
}

bool is_hex(const std::string &v) {
    if (v.size() != 7 || v[0] != '#') return false;
    for (size_t i = 1; i < 7; ++i)
        if (!g_ascii_isxdigit(v[i])) return false;
    return true;
}
}  // namespace

void set_choice(const std::string &id) { g_choice = id; }
const std::string &choice() { return g_choice; }

#ifdef HAVE_GTKSOURCEVIEW
// The schemes that come with OpusFM (One Dark) are in its data folder: added to the places GtkSourceView looks.
GtkSourceStyleSchemeManager *manager() {
    GtkSourceStyleSchemeManager *sm = gtk_source_style_scheme_manager_get_default();
    static bool added = false;
    if (!added) {
        added = true;
#ifdef OPUSFM_DOCDIR
        gtk_source_style_scheme_manager_append_search_path(sm, OPUSFM_DOCDIR "/styles");
#endif
        gtk_source_style_scheme_manager_append_search_path(sm, "/usr/share/opusfm/styles");
    }
    return sm;
}
#endif

std::vector<std::pair<std::string, std::string>> schemes() {
    std::vector<std::pair<std::string, std::string>> out;
#ifdef HAVE_GTKSOURCEVIEW
    GtkSourceStyleSchemeManager *sm = manager();
    gtk_source_style_scheme_manager_force_rescan(sm);   // an imported scheme appears at once
    for (const gchar *const *ids = gtk_source_style_scheme_manager_get_scheme_ids(sm); ids && *ids; ++ids)
        if (GtkSourceStyleScheme *s = gtk_source_style_scheme_manager_get_scheme(sm, *ids))
            out.emplace_back(*ids, gtk_source_style_scheme_get_name(s));
#endif
    return out;
}

#ifdef HAVE_GTKSOURCEVIEW
GtkSourceStyleScheme *scheme(bool dark) {
    GtkSourceStyleSchemeManager *sm = manager();
    GtkSourceStyleScheme *s = g_choice.empty() ? nullptr : gtk_source_style_scheme_manager_get_scheme(sm, g_choice.c_str());
    if (!s) s = gtk_source_style_scheme_manager_get_scheme(sm, dark ? "Adwaita-dark" : "Adwaita");
    if (!s) s = gtk_source_style_scheme_manager_get_scheme(sm, dark ? "classic-dark" : "classic");
    return s;
}
#endif

bool import_palette(const std::string &path, std::string &err) {
    gchar *text = nullptr;
    if (!g_file_get_contents(path.c_str(), &text, nullptr, nullptr)) { err = "The file could not be read."; return false; }
    std::map<std::string, std::string> c;                // name -> #rrggbb
    gchar **lines = g_strsplit(text, "\n", -1);
    g_free(text);
    for (gchar **l = lines; *l; ++l) {
        std::string s = g_strstrip(*l);
        if (s.rfind("export ", 0) == 0) s = s.substr(7);
        if (s.empty() || s[0] == '#') continue;
        size_t sep = s.find_first_of("= \t:");
        if (sep == std::string::npos) continue;
        std::string name = s.substr(0, sep), val = s.substr(sep + 1);
        size_t h = val.find('#');
        if (h == std::string::npos || h + 7 > val.size()) continue;
        val = val.substr(h, 7);
        for (char &ch : name) ch = g_ascii_tolower(ch);
        if (is_hex(val)) c[name] = val;
    }
    g_strfreev(lines);
    auto get = [&](const char *n, const char *fb) { auto it = c.find(n); return it != c.end() ? it->second : std::string(fb); };
    if (!c.count("color1") && !c.count("foreground")) {
        err = "No colors found (expected lines like  color1=\"#f38ba8\"  or  foreground=#abb2bf).";
        return false;
    }
    std::string bg = get("background", get("color0", "#1e1e1e").c_str());
    std::string fg = get("foreground", get("color7", "#d0d0d0").c_str());
    std::string xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<!-- Made by OpusFM from a terminal palette -->\n"
        "<style-scheme id=\"" + std::string(kTerminalId) + "\" name=\"OpusFM: terminal colors\" version=\"1.0\">\n"
        "  <author>OpusFM</author>\n"
        "  <description>The colors of the terminal palette</description>\n"
        "  <color name=\"bg\" value=\"" + bg + "\"/>\n"
        "  <color name=\"fg\" value=\"" + fg + "\"/>\n"
        "  <color name=\"cursor\" value=\"" + get("cursor", fg.c_str()) + "\"/>\n";
    for (int i = 0; i < 16; ++i) {
        std::string n = "color" + std::to_string(i);
        const char *fb[16] = {"#1e1e1e", "#e06c75", "#98c379", "#e5c07b", "#61afef", "#c678dd", "#56b6c2", "#abb2bf",
                              "#5c6370", "#e06c75", "#98c379", "#e5c07b", "#61afef", "#c678dd", "#56b6c2", "#ffffff"};
        xml += "  <color name=\"" + n + "\" value=\"" + get(n.c_str(), fb[i]) + "\"/>\n";
    }
    xml +=
        "  <style name=\"text\" foreground=\"fg\" background=\"bg\"/>\n"
        "  <style name=\"cursor\" foreground=\"cursor\"/>\n"
        "  <style name=\"selection\" foreground=\"bg\" background=\"color4\"/>\n"
        "  <style name=\"current-line\" background=\"color0\"/>\n"
        "  <style name=\"line-numbers\" foreground=\"color8\" background=\"bg\"/>\n"
        "  <style name=\"current-line-number\" foreground=\"color3\" background=\"color0\"/>\n"
        "  <style name=\"bracket-match\" foreground=\"bg\" background=\"color6\" bold=\"true\"/>\n"
        "  <style name=\"search-match\" foreground=\"bg\" background=\"color3\"/>\n"
        "  <style name=\"draw-spaces\" foreground=\"color8\"/>\n"
        "  <style name=\"def:comment\" foreground=\"color8\" italic=\"true\"/>\n"
        "  <style name=\"def:shebang\" foreground=\"color8\" bold=\"true\"/>\n"
        "  <style name=\"def:doc-comment-element\" foreground=\"color8\" bold=\"true\"/>\n"
        "  <style name=\"def:constant\" foreground=\"color6\"/>\n"
        "  <style name=\"def:special-char\" foreground=\"color6\"/>\n"
        "  <style name=\"def:string\" foreground=\"color2\"/>\n"
        "  <style name=\"def:character\" foreground=\"color2\"/>\n"
        "  <style name=\"def:number\" foreground=\"color3\"/>\n"
        "  <style name=\"def:boolean\" foreground=\"color3\"/>\n"
        "  <style name=\"def:floating-point\" foreground=\"color3\"/>\n"
        "  <style name=\"def:keyword\" foreground=\"color5\" bold=\"true\"/>\n"
        "  <style name=\"def:statement\" foreground=\"color5\"/>\n"
        "  <style name=\"def:builtin\" foreground=\"color6\"/>\n"
        "  <style name=\"def:type\" foreground=\"color4\"/>\n"
        "  <style name=\"def:identifier\" foreground=\"color4\"/>\n"
        "  <style name=\"def:function\" foreground=\"color4\"/>\n"
        "  <style name=\"def:preprocessor\" foreground=\"color1\"/>\n"
        "  <style name=\"def:error\" foreground=\"color1\" underline=\"error\"/>\n"
        "  <style name=\"def:warning\" foreground=\"color3\"/>\n"
        "  <style name=\"def:note\" foreground=\"bg\" background=\"color3\" bold=\"true\"/>\n"
        "  <style name=\"def:emphasis\" italic=\"true\"/>\n"
        "  <style name=\"def:strong-emphasis\" bold=\"true\"/>\n"
        "  <style name=\"def:heading\" foreground=\"color4\" bold=\"true\"/>\n"
        "  <style name=\"def:link-text\" foreground=\"color6\"/>\n"
        "  <style name=\"def:net-address\" foreground=\"color6\" underline=\"single\"/>\n"
        "  <style name=\"def:inline-code\" foreground=\"color2\"/>\n"
        "  <style name=\"diff:added-line\" foreground=\"color2\"/>\n"
        "  <style name=\"diff:removed-line\" foreground=\"color1\"/>\n"
        "  <style name=\"diff:location\" foreground=\"color4\" bold=\"true\"/>\n"
        "</style-scheme>\n";
    std::string dir = styles_dir();
    if (g_mkdir_with_parents(dir.c_str(), 0755) != 0) { err = "The folder " + dir + " could not be made."; return false; }
    GError *e = nullptr;
    if (!g_file_set_contents((dir + "/" + kTerminalId + ".xml").c_str(), xml.c_str(), -1, &e)) {
        err = e ? e->message : "write failed";
        if (e) g_error_free(e);
        return false;
    }
    return true;
}

}  // namespace syntaxtheme
