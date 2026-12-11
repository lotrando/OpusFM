// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "buttonbar.hh"
#include "debuglog.hh"

ButtonBar::ButtonBar(int rows, int columns) : rows_(rows), cols_(columns) {
    stack_ = gtk_stack_new();
    gtk_widget_add_css_class(stack_, "button-bar");

    // Mouse wheel over the bar flips through the banks.
    GtkEventController *wheel = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
    g_signal_connect(wheel, "scroll", G_CALLBACK(+[](GtkEventControllerScroll *, double, double dy, gpointer self) -> gboolean {
        auto *bar = static_cast<ButtonBar *>(self);
        if (!bar->wheel_banks_) return FALSE;                // path / media columns: let the scrolled window have it
        if (dy > 0) bar->next_bank(); else if (dy < 0) bar->prev_bank();
        return TRUE;
    }), this);
    gtk_widget_add_controller(stack_, wheel);

    static int next_id = 0;
    id_ = ++next_id;
    css_provider_ = gtk_css_provider_new();
    gtk_style_context_add_provider_for_display(gdk_display_get_default(),
        GTK_STYLE_PROVIDER(css_provider_), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
}

ButtonBar::~ButtonBar() { g_object_unref(css_provider_); }

// The folded corner is a small widget (14 x 14) laid over the top right corner of the button, so that it
// can have rounded corners of its own: the uncovered part (colour `back`) is the triangle at the corner of
// the button, the flap is its mirror image - the folded corner of the button, so its tip is rounded like the
// button's corner. The outer corner follows the rounding of the button.
// The text of a button (a label that shrinks instead of widening the column), with an icon before it when given.
static void put_text(GtkWidget *btn, const std::string &text, const std::string &icon) {
    GtkWidget *label = gtk_label_new(text.c_str());
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
    gtk_label_set_width_chars(GTK_LABEL(label), 1);
    GIcon *gi = icon.empty() ? nullptr : g_icon_new_for_string(icon.c_str(), nullptr);
    if (!gi) {
        gtk_button_set_child(GTK_BUTTON(btn), label);
        return;
    }
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_halign(box, GTK_ALIGN_CENTER);
    GtkWidget *img = gtk_image_new_from_gicon(gi);
    g_object_unref(gi);
    gtk_box_append(GTK_BOX(box), img);
    gtk_box_append(GTK_BOX(box), label);
    gtk_button_set_child(GTK_BUTTON(btn), box);
}

static std::string fold_gradient(const std::string &back) {
    return "linear-gradient(to bottom left, " + back + " 0%, " + back + " 49%, rgba(0,0,0,0.5) 49%,"
           " rgba(40,46,54,0.95) 52%, rgba(84,89,96,0.95) 100%)";
}

int ButtonBar::add_bank(const std::vector<ButtonSpec> &specs) {
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 3);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 3);
    gtk_grid_set_row_homogeneous(GTK_GRID(grid), TRUE);
    gtk_grid_set_column_homogeneous(GTK_GRID(grid), TRUE);
    // Rows keep the natural height of a button: the main bar, the path column and the media column then have
    // rows of the same height and line up, whatever number of rows each of them has.
    gtk_widget_set_valign(grid, GTK_ALIGN_START);


    bool arrow_css = false;                   // the rules of the path arrows are added once per bank
    for (int i = 0; i < rows_ * cols_; ++i) {
        const ButtonSpec empty;
        const ButtonSpec &spec = i < static_cast<int>(specs.size()) ? specs[i] : empty;
        bool is_empty = spec.label.empty() && !spec.on_left && !spec.on_right;

        if (spec.split) {
            struct SplitCtx { ButtonBar *bar; std::function<void()> fn; };
            std::string cls = "wb" + std::to_string(id_) + "-" + std::to_string(css_counter_++) + "s";
            if (!spec.bg.empty() || !spec.fg.empty()) {
                css_ += "button." + cls + " {";
                if (!spec.bg.empty()) css_ += " background: " + spec.bg + ";";
                if (!spec.fg.empty()) css_ += " color: " + spec.fg + ";";
                css_ += " }\n";
            }
            auto make = [&](const char *label, const std::function<void()> &fn, const char *tip) {
                GtkWidget *b = label ? gtk_button_new_with_label(label) : gtk_button_new();
                gtk_widget_set_focus_on_click(b, FALSE);
                gtk_widget_set_focusable(b, FALSE);
                gtk_widget_set_hexpand(b, TRUE);
                gtk_widget_add_css_class(b, cls.c_str());
                gtk_widget_set_tooltip_text(b, tip);
                g_signal_connect_data(b, "clicked", G_CALLBACK(+[](GtkButton *, gpointer d) {
                    auto *c = static_cast<SplitCtx *>(d);
                    c->bar->run(c->fn);
                }), new SplitCtx{this, fn}, +[](gpointer d, GClosure *) { delete static_cast<SplitCtx *>(d); }, GConnectFlags(0));
                return b;
            };
            std::string where = spec.tooltip.empty() ? spec.label : spec.tooltip;
            bool with_umount = static_cast<bool>(spec.on_split_umount);
            auto shrink = [](GtkWidget *w) {         // long names shrink instead of widening the column
                if (GtkWidget *child = gtk_button_get_child(GTK_BUTTON(w)); child && GTK_IS_LABEL(child)) {
                    gtk_label_set_ellipsize(GTK_LABEL(child), PANGO_ELLIPSIZE_END);
                    gtk_label_set_width_chars(GTK_LABEL(child), 1);
                }
            };
            GtkWidget *split = gtk_grid_new();
            gtk_grid_set_column_homogeneous(GTK_GRID(split), TRUE);
            gtk_grid_set_column_spacing(GTK_GRID(split), 3);
            gtk_widget_set_hexpand(split, TRUE);
            if (with_umount) {
                // The mounted media: the name (2/3) and the unmount part (1/3).
                GtkWidget *name = make(spec.label.c_str(), spec.on_split_left, where.c_str());
                shrink(name);
                GtkWidget *umount = make("\u23CF", spec.on_split_umount, ("Unmount " + spec.label).c_str());
                gtk_grid_attach(GTK_GRID(split), name, 0, 0, 2, 1);
                gtk_grid_attach(GTK_GRID(split), umount, 2, 0, 1, 1);
            } else {
                // The path buttons: two halves, the left one acts on the left lister, the right one on the right.
                GtkWidget *left = make(spec.label.c_str(), spec.on_split_left, (where + "\nOpen in the left lister").c_str());
                GtkWidget *right = make(spec.label.c_str(), spec.on_split_right, (where + "\nOpen in the right lister").c_str());
                shrink(left);
                shrink(right);
                GtkWidget *halves = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 3);
                gtk_box_set_homogeneous(GTK_BOX(halves), TRUE);
                gtk_box_append(GTK_BOX(halves), left);
                gtk_box_append(GTK_BOX(halves), right);
                gtk_grid_attach(GTK_GRID(split), halves, 0, 0, 3, 1);
            }
            gtk_grid_attach(GTK_GRID(grid), split, i % cols_, i / cols_, 1, 1);
            continue;
        }

        GtkWidget *btn = gtk_button_new();
        // Keep keyboard focus in the file lister while using the mouse.
        gtk_widget_set_focus_on_click(btn, FALSE);
        gtk_widget_set_focusable(btn, FALSE);
        gtk_widget_set_hexpand(btn, TRUE);
        // Long titles shrink instead of forcing the window to grow; the icon (path column) before the text.
        put_text(btn, spec.label, spec.icon);

        GtkWidget *fold = nullptr;            // the folded corner (buttons with a second function)
        std::string colour_cls;               // the colour class of this button (the arrows share it)
        if (is_empty) {
            gtk_widget_set_sensitive(btn, FALSE);
        } else {
            auto slot = std::make_unique<Slot>(Slot{this, spec, btn, ""});
            Slot *raw = slot.get();
            slots_.push_back(std::move(slot));

            g_signal_connect(btn, "clicked", G_CALLBACK(on_clicked), raw);

            GtkGesture *right = gtk_gesture_click_new();
            gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(right), GDK_BUTTON_SECONDARY);
            g_signal_connect(right, "pressed", G_CALLBACK(on_right_pressed), raw);
            g_signal_connect(right, "released", G_CALLBACK(on_right_released), raw);
            g_signal_connect(right, "end", G_CALLBACK(on_right_end), raw);
            gtk_widget_add_controller(btn, GTK_EVENT_CONTROLLER(right));

            if (!spec.css_class.empty()) gtk_widget_add_css_class(btn, spec.css_class.c_str());
            if (!spec.tooltip.empty()) gtk_widget_set_tooltip_text(btn, spec.tooltip.c_str());
            // A button with a second function (right click) gets a folded corner.
            if (!spec.right_title.empty() || !spec.right_label.empty()) gtk_widget_add_css_class(btn, "has-second");

            if (!spec.fg.empty() || !spec.bg.empty()) {
                std::string cls = "wb" + std::to_string(id_) + "-" + std::to_string(css_counter_++);
                css_ += "button." + cls + " {";
                if (!spec.bg.empty()) css_ += " background: " + spec.bg + ";";
                if (!spec.fg.empty()) css_ += " color: " + spec.fg + ";";
                css_ += " }\n";
                gtk_widget_add_css_class(btn, cls.c_str());
                colour_cls = cls;
            }
            // The part uncovered by the fold shows the background of the second (right-click) function.
            if (!spec.right_title.empty() || !spec.right_label.empty()) {
                fold = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
                gtk_widget_add_css_class(fold, "fold-corner");
                gtk_widget_set_halign(fold, GTK_ALIGN_END);
                gtk_widget_set_valign(fold, GTK_ALIGN_START);
                gtk_widget_set_can_target(fold, FALSE);
                gtk_widget_set_focusable(fold, FALSE);
                dlog("fold: \"%s\" right_bg='%s'", spec.label.c_str(), spec.right_bg.c_str());
                if (!spec.right_bg.empty()) {
                    // The colour of the second function: a style of the widget itself (highest priority),
                    // it does not depend on the order of the rules or on class names.
                    GtkCssProvider *own = gtk_css_provider_new();
                    std::string rule = ".fold-corner { background-image: " + fold_gradient(spec.right_bg) + "; }";
                    gtk_css_provider_load_from_string(own, rule.c_str());
                    gtk_style_context_add_provider(gtk_widget_get_style_context(fold), GTK_STYLE_PROVIDER(own),
                                                   GTK_STYLE_PROVIDER_PRIORITY_USER);
                    g_object_unref(own);
                }
            }
            // Right-click look: a second rule, placed after the normal one so that it wins while
            // the extra class is set (see show_right).
            if (!spec.right_fg.empty() || !spec.right_bg.empty()) {
                raw->right_class = "wb" + std::to_string(id_) + "-" + std::to_string(css_counter_++) + "r";
                css_ += "button." + raw->right_class + " {";
                if (!spec.right_bg.empty()) css_ += " background: " + spec.right_bg + ";";
                if (!spec.right_fg.empty()) css_ += " color: " + spec.right_fg + ";";
                css_ += " }\n";
            }
        }
        GtkWidget *cell = btn;
        if (fold) {
            cell = gtk_overlay_new();
            gtk_widget_add_css_class(cell, "fold-cell");
            gtk_overlay_set_child(GTK_OVERLAY(cell), btn);
            gtk_overlay_add_overlay(GTK_OVERLAY(cell), fold);
            gtk_widget_set_hexpand(cell, TRUE);
        }
        if (spec.arrows && !is_empty) {
            // [left lister icon][name][right lister icon]: one joined button; the icons open the directory in the left / right lister.
            if (!arrow_css) {
                arrow_css = true;
                // one line between the parts: the arrows lose their inner border, the name's border stays
                css_ += "button.path-arrow { min-width: 0; padding-left: 0; padding-right: 0; }\n"
                        "button.path-arrow-l { border-top-right-radius: 0; border-bottom-right-radius: 0;"
                        " border-right-width: 0; }\n"
                        "button.path-arrow-r { border-top-left-radius: 0; border-bottom-left-radius: 0;"
                        " border-left-width: 0; }\n"
                        "button.path-mid { border-radius: 0; }\n";
            }
            struct ArrowCtx { ButtonBar *bar; std::function<void()> fn; };
            int arrow_min = 0;
            int arrow_w = 0;
            gtk_widget_measure(btn, GTK_ORIENTATION_VERTICAL, -1, &arrow_min, &arrow_w, nullptr, nullptr);
            if (arrow_w < 24 || arrow_w > 60) arrow_w = 32;
            auto arrow = [&](const char *icon, const std::function<void()> &fn, const char *side, const char *tip) {
                GtkWidget *b = gtk_button_new_from_icon_name(icon);
                gtk_widget_set_focus_on_click(b, FALSE);
                gtk_widget_set_focusable(b, FALSE);
                gtk_widget_set_size_request(b, arrow_w, -1);   // square: as wide as the row is high
                gtk_widget_add_css_class(b, "path-arrow");
                gtk_widget_add_css_class(b, side);
                if (!colour_cls.empty()) gtk_widget_add_css_class(b, colour_cls.c_str());
                gtk_widget_set_tooltip_text(b, tip);
                g_signal_connect_data(b, "clicked", G_CALLBACK(+[](GtkButton *, gpointer d) {
                    auto *c = static_cast<ArrowCtx *>(d);
                    c->bar->run(c->fn);
                }), new ArrowCtx{this, fn}, +[](gpointer d, GClosure *) { delete static_cast<ArrowCtx *>(d); }, GConnectFlags(0));
                return b;
            };
            gtk_widget_add_css_class(btn, "path-mid");
            GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
            gtk_widget_set_hexpand(row, TRUE);
            gtk_box_append(GTK_BOX(row), arrow("opusfm-lister-left-symbolic", spec.on_arrow_left, "path-arrow-l", "Open in the left lister"));
            gtk_box_append(GTK_BOX(row), cell);
            gtk_box_append(GTK_BOX(row), arrow("opusfm-lister-right-symbolic", spec.on_arrow_right, "path-arrow-r", "Open in the right lister"));
            cell = row;
        }
        gtk_grid_attach(GTK_GRID(grid), cell, i % cols_, i / cols_, 1, 1);
    }

    // Folded corner: the base look (the dark uncovered part); buttons with a colour of their second
    // function have their own rule after it.
    const std::string corner =
        ".fold-corner { border-radius: 0 6px 0 4px; border-left: 1px solid rgba(0,0,0,0.35);"
        " border-bottom: 1px solid rgba(0,0,0,0.35); background-image: " + fold_gradient("rgb(24,28,34)") + ";"
        " min-width: 8px; min-height: 8px; transition: min-width 180ms ease-out, min-height 180ms ease-out; }\n"
        // only a little peeled; with the mouse over the button it peels off to its full size
        ".fold-cell:hover > .fold-corner { min-width: 14px; min-height: 14px; }\n";
    gtk_css_provider_load_from_string(css_provider_, (css_ + corner + fold_css_).c_str());

    std::string name = "bank" + std::to_string(bank_count_);
    gtk_stack_add_named(GTK_STACK(stack_), grid, name.c_str());
    int index = bank_count_++;
    notify_bank();
    return index;
}

void ButtonBar::clear() {
    for (int i = 0; i < bank_count_; ++i) {
        std::string name = "bank" + std::to_string(i);
        if (GtkWidget *w = gtk_stack_get_child_by_name(GTK_STACK(stack_), name.c_str()))
            gtk_stack_remove(GTK_STACK(stack_), w);
    }
    slots_.clear();
    css_.clear();
    fold_css_.clear();
    css_counter_ = 0;
    bank_count_ = 0;
    current_ = 0;
    gtk_css_provider_load_from_string(css_provider_, "");
}

void ButtonBar::show_bank(int index) {
    if (index < 0 || index >= bank_count_) return;
    current_ = index;
    std::string name = "bank" + std::to_string(index);
    gtk_stack_set_visible_child_name(GTK_STACK(stack_), name.c_str());
    notify_bank();
}

void ButtonBar::next_bank() {
    if (bank_count_ > 0) show_bank((current_ + 1) % bank_count_);
}

void ButtonBar::prev_bank() {
    if (bank_count_ > 0) show_bank((current_ + bank_count_ - 1) % bank_count_);
}

void ButtonBar::run(const std::function<void()> &fn) {
    dlog("bar run: fn=%s", fn ? "set" : "empty");
    if (fn) fn();
    if (after_action_) after_action_();
}

void ButtonBar::on_clicked(GtkButton *, gpointer data) {
    auto *slot = static_cast<Slot *>(data);
    dlog("button clicked: \"%s\" on_left=%s", slot->spec.label.c_str(), slot->spec.on_left ? "yes" : "NO");
    slot->bar->run(slot->spec.on_left);
}

void ButtonBar::show_right(Slot *slot, bool on) {
    if (!slot->btn) return;
    const ButtonSpec &s = slot->spec;
    if (!s.right_label.empty()) {
        // the same shrinking label (and icon) as the original: a longer text must not widen the column while pressed
        put_text(slot->btn, on ? s.right_label : s.label, s.icon);
    }
    if (!slot->right_class.empty()) {
        if (on) gtk_widget_add_css_class(slot->btn, slot->right_class.c_str());
        else gtk_widget_remove_css_class(slot->btn, slot->right_class.c_str());
    }
}

void ButtonBar::on_right_pressed(GtkGestureClick *g, int, double, double, gpointer data) {
    auto *slot = static_cast<Slot *>(data);
    gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED);
    show_right(slot, true);                 // the button shows its right-click look while pressed
}

// The action runs on release (like a normal click), so the pressed look is seen first, and only when
// the pointer is still over the button - pressing and moving away cancels it.
void ButtonBar::on_right_released(GtkGestureClick *, int, double x, double y, gpointer data) {
    auto *slot = static_cast<Slot *>(data);
    int w = gtk_widget_get_width(slot->btn), h = gtk_widget_get_height(slot->btn);
    if (x < 0 || y < 0 || x > w || y > h) return;
    slot->bar->run(slot->spec.on_right);
}

void ButtonBar::on_right_end(GtkGesture *, GdkEventSequence *, gpointer data) {
    show_right(static_cast<Slot *>(data), false);
}
