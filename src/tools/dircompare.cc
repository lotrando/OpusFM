// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// dircompare – see dircompare.hh.
#include "dircompare.hh"

#include <gio/gio.h>
#include <sys/stat.h>

#include <map>
#include <memory>

namespace dircompare {

namespace {

struct Ent {
    bool dir = false;
    long long size = 0;
    long long mtime = 0;
};

bool stat_of(const std::string &path, Ent &e) {
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) return false;       // links are compared as links, never followed
    e.dir = S_ISDIR(st.st_mode);
    e.size = static_cast<long long>(st.st_size);
    e.mtime = static_cast<long long>(st.st_mtime);
    return true;
}

std::map<std::string, Ent> list_dir(const std::string &dir) {
    std::map<std::string, Ent> m;
    GDir *d = g_dir_open(dir.c_str(), 0, nullptr);
    if (!d) return m;
    while (const char *n = g_dir_read_name(d)) {
        Ent e;
        if (stat_of(dir + "/" + n, e)) m[n] = e;
    }
    g_dir_close(d);
    return m;
}

// Counts every entry of a tree that is only on one side (a folder = the folder and all inside it).
int count_tree(const std::string &path, int depth = 0) {
    Ent e;
    if (!stat_of(path, e)) return 0;
    if (!e.dir || depth > 64) return 1;
    int n = 1;
    for (const auto &[name, sub] : list_dir(path)) n += count_tree(path + "/" + name, depth + 1);
    return n;
}

struct Flags { bool l = false, r = false; };   // something new / newer is on the left / right side

// Compares two entries with the same name; adds to the counts and says which side has something newer.
Flags compare_pair(const std::string &a, const std::string &b, const Ent &ea, const Ent &eb, Result &res, int depth);

Flags compare_dirs(const std::string &a, const std::string &b, Result &res, int depth) {
    Flags f;
    ++res.folders;
    if (depth > 64) return f;                               // a loop or an absurd depth: stop
    std::map<std::string, Ent> la = list_dir(a), lb = list_dir(b);
    for (const auto &[n, ea] : la) {
        auto it = lb.find(n);
        if (it == lb.end()) { res.only_l += count_tree(a + "/" + n); f.l = true; continue; }
        Flags s = compare_pair(a + "/" + n, b + "/" + n, ea, it->second, res, depth + 1);
        f.l |= s.l;
        f.r |= s.r;
    }
    for (const auto &[n, eb] : lb)
        if (!la.count(n)) { res.only_r += count_tree(b + "/" + n); f.r = true; }
    return f;
}

Flags compare_pair(const std::string &a, const std::string &b, const Ent &ea, const Ent &eb, Result &res, int depth) {
    Flags f;
    if (ea.dir && eb.dir) return compare_dirs(a, b, res, depth);
    if (ea.dir != eb.dir) { f.l = f.r = true; ++res.size_only; return f; }   // a file on one side, a folder on the other
    long long d = ea.mtime > eb.mtime ? ea.mtime - eb.mtime : eb.mtime - ea.mtime;
    if (d > 2) {                                            // 2 s: FAT keeps the time in steps of 2 seconds
        if (ea.mtime > eb.mtime) { f.l = true; ++res.newer_l; }
        else { f.r = true; ++res.newer_r; }
    } else if (ea.size != eb.size) {
        f.l = f.r = true;
        ++res.size_only;
    }
    return f;
}

struct Job {
    std::string left, right;
    std::vector<std::string> top_l, top_r;
    std::function<void(const Result &)> done;
    Result res;
};

}  // namespace

void run(const std::string &left, const std::string &right, std::vector<std::string> top_l,
         std::vector<std::string> top_r, std::function<void(const Result &)> done) {
    auto *job = new Job{left, right, std::move(top_l), std::move(top_r), std::move(done), {}};
    GTask *task = g_task_new(nullptr, nullptr, [](GObject *, GAsyncResult *res, gpointer) {
        auto *j = static_cast<Job *>(g_task_get_task_data(G_TASK(res)));
        if (j && j->done) j->done(j->res);
    }, nullptr);
    g_task_set_task_data(task, job, [](gpointer p) { delete static_cast<Job *>(p); });
    g_task_run_in_thread(task, [](GTask *t, gpointer, gpointer data, GCancellable *) {
        auto *j = static_cast<Job *>(data);
        Result &r = j->res;
        std::map<std::string, Ent> la, lb;                  // only what the listers show at the top level
        for (const auto &n : j->top_l) { Ent e; if (stat_of(j->left + "/" + n, e)) la[n] = e; }
        for (const auto &n : j->top_r) { Ent e; if (stat_of(j->right + "/" + n, e)) lb[n] = e; }
        for (const auto &[n, ea] : la) {
            auto it = lb.find(n);
            if (it == lb.end()) { r.only_l += count_tree(j->left + "/" + n); r.left.insert(n); continue; }
            Flags f = compare_pair(j->left + "/" + n, j->right + "/" + n, ea, it->second, r, 1);
            if (f.l) r.left.insert(n);
            if (f.r) r.right.insert(n);
        }
        for (const auto &[n, eb] : lb)
            if (!la.count(n)) { r.only_r += count_tree(j->right + "/" + n); r.right.insert(n); }
        g_task_return_boolean(t, TRUE);
    });
    g_object_unref(task);
}

}  // namespace dircompare
