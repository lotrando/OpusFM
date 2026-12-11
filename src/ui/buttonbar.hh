// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// ButtonBar – the button bank: a grid of configurable buttons with
// several switchable banks.
//
// Each button has a primary action (left click) and an optional secondary
// action (right click), both plain callbacks.
#pragma once

#include <gtk/gtk.h>
#include <functional>
#include <memory>
#include <string>
#include <vector>

struct ButtonSpec {
    std::string label;              // empty label + no action = empty slot
    std::string icon;               // a small symbolic icon before the label (g_icon_to_string form), "" = none
    std::string tooltip;
    std::string fg, bg;             // CSS colours, "" = theme default
    std::string css_class;          // extra style class (e.g. "unsupported")
    std::string left_title, right_title;   // what the clicks do (shown in the button editor)
    // Look while the right mouse button is pressed; empty = same as the normal look.
    std::string right_label, right_fg, right_bg;
    std::function<void()> on_left;
    std::function<void()> on_right;
    // A button split in three (the mounted media): the name over two halves (open in the left /
    // in the right lister) and a third part (unmount). When set, the other actions are not used.
    bool split = false;
    std::function<void()> on_split_left, on_split_right, on_split_umount;
    // The path buttons with lister icons: [▌][name][▐]; the name is a normal button (on_left / on_right), the icons
    // run on_arrow_left / on_arrow_right (open in the left / in the right lister).
    bool arrows = false;
    std::function<void()> on_arrow_left, on_arrow_right;
};

class ButtonBar {
public:
    ButtonBar(int rows, int columns);
    ~ButtonBar();

    ButtonBar(const ButtonBar &) = delete;
    ButtonBar &operator=(const ButtonBar &) = delete;

    GtkWidget *widget() const { return stack_; }

    // Adds a bank; `specs` are laid out row by row, missing slots stay empty.
    int  add_bank(const std::vector<ButtonSpec> &specs);
    void clear();                       // removes all banks (the bar is rebuilt after an edit)
    void set_size(int rows, int columns) { rows_ = rows; cols_ = columns; }   // only while empty (after clear())
    void show_bank(int index);
    void next_bank();
    void prev_bank();
    int  bank_count() const { return bank_count_; }
    int  current_bank() const { return current_; }
    // Called with (current index, count) whenever the visible bank changes.
    void set_bank_callback(std::function<void(int, int)> cb) { bank_cb_ = std::move(cb); notify_bank(); }

    // Called after every executed action (used to give focus back to the lister).
    void set_after_action(std::function<void()> cb) { after_action_ = std::move(cb); }
    void set_wheel_banks(bool on) { wheel_banks_ = on; }   // false: the wheel scrolls the surrounding area instead

private:
    struct Slot { ButtonBar *bar; ButtonSpec spec; GtkWidget *btn = nullptr; std::string right_class; };

    static void on_clicked(GtkButton *, gpointer slot);
    static void on_right_pressed(GtkGestureClick *, int n_press, double x, double y, gpointer slot);
    static void on_right_released(GtkGestureClick *, int n_press, double x, double y, gpointer slot);
    static void on_right_end(GtkGesture *, GdkEventSequence *, gpointer slot);
    static void show_right(Slot *slot, bool on);
    void run(const std::function<void()> &fn);
    void notify_bank() { if (bank_cb_) bank_cb_(current_, bank_count_); }

    int rows_, cols_;
    GtkWidget *stack_;
    GtkCssProvider *css_provider_;
    std::string css_, fold_css_;
    int css_counter_ = 0;
    bool wheel_banks_ = true;
    int id_ = 0;                        // makes the CSS class names of this bar unique (every bar has its own provider)
    int bank_count_ = 0;
    int current_ = 0;
    std::vector<std::unique_ptr<Slot>> slots_;
    std::function<void()> after_action_;
    std::function<void(int, int)> bank_cb_;
};
