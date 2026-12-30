/* Text for the widgets that draw themselves (Month, Agenda, Day, the date picker): in the theme's face
 * (neo_layout_set_font), placed by its baseline on whole device pixels. Sizes in dp; @scale is the device pixels per dp
 * (neo_device_scale). What is read as text takes its size from cal_text_size, the owner's font size. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* @size at the owner's font size (Settings › Display) */
double       cal_text_size   (GtkWidget *widget, double size);
/* a line of @size: its ascent and its height, in dp, on whole device pixels */
void         cal_paint_line  (double size, int scale, double *ascent, double *height);

PangoLayout *cal_text_layout (GtkWidget *widget, const char *text, double size, int weight);
/* draws @layout with its first baseline at (@x, @baseline); @align 0 left, 1 right of @x, 0.5 centred on it */
void         cal_text_draw   (GtkSnapshot *snapshot, PangoLayout *layout, double x, double baseline, double align,
                              const GdkRGBA *color);
/* a one-line layout cut to @width with an ellipsis at the end */
void         cal_text_ellipsize (PangoLayout *layout, double width);
/* a line through the whole text (a cancelled event's title) */
void         cal_text_strike (PangoLayout *layout);

/* a device-pixel-exact rectangle: [x, x + w) × [y, y + h) rounded to device pixels */
void         cal_fill_rect   (GtkSnapshot *snapshot, int scale, double x, double y, double w, double h,
                              const GdkRGBA *color);

G_END_DECLS
