/* CalcHistory: see calc-history.h.
 *
 * A row, from its top: the day's heading (the first row of a day only), the expression and the result in the row's
 * slice of the day's card, the space under the card (the last row only). Only the rows in view are widgets. */
#include "calc-history.h"
#include "calc-formula.h"
#include "calc-text.h"

#include <glib/gi18n.h>
#include <math.h>
#include <neo.h>
#include <spongy-gtk.h>

#define TOOLBAR        56     /* neo_header_new's */
#define PAD            16     /* over a row's expression and under its result */
#define SIDE           20
#define GAP            14     /* between the expression and the result */
#define CARD_GAP       18     /* under a card (.neo-group) */
#define FORMULA_SIZE   18
#define RESULT_SIZE    26

/* ------------------------------------------------------------------------------------------------------------ */
/* the date */

char *
calc_history_date_string (gint64 time_ms, gint64 now_ms)
{
  g_autoptr (GDateTime) time = g_date_time_new_from_unix_local (time_ms / 1000);
  g_autoptr (GDateTime) now = g_date_time_new_from_unix_local (now_ms / 1000);
  gint64 duration = ABS (now_ms - time_ms);

  if (!time || !now)
    return g_strdup ("");
  if (duration < 7 * 24 * 3600 * (gint64) 1000) {
    /* the days between the two dates, in local time (RelativeDateTimeFormatter.dayDistance) */
    GDate a, b;
    int days;

    g_date_set_dmy (&a, g_date_time_get_day_of_month (time), g_date_time_get_month (time),
                    g_date_time_get_year (time));
    g_date_set_dmy (&b, g_date_time_get_day_of_month (now), g_date_time_get_month (now), g_date_time_get_year (now));
    days = g_date_days_between (&a, &b);
    if (days == 0)
      return g_strdup (_("Today"));
    if (days == 1)
      return g_strdup (_("Yesterday"));
    if (days == -1)
      return g_strdup (_("Tomorrow"));
    if (days > 0)
      return g_strdup_printf (g_dngettext (NULL, "%d day ago", "%d days ago", days), days);
    return g_strdup_printf (g_dngettext (NULL, "In %d day", "In %d days", -days), -days);
  }
  if (g_date_time_get_year (time) != g_date_time_get_year (now))
    return g_date_time_format (time, "%b %-d, %Y");
  return g_date_time_format (time, "%b %-d");
}

/* ------------------------------------------------------------------------------------------------------------ */
/* a row */

/* what every row of a list has the same */
typedef struct {
  int    scale;                       /* device pixels per dp */
  int    title;                       /* dp: a day's heading, its margins included */
  double formula_size, result_size;   /* at the owner's font size */
  double formula, result;             /* dp: the two lines' heights, their padding included */
} Metrics;

typedef struct {
  gboolean first, last;        /* of its day's card */
  int      height;             /* px */
  int      offset;             /* px from the list's end to the row's bottom */
} RowInfo;

#define CALC_TYPE_HISTORY_ROW (calc_history_row_get_type ())
G_DECLARE_FINAL_TYPE (CalcHistoryRow, calc_history_row, CALC, HISTORY_ROW, GtkWidget)

struct _CalcHistoryRow {
  GtkWidget  parent;
  Evaluator *evaluator;
  long       index;
  Metrics    m;
  gboolean   last;
  GtkWidget *title;            /* the day's heading, on its first row; or NULL */
  GtkWidget *formula, *result;
};

G_DEFINE_FINAL_TYPE (CalcHistoryRow, calc_history_row, GTK_TYPE_WIDGET)

static int
row_height_px (const RowInfo *info, const Metrics *m)
{
  return (int) round (((info->first ? m->title : 0) + m->formula + m->result + (info->last ? CARD_GAP : 0)) * m->scale);
}

static void
calc_history_row_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                          int *minimum_baseline, int *natural_baseline)
{
  *minimum = *natural = 0;
}

static void
calc_history_row_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  CalcHistoryRow *self = CALC_HISTORY_ROW (widget);
  int w = MAX (0, width - 2 * NEO_CARD_MARGIN);
  double y = self->title ? self->m.title : 0;

  if (self->title) {
    gtk_widget_measure (self->title, GTK_ORIENTATION_HORIZONTAL, -1, NULL, NULL, NULL, NULL);
    gtk_widget_allocate (self->title, width, self->m.title, -1, NULL);
  }
  calc_formula_set_exact_height (CALC_FORMULA (self->formula), self->m.formula);
  gtk_widget_allocate (self->formula, w, (int) ceil (self->m.formula - 0.001), -1,
                       gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (NEO_CARD_MARGIN, y)));
  calc_result_set_exact_height (CALC_RESULT (self->result), self->m.result);
  gtk_widget_allocate (self->result, w, (int) ceil (self->m.result - 0.001), -1,
                       gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (NEO_CARD_MARGIN, y + self->m.formula)));
}

static void
calc_history_row_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  CalcHistoryRow *self = CALC_HISTORY_ROW (widget);
  graphene_rect_t slice = GRAPHENE_RECT_INIT (NEO_CARD_MARGIN, self->title ? self->m.title : 0,
                                              gtk_widget_get_width (widget) - 2 * NEO_CARD_MARGIN,
                                              self->m.formula + self->m.result);

  if (self->title)
    gtk_widget_snapshot_child (widget, self->title, snapshot);
  neo_card_push_slice (snapshot, &slice, self->title != NULL, self->last, SIDE);
  gtk_widget_snapshot_child (widget, self->formula, snapshot);
  gtk_widget_snapshot_child (widget, self->result, snapshot);
  gtk_snapshot_pop (snapshot);
}

static void
calc_history_row_dispose (GObject *object)
{
  CalcHistoryRow *self = CALC_HISTORY_ROW (object);

  /* onViewRecycled: the row's computation is not needed any more */
  if (self->evaluator && self->result)
    evaluator_cancel (self->evaluator, self->index, TRUE);
  g_clear_pointer (&self->title, gtk_widget_unparent);
  g_clear_pointer (&self->formula, gtk_widget_unparent);
  g_clear_pointer (&self->result, gtk_widget_unparent);
  G_OBJECT_CLASS (calc_history_row_parent_class)->dispose (object);
}

static void
calc_history_row_class_init (CalcHistoryRowClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = calc_history_row_dispose;
  widget_class->measure = calc_history_row_measure;
  widget_class->size_allocate = calc_history_row_size_allocate;
  widget_class->snapshot = calc_history_row_snapshot;
  gtk_widget_class_set_css_name (widget_class, "calc-history-row");
}

static void
calc_history_row_init (CalcHistoryRow *self)
{
}

/* `date`: the heading of the day the row is the first of, or NULL */
static GtkWidget *
calc_history_row_new (Evaluator *evaluator, long index, const char *date, gboolean last, const Metrics *metrics)
{
  CalcHistoryRow *self = g_object_new (CALC_TYPE_HISTORY_ROW, NULL);
  g_autofree char *formula = calc_expr_to_string (evaluator_get_expr (evaluator, index));
  GdkRGBA ink = neo_color (NEO_ON_SURFACE), quiet = neo_color (NEO_ON_SURFACE_VARIANT);

  self->evaluator = evaluator;
  self->index = index;
  self->last = last;
  self->m = *metrics;
  if (date) {
    self->title = neo_group_title_new (date);
    gtk_widget_set_parent (self->title, GTK_WIDGET (self));
  }
  self->formula = calc_formula_new (metrics->formula_size, metrics->formula_size, 0);
  calc_formula_set_padding (CALC_FORMULA (self->formula), PAD, GAP / 2.0, SIDE, SIDE);
  calc_formula_set_scroll_to_end (CALC_FORMULA (self->formula), FALSE);
  calc_formula_set_color (CALC_FORMULA (self->formula), &quiet);
  calc_formula_set_text (CALC_FORMULA (self->formula), formula, NULL);
  gtk_widget_set_parent (self->formula, GTK_WIDGET (self));
  self->result = calc_result_new (metrics->result_size);
  calc_result_set_padding (CALC_RESULT (self->result), GAP / 2.0, PAD, SIDE, SIDE);
  calc_result_set_color (CALC_RESULT (self->result), &ink);
  /* the default request, SHOULD_REQUIRE, with the result as its own listener */
  calc_result_set_evaluator (CALC_RESULT (self->result), evaluator, index);
  gtk_widget_set_parent (self->result, GTK_WIDGET (self));
  return GTK_WIDGET (self);
}

/* ------------------------------------------------------------------------------------------------------------ */
/* the list: a GtkScrollable for SpongyScrollView, laying out only the rows in view */

#define CALC_TYPE_HISTORY_LIST (calc_history_list_get_type ())
G_DECLARE_FINAL_TYPE (CalcHistoryList, calc_history_list, CALC, HISTORY_LIST, GtkWidget)

struct _CalcHistoryList {
  GtkWidget      parent;
  Evaluator     *evaluator;
  long           max_index;
  GArray        *info;          /* RowInfo by position: 0 the newest */
  int            total;         /* px, the rows */
  GtkWidget     *title;         /* no row's: a heading's height is measured on it */
  Metrics        m;             /* m.scale 0: not worked out yet */
  GHashTable    *rows;          /* position -> CalcHistoryRow */
  GtkAdjustment *vadjustment, *hadjustment;
  double         from_end;      /* how far it is scrolled up from its end, dp */
  gboolean       configuring;
};

enum { PROP_0, PROP_HADJUSTMENT, PROP_VADJUSTMENT, PROP_HSCROLL_POLICY, PROP_VSCROLL_POLICY };

G_DEFINE_FINAL_TYPE_WITH_CODE (CalcHistoryList, calc_history_list, GTK_TYPE_WIDGET,
                               G_IMPLEMENT_INTERFACE (GTK_TYPE_SCROLLABLE, NULL))

static guint list_signals[1];

static double
content_height (CalcHistoryList *self, double view, int scale)
{
  return MAX ((double) self->total / scale, view);
}

static void
on_row_long_pressed (CalcResult *result, CalcHistoryList *self)
{
  g_signal_emit (self, list_signals[0], 0, result);
}

/* the rows' heights and places, in device pixels */
static void
ensure_metrics (CalcHistoryList *self, int scale)
{
  g_autoptr (PangoLayout) probe = NULL;
  int offset = 0, title;

  if (self->m.scale == scale)
    return;
  probe = gtk_widget_create_pango_layout (GTK_WIDGET (self), NULL);
  gtk_widget_measure (self->title, GTK_ORIENTATION_VERTICAL, -1, NULL, &title, NULL, NULL);
  self->m = (Metrics) { .scale = scale, .title = title, .formula_size = neo_text_size (probe, FORMULA_SIZE),
                        .result_size = neo_text_size (probe, RESULT_SIZE) };
  self->m.formula = calc_text_view_height (PAD, GAP / 2.0, self->m.formula_size, scale);
  self->m.result = calc_text_view_height (GAP / 2.0, PAD, self->m.result_size, scale);
  for (guint p = 0; p < self->info->len; p++) {
    RowInfo *info = &g_array_index (self->info, RowInfo, p);

    info->height = row_height_px (info, &self->m);
    info->offset = offset;
    offset += info->height;
  }
  self->total = offset;
}

static void
calc_history_list_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  CalcHistoryList *self = CALC_HISTORY_LIST (widget);
  int scale = neo_device_scale (widget);
  double content, value;
  GHashTableIter iter;
  gpointer key, row;

  ensure_metrics (self, scale);
  content = content_height (self, height, scale);
  value = MAX (0, content - height - self->from_end);
  self->from_end = content - height - value;
  if (self->vadjustment) {
    self->configuring = TRUE;
    gtk_adjustment_configure (self->vadjustment, value, 0, content, height * 0.1, height * 0.9, height);
    self->configuring = FALSE;
  }
  /* the rows that show: the content's bottom is `content`, a row's bottom `offset` px above it */
  for (guint p = 0; p < self->info->len; p++) {
    RowInfo *info = &g_array_index (self->info, RowInfo, p);
    double bottom = content - (double) info->offset / scale - value;
    double top = bottom - (double) info->height / scale;
    GtkWidget *child;

    if (bottom < 0)
      break;   /* this and every older row is above the view */
    child = g_hash_table_lookup (self->rows, GUINT_TO_POINTER (p));
    if (top > height) {
      if (child) {
        g_hash_table_remove (self->rows, GUINT_TO_POINTER (p));
      }
      continue;
    }
    if (!child) {
      long index = self->max_index - p;
      g_autofree char *date = NULL;
      CalcHistoryRow *r;

      if (info->first)
        date = calc_history_date_string (evaluator_get_time_stamp (self->evaluator, index),
                                         g_get_real_time () / 1000);
      child = calc_history_row_new (self->evaluator, index, date, info->last, &self->m);
      r = CALC_HISTORY_ROW (child);
      g_signal_connect (r->result, "long-pressed", G_CALLBACK (on_row_long_pressed), self);
      gtk_widget_set_parent (child, widget);
      g_hash_table_insert (self->rows, GUINT_TO_POINTER (p), child);
    }
    gtk_widget_allocate (child, width, (int) ceil ((double) info->height / scale - 0.001), -1,
                         gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (0, top)));
  }
  /* the rows scrolled out above */
  g_hash_table_iter_init (&iter, self->rows);
  while (g_hash_table_iter_next (&iter, &key, &row)) {
    RowInfo *info = &g_array_index (self->info, RowInfo, GPOINTER_TO_UINT (key));
    double bottom = content - (double) info->offset / scale - value;

    if (bottom < 0)
      g_hash_table_iter_remove (&iter);
  }
}

static void
calc_history_list_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                           int *minimum_baseline, int *natural_baseline)
{
  *minimum = *natural = 0;
}

static void
calc_history_list_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  gtk_snapshot_push_clip (snapshot, &GRAPHENE_RECT_INIT (0, 0, gtk_widget_get_width (widget),
                                                         gtk_widget_get_height (widget)));
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    gtk_widget_snapshot_child (widget, child, snapshot);
  gtk_snapshot_pop (snapshot);
}

static void
on_value_changed (GtkAdjustment *adjustment, CalcHistoryList *self)
{
  if (self->configuring)
    return;
  self->from_end = gtk_adjustment_get_upper (adjustment) - gtk_adjustment_get_page_size (adjustment)
                   - gtk_adjustment_get_value (adjustment);
  gtk_widget_queue_allocate (GTK_WIDGET (self));
}

static void
set_vadjustment (CalcHistoryList *self, GtkAdjustment *adjustment)
{
  if (self->vadjustment) {
    g_signal_handlers_disconnect_by_func (self->vadjustment, on_value_changed, self);
    g_clear_object (&self->vadjustment);
  }
  if (adjustment) {
    self->vadjustment = g_object_ref_sink (adjustment);
    g_signal_connect (adjustment, "value-changed", G_CALLBACK (on_value_changed), self);
  }
  gtk_widget_queue_allocate (GTK_WIDGET (self));
}

static void
calc_history_list_set_property (GObject *object, guint id, const GValue *value, GParamSpec *pspec)
{
  CalcHistoryList *self = CALC_HISTORY_LIST (object);

  switch (id) {
  case PROP_VADJUSTMENT:
    set_vadjustment (self, g_value_get_object (value));
    break;
  case PROP_HADJUSTMENT:
    g_clear_object (&self->hadjustment);
    if (g_value_get_object (value))
      self->hadjustment = g_object_ref_sink (g_value_get_object (value));
    break;
  case PROP_HSCROLL_POLICY:
  case PROP_VSCROLL_POLICY:
    break;
  default:
    G_OBJECT_WARN_INVALID_PROPERTY_ID (object, id, pspec);
  }
}

static void
calc_history_list_get_property (GObject *object, guint id, GValue *value, GParamSpec *pspec)
{
  CalcHistoryList *self = CALC_HISTORY_LIST (object);

  switch (id) {
  case PROP_VADJUSTMENT:
    g_value_set_object (value, self->vadjustment);
    break;
  case PROP_HADJUSTMENT:
    g_value_set_object (value, self->hadjustment);
    break;
  case PROP_HSCROLL_POLICY:
  case PROP_VSCROLL_POLICY:
    g_value_set_enum (value, GTK_SCROLL_MINIMUM);
    break;
  default:
    G_OBJECT_WARN_INVALID_PROPERTY_ID (object, id, pspec);
  }
}

static void
calc_history_list_dispose (GObject *object)
{
  CalcHistoryList *self = CALC_HISTORY_LIST (object);

  g_clear_pointer (&self->rows, g_hash_table_unref);
  g_clear_pointer (&self->title, gtk_widget_unparent);
  set_vadjustment (self, NULL);
  g_clear_object (&self->hadjustment);
  g_clear_pointer (&self->info, g_array_unref);
  G_OBJECT_CLASS (calc_history_list_parent_class)->dispose (object);
}

static void
calc_history_list_class_init (CalcHistoryListClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  object_class->dispose = calc_history_list_dispose;
  object_class->set_property = calc_history_list_set_property;
  object_class->get_property = calc_history_list_get_property;
  widget_class->measure = calc_history_list_measure;
  widget_class->size_allocate = calc_history_list_size_allocate;
  widget_class->snapshot = calc_history_list_snapshot;
  g_object_class_override_property (object_class, PROP_HADJUSTMENT, "hadjustment");
  g_object_class_override_property (object_class, PROP_VADJUSTMENT, "vadjustment");
  g_object_class_override_property (object_class, PROP_HSCROLL_POLICY, "hscroll-policy");
  g_object_class_override_property (object_class, PROP_VSCROLL_POLICY, "vscroll-policy");
  gtk_widget_class_set_css_name (widget_class, "calc-history-list");
  list_signals[0] = g_signal_new ("result-long-pressed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                  NULL, NULL, G_TYPE_NONE, 1, CALC_TYPE_RESULT);
}

static void
unparent_row (gpointer row)
{
  gtk_widget_unparent (row);
}

static void
calc_history_list_init (CalcHistoryList *self)
{
  self->info = g_array_new (FALSE, FALSE, sizeof (RowInfo));
  self->rows = g_hash_table_new_full (NULL, NULL, NULL, unparent_row);
  self->title = neo_group_title_new ("0");
  gtk_widget_set_child_visible (self->title, FALSE);
  gtk_widget_set_parent (self->title, GTK_WIDGET (self));
}

static gboolean
same_day (gint64 a_ms, gint64 b_ms)
{
  g_autoptr (GDateTime) a = g_date_time_new_from_unix_local (a_ms / 1000);
  g_autoptr (GDateTime) b = g_date_time_new_from_unix_local (b_ms / 1000);

  return a && b && g_date_time_get_year (a) == g_date_time_get_year (b)
         && g_date_time_get_day_of_year (a) == g_date_time_get_day_of_year (b);
}

/* onViewCreated: one row per history entry, newest first; which ones start a day (shouldShowHeader), the oldest too */
static GtkWidget *
calc_history_list_new (Evaluator *evaluator)
{
  CalcHistoryList *self = g_object_new (CALC_TYPE_HISTORY_LIST, NULL);
  long count;

  self->evaluator = evaluator;
  self->max_index = evaluator_get_max_index (evaluator);
  count = MAX (0, self->max_index);
  for (long p = 0; p < count; p++) {
    long index = self->max_index - p;
    RowInfo info;

    info.first = p == count - 1
                  || !same_day (evaluator_get_time_stamp (evaluator, index),
                                evaluator_get_time_stamp (evaluator, index - 1));
    info.last = p == 0 || g_array_index (self->info, RowInfo, p - 1).first;
    info.height = info.offset = 0;
    g_array_append_val (self->info, info);
  }
  return GTK_WIDGET (self);
}

/* ------------------------------------------------------------------------------------------------------------ */
/* the history */

struct _CalcHistory {
  GtkWidget    parent;
  Evaluator   *evaluator;
  GtkWidget   *header, *overflow;
  GtkWidget   *body;            /* the list's SpongyScrollView, or the empty page */
  double       exact_width, exact_height;
};

G_DEFINE_FINAL_TYPE (CalcHistory, calc_history, GTK_TYPE_WIDGET)

enum { BACK, MENU, RESULT_LONG_PRESSED, N_SIGNALS };
static guint signals[N_SIGNALS];

static void
calc_history_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                      int *minimum_baseline, int *natural_baseline)
{
  *minimum = *natural = 0;
}

static double
history_width (CalcHistory *self)
{
  return self->exact_width > 0 ? self->exact_width : gtk_widget_get_width (GTK_WIDGET (self));
}

static double
history_height (CalcHistory *self)
{
  return self->exact_height > 0 ? self->exact_height : gtk_widget_get_height (GTK_WIDGET (self));
}

static void
calc_history_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  CalcHistory *self = CALC_HISTORY (widget);
  /* the list, under the bar, as tall as the frame leaves it (the frame grows as the history comes down; the list keeps
   * its end at the bottom); the empty page at least as tall as what it says */
  double h = history_height (self), body_h = MAX (0, h - TOOLBAR);
  int least;

  gtk_widget_measure (self->header, GTK_ORIENTATION_HORIZONTAL, -1, NULL, NULL, NULL, NULL);
  gtk_widget_allocate (self->header, width, TOOLBAR, -1, NULL);
  gtk_widget_measure (self->body, GTK_ORIENTATION_VERTICAL, width, &least, NULL, NULL, NULL);
  gtk_widget_allocate (self->body, width, MAX (least, (int) ceil (body_h - 0.001)), -1,
                       gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (0, h - body_h)));
}

static void
calc_history_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  CalcHistory *self = CALC_HISTORY (widget);

  gtk_snapshot_push_clip (snapshot, &GRAPHENE_RECT_INIT (0, 0, history_width (self), history_height (self)));
  gtk_widget_snapshot_child (widget, self->body, snapshot);
  gtk_widget_snapshot_child (widget, self->header, snapshot);
  gtk_snapshot_pop (snapshot);
}

static void
on_back (GtkWidget *button, CalcHistory *self)
{
  g_signal_emit (self, signals[BACK], 0);
}

static void
on_overflow (GtkWidget *button, CalcHistory *self)
{
  g_signal_emit (self, signals[MENU], 0);
}

static void
on_result_long_pressed (GtkWidget *list, CalcResult *result, CalcHistory *self)
{
  g_signal_emit (self, signals[RESULT_LONG_PRESSED], 0, result);
}

static void
calc_history_dispose (GObject *object)
{
  CalcHistory *self = CALC_HISTORY (object);

  g_clear_pointer (&self->header, gtk_widget_unparent);
  g_clear_pointer (&self->body, gtk_widget_unparent);
  /* onDestroy: the rows' computations go */
  if (self->evaluator)
    evaluator_cancel_non_main (self->evaluator);
  self->evaluator = NULL;
  G_OBJECT_CLASS (calc_history_parent_class)->dispose (object);
}

static void
calc_history_class_init (CalcHistoryClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = calc_history_dispose;
  widget_class->measure = calc_history_measure;
  widget_class->size_allocate = calc_history_size_allocate;
  widget_class->snapshot = calc_history_snapshot;
  gtk_widget_class_set_css_name (widget_class, "calc-history");
  signals[BACK] = g_signal_new ("back", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                G_TYPE_NONE, 0);
  signals[MENU] = g_signal_new ("menu", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                G_TYPE_NONE, 0);
  signals[RESULT_LONG_PRESSED] = g_signal_new ("result-long-pressed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST,
                                               0, NULL, NULL, NULL, G_TYPE_NONE, 1, CALC_TYPE_RESULT);
}

static void
calc_history_init (CalcHistory *self)
{
}

GtkWidget *
calc_history_new (Evaluator *evaluator)
{
  CalcHistory *self = g_object_new (CALC_TYPE_HISTORY, NULL);

  self->evaluator = evaluator;
  self->header = neo_header_new (_("History"), FALSE);
  neo_header_add_back (self->header, G_CALLBACK (on_back), self);
  self->overflow = neo_icon_button_new ("view-more-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->overflow), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  _("More options"), -1);
  g_signal_connect (self->overflow, "clicked", G_CALLBACK (on_overflow), self);
  gtk_box_append (GTK_BOX (self->header), self->overflow);
  if (evaluator_get_max_index (evaluator) > 0) {
    GtkWidget *list = calc_history_list_new (evaluator);

    g_signal_connect (list, "result-long-pressed", G_CALLBACK (on_result_long_pressed), self);
    self->body = spongy_scroll_view_new ();
    spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (self->body), list);
  } else {
    self->body = neo_empty_new ("calc-history-symbolic", _("No history"), NULL, NULL, NULL);
  }
  gtk_widget_set_parent (self->body, GTK_WIDGET (self));
  gtk_widget_set_parent (self->header, GTK_WIDGET (self));
  return GTK_WIDGET (self);
}

void
calc_history_set_exact_size (CalcHistory *self, double width, double height)
{
  if (self->exact_width == width && self->exact_height == height)
    return;
  self->exact_width = width;
  self->exact_height = height;
  gtk_widget_queue_allocate (GTK_WIDGET (self));
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

GtkWidget *
calc_history_get_overflow (CalcHistory *self)
{
  return self->overflow;
}
