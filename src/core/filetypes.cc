// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "filetypes.hh"
#include "textutil.hh"

#include <glib.h>
#include <glib/gstdio.h>

#include <algorithm>
#include <cstdio>

namespace ftypes {

namespace {

struct MatchName { Match m; const char *id, *title; bool pattern; };
const MatchName kMatches[kMatchCount] = {
    {Match::Directory,  "directory",  "Directory",       false},
    {Match::File,       "file",       "Any file",        false},
    {Match::Executable, "executable", "Executable file", false},
    {Match::Symlink,    "symlink",    "Symbolic link",   false},
    {Match::Hidden,     "hidden",     "Hidden entry",    false},
    {Match::Extension,  "extension",  "Extension",       true},
    {Match::Glob,       "glob",       "Name mask",       true},
    {Match::Mime,       "mime",       "MIME type",       true},
};

const MatchName &entry_of(Match m) {
    for (const auto &e : kMatches)
        if (e.m == m) return e;
    return kMatches[0];
}

std::vector<std::string> tokens(const std::string &pattern) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : pattern) {
        if (c == ' ' || c == ',' || c == ';' || c == '\t') {
            if (!cur.empty()) out.push_back(cur);
            cur.clear();
        } else {
            cur += c;
        }
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

unsigned g_generation = 1;

} // namespace

const char *match_id(Match m) { return entry_of(m).id; }
const char *match_title(Match m) { return entry_of(m).title; }
bool needs_pattern(Match m) { return entry_of(m).pattern; }

bool parse_match(const std::string &id, Match &out) {
    for (const auto &e : kMatches)
        if (id == e.id) { out = e.m; return true; }
    return false;
}

Info info_from(GFileInfo *gi) {
    Info i;
    const char *n = g_file_info_get_name(gi);
    i.name = n ? n : "";
    i.is_dir = g_file_info_get_file_type(gi) == G_FILE_TYPE_DIRECTORY;
    i.is_link = g_file_info_get_is_symlink(gi);
    i.is_hidden = g_file_info_get_is_hidden(gi) || (!i.name.empty() && i.name[0] == '.' && i.name != "..");
    guint32 mode = g_file_info_get_attribute_uint32(gi, "unix::mode");
    i.is_exec = !i.is_dir && (mode & 0111) != 0;
    const char *ct = g_file_info_get_attribute_string(gi, "standard::fast-content-type");
    if (!ct) ct = g_file_info_get_content_type(gi);
    i.content_type = ct ? ct : "";
    return i;
}

Info classify(const std::string &path) {
    GFile *f = g_file_new_for_path(path.c_str());
    GFileInfo *gi = g_file_query_info(f,
        "standard::name,standard::type,standard::is-symlink,standard::is-hidden,"
        "standard::fast-content-type,unix::mode", G_FILE_QUERY_INFO_NONE, nullptr, nullptr);
    Info i;
    if (gi) {
        i = info_from(gi);
        g_object_unref(gi);
    } else {
        gchar *b = g_path_get_basename(path.c_str());
        i.name = b;
        g_free(b);
    }
    g_object_unref(f);
    return i;
}

bool matches(const Rule &r, const Info &i) {
    switch (r.match) {
    case Match::Directory:  return i.is_dir;
    case Match::File:       return !i.is_dir;
    case Match::Executable: return !i.is_dir && i.is_exec;
    case Match::Symlink:    return i.is_link;
    case Match::Hidden:     return i.is_hidden;
    case Match::Extension: {
        std::string name = textutil::lower_ascii(i.name);
        if (i.is_dir) return false;
        for (std::string t : tokens(r.pattern)) {
            t = textutil::lower_ascii(t);
            if (t.rfind("*.", 0) == 0) t = t.substr(2);
            else if (!t.empty() && t[0] == '.') t = t.substr(1);
            if (!t.empty() && name.size() > t.size() + 1 && textutil::ends_with(name, "." + t)) return true;
        }
        return false;
    }
    case Match::Glob: {
        std::string name = textutil::lower_ascii(i.name);
        for (const auto &t : tokens(r.pattern)) {
            GPatternSpec *ps = g_pattern_spec_new(textutil::lower_ascii(t).c_str());
            bool ok = g_pattern_spec_match_string(ps, name.c_str());
            g_pattern_spec_free(ps);
            if (ok) return true;
        }
        return false;
    }
    case Match::Mime: {
        if (i.content_type.empty()) return false;
        for (const auto &t : tokens(r.pattern)) {
            if (textutil::ends_with(t, "/*")) {
                if (i.content_type.compare(0, t.size() - 1, t, 0, t.size() - 1) == 0) return true;
            } else if (i.content_type == t || g_content_type_is_a(i.content_type.c_str(), t.c_str())) {
                return true;
            }
        }
        return false;
    }
    }
    return false;
}

int find_rule(const std::vector<Rule> &rules, const Info &i) {
    for (size_t k = 0; k < rules.size(); ++k)
        if (matches(rules[k], i)) return static_cast<int>(k);
    return -1;
}

std::vector<Rule> defaults() {
    // The author's own set (text colours only), in the colours of the default palette (Ash Gray, Dark Slate, Dark Sea Green).
    // The first rule that fits wins: links, dotfiles, hidden entries and folders first, the rest by name (A–Z).
    // Program code, configs and texts open in OpusFM's editor (@edit).
    return {
        {"Symbolic links",     Match::Symlink,    "", "rgb(151,173,185)", "", ""},
        {"Shell dotfiles",     Match::Glob,       ".bash_aliases .bash_logout .bash_profile .bashrc .inputrc .profile .xinitrc .xprofile .xresources .zprofile .zshenv .zshrc", "rgb(154,153,150)", "", "@edit"},
        {"Git files",          Match::Glob,       ".dockerignore .gitattributes .gitconfig .gitignore .gitkeep .gitmodules .mailmap", "rgb(154,153,150)", "", "@edit"},
        {"Tool dotfiles",      Match::Glob,       ".clang-format .clang-tidy .editorconfig .env .env.* .eslintrc* .htaccess .nanorc .npmrc .nvmrc .prettierrc* .tmux.conf .vimrc", "rgb(154,153,150)", "", "@edit"},
        {"Hidden",             Match::Hidden,     "", "rgb(154,153,150)", "", ""},
        {"Directories",        Match::Directory,  "", "rgb(151,173,185)", "", ""},
        {"Archive",            Match::Extension,  "7z bz2 gz lha lzh rar tar xz zip zst", "rgb(151,173,185)", "", ""},
        {"Audio",              Match::Extension,  "aac cue flac m3u8 m4a mp2 mp3 ogg opus wav", "rgb(194,203,188)", "", "@play"},
        {"C / C++",            Match::Extension,  "c cc cpp cxx h hh hpp hxx inl ino", "rgb(152,192,150)", "", "@edit"},
        {"C# / Swift",         Match::Extension,  "cs fs m mm swift vb", "rgb(152,192,150)", "", "@edit"},
        {"Config",             Match::Extension,  "cfg cnf conf config env ini properties", "rgb(190,186,150)", "", "@edit"},
        {"Containers",         Match::Glob,       "compose.yaml containerfile docker-compose.yml *.dockerfile dockerfile", "rgb(200,182,142)", "", "@edit"},
        {"Databases / tables", Match::Extension,  "csv sql sqlite3 tsv", "rgb(190,186,150)", "", "@edit"},
        {"Html",               Match::Extension,  "htm html xhtml", "rgb(153,184,160)", "", ""},
        {"Java / Kotlin",      Match::Extension,  "gradle groovy java kt kts scala", "rgb(152,192,150)", "", "@edit"},
        {"JavaScript",         Match::Extension,  "cjs js jsx mjs", "rgb(166,172,204)", "", "@edit"},
        {"JSON / YAML / TOML", Match::Extension,  "json json5 jsonc toml yaml yml", "rgb(190,186,150)", "", "@edit"},
        {"Make / CMake",       Match::Glob,       "*.cmake cmakelists.txt gnumakefile makefile *.mk", "rgb(200,182,142)", "", "@edit"},
        {"Manual pages",       Match::Extension,  "1 2 3 4 5 6 7 8", "rgb(198,198,186)", "", "@edit"},
        {"Markdown",           Match::Extension,  "markdown md mdx", "rgb(198,198,186)", "", "@markdown"},
        {"Meson / Ninja",      Match::Glob,       "meson.build meson.options meson_options.txt *.ninja", "rgb(200,182,142)", "", "@edit"},
        {"Other code",         Match::Extension,  "asm d dart erl ex exs glsl hs jl ml nim r s v vala", "rgb(152,192,150)", "", "@edit"},
        {"Other data",         Match::Extension,  "gql graphql lock proto", "rgb(190,186,150)", "", "@edit"},
        {"Other scripts",      Match::Extension,  "bat cmd nix ps1 vim", "rgb(152,185,176)", "", "@edit"},
        {"Packages",           Match::Glob,       "*.ebuild *.eclass pkgbuild *.spec", "rgb(200,182,142)", "", "@edit"},
        {"Patches",            Match::Extension,  "diff patch rej", "rgb(198,198,186)", "", "@edit"},
        {"Perl / Ruby / Lua",  Match::Extension,  "awk lua pl pm rb tcl", "rgb(152,185,176)", "", "@edit"},
        {"PHP",                Match::Extension,  "php phtml", "rgb(152,185,176)", "", "@edit"},
        {"Picture",            Match::Extension,  "bmp gif jpeg jpg png svg tiff webp", "rgb(151,173,185)", "", "@image"},
        {"Python",             Match::Extension,  "py pyi pyw", "rgb(152,185,176)", "", "@edit"},
        {"Rust / Go / Zig",    Match::Extension,  "go rs zig", "rgb(152,192,150)", "", "@edit"},
        {"Shell",              Match::Extension,  "bash csh fish ksh sh zsh", "rgb(152,185,176)", "", "@edit"},
        {"Styles",             Match::Extension,  "css less sass scss styl", "rgb(166,172,204)", "", "@edit"},
        {"Subtitles",          Match::Extension,  "ass srt ssa sub vtt", "", "", "@edit"},
        {"Systemd / desktop",  Match::Extension,  "desktop mount path service socket target timer", "rgb(190,186,150)", "", "@edit"},
        {"Templates",          Match::Extension,  "astro ejs erb hbs j2 jinja pug svelte twig vue", "rgb(166,172,204)", "", "@edit"},
        {"TeX",                Match::Extension,  "bib cls sty tex", "rgb(198,198,186)", "", "@edit"},
        {"Text",               Match::Extension,  "adoc log nfo org rst txt", "rgb(198,198,186)", "", "@edit"},
        {"Translations",       Match::Extension,  "po pot", "rgb(198,198,186)", "", "@edit"},
        {"TypeScript",         Match::Extension,  "cts mts ts tsx", "rgb(166,172,204)", "", "@edit"},
        {"Video",              Match::Extension,  "avi mkv mov mp4 webm", "rgb(150,183,187)", "", "@play"},
        {"XML",                Match::Extension,  "dtd plist xml xsd xsl xslt", "rgb(190,186,150)", "", "@edit"},
    };
}

std::string path() {
    if (const char *e = g_getenv("OPUSFM_FILETYPES"); e && *e) return e;
    gchar *p = g_build_filename(g_get_user_config_dir(), "opusfm", "filetypes.conf", nullptr);
    std::string s = p;
    g_free(p);
    return s;
}

namespace {

std::string get(GKeyFile *kf, const char *group, const char *key) {
    gchar *v = g_key_file_get_string(kf, group, key, nullptr);
    std::string s = v ? v : "";
    g_free(v);
    return s;
}

} // namespace

bool load(std::vector<Rule> &out) {
    GKeyFile *kf = g_key_file_new();
    if (!g_key_file_load_from_file(kf, path().c_str(), G_KEY_FILE_NONE, nullptr)) {
        g_key_file_free(kf);
        return false;
    }
    gsize n = 0;
    gchar **groups = g_key_file_get_groups(kf, &n);
    std::vector<std::pair<int, Rule>> found;
    for (gsize i = 0; i < n; ++i) {
        int num = 0;
        char tail = 0;
        if (std::sscanf(groups[i], "rule%d%c", &num, &tail) != 1) continue;
        Rule r;
        r.name = get(kf, groups[i], "name");
        if (!parse_match(get(kf, groups[i], "match"), r.match)) continue;
        r.pattern = get(kf, groups[i], "pattern");
        r.fg = get(kf, groups[i], "fg");
        r.bg = get(kf, groups[i], "bg");
        r.open = get(kf, groups[i], "open");
        found.emplace_back(num, std::move(r));
    }
    g_strfreev(groups);
    g_key_file_free(kf);
    std::stable_sort(found.begin(), found.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    out.clear();
    for (auto &p : found) out.push_back(std::move(p.second));
    return true;
}

bool save(const std::vector<Rule> &rules, std::string *error) {
    GKeyFile *kf = g_key_file_new();
    for (size_t i = 0; i < rules.size(); ++i) {
        const Rule &r = rules[i];
        char g[40];
        std::snprintf(g, sizeof g, "rule%03zu", i);
        g_key_file_set_string(kf, g, "name", r.name.c_str());
        g_key_file_set_string(kf, g, "match", match_id(r.match));
        if (!r.pattern.empty()) g_key_file_set_string(kf, g, "pattern", r.pattern.c_str());
        if (!r.fg.empty())      g_key_file_set_string(kf, g, "fg", r.fg.c_str());
        if (!r.bg.empty())      g_key_file_set_string(kf, g, "bg", r.bg.c_str());
        if (!r.open.empty())    g_key_file_set_string(kf, g, "open", r.open.c_str());
    }
    gsize len = 0;
    gchar *data = g_key_file_to_data(kf, &len, nullptr);
    g_key_file_free(kf);

    std::string file = path();
    gchar *dir = g_path_get_dirname(file.c_str());
    g_mkdir_with_parents(dir, 0700);
    g_free(dir);

    GError *err = nullptr;
    bool ok = g_file_set_contents(file.c_str(), data, static_cast<gssize>(len), &err);
    g_free(data);
    if (!ok) {
        if (error && err) *error = err->message;
        if (err) g_error_free(err);
    }
    return ok;
}

unsigned generation() { return g_generation; }
void bump_generation() { ++g_generation; }

} // namespace ftypes
