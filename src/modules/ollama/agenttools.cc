// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "agenttools.hh"

#ifdef HAVE_OLLAMA

#include <json-glib/json-glib.h>

#include <glib/gstdio.h>
#include <sys/utsname.h>

#include <algorithm>
#include <csignal>
#include <cstring>
#include <ctime>
#include <functional>
#include <vector>

namespace agenttools {

namespace {

constexpr size_t kMaxOutput = 12000;               // characters of one tool for the model (the rest is cut)
constexpr int kCommandSecs = 120;
constexpr gint64 kSearchSecs = 30;
constexpr gsize kMaxRead = 50 * 1024 * 1024;       // a bigger file is not read as text
const char *const kSkip[] = {".git", "node_modules", "__pycache__", ".venv", "venv", ".cache"};

// ---- the arguments the model wrote ----
struct Args {
    JsonParser *p = json_parser_new();
    JsonObject *o = nullptr;
    std::string err;
    explicit Args(const std::string &text) {
        GError *e = nullptr;
        std::string t = text.find_first_not_of(" \n\t\r") == std::string::npos ? "{}" : text;
        if (!json_parser_load_from_data(p, t.c_str(), -1, &e))
            err = std::string("The arguments are not valid JSON: ") + (e ? e->message : "?");
        else if (!JSON_NODE_HOLDS_OBJECT(json_parser_get_root(p)))
            err = "The arguments are not a JSON object.";
        else
            o = json_node_get_object(json_parser_get_root(p));
        g_clear_error(&e);
    }
    ~Args() { g_object_unref(p); }
    Args(const Args &) = delete;
    Args &operator=(const Args &) = delete;
    bool has(const char *k) const {
        return o && json_object_has_member(o, k) && JSON_NODE_HOLDS_VALUE(json_object_get_member(o, k));
    }
    std::string str(const char *k, const std::string &def = "") const {
        if (!has(k)) return def;
        JsonNode *n = json_object_get_member(o, k);
        GType t = json_node_get_value_type(n);
        if (t == G_TYPE_STRING) return json_node_get_string(n);
        if (t == G_TYPE_INT64) return std::to_string(json_node_get_int(n));
        if (t == G_TYPE_DOUBLE) return std::to_string(static_cast<gint64>(json_node_get_double(n)));
        if (t == G_TYPE_BOOLEAN) return json_node_get_boolean(n) ? "true" : "false";
        return def;
    }
    gint64 num(const char *k, gint64 def) const {
        if (!has(k)) return def;
        JsonNode *n = json_object_get_member(o, k);
        GType t = json_node_get_value_type(n);
        if (t == G_TYPE_INT64) return json_node_get_int(n);
        if (t == G_TYPE_DOUBLE) return static_cast<gint64>(json_node_get_double(n));
        if (t == G_TYPE_STRING) return g_ascii_strtoll(json_node_get_string(n), nullptr, 10) ?: def;
        return def;
    }
};

// ---- paths, text ----
std::string resolve(const std::string &dir, std::string p) {
    if (p.empty()) p = ".";
    if (p == "~" || p.rfind("~/", 0) == 0) p = std::string(g_get_home_dir()) + p.substr(1);
    gchar *c = g_canonicalize_filename(p.c_str(), dir.c_str());
    std::string out = c;
    g_free(c);
    return out;
}

std::string nice(const std::string &dir, const std::string &path) {   // inside the folder of the tab: relative
    if (path == dir) return ".";
    std::string d = dir == "/" ? dir : dir + "/";
    return path.rfind(d, 0) == 0 ? path.substr(d.size()) : path;
}

std::string valid(const char *data, gssize len) {
    gchar *v = g_utf8_make_valid(data, len);
    std::string out = v;
    g_free(v);
    return out;
}

std::string cut_chars(const std::string &s, size_t n) {   // at most n characters (not bytes)
    if (static_cast<size_t>(g_utf8_strlen(s.c_str(), -1)) <= n) return s;
    const char *end = g_utf8_offset_to_pointer(s.c_str(), static_cast<glong>(n));
    return std::string(s.c_str(), end) + "…";
}

std::string clip(const std::string &t, size_t limit = kMaxOutput) {
    if (t.size() <= limit) return t;
    size_t n = limit;
    while (n > 0 && (static_cast<unsigned char>(t[n]) & 0xC0) == 0x80) --n;
    return t.substr(0, n) + "\n… [cut, " + std::to_string(t.size()) + " bytes in all]";
}

std::string esc(const std::string &s) {
    gchar *e = g_markup_escape_text(s.c_str(), -1);
    std::string out = e;
    g_free(e);
    return out;
}

std::string human(gint64 n) {
    const char *u[] = {"B", "kB", "MB", "GB", "TB"};
    double d = static_cast<double>(n);
    int i = 0;
    while (d >= 1024 && i < 4) { d /= 1024; ++i; }
    char buf[32];
    g_snprintf(buf, sizeof buf, i == 0 ? "%.0f %s" : "%.1f %s", d, u[i]);
    return buf;
}

std::vector<std::string> lines_of(const std::string &t, bool strip = true) {
    std::vector<std::string> out;
    size_t a = 0;
    while (a < t.size()) {
        size_t nl = t.find('\n', a);
        if (nl == std::string::npos) nl = t.size();
        std::string l = t.substr(a, nl - a);
        while (!l.empty() && (l.back() == '\r' || (strip && (l.back() == ' ' || l.back() == '\t')))) l.pop_back();
        out.push_back(std::move(l));
        a = nl + 1;
    }
    return out;
}

bool binary(const char *data, gsize len) { return memchr(data, 0, std::min<gsize>(len, 4096)) != nullptr; }

bool read_text(const std::string &path, std::string &out, std::string &err) {
    GStatBuf st;
    if (g_stat(path.c_str(), &st) != 0) { err = "No such file: " + path; return false; }
    if (S_ISDIR(st.st_mode)) { err = path + " is a folder (list_dir shows it)."; return false; }
    if (static_cast<gsize>(st.st_size) > kMaxRead) { err = path + " is too big to read as text (" + human(st.st_size) + ")."; return false; }
    gchar *data = nullptr;
    gsize len = 0;
    GError *e = nullptr;
    if (!g_file_get_contents(path.c_str(), &data, &len, &e)) {
        err = std::string("Error: ") + (e ? e->message : "cannot read it");
        g_clear_error(&e);
        return false;
    }
    if (binary(data, len)) {
        g_free(data);
        err = path + " is a binary file, not text.";
        return false;
    }
    out = valid(data, static_cast<gssize>(len));
    g_free(data);
    return true;
}

bool write_text(const std::string &path, const std::string &text, std::string &err) {
    gchar *parent = g_path_get_dirname(path.c_str());
    g_mkdir_with_parents(parent, 0755);
    g_free(parent);
    FILE *f = g_fopen(path.c_str(), "wb");         // in place: the rights and links of the file stay
    if (!f) { err = "Error: cannot write " + path + ": " + g_strerror(errno); return false; }
    bool ok = fwrite(text.data(), 1, text.size(), f) == text.size();
    ok = fclose(f) == 0 && ok;
    if (!ok) err = "Error: writing " + path + " failed: " + g_strerror(errno);
    return ok;
}

// All files under a folder (or the one file): sorted, without kSkip, not into linked folders. f false: enough.
bool walk(const std::string &path, GCancellable *c, const std::function<bool(const std::string &)> &f, bool top = true) {
    GStatBuf st;
    if ((top ? g_stat(path.c_str(), &st) : g_lstat(path.c_str(), &st)) != 0) return true;
    if (S_ISREG(st.st_mode)) return f(path);
    if (!S_ISDIR(st.st_mode)) return true;
    GDir *d = g_dir_open(path.c_str(), 0, nullptr);
    if (!d) return true;
    std::vector<std::string> names;
    while (const char *n = g_dir_read_name(d)) names.emplace_back(n);
    g_dir_close(d);
    std::sort(names.begin(), names.end());
    for (const auto &n : names) {
        if (g_cancellable_is_cancelled(c)) return false;
        if (std::find(std::begin(kSkip), std::end(kSkip), n) != std::end(kSkip)) continue;
        if (!walk(path == "/" ? "/" + n : path + "/" + n, c, f, false)) return false;
    }
    return true;
}

// ---- an edit: one place of old_text ----
struct Edit { std::string text, result, err; size_t at = 0; };

Edit plan_edit(const std::string &path, const std::string &old_t, const std::string &new_t) {
    Edit ed;
    if (old_t.empty()) { ed.err = "old_text is empty. Copy the exact text to replace from read_file."; return ed; }
    if (!read_text(path, ed.text, ed.err)) return ed;
    size_t at = ed.text.find(old_t), count = 0;
    for (size_t p = at; p != std::string::npos; p = ed.text.find(old_t, p + old_t.size())) ++count;
    if (count == 0) {
        ed.err = "old_text is not in the file. Read the file again and copy the text exactly, with its indentation.";
        return ed;
    }
    if (count > 1) {
        ed.err = "old_text is in the file " + std::to_string(count) + " times. Add the lines around it so it is only once.";
        return ed;
    }
    ed.at = at;
    ed.result = ed.text.substr(0, at) + new_t + ed.text.substr(at + old_t.size());
    return ed;
}

// ---- the tools ----
std::string list_dir(const Args &a, const std::string &dir) {
    std::string p = resolve(dir, a.str("path", "."));
    GError *e = nullptr;
    GDir *d = g_dir_open(p.c_str(), 0, &e);
    if (!d) {
        std::string m = std::string("Error: ") + (e ? e->message : "cannot open " + p);
        g_clear_error(&e);
        return m;
    }
    struct Ent { std::string name; bool is_dir; gint64 size; };
    std::vector<Ent> es;
    while (const char *n = g_dir_read_name(d)) {
        GStatBuf st;
        std::string full = p + "/" + n;
        bool ok = g_stat(full.c_str(), &st) == 0;
        es.push_back({n, ok && S_ISDIR(st.st_mode), ok ? static_cast<gint64>(st.st_size) : 0});
    }
    g_dir_close(d);
    std::sort(es.begin(), es.end(), [](const Ent &x, const Ent &y) {
        if (x.is_dir != y.is_dir) return x.is_dir;
        return g_ascii_strcasecmp(x.name.c_str(), y.name.c_str()) < 0;
    });
    std::string out;
    for (size_t i = 0; i < es.size() && i < 300; ++i)
        out += es[i].is_dir ? es[i].name + "/\n" : es[i].name + "  (" + human(es[i].size) + ")\n";
    if (es.size() > 300) out += "… and " + std::to_string(es.size() - 300) + " more\n";
    return out.empty() ? "(an empty folder)" : out;
}

std::string read_file(const Args &a, const std::string &dir) {
    if (!a.has("path")) return "Missing argument: path";
    std::string p = resolve(dir, a.str("path")), text, err;
    if (!read_text(p, text, err)) return err;
    std::vector<std::string> ls = lines_of(text);
    if (ls.empty()) return "(an empty file)";
    gint64 n = static_cast<gint64>(ls.size());
    gint64 start = std::max<gint64>(1, a.num("start_line", 1));
    gint64 count = std::clamp<gint64>(a.num("max_lines", 250), 1, 2000);
    if (start > n) return "The file has only " + std::to_string(n) + " lines.";
    gint64 end = std::min(n, start + count - 1);
    std::string out = "[" + nice(dir, p) + ": " + std::to_string(n) + " lines, " + std::to_string(start) + "–" +
                      std::to_string(end) + "]\n";
    char num[16];
    for (gint64 i = start; i <= end; ++i) {
        g_snprintf(num, sizeof num, "%5" G_GINT64_FORMAT "  ", i);
        out += num + ls[i - 1] + "\n";
    }
    if (end < n) out += "… go on with start_line=" + std::to_string(end + 1) + "\n";
    return out;
}

std::string find_files(const Args &a, const std::string &dir, GCancellable *c) {
    if (!a.has("name_pattern")) return "Missing argument: name_pattern";
    gchar *pat = g_utf8_strdown(a.str("name_pattern").c_str(), -1);
    GPatternSpec *spec = g_pattern_spec_new(pat);
    g_free(pat);
    std::vector<std::string> found;
    bool more = false;
    walk(resolve(dir, a.str("path", ".")), c, [&](const std::string &f) {
        gchar *base = g_path_get_basename(f.c_str());
        gchar *low = g_utf8_strdown(base, -1);
        bool hit = g_pattern_spec_match_string(spec, low);
        g_free(low);
        g_free(base);
        if (!hit) return true;
        if (found.size() >= 200) { more = true; return false; }
        found.push_back(nice(dir, f));
        return true;
    });
    g_pattern_spec_free(spec);
    std::string out;
    for (const auto &f : found) out += f + "\n";
    if (more) out += "… over 200 files, make the pattern narrower\n";
    return out.empty() ? "Nothing found." : out;
}

std::string search(const Args &a, const std::string &dir, GCancellable *c) {
    if (!a.has("pattern")) return "Missing argument: pattern";
    GError *e = nullptr;
    GRegex *rx = g_regex_new(a.str("pattern").c_str(), static_cast<GRegexCompileFlags>(G_REGEX_CASELESS | G_REGEX_OPTIMIZE),
                             static_cast<GRegexMatchFlags>(0), &e);
    if (!rx) {
        std::string m = std::string("Bad regular expression: ") + (e ? e->message : "?");
        g_clear_error(&e);
        return m;
    }
    std::string fp = a.str("file_pattern");
    GPatternSpec *spec = fp.empty() ? nullptr : g_pattern_spec_new(fp.c_str());
    gint64 deadline = g_get_monotonic_time() + kSearchSecs * G_USEC_PER_SEC;
    std::vector<std::string> hits;
    std::string tail;
    walk(resolve(dir, a.str("path", ".")), c, [&](const std::string &f) {
        if (g_get_monotonic_time() > deadline) {
            tail = "… the search took over 30 s, give a narrower folder\n";
            return false;
        }
        if (spec) {
            gchar *base = g_path_get_basename(f.c_str());
            bool ok = g_pattern_spec_match_string(spec, base);
            g_free(base);
            if (!ok) return true;
        }
        GStatBuf st;
        if (g_stat(f.c_str(), &st) != 0 || st.st_size > 2000000) return true;
        gchar *data = nullptr;
        gsize len = 0;
        if (!g_file_get_contents(f.c_str(), &data, &len, nullptr)) return true;
        if (binary(data, len)) { g_free(data); return true; }
        std::string text = valid(data, static_cast<gssize>(len));
        g_free(data);
        size_t a0 = 0;
        int n = 0;
        while (a0 < text.size()) {
            size_t nl = text.find('\n', a0);
            if (nl == std::string::npos) nl = text.size();
            std::string line = text.substr(a0, nl - a0);
            ++n;
            if (g_regex_match(rx, line.c_str(), static_cast<GRegexMatchFlags>(0), nullptr)) {
                if (hits.size() >= 150) {
                    tail = "… over 150 matches, make the search narrower\n";
                    return false;
                }
                gchar *s = g_strstrip(g_strdup(line.c_str()));
                hits.push_back(nice(dir, f) + ":" + std::to_string(n) + ": " + cut_chars(s, 200));
                g_free(s);
            }
            a0 = nl + 1;
        }
        return true;
    });
    if (spec) g_pattern_spec_free(spec);
    g_regex_unref(rx);
    std::string out;
    for (const auto &h : hits) out += h + "\n";
    out += tail;
    return out.empty() ? "Nothing found." : out;
}

std::string write_file(const Args &a, const std::string &dir) {
    if (!a.has("path") || !a.has("content")) return "Missing argument: path and content";
    std::string p = resolve(dir, a.str("path")), content = a.str("content"), err;
    if (g_file_test(p.c_str(), G_FILE_TEST_IS_DIR)) return p + " is a folder.";
    if (!write_text(p, content, err)) return err;
    return "Written " + nice(dir, p) + " (" + std::to_string(content.size()) + " bytes).";
}

std::string edit_file(const Args &a, const std::string &dir) {
    if (!a.has("path") || !a.has("old_text") || !a.has("new_text")) return "Missing argument: path, old_text and new_text";
    std::string p = resolve(dir, a.str("path")), err;
    Edit ed = plan_edit(p, a.str("old_text"), a.str("new_text"));
    if (!ed.err.empty()) return ed.err;
    if (!write_text(p, ed.result, err)) return err;
    return "Edited " + nice(dir, p) + ".";
}

std::string run_command(const Args &a, const std::string &dir, GCancellable *c) {
    if (!a.has("command")) return "Missing argument: command";
    std::string cmd = a.str("command"), secs = std::to_string(kCommandSecs);
    GSubprocessLauncher *l = g_subprocess_launcher_new(
        static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE));   // stdin: /dev/null
    g_subprocess_launcher_set_cwd(l, dir.c_str());
    g_subprocess_launcher_setenv(l, "PAGER", "cat", TRUE);
    g_subprocess_launcher_setenv(l, "GIT_PAGER", "cat", TRUE);
    const char *argv[] = {"timeout", "-k", "5", secs.c_str(), "bash", "-c", cmd.c_str(), nullptr};
    GError *e = nullptr;
    GSubprocess *p = g_subprocess_launcher_spawnv(l, argv, &e);
    g_object_unref(l);
    if (!p) {
        std::string m = std::string("Error: cannot run it: ") + (e ? e->message : "?");
        g_clear_error(&e);
        return m;
    }
    GBytes *out = nullptr, *err = nullptr;
    if (!g_subprocess_communicate(p, nullptr, c, &out, &err, &e)) {
        bool cancelled = g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED);
        std::string m = cancelled ? "Stopped by the user." : std::string("Error: ") + (e ? e->message : "?");
        g_clear_error(&e);
        g_subprocess_send_signal(p, SIGTERM);       // timeout passes it on to the command
        g_subprocess_wait(p, nullptr, nullptr);
        g_object_unref(p);
        return m;
    }
    auto text = [](GBytes *b) {
        if (!b) return std::string();
        gsize n = 0;
        const char *d = static_cast<const char *>(g_bytes_get_data(b, &n));
        std::string s = n ? valid(d, static_cast<gssize>(n)) : "";
        g_bytes_unref(b);
        return s;
    };
    std::string o = text(out), er = text(err);
    int code = g_subprocess_get_if_exited(p) ? g_subprocess_get_exit_status(p) : -1;
    g_object_unref(p);
    if (code == 124 || code == 137) return o + "\nThe command ran over " + secs + " s and was ended.";
    auto trim = [](std::string &t) { while (!t.empty() && (t.back() == '\n' || t.back() == ' ')) t.pop_back(); };
    trim(o);
    trim(er);
    if (!er.empty()) o += (o.empty() ? "" : "\n") + std::string("[stderr]\n") + er;
    return o + (o.empty() ? "" : "\n") + "[exit code " + std::to_string(code) + "]";
}

}  // namespace

const char *schema() {
    return R"JSON([
 {"type":"function","function":{"name":"list_dir","description":"Lists a folder (folders end with /, files have their size).",
  "parameters":{"type":"object","properties":{"path":{"type":"string"}},"required":[]}}},
 {"type":"function","function":{"name":"read_file","description":"Reads a text file with line numbers. A long file in parts with start_line.",
  "parameters":{"type":"object","properties":{"path":{"type":"string"},"start_line":{"type":"integer"},"max_lines":{"type":"integer"}},"required":["path"]}}},
 {"type":"function","function":{"name":"find_files","description":"Finds files by name, also in subfolders. A pattern like *.py or *invoice*.",
  "parameters":{"type":"object","properties":{"name_pattern":{"type":"string"},"path":{"type":"string"}},"required":["name_pattern"]}}},
 {"type":"function","function":{"name":"search","description":"Searches text (a regular expression, case does not matter) inside files. file_pattern limits the files, e.g. *.py.",
  "parameters":{"type":"object","properties":{"pattern":{"type":"string"},"path":{"type":"string"},"file_pattern":{"type":"string"}},"required":["pattern"]}}},
 {"type":"function","function":{"name":"write_file","description":"Creates a file or writes the whole of it anew. For small changes use edit_file. The user approves it.",
  "parameters":{"type":"object","properties":{"path":{"type":"string"},"content":{"type":"string"}},"required":["path","content"]}}},
 {"type":"function","function":{"name":"edit_file","description":"Replaces exactly one place of old_text in a file with new_text. The user approves it.",
  "parameters":{"type":"object","properties":{"path":{"type":"string"},"old_text":{"type":"string"},"new_text":{"type":"string"}},"required":["path","old_text","new_text"]}}},
 {"type":"function","function":{"name":"run_command","description":"Runs a shell command in the working folder and gives its output. The user approves it.",
  "parameters":{"type":"object","properties":{"command":{"type":"string"}},"required":["command"]}}}
])JSON";
}

std::string system_prompt(const std::string &dir) {
    struct utsname u{};
    uname(&u);
    char day[16];
    time_t now = time(nullptr);
    strftime(day, sizeof day, "%Y-%m-%d", localtime(&now));
    return "You are an assistant that works on the user's computer with tools.\n"
           "Working folder: " + dir + "\n"
           "System: " + u.sysname + " " + u.release + ". Today is " + day + ".\n\n"
           "Rules:\n"
           "- Do not guess about files and the system. Look with the tools (list_dir, find_files, search, read_file).\n"
           "- For files use these reading tools, not run_command: they do not bother the user with approvals. "
           "run_command only for what cannot be done otherwise (the state of the system, running a program …).\n"
           "- Read a file before you edit it. edit_file needs the text exactly as it is in the file.\n"
           "- The user approves write_file, edit_file and run_command. When they refuse, do not try it another way; ask what they want.\n"
           "- run_command always runs in the working folder; cd does not last between commands. Do not run interactive programs.\n"
           "- Answer briefly and in the language of the user. When you are not sure, say so.";
}

bool needs_ok(const std::string &name) { return name == "write_file" || name == "edit_file" || name == "run_command"; }

std::string short_args(const std::string &args) {
    Args a(args);
    if (!a.o) return cut_chars(args, 60);
    std::string out;
    GList *names = json_object_get_members(a.o);
    for (GList *l = names; l; l = l->next) {
        const char *k = static_cast<const char *>(l->data);
        std::string v = a.str(k);
        for (size_t i; (i = v.find('\n')) != std::string::npos;) v.replace(i, 1, "⏎");
        if (!out.empty()) out += ", ";
        out += std::string(k) + "=" + cut_chars(v, 50);
    }
    g_list_free(names);
    return out;
}

Preview preview(const Call &c, const std::string &dir) {
    Preview pv;
    Args a(c.args);
    if (!a.err.empty()) { pv.error = a.err; return pv; }
    if (c.name == "run_command") {
        if (!a.has("command")) { pv.error = "Missing argument: command"; return pv; }
        pv.title = "Run a command in " + dir;
        pv.markup = "<b>$</b> " + esc(a.str("command"));
        return pv;
    }
    if (!a.has("path")) { pv.error = "Missing argument: path"; return pv; }
    std::string p = resolve(dir, a.str("path"));
    if (c.name == "write_file") {
        if (!a.has("content")) { pv.error = "Missing argument: content"; return pv; }
        std::vector<std::string> ls = lines_of(a.str("content"));
        bool exists = g_file_test(p.c_str(), G_FILE_TEST_EXISTS);
        pv.title = std::string(exists ? "Write anew " : "Create ") + nice(dir, p) + " (" + std::to_string(ls.size()) +
                   (ls.size() == 1 ? " line)" : " lines)");
        for (size_t i = 0; i < ls.size() && i < 15; ++i) pv.markup += "<span alpha=\"60%\">│</span> " + esc(ls[i]) + "\n";
        if (ls.size() > 15) pv.markup += "<span alpha=\"60%\">│ …</span>\n";
        if (!pv.markup.empty()) pv.markup.pop_back();
        return pv;
    }
    if (c.name == "edit_file") {
        if (!a.has("old_text") || !a.has("new_text")) { pv.error = "Missing argument: old_text and new_text"; return pv; }
        std::string old_t = a.str("old_text"), new_t = a.str("new_text");
        Edit ed = plan_edit(p, old_t, new_t);
        if (!ed.err.empty()) { pv.error = ed.err; return pv; }
        pv.title = "Edit " + nice(dir, p);
        // the lines that differ (the same lines from the top and from the bottom left out), two around them
        std::vector<std::string> A = lines_of(ed.text, false), B = lines_of(ed.result, false);
        size_t pre = 0, suf = 0;
        while (pre < A.size() && pre < B.size() && A[pre] == B[pre]) ++pre;
        while (suf < A.size() - pre && suf < B.size() - pre && A[A.size() - 1 - suf] == B[B.size() - 1 - suf]) ++suf;
        std::vector<std::string> before(A.begin() + static_cast<long>(pre > 2 ? pre - 2 : 0), A.begin() + static_cast<long>(pre));
        std::vector<std::string> minus(A.begin() + static_cast<long>(pre), A.end() - static_cast<long>(suf));
        std::vector<std::string> plus(B.begin() + static_cast<long>(pre), B.end() - static_cast<long>(suf));
        std::vector<std::string> after(A.end() - static_cast<long>(suf), A.end() - static_cast<long>(suf > 2 ? suf - 2 : 0));
        int shown = 0;
        auto put = [&](const std::string &l, const char *sign, const char *col) {
            if (++shown > 80) return;
            if (col) pv.markup += std::string("<span foreground=\"") + col + "\">" + sign + " " + esc(l) + "</span>\n";
            else pv.markup += std::string("<span alpha=\"60%\">") + sign + " " + esc(l) + "</span>\n";
        };
        for (const auto &l : before) put(l, " ", nullptr);
        for (const auto &l : minus) put(l, "-", "#e5534b");
        for (const auto &l : plus) put(l, "+", "#46a758");
        for (const auto &l : after) put(l, " ", nullptr);
        if (shown > 80) pv.markup += "<span alpha=\"60%\">  …</span>\n";
        if (!pv.markup.empty()) pv.markup.pop_back();
        return pv;
    }
    pv.error = "Unknown tool " + c.name + ".";
    return pv;
}

std::string run(const Call &c, const std::string &dir, GCancellable *cancel) {
    Args a(c.args);
    if (!a.err.empty()) return a.err;
    std::string out;
    if (c.name == "list_dir") out = list_dir(a, dir);
    else if (c.name == "read_file") out = read_file(a, dir);
    else if (c.name == "find_files") out = find_files(a, dir, cancel);
    else if (c.name == "search") out = search(a, dir, cancel);
    else if (c.name == "write_file") out = write_file(a, dir);
    else if (c.name == "edit_file") out = edit_file(a, dir);
    else if (c.name == "run_command") out = run_command(a, dir, cancel);
    else out = "Unknown tool '" + c.name + "'. The tools: list_dir, read_file, find_files, search, write_file, edit_file, run_command.";
    return clip(out);
}

}  // namespace agenttools

#endif  // HAVE_OLLAMA
