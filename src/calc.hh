// calc – a small calculator window: the normal keys (+ − × ÷ % ±) and a scientific panel (sin, cos, tan and their
// inverses, ln, log, √, powers, n!, π, e, brackets; degrees / radians). The result shows while typing; Enter or "="
// takes it, Esc clears (and closes when it is empty). The keyboard works as well as the buttons; "," and "." both
// mean the decimal point.
#pragma once

#include <gtk/gtk.h>

#include <string>

namespace calc {

void open(GtkWindow *parent);

// The display in the digital font DSEG (Settings → General → Window; media-fonts/dseg, USE flag dseg) or the system's.
void set_digital(bool on);
bool digital_font_installed();

// The value of an expression ("2*sin(30)+1"); ok false = it cannot be computed. degrees: sin / cos / tan take degrees.
double evaluate(const std::string &expr, bool degrees, bool *ok);

}  // namespace calc
