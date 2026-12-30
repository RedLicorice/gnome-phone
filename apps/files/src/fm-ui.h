/* Small pieces the Files screens use over libneo's (neo-parts.h): a label, a named icon button, a line with a switch and a
 * choice of a few for the dialogs, a long press, and the thin progress line. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* a label in one of the look's text styles, from its start; one line that ends in an ellipsis, unless @wrap */
GtkWidget *fm_label (const char *text, const char *css_class, gboolean wrap);

/* a bar's icon button (neo_icon_button_new) with its @name for assistive technology ("Back" is what the shell's back
 * gesture presses) */
GtkWidget *fm_icon_button (const char *icon_name, const char *name);

/* a dialog's line: the label and a GtkSwitch (@control) at its end, which a tap anywhere turns */
GtkWidget *fm_switch_row (const char *label, gboolean active, GtkWidget **control);

/* one of a few, side by side in a dialog: chips in @columns equal columns, the chosen one on. fm_choice_get: its index */
GtkWidget *fm_choice_new (const char *const *labels, int n_labels, int columns, int chosen);
int        fm_choice_get (GtkWidget *choice);

/* @pressed (gesture, x, y, @data) after a long press on @widget, a row say, which is then not activated */
void       fm_on_long_press (GtkWidget *widget, GCallback pressed, gpointer data);

/* a thin progress line in the accent: a fraction 0..1, or a fraction < 0 for the moving segments of an indeterminate
 * one; @height dp tall */
GtkWidget *fm_progress_new          (double height);
void       fm_progress_set_fraction (GtkWidget *progress, double fraction);

G_END_DECLS
