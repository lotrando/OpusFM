// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// appspane – see appspane.hh. GAppInfo gives the applications the desktop menu shows; a GtkFlowBox shows them.
#include "appspane.hh"

#include "fileops.hh"
#include "filepanel.hh"

#include <gio/gdesktopappinfo.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <map>
#include <set>

namespace appspane {

namespace {

// The main categories of the freedesktop menu spec → the folder names shown.
const std::vector<std::pair<const char *, const char *>> &cat_names() {
    static const std::vector<std::pair<const char *, const char *>> v = {
        {"AudioVideo", "Multimedia"}, {"Audio", "Multimedia"}, {"Video", "Multimedia"},
        {"Development", "Development"}, {"Education", "Education"}, {"Game", "Games"},
        {"Graphics", "Graphics"}, {"Network", "Internet"}, {"Office", "Office"},
        {"Science", "Science"}, {"Settings", "Settings"}, {"System", "System"}, {"Utility", "Accessories"},
    };
    return v;
}

const char *cat_icon(const std::string &name) {
    static const std::map<std::string, const char *> m = {
        {"Multimedia", "applications-multimedia"}, {"Development", "applications-development"},
        {"Education", "applications-science"}, {"Games", "applications-games"}, {"Graphics", "applications-graphics"},
        {"Internet", "applications-internet"}, {"Office", "applications-office"}, {"Science", "applications-science"},
        {"Settings", "preferences-system"}, {"System", "applications-system"}, {"Accessories", "applications-accessories"},
        {"Other", "applications-other"}};
    auto it = m.find(name);
    return it == m.end() ? "folder" : it->second;
}

std::string category_of(GAppInfo *a) {
    const char *cats = G_IS_DESKTOP_APP_INFO(a) ? g_desktop_app_info_get_categories(G_DESKTOP_APP_INFO(a)) : nullptr;
    if (cats) {
        std::string c = std::string(";") + cats + ";";
        for (const auto &[key, name] : cat_names())
            if (c.find(std::string(";") + key + ";") != std::string::npos) return name;
    }
    return "Other";
}

// Applications hidden by a right click ("Hide"): their desktop ids, one per line, in ~/.config/opusfm/apps-hidden.
std::string hidden_file() { return std::string(g_get_user_config_dir()) + "/opusfm/apps-hidden"; }

std::set<std::string> load_hidden() {
    std::set<std::string> out;
    std::ifstream in(hidden_file());
    for (std::string line; std::getline(in, line);)
        if (!line.empty()) out.insert(line);
    return out;
}

void save_hidden(const std::set<std::string> &ids) {
    g_mkdir_with_parents((std::string(g_get_user_config_dir()) + "/opusfm").c_str(), 0700);
    std::ofstream out(hidden_file(), std::ios::trunc);
    for (const auto &id : ids) out << id << "\n";
}

std::string app_id(GAppInfo *a) { const char *id = g_app_info_get_id(a); return id ? id : ""; }

struct View {
    FilePanel *panel = nullptr;
    bool show_hidden = false;              // "Hidden (n)" in the head: the hidden ones shown too (dimmed), to bring back
    GtkWidget *hidden_btn = nullptr;
    std::string category;                  // "" = the top (categories + all applications)
    GtkWidget *root = nullptr, *flow = nullptr, *title = nullptr;
    GtkWidget *cats = nullptr;             // the bar of categories under the head: All, Accessories, Development …
    GtkWidget *status = nullptr;           // the status line, like the lister's: the selected application's program
    std::string summary;                   // what the status line says when nothing is selected
    std::string typed;
    gint64 typed_at = 0;
};

std::vector<GAppInfo *> all_apps() {        // shown in menus, sorted by name (new references)
    std::vector<GAppInfo *> v;
    GList *l = g_app_info_get_all();
    for (GList *i = l; i; i = i->next) {
        auto *a = G_APP_INFO(i->data);
        if (g_app_info_should_show(a)) v.push_back(G_APP_INFO(g_object_ref(a)));
    }
    g_list_free_full(l, g_object_unref);
    std::sort(v.begin(), v.end(), [](GAppInfo *a, GAppInfo *b) {
        return g_utf8_collate(g_app_info_get_display_name(a), g_app_info_get_display_name(b)) < 0;
    });
    return v;
}

int icon_px() {                             // own size (Ctrl + wheel), else by the grid of thumbnails (Small / Medium / Large)
    if (icon_px_ > 0) return icon_px_;
    static const int px[3] = {48, 72, 112};
    return px[std::clamp(FilePanel::grid_size_, 0, 2)];
}

// Ctrl + wheel in the tab: the icons bigger / smaller smoothly (like the grid of thumbnails), saved.
gboolean on_zoom(GtkEventControllerScroll *sc, double, double dy, gpointer vp) {
    GdkModifierType st = gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(sc));
    if (!(st & GDK_CONTROL_MASK) || dy == 0) return FALSE;
    auto *v = static_cast<View *>(vp);
    int px = std::clamp(icon_px() + (dy < 0 ? 8 : -8), 32, 192);
    if (px == icon_px()) return TRUE;
    icon_px_ = px;
    for (GtkWidget *c = gtk_widget_get_first_child(v->flow); c; c = gtk_widget_get_next_sibling(c)) {
        GtkWidget *box = GTK_IS_FLOW_BOX_CHILD(c) ? gtk_flow_box_child_get_child(GTK_FLOW_BOX_CHILD(c)) : nullptr;
        GtkWidget *img = box ? gtk_widget_get_first_child(box) : nullptr;
        if (img && GTK_IS_IMAGE(img)) gtk_image_set_pixel_size(GTK_IMAGE(img), px);
    }
    if (on_icon_px) on_icon_px(px);
    return TRUE;
}

GtkWidget *tile(const std::string &name, GIcon *icon, const char *icon_name, const char *tip) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_add_css_class(box, "apps-tile");
    GtkWidget *img = icon ? gtk_image_new_from_gicon(icon) : gtk_image_new_from_icon_name(icon_name);
    gtk_image_set_pixel_size(GTK_IMAGE(img), icon_px());
    gtk_box_append(GTK_BOX(box), img);
    GtkWidget *l = gtk_label_new(name.c_str());
    gtk_label_set_wrap(GTK_LABEL(l), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(l), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_lines(GTK_LABEL(l), 2);
    gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
    gtk_label_set_justify(GTK_LABEL(l), GTK_JUSTIFY_CENTER);
    gtk_label_set_max_width_chars(GTK_LABEL(l), 14);
    gtk_label_set_width_chars(GTK_LABEL(l), 14);
    gtk_box_append(GTK_BOX(box), l);
    if (tip && *tip) gtk_widget_set_tooltip_text(box, tip);
    return box;
}

void fill(View *v);

void launch(View *v, GAppInfo *a, GList *files) {
    GdkAppLaunchContext *ctx = gdk_display_get_app_launch_context(gtk_widget_get_display(v->root));
    GError *err = nullptr;
    bool ok;
    if (files && g_app_info_supports_uris(a)) {
        GList *uris = nullptr;
        for (GList *i = files; i; i = i->next) uris = g_list_append(uris, g_file_get_uri(G_FILE(i->data)));
        ok = g_app_info_launch_uris(a, uris, G_APP_LAUNCH_CONTEXT(ctx), &err);
        g_list_free_full(uris, g_free);
    } else {
        ok = g_app_info_launch(a, files, G_APP_LAUNCH_CONTEXT(ctx), &err);
    }
    g_object_unref(ctx);
    if (!ok) {
        GtkRoot *r = gtk_widget_get_root(v->root);
        fileops::show_message(GTK_IS_WINDOW(r) ? GTK_WINDOW(r) : nullptr, g_app_info_get_display_name(a),
                              std::string("It could not be started: ") + (err ? err->message : "?"));
    }
    if (err) g_error_free(err);
}

void on_activated(GtkFlowBox *, GtkFlowBoxChild *child, gpointer vp) {
    auto *v = static_cast<View *>(vp);
    const char *kind = static_cast<const char *>(g_object_get_data(G_OBJECT(child), "kind"));
    if (!kind) return;
    if (g_strcmp0(kind, "up") == 0) { v->panel->open_chat(kPrefix); return; }
    if (g_strcmp0(kind, "cat") == 0) {
        v->panel->open_chat(std::string(kPrefix) + "/" + static_cast<const char *>(g_object_get_data(G_OBJECT(child), "cat")));
        return;
    }
    if (auto *a = static_cast<GAppInfo *>(g_object_get_data(G_OBJECT(child), "app"))) launch(v, a, nullptr);
}

// Typing jumps to the first tile whose name starts so (a pause of 1 s starts a new word); BackSpace = up.
gboolean on_key(GtkEventControllerKey *, guint kv, guint, GdkModifierType st, gpointer vp) {
    auto *v = static_cast<View *>(vp);
    if (st & (GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_SUPER_MASK)) return FALSE;
    if (kv == GDK_KEY_BackSpace && !v->category.empty()) { v->panel->open_chat(kPrefix); return TRUE; }
    gunichar ch = gdk_keyval_to_unicode(kv);
    if (!ch || !g_unichar_isprint(ch) || ch == ' ') return FALSE;
    gint64 now = g_get_monotonic_time();
    if (now - v->typed_at > 1000000) v->typed.clear();
    v->typed_at = now;
    char buf[8];
    buf[g_unichar_to_utf8(ch, buf)] = '\0';
    v->typed += buf;
    char *want = g_utf8_casefold(v->typed.c_str(), -1);
    size_t wl = strlen(want);
    for (GtkWidget *c = gtk_widget_get_first_child(v->flow); c; c = gtk_widget_get_next_sibling(c)) {
        const char *nm = static_cast<const char *>(g_object_get_data(G_OBJECT(c), "name"));
        if (!nm) continue;
        char *f = g_utf8_casefold(nm, -1);
        bool hit = strncmp(f, want, wl) == 0;
        g_free(f);
        if (hit) {
            gtk_flow_box_select_child(GTK_FLOW_BOX(v->flow), GTK_FLOW_BOX_CHILD(c));
            gtk_widget_grab_focus(c);
            break;
        }
    }
    g_free(want);
    return TRUE;
}

void add_child(View *v, GtkWidget *content, const char *kind, const std::string &name) {
    GtkWidget *child = gtk_flow_box_child_new();
    gtk_flow_box_child_set_child(GTK_FLOW_BOX_CHILD(child), content);
    g_object_set_data_full(G_OBJECT(child), "kind", g_strdup(kind), g_free);
    g_object_set_data_full(G_OBJECT(child), "name", g_strdup(name.c_str()), g_free);
    gtk_flow_box_append(GTK_FLOW_BOX(v->flow), child);
}

// The status line: the selected application (its command and its .desktop file), else the counts.
void update_status(View *v) {
    if (!v->status) return;
    GList *sel = gtk_flow_box_get_selected_children(GTK_FLOW_BOX(v->flow));
    auto *a = sel ? static_cast<GAppInfo *>(g_object_get_data(G_OBJECT(sel->data), "app")) : nullptr;
    g_list_free(sel);
    std::string t = v->summary;
    if (a) {
        const char *cmd = g_app_info_get_commandline(a);
        const char *file = G_IS_DESKTOP_APP_INFO(a) ? g_desktop_app_info_get_filename(G_DESKTOP_APP_INFO(a)) : nullptr;
        // the line: the name and the program only (a long command line filled it and hid the rest);
        // the whole command and the .desktop file in its tooltip
        const char *exe = g_app_info_get_executable(a);
        char *prog = exe ? g_path_get_basename(exe) : nullptr;
        std::string name = g_app_info_get_display_name(a);
        std::string tip = name + "\n" + (cmd ? cmd : (exe ? exe : ""));
        if (file) tip += "\n" + std::string(file);
        t = prog && *prog ? name + "  ·  " + prog : name;
        g_free(prog);
        gtk_label_set_text(GTK_LABEL(v->status), t.c_str());
        gtk_widget_set_tooltip_text(v->status, tip.c_str());
        return;
    }
    gtk_label_set_text(GTK_LABEL(v->status), t.c_str());
    gtk_widget_set_tooltip_text(v->status, t.c_str());
}

void fill(View *v) {
    while (GtkWidget *c = gtk_widget_get_first_child(v->flow)) gtk_flow_box_remove(GTK_FLOW_BOX(v->flow), c);
    std::vector<GAppInfo *> apps = all_apps();
    std::set<std::string> hidden = load_hidden();
    size_t n_hidden = 0;
    if (!hidden.empty()) {                          // the hidden ones out (or only marked, while they are shown)
        std::vector<GAppInfo *> keep;
        for (GAppInfo *a : apps) {
            bool h = hidden.count(app_id(a)) > 0;
            if (h) ++n_hidden;
            if (h && !v->show_hidden) g_object_unref(a);
            else keep.push_back(a);
        }
        apps.swap(keep);
    }
    if (n_hidden == 0) v->show_hidden = false;
    gtk_widget_set_visible(v->hidden_btn, n_hidden > 0);
    gtk_button_set_label(GTK_BUTTON(v->hidden_btn),
                         ((v->show_hidden ? "Hide again (" : "Hidden (") + std::to_string(n_hidden) + ")").c_str());
    std::string title = v->category.empty() ? "Applications" : "Applications: " + v->category;
    gtk_label_set_text(GTK_LABEL(v->title), (title + "  ·  " + std::to_string(apps.size() - (v->show_hidden ? n_hidden : 0)) +
                                             " shown").c_str());
    v->panel->set_chat_title(v->category.empty() ? "Apps" : "Apps: " + v->category);
    {   // the categories that have something: buttons in the bar under the head, a click switches to one
        while (GtkWidget *c = gtk_widget_get_first_child(v->cats)) gtk_box_remove(GTK_BOX(v->cats), c);
        std::map<std::string, int> count;
        for (GAppInfo *a : apps) count[category_of(a)]++;
        auto add = [v](const std::string &name, const char *icon, int n, bool on) {
            GtkWidget *b = gtk_button_new();
            GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
            gtk_widget_set_halign(row, GTK_ALIGN_CENTER);
            gtk_box_append(GTK_BOX(row), gtk_image_new_from_icon_name(icon));
            GtkWidget *l = gtk_label_new(name.empty() ? "All" : name.c_str());
            gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);   // a narrow lister: shortened, never wider
            gtk_box_append(GTK_BOX(row), l);
            gtk_button_set_child(GTK_BUTTON(b), row);
            gtk_widget_add_css_class(b, "flat");         // looks like a column title of the lister (create: CSS)
            gtk_widget_set_focusable(b, FALSE);
            gtk_widget_set_tooltip_text(b, (std::to_string(n) + " application(s)" +
                                            (name.empty() ? "" : "\nBackSpace: back to all")).c_str());
            if (on) gtk_widget_add_css_class(b, "cat-on");
            g_object_set_data_full(G_OBJECT(b), "cat", g_strdup(name.c_str()), g_free);
            g_signal_connect(b, "clicked", G_CALLBACK(+[](GtkButton *btn, gpointer vp) {
                auto *v = static_cast<View *>(vp);
                std::string c = static_cast<const char *>(g_object_get_data(G_OBJECT(btn), "cat"));
                if (c == v->category) return;
                // the tab opens the category (the view is made again; a closed and reopened tab keeps it)
                v->panel->open_chat(c.empty() ? std::string(kPrefix) : std::string(kPrefix) + "/" + c);
            }), v);
            gtk_widget_set_hexpand(b, TRUE);
            gtk_box_append(GTK_BOX(v->cats), b);
        };
        add("", "view-app-grid-symbolic", static_cast<int>(apps.size()), v->category.empty());
        for (const auto &[name, n] : count) add(name, cat_icon(name), n, name == v->category);
    }
    for (GAppInfo *a : apps) {
        if (!v->category.empty() && category_of(a) != v->category) continue;
        const char *desc = g_app_info_get_description(a);
        add_child(v, tile(g_app_info_get_display_name(a), g_app_info_get_icon(a), "application-x-executable", desc), "app",
                  g_app_info_get_display_name(a));
        GtkWidget *last = gtk_widget_get_last_child(v->flow);
        g_object_set_data_full(G_OBJECT(last), "app", g_object_ref(a), g_object_unref);
        if (hidden.count(app_id(a))) gtk_widget_add_css_class(last, "apps-hidden");
    }
    for (GAppInfo *a : apps) g_object_unref(a);
    size_t shown = 0;
    for (GtkWidget *c = gtk_widget_get_first_child(v->flow); c; c = gtk_widget_get_next_sibling(c)) ++shown;
    v->summary = std::to_string(shown) + " application(s)" + (n_hidden ? ",  " + std::to_string(n_hidden) + " hidden" : "");
    if (GtkFlowBoxChild *first = gtk_flow_box_get_child_at_index(GTK_FLOW_BOX(v->flow), 0))
        gtk_flow_box_select_child(GTK_FLOW_BOX(v->flow), first);
    update_status(v);
}

// A right click on an application: "Hide" (or "Show again" for a hidden one shown now); saved at once.
void app_menu(View *v, GtkFlowBoxChild *child, double x, double y) {
    auto *a = static_cast<GAppInfo *>(g_object_get_data(G_OBJECT(child), "app"));
    if (!a) return;
    gtk_flow_box_select_child(GTK_FLOW_BOX(v->flow), child);
    std::string id = app_id(a);
    if (id.empty()) return;
    bool is_hidden = load_hidden().count(id) > 0;
    graphene_point_t in{static_cast<float>(x), static_cast<float>(y)}, out;
    if (!gtk_widget_compute_point(v->flow, v->root, &in, &out)) return;
    GtkWidget *pop = gtk_popover_new();
    gtk_widget_set_parent(pop, v->root);                 // not the flow box: fill() empties it
    gtk_popover_set_has_arrow(GTK_POPOVER(pop), FALSE);
    GdkRectangle r = {static_cast<int>(out.x), static_cast<int>(out.y), 1, 1};
    gtk_popover_set_pointing_to(GTK_POPOVER(pop), &r);
    gtk_popover_set_position(GTK_POPOVER(pop), GTK_POS_BOTTOM);
    GtkWidget *b = gtk_button_new_with_label(is_hidden ? "Show again" : "Hide");
    gtk_widget_add_css_class(b, "flat");
    gtk_widget_set_tooltip_text(b, is_hidden ? "It is shown in the Apps tab again"
                                             : "Not shown in the Apps tab any more (nothing is uninstalled); "
                                               "\"Hidden\" in the head shows it again");
    g_object_set_data_full(G_OBJECT(b), "id", g_strdup(id.c_str()), g_free);
    g_object_set_data(G_OBJECT(b), "pop", pop);
    g_signal_connect(b, "clicked", G_CALLBACK(+[](GtkButton *btn, gpointer) {
        std::string id = static_cast<const char *>(g_object_get_data(G_OBJECT(btn), "id"));
        std::set<std::string> h = load_hidden();
        if (!h.erase(id)) h.insert(id);
        save_hidden(h);
        auto *pop = GTK_WIDGET(g_object_get_data(G_OBJECT(btn), "pop"));
        g_object_set_data(G_OBJECT(pop), "refill", GINT_TO_POINTER(1));
        gtk_popover_popdown(GTK_POPOVER(pop));
    }), v);
    gtk_popover_set_child(GTK_POPOVER(pop), b);
    g_signal_connect(pop, "closed", G_CALLBACK(+[](GtkPopover *pp, gpointer vp) {
        g_object_set_data(G_OBJECT(pp), "view", vp);
        g_idle_add_once([](gpointer w) {
            bool refill = g_object_get_data(G_OBJECT(w), "refill") != nullptr;
            auto *v = static_cast<View *>(g_object_get_data(G_OBJECT(w), "view"));
            GtkWidget *parent = gtk_widget_get_parent(GTK_WIDGET(w));
            if (parent) gtk_widget_unparent(GTK_WIDGET(w));
            g_object_unref(w);
            if (refill && parent) fill(v);                // the tab is still there (its root was the parent)
        }, g_object_ref(pp));
    }), v);
    gtk_popover_popup(GTK_POPOVER(pop));
}

void on_folder(GtkButton *, gpointer vp) { static_cast<View *>(vp)->panel->close_chat(); }

}  // namespace

bool is_apps(const std::string &pk) { return pk.rfind(kPrefix, 0) == 0; }

GtkWidget *create(FilePanel *panel, const std::string &pk) {
    static bool css = false;
    if (!css) {
        css = true;
        GtkCssProvider *cp = gtk_css_provider_new();
        gtk_css_provider_load_from_string(cp,
            /* the head stands where the lister has its path line (as high: create), the categories under it look
               like the lister's column titles (main.cc: .pane columnview > header > button) */
            ".apps-head { padding: 0 10px; }"
            ".apps-head .title { font-weight: 700; }"
            ".apps-tile { padding: 6px; }"
            ".apps-cats { padding: 0; background: alpha(#3584e4, 0.22); border-bottom: 2px solid alpha(#3584e4, 0.7); }"
            ".apps-cats > button:last-child { border-right: none; }"
            ".apps-cats button { min-height: 30px; padding: 4px 12px; border-radius: 0; font-weight: 600; margin: 0;"
            " background: none; box-shadow: none; border: none; border-right: 1px solid alpha(currentColor, 0.15); }"
            ".apps-cats button:hover { background: alpha(#3584e4, 0.4); }"
            ".apps-cats button.cat-on { background: alpha(#3584e4, 0.55); }"
            ".apps-flow > flowboxchild { border-radius: 8px; padding: 2px; }"
            ".apps-flow > flowboxchild.apps-hidden { opacity: 0.4; }");
        gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_unref(cp);
    }
    auto *v = new View;
    v->panel = panel;
    v->category = pk.size() > strlen(kPrefix) + 1 ? pk.substr(strlen(kPrefix) + 1) : "";
    v->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);   // the gap between the rows of the lister

    GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_add_css_class(head, "apps-head");
    v->title = gtk_label_new("");
    gtk_widget_add_css_class(v->title, "title");
    gtk_label_set_xalign(GTK_LABEL(v->title), 0.0f);
    gtk_widget_set_hexpand(v->title, TRUE);
    gtk_box_append(GTK_BOX(head), v->title);
    v->hidden_btn = gtk_button_new_with_label("Hidden");
    gtk_widget_add_css_class(v->hidden_btn, "flat");
    gtk_widget_set_tooltip_text(v->hidden_btn, "The applications hidden by a right click: shown dimmed, a right click "
                                               "on one shows it again");
    g_signal_connect(v->hidden_btn, "clicked", G_CALLBACK(+[](GtkButton *, gpointer vp) {
        auto *v = static_cast<View *>(vp);
        v->show_hidden = !v->show_hidden;
        fill(v);
    }), v);
    gtk_box_append(GTK_BOX(head), v->hidden_btn);
    GtkWidget *fold = gtk_button_new_from_icon_name("opusfm-folder-symbolic");
    gtk_widget_add_css_class(fold, "flat");
    gtk_widget_set_tooltip_text(fold, "Close: this tab shows a folder again");
    g_signal_connect(fold, "clicked", G_CALLBACK(on_folder), v);
    gtk_box_append(GTK_BOX(head), fold);
    gtk_box_append(GTK_BOX(v->root), head);
    // as high as the path line of the lister, measured when shown (fonts may have changed meanwhile)
    g_signal_connect(head, "map", G_CALLBACK(+[](GtkWidget *w, gpointer p) {
        auto *v = static_cast<View *>(p);
        if (v->panel) gtk_widget_set_size_request(w, -1, v->panel->path_row_height());
    }), v);
    // the categories as buttons (filled by fill): one line over the whole width, all equally wide, like the tabs
    v->cats = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_box_set_homogeneous(GTK_BOX(v->cats), TRUE);
    gtk_widget_add_css_class(v->cats, "apps-cats");
    gtk_widget_set_focusable(v->cats, FALSE);
    GtkWidget *body = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);   // the categories and the icons: one block, like
    gtk_widget_set_vexpand(body, TRUE);                           // the lister's column titles and its list
    gtk_box_append(GTK_BOX(v->root), body);
    gtk_box_append(GTK_BOX(body), v->cats);

    v->flow = gtk_flow_box_new();
    gtk_widget_add_css_class(v->flow, "apps-flow");
    gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(v->flow), GTK_SELECTION_SINGLE);
    gtk_flow_box_set_activate_on_single_click(GTK_FLOW_BOX(v->flow), FALSE);
    gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(v->flow), TRUE);
    gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(v->flow), 64);
    gtk_widget_set_valign(v->flow, GTK_ALIGN_START);
    gtk_widget_set_margin_top(v->flow, 6);
    g_signal_connect(v->flow, "child-activated", G_CALLBACK(on_activated), v);
    GtkEventController *k = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(k, GTK_PHASE_CAPTURE);
    g_signal_connect(k, "key-pressed", G_CALLBACK(on_key), v);
    gtk_widget_add_controller(v->flow, k);
    GtkGesture *rc = gtk_gesture_click_new();                    // right click: Hide / Show again
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(rc), GDK_BUTTON_SECONDARY);
    g_signal_connect(rc, "pressed", G_CALLBACK(+[](GtkGestureClick *g, int, double x, double y, gpointer vp) {
        auto *v = static_cast<View *>(vp);
        if (GtkFlowBoxChild *c = gtk_flow_box_get_child_at_pos(GTK_FLOW_BOX(v->flow), static_cast<int>(x), static_cast<int>(y))) {
            gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED);
            app_menu(v, c, x, y);
        }
    }), v);
    gtk_widget_add_controller(v->flow, GTK_EVENT_CONTROLLER(rc));
    GtkWidget *sw = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), v->flow);
    gtk_widget_set_vexpand(sw, TRUE);
    {   // Ctrl + wheel: the size of the icons (before the scrolled window scrolls)
        GtkEventController *zc = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
        gtk_event_controller_set_propagation_phase(zc, GTK_PHASE_CAPTURE);
        g_signal_connect(zc, "scroll", G_CALLBACK(on_zoom), v);
        gtk_widget_add_controller(sw, zc);
    }
    gtk_box_append(GTK_BOX(body), sw);
    // the status line as in the lister (the same look, above or below by Settings → Listers → Status line)
    v->status = gtk_label_new("");
    gtk_widget_add_css_class(v->status, "pane-status");
    gtk_label_set_xalign(GTK_LABEL(v->status), 0.5f);
    gtk_label_set_ellipsize(GTK_LABEL(v->status), PANGO_ELLIPSIZE_END);   // too long: shortened, never wider
    gtk_label_set_width_chars(GTK_LABEL(v->status), 1);
    gtk_widget_set_hexpand(v->status, TRUE);
    gtk_widget_set_margin_start(v->status, 6);
    gtk_widget_set_margin_end(v->status, 6);
    if (FilePanel::status_at_bottom_) {
        gtk_widget_set_margin_bottom(v->status, 6);
        gtk_box_append(GTK_BOX(v->root), v->status);
    } else {
        gtk_box_insert_child_after(GTK_BOX(v->root), v->status, head);   // like the lister: path, status, titles
    }
    g_signal_connect(v->flow, "selected-children-changed", G_CALLBACK(+[](GtkFlowBox *, gpointer vp) {
        update_status(static_cast<View *>(vp));
    }), v);
    g_object_set_data(G_OBJECT(v->root), "focus", v->flow);
    g_object_set_data(G_OBJECT(v->root), "apps-view", v);
    g_signal_connect(v->root, "destroy", G_CALLBACK(+[](GtkWidget *, gpointer p) { delete static_cast<View *>(p); }), v);
    fill(v);
    return v->root;
}

void open_files(FilePanel *apps, const std::vector<std::string> &paths, GtkWindow *parent) {
    GtkWidget *root = apps->chat_widget();
    auto *v = root ? static_cast<View *>(g_object_get_data(G_OBJECT(root), "apps-view")) : nullptr;
    if (!v) return;
    GList *sel = gtk_flow_box_get_selected_children(GTK_FLOW_BOX(v->flow));
    GAppInfo *a = sel ? static_cast<GAppInfo *>(g_object_get_data(G_OBJECT(sel->data), "app")) : nullptr;
    g_list_free(sel);
    if (!a) {
        fileops::show_message(parent, "Open with", "Put the cursor on an application in the Apps tab first.");
        return;
    }
    GList *files = nullptr;
    for (const auto &p : paths) files = g_list_append(files, g_file_new_for_path(p.c_str()));
    launch(v, a, files);
    g_list_free_full(files, g_object_unref);
}

}  // namespace appspane
