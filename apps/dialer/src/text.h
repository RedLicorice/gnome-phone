/* Text the Dialer's and Contacts' lists draw themselves, in the theme's own type (libneo's neo_layout_set_font) at the
 * weights of the look language's rows (docs/theme.md), and where a line's box is. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

typedef struct {
  double size;                  /* px */
  int weight;
} TextStyle;

#define TEXT_PRIMARY      ((TextStyle) { 18, 600 })     /* a row's title (.neo-row-title) */
#define TEXT_SECONDARY    ((TextStyle) { 14, 500 })     /* the line under it (.neo-row-sub) */

/* a single-line layout in @style; @width > 0 ellipsizes it at the end to that width */
PangoLayout *text_layout (GtkWidget *widget, TextStyle style, const char *text, double width);
void         text_layout_set_style (PangoLayout *layout, TextStyle style);
/* the height of the layout's line box */
double       text_box_height (PangoLayout *layout, TextStyle style);
/* the layout's line width (its logical width; a wrapped layout's widest line) */
double       text_width (PangoLayout *layout);
/* draws @layout with its box's top-left at (x, box_top) */
void         text_draw (GtkSnapshot *snapshot, PangoLayout *layout, TextStyle style, double x, double box_top,
                        const GdkRGBA *color);

G_END_DECLS
