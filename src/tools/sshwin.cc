// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// sshwin – see sshwin.hh. Moved out of main.cc (2026-12-12) as it was; on its own so that it can be read alone.
#include "sshwin.hh"
#include "dlgframe.hh"
#include "fileops.hh"
#include "termwin.hh"

#include <gio/gio.h>

#include <algorithm>
#include <ctime>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

namespace sshwin {

namespace {

struct SshDlg {
    GtkWidget *win = nullptr, *user = nullptr, *host = nullptr, *port = nullptr, *extra = nullptr, *cmd = nullptr,
              *go = nullptr, *x11 = nullptr, *comp = nullptr, *verbose = nullptr, *key_btn = nullptr,
              *key_clear = nullptr, *keep = nullptr, *sess = nullptr, *sess_list = nullptr, *sess_info = nullptr;
    std::string dir, key;
    GtkWindow *parent = nullptr;      // the main window: the terminal window opens over it
};

std::string ssh_text(GtkWidget *e) {
    std::string s = gtk_editable_get_text(GTK_EDITABLE(e));
    s.erase(0, s.find_first_not_of(" \t"));
    s.erase(s.find_last_not_of(" \t") + 1);
    return s;
}

bool ssh_on(GtkWidget *c) { return gtk_check_button_get_active(GTK_CHECK_BUTTON(c)); }

// The name of the kept session: letters, digits, - and _ only (it goes into a command on the server).
std::string ssh_session(SshDlg *d) {
    std::string n;
    for (char c : ssh_text(d->sess))
        if (g_ascii_isalnum(c) || c == '-' || c == '_') n += c;
    return n.empty() ? "opusfm" : n;
}

// The ssh options of the fields, without the target and the command; false = the options cannot be read.
bool ssh_opts(SshDlg *d, std::vector<std::string> &argv) {
    int port = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(d->port));
    if (port != 22) { argv.push_back("-p"); argv.push_back(std::to_string(port)); }
    if (ssh_on(d->x11)) argv.push_back("-X");
    if (ssh_on(d->comp)) argv.push_back("-C");
    if (ssh_on(d->verbose)) argv.push_back("-v");
    if (!d->key.empty()) { argv.push_back("-i"); argv.push_back(d->key); }
    std::string extra = ssh_text(d->extra);
    if (!extra.empty()) {
        gint argc = 0;
        gchar **parsed = nullptr;
        if (!g_shell_parse_argv(extra.c_str(), &argc, &parsed, nullptr)) return false;
        for (gint i = 0; i < argc; ++i) argv.push_back(parsed[i]);
        g_strfreev(parsed);
    }
    return true;
}

std::string ssh_target(SshDlg *d) {
    std::string host = ssh_text(d->host), user = ssh_text(d->user);
    return user.empty() ? host : user + "@" + host;
}

// The command on the server that keeps the session: tmux (attach or make it), else screen, else a word why.
std::string ssh_keep_cmd(const std::string &name) {
    return "if command -v tmux >/dev/null; then exec tmux new -A -s " + name +
           "; elif command -v screen >/dev/null; then exec screen -dRR " + name +
           "; else echo 'To keep the session running, install tmux (or screen) on this server.'; exec \"${SHELL:-sh}\" -l; fi";
}

// The ssh command of the fields; empty when no address is given (or the options cannot be read).
std::vector<std::string> ssh_argv(SshDlg *d) {
    if (ssh_text(d->host).empty()) return {};
    std::vector<std::string> argv = {"ssh"};
    bool keep = ssh_on(d->keep);
    if (keep) argv.push_back("-t");                         // tmux / screen need a terminal
    if (!ssh_opts(d, argv)) return {};
    argv.push_back(ssh_target(d));
    if (keep) argv.push_back(ssh_keep_cmd(ssh_session(d)));
    return argv;
}

void ssh_update(SshDlg *d) {
    std::vector<std::string> argv = ssh_argv(d);
    std::string line;
    for (size_t i = 0; i < argv.size(); ++i) {
        const std::string &a = argv[i];
        if (!line.empty()) line += ' ';
        if (ssh_on(d->keep) && i + 1 == argv.size()) {      // the long keep command: shown short
            line += "\"tmux new -A -s " + ssh_session(d) + "\"";
            continue;
        }
        gchar *q = a.find_first_of(" \t'\"\\$`") == std::string::npos ? g_strdup(a.c_str()) : g_shell_quote(a.c_str());
        line += q;
        g_free(q);
    }
    if (line.empty())
        line = ssh_text(d->host).empty() ? "ssh …   (type the address)" : "ssh …   (the options cannot be read)";
    gtk_label_set_text(GTK_LABEL(d->cmd), line.c_str());
    gtk_widget_set_sensitive(d->go, !argv.empty());
    gtk_widget_set_sensitive(d->sess, ssh_on(d->keep));
    gtk_widget_set_visible(d->key_clear, !d->key.empty());
    gchar *base = d->key.empty() ? nullptr : g_path_get_basename(d->key.c_str());
    std::string kl = base ? std::string("Key: ") + base : "Key file…";
    g_free(base);
    gtk_button_set_label(GTK_BUTTON(d->key_btn), kl.c_str());
}

// A remembered connection: account \t address \t port \t options \t switches (X C v) \t key \t keep (0 / 1) \t session.
std::vector<std::string> ssh_fields(const std::string &rec) {
    std::vector<std::string> f;
    size_t a = 0;
    for (size_t b; (b = rec.find('\t', a)) != std::string::npos; a = b + 1) f.push_back(rec.substr(a, b - a));
    f.push_back(rec.substr(a));
    f.resize(8);
    return f;
}

void ssh_fill(SshDlg *d, const std::string &rec) {
    std::vector<std::string> f = ssh_fields(rec);
    gtk_editable_set_text(GTK_EDITABLE(d->user), f[0].c_str());
    gtk_editable_set_text(GTK_EDITABLE(d->host), f[1].c_str());
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(d->port), f[2].empty() ? 22 : std::atoi(f[2].c_str()));
    gtk_editable_set_text(GTK_EDITABLE(d->extra), f[3].c_str());
    gtk_check_button_set_active(GTK_CHECK_BUTTON(d->x11), f[4].find('X') != std::string::npos);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(d->comp), f[4].find('C') != std::string::npos);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(d->verbose), f[4].find('v') != std::string::npos);
    d->key = f[5];
    gtk_check_button_set_active(GTK_CHECK_BUTTON(d->keep), f[6] == "1");
    gtk_editable_set_text(GTK_EDITABLE(d->sess), f[7].empty() ? "opusfm" : f[7].c_str());
    ssh_update(d);
}

void ssh_connect(SshDlg *d) {
    std::vector<std::string> argv = ssh_argv(d);
    if (argv.empty()) return;
    std::string sw = std::string(ssh_on(d->x11) ? "X" : "") + (ssh_on(d->comp) ? "C" : "") + (ssh_on(d->verbose) ? "v" : "");
    std::string rec = ssh_text(d->user) + "\t" + ssh_text(d->host) + "\t" +
                      std::to_string(gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(d->port))) + "\t" +
                      ssh_text(d->extra) + "\t" + sw + "\t" + d->key + "\t" + (ssh_on(d->keep) ? "1" : "0") + "\t" +
                      ssh_session(d);
    fileops::history_save("ssh-connections", rec);
    std::string title = gtk_label_get_text(GTK_LABEL(d->cmd));
    std::string dir = d->dir;
    gtk_window_close(GTK_WINDOW(d->win));
    termwin::open(d->parent, dir, argv, title, true);
}

// ---- the sessions running on the server (tmux and screen), asked without a password question (BatchMode) ----
void ssh_sessions_query(SshDlg *d);

// Runs a command on the server without questions; `done` gets (ok, output).
void ssh_quiet(SshDlg *d, const std::string &remote, std::function<void(bool, std::string)> done) {
    std::vector<std::string> argv = {"ssh", "-o", "BatchMode=yes", "-o", "ConnectTimeout=8"};
    if (!ssh_opts(d, argv)) { done(false, "The options cannot be read."); return; }
    argv.erase(std::remove(argv.begin(), argv.end(), std::string("-X")), argv.end());
    argv.push_back(ssh_target(d));
    argv.push_back(remote);
    std::vector<const char *> av;
    for (const auto &a : argv) av.push_back(a.c_str());
    av.push_back(nullptr);
    GError *err = nullptr;
    GSubprocess *sp = g_subprocess_newv(av.data(), static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                                        G_SUBPROCESS_FLAGS_STDERR_MERGE | G_SUBPROCESS_FLAGS_STDIN_PIPE), &err);
    if (!sp) {
        done(false, err ? err->message : "ssh cannot be started");
        if (err) g_error_free(err);
        return;
    }
    auto *cb = new std::function<void(bool, std::string)>(std::move(done));
    g_subprocess_communicate_utf8_async(sp, "", nullptr, [](GObject *src, GAsyncResult *res, gpointer p) {
        auto *cbp = static_cast<std::function<void(bool, std::string)> *>(p);
        char *out = nullptr;
        GSubprocess *proc = G_SUBPROCESS(src);
        bool ok = g_subprocess_communicate_utf8_finish(proc, res, &out, nullptr, nullptr) &&
                  g_subprocess_get_if_exited(proc) && g_subprocess_get_exit_status(proc) != 255;
        (*cbp)(ok, out ? out : "");
        g_free(out);
        delete cbp;
        g_object_unref(proc);
    }, cb);
}

void ssh_sessions_show(SshDlg *d, const std::string &out) {
    while (GtkWidget *c = gtk_widget_get_first_child(d->sess_list)) gtk_box_remove(GTK_BOX(d->sess_list), c);
    int n = 0;
    std::istringstream in(out);
    for (std::string line; std::getline(in, line);) {
        // tmux: "T<tab>name<tab>windows<tab>created<tab>attached"; screen: "\t12345.name\t(Detached)"
        std::string kind, name, info;
        if (line.rfind("T\t", 0) == 0) {
            std::vector<std::string> f = ssh_fields(line.substr(2));
            kind = "tmux";
            name = f[0];
            time_t t = static_cast<time_t>(std::atoll(f[2].c_str()));
            char when[32] = "";
            if (t > 0) strftime(when, sizeof when, "%d.%m. %H:%M", localtime(&t));
            info = f[1] + (f[1] == "1" ? " window" : " windows") + (when[0] ? std::string(", since ") + when : "") +
                   (f[3] != "0" && !f[3].empty() ? ", someone is in it" : "");
        } else if (!line.empty() && line[0] == '\t' && line.find('.') != std::string::npos) {
            std::string l = line.substr(1);
            std::string id = l.substr(0, l.find('\t'));
            kind = "screen";
            name = id.substr(id.find('.') + 1);
            info = l.find("Attached") != std::string::npos ? "screen, someone is in it" : "screen";
        } else {
            continue;
        }
        ++n;
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        GtkWidget *nl = gtk_label_new(nullptr);
        gchar *mk = g_markup_printf_escaped("<b>%s</b>   <span alpha='65%%'>%s</span>", name.c_str(), info.c_str());
        gtk_label_set_markup(GTK_LABEL(nl), mk);
        g_free(mk);
        gtk_label_set_xalign(GTK_LABEL(nl), 0.0f);
        gtk_widget_set_hexpand(nl, TRUE);
        gtk_box_append(GTK_BOX(row), nl);
        GtkWidget *go = gtk_button_new_with_label("Connect");
        g_object_set_data_full(G_OBJECT(go), "name", g_strdup(name.c_str()), g_free);
        g_signal_connect(go, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer p) {
            auto *dd = static_cast<SshDlg *>(p);
            gtk_editable_set_text(GTK_EDITABLE(dd->sess), static_cast<const char *>(g_object_get_data(G_OBJECT(b), "name")));
            gtk_check_button_set_active(GTK_CHECK_BUTTON(dd->keep), TRUE);
            ssh_connect(dd);
        }), d);
        gtk_box_append(GTK_BOX(row), go);
        GtkWidget *end = gtk_button_new_with_label("End");
        gtk_widget_add_css_class(end, "destructive-action");
        gtk_widget_set_tooltip_text(end, "Ends the session and what runs in it");
        std::string kill = kind == "tmux" ? "tmux kill-session -t " + name : "screen -S " + name + " -X quit";
        g_object_set_data_full(G_OBJECT(end), "kill", g_strdup(kill.c_str()), g_free);
        g_signal_connect(end, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer p) {
            auto *dd = static_cast<SshDlg *>(p);
            std::string k = static_cast<const char *>(g_object_get_data(G_OBJECT(b), "kill"));
            gtk_label_set_text(GTK_LABEL(dd->sess_info), "Ending the session…");
            ssh_quiet(dd, k, [dd](bool, std::string) { ssh_sessions_query(dd); });
        }), d);
        gtk_box_append(GTK_BOX(row), end);
        gtk_box_append(GTK_BOX(d->sess_list), row);
    }
    gtk_label_set_text(GTK_LABEL(d->sess_info), n ? "Sessions running on the server:"
                                                  : "No kept session runs on the server now.");
}

void ssh_sessions_query(SshDlg *d) {
    if (ssh_text(d->host).empty()) {
        gtk_label_set_text(GTK_LABEL(d->sess_info), "Type the address first.");
        return;
    }
    gtk_label_set_text(GTK_LABEL(d->sess_info), "Asking the server…");
    gtk_widget_set_visible(d->sess_info, TRUE);
    ssh_quiet(d, "tmux ls -F 'T\t#{session_name}\t#{session_windows}\t#{session_created}\t#{session_attached}' 2>/dev/null;"
                 " screen -ls 2>/dev/null; true",
              [d](bool ok, std::string out) {
                  if (!ok) {
                      gtk_label_set_text(GTK_LABEL(d->sess_info),
                          "The server did not answer without a password. The list needs a login with a key "
                          "(ssh-copy-id); Connect works with a password too.");
                      return;
                  }
                  ssh_sessions_show(d, out);
              });
}

}  // namespace

void open(GtkWindow *parent, const std::string &dir) {
    auto *d = new SshDlg;
    d->dir = dir;
    d->parent = parent;
    d->win = gtk_window_new();
    dlgframe::header(GTK_WINDOW(d->win), "SSH");
    if (parent) gtk_window_set_transient_for(GTK_WINDOW(d->win), parent);
    gtk_window_set_modal(GTK_WINDOW(d->win), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(d->win), 680, -1);
    g_object_set_data_full(G_OBJECT(d->win), "dlg", d, [](gpointer p) { delete static_cast<SshDlg *>(p); });

    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(box, 14);
    gtk_widget_set_margin_start(box, 14);
    gtk_widget_set_margin_end(box, 14);
    gtk_widget_set_margin_bottom(box, 6);

    // the command as it will run
    // the command as it will run, in a frame, with a button that copies it
    d->cmd = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(d->cmd), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(d->cmd), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(d->cmd), PANGO_WRAP_CHAR);
    gtk_widget_set_hexpand(d->cmd, TRUE);
    gtk_widget_add_css_class(d->cmd, "monospace");
    GtkWidget *cmd_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_margin_top(cmd_row, 6);
    gtk_widget_set_margin_bottom(cmd_row, 6);
    gtk_widget_set_margin_start(cmd_row, 10);
    gtk_widget_set_margin_end(cmd_row, 6);
    gtk_box_append(GTK_BOX(cmd_row), d->cmd);
    GtkWidget *copy = gtk_button_new_from_icon_name("edit-copy-symbolic");
    gtk_widget_add_css_class(copy, "flat");
    gtk_widget_set_valign(copy, GTK_ALIGN_CENTER);
    gtk_widget_set_tooltip_text(copy, "Copy the command");
    g_signal_connect(copy, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer p) {
        auto *dd = static_cast<SshDlg *>(p);
        std::vector<std::string> argv = ssh_argv(dd);
        std::string line;
        for (const auto &a : argv) {
            gchar *q = g_shell_quote(a.c_str());
            line += (line.empty() ? "" : " ") + std::string(a.find_first_of(" \t'\"\\$`;|&<>()") == std::string::npos ? a : q);
            g_free(q);
        }
        if (!line.empty()) gdk_clipboard_set_text(gtk_widget_get_clipboard(GTK_WIDGET(b)), line.c_str());
    }), d);
    gtk_box_append(GTK_BOX(cmd_row), copy);
    GtkWidget *cmd_frame = gtk_frame_new(nullptr);
    gtk_frame_set_child(GTK_FRAME(cmd_frame), cmd_row);
    gtk_widget_set_margin_bottom(cmd_frame, 4);
    gtk_box_append(GTK_BOX(box), cmd_frame);

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    auto label = [](const char *t) {
        GtkWidget *l = gtk_label_new(t);
        gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
        return l;
    };
    auto check = [](const char *t, const char *tip) {
        GtkWidget *c = gtk_check_button_new_with_label(t);
        gtk_widget_set_tooltip_text(c, tip);
        return c;
    };
    d->user = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(d->user), g_get_user_name());
    gtk_widget_set_tooltip_text(d->user, "The account on the server (empty = the same name as here)");
    d->host = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(d->host), "server.example.com   or   192.168.1.10");
    gtk_widget_set_hexpand(d->host, TRUE);
    d->port = gtk_spin_button_new_with_range(1, 65535, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(d->port), 22);
    gtk_widget_set_tooltip_text(d->port, "22 is the usual SSH port – change it only when the server uses another one");
    d->extra = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(d->extra), "other ssh options, e.g.  -L 8080:localhost:80   (rarely needed)");
    d->x11 = check("Graphical programs", "-X: programs with windows started on the server open here");
    d->comp = check("Compression", "-C: faster on a slow line");
    d->verbose = check("Show details", "-v: what ssh does step by step – when the connection does not work");
    d->key_btn = gtk_button_new_with_label("Key file…");
    gtk_widget_set_size_request(d->key_btn, 130, -1);
    gtk_widget_set_tooltip_text(d->key_btn, "-i: log in with this key (when it is not one of the usual ones in ~/.ssh)");
    d->key_clear = gtk_button_new_from_icon_name("edit-clear-symbolic");
    gtk_widget_add_css_class(d->key_clear, "flat");
    gtk_widget_set_tooltip_text(d->key_clear, "No own key file");
    d->keep = check("Keep running after disconnect",
                    "On the server in tmux (or screen): what runs goes on when this window is closed or the line drops; "
                    "connecting again with the same name comes back to it");
    d->sess = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(d->sess), "opusfm");
    gtk_editable_set_text(GTK_EDITABLE(d->sess), "opusfm");
    gtk_editable_set_width_chars(GTK_EDITABLE(d->sess), 14);
    gtk_widget_set_tooltip_text(d->sess, "The name of the session – another name is another session");

    // ▾: the last connections
    std::vector<std::string> hist = fileops::history_load("ssh-connections");
    GtkWidget *host_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_box_append(GTK_BOX(host_row), d->host);
    if (!hist.empty()) {
        GtkWidget *mb = gtk_menu_button_new();
        gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(mb), "pan-down-symbolic");
        gtk_widget_set_tooltip_text(mb, "The last connections");
        GtkWidget *pop = gtk_popover_new();
        GtkWidget *list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
        for (const auto &rec : hist) {
            std::vector<std::string> f = ssh_fields(rec);
            std::string shown = (f[0].empty() ? "" : f[0] + "@") + f[1] + (f[2].empty() || f[2] == "22" ? "" : ":" + f[2]) +
                                (f[6] == "1" ? "   (session " + (f[7].empty() ? std::string("opusfm") : f[7]) + ")" : "");
            GtkWidget *b = gtk_button_new_with_label(shown.c_str());
            gtk_widget_add_css_class(b, "flat");
            if (GtkWidget *l = gtk_button_get_child(GTK_BUTTON(b)); l && GTK_IS_LABEL(l)) gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
            g_object_set_data_full(G_OBJECT(b), "rec", g_strdup(rec.c_str()), g_free);
            g_object_set_data(G_OBJECT(b), "pop", pop);
            g_signal_connect(b, "clicked", G_CALLBACK(+[](GtkButton *btn, gpointer p) {
                ssh_fill(static_cast<SshDlg *>(p), static_cast<const char *>(g_object_get_data(G_OBJECT(btn), "rec")));
                gtk_popover_popdown(GTK_POPOVER(g_object_get_data(G_OBJECT(btn), "pop")));
            }), d);
            gtk_box_append(GTK_BOX(list), b);
        }
        gtk_popover_set_child(GTK_POPOVER(pop), list);
        gtk_menu_button_set_popover(GTK_MENU_BUTTON(mb), pop);
        gtk_box_append(GTK_BOX(host_row), mb);
    }

    int r = 0;
    gtk_grid_attach(GTK_GRID(grid), label("Account"), 0, r, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), d->user, 1, r++, 1, 1);
    // the address and, behind it, the port (22 unless changed)
    gtk_grid_attach(GTK_GRID(grid), label("Address"), 0, r, 1, 1);
    GtkWidget *port_lbl = gtk_label_new("Port");
    gtk_widget_set_margin_start(port_lbl, 10);
    gtk_box_append(GTK_BOX(host_row), port_lbl);
    gtk_box_append(GTK_BOX(host_row), d->port);
    GtkWidget *std_btn = gtk_button_new_with_label("↺ 22");
    gtk_widget_add_css_class(std_btn, "flat");
    gtk_widget_set_tooltip_text(std_btn, "Back to the standard port 22");
    g_signal_connect(std_btn, "clicked", G_CALLBACK(+[](GtkButton *, gpointer p) {
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(static_cast<SshDlg *>(p)->port), 22);
    }), d);
    gtk_box_append(GTK_BOX(host_row), std_btn);
    gtk_grid_attach(GTK_GRID(grid), host_row, 1, r++, 1, 1);

    gtk_grid_attach(GTK_GRID(grid), label("Options"), 0, r, 1, 1);
    GtkWidget *opt_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
    for (GtkWidget *c : {d->x11, d->comp, d->verbose}) gtk_box_append(GTK_BOX(opt_row), c);
    GtkWidget *key_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    gtk_widget_set_hexpand(key_row, TRUE);                  // at the right edge, under the others
    gtk_widget_set_halign(key_row, GTK_ALIGN_END);
    gtk_box_append(GTK_BOX(key_row), d->key_btn);
    gtk_box_append(GTK_BOX(key_row), d->key_clear);
    gtk_box_append(GTK_BOX(opt_row), key_row);
    gtk_grid_attach(GTK_GRID(grid), opt_row, 1, r++, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), label("More"), 0, r, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), d->extra, 1, r++, 1, 1);

    gtk_grid_attach(GTK_GRID(grid), label("Session"), 0, r, 1, 1);
    GtkWidget *keep_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append(GTK_BOX(keep_row), d->keep);
    gtk_box_append(GTK_BOX(keep_row), d->sess);
    GtkWidget *list_btn = gtk_button_new_with_label("Sessions…");
    gtk_widget_set_hexpand(list_btn, TRUE);
    gtk_widget_set_halign(list_btn, GTK_ALIGN_END);
    gtk_widget_set_size_request(list_btn, 130, -1);
    gtk_widget_set_tooltip_text(list_btn, "The kept sessions running on the server (tmux, screen): connect to one or end it");
    gtk_box_append(GTK_BOX(keep_row), list_btn);
    gtk_grid_attach(GTK_GRID(grid), keep_row, 1, r++, 1, 1);
    gtk_box_append(GTK_BOX(box), grid);

    d->sess_info = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(d->sess_info), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(d->sess_info), TRUE);
    gtk_widget_add_css_class(d->sess_info, "dim-label");
    gtk_widget_set_visible(d->sess_info, FALSE);
    gtk_box_append(GTK_BOX(box), d->sess_info);
    d->sess_list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_box_append(GTK_BOX(box), d->sess_list);
    g_signal_connect(list_btn, "clicked", G_CALLBACK(+[](GtkButton *, gpointer p) {
        ssh_sessions_query(static_cast<SshDlg *>(p));
    }), d);
    gtk_box_append(GTK_BOX(outer), box);

    GtkWidget *row = dlgframe::button_row();
    GtkWidget *cancel = gtk_button_new_with_label("Cancel");
    g_signal_connect_swapped(cancel, "clicked", G_CALLBACK(gtk_window_close), d->win);
    gtk_box_append(GTK_BOX(row), cancel);
    d->go = gtk_button_new_with_label("Connect");
    gtk_widget_add_css_class(d->go, "suggested-action");
    g_signal_connect(d->go, "clicked", G_CALLBACK(+[](GtkButton *, gpointer p) { ssh_connect(static_cast<SshDlg *>(p)); }), d);
    gtk_box_append(GTK_BOX(row), d->go);
    gtk_box_append(GTK_BOX(outer), row);
    gtk_window_set_child(GTK_WINDOW(d->win), outer);
    gtk_window_set_default_widget(GTK_WINDOW(d->win), d->go);

    // the key file: a file chooser in ~/.ssh
    g_signal_connect(d->key_btn, "clicked", G_CALLBACK(+[](GtkButton *, gpointer p) {
        auto *dd = static_cast<SshDlg *>(p);
        GtkFileDialog *fd = gtk_file_dialog_new();
        gtk_file_dialog_set_title(fd, "SSH key file");
        std::string sshdir = std::string(g_get_home_dir()) + "/.ssh";
        GFile *start = g_file_new_for_path(sshdir.c_str());
        gtk_file_dialog_set_initial_folder(fd, start);
        g_object_unref(start);
        gtk_file_dialog_open(fd, GTK_WINDOW(dd->win), nullptr, [](GObject *src, GAsyncResult *res, gpointer q) {
            auto *d2 = static_cast<SshDlg *>(q);
            if (GFile *f = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(src), res, nullptr)) {
                if (char *path = g_file_get_path(f)) { d2->key = path; g_free(path); }
                g_object_unref(f);
                ssh_update(d2);
            }
        }, dd);
        g_object_unref(fd);
    }), d);
    g_signal_connect(d->key_clear, "clicked", G_CALLBACK(+[](GtkButton *, gpointer p) {
        auto *dd = static_cast<SshDlg *>(p);
        dd->key.clear();
        ssh_update(dd);
    }), d);

    for (GtkWidget *e : {d->user, d->host, d->extra, d->sess}) {
        g_signal_connect_swapped(e, "changed", G_CALLBACK(+[](gpointer p) { ssh_update(static_cast<SshDlg *>(p)); }), d);
        gtk_entry_set_activates_default(GTK_ENTRY(e), TRUE);
    }
    for (GtkWidget *c : {d->x11, d->comp, d->verbose, d->keep})
        g_signal_connect_swapped(c, "toggled", G_CALLBACK(+[](gpointer p) { ssh_update(static_cast<SshDlg *>(p)); }), d);
    g_signal_connect_swapped(d->port, "value-changed", G_CALLBACK(+[](gpointer p) { ssh_update(static_cast<SshDlg *>(p)); }), d);
    if (!hist.empty()) ssh_fill(d, hist.front());          // the last connection is offered
    ssh_update(d);
    gtk_window_present(GTK_WINDOW(d->win));
    gtk_widget_grab_focus(ssh_text(d->host).empty() ? d->host : d->go);
}

// Mounts the server through GVfs (password / key questions in a window), then shows it in the active panel.
// The files are reached through the GVfs FUSE directory, so copying, opening and the viewers all work.
// A saved password (from the connection manager) answers the first password question; a second one (wrong password)
// shows the normal dialog.

}  // namespace sshwin
