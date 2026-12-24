// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "dlgframe.hh"
#include "ytview.hh"

#include "mpvview.hh"

#include <algorithm>
#include <memory>
#include <thread>

namespace ytview {

namespace {

struct Item { std::string id, title, channel, duration; };

struct Result {
    std::vector<Item> items;
    std::string error;
    unsigned generation = 0;
};

struct Dlg {
    GtkWidget *win = nullptr, *entry = nullptr, *go = nullptr, *list = nullptr, *status = nullptr;
    GtkWidget *lay_btn = nullptr;
    GtkWidget *pan = nullptr;             // paned: [player | search and list]; the player is above or beside the list
    GtkWidget *player_box = nullptr;      // the built-in player above / beside the list (black until the first Play)
    GtkWidget *placeholder = nullptr;     // the hint in the black place of the player
    int fit_w = 0, fit_h = 0;             // the size the divider was last fitted to (above: the video 16:9)
    Actions act;
    unsigned generation = 0;
    bool alive = true;
};

std::string field(std::string s) { return s == "NA" ? "" : s; }

std::vector<std::string> split_tabs(const std::string &line) {
    std::vector<std::string> out;
    size_t pos = 0;
    for (;;) {
        size_t t = line.find('\t', pos);
        out.push_back(line.substr(pos, t == std::string::npos ? std::string::npos : t - pos));
        if (t == std::string::npos) break;
        pos = t + 1;
    }
    return out;
}

// Runs yt-dlp (in a thread; it takes a few seconds) and hands the list to the main loop.
struct Job { Dlg *d; unsigned generation; Result res; };

void search_thread(Dlg *d, unsigned generation, std::string query) {
    auto *job = new Job{d, generation, {}};
    job->res.generation = generation;
    std::string target = query.rfind("http", 0) == 0 ? query : "ytsearch30:" + query;
    const char *argv[] = {"yt-dlp", "--flat-playlist", "--no-warnings", "--playlist-end", "50", "--print",
                          "%(id)s\t%(title)s\t%(channel,uploader)s\t%(duration_string)s", target.c_str(), nullptr};
    gchar *out = nullptr, *err = nullptr;
    gint status = 0;
    GError *e = nullptr;
    if (!g_spawn_sync(nullptr, const_cast<gchar **>(argv), nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, &out, &err, &status, &e)) {
        job->res.error = e ? std::string("Cannot run yt-dlp: ") + e->message + " (is it installed? USE flag yt-dlp)" : "Cannot run yt-dlp";
        g_clear_error(&e);
    } else {
        std::string text = out ? out : "";
        size_t pos = 0;
        while (pos < text.size()) {
            size_t nl = text.find('\n', pos);
            std::string line = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
            pos = nl == std::string::npos ? text.size() : nl + 1;
            auto f = split_tabs(line);
            if (f.size() < 2 || f[0].empty() || f[0] == "NA") continue;
            Item it;
            it.id = f[0];
            it.title = field(f[1]);
            if (f.size() > 2) it.channel = field(f[2]);
            if (f.size() > 3) it.duration = field(f[3]);
            job->res.items.push_back(it);
        }
        if (job->res.items.empty()) {
            std::string e2 = err ? err : "";
            job->res.error = e2.empty() ? "Nothing found." : "Nothing found.\n" + e2.substr(0, 300);
        }
    }
    g_free(out);
    g_free(err);
    g_idle_add(+[](gpointer p) -> gboolean {
        std::unique_ptr<Job> j(static_cast<Job *>(p));
        Dlg *dd = j->d;
        if (!dd->alive || j->generation != dd->generation) return G_SOURCE_REMOVE;     // window closed / newer search
        while (GtkListBoxRow *r = gtk_list_box_get_row_at_index(GTK_LIST_BOX(dd->list), 0))
            gtk_list_box_remove(GTK_LIST_BOX(dd->list), GTK_WIDGET(r));
        for (const auto &it : j->res.items) {
            GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
            gtk_widget_set_margin_top(box, 5);
            gtk_widget_set_margin_bottom(box, 5);
            gtk_widget_set_margin_start(box, 8);
            gtk_widget_set_margin_end(box, 8);
            GtkWidget *t = gtk_label_new(it.title.c_str());
            gtk_label_set_xalign(GTK_LABEL(t), 0);
            gtk_label_set_ellipsize(GTK_LABEL(t), PANGO_ELLIPSIZE_END);
            gtk_label_set_max_width_chars(GTK_LABEL(t), 1);   // a long title does not widen the column (it is cut)
            std::string sub = it.channel;
            if (!it.duration.empty()) sub += (sub.empty() ? "" : "   ·   ") + it.duration;
            GtkWidget *s = gtk_label_new(sub.c_str());
            gtk_label_set_xalign(GTK_LABEL(s), 0);
            gtk_label_set_ellipsize(GTK_LABEL(s), PANGO_ELLIPSIZE_END);
            gtk_label_set_max_width_chars(GTK_LABEL(s), 1);
            gtk_widget_add_css_class(s, "dim-label");
            gtk_box_append(GTK_BOX(box), t);
            gtk_box_append(GTK_BOX(box), s);
            GtkWidget *row = gtk_list_box_row_new();
            gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
            g_object_set_data_full(G_OBJECT(row), "url", g_strdup(("https://www.youtube.com/watch?v=" + it.id).c_str()), g_free);
            gtk_list_box_append(GTK_LIST_BOX(dd->list), row);
        }
        if (GtkListBoxRow *first = gtk_list_box_get_row_at_index(GTK_LIST_BOX(dd->list), 0))
            gtk_list_box_select_row(GTK_LIST_BOX(dd->list), first);          // Play works at once, without a click
        gtk_widget_set_sensitive(dd->go, TRUE);
        gtk_button_set_label(GTK_BUTTON(dd->go), "Search");
        if (!j->res.error.empty()) gtk_label_set_text(GTK_LABEL(dd->status), j->res.error.c_str());
        else gtk_label_set_text(GTK_LABEL(dd->status), (std::to_string(j->res.items.size()) + " results. Double click = play.").c_str());
        return G_SOURCE_REMOVE;
    }, job);
}

void on_search(GtkWidget *, gpointer data) {
    auto *d = static_cast<Dlg *>(data);
    std::string q = gtk_editable_get_text(GTK_EDITABLE(d->entry));
    size_t b = q.find_first_not_of(" \t");
    if (b == std::string::npos) return;
    q = q.substr(b, q.find_last_not_of(" \t") - b + 1);
    gtk_widget_set_sensitive(d->go, FALSE);
    gtk_button_set_label(GTK_BUTTON(d->go), "Searching...");
    gtk_label_set_text(GTK_LABEL(d->status), "Searching...");
    unsigned gen = ++d->generation;
    std::thread(search_thread, d, gen, q).detach();
}

void collect(GtkListBox *, GtkListBoxRow *row, gpointer data) {
    auto *out = static_cast<std::vector<std::string> *>(data);
    if (const char *u = static_cast<const char *>(g_object_get_data(G_OBJECT(row), "url"))) out->push_back(u);
}

// Play inside the viewer (the player sits above the search field); the next one reuses it.
void remember_size(Dlg *d) {                   // the size of the window for the current layout
    int w = gtk_widget_get_width(d->win), h = gtk_widget_get_height(d->win);
    if (w < 200 || h < 200) return;
    (d->act.side ? d->act.side_w : d->act.top_w) = w;
    (d->act.side ? d->act.side_h : d->act.top_h) = h;
    if (d->act.size_changed) d->act.size_changed(d->act.side, w, h);
}

void apply_layout(Dlg *d) {
    bool side = d->act.side;
    if (d->lay_btn) gtk_button_set_label(GTK_BUTTON(d->lay_btn), side ? "Player: beside" : "Player: above");
    gtk_orientable_set_orientation(GTK_ORIENTABLE(d->pan), side ? GTK_ORIENTATION_HORIZONTAL : GTK_ORIENTATION_VERTICAL);
    gtk_widget_set_size_request(d->player_box, side ? 560 : -1, side ? -1 : 320);
    // beside: the search and the list exactly as wide as the row of buttons, the video gets all the rest (also when
    // the window grows); above: both grow
    gtk_paned_set_resize_end_child(GTK_PANED(d->pan), !side);
    g_object_set(d->pan, "position-set", FALSE, nullptr);   // a divider dragged before: placed anew
    d->fit_w = d->fit_h = 0;                                // above: fitted again to the width (fit_video)
}

// Above: the video exactly as high as its width needs (16:9, no black bars), the search and the list get the rest
// (at least 220 px). Fitted when the layout or the size of the window changes; a dragged divider stays until then.
gboolean fit_video(GtkWidget *pan, GdkFrameClock *, gpointer p) {
    auto *d = static_cast<Dlg *>(p);
    if (d->act.side) return G_SOURCE_CONTINUE;
    int w = gtk_widget_get_width(pan), h = gtk_widget_get_height(pan);
    if (w <= 0 || h <= 0 || (w == d->fit_w && h == d->fit_h)) return G_SOURCE_CONTINUE;
    d->fit_w = w;
    d->fit_h = h;
    int video = w * 9 / 16;
    gtk_paned_set_position(GTK_PANED(pan), std::max(200, std::min(video, h - 220)));
    return G_SOURCE_CONTINUE;
}

void on_layout(GtkButton *, gpointer data) {
    auto *d = static_cast<Dlg *>(data);
    remember_size(d);                                   // of the layout that is left
    d->act.side = !d->act.side;
    apply_layout(d);
    int w = d->act.side ? d->act.side_w : d->act.top_w, h = d->act.side ? d->act.side_h : d->act.top_h;
    gtk_window_set_default_size(GTK_WINDOW(d->win), w, h);
    if (d->act.layout_changed) d->act.layout_changed(d->act.side);
}

void play_here(Dlg *d, const std::string &url) {
    if (mpvview::embedded() && d->player_box) {
        gtk_widget_set_visible(d->player_box, TRUE);
        if (d->placeholder) gtk_widget_set_visible(d->placeholder, FALSE);
        mpvview::play_embedded(GTK_WINDOW(d->win), d->player_box, url);
    } else if (d->act.play) {
        d->act.play(url);
    }
}

std::vector<std::string> selected(Dlg *d) {
    std::vector<std::string> urls;
    gtk_list_box_selected_foreach(GTK_LIST_BOX(d->list), collect, &urls);
    return urls;
}

void on_action(GtkButton *b, gpointer data) {
    auto *d = static_cast<Dlg *>(data);
    auto urls = selected(d);
    if (urls.empty()) {
        gtk_label_set_text(GTK_LABEL(d->status), "Select one or more results first (Ctrl / Shift click).");
        return;
    }
    switch (GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "act"))) {
    case 0: play_here(d, urls[0]); break;
    case 1: if (d->act.audio) d->act.audio(urls); break;
    case 2: if (d->act.video) d->act.video(urls); break;
    }
}

void on_activate(GtkListBox *, GtkListBoxRow *row, gpointer data) {
    auto *d = static_cast<Dlg *>(data);
    if (const char *u = static_cast<const char *>(g_object_get_data(G_OBJECT(row), "url")))
        play_here(d, u);
}

}  // namespace

void open(GtkWindow *parent, Actions actions) {
    auto *d = new Dlg;
    d->act = std::move(actions);
    d->win = gtk_window_new();
    dlgframe::header(GTK_WINDOW(d->win), "YouTube");          // the title bar of all OpusFM windows
    g_object_set_data(G_OBJECT(d->win), "dlgframe-no-esc", GINT_TO_POINTER(1));   // its keys as before: Esc is not "close" here
    gtk_window_set_transient_for(GTK_WINDOW(d->win), parent);
    gtk_window_set_default_size(GTK_WINDOW(d->win), d->act.side ? d->act.side_w : d->act.top_w, d->act.side ? d->act.side_h : d->act.top_h);
    g_object_set_data_full(G_OBJECT(d->win), "dlg", d, [](gpointer p) {
        auto *dd = static_cast<Dlg *>(p);
        dd->alive = false;
        // a running search thread still points to the Dlg: it is only freed when the program ends (a few bytes)
        (void)dd;
    });

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    for (auto set : {gtk_widget_set_margin_top, gtk_widget_set_margin_bottom, gtk_widget_set_margin_start, gtk_widget_set_margin_end})
        set(box, 12);

    d->player_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    // the place of the video is there from the start: black, with a hint until the first video plays
    gtk_widget_add_css_class(d->player_box, "yt-player");
    d->placeholder = gtk_label_new("Double click a result to play it here");
    gtk_widget_add_css_class(d->placeholder, "yt-placeholder");
    gtk_widget_set_vexpand(d->placeholder, TRUE);
    gtk_widget_set_hexpand(d->placeholder, TRUE);
    gtk_box_append(GTK_BOX(d->player_box), d->placeholder);
    gtk_widget_set_visible(d->player_box, mpvview::embedded());   // without the built-in player it plays in a window
    d->pan = gtk_paned_new(GTK_ORIENTATION_VERTICAL);
    gtk_paned_set_start_child(GTK_PANED(d->pan), d->player_box);
    gtk_paned_set_end_child(GTK_PANED(d->pan), box);
    gtk_paned_set_resize_start_child(GTK_PANED(d->pan), TRUE);
    gtk_paned_set_resize_end_child(GTK_PANED(d->pan), TRUE);
    gtk_paned_set_shrink_start_child(GTK_PANED(d->pan), FALSE);
    gtk_paned_set_shrink_end_child(GTK_PANED(d->pan), FALSE);
    apply_layout(d);
    gtk_widget_add_tick_callback(d->pan, fit_video, d, nullptr);

    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    d->entry = gtk_entry_new();
    gtk_widget_set_hexpand(d->entry, TRUE);
    gtk_editable_set_max_width_chars(GTK_EDITABLE(d->entry), 10);   // the long hint does not widen the column
    gtk_entry_set_placeholder_text(GTK_ENTRY(d->entry), "Search, or paste a video / playlist / channel address");
    g_signal_connect(d->entry, "activate", G_CALLBACK(on_search), d);
    d->go = gtk_button_new_with_label("Search");
    gtk_widget_add_css_class(d->go, "suggested-action");
    g_signal_connect(d->go, "clicked", G_CALLBACK(on_search), d);
    gtk_box_append(GTK_BOX(row), d->entry);
    gtk_box_append(GTK_BOX(row), d->go);
    gtk_box_append(GTK_BOX(box), row);

    d->list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(d->list), GTK_SELECTION_MULTIPLE);
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(d->list), FALSE);   // a click selects, a double click acts
    g_signal_connect(d->list, "row-activated", G_CALLBACK(on_activate), d);
    GtkWidget *sw = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), d->list);
    gtk_widget_set_vexpand(sw, TRUE);
    gtk_box_append(GTK_BOX(box), sw);

    d->status = gtk_label_new("Type what to look for and press Enter.");
    gtk_label_set_xalign(GTK_LABEL(d->status), 0);
    gtk_label_set_wrap(GTK_LABEL(d->status), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(d->status), 1);   // wraps at the width of the buttons, does not widen it
    gtk_box_append(GTK_BOX(box), d->status);

    GtkWidget *acts = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    struct Act { std::string label; int id; };
    static bool css_done = false;                      // the download buttons look like the YT buttons of the bar
    if (!css_done) {
        css_done = true;
        GtkCssProvider *cp = gtk_css_provider_new();
        gtk_css_provider_load_from_string(cp, "button.yt-dl { background: #f66151; color: #ffffff; }"
                                              ".yt-player { background: #000000; }"
                                              ".yt-placeholder { color: alpha(#ffffff, 0.35); }");
        gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_unref(cp);
    }
    for (Act a : {Act{"Play", 0}, Act{d->act.audio_label, 1}, Act{d->act.video_label, 2}}) {
        GtkWidget *b = gtk_button_new_with_label(a.label.c_str());
        if (a.id) gtk_widget_add_css_class(b, "yt-dl");
        g_object_set_data(G_OBJECT(b), "act", GINT_TO_POINTER(a.id));
        g_signal_connect(b, "clicked", G_CALLBACK(on_action), d);
        gtk_box_append(GTK_BOX(acts), b);
    }
    GtkWidget *lay = gtk_button_new_with_label("Player");
    d->lay_btn = lay;
    gtk_widget_add_css_class(lay, "suggested-action");
    gtk_widget_set_tooltip_text(lay, "Switch the player between the place above the list and the place beside it (remembered)");
    g_signal_connect(lay, "clicked", G_CALLBACK(on_layout), d);
    gtk_box_append(GTK_BOX(acts), lay);
    apply_layout(d);
    GtkWidget *close = gtk_button_new_with_label("Close");
    gtk_widget_set_hexpand(close, TRUE);
    gtk_widget_set_halign(close, GTK_ALIGN_END);
    g_signal_connect_swapped(close, "clicked", G_CALLBACK(gtk_window_close), d->win);
    gtk_box_append(GTK_BOX(acts), close);
    gtk_box_append(GTK_BOX(box), acts);

    gtk_window_set_child(GTK_WINDOW(d->win), d->pan);
    {   // Esc closes the window
        GtkEventController *k = gtk_event_controller_key_new();
        g_signal_connect(k, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey *, guint kv, guint, GdkModifierType, gpointer w) -> gboolean {
            if (kv != GDK_KEY_Escape) return FALSE;
            gtk_window_close(GTK_WINDOW(w));
            return TRUE;
        }), d->win);
        gtk_widget_add_controller(d->win, k);
    }
    g_signal_connect(d->win, "close-request", G_CALLBACK(+[](GtkWindow *, gpointer p) -> gboolean {
        remember_size(static_cast<Dlg *>(p));
        return FALSE;
    }), d);
    gtk_window_present(GTK_WINDOW(d->win));
    gtk_widget_grab_focus(d->entry);
}

}  // namespace ytview
