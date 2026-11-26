// appspane – see appspane.hh. GAppInfo gives the applications the desktop menu shows; a GtkFlowBox shows them.
#include "appspane.hh"

#include "fileops.hh"
#include "filepanel.hh"

#include <gio/gdesktopappinfo.h>

#include <algorithm>
#include <cstring>
#include <map>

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

struct View {
    FilePanel *panel = nullptr;
    std::string category;                  // "" = the top (categories + all applications)
    GtkWidget *root = nullptr, *flow = nullptr, *title = nullptr;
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

int icon_px() {                             // the size of the grid of thumbnails (Small / Medium / Large)
    static const int px[3] = {48, 72, 112};
    return px[std::clamp(FilePanel::grid_size_, 0, 2)];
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

void fill(View *v) {
    while (GtkWidget *c = gtk_widget_get_first_child(v->flow)) gtk_flow_box_remove(GTK_FLOW_BOX(v->flow), c);
    std::vector<GAppInfo *> apps = all_apps();
    std::string title = v->category.empty() ? "Applications" : "Applications: " + v->category;
    gtk_label_set_text(GTK_LABEL(v->title), (title + "  ·  " + std::to_string(apps.size()) + " installed").c_str());
    v->panel->set_chat_title(v->category.empty() ? "Apps" : "Apps: " + v->category);
    if (!v->category.empty()) {
        add_child(v, tile("..", nullptr, "go-up", "Back to all applications (BackSpace)"), "up", "..");
    } else {                                        // the categories that have something, as folders
        std::map<std::string, int> count;
        for (GAppInfo *a : apps) count[category_of(a)]++;
        for (const auto &[name, n] : count) {
            add_child(v, tile(name, nullptr, cat_icon(name), (std::to_string(n) + " application(s)").c_str()), "cat", name);
            GtkWidget *last = gtk_widget_get_last_child(v->flow);
            g_object_set_data_full(G_OBJECT(last), "cat", g_strdup(name.c_str()), g_free);
        }
    }
    for (GAppInfo *a : apps) {
        if (!v->category.empty() && category_of(a) != v->category) continue;
        const char *desc = g_app_info_get_description(a);
        add_child(v, tile(g_app_info_get_display_name(a), g_app_info_get_icon(a), "application-x-executable", desc), "app",
                  g_app_info_get_display_name(a));
        GtkWidget *last = gtk_widget_get_last_child(v->flow);
        g_object_set_data_full(G_OBJECT(last), "app", g_object_ref(a), g_object_unref);
    }
    for (GAppInfo *a : apps) g_object_unref(a);
    if (GtkFlowBoxChild *first = gtk_flow_box_get_child_at_index(GTK_FLOW_BOX(v->flow), 0))
        gtk_flow_box_select_child(GTK_FLOW_BOX(v->flow), first);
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
            ".apps-head { padding: 6px 10px; border-bottom: 1px solid alpha(currentColor, 0.15); }"
            ".apps-head .title { font-weight: 700; }"
            ".apps-tile { padding: 6px; }"
            ".apps-flow > flowboxchild { border-radius: 8px; padding: 2px; }");
        gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_unref(cp);
    }
    auto *v = new View;
    v->panel = panel;
    v->category = pk.size() > strlen(kPrefix) + 1 ? pk.substr(strlen(kPrefix) + 1) : "";
    v->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

    GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_add_css_class(head, "apps-head");
    v->title = gtk_label_new("");
    gtk_widget_add_css_class(v->title, "title");
    gtk_label_set_xalign(GTK_LABEL(v->title), 0.0f);
    gtk_widget_set_hexpand(v->title, TRUE);
    gtk_box_append(GTK_BOX(head), v->title);
    GtkWidget *hint = gtk_label_new("Enter starts · F5 in the other lister opens its selected files in the application here");
    gtk_widget_add_css_class(hint, "dim-label");
    gtk_box_append(GTK_BOX(head), hint);
    GtkWidget *fold = gtk_button_new_from_icon_name("opusfm-folder-symbolic");
    gtk_widget_add_css_class(fold, "flat");
    gtk_widget_set_tooltip_text(fold, "Close: this tab shows a folder again");
    g_signal_connect(fold, "clicked", G_CALLBACK(on_folder), v);
    gtk_box_append(GTK_BOX(head), fold);
    gtk_box_append(GTK_BOX(v->root), head);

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
    GtkWidget *sw = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), v->flow);
    gtk_widget_set_vexpand(sw, TRUE);
    gtk_box_append(GTK_BOX(v->root), sw);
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
