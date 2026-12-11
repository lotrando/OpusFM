// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "dirsize.hh"

#include <dirent.h>
#include <fcntl.h>
#include <fts.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <unistd.h>

#include <algorithm>
#include <thread>

namespace dirsize {

namespace {

// Pseudo file systems: huge or endless to walk and not "files" anyway.
bool virtual_fs(const std::string &path) {
    struct statfs s;
    if (statfs(path.c_str(), &s) != 0) return false;
    switch (static_cast<unsigned long>(s.f_type)) {
    case 0x9fa0UL:        // proc
    case 0x62656572UL:    // sysfs
    case 0x64626720UL:    // debugfs
    case 0x63677270UL:    // cgroup2
    case 0x27e0ebUL:      // cgroup
    case 0x73636673UL:    // securityfs
    case 0x6165676cUL:    // pstore
    case 0xcafe4a11UL:    // bpf
    case 0x74726163UL:    // tracefs
    case 0x1cd1UL:        // devpts
    case 0x187UL:         // autofs
        return true;
    default:
        return false;
    }
}

// Everything below `path` (the same file system, symbolic links are not followed): the sum of the file sizes.
void walk(const std::string &path, std::atomic<guint64> &bytes, std::atomic<guint64> &files, const std::atomic<bool> &stop) {
    char *paths[] = {const_cast<char *>(path.c_str()), nullptr};
    FTS *f = fts_open(paths, FTS_PHYSICAL | FTS_NOCHDIR | FTS_XDEV, nullptr);
    if (!f) return;
    guint64 b = 0, n = 0;
    while (FTSENT *e = fts_read(f)) {
        if (stop.load()) break;
        if (e->fts_info == FTS_F) {
            b += static_cast<guint64>(e->fts_statp->st_size);
            ++n;
            if ((n & 511) == 0) {          // live numbers while a big folder is walked
                bytes += b;
                files += n;
                b = n = 0;
            }
        }
    }
    bytes += b;
    files += n;
    fts_close(f);
}

struct Job { size_t item; std::string path; };

void finish(Measure &m, size_t i) {
    if (!m.done[i].exchange(true)) --m.unfinished;
}

}  // namespace

std::shared_ptr<Measure> start(const std::string &dir, const std::vector<std::string> &names) {
    auto m = std::make_shared<Measure>();
    size_t n = names.size();
    m->dir = dir;
    m->names = names;
    m->bytes = std::make_unique<std::atomic<guint64>[]>(n);
    m->files = std::make_unique<std::atomic<guint64>[]>(n);
    m->done = std::make_unique<std::atomic<bool>[]>(n);
    m->pending = std::make_unique<std::atomic<int>[]>(n);
    m->unfinished = static_cast<int>(n);

    std::thread([m] {
        // 1. One level of every entry: its own files are summed at once, its sub-folders become jobs.
        auto jobs = std::make_shared<std::vector<Job>>();
        for (size_t i = 0; i < m->names.size() && !m->stop; ++i) {
            std::string path = m->dir + "/" + m->names[i];
            struct stat st;
            if (lstat(path.c_str(), &st) != 0) { finish(*m, i); continue; }
            if (S_ISREG(st.st_mode)) { m->bytes[i] = static_cast<guint64>(st.st_size); m->files[i] = 1; finish(*m, i); continue; }
            if (!S_ISDIR(st.st_mode) || virtual_fs(path)) { finish(*m, i); continue; }
            DIR *d = opendir(path.c_str());
            if (!d) { finish(*m, i); continue; }
            int njobs = 0;
            while (dirent *e = readdir(d)) {
                if (e->d_name[0] == '.' && (e->d_name[1] == 0 || (e->d_name[1] == '.' && e->d_name[2] == 0))) continue;
                struct stat cs;
                if (fstatat(dirfd(d), e->d_name, &cs, AT_SYMLINK_NOFOLLOW) != 0) continue;
                if (S_ISREG(cs.st_mode)) { m->bytes[i] += static_cast<guint64>(cs.st_size); ++m->files[i]; }
                else if (S_ISDIR(cs.st_mode) && cs.st_dev == st.st_dev) { jobs->push_back({i, path + "/" + e->d_name}); ++njobs; }
            }
            closedir(d);
            m->pending[i] = njobs;
            if (njobs == 0) finish(*m, i);
        }
        // 2. The sub-folders are shared by a few threads.
        auto next = std::make_shared<std::atomic<size_t>>(0);
        auto worker = [m, jobs, next] {
            for (;;) {
                size_t j = (*next)++;
                if (j >= jobs->size() || m->stop) break;
                const Job &job = (*jobs)[j];
                walk(job.path, m->bytes[job.item], m->files[job.item], m->stop);
                if (--m->pending[job.item] == 0) finish(*m, job.item);
            }
        };
        unsigned hw = std::thread::hardware_concurrency();
        unsigned nthreads = std::clamp(hw ? hw : 4u, 2u, 16u);
        for (unsigned t = 1; t < nthreads; ++t) std::thread(worker).detach();
        worker();
    }).detach();
    return m;
}

}  // namespace dirsize
