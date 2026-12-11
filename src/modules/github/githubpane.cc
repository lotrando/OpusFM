// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// githubpane – see githubpane.hh.
#include "githubpane.hh"
#include "stripes.hh"

#include "filepanel.hh"
#include "gitops.hh"

#ifdef HAVE_GITHUB
#include <json-glib/json-glib.h>
#include <libsoup/soup.h>
#endif

#include <algorithm>
#include <set>
#include <cstring>
#include "fileops.hh"
#include <memory>
#include <vector>

namespace githubpane {

namespace {
std::string g_user;
std::string g_token;
bool g_ssh = true;
std::function<std::string(FilePanel *)> g_other_dir;
std::function<void(FilePanel *, const std::string &)> g_open_dir;
int g_col_w[5] = {0};                              // widths of the columns dragged in the sort bar (0 = the default)
bool g_show_desc = true;                           // the descriptions after the names (the "Descriptions" button)
std::function<void(const std::string &, bool)> g_view_save;
}  // namespace

bool is_github(const std::string &pk) { return pk.rfind(kPrefix, 0) == 0; }

void set_account(const std::string &user, const std::string &token, bool ssh) {
    g_user = user;
    g_token = token;
    g_ssh = ssh;
}

void set_view(const std::string &widths, bool show_desc, std::function<void(const std::string &, bool)> save) {
    g_show_desc = show_desc;
    g_view_save = std::move(save);
    if (!widths.empty() && std::count(widths.begin(), widths.end(), ',') != 3) return;   // another set of columns
    int i = 1;                                     // column 0 (Name) takes the rest
    for (const char *s = widths.c_str(); *s && i < 5; ++i) {
        g_col_w[i] = std::max(0, std::atoi(s));
        const char *c = std::strchr(s, ',');
        if (!c) break;
        s = c + 1;
    }
}

void setup(std::function<std::string(FilePanel *)> other_dir, std::function<void(FilePanel *, const std::string &)> open_dir) {
    g_other_dir = std::move(other_dir);
    g_open_dir = std::move(open_dir);
}

#ifndef HAVE_GITHUB

bool available() { return false; }
GtkWidget *create(FilePanel *, const std::string &) { return nullptr; }
void delete_selected(FilePanel *) {}
void describe_selected(FilePanel *) {}
void create_repo(const std::string &, bool, const std::string &,
                 std::function<void(bool, const std::string &, const std::string &, const std::string &)> done) {
    done(false, "", "", "this OpusFM was built without GitHub (USE flag \"github\")");
}

void refresh_all() {}
#else

namespace {

SoupSession *session() {
    static SoupSession *s = nullptr;
    if (!s) {
        s = soup_session_new();
        soup_session_set_timeout(s, 20);
        soup_session_set_user_agent(s, "OpusFM");          // GitHub refuses requests without a User-Agent
    }
    return s;
}

void create_repo_impl(const std::string &name, bool priv, const std::string &description, bool with_readme,
                      std::function<void(bool, const std::string &, const std::string &, const std::string &)> done);

struct Repo {
    std::string name, full_name, description, language, pushed, ssh_url, https_url;
    int64_t stars = 0;
    bool priv = false, fork = false;
};

struct View {
    FilePanel *panel = nullptr;
    GtkWidget *root = nullptr, *list = nullptr, *title = nullptr, *state = nullptr, *search = nullptr;
    GtkWidget *head = nullptr, *body = nullptr, *status = nullptr;   // laid out like the lister's rows (arrange)
    std::vector<Repo> repos;                 // shown now
    std::vector<Repo> mine;                  // your repositories (kept while the search is shown)
    std::vector<Repo> loading;               // pages read so far
    GtkWidget *btn_mine = nullptr, *btn_all = nullptr, *btn_desc = nullptr;
    GtkColumnViewColumn *cols[5] = {};       // the sort bar's columns (their widths: apply_widths)
    bool global = false;                     // searching the whole GitHub
    std::string last_query;                  // the search shown now
    std::string search_title;
    GtkWidget *progress = nullptr, *bar = nullptr;   // the clone progress (bar + Cancel)
    gitops::Job job = 0;                     // the clone running now (0 = none)
    int pending = 0;
    bool dead = false;
};

std::set<View *> g_views;                    // the open GitHub tabs

void release(View *v) {
    if (v->dead && v->pending == 0) delete v;
}

void say(View *v, const std::string &text, bool error) {
    gtk_label_set_text(GTK_LABEL(v->state), text.c_str());
    gtk_widget_set_visible(v->state, !text.empty());
    if (error) gtk_widget_add_css_class(v->state, "error");
    else gtk_widget_remove_css_class(v->state, "error");
}

std::string str(JsonObject *o, const char *m) {
    if (!json_object_has_member(o, m) || json_object_get_null_member(o, m)) return "";
    return json_object_get_string_member_with_default(o, m, "");
}

// ---- laid out like a lister (as the Torrents tab): a sort bar like the column titles, one line per repository,
// the values under their titles, the status line at the bottom

struct Column { const char *title, *sort; int width; };
const Column kColumns[] = {
    {"Name", "name", 0},
    {"Language", "language", 120},
    {"Stars", "stars", 80},
    {"Updated", "updated", 110},
    {"Visibility", "visibility", 100},
};
constexpr int kCellStart = 9, kCellEnd = 8;        // like the header's buttons (see torrentpane)
std::string g_sort = "updated";                    // the column; "-" before it = the other way round
constexpr int kColumnCount = static_cast<int>(sizeof kColumns / sizeof kColumns[0]);

int col_width(int i) { return g_col_w[i] > 0 ? g_col_w[i] : kColumns[i].width; }

GtkWidget *cell(GtkWidget *row, int col, const std::string &text, const char *css) {
    GtkWidget *l = gtk_label_new(text.c_str());
    gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
    gtk_label_set_single_line_mode(GTK_LABEL(l), TRUE);
    gtk_label_set_width_chars(GTK_LABEL(l), 1);
    gtk_label_set_max_width_chars(GTK_LABEL(l), 1);
    gtk_widget_set_margin_start(l, kCellStart);
    gtk_widget_set_margin_end(l, kCellEnd);
    gtk_widget_set_size_request(l, std::max(1, col_width(col) - kCellStart - kCellEnd), -1);
    if (css) gtk_widget_add_css_class(l, css);
    gtk_box_append(GTK_BOX(row), l);
    return l;
}

GtkWidget *repo_row(const Repo &r, bool full) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(box, "gh-lrow");
    // Name: "name – description"
    GtkWidget *nm = gtk_label_new(nullptr);
    gchar *n = g_markup_escape_text((full && !r.full_name.empty() ? r.full_name : r.name).c_str(), -1);
    gchar *d = g_markup_escape_text(r.description.c_str(), -1);
    std::string markup = std::string("<b>") + n + "</b>" +
                         (r.description.empty() || !g_show_desc ? "" : std::string("  –  <span alpha=\"65%\">") + d + "</span>");
    g_free(n);
    g_free(d);
    gtk_label_set_markup(GTK_LABEL(nm), markup.c_str());
    gtk_label_set_xalign(GTK_LABEL(nm), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(nm), PANGO_ELLIPSIZE_END);
    gtk_label_set_single_line_mode(GTK_LABEL(nm), TRUE);
    gtk_label_set_width_chars(GTK_LABEL(nm), 1);
    gtk_label_set_max_width_chars(GTK_LABEL(nm), 1);
    gtk_widget_set_hexpand(nm, TRUE);
    // the Name cell: a small GitHub mark in front (like the state circle of the Torrents tab), then the name; one
    // child of the row, so the other cells stay children 1 … 4 (apply_widths)
    GtkWidget *ncell = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_hexpand(ncell, TRUE);
    gtk_widget_set_margin_start(ncell, kCellStart);
    gtk_widget_set_margin_end(ncell, kCellEnd);
    GtkWidget *mark = gtk_image_new_from_icon_name("opusfm-github-symbolic");
    gtk_widget_add_css_class(mark, "dim-label");
    gtk_box_append(GTK_BOX(ncell), mark);
    gtk_box_append(GTK_BOX(ncell), nm);
    gtk_box_append(GTK_BOX(box), ncell);
    cell(box, 1, r.language, "dim-label");
    cell(box, 2, "★ " + std::to_string(r.stars), "dim-label");
    cell(box, 3, r.pushed.size() >= 10 ? r.pushed.substr(0, 10) : r.pushed, "dim-label");
    cell(box, 4, std::string(r.priv ? "private" : "public") + (r.fork ? " · fork" : ""), r.priv ? "gh-private" : "dim-label");
    GtkWidget *row = gtk_list_box_row_new();
    gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
    return row;
}

// The repositories in the order of the sort bar (the usual way: name A → Z, the others more / newer first).
void sort_repos(std::vector<Repo> &rs) {
    bool rev = !g_sort.empty() && g_sort[0] == '-';
    std::string k = rev ? g_sort.substr(1) : g_sort;
    auto by_name = [](const Repo &a, const Repo &b) { return g_utf8_collate(a.name.c_str(), b.name.c_str()); };
    std::stable_sort(rs.begin(), rs.end(), [&](const Repo &a, const Repo &b) {
        int c = 0;
        if (k == "language") c = g_utf8_collate(a.language.c_str(), b.language.c_str());
        else if (k == "stars") c = a.stars > b.stars ? -1 : a.stars < b.stars ? 1 : 0;
        else if (k == "updated") c = a.pushed > b.pushed ? -1 : a.pushed < b.pushed ? 1 : 0;
        else if (k == "visibility") c = (a.priv != b.priv) ? (a.priv ? -1 : 1) : (a.fork != b.fork ? (a.fork ? 1 : -1) : 0);
        if (c == 0) c = by_name(a, b);
        return rev ? c > 0 : c < 0;
    });
}

// The status line: how many, private / forks; the selected one: its full name and description.
void update_status(View *v) {
    if (!v->status) return;
    std::string s;
    GtkListBoxRow *sel = gtk_list_box_get_selected_row(GTK_LIST_BOX(v->list));
    int idx = sel ? GPOINTER_TO_INT(g_object_get_data(G_OBJECT(sel), "repo")) : -1;
    if (idx >= 0 && static_cast<size_t>(idx) < v->repos.size()) {
        const Repo &r = v->repos[static_cast<size_t>(idx)];
        s = (r.full_name.empty() ? r.name : r.full_name) + (r.description.empty() ? "" : "  ·  " + r.description);
    } else {
        int priv = 0, forks = 0;
        for (const Repo &r : v->repos) { priv += r.priv; forks += r.fork; }
        s = std::to_string(v->repos.size()) + " repositories";
        if (priv) s += "  ·  " + std::to_string(priv) + " private";
        if (forks) s += "  ·  " + std::to_string(forks) + " forks";
    }
    gtk_label_set_text(GTK_LABEL(v->status), s.c_str());
}

void fill(View *v) {
    sort_repos(v->repos);
    while (GtkWidget *c = gtk_widget_get_first_child(v->list)) gtk_list_box_remove(GTK_LIST_BOX(v->list), c);
    for (size_t i = 0; i < v->repos.size(); ++i) {
        GtkWidget *row = repo_row(v->repos[i], v->global);
        g_object_set_data(G_OBJECT(row), "repo", GINT_TO_POINTER(static_cast<int>(i)));
        gtk_list_box_append(GTK_LIST_BOX(v->list), row);
    }
    std::string who = g_token.empty() ? g_user : (g_user.empty() ? std::string("you") : g_user);
    if (v->global) gtk_label_set_text(GTK_LABEL(v->title), v->search_title.c_str());
    else gtk_label_set_text(GTK_LABEL(v->title), (who + "  ·  " + std::to_string(v->repos.size()) + " repositories").c_str());
    if (GtkListBoxRow *first = gtk_list_box_get_row_at_index(GTK_LIST_BOX(v->list), 0))
        gtk_list_box_select_row(GTK_LIST_BOX(v->list), first);
    update_status(v);
}

void on_sort(GtkSorter *sorter, GtkSorterChange, gpointer p) {
    auto *v = static_cast<View *>(p);
    if (v->dead) return;
    GtkColumnViewColumn *col = gtk_column_view_sorter_get_primary_sort_column(GTK_COLUMN_VIEW_SORTER(sorter));
    auto *id = col ? static_cast<const char *>(g_object_get_data(G_OBJECT(col), "sort-id")) : nullptr;
    if (!id) return;
    bool asc = gtk_column_view_sorter_get_primary_sort_order(GTK_COLUMN_VIEW_SORTER(sorter)) == GTK_SORT_ASCENDING;
    bool usual = (std::string(id) == "name" || std::string(id) == "language") == asc;
    std::string order = usual ? id : std::string("-") + id;
    if (order == g_sort) return;
    g_sort = order;
    fill(v);
}

void sort_setup(GtkSignalListItemFactory *, GObject *, gpointer) {}

bool g_applying = false;                           // the widths are being put on the columns (no echo)

// The widths of the columns to every open tab: the sort bar's columns and the cells of every row (children 1 … 4
// of the row's box: repo_row).
void apply_widths() {
    g_applying = true;
    for (View *v : g_views) {
        for (int i = 1; i < kColumnCount; ++i)
            if (v->cols[i] && gtk_column_view_column_get_fixed_width(v->cols[i]) != col_width(i))
                gtk_column_view_column_set_fixed_width(v->cols[i], col_width(i));
        for (GtkWidget *row = v->list ? gtk_widget_get_first_child(v->list) : nullptr; row; row = gtk_widget_get_next_sibling(row)) {
            if (!GTK_IS_LIST_BOX_ROW(row)) continue;
            GtkWidget *box = gtk_list_box_row_get_child(GTK_LIST_BOX_ROW(row));
            int i = 0;
            for (GtkWidget *c = box ? gtk_widget_get_first_child(box) : nullptr; c; c = gtk_widget_get_next_sibling(c), ++i)
                if (i >= 1 && i < kColumnCount) gtk_widget_set_size_request(c, std::max(1, col_width(i) - kCellStart - kCellEnd), -1);
        }
    }
    g_applying = false;
}

void save_view() {
    if (!g_view_save) return;
    std::string s;
    bool any = false;
    for (int i = 1; i < kColumnCount; ++i) {
        if (i > 1) s += ",";
        s += std::to_string(g_col_w[i]);
        any = any || g_col_w[i] > 0;
    }
    g_view_save(any ? s : "", g_show_desc);
}

// A column dragged wider / narrower in the sort bar: the cells follow, the width is remembered.
void on_col_width(GObject *o, GParamSpec *, gpointer p) {
    if (g_applying) return;
    int i = GPOINTER_TO_INT(p);
    int w = gtk_column_view_column_get_fixed_width(GTK_COLUMN_VIEW_COLUMN(o));
    if (w <= 0 || w == col_width(i)) return;
    g_col_w[i] = std::max(40, w);
    apply_widths();
    save_view();
}

GtkWidget *sort_bar(View *v) {
    GtkSelectionModel *empty = GTK_SELECTION_MODEL(gtk_no_selection_new(G_LIST_MODEL(gtk_string_list_new(nullptr))));
    GtkWidget *cv = gtk_column_view_new(empty);
    gtk_widget_set_focusable(cv, FALSE);
    gtk_widget_set_vexpand(cv, FALSE);
    bool rev = !g_sort.empty() && g_sort[0] == '-';
    std::string key = rev ? g_sort.substr(1) : g_sort;
    bool alpha = key == "name" || key == "language";
    GtkColumnViewColumn *start = nullptr;
    for (int i = 0; i < kColumnCount; ++i) {
        const Column &c = kColumns[i];
        GtkListItemFactory *f = gtk_signal_list_item_factory_new();
        g_signal_connect(f, "setup", G_CALLBACK(sort_setup), nullptr);
        GtkColumnViewColumn *col = gtk_column_view_column_new(c.title, f);
        g_object_set_data(G_OBJECT(col), "sort-id", const_cast<char *>(c.sort));
        gtk_column_view_column_set_sorter(col, GTK_SORTER(gtk_custom_sorter_new(nullptr, nullptr, nullptr)));
        if (c.width == 0) gtk_column_view_column_set_expand(col, TRUE);
        else {                                       // dragged at its edge: the cells follow (on_col_width)
            gtk_column_view_column_set_fixed_width(col, col_width(i));
            gtk_column_view_column_set_resizable(col, TRUE);
            g_signal_connect(col, "notify::fixed-width", G_CALLBACK(on_col_width), GINT_TO_POINTER(i));
            v->cols[i] = col;
        }
        gtk_column_view_append_column(GTK_COLUMN_VIEW(cv), col);
        if (key == c.sort) start = col;
        g_object_unref(col);
    }
    if (start) gtk_column_view_sort_by_column(GTK_COLUMN_VIEW(cv), start,
                                              (alpha != rev) ? GTK_SORT_ASCENDING : GTK_SORT_DESCENDING);
    g_signal_connect(gtk_column_view_get_sorter(GTK_COLUMN_VIEW(cv)), "changed", G_CALLBACK(on_sort), v);
    return cv;
}

// The rows in the order of the lister's (the path line and the status line at the top or the bottom).
void arrange(View *v) {
    if (!v->head || !v->status || !v->body) return;
    GtkWidget *prev = nullptr;
    auto put = [&](GtkWidget *w) {
        gtk_box_reorder_child_after(GTK_BOX(v->root), w, prev);
        prev = w;
    };
    if (!FilePanel::path_at_bottom_) put(v->head);
    if (!FilePanel::status_at_bottom_) put(v->status);
    put(v->body);
    if (FilePanel::status_at_bottom_) put(v->status);
    if (FilePanel::path_at_bottom_) put(v->head);
    gtk_widget_set_margin_bottom(v->status, gtk_widget_get_next_sibling(v->status) ? 0 : 6);
}

void load_page(View *v, int page);

struct Req {
    View *v;
    int page;
    SoupMessage *msg;
};

void on_page(GObject *src, GAsyncResult *res, gpointer p) {
    auto *r = static_cast<Req *>(p);
    View *v = r->v;
    GError *err = nullptr;
    GBytes *b = soup_session_send_and_read_finish(SOUP_SESSION(src), res, &err);
    guint status = soup_message_get_status(r->msg);
    --v->pending;
    int got = 0;
    if (!v->dead) {
        if (err) {
            say(v, std::string("Cannot reach GitHub: ") + err->message, true);
        } else if (status == 401) {
            say(v, "GitHub did not accept the token (401). Settings → Services.", true);
        } else if (status == 403 || status == 429) {
            say(v, "GitHub refused (" + std::to_string(status) + "): too many requests without a token? Settings → Services.", true);
        } else if (status == 404) {
            say(v, "GitHub does not know the user \"" + g_user + "\" (404).", true);
        } else if (status != 200) {
            say(v, "GitHub answered HTTP " + std::to_string(status), true);
        } else if (b) {
            JsonParser *parser = json_parser_new();
            gsize len = 0;
            const char *data = static_cast<const char *>(g_bytes_get_data(b, &len));
            if (json_parser_load_from_data(parser, data, static_cast<gssize>(len), nullptr)) {
                JsonNode *root = json_parser_get_root(parser);
                if (root && JSON_NODE_HOLDS_ARRAY(root)) {
                    JsonArray *a = json_node_get_array(root);
                    got = static_cast<int>(json_array_get_length(a));
                    for (int i = 0; i < got; ++i) {
                        JsonObject *o = json_array_get_object_element(a, static_cast<guint>(i));
                        if (!o) continue;
                        Repo rp;
                        rp.name = str(o, "name");
                        rp.full_name = str(o, "full_name");
                        rp.description = str(o, "description");
                        rp.language = str(o, "language");
                        rp.pushed = str(o, "pushed_at");
                        rp.ssh_url = str(o, "ssh_url");
                        rp.https_url = str(o, "clone_url");
                        rp.stars = json_object_get_int_member_with_default(o, "stargazers_count", 0);
                        rp.priv = json_object_get_boolean_member_with_default(o, "private", FALSE);
                        rp.fork = json_object_get_boolean_member_with_default(o, "fork", FALSE);
                        v->loading.push_back(rp);
                    }
                }
            }
            g_object_unref(parser);
            if (got == 100 && r->page < 10) {
                load_page(v, r->page + 1);           // more pages
            } else {
                v->mine.swap(v->loading);
                v->loading.clear();
                if (!v->global) {
                    v->repos = v->mine;
                    say(v, "", false);
                    fill(v);
                }
            }
        }
    }
    if (err) g_error_free(err);
    if (b) g_bytes_unref(b);
    g_object_unref(r->msg);
    delete r;
    release(v);
}

void load_page(View *v, int page) {
    std::string url;
    if (!g_token.empty())
        url = "https://api.github.com/user/repos?per_page=100&sort=pushed&affiliation=owner,collaborator,organization_member&page=";
    else
        url = "https://api.github.com/users/" + g_user + "/repos?per_page=100&sort=pushed&page=";
    url += std::to_string(page);
    SoupMessage *msg = soup_message_new("GET", url.c_str());
    if (!msg) {
        say(v, "Not a valid GitHub user name.", true);
        return;
    }
    SoupMessageHeaders *h = soup_message_get_request_headers(msg);
    soup_message_headers_replace(h, "Accept", "application/vnd.github+json");
    soup_message_headers_replace(h, "X-GitHub-Api-Version", "2022-11-28");
    if (!g_token.empty()) soup_message_headers_replace(h, "Authorization", ("Bearer " + g_token).c_str());
    ++v->pending;
    soup_session_send_and_read_async(session(), msg, G_PRIORITY_DEFAULT, nullptr, on_page, new Req{v, page, msg});
}

Repo parse_repo(JsonObject *o) {
    Repo rp;
    rp.name = str(o, "name");
    rp.full_name = str(o, "full_name");
    rp.description = str(o, "description");
    rp.language = str(o, "language");
    rp.pushed = str(o, "pushed_at");
    rp.ssh_url = str(o, "ssh_url");
    rp.https_url = str(o, "clone_url");
    rp.stars = json_object_get_int_member_with_default(o, "stargazers_count", 0);
    rp.priv = json_object_get_boolean_member_with_default(o, "private", FALSE);
    rp.fork = json_object_get_boolean_member_with_default(o, "fork", FALSE);
    return rp;
}

struct SearchReq {
    View *v;
    std::string query;
    SoupMessage *msg;
};

void on_search_done(GObject *src, GAsyncResult *res, gpointer p) {
    auto *r = static_cast<SearchReq *>(p);
    View *v = r->v;
    GError *err = nullptr;
    GBytes *b = soup_session_send_and_read_finish(SOUP_SESSION(src), res, &err);
    guint status = soup_message_get_status(r->msg);
    --v->pending;
    if (!v->dead && v->global) {
        if (err) {
            say(v, std::string("Cannot reach GitHub: ") + err->message, true);
        } else if (status == 403 || status == 429) {
            say(v, "GitHub allows only a few searches a minute (more with a token): wait a moment and press Enter again.", true);
        } else if (status == 422) {
            say(v, "GitHub did not understand the search.", true);
        } else if (status != 200) {
            say(v, "GitHub answered HTTP " + std::to_string(status), true);
        } else if (b) {
            JsonParser *parser = json_parser_new();
            gsize len = 0;
            const char *data = static_cast<const char *>(g_bytes_get_data(b, &len));
            v->repos.clear();
            int64_t total = 0;
            if (json_parser_load_from_data(parser, data, static_cast<gssize>(len), nullptr)) {
                JsonNode *root = json_parser_get_root(parser);
                if (root && JSON_NODE_HOLDS_OBJECT(root)) {
                    JsonObject *o = json_node_get_object(root);
                    total = json_object_get_int_member_with_default(o, "total_count", 0);
                    if (json_object_has_member(o, "items")) {
                        JsonArray *a = json_object_get_array_member(o, "items");
                        for (guint i = 0; i < json_array_get_length(a); ++i)
                            if (JsonObject *it = json_array_get_object_element(a, i)) v->repos.push_back(parse_repo(it));
                    }
                }
            }
            g_object_unref(parser);
            v->last_query = r->query;
            v->search_title = "GitHub search: " + r->query + "  ·  " + std::to_string(total) + " found, the " +
                              std::to_string(v->repos.size()) + " with most stars shown";
            say(v, v->repos.empty() ? "Nothing found." : "", false);
            fill(v);
        }
    }
    if (err) g_error_free(err);
    if (b) g_bytes_unref(b);
    g_object_unref(r->msg);
    delete r;
    release(v);
}

void search(View *v) {
    std::string q = gtk_editable_get_text(GTK_EDITABLE(v->search));
    if (q.empty()) {
        say(v, "Type what to look for (e.g. \"file manager language:c++\") and press Enter.", false);
        return;
    }
    if (v->pending) {
        say(v, "Still busy with the previous request: press Enter again in a moment.", false);
        return;
    }
    gchar *esc = g_uri_escape_string(q.c_str(), nullptr, FALSE);
    std::string url = std::string("https://api.github.com/search/repositories?sort=stars&order=desc&per_page=50&q=") + esc;
    g_free(esc);
    SoupMessage *msg = soup_message_new("GET", url.c_str());
    if (!msg) return;
    SoupMessageHeaders *h = soup_message_get_request_headers(msg);
    soup_message_headers_replace(h, "Accept", "application/vnd.github+json");
    soup_message_headers_replace(h, "X-GitHub-Api-Version", "2022-11-28");
    if (!g_token.empty()) soup_message_headers_replace(h, "Authorization", ("Bearer " + g_token).c_str());
    say(v, "Searching GitHub for \"" + q + "\" …", false);
    ++v->pending;
    soup_session_send_and_read_async(session(), msg, G_PRIORITY_DEFAULT, nullptr, on_search_done, new SearchReq{v, q, msg});
}

void set_mode(View *v, bool global) {
    if (v->global == global) return;
    v->global = global;
    gtk_editable_set_text(GTK_EDITABLE(v->search), "");
    g_object_set(v->search, "placeholder-text", global ? "Search GitHub, Enter" : "Type to filter", nullptr);
    v->last_query.clear();
    if (global) {
        v->repos.clear();
        v->search_title = "GitHub search";
        say(v, "Type what to look for (e.g. \"file manager language:c++\") and press Enter.", false);
    } else {
        v->repos = v->mine;
        say(v, "", false);
    }
    fill(v);
    if (!global && v->mine.empty()) {
        v->loading.clear();
        if (!v->pending) load_page(v, 1);
    }
    gtk_widget_grab_focus(global ? v->search : v->list);
}

void reload(View *v) {
    if (v->global) {
        v->last_query.clear();
        search(v);
        return;
    }
    if (g_token.empty() && g_user.empty()) {
        say(v, "Enter your GitHub user name (and a token for private repositories) in Settings → Services.", true);
        return;
    }
    if (v->pending) return;
    v->loading.clear();
    say(v, "Loading the repositories…", false);
    load_page(v, 1);
}

const Repo *selected(View *v) {
    GtkListBoxRow *row = gtk_list_box_get_selected_row(GTK_LIST_BOX(v->list));
    if (!row) return nullptr;
    size_t i = static_cast<size_t>(GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "repo")));
    return i < v->repos.size() ? &v->repos[i] : nullptr;
}

// One request to the GitHub API: done(HTTP status, parsed JSON (null when none), error text).
struct ApiReq {
    std::function<void(guint, JsonNode *, const std::string &)> done;
    SoupMessage *msg;
};

void on_api(GObject *src, GAsyncResult *res, gpointer p) {
    auto *r = static_cast<ApiReq *>(p);
    GError *err = nullptr;
    GBytes *b = soup_session_send_and_read_finish(SOUP_SESSION(src), res, &err);
    guint status = err ? 0 : soup_message_get_status(r->msg);
    JsonParser *parser = nullptr;
    JsonNode *root = nullptr;
    std::string message = err ? err->message : "";
    if (b && g_bytes_get_size(b) > 0) {
        parser = json_parser_new();
        gsize len = 0;
        const char *data = static_cast<const char *>(g_bytes_get_data(b, &len));
        if (json_parser_load_from_data(parser, data, static_cast<gssize>(len), nullptr)) {
            root = json_parser_get_root(parser);
            if (root && JSON_NODE_HOLDS_OBJECT(root) && message.empty())
                message = str(json_node_get_object(root), "message");   // GitHub's own words on an error
        }
    }
    r->done(status, root, message);
    if (parser) g_object_unref(parser);
    if (b) g_bytes_unref(b);
    if (err) g_error_free(err);
    g_object_unref(r->msg);
    delete r;
}

void api(const char *method, const std::string &url, const std::string &body,
         std::function<void(guint, JsonNode *, const std::string &)> done) {
    SoupMessage *msg = soup_message_new(method, url.c_str());
    if (!msg) {
        done(0, nullptr, "bad address");
        return;
    }
    SoupMessageHeaders *h = soup_message_get_request_headers(msg);
    soup_message_headers_replace(h, "Accept", "application/vnd.github+json");
    soup_message_headers_replace(h, "X-GitHub-Api-Version", "2022-11-28");
    if (!g_token.empty()) soup_message_headers_replace(h, "Authorization", ("Bearer " + g_token).c_str());
    if (!body.empty()) {
        GBytes *bb = g_bytes_new(body.data(), body.size());
        soup_message_set_request_body_from_bytes(msg, "application/json", bb);
        g_bytes_unref(bb);
    }
    soup_session_send_and_read_async(session(), msg, G_PRIORITY_DEFAULT, nullptr, on_api, new ApiReq{std::move(done), msg});
}

void show_progress(View *v, bool on) {
    gtk_widget_set_visible(v->progress, on);
    if (on) gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(v->bar), 0.0);
    stripes::set(v->bar, on);
}

// "Receiving objects:  45% (1200/2650), 3.20 MiB | 1.10 MiB/s" -> the bar (receiving = 0–90 %, the rest after)
void on_progress_line(View *v, const std::string &line) {
    size_t pc = line.find('%');
    if (pc == std::string::npos) return;
    size_t st = pc;
    while (st > 0 && g_ascii_isdigit(line[st - 1])) --st;
    double f = std::atof(line.c_str() + st) / 100.0;
    double total = f;
    if (line.rfind("Receiving", 0) == 0) total = f * 0.9;
    else if (line.rfind("Resolving", 0) == 0 || line.rfind("Updating files", 0) == 0) total = 0.9 + f * 0.1;
    else total = f * 0.05;                     // counting / compressing on the server
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(v->bar), total);
    gtk_progress_bar_set_text(GTK_PROGRESS_BAR(v->bar), line.c_str());
}

void start_clone(View *v, const std::string &name, const std::string &url, const std::string &target,
                 const std::string &https_fallback) {
    say(v, "", false);
    show_progress(v, true);
    gtk_progress_bar_set_text(GTK_PROGRESS_BAR(v->bar), ("Cloning " + name + " …").c_str());
    ++v->pending;
    v->job = gitops::clone(url, target, g_token, [v](const std::string &line) {
        if (!v->dead) on_progress_line(v, line);
    }, [v, name, target, url, https_fallback](bool ok, const std::string &msg) {
        --v->pending;
        if (!v->dead) {
            v->job = 0;
            show_progress(v, false);
            if (ok) {
                if (g_open_dir) g_open_dir(v->panel, target);
            } else if (msg == "cancelled") {
                say(v, "Cloning of " + name + " cancelled.", false);
                gchar *rm = g_strdup_printf("rm -rf -- '%s'", target.c_str());   // the half-cloned folder
                if (target.find('\'') == std::string::npos) g_spawn_command_line_async(rm, nullptr);
                g_free(rm);
            } else if (!https_fallback.empty() && msg.find("Permission denied (publickey)") != std::string::npos &&
                       !g_token.empty()) {
                // the SSH key was refused: once more over HTTPS with the token
                say(v, "GitHub refused the SSH key; cloning over HTTPS with the token instead.", false);
                start_clone(v, name, https_fallback, target, "");
            } else {
                say(v, "Clone of " + name + " failed:\n" + msg, true);
            }
        }
        release(v);
    });
    if (!v->job) {
        --v->pending;
        show_progress(v, false);
    }
}

void open_or_clone(View *v) {
    const Repo *r = selected(v);
    if (!r) return;
    if (v->job) {
        say(v, "A clone is running: wait for it, or cancel it.", false);
        return;
    }
    std::string dir = g_other_dir ? g_other_dir(v->panel) : "";
    if (dir.empty()) {
        say(v, "The other lister must show a local folder: the repository is cloned there.", true);
        return;
    }
    std::string target = dir + "/" + r->name;
    if (g_file_test(target.c_str(), G_FILE_TEST_IS_DIR)) {     // already there: open it
        if (g_open_dir) g_open_dir(v->panel, target);
        return;
    }
    bool ssh = g_ssh && !v->global;                             // others' repositories: HTTPS
    start_clone(v, r->name, ssh ? r->ssh_url : r->https_url, target, ssh ? r->https_url : "");
}

void on_cancel_clone(GtkButton *, gpointer p) {
    auto *v = static_cast<View *>(p);
    if (v->job) gitops::cancel(v->job);
}

// Delete: GitHub deletes a repository for good, so the full name must be typed (as on github.com).
void ask_delete(View *v) {
    const Repo *r = selected(v);
    if (!r || v->global) return;
    if (g_token.empty()) {
        say(v, "Deleting needs a token with the delete_repo scope (Settings → Services).", true);
        return;
    }
    std::string full = r->full_name.empty() ? r->name : r->full_name;
    std::string q = "This deletes " + full + " on GitHub FOR GOOD: code, issues, history. A local clone stays.\n\n"
                    "Type the full name (" + full + ") to confirm:";
    ++v->pending;
    fileops::prompt_text(v->panel->window(), "Delete repository", q.c_str(), "", [v, full](const std::string &typed) {
        if (!v->dead && typed == full) {
            say(v, "Deleting " + full + " …", false);
            ++v->pending;
            api("DELETE", "https://api.github.com/repos/" + full, "", [v, full](guint st, JsonNode *, const std::string &m) {
                --v->pending;
                if (!v->dead) {
                    if (st == 204) {
                        auto gone = [&full](const Repo &x) { return (x.full_name.empty() ? x.name : x.full_name) == full; };
                        v->mine.erase(std::remove_if(v->mine.begin(), v->mine.end(), gone), v->mine.end());
                        v->repos.erase(std::remove_if(v->repos.begin(), v->repos.end(), gone), v->repos.end());
                        say(v, full + " is deleted.", false);
                        fill(v);
                    } else if (st == 403 || st == 404) {
                        say(v, "GitHub did not delete it (" + std::to_string(st) + "): the token needs the delete_repo "
                               "scope (classic) or Administration: write. " + m, true);
                    } else {
                        say(v, "Delete failed (" + std::to_string(st) + "): " + m, true);
                    }
                }
                release(v);
            });
        } else if (!v->dead && !typed.empty()) {
            say(v, "The name did not match: nothing deleted.", false);
        }
        --v->pending;
        release(v);
    });
}

// + : a new repository on GitHub (asks the name and private / public), then it is cloned into the other lister.
void ask_new(View *v) {
    if (g_token.empty()) {
        say(v, "A new repository needs a token (repo scope, or Administration: write) in Settings → Services.", true);
        return;
    }
    ++v->pending;
    fileops::prompt_text(v->panel->window(), "New repository", "Name of the new repository on GitHub:", "",
                         [v](const std::string &name) {
        if (!v->dead && !name.empty()) {
            ++v->pending;
            fileops::prompt_text(v->panel->window(), "New repository", ("Description of " + name + " (may stay empty):").c_str(), "",
                                 [v, name](const std::string &desc) {
                if (!v->dead) {
                    ++v->pending;
                    fileops::ask(v->panel->window(), "New repository", "Who may see " + name + "?",
                                 {"Cancel", "Private", "Public"}, 1, 0, [v, name, desc](int answer) {
                        if (!v->dead && (answer == 1 || answer == 2)) {
                            bool priv = answer == 1;
                            ++v->pending;
                            create_repo_impl(name, priv, desc, true, [v, name, desc, priv](bool ok, const std::string &ssh_url,
                                                                                      const std::string &https_url, const std::string &m) {
                                --v->pending;
                                if (!v->dead) {
                                    if (!ok) {
                                        say(v, "GitHub did not create " + name + ": " + m, true);
                                    } else {
                                        Repo r;
                                        r.name = name;
                                        r.description = desc;
                                        r.ssh_url = ssh_url;
                                        r.https_url = https_url;
                                        r.priv = priv;
                                        v->mine.insert(v->mine.begin(), r);
                                        if (!v->global) {
                                            v->repos = v->mine;
                                            fill(v);
                                            open_or_clone(v);       // the new one is the first row: clone it
                                        }
                                    }
                                }
                                release(v);
                            });
                        }
                        --v->pending;
                        release(v);
                    });
                }
                --v->pending;
                release(v);
            }, true);
        }
        --v->pending;
        release(v);
    });
}

// F2 in the tab: the description of the selected repository (changed on GitHub).
void ask_description(View *v) {
    const Repo *r = selected(v);
    if (!r || v->global) return;
    if (g_token.empty()) {
        say(v, "Changing the description needs a token (Settings → Services).", true);
        return;
    }
    std::string full = r->full_name.empty() ? r->name : r->full_name;
    ++v->pending;
    fileops::prompt_text(v->panel->window(), "Description", ("Description of " + full + ":").c_str(), r->description.c_str(),
                         [v, full](const std::string &desc) {
        if (!v->dead) {
            JsonBuilder *b = json_builder_new();
            json_builder_begin_object(b);
            json_builder_set_member_name(b, "description");
            json_builder_add_string_value(b, desc.c_str());
            json_builder_end_object(b);
            JsonNode *n = json_builder_get_root(b);
            JsonGenerator *g = json_generator_new();
            json_generator_set_root(g, n);
            gchar *t = json_generator_to_data(g, nullptr);
            std::string body = t ? t : "";
            g_free(t);
            json_node_unref(n);
            g_object_unref(g);
            g_object_unref(b);
            ++v->pending;
            api("PATCH", "https://api.github.com/repos/" + full, body, [v, full, desc](guint st, JsonNode *, const std::string &m) {
                --v->pending;
                if (!v->dead) {
                    if (st == 200) {
                        for (auto *list : {&v->mine, &v->repos})
                            for (Repo &x : *list)
                                if ((x.full_name.empty() ? x.name : x.full_name) == full) x.description = desc;
                        say(v, "", false);
                        fill(v);
                    } else {
                        say(v, "GitHub did not change the description (" + std::to_string(st) + "): " + m, true);
                    }
                }
                release(v);
            });
        }
        --v->pending;
        release(v);
    }, true);
}

gboolean on_key(GtkEventControllerKey *, guint key, guint, GdkModifierType mods, gpointer p) {
    auto *v = static_cast<View *>(p);
    if (mods & (GDK_CONTROL_MASK | GDK_ALT_MASK)) return FALSE;
    if (key == GDK_KEY_Delete || key == GDK_KEY_KP_Delete) {
        ask_delete(v);
        return TRUE;
    }
    if (key == GDK_KEY_F2) {
        ask_description(v);
        return TRUE;
    }
    if (key == GDK_KEY_Return || key == GDK_KEY_KP_Enter) {
        std::string q = gtk_editable_get_text(GTK_EDITABLE(v->search));
        if (v->global && !q.empty() && q != v->last_query) search(v);   // a new search typed: search first
        else open_or_clone(v);
        return TRUE;
    }
    // typing goes to the filter
    gunichar c = gdk_keyval_to_unicode(key);
    if (c >= 32 && c != 127) {
        char buf[8] = {};
        g_unichar_to_utf8(c, buf);
        std::string t = gtk_editable_get_text(GTK_EDITABLE(v->search));
        t += buf;
        gtk_editable_set_text(GTK_EDITABLE(v->search), t.c_str());
        return TRUE;
    }
    if (key == GDK_KEY_BackSpace) {
        std::string t = gtk_editable_get_text(GTK_EDITABLE(v->search));
        if (!t.empty()) {
            const char *s = t.c_str();
            const char *last = g_utf8_find_prev_char(s, s + t.size());
            t.resize(last ? static_cast<size_t>(last - s) : 0);
            gtk_editable_set_text(GTK_EDITABLE(v->search), t.c_str());
        }
        return TRUE;
    }
    if (key == GDK_KEY_Escape && *gtk_editable_get_text(GTK_EDITABLE(v->search))) {
        gtk_editable_set_text(GTK_EDITABLE(v->search), "");
        return TRUE;
    }
    return FALSE;
}

gboolean filter_row(GtkListBoxRow *row, gpointer p) {
    auto *v = static_cast<View *>(p);
    if (v->global) return TRUE;                      // the search itself chose the rows
    const char *q = gtk_editable_get_text(GTK_EDITABLE(v->search));
    if (!q || !*q) return TRUE;
    size_t i = static_cast<size_t>(GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "repo")));
    if (i >= v->repos.size()) return TRUE;
    gchar *hay = g_utf8_casefold((v->repos[i].name + " " + v->repos[i].description).c_str(), -1);
    gchar *need = g_utf8_casefold(q, -1);
    bool hit = strstr(hay, need) != nullptr;
    g_free(hay);
    g_free(need);
    return hit;
}

void on_search(GtkEditable *, gpointer p) {
    auto *v = static_cast<View *>(p);
    if (v->global) return;
    gtk_list_box_invalidate_filter(GTK_LIST_BOX(v->list));
    for (int i = 0;; ++i) {                          // the first row still shown gets the cursor
        GtkListBoxRow *row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(v->list), i);
        if (!row) break;
        if (filter_row(row, v)) {
            gtk_list_box_select_row(GTK_LIST_BOX(v->list), row);
            break;
        }
    }
}

GtkWidget *head_button(const char *icon, const char *tip, GCallback cb, View *v) {
    GtkWidget *b = gtk_button_new_from_icon_name(icon);
    gtk_widget_add_css_class(b, "flat");
    gtk_widget_set_focusable(b, FALSE);
    gtk_widget_set_tooltip_text(b, tip);
    g_signal_connect(b, "clicked", cb, v);
    return b;
}

void on_btn_reload(GtkButton *, gpointer p) { reload(static_cast<View *>(p)); }
void on_btn_new(GtkButton *, gpointer p) { ask_new(static_cast<View *>(p)); }
void on_btn_delete(GtkButton *, gpointer p) { ask_delete(static_cast<View *>(p)); }
void on_entry_activate(GtkEditable *, gpointer p) {
    auto *v = static_cast<View *>(p);
    if (v->global) search(v);
    else gtk_widget_grab_focus(v->list);
}
void on_mode(GtkToggleButton *b, gpointer p) {
    auto *v = static_cast<View *>(p);
    if (!gtk_toggle_button_get_active(b)) return;
    set_mode(v, GTK_WIDGET(b) == v->btn_all);
}
void on_btn_open(GtkButton *, gpointer p) { open_or_clone(static_cast<View *>(p)); }
void on_btn_folder(GtkButton *, gpointer p) { static_cast<View *>(p)->panel->close_chat(); }
void on_row_activated(GtkListBox *, GtkListBoxRow *, gpointer p) { open_or_clone(static_cast<View *>(p)); }
void on_destroy(GtkWidget *, gpointer p) {
    auto *v = static_cast<View *>(p);
    v->dead = true;
    g_views.erase(v);
    if (v->job) gitops::cancel(v->job);
    release(v);
}

void create_repo_impl(const std::string &name, bool priv, const std::string &description, bool with_readme,
                      std::function<void(bool, const std::string &, const std::string &, const std::string &)> done) {
    JsonBuilder *b = json_builder_new();
    json_builder_begin_object(b);
    json_builder_set_member_name(b, "name");
    json_builder_add_string_value(b, name.c_str());
    json_builder_set_member_name(b, "private");
    json_builder_add_boolean_value(b, priv);
    json_builder_set_member_name(b, "auto_init");          // with a README: the clone has a first commit and "main"
    json_builder_add_boolean_value(b, with_readme);         // (not for Publish: the folder brings its own history)
    if (!description.empty()) {
        json_builder_set_member_name(b, "description");
        json_builder_add_string_value(b, description.c_str());
    }
    json_builder_end_object(b);
    JsonNode *n = json_builder_get_root(b);
    JsonGenerator *g = json_generator_new();
    json_generator_set_root(g, n);
    gchar *t = json_generator_to_data(g, nullptr);
    std::string body = t ? t : "";
    g_free(t);
    json_node_unref(n);
    g_object_unref(g);
    g_object_unref(b);
    api("POST", "https://api.github.com/user/repos", body, [done](guint st, JsonNode *root, const std::string &m) {
        if (st == 201 && root && JSON_NODE_HOLDS_OBJECT(root)) {
            JsonObject *o = json_node_get_object(root);
            done(true, str(o, "ssh_url"), str(o, "clone_url"), "");
        } else {
            std::string why = m;
            if (st == 403 || st == 404) why = "the token may not create repositories (repo scope / Administration: write). " + m;
            if (st == 422) why = "the name is taken or not allowed. " + m;
            done(false, "", "", why.empty() ? "HTTP " + std::to_string(st) : why);
        }
    });
}

}  // namespace

bool available() { return true; }

void refresh_all() {
    for (View *v : g_views)
        if (!v->dead) {
            v->mine.clear();
            if (!v->global) reload(v);
        }
}

void describe_selected(FilePanel *tab) {
    GtkWidget *root = tab ? tab->chat_widget() : nullptr;
    if (auto *v = root ? static_cast<View *>(g_object_get_data(G_OBJECT(root), "github-view")) : nullptr) ask_description(v);
}

void delete_selected(FilePanel *tab) {
    GtkWidget *root = tab ? tab->chat_widget() : nullptr;
    if (auto *v = root ? static_cast<View *>(g_object_get_data(G_OBJECT(root), "github-view")) : nullptr) ask_delete(v);
}

void create_repo(const std::string &name, bool priv, const std::string &description,
                 std::function<void(bool, const std::string &, const std::string &, const std::string &)> done) {
    if (g_token.empty()) {
        done(false, "", "", "a token is needed (Settings → Services → GitHub)");
        return;
    }
    create_repo_impl(name, priv, description, false, std::move(done));   // empty: Publish pushes into it
}

GtkWidget *create(FilePanel *panel, const std::string &) {
    static bool css = false;
    if (!css) {
        css = true;
        GtkCssProvider *cp = gtk_css_provider_new();
        gtk_css_provider_load_from_string(cp,
            /* the head stands where the lister has its path line (as high: create), the sort bar under it */
            ".gh-head { padding: 0 10px; }"
            ".gh-head .title { font-weight: 700; }"
            /* one line: the top and bottom come from main (apply_ui_css); the cells have the header's sides */
            ".gh-lrow { padding-left: 0; padding-right: 0; }"
            "list.gh-list > row { padding: 0; min-height: 0; }"
            "row:not(:selected) > .gh-lrow label.gh-private { color: #ffa348; }"
            ".gh-state { padding: 10px; }");
        gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_unref(cp);
    }
    auto *v = new View;
    v->panel = panel;
    v->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);   // the gap between the rows of the lister

    GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_add_css_class(head, "gh-head");
    GtkWidget *name = gtk_label_new("GitHub");
    gtk_widget_add_css_class(name, "title");
    gtk_box_append(GTK_BOX(head), name);
    v->title = gtk_label_new("");                        // who · how many (fill), or what was searched
    gtk_widget_add_css_class(v->title, "dim-label");
    gtk_label_set_xalign(GTK_LABEL(v->title), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(v->title), PANGO_ELLIPSIZE_END);
    gtk_label_set_width_chars(GTK_LABEL(v->title), 1);
    gtk_widget_set_margin_start(v->title, 8);
    gtk_widget_set_hexpand(v->title, TRUE);
    gtk_box_append(GTK_BOX(head), v->title);
    v->btn_mine = gtk_toggle_button_new_with_label("Mine");
    v->btn_all = gtk_toggle_button_new_with_label("All of GitHub");
    gtk_toggle_button_set_group(GTK_TOGGLE_BUTTON(v->btn_all), GTK_TOGGLE_BUTTON(v->btn_mine));
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(v->btn_mine), TRUE);
    for (GtkWidget *b : {v->btn_mine, v->btn_all}) {
        gtk_widget_set_focusable(b, FALSE);
        g_signal_connect(b, "toggled", G_CALLBACK(on_mode), v);
    }
    GtkWidget *modes = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(modes, "linked");
    gtk_box_append(GTK_BOX(modes), v->btn_mine);
    gtk_box_append(GTK_BOX(modes), v->btn_all);
    gtk_box_append(GTK_BOX(head), modes);
    v->search = gtk_search_entry_new();
    g_signal_connect(v->search, "activate", G_CALLBACK(on_entry_activate), v);
    g_object_set(v->search, "placeholder-text", "Type to filter", nullptr);
    gtk_widget_set_size_request(v->search, 180, -1);   // the head is full: the Descriptions button took its 40 px
    g_signal_connect(v->search, "search-changed", G_CALLBACK(on_search), v);
    gtk_box_append(GTK_BOX(head), v->search);
    v->btn_desc = gtk_toggle_button_new();             // the descriptions after the names: on / off (an icon: the
    gtk_button_set_icon_name(GTK_BUTTON(v->btn_desc), "opusfm-text-lines-symbolic");   // head is full already)
    gtk_widget_add_css_class(v->btn_desc, "flat");
    gtk_widget_set_focusable(v->btn_desc, FALSE);
    gtk_widget_set_tooltip_text(v->btn_desc, "Descriptions after the names of the repositories (off: the names only)");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(v->btn_desc), g_show_desc);
    gtk_widget_set_opacity(v->btn_desc, g_show_desc ? 1.0 : 0.4);   // off: dimmed (the theme shows no pressed flat button)
    g_signal_connect(v->btn_desc, "toggled", G_CALLBACK(+[](GtkToggleButton *b, gpointer) {
        bool on = gtk_toggle_button_get_active(b);
        if (on == g_show_desc) return;
        g_show_desc = on;
        for (View *o : g_views) {                    // every open GitHub tab
            if (o->btn_desc && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(o->btn_desc)) != on)
                gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(o->btn_desc), on);
            if (o->btn_desc) gtk_widget_set_opacity(o->btn_desc, on ? 1.0 : 0.4);
            fill(o);
        }
        save_view();
    }), nullptr);
    gtk_box_append(GTK_BOX(head), v->btn_desc);
    gtk_box_append(GTK_BOX(head), head_button("opusfm-add-symbolic", "New repository on GitHub (then cloned)", G_CALLBACK(on_btn_new), v));
    gtk_box_append(GTK_BOX(head), head_button("opusfm-download-symbolic", "Clone / open (Enter)", G_CALLBACK(on_btn_open), v));
    gtk_box_append(GTK_BOX(head), head_button("opusfm-trash-symbolic", "Delete the repository on GitHub (Delete; asks for its name)", G_CALLBACK(on_btn_delete), v));
    gtk_box_append(GTK_BOX(head), head_button("opusfm-refresh-symbolic", "Load the list again", G_CALLBACK(on_btn_reload), v));
    gtk_box_append(GTK_BOX(head), head_button("opusfm-folder-symbolic", "Close: this tab shows a folder again", G_CALLBACK(on_btn_folder), v));
    gtk_box_append(GTK_BOX(v->root), head);
    // as high as the path line of the lister, measured when shown (fonts may have changed meanwhile)
    g_signal_connect(head, "map", G_CALLBACK(+[](GtkWidget *w, gpointer p) {
        auto *v = static_cast<View *>(p);
        if (v->panel) gtk_widget_set_size_request(w, -1, v->panel->path_row_height());
        arrange(v);                                      // the layout settings may have changed meanwhile
    }), v);
    v->head = head;
    v->body = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);  // the sort bar and the list: one block, like the lister's
    gtk_widget_set_vexpand(v->body, TRUE);
    gtk_box_append(GTK_BOX(v->root), v->body);
    gtk_box_append(GTK_BOX(v->body), sort_bar(v));

    v->state = gtk_label_new("");
    gtk_widget_add_css_class(v->state, "gh-state");
    gtk_label_set_wrap(GTK_LABEL(v->state), TRUE);
    gtk_label_set_xalign(GTK_LABEL(v->state), 0.0f);
    gtk_widget_set_visible(v->state, FALSE);
    gtk_box_append(GTK_BOX(v->body), v->state);

    v->progress = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_add_css_class(v->progress, "gh-state");
    v->bar = gtk_progress_bar_new();
    gtk_progress_bar_set_show_text(GTK_PROGRESS_BAR(v->bar), TRUE);
    gtk_progress_bar_set_ellipsize(GTK_PROGRESS_BAR(v->bar), PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(v->bar, TRUE);
    gtk_widget_set_valign(v->bar, GTK_ALIGN_CENTER);
    GtkWidget *cancel = gtk_button_new_with_label("Cancel");
    g_signal_connect(cancel, "clicked", G_CALLBACK(on_cancel_clone), v);
    gtk_box_append(GTK_BOX(v->progress), v->bar);
    gtk_box_append(GTK_BOX(v->progress), cancel);
    gtk_widget_set_visible(v->progress, FALSE);
    gtk_box_append(GTK_BOX(v->body), v->progress);

    v->list = gtk_list_box_new();
    gtk_widget_add_css_class(v->list, "gh-list");
    g_signal_connect(v->list, "row-selected", G_CALLBACK(+[](GtkListBox *, GtkListBoxRow *, gpointer p) {
        update_status(static_cast<View *>(p));
    }), v);
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(v->list), GTK_SELECTION_BROWSE);
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(v->list), FALSE);
    gtk_list_box_set_filter_func(GTK_LIST_BOX(v->list), filter_row, v, nullptr);
    g_signal_connect(v->list, "row-activated", G_CALLBACK(on_row_activated), v);
    GtkEventController *k = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(k, GTK_PHASE_CAPTURE);
    g_signal_connect(k, "key-pressed", G_CALLBACK(on_key), v);
    gtk_widget_add_controller(v->list, k);
    GtkWidget *sw = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), v->list);
    // the viewport would scroll to the focused widget (the whole list = its top) on every click
    if (GtkWidget *vp = gtk_scrolled_window_get_child(GTK_SCROLLED_WINDOW(sw)); vp && GTK_IS_VIEWPORT(vp))
        gtk_viewport_set_scroll_to_focus(GTK_VIEWPORT(vp), FALSE);
    gtk_widget_set_vexpand(sw, TRUE);
    gtk_box_append(GTK_BOX(v->body), sw);

    // the status line: the same look and place as the lister's (Settings → the status line at the top / bottom)
    v->status = gtk_label_new("");
    gtk_widget_add_css_class(v->status, "pane-status");
    gtk_label_set_xalign(GTK_LABEL(v->status), 0.5f);
    gtk_widget_set_hexpand(v->status, TRUE);
    gtk_label_set_ellipsize(GTK_LABEL(v->status), PANGO_ELLIPSIZE_MIDDLE);
    gtk_label_set_width_chars(GTK_LABEL(v->status), 1);
    gtk_widget_set_margin_start(v->status, 6);
    gtk_widget_set_margin_end(v->status, 6);
    gtk_box_append(GTK_BOX(v->root), v->status);
    arrange(v);

    g_object_set_data(G_OBJECT(v->root), "focus", v->list);
    g_object_set_data(G_OBJECT(v->root), "github-view", v);
    g_views.insert(v);
    g_signal_connect(v->root, "destroy", G_CALLBACK(on_destroy), v);
    panel->set_chat_title("GitHub");
    reload(v);
    return v->root;
}

#endif  // HAVE_GITHUB

}  // namespace githubpane
