// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// thumbs – see thumbs.hh. The freedesktop thumbnail spec: the file is md5(uri).png with the tEXt keys Thumb::URI and
// Thumb::MTime; a thumbnail whose MTime differs from the file is made again.
#include "thumbs.hh"

#include <glib/gstdio.h>
#include <sys/stat.h>

#include <cstdint>
#include <cstring>
#include <list>
#include <map>
#include <vector>

namespace thumbs {

namespace {

constexpr size_t kMemMax = 800;                       // textures kept in memory
constexpr goffset kMaxSource = 200 * 1024 * 1024;     // bigger pictures get no thumbnail

struct Job {
    std::string path, key;
    int size = 128;
    long long mtime = 0;
    GdkPixbuf *pix = nullptr;                          // the result (made in the thread)
};

struct Cache {
    std::map<std::string, std::pair<GdkTexture *, std::list<std::string>::iterator>> mem;
    std::list<std::string> lru;                        // the most recent first
    std::map<std::string, std::vector<std::function<void(GdkTexture *)>>> pending;
    GThreadPool *pool = nullptr;
};

Cache &C() {
    static Cache c;
    return c;
}

std::string cache_dir(int size) {
    return std::string(g_get_user_cache_dir()) + "/thumbnails/" + (size <= 128 ? "normal" : "large");
}

void remember(const std::string &key, GdkTexture *tex) {
    Cache &c = C();
    c.lru.push_front(key);
    c.mem[key] = {tex, c.lru.begin()};
    while (c.mem.size() > kMemMax) {
        const std::string &old = c.lru.back();
        auto it = c.mem.find(old);
        if (it != c.mem.end()) {
            if (it->second.first) g_object_unref(it->second.first);
            c.mem.erase(it);
        }
        c.lru.pop_back();
    }
}

gboolean deliver(gpointer p) {                         // main thread
    auto *job = static_cast<Job *>(p);
    GdkTexture *tex = job->pix ? gdk_texture_new_for_pixbuf(job->pix) : nullptr;
    if (job->pix) g_object_unref(job->pix);
    remember(job->key, tex);
    auto cbs = std::move(C().pending[job->key]);
    C().pending.erase(job->key);
    for (auto &cb : cbs) cb(tex);
    delete job;
    return G_SOURCE_REMOVE;
}

void work(gpointer data, gpointer) {                   // a thread of the pool
    auto *job = static_cast<Job *>(data);
    const int px = job->size <= 128 ? 128 : 256;
    gchar *uri = g_filename_to_uri(job->path.c_str(), nullptr, nullptr);
    if (uri) {
        gchar *md5 = g_compute_checksum_for_string(G_CHECKSUM_MD5, uri, -1);
        std::string dir = cache_dir(job->size), file = dir + "/" + md5 + ".png";
        std::string mt = std::to_string(job->mtime);
        // 1. the shared cache
        if (GdkPixbuf *have = gdk_pixbuf_new_from_file(file.c_str(), nullptr)) {
            const char *m = gdk_pixbuf_get_option(have, "tEXt::Thumb::MTime");
            if (m && mt == m) job->pix = have;
            else g_object_unref(have);
        }
        // 2. made now, and written to the cache (not for files inside the cache itself)
        if (!job->pix && job->path.rfind(std::string(g_get_user_cache_dir()) + "/thumbnails", 0) != 0) {
            job->pix = gdk_pixbuf_new_from_file_at_scale(job->path.c_str(), px, px, TRUE, nullptr);
            if (job->pix) {
                GdkPixbuf *rot = gdk_pixbuf_apply_embedded_orientation(job->pix);   // photos from phones: EXIF turn
                if (rot) { g_object_unref(job->pix); job->pix = rot; }
                if (g_mkdir_with_parents(dir.c_str(), 0700) == 0) {
                    std::string tmp = file + ".opusfm-" + std::to_string(reinterpret_cast<uintptr_t>(job)) + ".tmp";
                    if (gdk_pixbuf_save(job->pix, tmp.c_str(), "png", nullptr, "tEXt::Thumb::URI", uri,
                                        "tEXt::Thumb::MTime", mt.c_str(), "tEXt::Software", "OpusFM", nullptr)) {
                        g_chmod(tmp.c_str(), 0600);
                        if (g_rename(tmp.c_str(), file.c_str()) != 0) g_unlink(tmp.c_str());
                    } else {
                        g_unlink(tmp.c_str());
                    }
                }
            }
        }
        g_free(md5);
        g_free(uri);
    }
    g_idle_add(deliver, job);
}

}  // namespace

bool is_image(GFileInfo *info) {
    if (!info || g_file_info_get_file_type(info) == G_FILE_TYPE_DIRECTORY) return false;
    const char *ct = g_file_info_get_attribute_string(info, G_FILE_ATTRIBUTE_STANDARD_FAST_CONTENT_TYPE);
    if (ct && g_str_has_prefix(ct, "image/")) return true;
    const char *n = g_file_info_get_name(info);
    const char *dot = n ? strrchr(n, '.') : nullptr;
    if (!dot) return false;
    static const char *const exts[] = {"jpg", "jpeg", "png", "gif", "webp", "bmp", "tif", "tiff", "avif", "heic",
                                       "heif", "jxl", "svg", "ico", "tga", "xpm", nullptr};
    for (int i = 0; exts[i]; ++i)
        if (g_ascii_strcasecmp(dot + 1, exts[i]) == 0) return true;
    return false;
}

void request(const std::string &path, int size, std::function<void(GdkTexture *)> cb) {
    GStatBuf st;
    if (g_stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > kMaxSource) { cb(nullptr); return; }
    const std::string key = path + "|" + std::to_string(static_cast<long long>(st.st_mtime)) + "|" + (size <= 128 ? "n" : "l");
    Cache &c = C();
    auto it = c.mem.find(key);
    if (it != c.mem.end()) {
        c.lru.splice(c.lru.begin(), c.lru, it->second.second);   // used again: the most recent
        cb(it->second.first);
        return;
    }
    auto pend = c.pending.find(key);
    if (pend != c.pending.end()) { pend->second.push_back(std::move(cb)); return; }
    c.pending[key].push_back(std::move(cb));
    if (!c.pool) c.pool = g_thread_pool_new(work, nullptr, 3, FALSE, nullptr);
    auto *job = new Job;
    job->path = path;
    job->key = key;
    job->size = size;
    job->mtime = static_cast<long long>(st.st_mtime);
    g_thread_pool_push(c.pool, job, nullptr);
}

}  // namespace thumbs
