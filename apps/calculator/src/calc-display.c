/* CalcDisplay: see calc-display.h. The formula and the result are placed in device pixels: in portrait LinearLayout gives
 * the first weighted child the share rounded down, the handle's 60 px are under them. */
#include "calc-display.h"
#include "calc-text.h"

#include <glib/gi18n.h>
#include <math.h>
#include <neo.h>

#define TOOLBAR           56      /* neo_header_new's, dp */
#define HANDLE_WIDTH      24      /* drag_handle.xml */
#define HANDLE_HEIGHT     4
#define HANDLE_RADIUS     2
#define HANDLE_MARGIN     8       /* drag_handle_margin */

struct _CalcDisplay {
  GtkWidget    parent;
  gboolean     one_line;
  GtkWidget   *formula;
  GtkWidget   *result;
  GtkWidget   *header, *mode, *overflow;
  double       exact_width, exact_height;

  /* onResult */
  gboolean     showing_result;
  double       result_scale;
  /* where the formula and the result are, dp: for onResult's translations */
  double       formula_y, formula_h, result_y, result_h;
};

G_DEFINE_FINAL_TYPE (CalcDisplay, calc_display, GTK_TYPE_WIDGET)

static double
display_width (CalcDisplay *self)
{
  return self->exact_width > 0 ? self->exact_width : gtk_widget_get_width (GTK_WIDGET (self));
}

static double
display_height (CalcDisplay *self)
{
  return self->exact_height > 0 ? self->exact_height : gtk_widget_get_height (GTK_WIDGET (self));
}

static void
calc_display_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                      int *minimum_baseline, int *natural_baseline)
{
  *minimum = *natural = 0;
}

static void
calc_display_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  CalcDisplay *self = CALC_DISPLAY (widget);
  int scale = neo_device_scale (widget);
  int W = (int) round (display_width (self) * scale), H = (int) round (display_height (self) * scale);
  int toolbar = TOOLBAR * scale;
  int handle = (HANDLE_HEIGHT + 2 * HANDLE_MARGIN) * scale;
  int inner = MAX (0, H - toolbar - handle);
  double w = (double) W / scale;
  double formula_ty = 0, result_ty = 0;
  GskTransform *t;

  if (self->one_line) {
    self->formula_y = self->result_y = (double) toolbar / scale;
    self->formula_h = self->result_h = (double) inner / scale;
  } else {
    int formula = inner / 2;
    self->formula_y = (double) toolbar / scale;
    self->formula_h = (double) formula / scale;
    self->result_y = (double) (toolbar + formula) / scale;
    self->result_h = (double) (inner - formula) / scale;
  }

  if (self->showing_result) {
    double formula_bottom = self->formula_y + self->formula_h, result_bottom = self->result_y + self->result_h;
    double result_pad_bottom, result_pad_end;

    calc_result_get_padding (CALC_RESULT (self->result), &result_pad_bottom, &result_pad_end);
    /* the formula's bottom padding is 8 dp (portrait), 28 (landscape): DisplayTextStyle.Formula */
    result_ty = (formula_bottom - result_bottom) - ((self->one_line ? 28 : 8) - result_pad_bottom);
    formula_ty = self->one_line ? -((double) toolbar / scale + formula_bottom) : -formula_bottom;
  }

  calc_formula_set_exact_height (CALC_FORMULA (self->formula), self->formula_h);
  gtk_widget_allocate (self->formula, (int) ceil (w - 0.001), (int) ceil (self->formula_h - 0.001), -1,
                       gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (0, self->formula_y + formula_ty)));

  calc_result_set_exact_height (CALC_RESULT (self->result), self->result_h);
  t = gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (0, self->result_y + result_ty));
  if (self->showing_result && self->result_scale != 1) {
    /* about the bottom end, less the padding (setPivotX/Y) */
    double pad_bottom, pad_end;

    calc_result_get_padding (CALC_RESULT (self->result), &pad_bottom, &pad_end);
    graphene_point_t pivot = GRAPHENE_POINT_INIT (w - pad_end, self->result_h - pad_bottom);
    t = gsk_transform_translate (t, &pivot);
    t = gsk_transform_scale (t, self->result_scale, self->result_scale);
    t = gsk_transform_translate (t, &GRAPHENE_POINT_INIT (-pivot.x, -pivot.y));
  }
  gtk_widget_allocate (self->result, (int) ceil (w - 0.001), (int) ceil (self->result_h - 0.001), -1, t);

  gtk_widget_measure (self->header, GTK_ORIENTATION_HORIZONTAL, -1, NULL, NULL, NULL, NULL);
  gtk_widget_allocate (self->header, width, TOOLBAR, -1, NULL);
}

static void
calc_display_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  CalcDisplay *self = CALC_DISPLAY (widget);
  int scale = neo_device_scale (widget);
  double w = display_width (self), h = display_height (self);
  GdkRGBA quiet = neo_color_alpha (NEO_ON_SURFACE_VARIANT, 0.5f);

  /* the children: clipped to the display, as a ViewGroup clips them (the formula leaves at the top) */
  gtk_snapshot_push_clip (snapshot, &GRAPHENE_RECT_INIT (0, 0, w, h));
  gtk_widget_snapshot_child (widget, self->formula, snapshot);
  gtk_widget_snapshot_child (widget, self->result, snapshot);
  gtk_snapshot_pop (snapshot);
  gtk_widget_snapshot_child (widget, self->header, snapshot);

  /* the drag handle */
  {
    double hx = round ((w * scale - HANDLE_WIDTH * scale) / 2) / scale;
    double hy = h - HANDLE_MARGIN - HANDLE_HEIGHT;
    GskRoundedRect handle;

    gsk_rounded_rect_init_from_rect (&handle, &GRAPHENE_RECT_INIT (hx, hy, HANDLE_WIDTH, HANDLE_HEIGHT),
                                     HANDLE_RADIUS);
    gtk_snapshot_push_rounded_clip (snapshot, &handle);
    gtk_snapshot_append_color (snapshot, &quiet, &handle.bounds);
    gtk_snapshot_pop (snapshot);
  }
}

static void
calc_display_dispose (GObject *object)
{
  CalcDisplay *self = CALC_DISPLAY (object);

  g_clear_pointer (&self->formula, gtk_widget_unparent);
  g_clear_pointer (&self->result, gtk_widget_unparent);
  g_clear_pointer (&self->header, gtk_widget_unparent);
  G_OBJECT_CLASS (calc_display_parent_class)->dispose (object);
}

static void
calc_display_class_init (CalcDisplayClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = calc_display_dispose;
  widget_class->measure = calc_display_measure;
  widget_class->size_allocate = calc_display_size_allocate;
  widget_class->snapshot = calc_display_snapshot;
  gtk_widget_class_set_css_name (widget_class, "calc-display");
}

static void
calc_display_init (CalcDisplay *self)
{
  self->result_scale = 1;
}

GtkWidget *
calc_display_new (gboolean one_line)
{
  CalcDisplay *self = g_object_new (CALC_TYPE_DISPLAY, NULL);

  self->one_line = one_line;
  if (one_line) {
    /* values-land/dimens.xml */
    self->formula = calc_formula_new (42, 56, 8);
    calc_formula_set_padding (CALC_FORMULA (self->formula), 8, 28, 16, 16);
    self->result = calc_result_new (42);
    calc_result_set_padding (CALC_RESULT (self->result), 8, 28, 16, 16);
    /* the result starts invisible (display_one_line.xml) */
    gtk_widget_set_child_visible (self->result, FALSE);
  } else {
    self->formula = calc_formula_new (32, 48, 8);
    calc_formula_set_padding (CALC_FORMULA (self->formula), 16, 8, 16, 16);
    self->result = calc_result_new (32);
    calc_result_set_padding (CALC_RESULT (self->result), 8, 32, 16, 16);
  }
  gtk_widget_set_parent (self->formula, GTK_WIDGET (self));
  gtk_widget_set_parent (self->result, GTK_WIDGET (self));
  self->header = neo_header_new (_("Calculator"), TRUE);
  self->mode = gtk_label_new (NULL);
  gtk_widget_add_css_class (self->mode, "neo-row-sub");
  gtk_box_append (GTK_BOX (self->header), self->mode);
  self->overflow = neo_icon_button_new ("view-more-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->overflow), GTK_ACCESSIBLE_PROPERTY_LABEL, _("More options"), -1);
  gtk_box_append (GTK_BOX (self->header), self->overflow);
  gtk_widget_set_parent (self->header, GTK_WIDGET (self));
  return GTK_WIDGET (self);
}

CalcFormula *
calc_display_get_formula (CalcDisplay *self)
{
  return CALC_FORMULA (self->formula);
}

CalcResult *
calc_display_get_result (CalcDisplay *self)
{
  return CALC_RESULT (self->result);
}

GtkWidget *
calc_display_get_overflow (CalcDisplay *self)
{
  return self->overflow;
}

void
calc_display_set_mode (CalcDisplay *self, const char *mode)
{
  gtk_label_set_label (GTK_LABEL (self->mode), mode);
}

void
calc_display_set_title_opacity (CalcDisplay *self, double opacity)
{
  gtk_widget_set_opacity (neo_header_get_title (self->header), opacity);
}

void
calc_display_set_exact_size (CalcDisplay *self, double width, double height)
{
  if (self->exact_width == width && self->exact_height == height)
    return;
  self->exact_width = width;
  self->exact_height = height;
  gtk_widget_queue_allocate (GTK_WIDGET (self));
}

void
calc_display_show_result (CalcDisplay *self, double scale)
{
  self->showing_result = TRUE;
  self->result_scale = scale;
  gtk_widget_queue_allocate (GTK_WIDGET (self));
}

void
calc_display_restore_positions (CalcDisplay *self)
{
  self->showing_result = FALSE;
  self->result_scale = 1;
  gtk_widget_queue_allocate (GTK_WIDGET (self));
}

void
calc_display_set_visible (CalcDisplay *self, gboolean formula, gboolean result)
{
  gtk_widget_set_child_visible (self->formula, formula);
  gtk_widget_set_child_visible (self->result, result);
}
