/* calc-text: see calc-text.h */
#include "calc-text.h"

#include <math.h>
#include <neo.h>

void
calc_text_set_size (PangoLayout *layout, double size)
{
  neo_layout_set_font (layout, size, CALC_WEIGHT);
}

PangoLayout *
calc_text_layout (GtkWidget *widget, const char *text, double size)
{
  PangoLayout *layout = gtk_widget_create_pango_layout (widget, text);
  PangoAttrList *attrs = pango_attr_list_new ();

  pango_attr_list_insert (attrs, pango_attr_font_features_new ("tnum, cv03, cv04"));
  pango_layout_set_attributes (layout, attrs);
  pango_attr_list_unref (attrs);
  calc_text_set_size (layout, size);
  return layout;
}

double
calc_text_width (PangoLayout *layout)
{
  PangoRectangle logical;

  pango_layout_get_extents (layout, NULL, &logical);
  return logical.width / (double) PANGO_SCALE;
}

double
calc_text_bottom_baseline (double height, double padding_bottom, double size, int scale)
{
  /* in device pixels, as Android works it out: AlignedTextView takes min (padding, ceil (descent)) off the bottom
   * padding, and gravity bottom puts the line's bottom, FontMetricsInt's descent (the descent rounded), on what is
   * left. Checked on still:calc-typed: the result's "1" ends on row 609, its baseline 610. */
  double descent = CALC_DESCENT * size * scale;
  double padding = round (padding_bottom * scale);
  double compound = padding - MIN (padding, ceil (descent));

  return (round (height * scale) - compound - round (descent)) / scale;
}

/* the height of a wrap_content AlignedTextView with one line of `size` (onMeasure), dp */
double
calc_text_view_height (double padding_top, double padding_bottom, double size, int scale)
{
  double px = size * scale;
  double ascent = CALC_ASCENT * px, descent = CALC_DESCENT * px;
  double top = round (padding_top * scale), bottom = round (padding_bottom * scale);
  /* the top padding loses what lies between the ascent and the top of a capital H (getTextBounds rounds out) */
  double top_offset = MIN (top, ceil (ascent - ceil (CALC_CAP_HEIGHT * px)));
  double bottom_offset = MIN (bottom, ceil (descent));

  /* the line: FontMetricsInt's ascent and descent, rounded. Checked on still:calc-history: 139 px a row */
  return (top - top_offset + round (ascent) + round (descent) + bottom - bottom_offset) / scale;
}

void
calc_text_draw (GtkSnapshot *snapshot, PangoLayout *layout, double x, double baseline, const GdkRGBA *color)
{
  double top = baseline - pango_layout_get_baseline (layout) / (double) PANGO_SCALE;

  gtk_snapshot_save (snapshot);
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (x, top));
  gtk_snapshot_append_layout (snapshot, layout, color);
  gtk_snapshot_restore (snapshot);
}
