// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "undo.hh"
#include "fileops.hh"

#include <deque>

namespace undo {

namespace {

std::deque<Op> g_ops;
constexpr size_t kMax = 3;

std::string shown(const std::string &uri) {             // a path (or the URI of a server) for the question
    GFile *f = g_file_new_for_uri(uri.c_str());
    gchar *p = g_file_get_parse_name(f);
    std::string s = p ? p : uri;
    g_free(p);
    g_object_unref(f);
    return s;
}

std::string dir_of(const std::string &uri) {
    GFile *f = g_file_new_for_uri(uri.c_str());
    GFile *d = g_file_get_parent(f);
    std::string s;
    if (d) {
        gchar *u = g_file_get_uri(d);
        s = shown(u);
        g_free(u);
        g_object_unref(d);
    }
    g_object_unref(f);
    return s;
}

std::string count(size_t n) { return std::to_string(n) + (n == 1 ? " item" : " items"); }

std::string question(const Op &op) {
    const auto &it = op.items;
    std::string first_name;
    if (!it.empty()) {
        const std::string &u = it[0].second.empty() ? it[0].first : it[0].second;
        GFile *f = g_file_new_for_uri(u.c_str());
        gchar *b = g_file_get_basename(f);
        first_name = b ? b : "";
        g_free(b);
        g_object_unref(f);
    }
    std::string what = it.size() == 1 ? "\"" + first_name + "\"" : count(it.size());
    switch (op.type) {
    case Type::Copy:    return "Undo the copy: " + what + " (the copies) go to the trash?";
    case Type::Move:    return "Undo the move: " + what + " back to " + dir_of(it[0].first) + "?";
    case Type::Trash:   return "Undo: " + what + " back from the trash to " + dir_of(it[0].first) + "?";
    case Type::Rename:  return "Undo the rename: \"" + first_name + "\" back to its old name?";
    case Type::Mkdir:   return "Undo: the new folder " + what + " is removed (only if it is still empty)?";
    case Type::NewFile: return "Undo: the new file " + what + " goes to the trash (only if it is still empty)?";
    case Type::Delete:  return "";
    }
    return "";
}

// The item in the trash that was `orig` (the newest one of that path); nullptr = not there (or no gvfs).
GFile *find_in_trash(const std::string &orig_uri) {
    GFile *of = g_file_new_for_uri(orig_uri.c_str());
    gchar *orig_path = g_file_get_path(of);
    g_object_unref(of);
    if (!orig_path) return nullptr;
    GFile *trash = g_file_new_for_uri("trash:///");
    GFile *best = nullptr;
    gint64 best_t = -1;
    if (GFileEnumerator *en = g_file_enumerate_children(trash, "standard::name,trash::orig-path,trash::deletion-date",
                                                        G_FILE_QUERY_INFO_NONE, nullptr, nullptr)) {
        while (GFileInfo *fi = g_file_enumerator_next_file(en, nullptr, nullptr)) {
            const char *op = g_file_info_get_attribute_byte_string(fi, "trash::orig-path");
            if (op && g_strcmp0(op, orig_path) == 0) {
                gint64 t = 0;
                if (GDateTime *dt = g_file_info_get_deletion_date(fi)) { t = g_date_time_to_unix(dt); g_date_time_unref(dt); }
                if (t >= best_t) {
                    if (best) g_object_unref(best);
                    best = g_file_get_child(trash, g_file_info_get_name(fi));
                    best_t = t;
                }
            }
            g_object_unref(fi);
        }
        g_object_unref(en);
    }
    g_object_unref(trash);
    g_free(orig_path);
    return best;
}

constexpr GFileCopyFlags kMove = static_cast<GFileCopyFlags>(G_FILE_COPY_NOFOLLOW_SYMLINKS | G_FILE_COPY_ALL_METADATA);

// One item taken back; false + why when it could not be.
bool take_back(Type type, const std::pair<std::string, std::string> &it, std::string &why) {
    GError *err = nullptr;
    bool ok = false;
    switch (type) {
    case Type::Copy: case Type::NewFile: {
        GFile *f = g_file_new_for_uri(it.second.c_str());
        if (type == Type::NewFile) {
            GFileInfo *fi = g_file_query_info(f, G_FILE_ATTRIBUTE_STANDARD_SIZE, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, nullptr, nullptr);
            bool empty_file = fi && g_file_info_get_size(fi) == 0;
            if (fi) g_object_unref(fi);
            if (!empty_file) { why = shown(it.second) + ": not empty any more (left as it is)"; g_object_unref(f); return false; }
        }
        ok = g_file_trash(f, nullptr, &err);
        if (!ok) {                                          // a server without a trash: the copy is deleted
            g_clear_error(&err);                            // (the original is still there)
            ok = g_file_delete(f, nullptr, &err);
        }
        g_object_unref(f);
        break;
    }
    case Type::Mkdir: {
        GFile *f = g_file_new_for_uri(it.second.c_str());
        ok = g_file_delete(f, nullptr, &err);              // only an empty folder can be deleted like this
        g_object_unref(f);
        break;
    }
    case Type::Move: case Type::Rename: {
        GFile *now = g_file_new_for_uri(it.second.c_str());
        GFile *was = g_file_new_for_uri(it.first.c_str());
        if (g_file_query_exists(was, nullptr)) {
            why = shown(it.first) + ": something of that name is there again (nothing was overwritten)";
        } else {
            ok = g_file_move(now, was, kMove, nullptr, nullptr, nullptr, &err);
        }
        g_object_unref(now);
        g_object_unref(was);
        break;
    }
    case Type::Trash: {
        GFile *was = g_file_new_for_uri(it.first.c_str());
        GFile *in = find_in_trash(it.first);
        if (!in) {
            why = shown(it.first) + ": not found in the trash (emptied?)";
        } else if (g_file_query_exists(was, nullptr)) {
            why = shown(it.first) + ": something of that name is there again (nothing was overwritten)";
        } else {
            ok = g_file_move(in, was, kMove, nullptr, nullptr, nullptr, &err);
        }
        if (in) g_object_unref(in);
        g_object_unref(was);
        break;
    }
    case Type::Delete:
        break;
    }
    if (!ok && why.empty()) why = (type == Type::Copy || type == Type::NewFile ? shown(it.second) : shown(it.first)) +
                                  ": " + (err ? err->message : "cannot be taken back");
    g_clear_error(&err);
    return ok;
}

}  // namespace

void push(Op op) {
    if (op.items.empty() && op.type != Type::Delete) return;
    g_ops.push_back(std::move(op));
    while (g_ops.size() > kMax) g_ops.pop_front();
}

bool empty() { return g_ops.empty(); }

void run(GtkWindow *parent, std::function<void()> after) {
    if (g_ops.empty()) {
        fileops::show_message(parent, "Undo", "Nothing to undo (OpusFM remembers the last 3 file operations "
                                              "while it runs).");
        return;
    }
    if (g_ops.back().type == Type::Delete) {             // said once; the next Undo goes further back
        g_ops.pop_back();
        fileops::show_message(parent, "Undo", "The last step was a permanent delete: it cannot be undone.");
        return;
    }
    std::string q = question(g_ops.back());
    const Op *asked = &g_ops.back();
    size_t asked_n = g_ops.size();
    fileops::ask(parent, "Undo", q, {"Cancel", "Undo"}, 0, 1, [parent, after, asked, asked_n](int b) {
        if (b != 1 || g_ops.empty()) return;
        if (&g_ops.back() != asked || g_ops.size() != asked_n) {   // another operation came while it asked
            fileops::show_message(parent, "Undo", "Another file operation happened meanwhile: nothing was undone. "
                                                  "Press Undo again.");
            return;
        }
        Op op = std::move(g_ops.back());
        g_ops.pop_back();
        std::vector<std::string> problems;
        // a folder of copies / a moved folder back: the deepest last item first does not matter here (top-level items)
        for (auto it = op.items.rbegin(); it != op.items.rend(); ++it) {
            std::string why;
            if (!take_back(op.type, *it, why)) problems.push_back(why);
        }
        if (after) after();
        if (!problems.empty()) {
            std::string d;
            for (size_t i = 0; i < problems.size() && i < 10; ++i) d += problems[i] + "\n";
            if (problems.size() > 10) d += "… and " + std::to_string(problems.size() - 10) + " more";
            fileops::show_message(parent, "Undo: not everything could be taken back", d);
        }
    });
}

}  // namespace undo
