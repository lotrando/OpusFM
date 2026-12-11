// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// gitops – see gitops.hh.
#include "gitops.hh"

#include "dlgframe.hh"
#include "fileops.hh"

#include <cstring>
#include <map>

namespace gitops {

namespace {

std::string askpass() {
    if (gchar *p = g_find_program_in_path("opusfm-askpass")) {
        std::string s = p;
        g_free(p);
        return s;
    }
    return "";
}

struct Run {
    std::function<void(int, const std::string &)> done;
};

// git with `args` in `dir`; done(exit status (-1 = could not start), stdout + stderr).
void run_git(const std::string &dir, const std::vector<std::string> &args, std::function<void(int, const std::string &)> done) {
    GSubprocessLauncher *l = g_subprocess_launcher_new(static_cast<GSubprocessFlags>(
        G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_MERGE));
    if (!dir.empty()) g_subprocess_launcher_set_cwd(l, dir.c_str());
    g_subprocess_launcher_setenv(l, "GIT_TERMINAL_PROMPT", "0", TRUE);        // never wait for a terminal
    g_subprocess_launcher_setenv(l, "LC_ALL", "C", TRUE);                     // English messages, like the rest
    // a server seen for the first time (github.com …) is taken without asking; a changed key is still refused
    if (!g_getenv("GIT_SSH_COMMAND")) g_subprocess_launcher_setenv(l, "GIT_SSH_COMMAND", "ssh -o StrictHostKeyChecking=accept-new", TRUE);
    std::string ap = askpass();
    if (!ap.empty()) {                                                         // the SSH key's passphrase in a window
        g_subprocess_launcher_setenv(l, "SSH_ASKPASS", ap.c_str(), TRUE);
        g_subprocess_launcher_setenv(l, "SSH_ASKPASS_REQUIRE", "prefer", TRUE);
    }
    std::vector<const char *> argv{"git"};
    for (const auto &a : args) argv.push_back(a.c_str());
    argv.push_back(nullptr);
    GError *err = nullptr;
    GSubprocess *sp = g_subprocess_launcher_spawnv(l, argv.data(), &err);
    g_object_unref(l);
    if (!sp) {
        std::string m = err ? err->message : "cannot start git";
        if (err) g_error_free(err);
        done(-1, m);
        return;
    }
    auto *r = new Run{std::move(done)};
    g_subprocess_communicate_utf8_async(sp, "", nullptr, [](GObject *src, GAsyncResult *res, gpointer p) {
        auto *run = static_cast<Run *>(p);
        char *out = nullptr;
        g_subprocess_communicate_utf8_finish(G_SUBPROCESS(src), res, &out, nullptr, nullptr);
        int st = g_subprocess_get_if_exited(G_SUBPROCESS(src)) ? g_subprocess_get_exit_status(G_SUBPROCESS(src)) : -1;
        std::string raw = out ? out : "";
        g_free(out);
        // GTK / driver warnings of a helper (askpass) are no git output: they are left out
        std::string text;
        size_t pos = 0;
        while (pos < raw.size()) {
            size_t nl = raw.find('\n', pos);
            std::string line = raw.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos + 1);
            pos = nl == std::string::npos ? raw.size() : nl + 1;
            if (line.find("-WARNING **") != std::string::npos || line.find("GDBus.Error") != std::string::npos ||
                line.find("org.freedesktop.portal") != std::string::npos ||
                line.find("not a conformant Vulkan") != std::string::npos)
                continue;
            text += line;
        }
        run->done(st, text);
        delete run;
    }, r);
    g_object_unref(sp);
}

// A window with the text of a command: monospace; a diff gets its colours (+ green, - red, @@ blue).
void show_text(GtkWindow *parent, const std::string &title, const std::string &text, bool diff_colours) {
    GtkWidget *win = gtk_window_new();
    if (parent) gtk_window_set_transient_for(GTK_WINDOW(win), parent);
    gtk_window_set_default_size(GTK_WINDOW(win), 1000, 700);
    dlgframe::header(GTK_WINDOW(win), title.c_str());
    GtkWidget *view = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(view), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(view), TRUE);
    gtk_widget_add_css_class(view, "opusfm-code");
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(view), 8);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(view), 6);
    GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
    if (!diff_colours) {
        gtk_text_buffer_set_text(buf, text.c_str(), -1);
    } else {
        gtk_text_buffer_create_tag(buf, "add", "foreground", "#57e389", nullptr);
        gtk_text_buffer_create_tag(buf, "del", "foreground", "#f66151", nullptr);
        gtk_text_buffer_create_tag(buf, "hunk", "foreground", "#62a0ea", nullptr);
        gtk_text_buffer_create_tag(buf, "head", "weight", PANGO_WEIGHT_BOLD, nullptr);
        size_t pos = 0;
        while (pos < text.size()) {
            size_t nl = text.find('\n', pos);
            std::string line = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos + 1);
            pos = nl == std::string::npos ? text.size() : nl + 1;
            const char *tag = nullptr;
            if (line.rfind("diff ", 0) == 0 || line.rfind("+++", 0) == 0 || line.rfind("---", 0) == 0 ||
                line.rfind("index ", 0) == 0) tag = "head";
            else if (line.rfind("@@", 0) == 0) tag = "hunk";
            else if (!line.empty() && line[0] == '+') tag = "add";
            else if (!line.empty() && line[0] == '-') tag = "del";
            GtkTextIter end;
            gtk_text_buffer_get_end_iter(buf, &end);
            if (tag) gtk_text_buffer_insert_with_tags_by_name(buf, &end, line.c_str(), -1, tag, nullptr);
            else gtk_text_buffer_insert(buf, &end, line.c_str(), -1);
        }
    }
    GtkWidget *sw = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), view);
    gtk_widget_set_vexpand(sw, TRUE);
    gtk_window_set_child(GTK_WINDOW(win), dlgframe::with_close_row(sw, GTK_WINDOW(win)));
    GtkEventController *k = gtk_event_controller_key_new();
    g_signal_connect(k, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey *, guint key, guint, GdkModifierType, gpointer w) -> gboolean {
        if (key != GDK_KEY_Escape) return FALSE;
        gtk_window_close(GTK_WINDOW(w));
        return TRUE;
    }), win);
    gtk_widget_add_controller(win, k);
    gtk_window_present(GTK_WINDOW(win));
}

std::string trim(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == ' ')) s.pop_back();
    return s;
}

// The result of pull / push / commit: a short message when all went well, the whole output otherwise.
void report(GtkWindow *parent, const char *what, int st, const std::string &out, const std::function<void()> &done) {
    if (done) done();
    std::string t = trim(out);
    if (st == 0) {
        if (t.size() > 1500) t = t.substr(0, 1500) + "\n…";
        fileops::show_message(parent, std::string("Git ") + what + ": done", t.empty() ? "Done." : t,
                              fileops::MsgKind::Success, !t.empty());
    } else {
        show_text(parent, std::string("Git ") + what + ": failed", t.empty() ? "git ended with an error." : t, false);
    }
}

}  // namespace

void pull(GtkWindow *parent, const std::string &dir, std::function<void()> done) {
    run_git(dir, {"pull", "--ff-only"}, [parent, done](int st, const std::string &out) { report(parent, "pull", st, out, done); });
}

void push(GtkWindow *parent, const std::string &dir, std::function<void()> done) {
    run_git(dir, {"push"}, [parent, done](int st, const std::string &out) { report(parent, "push", st, out, done); });
}

void commit(GtkWindow *parent, const std::string &dir, const std::vector<std::string> &files, std::function<void()> done) {
    std::string prompt = files.empty() ? "Commit message (all changes, new and deleted files too):"
                                       : "Commit message (" + std::to_string(files.size()) + " selected item(s)):";
    fileops::prompt_text(parent, "Git commit", prompt.c_str(), "", [parent, dir, files, done](const std::string &msg) {
        if (msg.empty()) return;
        if (files.empty()) {                       // all changes: new files too (.gitignore keeps junk out)
            run_git(dir, {"add", "-A"}, [parent, dir, msg, done](int st, const std::string &out) {
                if (st != 0) {
                    report(parent, "add", st, out, done);
                    return;
                }
                run_git(dir, {"commit", "-m", msg},
                        [parent, done](int st2, const std::string &out2) { report(parent, "commit", st2, out2, done); });
            });
            return;
        }
        std::vector<std::string> add{"add", "--"};
        add.insert(add.end(), files.begin(), files.end());
        run_git(dir, add, [parent, dir, files, msg, done](int st, const std::string &out) {
            if (st != 0) {
                report(parent, "add", st, out, done);
                return;
            }
            std::vector<std::string> c{"commit", "-m", msg, "--"};
            c.insert(c.end(), files.begin(), files.end());
            run_git(dir, c, [parent, done](int st2, const std::string &out2) { report(parent, "commit", st2, out2, done); });
        });
    });
}

void log(GtkWindow *parent, const std::string &dir) {
    run_git(dir, {"log", "--graph", "--decorate", "--date=short", "--pretty=format:%h  %ad  %an%d  %s", "-n", "500"},
            [parent, dir](int st, const std::string &out) {
                std::string name = dir.substr(dir.find_last_of('/') + 1);
                show_text(parent, st == 0 ? "Git log: " + name : "Git log: failed", trim(out).empty() ? "No commits." : out, false);
            });
}

void status(GtkWindow *parent, const std::string &dir) {
    run_git(dir, {"-c", "color.status=false", "status", "--branch"}, [parent, dir](int st, const std::string &out) {
        std::string name = dir.substr(dir.find_last_of('/') + 1);
        show_text(parent, st == 0 ? "Git status: " + name : "Git status: failed", trim(out).empty() ? "Nothing to show." : out, false);
    });
}

void diff(GtkWindow *parent, const std::string &dir, const std::vector<std::string> &files) {
    std::vector<std::string> args{"diff", "HEAD", "--"};
    args.insert(args.end(), files.begin(), files.end());
    run_git(dir, args, [parent, dir, files](int st, const std::string &out) {
        std::string what = files.size() == 1 ? files[0].substr(files[0].find_last_of('/') + 1)
                                             : dir.substr(dir.find_last_of('/') + 1);
        if (st != 0) show_text(parent, "Git diff: failed", out, false);
        else show_text(parent, "Git diff: " + what, trim(out).empty() ? "No changes against the last commit." : out, true);
    });
}

namespace {

struct CloneJob {
    Job id;
    GSubprocess *sp = nullptr;
    GInputStream *err = nullptr;
    std::string all;                          // everything git wrote (for the message when it fails)
    std::string part;                         // a line not finished yet
    std::function<void(const std::string &)> progress;
    std::function<void(bool, const std::string &)> done;
    bool cancelled = false;
};

std::map<Job, CloneJob *> g_jobs;
Job g_next_job = 1;

void clone_read(CloneJob *j);

void clone_exited(GObject *src, GAsyncResult *res, gpointer p) {
    auto *j = static_cast<CloneJob *>(p);
    g_subprocess_wait_finish(G_SUBPROCESS(src), res, nullptr);
    bool ok = !j->cancelled && g_subprocess_get_if_exited(j->sp) && g_subprocess_get_exit_status(j->sp) == 0;
    std::string msg = j->cancelled ? "cancelled" : "";
    if (!ok && !j->cancelled) {                   // the lines that say what went wrong (not the progress)
        std::string t;
        size_t pos = 0;
        while (pos < j->all.size()) {
            size_t e = j->all.find_first_of("\r\n", pos);
            std::string line = j->all.substr(pos, e == std::string::npos ? std::string::npos : e - pos);
            pos = e == std::string::npos ? j->all.size() : e + 1;
            if (line.empty() || line.find('%') != std::string::npos || line.rfind("Cloning into", 0) == 0) continue;
            t += (t.empty() ? "" : "\n") + line;
        }
        msg = t.empty() ? "git ended with an error" : t;
    }
    g_jobs.erase(j->id);
    if (j->done) j->done(ok, msg);
    g_object_unref(j->err);
    g_object_unref(j->sp);
    delete j;
}

void on_clone_bytes(GObject *src, GAsyncResult *res, gpointer p) {
    auto *j = static_cast<CloneJob *>(p);
    GBytes *b = g_input_stream_read_bytes_finish(G_INPUT_STREAM(src), res, nullptr);
    gsize n = b ? g_bytes_get_size(b) : 0;
    if (n == 0) {                                  // the end: wait for the exit code
        if (b) g_bytes_unref(b);
        g_subprocess_wait_async(j->sp, nullptr, clone_exited, j);
        return;
    }
    const char *d = static_cast<const char *>(g_bytes_get_data(b, nullptr));
    j->all.append(d, n);
    for (gsize i = 0; i < n; ++i) {               // git rewrites its progress line with \r
        if (d[i] == '\r' || d[i] == '\n') {
            if (!j->part.empty() && j->progress) j->progress(j->part);
            j->part.clear();
        } else {
            j->part += d[i];
        }
    }
    g_bytes_unref(b);
    clone_read(j);
}

void clone_read(CloneJob *j) {
    g_input_stream_read_bytes_async(j->err, 4096, G_PRIORITY_DEFAULT, nullptr, on_clone_bytes, j);
}

}  // namespace

Job clone(const std::string &url, const std::string &target, const std::string &token,
          std::function<void(const std::string &)> progress, std::function<void(bool, const std::string &)> done) {
    GSubprocessLauncher *l = g_subprocess_launcher_new(static_cast<GSubprocessFlags>(
        G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_PIPE));
    g_subprocess_launcher_setenv(l, "GIT_TERMINAL_PROMPT", "0", TRUE);
    g_subprocess_launcher_setenv(l, "LC_ALL", "C", TRUE);
    if (!g_getenv("GIT_SSH_COMMAND")) g_subprocess_launcher_setenv(l, "GIT_SSH_COMMAND", "ssh -o StrictHostKeyChecking=accept-new", TRUE);
    std::string ap = askpass();
    if (!ap.empty()) {
        g_subprocess_launcher_setenv(l, "SSH_ASKPASS", ap.c_str(), TRUE);
        g_subprocess_launcher_setenv(l, "SSH_ASKPASS_REQUIRE", "prefer", TRUE);
    }
    if (!token.empty() && url.rfind("https://github.com/", 0) == 0) {
        // the token as a header of this command only (GIT_CONFIG_* is not saved; not on the command line either)
        std::string up = "x-access-token:" + token;
        gchar *b64 = g_base64_encode(reinterpret_cast<const guchar *>(up.data()), up.size());
        std::string hdr = std::string("Authorization: Basic ") + b64;
        g_free(b64);
        g_subprocess_launcher_setenv(l, "GIT_CONFIG_COUNT", "1", TRUE);
        g_subprocess_launcher_setenv(l, "GIT_CONFIG_KEY_0", "http.https://github.com/.extraheader", TRUE);
        g_subprocess_launcher_setenv(l, "GIT_CONFIG_VALUE_0", hdr.c_str(), TRUE);
    }
    const char *argv[] = {"git", "clone", "--progress", "--", url.c_str(), target.c_str(), nullptr};
    GError *err = nullptr;
    GSubprocess *sp = g_subprocess_launcher_spawnv(l, argv, &err);
    g_object_unref(l);
    if (!sp) {
        std::string m = err ? err->message : "cannot start git";
        if (err) g_error_free(err);
        if (done) done(false, m);
        return 0;
    }
    g_output_stream_close(g_subprocess_get_stdin_pipe(sp), nullptr, nullptr);   // nothing to type
    auto *j = new CloneJob;
    j->id = g_next_job++;
    j->sp = sp;
    j->err = G_INPUT_STREAM(g_object_ref(g_subprocess_get_stderr_pipe(sp)));
    j->progress = std::move(progress);
    j->done = std::move(done);
    g_jobs[j->id] = j;
    clone_read(j);
    return j->id;
}

void cancel(Job job) {
    auto it = g_jobs.find(job);
    if (it == g_jobs.end()) return;
    it->second->cancelled = true;
    g_subprocess_force_exit(it->second->sp);
}

void run(const std::string &dir, const std::vector<std::string> &args, std::function<void(int, const std::string &)> done) {
    run_git(dir, args, std::move(done));
}

}  // namespace gitops
