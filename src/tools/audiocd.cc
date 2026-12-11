// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "audiocd.hh"
#include "fileops.hh"

#include <fcntl.h>
#include <linux/cdrom.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>

#if defined(HAVE_TORRENT) || defined(HAVE_GITHUB) || defined(HAVE_CLAUDE)
#define CD_JSON 1
#include <json-glib/json-glib.h>
#endif

namespace audiocd {

namespace {

struct Track { std::string title, artist; int seconds = 0, start = 0, sectors = 0; };   // start: the sector on the disc
struct Disc {
    std::string toc;                                     // "1+10+180605+150+…": what MusicBrainz is asked with
    std::string artist, album;
    std::string release, group;                          // its numbers at MusicBrainz (the picture of the cover)
    std::string art;                                     // the editions that may have a booklet, "id id …", the likeliest first
    std::map<int, Track> tracks;                         // by the number on the disc
};

std::map<std::string, Disc> g_discs;                     // by the folder of the CD

std::string cd_dir(const std::string &path) {            // "…/gvfs/cdda:host=sr0" of a path in it ("" = not a CD)
    size_t a = path.find("/gvfs/cdda:");
    if (a == std::string::npos) return "";
    size_t e = path.find('/', a + 11);
    return path.substr(0, e);
}

int track_no(const std::string &path) {
    size_t s = path.rfind('/');
    int n = 0;
    return std::sscanf(path.c_str() + (s == std::string::npos ? 0 : s + 1), "Track %d", &n) == 1 ? n : 0;
}

std::string device_of(const std::string &dir) {           // "/dev/sr0"
    size_t h = dir.find("host=");
    if (h == std::string::npos) return "";
    std::string dev = dir.substr(h + 5);
    return "/dev/" + dev.substr(0, dev.find_first_of(",/"));
}

bool read_toc(const std::string &dir, Disc *d) {
    std::string dev = device_of(dir);
    if (dev.empty()) return false;
    int fd = open(dev.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return false;
    cdrom_tochdr hdr{};
    bool ok = ioctl(fd, CDROMREADTOCHDR, &hdr) == 0;
    struct At { int no, lba; };
    std::vector<At> audio;
    int leadout = 0;
    auto entry = [&](int no, int *lba, bool *data) {
        cdrom_tocentry e{};
        e.cdte_track = static_cast<__u8>(no);
        e.cdte_format = CDROM_LBA;
        if (ioctl(fd, CDROMREADTOCENTRY, &e) != 0) return false;
        *lba = e.cdte_addr.lba;
        *data = (e.cdte_ctrl & CDROM_DATA_TRACK) != 0;
        return true;
    };
    bool data = false;
    for (int i = hdr.cdth_trk0; ok && i <= hdr.cdth_trk1; ++i) {
        int lba = 0;
        ok = entry(i, &lba, &data);
        if (!ok) break;
        if (!data) audio.push_back({i, lba});
        else if (!audio.empty()) { leadout = lba - 11400; break; }   // an extra data part behind the music
    }
    if (ok && !leadout) ok = entry(CDROM_LEADOUT, &leadout, &data);
    close(fd);
    if (!ok || audio.empty()) return false;
    d->toc = std::to_string(audio.front().no) + "+" + std::to_string(audio.back().no) + "+" + std::to_string(leadout + 150);
    for (size_t i = 0; i < audio.size(); ++i) {
        d->toc += "+" + std::to_string(audio[i].lba + 150);
        int end = i + 1 < audio.size() ? audio[i + 1].lba : leadout;
        Track &t = d->tracks[audio[i].no];
        t.seconds = (end - audio[i].lba) / 75;
        t.start = audio[i].lba;
        t.sectors = end - audio[i].lba;
    }
    return true;
}

std::string cache_file(const Disc &d) {
    gchar *sum = g_compute_checksum_for_string(G_CHECKSUM_SHA1, d.toc.c_str(), -1);
    std::string p = std::string(g_get_user_cache_dir()) + "/opusfm/cd/" + sum;
    g_free(sum);
    return p;
}

bool load_cache(Disc *d) {
    GKeyFile *kf = g_key_file_new();
    bool ok = g_key_file_load_from_file(kf, cache_file(*d).c_str(), G_KEY_FILE_NONE, nullptr);
    auto get = [kf](const char *g, const char *k) {
        gchar *v = g_key_file_get_string(kf, g, k, nullptr);
        std::string s = v ? v : "";
        g_free(v);
        return s;
    };
    if (ok) {
        d->artist = get("disc", "artist");
        d->album = get("disc", "album");
        d->release = get("disc", "release");
        d->group = get("disc", "group");
        d->art = get("disc", "art");
        if (d->release.empty() || !g_key_file_has_key(kf, "disc", "art", nullptr)) ok = false;              // kept by an older version: asked again
        for (auto &t : d->tracks) {
            t.second.title = get("titles", std::to_string(t.first).c_str());
            t.second.artist = get("artists", std::to_string(t.first).c_str());
        }
    }
    g_key_file_free(kf);
    return ok;
}

#ifdef CD_JSON
void save_cache(const Disc &d) {
    std::string p = cache_file(d);
    gchar *dir = g_path_get_dirname(p.c_str());
    g_mkdir_with_parents(dir, 0700);
    g_free(dir);
    GKeyFile *kf = g_key_file_new();
    g_key_file_set_string(kf, "disc", "artist", d.artist.c_str());
    g_key_file_set_string(kf, "disc", "album", d.album.c_str());
    g_key_file_set_string(kf, "disc", "release", d.release.c_str());
    g_key_file_set_string(kf, "disc", "group", d.group.c_str());
    g_key_file_set_string(kf, "disc", "art", d.art.c_str());
    for (const auto &t : d.tracks) {
        g_key_file_set_string(kf, "titles", std::to_string(t.first).c_str(), t.second.title.c_str());
        g_key_file_set_string(kf, "artists", std::to_string(t.first).c_str(), t.second.artist.c_str());
    }
    g_key_file_save_to_file(kf, p.c_str(), nullptr);
    g_key_file_free(kf);
}

std::string str(JsonObject *o, const char *k) {
    const char *s = json_object_get_string_member_with_default(o, k, "");
    return s ? s : "";
}

JsonArray *arr(JsonObject *o, const char *k) {
    JsonNode *n = json_object_get_member(o, k);
    return n && JSON_NODE_HOLDS_ARRAY(n) ? json_node_get_array(n) : nullptr;
}

JsonObject *obj(JsonArray *a, guint i) {
    JsonNode *n = json_array_get_element(a, i);
    return n && JSON_NODE_HOLDS_OBJECT(n) ? json_node_get_object(n) : nullptr;
}

std::string artist_of(JsonObject *o) {
    std::string s;
    if (JsonArray *a = arr(o, "artist-credit"))
        for (guint i = 0; i < json_array_get_length(a); ++i)
            if (JsonObject *c = obj(a, i)) s += str(c, "name") + str(c, "joinphrase");
    return s;
}

std::string mb_id(const std::string &s) {                // goes into an address and a command: only a real number
    return s.size() == 36 && s.find_first_not_of("0123456789abcdef-") == std::string::npos ? s : std::string();
}

std::string group_of(JsonObject *release) {
    JsonNode *rg = json_object_get_member(release, "release-group");
    return rg && JSON_NODE_HOLDS_OBJECT(rg) ? mb_id(str(json_node_get_object(rg), "id")) : "";
}

// What curl gets from the address ("" = nothing); with `file`: saved there.
std::string fetch(const std::string &url, const std::string &file = "") {
    std::vector<const char *> argv{"curl", "-sfL", "--max-time", "60", "-A", "cd-lookup/1.0"};
    if (!file.empty()) { argv.push_back("-o"); argv.push_back(file.c_str()); }
    argv.push_back(url.c_str());
    argv.push_back(nullptr);
    gchar *out = nullptr;
    gint st = 0;
    std::string r;
    if (g_spawn_sync(nullptr, const_cast<gchar **>(argv.data()), nullptr,
                     static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL), nullptr, nullptr, &out,
                     nullptr, &st, nullptr) && g_spawn_check_wait_status(st, nullptr))
        r = !file.empty() ? "ok" : out ? out : "";
    g_free(out);
    return r;
}

// The scans of the booklet, the back and the disc into "Booklet" of the album's folder (runs in a thread, beside the
// copying): of the first edition in the archive that has a booklet.
void fetch_booklet(const std::string &ids, const std::string &album_dir) {
    std::string dir = album_dir + "/Booklet";
    if (g_file_test(dir.c_str(), G_FILE_TEST_EXISTS)) return;             // there already
    gchar **id = g_strsplit(ids.c_str(), " ", -1);
    bool done = false;
    for (gchar **i = id; *i && !done; ++i) {
        if (!**i) continue;
        std::string json = fetch(std::string("https://coverartarchive.org/release/") + *i);
        if (json.empty()) continue;
        std::vector<std::pair<std::string, std::string>> pics;             // name, address
        int pages = 0;
        JsonParser *ps = json_parser_new();
        JsonNode *root = json_parser_load_from_data(ps, json.c_str(), -1, nullptr) ? json_parser_get_root(ps) : nullptr;
        JsonArray *im = root && JSON_NODE_HOLDS_OBJECT(root) ? arr(json_node_get_object(root), "images") : nullptr;
        for (guint k = 0; im && k < json_array_get_length(im); ++k) {
            JsonObject *o = obj(im, k);
            JsonArray *ty = o ? arr(o, "types") : nullptr;
            std::string kind;
            for (guint t = 0; ty && t < json_array_get_length(ty); ++t) {
                JsonNode *tn = json_array_get_element(ty, t);
                const char *s = JSON_NODE_HOLDS_VALUE(tn) ? json_node_get_string(tn) : nullptr;
                if (g_strcmp0(s, "Booklet") == 0) { kind = "Booklet"; break; }
                if (g_strcmp0(s, "Back") == 0) kind = "Back";
                else if (g_strcmp0(s, "Medium") == 0) kind = "Disc";
            }
            if (kind.empty()) continue;
            std::string url;
            JsonNode *th = json_object_get_member(o, "thumbnails");
            if (th && JSON_NODE_HOLDS_OBJECT(th)) url = str(json_node_get_object(th), "1200");   // readable, not huge
            if (url.empty()) url = str(o, "image");
            size_t sch = url.find("://");
            if (sch == std::string::npos || url.compare(sch, 22, "://coverartarchive.org") != 0) continue;
            url = "https" + url.substr(sch);
            if (!g_str_has_suffix(url.c_str(), ".jpg") && !g_str_has_suffix(url.c_str(), ".png")) continue;   // no PDF
            int n = kind == "Booklet" ? ++pages : 1 + static_cast<int>(std::count_if(pics.begin(), pics.end(), [&](const auto &p) {
                return p.first.compare(0, kind.size(), kind) == 0; }));
            char num[32];
            std::snprintf(num, sizeof num, " %02d", n);
            pics.push_back({kind + num + url.substr(url.size() - 4), url});
        }
        g_object_unref(ps);
        if (!pages) continue;
        done = true;
        g_mkdir_with_parents(dir.c_str(), 0755);
        for (const auto &p : pics) {
            std::string to = dir + "/" + p.first, part = dir + "/." + p.first + ".part";
            if (!fetch(p.second, part).empty()) rename(part.c_str(), to.c_str());
            else unlink(part.c_str());
        }
        rmdir(dir.c_str());                              // only when nothing came
    }
    g_strfreev(id);
}

// The answer lists every release this disc may be: the one whose track lengths fit best.
bool parse(const char *json, Disc *d) {
    JsonParser *ps = json_parser_new();
    JsonNode *root = json_parser_load_from_data(ps, json, -1, nullptr) ? json_parser_get_root(ps) : nullptr;
    JsonArray *rel = root && JSON_NODE_HOLDS_OBJECT(root) ? arr(json_node_get_object(root), "releases") : nullptr;
    double best = 1e18;
    struct Edition { double off; JsonObject *r; };
    std::vector<Edition> editions;                       // those with pictures in the archive
    JsonObject *br = nullptr;
    JsonArray *bt = nullptr;
    for (guint i = 0; rel && i < json_array_get_length(rel); ++i) {
        JsonObject *r = obj(rel, i);
        JsonArray *media = r ? arr(r, "media") : nullptr;
        for (guint m = 0; media && m < json_array_get_length(media); ++m) {
            JsonObject *md = obj(media, m);
            JsonArray *ts = md ? arr(md, "tracks") : nullptr;
            if (!ts || json_array_get_length(ts) != d->tracks.size()) continue;
            double off = 0;
            guint k = 0;
            for (const auto &t : d->tracks)
                if (JsonObject *o = obj(ts, k++)) {
                    gint64 ms = json_object_get_int_member_with_default(o, "length", 0);
                    if (ms > 0) off += std::abs(ms / 1000.0 - t.second.seconds);
                }
            if (off < best) { best = off; br = r; bt = ts; }
            JsonNode *ca = json_object_get_member(r, "cover-art-archive");
            if (ca && JSON_NODE_HOLDS_OBJECT(ca) &&
                json_object_get_int_member_with_default(json_node_get_object(ca), "count", 0) > 1)
                editions.push_back({off, r});
        }
    }
    bool ok = br && best < 10.0 * static_cast<double>(d->tracks.size());      // clearly another disc: no names
    if (ok) {
        d->artist = artist_of(br);
        d->album = str(br, "title");
        d->release = mb_id(str(br, "id"));
        d->group = group_of(br);
        std::stable_sort(editions.begin(), editions.end(), [](const Edition &a, const Edition &b) { return a.off < b.off; });
        int n = 0;
        for (const Edition &e : editions)
            if (group_of(e.r) == d->group && n++ < 5) d->art += mb_id(str(e.r, "id")) + " ";
        guint k = 0;
        for (auto &t : d->tracks)
            if (JsonObject *o = obj(bt, k++)) {
                t.second.title = str(o, "title");
                t.second.artist = artist_of(o);
            }
    }
    g_object_unref(ps);
    return ok;
}

void ask_net(Disc *d) {
    std::string url = "https://musicbrainz.org/ws/2/discid/-?toc=" + d->toc +
                      "&inc=recordings+artist-credits+release-groups&fmt=json&cdstubs=no";
    const char *argv[] = {"curl", "-sSfL", "--max-time", "20", "--retry", "2", "-A", "cd-lookup/1.0", url.c_str(), nullptr};
    gchar *out = nullptr;
    gint st = 0;
    if (g_spawn_sync(nullptr, const_cast<gchar **>(argv), nullptr,
                     static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL), nullptr, nullptr, &out,
                     nullptr, &st, nullptr) &&
        g_spawn_check_wait_status(st, nullptr) && out && parse(out, d))
        save_cache(*d);
    g_free(out);
}
#else
void ask_net(Disc *) {}                                  // built without json-glib: the tracks stay "Track 01"
#endif

std::string clean(std::string s) {                       // for a file name
    for (char &c : s)
        if (c == '/' || c == '\\' || static_cast<unsigned char>(c) < 32) c = '-';
    while (!s.empty() && (s.front() == '.' || s.front() == ' ')) s.erase(0, 1);
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

std::string q(const std::string &s) {
    gchar *x = g_shell_quote(s.c_str());
    std::string r = x;
    g_free(x);
    return r;
}

struct Format { const char *label, *ext, *args; };
const Format kFormats[] = {
    {"FLAC (lossless)", "flac", "-c:a flac"},
    {"MP3 320 kbit/s", "mp3", "-b:a 320k"},
    {"MP3 256 kbit/s", "mp3", "-b:a 256k"},
    {"MP3 192 kbit/s", "mp3", "-b:a 192k"},
    {"MP3 128 kbit/s", "mp3", "-b:a 128k"},
    {"MP3 variable (the best, about 245 kbit/s)", "mp3", "-q:a 0"},
    {"Opus 160 kbit/s", "opus", "-b:a 160k"},
    {"M4A (AAC) 256 kbit/s", "m4a", "-b:a 256k"},
    {"OGG Vorbis variable", "ogg", "-q:a 6"},
    {"WAV (as it is on the CD)", "wav", "-c:a pcm_s16le"},
};

struct LookJob { std::string dir; Disc disc; bool ok = false; std::function<void()> done; };

}  // namespace

bool is_cd(const std::string &path) { return path.find("/gvfs/cdda:") != std::string::npos; }

void lookup(const std::string &dir, std::function<void()> done) {
    GTask *t = g_task_new(nullptr, nullptr, [](GObject *, GAsyncResult *res, gpointer) {
        auto *j = static_cast<LookJob *>(g_task_get_task_data(G_TASK(res)));
        if (j->ok) g_discs[j->dir] = j->disc;
        else g_discs.erase(j->dir);
        j->done();
    }, nullptr);
    g_task_set_task_data(t, new LookJob{cd_dir(dir), {}, false, std::move(done)},
                         [](gpointer d) { delete static_cast<LookJob *>(d); });
    g_task_run_in_thread(t, [](GTask *k, gpointer, gpointer d, GCancellable *) {
        auto *j = static_cast<LookJob *>(d);
        j->ok = read_toc(j->dir, &j->disc);
        if (j->ok && !load_cache(&j->disc)) ask_net(&j->disc);
        g_task_return_boolean(k, TRUE);
    });
    g_object_unref(t);
}

std::string track_name(const std::string &path) {
    auto it = g_discs.find(cd_dir(path));
    int n = track_no(path);
    if (it == g_discs.end() || n <= 0) return "";
    auto t = it->second.tracks.find(n);
    if (t == it->second.tracks.end()) return "";
    char num[16];                                   // room for any int: no -Wformat-truncation
    std::snprintf(num, sizeof num, "%02d", n);
    std::string title = t->second.title;
    if (title.empty()) return std::string("Track ") + num;
    bool own = !t->second.artist.empty() && t->second.artist != it->second.artist;      // a compilation
    return std::string(num) + " - " + (own ? t->second.artist + " - " : "") + title;
}

std::string album(const std::string &path) {
    auto it = g_discs.find(cd_dir(path));
    return it == g_discs.end() ? "" : it->second.album;
}

std::string song(const std::string &path) {
    auto it = g_discs.find(cd_dir(path));
    if (it == g_discs.end()) return "";
    auto t = it->second.tracks.find(track_no(path));
    if (t == it->second.tracks.end() || t->second.title.empty()) return "";
    const std::string &who = t->second.artist.empty() ? it->second.artist : t->second.artist;
    return (who.empty() ? "" : who + " - ") + t->second.title;
}

void copy(const shellcmd::Env &env, const std::vector<std::string> &tracks, const std::string &dest, GtkWindow *parent) {
    if (gchar *ff = g_find_program_in_path("ffmpeg")) g_free(ff);
    else {
        fileops::show_message(parent, "Cannot copy the CD", "The program ffmpeg is not installed.");
        return;
    }
    auto it = g_discs.find(cd_dir(tracks.front()));
    Disc disc = it != g_discs.end() ? it->second : Disc{};

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
    auto text = [grid](const char *s, int row) {
        GtkWidget *l = gtk_label_new(s);
        gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
        gtk_grid_attach(GTK_GRID(grid), l, 0, row, 1, 1);
    };
    std::vector<const char *> labels;
    for (const Format &f : kFormats) labels.push_back(f.label);
    labels.push_back(nullptr);
    GtkWidget *dd = gtk_drop_down_new_from_strings(labels.data());
    gtk_widget_set_hexpand(dd, TRUE);
    auto last = fileops::history_load("cd-format");
    if (!last.empty())
        for (size_t i = 0; i < G_N_ELEMENTS(kFormats); ++i)
            if (last.front() == kFormats[i].label) gtk_drop_down_set_selected(GTK_DROP_DOWN(dd), static_cast<guint>(i));
    text("Format", 0);
    gtk_grid_attach(GTK_GRID(grid), dd, 1, 0, 1, 1);
    GtkWidget *entry = gtk_entry_new();
    std::string folder = disc.album.empty() ? "" : clean(disc.artist + " - " + disc.album);
    if (fileops::underscores()) std::replace(folder.begin(), folder.end(), ' ', '_');
    gtk_editable_set_text(GTK_EDITABLE(entry), folder.c_str());
    gtk_entry_set_placeholder_text(GTK_ENTRY(entry), "none: straight into the other lister");
    gtk_editable_set_width_chars(GTK_EDITABLE(entry), 40);
    text("New folder", 1);
    gtk_grid_attach(GTK_GRID(grid), entry, 1, 1, 1, 1);
    g_object_ref_sink(grid);                             // read after the dialog has closed

    std::string question = std::to_string(tracks.size()) + (tracks.size() == 1 ? " track" : " tracks") + " into " + dest;
    fileops::ask_with(parent, "Copy from CD Audio", question, grid, {"Cancel", "Copy"}, 0, 1,
                      [env, tracks, dest, parent, disc, grid, dd, entry](int idx) {
        guint sel = gtk_drop_down_get_selected(GTK_DROP_DOWN(dd));
        std::string sub = clean(gtk_editable_get_text(GTK_EDITABLE(entry)));
        g_object_unref(grid);
        if (idx != 1) return;
        const Format &f = kFormats[sel < G_N_ELEMENTS(kFormats) ? sel : 0];
        fileops::history_save("cd-format", f.label);
        std::string dir = dest + (sub.empty() ? "" : (dest.back() == '/' ? "" : "/") + sub);

        struct One { std::string from, to, title, artist; int no, sec, start, sectors; };
        std::vector<One> all;
        int total = 0, exist = 0;
        for (const std::string &p : tracks) {
            One o;
            o.from = p;
            o.no = track_no(p);
            auto t = disc.tracks.find(o.no);
            o.start = o.sectors = 0;
            if (t != disc.tracks.end()) {
                o.title = t->second.title;
                o.artist = t->second.artist;
                o.start = t->second.start;
                o.sectors = t->second.sectors;
            }
            if (o.artist.empty()) o.artist = disc.artist;
            o.sec = t != disc.tracks.end() ? std::max(1, t->second.seconds) : 240;
            total += o.sec;
            std::string name = track_name(p);
            if (name.empty()) {
                gchar *b = g_path_get_basename(p.c_str());
                name = b;
                g_free(b);
                if (size_t dot = name.rfind('.'); dot != std::string::npos && dot > 0) name.erase(dot);
            }
            name = clean(name);
            if (fileops::underscores()) std::replace(name.begin(), name.end(), ' ', '_');
            o.to = dir + "/" + name + "." + f.ext;
            if (g_file_test(o.to.c_str(), G_FILE_TEST_EXISTS)) ++exist;
            all.push_back(o);
        }
        std::string args = f.args, label = f.label;
        // cdparanoia (optional) reads bad places again, mends them and tells about them: a protocol is written
        std::string prog;
        for (const char *p : {"cdparanoia", "cd-paranoia"})
            if (gchar *w = prog.empty() ? g_find_program_in_path(p) : nullptr) { prog = w; g_free(w); }
        std::string dev = device_of(cd_dir(tracks.front()));
        for (const One &o : all)
            if (o.sectors <= 0) prog.clear();            // the disc's table is not known
        if (dev.empty()) prog.clear();
        std::string log = dir + (sub.empty() ? "/CD rip.log" : "/rip.log");
        auto run = [env, all, total, dir, args, label, disc, sub, prog, dev, log](bool overwrite) {
            // one ffmpeg after another; its position is turned into the percentage of the whole. A half written file
            // (Cancel, an error) is removed.
            std::string cmd = "O=; BAD=0; ERR=0; trap '[ -n \"$O\" ] && rm -f \"$O\"; exit 143' TERM INT; mkdir -p " + q(dir) + " || exit 1; ";
            const std::string meta = " -map_metadata -1 " + args +
                " -metadata title=\"$6\" -metadata artist=\"$7\" -metadata track=\"$8\" -metadata album=" + q(disc.album) +
                " -metadata album_artist=" + q(disc.artist) + " ";
            if (!prog.empty()) {
                cmd += "LOG=" + q(log) + "; { echo 'OpusFM - copy from CD Audio'; date '+Date:    %Y-%m-%d %H:%M'; " +
                       "echo " + q("Disc:    " + (disc.album.empty() ? std::string("(not known)") : disc.artist + " - " + disc.album)) + "; " +
                       "echo " + q("Drive:   " + dev) + "\" $(cat /sys/block/" + dev.substr(5) + "/device/model 2>/dev/null)\"; " +
                       "echo " + q("Format:  " + label) + "; " + q(prog) + " -V 2>&1 | head -n 1 | sed 's/^/Read by: /'; echo; } >> \"$LOG\" || exit 1; ";
                // awk reads what cdparanoia tells ("##: CODE [what] @ POSITION", in 16-bit samples from the start of the
                // disc): the percentage for the window, a line for the protocol. Codes: -2 (libcdio: 14) written, 4 scratch, 5 repaired,
                // 6 skipped (not read), 10 / 11 mended dropped / doubled samples, 12 read error (read again).
                cmd += "rip() { O=$2; export T=\"$3\" NAME=\"${2##*/}\" LOG; "
                       "{ " + q(prog) + " -e -d " + q(dev) + " \"${8%%/*}\" - 2>&3 | "
                       "ffmpeg -nostdin -v error -y -i pipe:0" + meta + "\"$O\" 1>&2 || rm -f \"$O\"; } 3>&1 | "
                       "awk -v d=\"$4\" -v n=\"$5\" -v st=\"$9\" -v len=\"${10}\" -v all=" + std::to_string(total) +
                       " 'function mmss(p) { s = int((p - st * 1176) / 88200); if (s < 0) s = 0; return sprintf(\"%d:%02d\", s / 60, s % 60) } "
                       "BEGIN { last = -1; lasty = -1; seen = -99 } "
                       "/^##: / { c = $2; p = $NF + 0; "
                       "if (c == -2 || c == 14) { w = p; f = (w / 1176 - st) / len; if (f < 0) f = 0; if (f > 1) f = 1; "
                       "x = int((d + n * f) * 100 / all); if (x > 100) x = 100; y = int(f * 100); "
                       "if (x != last || y != lasty) { last = x; lasty = y; printf \"@ %d%%   %s\\n%d%%   %s\\n\", y, ENVIRON[\"NAME\"], x, ENVIRON[\"T\"]; fflush() } } "
                       "else if (c == 6) { skip++; t = mmss(p); if (t != seen) { seen = t; if (++places <= 8) where = where (where == \"\" ? \"\" : \", \") t } } "
                       "else if (c == 4 || c == 5 || c == 10 || c == 11) fixed++; "
                       "else if (c == 12) again++ } "
                       "END { m = \"OK\"; if (fixed || again) m = \"OK, mended places: \" (fixed + again); "
                       "if (w / 1176 < st + len - 3) m = \"ERROR: only a part of the track was read\"; "
                       "if (skip) m = \"ERROR: could not be read at \" where (places > 8 ? \" ...\" : \"\"); "
                       "printf \"%-60s %s\\n\", ENVIRON[\"NAME\"], m >> ENVIRON[\"LOG\"]; "
                       "if (m ~ /^ERROR/) exit 3 }'; "
                       "R=$?; if [ ! -s \"$O\" ]; then BAD=$((BAD+1)); printf '%-60s %s\\n' \"$NAME\" 'NOT COPIED' >> \"$LOG\"; echo \"! $NAME: not copied\"; "
                       "elif [ $R -ne 0 ]; then ERR=$((ERR+1)); echo \"! $NAME: read with errors\"; fi; O=; }; ";
            } else {
                cmd += "rip() { O=$2; export T=\"$3\" NAME=\"${2##*/}\"; "
                       "{ ffmpeg -nostdin -v error -y -i \"$1\"" + meta + "-progress pipe:1 \"$O\" || rm -f \"$O\"; } | "
                       "awk -F= -v d=\"$4\" -v n=\"$5\" -v all=" + std::to_string(total) +
                       " '/^out_time_us=/ { s = $2 / 1000000; if (s < 0) s = 0; if (s > n) s = n; "
                       "printf \"@ %d%%   %s\\n%d%%   %s\\n\", n > 0 ? s * 100 / n : 0, ENVIRON[\"NAME\"], (d + s) * 100 / all, ENVIRON[\"T\"]; fflush() }'; "
                       "[ -s \"$O\" ] || { BAD=$((BAD+1)); echo \"! ${2##*/}: not copied\"; }; O=; }; ";
            }
            // the front cover into the album's folder (the player shows cover.jpg); none found: nothing happens
            if (!sub.empty() && !disc.release.empty()) {
                std::string jpg = dir + "/cover.jpg", part = dir + "/.cover.part", urls = "release/" + disc.release + "/front-1200 ";
                if (!disc.group.empty()) urls += "release-group/" + disc.group + "/front-1200 ";
                urls += "release/" + disc.release + "/front-500";
                cmd += "[ -e " + q(jpg) + " ] || for u in " + urls + "; do curl -sfL --max-time 30 -A cd-lookup/1.0 -o " + q(part) +
                       " https://coverartarchive.org/$u && mv " + q(part) + " " + q(jpg) + " && break; rm -f " + q(part) + "; done; ";
            }
#ifdef CD_JSON
            if (!sub.empty() && !disc.art.empty()) {
                GTask *bt = g_task_new(nullptr, nullptr, nullptr, nullptr);
                g_task_set_task_data(bt, new std::pair<std::string, std::string>(disc.art, dir),
                                     [](gpointer p) { delete static_cast<std::pair<std::string, std::string> *>(p); });
                g_task_run_in_thread(bt, [](GTask *t, gpointer, gpointer p, GCancellable *) {
                    auto *a = static_cast<std::pair<std::string, std::string> *>(p);
                    fetch_booklet(a->first, a->second);
                    g_task_return_boolean(t, TRUE);
                });
                g_object_unref(bt);
            }
#endif
            int done = 0, i = 0;
            for (const One &o : all) {
                ++i;
                // the lower bar: all the chosen tracks (the upper one names the track itself)
                std::string what = "Track " + std::to_string(i) + " of " + std::to_string(all.size());
                if (overwrite || !g_file_test(o.to.c_str(), G_FILE_TEST_EXISTS))
                    cmd += "rip " + q(o.from) + " " + q(o.to) + " " + q(what) + " " + std::to_string(done) + " " +
                           std::to_string(o.sec) + " " + q(o.title) + " " + q(o.artist) + " " +
                           q(std::to_string(o.no) + (disc.tracks.empty() ? "" : "/" + std::to_string(disc.tracks.size()))) + " " +
                           std::to_string(o.start) + " " + std::to_string(o.sectors) + "; ";
                done += o.sec;
            }
            if (!prog.empty())
                cmd += "{ echo; if [ $((BAD+ERR)) -eq 0 ]; then echo 'All tracks were read without errors.'; "
                       "else echo \"Tracks with errors: $((BAD+ERR))\"; fi; echo; } >> \"$LOG\"; "
                       "[ $((BAD+ERR)) -eq 0 ] || { echo " + q("! Details: " + log) + "; exit 1; }";
            else
                cmd += "[ $BAD -eq 0 ] || exit 1";
            shellcmd::run_progress(env, cmd, g_get_home_dir(), "Converting CD Audio to " + label.substr(0, label.find(" (")), "The CD was not read without errors");
        };
        if (!exist) { run(true); return; }
        g_idle_add_once([](gpointer p) {                 // when this dialog has gone
            std::unique_ptr<std::function<void()>> fn(static_cast<std::function<void()> *>(p));
            (*fn)();
        }, new std::function<void()>([run, exist, parent, sub] {
            fileops::ask(parent, "Copy from CD Audio", std::to_string(exist) + " of the files already exist there.",
                         {"Cancel", "Skip them", "Overwrite"}, 0, 1, [run](int k) { if (k) run(k == 2); });
        }));
    });
}

}  // namespace audiocd
