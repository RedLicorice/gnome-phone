/* calc-text: drawing one line of text the way Android's TextView places it.
 *
 * The calculator's text is drawn by its own widgets (the formula, the result, the history rows), because their
 * sizes change with the text (the formula shrinks to fit, a result is scaled into the formula's place) and their
 * positions follow Android's rules, not GtkLabel's:
 *  - includeFontPadding off (DisplayTextStyle): the line is the font's ascent and descent, Roboto's hhea 1900 and
 *    -500 of 2048 units;
 *  - AlignedTextView (AlignedTextView.java:46-55) takes up to the height of a capital H's top bearing out of the
 *    top padding and up to the descent out of the bottom padding.
 * So with gravity "bottom" the baseline sits at bottom - max (padding_bottom, descent), give or take a pixel's
 * rounding (calc_text_bottom_baseline has the exact rule).
 *
 * Sizes are px of the widget (dp on the phone). The face is the theme's (neo_layout_set_font); the line keeps Roboto's
 * metrics whatever the face is, so that a theme's font moves nothing. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define CALC_WEIGHT            500          /* the formula, the results and the keys, as the Dialer's dialpad */

/* Roboto's vertical metrics, units of the em (2048) */
#define CALC_ASCENT            (1900 / 2048.0)
#define CALC_DESCENT           (500 / 2048.0)
#define CALC_CAP_HEIGHT        (1456 / 2048.0)

/* a layout of `text` at `size` px with the calculator's font features (tnum, cv03,
 * cv04: DisplayTextStyle's fontFeatureSettings) */
PangoLayout *calc_text_layout (GtkWidget *widget, const char *text, double size);
/* sets the size of a layout made by calc_text_layout */
void         calc_text_set_size (PangoLayout *layout, double size);
/* the advance width of the layout's text, px (Layout.getDesiredWidth) */
double       calc_text_width (PangoLayout *layout);
/* the baseline of a gravity-bottom AlignedTextView `height` tall with `padding_bottom`, for text of `size`, worked
 * out in whole device pixels (`scale` of them to the dp) as Android does */
double       calc_text_bottom_baseline (double height, double padding_bottom, double size, int scale);
/* the height of a wrap_content AlignedTextView holding a line of `size` */
double       calc_text_view_height (double padding_top, double padding_bottom, double size, int scale);
/* draws the layout with its baseline at (x, baseline), x being its left edge */
void         calc_text_draw (GtkSnapshot *snapshot, PangoLayout *layout, double x, double baseline,
                             const GdkRGBA *color);

G_END_DECLS
