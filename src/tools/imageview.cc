// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "imageview.hh"
#include "sizefmt.hh"
#include "fileops.hh"
#include "dlgframe.hh"
#include "winsize.hh"

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <glib/gstdio.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace imageview {

namespace {

struct View {
    GtkWidget *win = nullptr, *scroll = nullptr, *pic = nullptr, *status = nullptr;
    std::vector<std::string> files;      // full paths, in name order
    int idx = 0;
    GdkPixbufAnimation *anim = nullptr;
    GdkPixbufAnimationIter *iter = nullptr;
    guint timer = 0;
    GdkPixbuf *base = nullptr;           // current frame (with the EXIF orientation applied), not rotated
    int w = 0, h = 0;                    // size of the shown (rotated) picture
    int rot = 0;                         // quarter turns clockwise
    double zoom = 1.0;
    bool fit = true, fullscreen = false;
    bool fit_up = false;                 // fit also enlarges (Fit button); when opened only shrinks big pictures
    double drag_h = 0, drag_v = 0;
    std::string error;
};

bool g_wheel_browse = false;             // the wheel goes to the previous / next picture (Ctrl + wheel zooms)
std::set<View *> g_live;                 // views that still exist (for delayed callbacks)

void update_status(View *v);

double fit_zoom(View *v) {
    int vw = gtk_widget_get_width(v->scroll), vh = gtk_widget_get_height(v->scroll);
    if (v->w <= 0 || v->h <= 0 || vw <= 0 || vh <= 0) return 1.0;
    double z = std::min(static_cast<double>(vw) / v->w, static_cast<double>(vh) / v->h);
    return v->fit_up ? z : std::min(z, 1.0);
}

void apply_layout(View *v) {
    GtkPicture *pic = GTK_PICTURE(v->pic);
    if (v->fit) {
        gtk_picture_set_can_shrink(pic, TRUE);
        gtk_picture_set_content_fit(pic, v->fit_up ? GTK_CONTENT_FIT_CONTAIN : GTK_CONTENT_FIT_SCALE_DOWN);
        gtk_widget_set_size_request(v->pic, -1, -1);
        gtk_widget_set_halign(v->pic, GTK_ALIGN_FILL);
        gtk_widget_set_valign(v->pic, GTK_ALIGN_FILL);
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(v->scroll), GTK_POLICY_NEVER, GTK_POLICY_NEVER);
    } else {
        gtk_picture_set_can_shrink(pic, FALSE);
        gtk_picture_set_content_fit(pic, GTK_CONTENT_FIT_FILL);
        gtk_widget_set_size_request(v->pic, std::max(1, static_cast<int>(v->w * v->zoom)),
                                            std::max(1, static_cast<int>(v->h * v->zoom)));
        gtk_widget_set_halign(v->pic, GTK_ALIGN_CENTER);
        gtk_widget_set_valign(v->pic, GTK_ALIGN_CENTER);
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(v->scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    }
    update_status(v);
}

// Shows v->base rotated by v->rot.
void show_current(View *v) {
    if (!v->base) {
        gtk_picture_set_paintable(GTK_PICTURE(v->pic), nullptr);
        v->w = v->h = 0;
        apply_layout(v);
        return;
    }
    GdkPixbuf *p = g_object_ref(v->base);
    for (int i = 0; i < v->rot % 4; ++i) {
        GdkPixbuf *r = gdk_pixbuf_rotate_simple(p, GDK_PIXBUF_ROTATE_CLOCKWISE);
        g_object_unref(p);
        p = r;
        if (!p) return;
    }
    v->w = gdk_pixbuf_get_width(p);
    v->h = gdk_pixbuf_get_height(p);
    GdkTexture *tex = gdk_texture_new_for_pixbuf(p);
    gtk_picture_set_paintable(GTK_PICTURE(v->pic), GDK_PAINTABLE(tex));
    g_object_unref(tex);
    g_object_unref(p);
    apply_layout(v);
}

void stop_animation(View *v) {
    if (v->timer) { g_source_remove(v->timer); v->timer = 0; }
    if (v->iter) { g_object_unref(v->iter); v->iter = nullptr; }
    if (v->anim) { g_object_unref(v->anim); v->anim = nullptr; }
    if (v->base) { g_object_unref(v->base); v->base = nullptr; }
}

gboolean on_frame(gpointer p);

void schedule_frame(View *v) {
    int delay = gdk_pixbuf_animation_iter_get_delay_time(v->iter);
    if (delay < 20) delay = 20;
    v->timer = g_timeout_add(static_cast<guint>(delay), on_frame, v);
}

gboolean on_frame(gpointer p) {
    View *v = static_cast<View *>(p);
    if (!g_live.count(v) || !v->iter) return G_SOURCE_REMOVE;
    v->timer = 0;
    gdk_pixbuf_animation_iter_advance(v->iter, nullptr);
    GdkPixbuf *frame = gdk_pixbuf_animation_iter_get_pixbuf(v->iter);
    if (v->base) g_object_unref(v->base);
    v->base = frame ? g_object_ref(frame) : nullptr;
    show_current(v);
    schedule_frame(v);
    return G_SOURCE_REMOVE;
}

void load_current(View *v) {
    stop_animation(v);
    v->error.clear();
    v->rot = 0;
    v->fit = true;
    v->fit_up = false;
    const std::string &path = v->files[v->idx];
    GError *e = nullptr;
    // SVG is rendered large (it is vector graphics); at its own small size it would be blurry when enlarged.
    bool svg = path.size() > 4 && (g_ascii_strncasecmp(path.c_str() + path.size() - 4, ".svg", 4) == 0 ||
                                   (path.size() > 5 && g_ascii_strncasecmp(path.c_str() + path.size() - 5, ".svgz", 5) == 0));
    v->anim = nullptr;
    if (svg) {
        GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_size(path.c_str(), 3200, 3200, &e);
        if (pb) {
            v->base = pb;
            show_current(v);
            gchar *nm = g_path_get_basename(path.c_str());
            std::string tl = std::string(nm) + " - OpusFM image viewer";
            dlgframe::set_title(GTK_WINDOW(v->win), tl.c_str());
            g_free(nm);
            update_status(v);
            return;
        }
        if (e) { g_error_free(e); e = nullptr; }                // fall back to the normal loader below
    }
    v->anim = gdk_pixbuf_animation_new_from_file(path.c_str(), &e);
    if (!v->anim) {
        v->error = e ? e->message : "cannot open the picture";
        if (e) g_error_free(e);
        show_current(v);
    } else if (gdk_pixbuf_animation_is_static_image(v->anim)) {
        GdkPixbuf *st = gdk_pixbuf_animation_get_static_image(v->anim);
        GdkPixbuf *o = st ? gdk_pixbuf_apply_embedded_orientation(st) : nullptr;
        v->base = o ? o : (st ? g_object_ref(st) : nullptr);
        show_current(v);
    } else {
        v->iter = gdk_pixbuf_animation_get_iter(v->anim, nullptr);
        GdkPixbuf *frame = gdk_pixbuf_animation_iter_get_pixbuf(v->iter);
        v->base = frame ? g_object_ref(frame) : nullptr;
        show_current(v);
        schedule_frame(v);
    }
    gchar *name = g_path_get_basename(path.c_str());
    std::string title = std::string(name) + " - OpusFM image viewer";
    dlgframe::set_title(GTK_WINDOW(v->win), title.c_str());
    g_free(name);
    update_status(v);
}

void update_status(View *v) {
    if (v->files.empty()) return;
    const std::string &path = v->files[v->idx];
    gchar *name = g_path_get_basename(path.c_str());
    std::string s = name;
    g_free(name);
    if (!v->error.empty()) {
        s += "   |   " + v->error;
    } else if (v->w > 0) {
        double z = v->fit ? fit_zoom(v) : v->zoom;
        s += "   |   " + std::to_string(v->w) + " x " + std::to_string(v->h);
        GStatBuf st;
        if (g_stat(path.c_str(), &st) == 0) {
            gchar *sz = fmt_size(static_cast<guint64>(st.st_size));
            s += std::string("   |   ") + sz;
            g_free(sz);
        }
        s += "   |   " + std::to_string(static_cast<int>(z * 100 + 0.5)) + " %" + (v->fit && (v->fit_up || z < 1.0) ? " (fit)" : "");
    }
    s += "   |   " + std::to_string(v->idx + 1) + " / " + std::to_string(v->files.size());
    gtk_label_set_text(GTK_LABEL(v->status), s.c_str());
}

void go(View *v, int delta) {
    int n = static_cast<int>(v->files.size());
    if (n <= 1) return;
    v->idx = ((v->idx + delta) % n + n) % n;
    load_current(v);
}

void go_to(View *v, int index) {
    if (index < 0 || index >= static_cast<int>(v->files.size()) || index == v->idx) return;
    v->idx = index;
    load_current(v);
}

void restore_centre(View *v, double fx, double fy) {
    struct Ctx { View *v; double fx, fy; };
    auto *c = new Ctx{v, fx, fy};
    g_idle_add(+[](gpointer p) -> gboolean {
        Ctx *c = static_cast<Ctx *>(p);
        if (g_live.count(c->v)) {
            GtkAdjustment *ha = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(c->v->scroll));
            GtkAdjustment *va = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(c->v->scroll));
            gtk_adjustment_set_value(ha, c->fx * gtk_adjustment_get_upper(ha) - gtk_adjustment_get_page_size(ha) / 2);
            gtk_adjustment_set_value(va, c->fy * gtk_adjustment_get_upper(va) - gtk_adjustment_get_page_size(va) / 2);
        }
        delete c;
        return G_SOURCE_REMOVE;
    }, c);
}

void set_zoom(View *v, double z) {
    if (v->w <= 0) return;
    GtkAdjustment *ha = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(v->scroll));
    GtkAdjustment *va = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(v->scroll));
    double fx = 0.5, fy = 0.5;
    if (!v->fit) {
        double uh = gtk_adjustment_get_upper(ha), uv = gtk_adjustment_get_upper(va);
        if (uh > 0) fx = (gtk_adjustment_get_value(ha) + gtk_adjustment_get_page_size(ha) / 2) / uh;
        if (uv > 0) fy = (gtk_adjustment_get_value(va) + gtk_adjustment_get_page_size(va) / 2) / uv;
    }
    v->zoom = std::clamp(z, 0.02, 32.0);
    v->fit = false;
    apply_layout(v);
    restore_centre(v, fx, fy);
}

void zoom_by(View *v, double factor) { set_zoom(v, (v->fit ? fit_zoom(v) : v->zoom) * factor); }

void fit_window(View *v) {
    v->fit = true;
    v->fit_up = true;
    apply_layout(v);
}

void rotate(View *v, int turns) {
    v->rot = ((v->rot + turns) % 4 + 4) % 4;
    show_current(v);
}

void toggle_fullscreen(View *v) {
    v->fullscreen = !v->fullscreen;
    if (v->fullscreen) gtk_window_fullscreen(GTK_WINDOW(v->win));
    else gtk_window_unfullscreen(GTK_WINDOW(v->win));
}

// Delete: moves the shown picture to the trash after a confirmation, then shows the next one.
void on_trash_answer(View *v, int r) {
    if (!g_live.count(v) || r != 1) return;
    GFile *f = g_file_new_for_path(v->files[v->idx].c_str());
    GError *e = nullptr;
    bool ok = g_file_trash(f, nullptr, &e);
    g_object_unref(f);
    if (!ok) {
        v->error = std::string("cannot move to the trash: ") + (e ? e->message : "?");
        if (e) g_error_free(e);
        update_status(v);
        return;
    }
    v->files.erase(v->files.begin() + v->idx);
    if (v->files.empty()) { gtk_window_close(GTK_WINDOW(v->win)); return; }
    if (v->idx >= static_cast<int>(v->files.size())) v->idx = static_cast<int>(v->files.size()) - 1;
    load_current(v);
}

void trash_current(View *v) {
    gchar *name = g_path_get_basename(v->files[v->idx].c_str());
    std::string q = std::string("Move ") + name + " to the trash?";
    g_free(name);
    fileops::ask(GTK_WINDOW(v->win), "Move to trash", q, {"Cancel", "Move to trash"}, 0, 0,
                 [v](int r) { on_trash_answer(v, r); });
}

void on_btn_prev(GtkButton *, gpointer p) { go(static_cast<View *>(p), -1); }
void on_btn_next(GtkButton *, gpointer p) { go(static_cast<View *>(p), 1); }
void on_btn_fit(GtkButton *, gpointer p) { fit_window(static_cast<View *>(p)); }
void on_btn_100(GtkButton *, gpointer p) { set_zoom(static_cast<View *>(p), 1.0); }
void on_btn_zin(GtkButton *, gpointer p) { zoom_by(static_cast<View *>(p), 1.25); }
void on_btn_zout(GtkButton *, gpointer p) { zoom_by(static_cast<View *>(p), 0.8); }
void on_btn_rotl(GtkButton *, gpointer p) { rotate(static_cast<View *>(p), -1); }
void on_btn_rotr(GtkButton *, gpointer p) { rotate(static_cast<View *>(p), 1); }
void on_btn_trash(GtkButton *, gpointer p) { trash_current(static_cast<View *>(p)); }
void on_btn_full(GtkButton *, gpointer p) { toggle_fullscreen(static_cast<View *>(p)); }

GtkWidget *tool_button(const char *icon, const char *tip, GCallback cb, View *v) {
    GtkWidget *b = gtk_button_new_from_icon_name(icon);
    gtk_button_set_has_frame(GTK_BUTTON(b), FALSE);
    gtk_widget_set_focusable(b, FALSE);
    gtk_widget_set_focus_on_click(b, FALSE);
    gtk_widget_set_tooltip_text(b, tip);
    g_signal_connect(b, "clicked", cb, v);
    return b;
}

gboolean on_key(GtkEventControllerKey *, guint key, guint, GdkModifierType, gpointer p) {
    View *v = static_cast<View *>(p);
    switch (key) {
    case GDK_KEY_Right: case GDK_KEY_space: case GDK_KEY_Page_Down: go(v, 1); return TRUE;
    case GDK_KEY_Left: case GDK_KEY_BackSpace: case GDK_KEY_Page_Up: go(v, -1); return TRUE;
    case GDK_KEY_Home: go_to(v, 0); return TRUE;
    case GDK_KEY_End: go_to(v, static_cast<int>(v->files.size()) - 1); return TRUE;
    case GDK_KEY_plus: case GDK_KEY_equal: case GDK_KEY_KP_Add: zoom_by(v, 1.25); return TRUE;
    case GDK_KEY_minus: case GDK_KEY_KP_Subtract: zoom_by(v, 0.8); return TRUE;
    case GDK_KEY_0: case GDK_KEY_KP_0: fit_window(v); return TRUE;
    case GDK_KEY_1: case GDK_KEY_KP_1: set_zoom(v, 1.0); return TRUE;
    case GDK_KEY_r: case GDK_KEY_R: rotate(v, 1); return TRUE;
    case GDK_KEY_l: case GDK_KEY_L: rotate(v, -1); return TRUE;
    case GDK_KEY_f: case GDK_KEY_F: case GDK_KEY_F11: toggle_fullscreen(v); return TRUE;
    case GDK_KEY_Escape:
        if (v->fullscreen) toggle_fullscreen(v);
        else gtk_window_close(GTK_WINDOW(v->win));
        return TRUE;
    case GDK_KEY_Delete: case GDK_KEY_KP_Delete: trash_current(v); return TRUE;
    case GDK_KEY_q: case GDK_KEY_Q: gtk_window_close(GTK_WINDOW(v->win)); return TRUE;
    default: return FALSE;
    }
}

gboolean on_wheel(GtkEventControllerScroll *c, double, double dy, gpointer p) {
    View *v = static_cast<View *>(p);
    GdkModifierType m = gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(c));
    if (g_wheel_browse && !(m & GDK_CONTROL_MASK)) {
        // Previous / next picture (a touchpad's small steps are added up; at most one per 150 ms).
        // A big picture is moved by dragging it with the mouse.
        static double acc = 0;
        static gint64 last = 0;
        acc += dy;
        if (std::abs(acc) >= 1.0) {
            gint64 now = g_get_monotonic_time();
            if (now - last > 150000) { go(v, acc > 0 ? 1 : -1); last = now; }
            acc = 0;
        }
        return TRUE;
    }
    if (dy < 0) zoom_by(v, 1.15);
    else if (dy > 0) zoom_by(v, 1.0 / 1.15);
    return TRUE;
}

void on_drag_begin(GtkGestureDrag *, double, double, gpointer p) {
    View *v = static_cast<View *>(p);
    v->drag_h = gtk_adjustment_get_value(gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(v->scroll)));
    v->drag_v = gtk_adjustment_get_value(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(v->scroll)));
}

void on_drag_update(GtkGestureDrag *, double dx, double dy, gpointer p) {
    View *v = static_cast<View *>(p);
    if (v->fit) return;
    gtk_adjustment_set_value(gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(v->scroll)), v->drag_h - dx);
    gtk_adjustment_set_value(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(v->scroll)), v->drag_v - dy);
}

void on_click(GtkGestureClick *, int n_press, double, double, gpointer p) {
    View *v = static_cast<View *>(p);
    if (n_press != 2) return;
    if (v->fit && !v->fit_up && fit_zoom(v) >= 1.0) fit_window(v);   // small picture shown 1:1: enlarge it
    else if (v->fit) set_zoom(v, 1.0);
    else fit_window(v);
}

gboolean on_close(GtkWindow *, gpointer p) {
    View *v = static_cast<View *>(p);
    stop_animation(v);
    return FALSE;
}

void on_destroy(GtkWidget *, gpointer p) {
    View *v = static_cast<View *>(p);
    stop_animation(v);
    g_live.erase(v);
    delete v;
}

// The pictures of the directory of `path`, in natural name order.
void list_directory(View *v, const std::string &path) {
    gchar *dirname = g_path_get_dirname(path.c_str());
    gchar *base = g_path_get_basename(path.c_str());
    std::vector<std::pair<std::string, std::string>> found;      // collation key, full path
    GFile *dir = g_file_new_for_path(dirname);
    GFileEnumerator *en = g_file_enumerate_children(dir, "standard::name,standard::content-type,standard::is-hidden",
                                                    G_FILE_QUERY_INFO_NONE, nullptr, nullptr);
    if (en) {
        while (GFileInfo *info = g_file_enumerator_next_file(en, nullptr, nullptr)) {
            const char *name = g_file_info_get_name(info);
            const char *ct = g_file_info_get_content_type(info);
            bool image = ct && g_str_has_prefix(ct, "image/");
            bool self = name && std::string(name) == base;
            if (name && (self || (image && !g_file_info_get_is_hidden(info)))) {
                gchar *key = g_utf8_collate_key_for_filename(name, -1);
                gchar *full = g_build_filename(dirname, name, nullptr);
                found.emplace_back(key, full);
                g_free(key);
                g_free(full);
            }
            g_object_unref(info);
        }
        g_object_unref(en);
    }
    g_object_unref(dir);
    std::sort(found.begin(), found.end());
    for (auto &f : found) v->files.push_back(f.second);
    if (v->files.empty()) v->files.push_back(path);
    for (size_t i = 0; i < v->files.size(); ++i)
        if (v->files[i] == path) v->idx = static_cast<int>(i);
    g_free(dirname);
    g_free(base);
}

}  // namespace

void open(GtkWindow *parent, const std::string &path) {
    static bool css_done = false;
    if (!css_done) {
        css_done = true;
        GtkCssProvider *css = gtk_css_provider_new();
        gtk_css_provider_load_from_string(css, ".opusfm-imageview { background: #1b1b1b; }");
        gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(css),
                                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_unref(css);
    }

    View *v = new View;
    g_live.insert(v);
    list_directory(v, path);

    v->win = gtk_window_new();
    if (parent) gtk_window_set_transient_for(GTK_WINDOW(v->win), parent);
    {
        int ww = 0;
        int wh = 0;
        winsize::get(winsize::Image, 1100, 780, &ww, &wh);
        gtk_window_set_default_size(GTK_WINDOW(v->win), ww, wh);
    }
    // no title bar of our own (like the player): on Hyprland it stood above the picture even maximized / in full
    // screen; Esc, Q or the window manager close it
    gtk_window_set_title(GTK_WINDOW(v->win), "OpusFM image viewer");

    v->pic = gtk_picture_new();
    gtk_picture_set_alternative_text(GTK_PICTURE(v->pic), "picture");
    v->scroll = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(v->scroll, TRUE);
    gtk_widget_set_hexpand(v->scroll, TRUE);
    gtk_widget_add_css_class(v->scroll, "opusfm-imageview");
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(v->scroll), v->pic);

    v->status = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(v->status), 0.0f);
    gtk_widget_set_margin_start(v->status, 8);
    gtk_widget_set_margin_end(v->status, 8);
    gtk_widget_set_margin_top(v->status, 3);
    gtk_widget_set_margin_bottom(v->status, 3);

    // Bottom row: browsing buttons, status, zoom / rotate / full screen buttons (the keys work as well).
    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    gtk_widget_set_hexpand(v->status, TRUE);
    gtk_box_append(GTK_BOX(bar), tool_button("go-previous-symbolic", "Previous picture (Left)", G_CALLBACK(on_btn_prev), v));
    gtk_box_append(GTK_BOX(bar), tool_button("go-next-symbolic", "Next picture (Right, Space)", G_CALLBACK(on_btn_next), v));
    gtk_box_append(GTK_BOX(bar), v->status);
    gtk_box_append(GTK_BOX(bar), tool_button("zoom-out-symbolic", "Zoom out (-)", G_CALLBACK(on_btn_zout), v));
    gtk_box_append(GTK_BOX(bar), tool_button("zoom-in-symbolic", "Zoom in (+)", G_CALLBACK(on_btn_zin), v));
    gtk_box_append(GTK_BOX(bar), tool_button("zoom-fit-best-symbolic", "Fit to window (0)", G_CALLBACK(on_btn_fit), v));
    gtk_box_append(GTK_BOX(bar), tool_button("zoom-original-symbolic", "100 % (1)", G_CALLBACK(on_btn_100), v));
    gtk_box_append(GTK_BOX(bar), tool_button("object-rotate-left-symbolic", "Rotate left (L)", G_CALLBACK(on_btn_rotl), v));
    gtk_box_append(GTK_BOX(bar), tool_button("object-rotate-right-symbolic", "Rotate right (R)", G_CALLBACK(on_btn_rotr), v));
    gtk_box_append(GTK_BOX(bar), tool_button("user-trash-symbolic", "Move to trash (Delete)", G_CALLBACK(on_btn_trash), v));
    gtk_box_append(GTK_BOX(bar), tool_button("view-fullscreen-symbolic", "Full screen on / off (F, Esc)", G_CALLBACK(on_btn_full), v));

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_append(GTK_BOX(box), v->scroll);
    gtk_box_append(GTK_BOX(box), bar);
    gtk_window_set_child(GTK_WINDOW(v->win), box);

    GtkEventController *keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(on_key), v);
    gtk_widget_add_controller(v->win, keys);

    GtkEventController *wheel = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
    gtk_event_controller_set_propagation_phase(wheel, GTK_PHASE_CAPTURE);
    g_signal_connect(wheel, "scroll", G_CALLBACK(on_wheel), v);
    gtk_widget_add_controller(v->scroll, wheel);

    GtkGesture *drag = gtk_gesture_drag_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(drag), GDK_BUTTON_PRIMARY);
    g_signal_connect(drag, "drag-begin", G_CALLBACK(on_drag_begin), v);
    g_signal_connect(drag, "drag-update", G_CALLBACK(on_drag_update), v);
    gtk_widget_add_controller(v->scroll, GTK_EVENT_CONTROLLER(drag));

    GtkGesture *click = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), GDK_BUTTON_PRIMARY);
    g_signal_connect(click, "pressed", G_CALLBACK(on_click), v);
    gtk_widget_add_controller(v->scroll, GTK_EVENT_CONTROLLER(click));

    g_signal_connect(v->win, "close-request", G_CALLBACK(on_close), v);
    g_signal_connect(v->win, "destroy", G_CALLBACK(on_destroy), v);

    load_current(v);
    gtk_window_present(GTK_WINDOW(v->win));
    gtk_widget_grab_focus(v->win);
}

void set_wheel_browse(bool on) { g_wheel_browse = on; }

}  // namespace imageview
