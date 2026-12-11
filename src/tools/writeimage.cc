// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// writeimage – see writeimage.hh. The look follows the other tools (dlgframe variant B).
#include "writeimage.hh"
#include "dlgframe.hh"
#include "fileops.hh"

#include <gio/gio.h>
#include <glib/gstdio.h>

#include <algorithm>
#include <cstring>
#include <map>
#include <set>
#include <vector>

namespace writeimage {

namespace {

struct Disk {
    std::string path, model, tran;
    guint64 size = 0;                     // optical: 0 = no disc or a blank one (lsblk cannot tell)
    bool optical = false;                 // a CD / DVD / BD writer: burned with xorriso, not dd
    std::vector<std::string> parts;       // its partitions (unmounted before writing)
    std::vector<std::string> mounts;      // where they are mounted now
};

// Mount points that mean "this disk runs the system": such a disk is never offered.
bool system_mount(const std::string &mp) {
    static const std::set<std::string> sys = {"/", "/boot", "/boot/efi", "/efi", "/home", "/usr", "/var", "[SWAP]"};
    return sys.count(mp) > 0;
}

// lsblk -P prints KEY="value" pairs; values have \xNN escapes for special characters.
std::map<std::string, std::string> parse_pairs(const std::string &line) {
    std::map<std::string, std::string> m;
    size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && line[i] == ' ') ++i;
        size_t eq = line.find("=\"", i);
        if (eq == std::string::npos) break;
        std::string key = line.substr(i, eq - i), val;
        size_t j = eq + 2;
        while (j < line.size() && line[j] != '"') {
            if (line[j] == '\\' && j + 3 < line.size() && line[j + 1] == 'x') {
                val += static_cast<char>(std::strtol(line.substr(j + 2, 2).c_str(), nullptr, 16));
                j += 4;
            } else {
                val += line[j++];
            }
        }
        m[key] = val;
        i = j + 1;
    }
    return m;
}

// The USB / removable disks that may be written. `why` gets the reason when lsblk cannot be run.
std::vector<Disk> list_disks(std::string &why) {
    std::vector<Disk> disks;
    gchar *out = nullptr, *err = nullptr;
    gint status = 0;
    const char *argv[] = {"lsblk", "-P", "-b", "-o", "PATH,PKNAME,TYPE,SIZE,MODEL,VENDOR,TRAN,RM,HOTPLUG,MOUNTPOINT,NAME",
                          nullptr};
    GError *e = nullptr;
    if (!g_spawn_sync(nullptr, const_cast<char **>(argv), nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, &out, &err,
                      &status, &e)) {
        why = e ? e->message : "lsblk cannot be started";
        if (e) g_error_free(e);
        return disks;
    }
    std::vector<std::map<std::string, std::string>> rows;
    gchar **lines = g_strsplit(out ? out : "", "\n", -1);
    for (gchar **l = lines; *l; ++l)
        if (**l) rows.push_back(parse_pairs(*l));
    g_strfreev(lines);
    g_free(out);
    g_free(err);

    std::map<std::string, size_t> by_name;      // kernel name (sdb) → index in disks
    std::set<std::string> blocked;              // disks with a system mount
    std::vector<Disk> optical;
    for (auto &r : rows) {
        if (r["TYPE"] == "rom") {                          // CD / DVD / BD drives (internal or USB)
            Disk d;
            d.path = r["PATH"];
            std::string vendor = r["VENDOR"], model = r["MODEL"];
            g_strstrip(vendor.data()); vendor = vendor.c_str();
            g_strstrip(model.data()); model = model.c_str();
            d.model = vendor.empty() || model.rfind(vendor, 0) == 0 ? model : vendor + " " + model;
            d.tran = r["TRAN"];
            d.size = g_ascii_strtoull(r["SIZE"].c_str(), nullptr, 10);
            d.optical = true;
            if (!r["MOUNTPOINT"].empty()) d.mounts.push_back(r["MOUNTPOINT"]);
            optical.push_back(d);
            continue;
        }
        if (r["TYPE"] != "disk") continue;
        bool removable = r["TRAN"] == "usb" || r["RM"] == "1" || r["HOTPLUG"] == "1";
        guint64 size = g_ascii_strtoull(r["SIZE"].c_str(), nullptr, 10);
        if (!removable || size == 0) continue;             // size 0 = a card reader without a card
        Disk d;
        d.path = r["PATH"];
        std::string vendor = r["VENDOR"], model = r["MODEL"];
        g_strstrip(vendor.data()); vendor = vendor.c_str();
        g_strstrip(model.data()); model = model.c_str();
        d.model = vendor.empty() || model.rfind(vendor, 0) == 0 ? model : vendor + " " + model;
        d.tran = r["TRAN"];
        d.size = size;
        if (!r["MOUNTPOINT"].empty()) {
            d.mounts.push_back(r["MOUNTPOINT"]);
            if (system_mount(r["MOUNTPOINT"])) blocked.insert(r["NAME"]);
        }
        by_name[r["NAME"]] = disks.size();
        disks.push_back(d);
    }
    // partitions (and their children: LVM, crypt) belong to the disk at the top
    std::map<std::string, std::string> parent;
    for (auto &r : rows) parent[r["NAME"]] = r["PKNAME"];
    auto top = [&](std::string n) {
        for (int guard = 0; guard < 8 && !parent[n].empty(); ++guard) n = parent[n];
        return n;
    };
    for (auto &r : rows) {
        if (r["TYPE"] == "disk") continue;
        auto it = by_name.find(top(r["NAME"]));
        if (it == by_name.end()) continue;
        Disk &d = disks[it->second];
        if (r["TYPE"] == "part") d.parts.push_back(r["PATH"]);
        if (!r["MOUNTPOINT"].empty()) {
            d.mounts.push_back(r["MOUNTPOINT"]);
            if (system_mount(r["MOUNTPOINT"])) blocked.insert(top(r["NAME"]));
        }
    }
    std::vector<Disk> ok;
    for (auto &[name, idx] : by_name)
        if (!blocked.count(name)) ok.push_back(disks[idx]);
    std::sort(ok.begin(), ok.end(), [](const Disk &a, const Disk &b) { return a.path < b.path; });
    ok.insert(ok.end(), optical.begin(), optical.end());   // the disc writers after the sticks
    return ok;
}

std::string human(guint64 b) {
    gchar *s = g_format_size(b);
    std::string r = s;
    g_free(s);
    return r;
}

std::string askpass_program() {
    if (gchar *p = g_find_program_in_path("opusfm-askpass")) { std::string s = p; g_free(p); return s; }
    if (gchar *exe = g_file_read_link("/proc/self/exe", nullptr)) {
        gchar *dir = g_path_get_dirname(exe);
        std::string s = std::string(dir) + "/opusfm-askpass";
        g_free(dir);
        g_free(exe);
        return s;
    }
    return "";
}

// Run as root: unmount the partitions, dd with progress. A line on stdin (or stdin closed: OpusFM is gone)
// stops dd: OpusFM may not signal a root process itself.
const char *kScript =
    "img=$1; dev=$2; shift 2\n"
    "for p in \"$@\"; do umount -- \"$p\" 2>/dev/null; done\n"
    "exec 3<&0\n"
    "dd if=\"$img\" of=\"$dev\" bs=4M iflag=fullblock oflag=direct conv=fsync status=progress &\n"
    "dd_pid=$!\n"
    "( read -r _ <&3; kill -TERM \"$dd_pid\" ) >/dev/null 2>&1 &\n"
    "watch_pid=$!\n"
    "wait \"$dd_pid\"; rc=$?\n"
    "kill \"$watch_pid\" 2>/dev/null\n"
    "sync\n"
    "exit $rc\n";

// Run as root: burn the image to the disc with xorriso (a rewritable disc is blanked first), then eject it.
// Its messages go to stderr (progress: "… 123 of 456 MB written …"); Stop works like in kScript.
const char *kBurnScript =
    "img=$1; dev=$2\n"
    "umount -- \"$dev\" 2>/dev/null\n"
    "exec 3<&0\n"
    "xorriso -as cdrecord -v dev=\"$dev\" blank=as_needed -eject \"$img\" 1>&2 &\n"
    "burn_pid=$!\n"
    "( read -r _ <&3; kill -TERM \"$burn_pid\" ) >/dev/null 2>&1 &\n"
    "watch_pid=$!\n"
    "wait \"$burn_pid\"; rc=$?\n"
    "kill \"$watch_pid\" 2>/dev/null\n"
    "exit $rc\n";

bool have_xorriso() {
    gchar *p = g_find_program_in_path("xorriso");
    g_free(p);
    return p != nullptr;
}

struct Dlg {
    GtkWidget *win = nullptr, *list = nullptr, *write = nullptr, *cancel = nullptr, *refresh = nullptr;
    GtkWidget *hint = nullptr, *note = nullptr, *bar = nullptr, *status = nullptr;
    std::string image;
    guint64 image_size = 0;
    std::vector<Disk> disks;
    std::vector<bool> usable;            // per disk: big enough / xorriso there
    std::vector<std::string> hints;      // per disk: the line under the drop-down
    GSubprocess *proc = nullptr;
    std::string errtext;                 // everything dd / sudo wrote (for the error message)
    std::string partial;                 // the progress line being read
    guint64 written = 0;
    gint64 started = 0;
    bool running = false, cancelled = false, burning = false;
    char buf[4096];
};

// The own icon of the medium, the same ones as the media in the path column.
const char *disk_icon(const Disk &k) {
    if (k.optical) return "opusfm-disc-symbolic";
    if (k.tran == "mmc" || k.path.find("mmcblk") != std::string::npos) return "opusfm-sd-card-symbolic";
    if (k.tran == "usb") return "opusfm-usb-symbolic";
    return "opusfm-harddisk-symbolic";
}

std::string disk_title(const Disk &k) {
    return (k.model.empty() ? std::string("(no name)") : k.model) + "   " + k.path;
}

std::string disk_detail(const Disk &k) {
    std::string s = k.optical ? std::string("CD / DVD writer") : human(k.size);
    if (k.tran == "usb") s += " · USB";
    return s;
}

int chosen(Dlg *d) {
    if (d->disks.empty()) return -1;
    guint i = gtk_drop_down_get_selected(GTK_DROP_DOWN(d->list));
    if (i == GTK_INVALID_LIST_POSITION || i >= d->disks.size() || !d->usable[i]) return -1;
    return static_cast<int>(i);
}

void update_buttons(Dlg *d) {
    gtk_widget_set_sensitive(d->write, !d->running && chosen(d) >= 0);
    gtk_widget_set_sensitive(d->refresh, !d->running);
    gtk_widget_set_sensitive(d->list, !d->running && !d->disks.empty());
    guint i = d->disks.empty() ? GTK_INVALID_LIST_POSITION : gtk_drop_down_get_selected(GTK_DROP_DOWN(d->list));
    std::string h = i < d->hints.size() ? d->hints[i] : "";
    gtk_label_set_text(GTK_LABEL(d->hint), h.c_str());
    gtk_widget_set_visible(d->hint, !h.empty());
}

// One row of the drop-down (the button and the popup list): icon · name and device · size, dimmed when unusable.
void row_setup(GtkSignalListItemFactory *, GtkListItem *item, gpointer) {
    GtkWidget *b = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    GtkWidget *ic = gtk_image_new();
    GtkWidget *t = gtk_label_new(nullptr);
    gtk_label_set_xalign(GTK_LABEL(t), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(t), PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(t, TRUE);
    GtkWidget *r = gtk_label_new(nullptr);
    gtk_widget_add_css_class(r, "dim-label");
    gtk_box_append(GTK_BOX(b), ic);
    gtk_box_append(GTK_BOX(b), t);
    gtk_box_append(GTK_BOX(b), r);
    gtk_list_item_set_child(item, b);
}

void row_bind(GtkSignalListItemFactory *, GtkListItem *item, gpointer p) {
    auto *d = static_cast<Dlg *>(p);
    guint i = gtk_list_item_get_position(item);
    GtkWidget *b = gtk_list_item_get_child(item);
    GtkWidget *ic = gtk_widget_get_first_child(b);
    GtkWidget *t = gtk_widget_get_next_sibling(ic);
    GtkWidget *r = gtk_widget_get_next_sibling(t);
    if (i >= d->disks.size()) {      // no medium: just the message
        auto *so = GTK_STRING_OBJECT(gtk_list_item_get_item(item));
        gtk_image_set_from_icon_name(GTK_IMAGE(ic), "opusfm-usb-symbolic");
        gtk_label_set_text(GTK_LABEL(t), so ? gtk_string_object_get_string(so) : "");
        gtk_label_set_text(GTK_LABEL(r), "");
        gtk_widget_set_opacity(b, 0.6);
        return;
    }
    const Disk &k = d->disks[i];
    gtk_image_set_from_icon_name(GTK_IMAGE(ic), disk_icon(k));
    gtk_label_set_text(GTK_LABEL(t), disk_title(k).c_str());
    gtk_label_set_text(GTK_LABEL(r), disk_detail(k).c_str());
    gtk_widget_set_opacity(b, d->usable[i] ? 1.0 : 0.45);
}

void fill(Dlg *d) {
    std::string why;
    d->disks = list_disks(why);
    d->usable.clear();
    d->hints.clear();
    std::vector<std::string> names;
    for (const Disk &k : d->disks) {
        // a disc: its free space is known only to xorriso (a blank disc has size 0 here); it says so when too small
        bool fits = k.optical ? have_xorriso() : k.size >= d->image_size;
        std::string h;
        if (k.optical && !fits) h = "Burning needs xorriso (dev-libs/libisoburn).";
        else if (!fits) h = "Too small for the image (" + human(d->image_size) + ").";
        else if (k.optical)
            h = std::string(d->image_size > 4700000000ull ? "Burns a disc · this image needs a double layer DVD or a BD."
                            : d->image_size > 737280000ull ? "Burns a disc · this image needs a DVD."
                                                           : "Burns a CD or DVD.") +
                " A rewritable disc is erased first; the disc comes out at the end.";
        else if (!k.mounts.empty()) {
            h = "Mounted now, it will be unmounted: " + k.mounts.front();
            for (size_t m = 1; m < k.mounts.size(); ++m) h += ", " + k.mounts[m];
        }
        d->usable.push_back(fits);
        d->hints.push_back(h);
        names.push_back(k.path);
    }
    if (d->disks.empty())
        names.push_back(why.empty() ? "No USB stick, memory card or disc writer found – plug one in and press Refresh"
                                    : "Cannot list the disks: " + why);
    std::vector<const char *> cs;
    for (const auto &n : names) cs.push_back(n.c_str());
    cs.push_back(nullptr);
    GtkStringList *model = gtk_string_list_new(cs.data());
    gtk_drop_down_set_model(GTK_DROP_DOWN(d->list), G_LIST_MODEL(model));
    g_object_unref(model);
    // the first usable medium is chosen
    guint sel = 0;
    for (size_t i = 0; i < d->usable.size(); ++i)
        if (d->usable[i]) { sel = static_cast<guint>(i); break; }
    gtk_drop_down_set_selected(GTK_DROP_DOWN(d->list), sel);
    update_buttons(d);
}

void show_progress(Dlg *d) {
    double frac = d->image_size ? std::min(1.0, static_cast<double>(d->written) / d->image_size) : 0.0;
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(d->bar), frac);
    gint64 secs = std::max<gint64>(1, (g_get_monotonic_time() - d->started) / G_USEC_PER_SEC);
    std::string s = human(d->written) + " of " + human(d->image_size) + "   ·   " +
                    human(d->written / static_cast<guint64>(secs)) + "/s";
    if (frac >= 1.0) s = d->burning ? "Finishing the disc, a moment …" : "Flushing to the stick, a moment …";
    gtk_label_set_text(GTK_LABEL(d->status), s.c_str());
}

// dd status=progress: "123456789 bytes (123 MB, 118 MiB) copied, 2 s, 61.7 MB/s" separated by \r
void take_output(Dlg *d, const char *data, gssize n) {
    d->errtext.append(data, n);
    if (d->errtext.size() > 16384) d->errtext.erase(0, d->errtext.size() - 8192);
    d->partial.append(data, n);
    size_t cut;
    while ((cut = d->partial.find_first_of("\r\n")) != std::string::npos) {
        std::string line = d->partial.substr(0, cut);
        d->partial.erase(0, cut + 1);
        size_t b = line.find(" bytes");
        if (b != std::string::npos && b > 0 && g_ascii_isdigit(line[0]))
            d->written = g_ascii_strtoull(line.c_str(), nullptr, 10);
        // xorriso: "xorriso : UPDATE :  123 of 456 MB written (fifo 100%) …" (MB = MiB)
        size_t w = line.find(" MB written");
        size_t of = line.rfind(" of ", w);
        if (w != std::string::npos && of != std::string::npos) {
            size_t st = of;
            while (st > 0 && g_ascii_isdigit(line[st - 1])) --st;
            if (st < of) d->written = g_ascii_strtoull(line.c_str() + st, nullptr, 10) * 1048576ull;
        }
    }
    show_progress(d);
}

void finished(Dlg *d, bool ok) {
    d->running = false;
    if (d->proc) { g_object_unref(d->proc); d->proc = nullptr; }
    g_object_set_data(G_OBJECT(d->win), "dlgframe-no-esc", nullptr);
    gtk_button_set_label(GTK_BUTTON(d->cancel), "Close");
    if (ok) {
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(d->bar), 1.0);
        gtk_label_set_text(GTK_LABEL(d->status), d->burning ? "Done: the disc is burned." : "Done: the stick can be removed.");
        fileops::show_message(GTK_WINDOW(d->win), "Write image",
                              d->burning ? "The disc is burned and ejected." : "The image is written. The stick can be removed now.",
                              fileops::MsgKind::Success);
    } else if (d->cancelled) {
        gtk_label_set_text(GTK_LABEL(d->status), d->burning ? "Stopped: a one-time disc is spoiled now; a rewritable one can be burned again."
                                                            : "Stopped: the stick is not usable now, write it again or format it.");
    } else {
        // the last lines of the output say why (sudo: wrong password, dd: no space …)
        std::string t = d->errtext;
        for (char &c : t) if (c == '\r') c = '\n';
        gchar **ls = g_strsplit(t.c_str(), "\n", -1);
        std::string why;
        for (gchar **l = ls; *l; ++l)
            if (**l && !(g_ascii_isdigit(**l) && strstr(*l, " bytes"))) why += std::string(*l) + "\n";
        g_strfreev(ls);
        if (why.size() > 1200) why = "…" + why.substr(why.size() - 1200);
        gtk_label_set_text(GTK_LABEL(d->status), "Failed.");
        fileops::show_message(GTK_WINDOW(d->win), "Cannot write the image",
                              why.empty() ? std::string("dd ended with an error.") : why, fileops::MsgKind::Error, true);
    }
    update_buttons(d);
}

void read_more(Dlg *d);

void on_read(GObject *src, GAsyncResult *res, gpointer p) {
    auto *d = static_cast<Dlg *>(p);
    gssize n = g_input_stream_read_finish(G_INPUT_STREAM(src), res, nullptr);
    if (n > 0) {
        take_output(d, d->buf, n);
        read_more(d);
        return;
    }
    // EOF: wait for the process to end
    if (!d->proc) return;
    g_subprocess_wait_async(d->proc, nullptr, [](GObject *s, GAsyncResult *r, gpointer pp) {
        auto *dd = static_cast<Dlg *>(pp);
        g_subprocess_wait_finish(G_SUBPROCESS(s), r, nullptr);
        finished(dd, g_subprocess_get_successful(G_SUBPROCESS(s)) && !dd->cancelled);
    }, d);
}

void read_more(Dlg *d) {
    g_input_stream_read_async(g_subprocess_get_stderr_pipe(d->proc), d->buf, sizeof d->buf, G_PRIORITY_DEFAULT,
                              nullptr, on_read, d);
}

void start(Dlg *d, const Disk &k) {
    // dd writes its progress and errors to stderr (stdout is silent); stdin = the Stop line
    GSubprocessLauncher *l = g_subprocess_launcher_new(static_cast<GSubprocessFlags>(
        G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_PIPE));
    std::string ap = askpass_program();
    if (!ap.empty()) g_subprocess_launcher_setenv(l, "SUDO_ASKPASS", ap.c_str(), TRUE);
    g_subprocess_launcher_setenv(l, "LC_ALL", "C", TRUE);     // dd's progress line in English (parsed)
    std::vector<std::string> args = {"sudo", "-A", "--", "sh", "-c", k.optical ? kBurnScript : kScript, "sh", d->image, k.path};
    if (!k.optical)
        for (const auto &p : k.parts) args.push_back(p);
    std::vector<const char *> av;
    for (const auto &a : args) av.push_back(a.c_str());
    av.push_back(nullptr);
    GError *e = nullptr;
    d->proc = g_subprocess_launcher_spawnv(l, av.data(), &e);
    g_object_unref(l);
    if (!d->proc) {
        fileops::show_message(GTK_WINDOW(d->win), "Cannot write the image", e ? e->message : "sudo cannot be started",
                              fileops::MsgKind::Error);
        if (e) g_error_free(e);
        return;
    }
    d->running = true;
    d->cancelled = false;
    d->burning = k.optical;
    d->written = 0;
    d->errtext.clear();
    d->partial.clear();
    d->started = g_get_monotonic_time();
    g_object_set_data(G_OBJECT(d->win), "dlgframe-no-esc", GINT_TO_POINTER(1));   // a stray Esc must not stop it
    gtk_button_set_label(GTK_BUTTON(d->cancel), "Stop");
    gtk_widget_set_visible(d->bar, TRUE);
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(d->bar), 0.0);
    gtk_label_set_text(GTK_LABEL(d->status), "Starting (the password window may ask for your password) …");
    update_buttons(d);
    read_more(d);
}

void stop(Dlg *d) {
    if (!d->proc || d->cancelled) return;
    d->cancelled = true;
    gtk_label_set_text(GTK_LABEL(d->status), "Stopping …");
    GOutputStream *in = g_subprocess_get_stdin_pipe(d->proc);
    g_output_stream_write_all(in, "x\n", 2, nullptr, nullptr, nullptr);
    g_output_stream_close(in, nullptr, nullptr);
}

void on_write(Dlg *d) {
    int i = chosen(d);
    if (i < 0) return;
    const Disk k = d->disks[i];
    gchar *base = g_path_get_basename(d->image.c_str());
    std::string name = k.model.empty() ? "no name" : k.model;
    std::string q = k.optical
        ? "The disc in " + k.path + " (" + name + ") will be burned with\n" + base + " (" + human(d->image_size) +
          ").\nA rewritable disc is erased first.\n\nBurn it?"
        : "Everything on " + k.path + " (" + name + ", " + human(k.size) + ") will be erased and replaced by\n" + base +
          " (" + human(d->image_size) + ").\n\nWrite it?";
    g_free(base);
    fileops::ask(GTK_WINDOW(d->win), "Write image", q, {"Cancel", k.optical ? "Burn" : "Erase and write"}, 0, 0, [d, k](int b) {
        if (b == 1) start(d, k);
    });
}

}  // namespace

void open(GtkWindow *parent, const std::string &image) {
    GStatBuf st;
    if (g_stat(image.c_str(), &st) != 0 || !S_ISREG(st.st_mode) || st.st_size == 0) {
        fileops::show_message(parent, "Write image", "Select a disk image file (.iso, .img …) first.");
        return;
    }
    auto *d = new Dlg;
    d->image = image;
    d->image_size = static_cast<guint64>(st.st_size);

    d->win = gtk_window_new();
    gtk_window_set_transient_for(GTK_WINDOW(d->win), parent);
    gtk_window_set_modal(GTK_WINDOW(d->win), FALSE);
    gtk_window_set_default_size(GTK_WINDOW(d->win), 780, -1);
    dlgframe::header(GTK_WINDOW(d->win), "Write image to a USB stick, CD, DVD or Blu-ray");

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_start(box, 14);
    gtk_widget_set_margin_end(box, 14);
    gtk_widget_set_margin_top(box, 12);

    gchar *base = g_path_get_basename(image.c_str());
    GtkWidget *img = gtk_label_new(nullptr);
    gchar *mk = g_markup_printf_escaped("<b>%s</b>   %s", base, human(d->image_size).c_str());
    gtk_label_set_markup(GTK_LABEL(img), mk);
    g_free(mk);
    g_free(base);
    gtk_label_set_xalign(GTK_LABEL(img), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(img), PANGO_ELLIPSIZE_MIDDLE);
    gtk_widget_set_tooltip_text(img, image.c_str());
    gtk_box_append(GTK_BOX(box), img);

    GtkWidget *h = gtk_label_new("Write it to:");
    gtk_label_set_xalign(GTK_LABEL(h), 0.0f);
    gtk_box_append(GTK_BOX(box), h);
    d->list = gtk_drop_down_new(nullptr, nullptr);
    gtk_widget_set_tooltip_text(d->list, "The USB sticks, memory cards and disc writers plugged in now");
    GtkListItemFactory *f = gtk_signal_list_item_factory_new();
    g_signal_connect(f, "setup", G_CALLBACK(row_setup), d);
    g_signal_connect(f, "bind", G_CALLBACK(row_bind), d);
    gtk_drop_down_set_factory(GTK_DROP_DOWN(d->list), f);
    g_object_unref(f);
    g_signal_connect_swapped(d->list, "notify::selected", G_CALLBACK(update_buttons), d);
    gtk_box_append(GTK_BOX(box), d->list);
    d->hint = gtk_label_new(nullptr);
    gtk_widget_add_css_class(d->hint, "dim-label");
    gtk_label_set_xalign(GTK_LABEL(d->hint), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(d->hint), TRUE);
    gtk_box_append(GTK_BOX(box), d->hint);

    d->note = gtk_label_new(nullptr);                  // the warning, a gap, then what is offered
    gtk_label_set_markup(GTK_LABEL(d->note),
                         "<span foreground='#e01b24' weight='bold'>Everything on the chosen stick or rewritable disc will be erased.</span>");
    gtk_label_set_xalign(GTK_LABEL(d->note), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(d->note), TRUE);
    gtk_widget_set_margin_top(d->note, 6);
    gtk_box_append(GTK_BOX(box), d->note);
    GtkWidget* offered = gtk_label_new("Only USB sticks, memory cards and disc writers are offered, never a disk of the "
                                       "running system.");
    gtk_widget_add_css_class(offered, "dim-label");
    gtk_label_set_xalign(GTK_LABEL(offered), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(offered), TRUE);
    gtk_widget_set_margin_top(offered, 6);
    gtk_box_append(GTK_BOX(box), offered);

    d->bar = gtk_progress_bar_new();
    gtk_widget_set_visible(d->bar, FALSE);
    gtk_box_append(GTK_BOX(box), d->bar);
    d->status = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(d->status), 0.0f);
    gtk_widget_add_css_class(d->status, "dim-label");
    gtk_box_append(GTK_BOX(box), d->status);

    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_append(GTK_BOX(outer), box);
    GtkWidget *row = dlgframe::button_row();
    d->refresh = gtk_button_new_with_label("Refresh");
    gtk_widget_set_tooltip_text(d->refresh, "Look for sticks and disc writers again (after plugging one in)");
    gtk_box_append(GTK_BOX(row), d->refresh);
    d->cancel = gtk_button_new_with_label("Cancel");
    gtk_box_append(GTK_BOX(row), d->cancel);
    d->write = gtk_button_new_with_label("Write");
    gtk_widget_add_css_class(d->write, "destructive-action");
    gtk_box_append(GTK_BOX(row), d->write);
    gtk_box_append(GTK_BOX(outer), row);
    gtk_window_set_child(GTK_WINDOW(d->win), outer);

    g_signal_connect_swapped(d->refresh, "clicked", G_CALLBACK(fill), d);
    g_signal_connect_swapped(d->write, "clicked", G_CALLBACK(on_write), d);
    g_signal_connect_swapped(d->cancel, "clicked", G_CALLBACK(+[](Dlg *dd) {
        if (dd->running) stop(dd);
        else gtk_window_close(GTK_WINDOW(dd->win));
    }), d);
    // closing while writing = Stop first (the window stays until dd has ended)
    g_signal_connect(d->win, "close-request", G_CALLBACK(+[](GtkWindow *, gpointer p) -> gboolean {
        auto *dd = static_cast<Dlg *>(p);
        if (dd->running) { stop(dd); return TRUE; }
        return FALSE;
    }), d);
    g_signal_connect_swapped(d->win, "destroy", G_CALLBACK(+[](Dlg *dd) { delete dd; }), d);

    fill(d);
    gtk_window_present(GTK_WINDOW(d->win));
}

}  // namespace writeimage
