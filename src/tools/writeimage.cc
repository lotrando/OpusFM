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
    GtkWidget *note = nullptr, *bar = nullptr, *status = nullptr;
    std::string image;
    guint64 image_size = 0;
    std::vector<Disk> disks;
    std::vector<GtkWidget *> radios;
    GSubprocess *proc = nullptr;
    std::string errtext;                 // everything dd / sudo wrote (for the error message)
    std::string partial;                 // the progress line being read
    guint64 written = 0;
    gint64 started = 0;
    bool running = false, cancelled = false, burning = false;
    char buf[4096];
};

int chosen(Dlg *d) {
    for (size_t i = 0; i < d->radios.size(); ++i)
        if (gtk_check_button_get_active(GTK_CHECK_BUTTON(d->radios[i]))) return static_cast<int>(i);
    return -1;
}

void update_buttons(Dlg *d) {
    gtk_widget_set_sensitive(d->write, !d->running && chosen(d) >= 0);
    gtk_widget_set_sensitive(d->refresh, !d->running);
    gtk_widget_set_sensitive(d->list, !d->running);
}

void fill(Dlg *d) {
    GtkWidget *c;
    while ((c = gtk_widget_get_first_child(d->list))) gtk_box_remove(GTK_BOX(d->list), c);
    d->radios.clear();
    std::string why;
    d->disks = list_disks(why);
    GtkWidget *group = nullptr;
    for (const Disk &k : d->disks) {
        std::string text = k.path + "   " + (k.model.empty() ? "(no name)" : k.model) + "   " +
                           (k.optical ? std::string("CD / DVD writer") : human(k.size));
        if (k.tran == "usb") text += "   USB";
        GtkWidget *rb = gtk_check_button_new_with_label(text.c_str());
        if (group) gtk_check_button_set_group(GTK_CHECK_BUTTON(rb), GTK_CHECK_BUTTON(group));
        else group = rb;
        // a disc: its free space is known only to xorriso (a blank disc has size 0 here); it says so when too small
        bool fits = k.optical ? have_xorriso() : k.size >= d->image_size;
        gtk_widget_set_sensitive(rb, fits);
        std::string tip;
        if (k.optical && !fits) tip = "Burning needs xorriso (dev-libs/libisoburn)";
        else if (k.optical) tip = "Burns a blank CD / DVD / BD (a rewritable one is erased first); the disc comes out at "
                                  "the end. A CD holds 700 MB, a DVD 4.7 GB (8.5 GB double layer).";
        else if (!fits) tip = "Too small for the image (" + human(d->image_size) + ")";
        else if (!k.mounts.empty()) {
            tip = "Mounted now (it will be unmounted):";
            for (const auto &m : k.mounts) tip += "\n" + m;
        }
        if (!tip.empty()) gtk_widget_set_tooltip_text(rb, tip.c_str());
        g_signal_connect_swapped(rb, "toggled", G_CALLBACK(update_buttons), d);
        gtk_box_append(GTK_BOX(d->list), rb);
        if (!fits || k.optical) {
            GtkWidget *l = gtk_label_new(!fits ? tip.c_str()
                                               : (d->image_size > 4700000000ull ? "burns a disc · this image needs a double "
                                                                                 "layer DVD or a BD"
                                                  : d->image_size > 737280000ull ? "burns a disc · this image needs a DVD"
                                                                                  : "burns a CD or DVD"));
            gtk_label_set_wrap(GTK_LABEL(l), TRUE);
            gtk_widget_add_css_class(l, "dim-label");
            gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
            gtk_widget_set_margin_start(l, 28);
            gtk_box_append(GTK_BOX(d->list), l);
        } else if (!k.mounts.empty()) {
            GtkWidget *l = gtk_label_new(("mounted: " + k.mounts.front() + (k.mounts.size() > 1 ? " …" : "")).c_str());
            gtk_widget_add_css_class(l, "dim-label");
            gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
            gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_MIDDLE);
            gtk_widget_set_margin_start(l, 28);
            gtk_box_append(GTK_BOX(d->list), l);
        }
        d->radios.push_back(rb);
    }
    if (d->disks.empty()) {
        GtkWidget *l = gtk_label_new(why.empty() ? "No USB stick, memory card or disc writer found. Plug one in and press Refresh."
                                                 : ("Cannot list the disks: " + why).c_str());
        gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
        gtk_label_set_wrap(GTK_LABEL(l), TRUE);
        gtk_box_append(GTK_BOX(d->list), l);
    }
    // one stick only: choose it
    int usable = 0, last = -1;
    for (size_t i = 0; i < d->radios.size(); ++i)
        if (gtk_widget_get_sensitive(d->radios[i])) { ++usable; last = static_cast<int>(i); }
    if (usable == 1) gtk_check_button_set_active(GTK_CHECK_BUTTON(d->radios[last]), TRUE);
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
    gtk_window_set_default_size(GTK_WINDOW(d->win), 560, -1);
    dlgframe::header(GTK_WINDOW(d->win), "Write image to USB / disc");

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
    d->list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_set_margin_start(d->list, 8);
    gtk_box_append(GTK_BOX(box), d->list);

    d->note = gtk_label_new(nullptr);
    gtk_label_set_markup(GTK_LABEL(d->note),
                         "<span foreground='#e01b24' weight='bold'>Everything on the chosen stick or rewritable disc will be erased.</span>"
                         "\nOnly USB sticks, memory cards and disc writers are offered, never a disk of the running system.");
    gtk_label_set_xalign(GTK_LABEL(d->note), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(d->note), TRUE);
    gtk_box_append(GTK_BOX(box), d->note);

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
