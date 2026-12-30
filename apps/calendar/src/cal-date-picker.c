/* The date picker (cal-date-picker.h): the chosen date over a month of days, ‹ › or a swipe to the months beside it, the
 * month's name to a list of years.
 *
 * The pencil swaps the month for a field to type the date in, in the locale's short form as digits only ("MM/dd/yyyy",
 * its hint "mm/dd/yyyy", "tt.mm.jjjj"). Typing forward adds the next separator; every change clears the choice (OK off)
 * until the text is as long as the pattern and parses strictly to a day from 1900 to 2100. A second after typing stops, a
 * text that does not is told in a popup, with the pattern and today as an example. The calendar icon goes back to the
 * days, at the month of the day typed. */
#include "cal-date-picker.h"
#include "cal-colors.h"
#include "cal-format.h"
#include "cal-model.h"
#include "cal-page.h"
#include "cal-text.h"

#include <glib/gi18n.h>
#include <math.h>
#include <neo.h>
#include <spongy-gtk.h>
#include <string.h>
#include <unicode/udat.h>
#include <unicode/udatpg.h>
#include <unicode/uloc.h>
#include <unicode/ustring.h>

#define CELL 40.0                       /* a day's height; its width is a seventh of the card's */
#define CELL_MIN 36.0
#define DAY_CIRCLE 36.0                 /* the choice's disc and today's ring */
#define DAY_TEXT_SIZE 15.0
#define DAY_NAME_SIZE 12.0
#define GRID_ROWS 6
#define YEAR_FIRST 1900
#define YEAR_LAST 2100
#define YEAR_ROW 48.0
#define SWIPE_SLOP 8.0
#define NO_DAY 0                        /* no day chosen (a day number is 1 or more) */
#define VALIDATION_MS 1000              /* from the last key to what is wrong with the date */

typedef struct {
  NeoDialog *dialog;
  CalDateChosen chosen;
  gpointer data;
  int selected;                 /* the chosen day, or NO_DAY */
  int month;                    /* the month shown: year · 12 + month − 1 */
  int week_start;
  GtkWidget *selection, *month_label, *stack, *grid, *years, *prev, *next;
  /* the text input mode */
  gboolean text_mode;
  GtkWidget *toggle, *nav, *field, *ok;
  char *pattern;                /* the input format ("MM/dd/yyyy") */
  char *hint;                   /* its placeholder ("mm/dd/yyyy") */
  guint validation;             /* the error a second after typing stops */
  char *pending_error;
  int last_length;
  gboolean setting_text;
} Picker;

/* --- months */

static int
month_of (int day)
{
  GDate date;

  g_date_clear (&date, 1);
  g_date_set_julian (&date, day);
  return g_date_get_year (&date) * 12 + g_date_get_month (&date) - 1;
}

static int
month_start (int month)
{
  GDate date;

  g_date_clear (&date, 1);
  g_date_set_dmy (&date, 1, month % 12 + 1, month / 12);
  return g_date_get_julian (&date);
}

static int
month_days (int month)
{
  return g_date_get_days_in_month (month % 12 + 1, month / 12);
}

/* --- the grid of days: the weekday initials, then the month's days */

#define CAL_TYPE_DAY_GRID (cal_day_grid_get_type ())
G_DECLARE_FINAL_TYPE (CalDayGrid, cal_day_grid, CAL, DAY_GRID, GtkWidget)

struct _CalDayGrid {
  GtkWidget parent;
  Picker *picker;
  double drag_x;
  gboolean swiping;
};

G_DEFINE_FINAL_TYPE (CalDayGrid, cal_day_grid, GTK_TYPE_WIDGET)

static void update (Picker *picker);

static double
column_width (CalDayGrid *self)
{
  return gtk_widget_get_width (GTK_WIDGET (self)) / 7.0;
}

static void
cal_day_grid_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  CalDayGrid *self = CAL_DAY_GRID (widget);
  Picker *picker = self->picker;
  int scale = neo_device_scale (widget), first = month_start (picker->month), n = month_days (picker->month);
  int offset = (cal_day_of_week (first) - picker->week_start + 7) % 7;
  int today = cal_day_number (g_get_real_time () / G_USEC_PER_SEC);
  GdkRGBA ink = cal_ink (), quiet = cal_quiet (), accent = cal_accent (), on_accent = cal_on_accent ();
  double baseline, height, column = column_width (self);
  double size = cal_text_size (widget, DAY_TEXT_SIZE), name_size = cal_text_size (widget, DAY_NAME_SIZE);

  cal_paint_line (name_size, scale, &baseline, &height);
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT ((float) self->drag_x, 0));
  /* the weekdays' initials, from the week's first day */
  for (int i = 0; i < 7; i++)
    {
      g_autoptr(GDateTime) date = g_date_time_new_from_unix_local (cal_day_start (first - offset + i));
      g_autofree char *name = g_date_time_format (date, "%a");
      g_autofree char *initial = g_utf8_substring (name, 0, 1);
      g_autofree char *upper = g_utf8_strup (initial, -1);
      g_autoptr(PangoLayout) layout = cal_text_layout (widget, upper, name_size, 600);

      cal_text_draw (snapshot, layout, column * (i + 0.5), (CELL - height) / 2 + baseline, 0.5, &quiet);
    }
  cal_paint_line (size, scale, &baseline, &height);
  for (int d = 0; d < n; d++)
    {
      int cell = offset + d, day = first + d;
      double x = column * (cell % 7 + 0.5), y = CELL * (cell / 7 + 1);
      g_autofree char *number = g_strdup_printf ("%d", d + 1);
      g_autoptr(PangoLayout) layout = cal_text_layout (widget, number, size, day == today ? 700 : 500);
      const GdkRGBA *color = &ink;
      graphene_rect_t circle = GRAPHENE_RECT_INIT ((float) (x - DAY_CIRCLE / 2), (float) (y + (CELL - DAY_CIRCLE) / 2),
                                                   DAY_CIRCLE, DAY_CIRCLE);
      GskRoundedRect round;

      gsk_rounded_rect_init_from_rect (&round, &circle, DAY_CIRCLE / 2);
      if (day == picker->selected)
        {
          gtk_snapshot_push_rounded_clip (snapshot, &round);
          gtk_snapshot_append_color (snapshot, &accent, &circle);
          gtk_snapshot_pop (snapshot);
          color = &on_accent;
        }
      else if (day == today)
        gtk_snapshot_append_border (snapshot, &round, (float[4]) { 1.5f, 1.5f, 1.5f, 1.5f },
                                    (GdkRGBA[4]) { accent, accent, accent, accent });
      cal_text_draw (snapshot, layout, x, y + (CELL - height) / 2 + baseline, 0.5, color);
    }
}

static void
cal_day_grid_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *min, int *nat,
                      int *min_baseline, int *nat_baseline)
{
  *min = *nat = orientation == GTK_ORIENTATION_HORIZONTAL ? (int) (7 * CELL_MIN)
                                                          : (int) ((GRID_ROWS + 1) * CELL);
}

static void
show_month (Picker *picker, int month)
{
  picker->month = CLAMP (month, YEAR_FIRST * 12, YEAR_LAST * 12 + 11);
  update (picker);
}

static void
on_grid_released (GtkGestureClick *gesture, int n, double x, double y, CalDayGrid *self)
{
  Picker *picker = self->picker;
  int first = month_start (picker->month), offset = (cal_day_of_week (first) - picker->week_start + 7) % 7;
  int column = (int) floor (x / column_width (self)), row = (int) floor (y / CELL) - 1, d;

  if (self->swiping || row < 0 || column < 0 || column > 6)
    return;
  d = row * 7 + column - offset;
  if (d < 0 || d >= month_days (picker->month))
    return;
  picker->selected = first + d;
  update (picker);
}

static void
on_grid_drag_begin (GtkGestureDrag *gesture, double x, double y, CalDayGrid *self)
{
  self->swiping = FALSE;
}

static void
on_grid_drag_update (GtkGestureDrag *gesture, double dx, double dy, CalDayGrid *self)
{
  if (!self->swiping)
    {
      if (fabs (dx) < SWIPE_SLOP || fabs (dx) < fabs (dy))
        return;
      self->swiping = TRUE;
      gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
    }
  self->drag_x = dx;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
on_grid_drag_end (GtkGestureDrag *gesture, double dx, double dy, CalDayGrid *self)
{
  /* a swipe past a third of the width goes to the next or previous one */
  if (self->swiping && fabs (dx) > gtk_widget_get_width (GTK_WIDGET (self)) / 3)
    show_month (self->picker, self->picker->month + (dx < 0 ? 1 : -1));
  self->drag_x = 0;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
cal_day_grid_class_init (CalDayGridClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  widget_class->snapshot = cal_day_grid_snapshot;
  widget_class->measure = cal_day_grid_measure;
  gtk_widget_class_set_accessible_role (widget_class, GTK_ACCESSIBLE_ROLE_GRID);
}

static void
cal_day_grid_init (CalDayGrid *self)
{
  GtkGesture *click = gtk_gesture_click_new ();
  GtkGesture *drag = gtk_gesture_drag_new ();

  gtk_widget_set_overflow (GTK_WIDGET (self), GTK_OVERFLOW_HIDDEN);
  g_signal_connect (click, "released", G_CALLBACK (on_grid_released), self);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (click));
  g_signal_connect (drag, "drag-begin", G_CALLBACK (on_grid_drag_begin), self);
  g_signal_connect (drag, "drag-update", G_CALLBACK (on_grid_drag_update), self);
  g_signal_connect (drag, "drag-end", G_CALLBACK (on_grid_drag_end), self);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (drag));
}

/* --- the dialog */

static void
update (Picker *picker)
{
  /* with nothing chosen (a date being typed) the header says so and OK is off */
  g_autofree char *selection = picker->selected != NO_DAY ? cal_format_picker_date (picker->selected)
                                                          : g_strdup (_("Selected date"));
  g_autofree char *month = cal_format_capital (cal_format_month_year (month_start (picker->month)));
  g_autofree char *current = picker->selected != NO_DAY ? g_strdup_printf (_("Current selection: %s"), selection)
                                                        : g_strdup (_("None"));

  gtk_label_set_label (GTK_LABEL (picker->selection), selection);
  gtk_accessible_update_property (GTK_ACCESSIBLE (picker->selection), GTK_ACCESSIBLE_PROPERTY_LABEL, current, -1);
  gtk_label_set_label (GTK_LABEL (picker->month_label), month);
  gtk_widget_queue_draw (picker->grid);
  if (picker->ok)
    gtk_widget_set_sensitive (picker->ok, picker->selected != NO_DAY);
}

static void
on_prev (NeoPressable *button, Picker *picker)
{
  show_month (picker, picker->month - 1);
}

static void
on_next (NeoPressable *button, Picker *picker)
{
  show_month (picker, picker->month + 1);
}

static void
on_year (NeoPressable *button, Picker *picker)
{
  int year = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (button), "cal-year"));

  /* the year list: the same month in that year, back to the days */
  show_month (picker, year * 12 + picker->month % 12);
  gtk_stack_set_visible_child_name (GTK_STACK (picker->stack), "days");
  gtk_widget_set_visible (picker->prev, TRUE);
  gtk_widget_set_visible (picker->next, TRUE);
}

/* the year shown in view, rows of three: once the list has its size (scrolled before it is laid out,
 * the view clamps the offset to the top) */
static gboolean
scroll_to_year (GtkWidget *years, GdkFrameClock *clock, gpointer data)
{
  Picker *picker = data;

  if (gtk_widget_get_height (years) <= 0)
    return G_SOURCE_CONTINUE;
  spongy_scroll_view_scroll_to (SPONGY_SCROLL_VIEW (years),
                                MAX (0, ((picker->month / 12 - YEAR_FIRST) / 3 - 2) * YEAR_ROW));
  return G_SOURCE_REMOVE;
}

static void
on_month_toggle (NeoPressable *button, Picker *picker)
{
  gboolean years = g_str_equal (gtk_stack_get_visible_child_name (GTK_STACK (picker->stack)), "days");

  gtk_stack_set_visible_child_name (GTK_STACK (picker->stack), years ? "years" : "days");
  gtk_widget_set_visible (picker->prev, !years);
  gtk_widget_set_visible (picker->next, !years);
  if (years)
    gtk_widget_add_tick_callback (picker->years, scroll_to_year, picker, NULL);
}

static void
drop_error (Picker *picker)
{
  g_clear_handle_id (&picker->validation, g_source_remove);
  g_clear_pointer (&picker->pending_error, g_free);
}

static void
on_response (NeoDialog *dialog, int response, Picker *picker)
{
  drop_error (picker);
  if (response == NEO_RESPONSE_OK && picker->selected != NO_DAY)
    picker->chosen (picker->selected, picker->data);
}

/* The year list is as tall as the days (six rows and the weekday row) and scrolls the rest. A size request alone
 * no longer does it: NeoDialog wraps its content's natural height, and the list's is all of its 67 rows, which
 * would stretch the card to the window. Its holder asks for that one height, natural and minimum. */
static void
years_measure (GtkWidget *holder, GtkOrientation orientation, int for_size, int *min, int *nat, int *min_base,
               int *nat_base)
{
  if (orientation == GTK_ORIENTATION_VERTICAL)
    *min = *nat = (int) ((GRID_ROWS + 1) * CELL);
  else
    gtk_widget_measure (gtk_widget_get_first_child (holder), orientation, for_size, min, nat, NULL, NULL);
}

static void
years_allocate (GtkWidget *holder, int width, int height, int baseline)
{
  gtk_widget_allocate (gtk_widget_get_first_child (holder), width, height, baseline, NULL);
}

/* the years page: picker->years is the list, the page its holder */
static GtkWidget *
years_list (Picker *picker)
{
  GtkWidget *grid = gtk_grid_new ();
  GtkWidget *scroll = spongy_scroll_view_new ();

  gtk_grid_set_column_homogeneous (GTK_GRID (grid), TRUE);
  for (int year = YEAR_FIRST; year <= YEAR_LAST; year++)
    {
      g_autofree char *text = g_strdup_printf ("%d", year);
      GtkWidget *label = gtk_label_new (text);
      GtkWidget *button = neo_pressable_new (label);

      gtk_widget_add_css_class (button, "neo-chip");
      gtk_widget_add_css_class (button, "cal-year");
      gtk_widget_set_halign (button, GTK_ALIGN_CENTER);
      if (year == picker->month / 12)
        gtk_widget_add_css_class (button, "neo-on");
      neo_pressable_set_ripple (NEO_PRESSABLE (button), NEO_RIPPLE_BOUNDED, 20);
      g_object_set_data (G_OBJECT (button), "cal-year", GINT_TO_POINTER (year));
      g_signal_connect (button, "clicked", G_CALLBACK (on_year), picker);
      gtk_grid_attach (GTK_GRID (grid), button, (year - YEAR_FIRST) % 3, (year - YEAR_FIRST) / 3, 1, 1);
    }
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroll), grid);
  picker->years = scroll;
  {
    GtkWidget *holder = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);

    gtk_widget_set_layout_manager (holder, gtk_custom_layout_new (NULL, years_measure, years_allocate));
    gtk_box_append (GTK_BOX (holder), scroll);
    return holder;
  }
}

/* --- the date typed: its format */

static char *
utf8 (const UChar *text, int32_t length)
{
  UErrorCode status = U_ZERO_ERROR;
  int32_t size = 0;
  char *out;

  u_strToUTF8 (NULL, 0, &size, text, length, &status);
  if (status != U_BUFFER_OVERFLOW_ERROR && U_FAILURE (status))
    return NULL;
  status = U_ZERO_ERROR;
  out = g_malloc (size + 1);
  u_strToUTF8 (out, size + 1, NULL, text, length, &status);
  if (U_FAILURE (status))
    g_clear_pointer (&out, g_free);
  return out;
}

static char *
regex_replace (const char *text, const char *pattern, const char *replacement)
{
  g_autoptr(GRegex) regex = g_regex_new (pattern, 0, 0, NULL);

  return g_regex_replace_literal (regex, text, -1, 0, replacement, 0, NULL);
}

/* the locale's SHORT date as digits only */
static char *
input_pattern (void)
{
  UErrorCode status = U_ZERO_ERROR;
  UDateFormat *format = udat_open (UDAT_NONE, UDAT_SHORT, cal_format_date_locale (), NULL, 0, NULL, 0, &status);
  UChar pattern[64];
  int32_t length;
  g_autofree char *text = NULL;
  char *steps[6];

  if (U_FAILURE (status))
    return g_strdup ("MM/dd/yyyy");
  length = udat_toPattern (format, FALSE, pattern, G_N_ELEMENTS (pattern), &status);
  udat_close (format);
  text = U_SUCCESS (status) ? utf8 (pattern, length) : NULL;
  if (!text)
    return g_strdup ("MM/dd/yyyy");
  steps[0] = regex_replace (text, "[^dMy/\\-.]", "");
  steps[1] = regex_replace (steps[0], "d{1,2}", "dd");
  steps[2] = regex_replace (steps[1], "M{1,2}", "MM");
  steps[3] = regex_replace (steps[2], "y{1,4}", "yyyy");
  steps[4] = regex_replace (steps[3], "\\.$", "");
  steps[5] = regex_replace (steps[4], "My", "M/y");
  for (int i = 0; i < 5; i++)
    g_free (steps[i]);
  return steps[5];
}

/* the pattern in the language's own letters */
static char *
input_hint (const char *pattern)
{
  GString *hint = g_string_new (NULL);

  for (const char *p = pattern; *p; p++)
    if (*p == 'd')
      g_string_append (hint, C_("date input: day", "d"));
    else if (*p == 'M')
      g_string_append (hint, C_("date input: month", "m"));
    else if (*p == 'y')
      g_string_append (hint, C_("date input: year", "y"));
    else
      g_string_append_c (hint, *p);
  return g_string_free (hint, FALSE);
}

static UDateFormat *
pattern_format (const char *pattern)
{
  UErrorCode status = U_ZERO_ERROR;
  UChar text[64], utc[] = { 'U', 'T', 'C', 0 };
  UDateFormat *format;

  if (strlen (pattern) >= G_N_ELEMENTS (text))
    return NULL;
  u_uastrcpy (text, pattern);
  format = udat_open (UDAT_PATTERN, UDAT_PATTERN, cal_format_date_locale (), utc, -1, text, -1, &status);
  if (U_FAILURE (status))
    return NULL;
  udat_setLenient (format, FALSE);
  return format;
}

/* a day number as text in @format (UTC midnight) */
static char *
format_day (UDateFormat *format, int day)
{
  GDate date, epoch;
  UChar text[64];
  UErrorCode status = U_ZERO_ERROR;
  int32_t length;

  g_date_clear (&date, 1);
  g_date_set_julian (&date, day);
  g_date_clear (&epoch, 1);
  g_date_set_dmy (&epoch, 1, 1, 1970);
  length = udat_format (format, (UDate) g_date_days_between (&epoch, &date) * 86400000.0, text,
                        G_N_ELEMENTS (text), NULL, &status);
  return U_SUCCESS (status) ? utf8 (text, length) : NULL;
}

/* ICU's skeleton yMMMd, for a day before year 1 that the header's format cannot show */
static char *
format_far_day (UDate ms)
{
  UErrorCode status = U_ZERO_ERROR;
  UDateTimePatternGenerator *generator = udatpg_open (cal_format_date_locale (), &status);
  UChar skeleton[] = { 'y', 'M', 'M', 'M', 'd', 0 }, pattern[64], text[64], utc[] = { 'U', 'T', 'C', 0 };
  UDateFormat *format;
  int32_t length;
  char *out = NULL;

  if (U_FAILURE (status))
    return NULL;
  length = udatpg_getBestPattern (generator, skeleton, -1, pattern, G_N_ELEMENTS (pattern), &status);
  udatpg_close (generator);
  if (U_FAILURE (status))
    return NULL;
  format = udat_open (UDAT_PATTERN, UDAT_PATTERN, cal_format_date_locale (), utc, -1, pattern, length, &status);
  if (U_FAILURE (status))
    return NULL;
  length = udat_format (format, ms, text, G_N_ELEMENTS (text), NULL, &status);
  if (U_SUCCESS (status))
    out = utf8 (text, length);
  udat_close (format);
  return out;
}

/* no line break inside a date */
static char *
no_break (const char *text)
{
  g_auto(GStrv) parts = g_strsplit (text ? text : "", " ", -1);

  return g_strjoinv ("\u00a0", parts);
}

/* why, in a popup: its first line the heading, never a line under the field */
static gboolean
on_validation (gpointer data)
{
  Picker *picker = data;
  g_auto(GStrv) lines = g_strsplit (picker->pending_error, "\n", 2);

  picker->validation = 0;
  neo_dialog_alert (picker->field, lines[0], lines[1]);
  return G_SOURCE_REMOVE;
}

/* the choice cleared, then the text parsed once it is as long as the hint */
static void
validate (Picker *picker, const char *text)
{
  UDateFormat *format;
  UErrorCode status = U_ZERO_ERROR;
  UChar input[64];
  int32_t position = 0;
  UDate ms;
  GDate first, last, epoch, day;

  drop_error (picker);
  picker->selected = NO_DAY;
  update (picker);
  if (!*text || g_utf8_strlen (text, -1) < g_utf8_strlen (picker->hint, -1) || strlen (text) >= G_N_ELEMENTS (input))
    return;
  format = pattern_format (picker->pattern);
  if (!format)
    return;
  u_uastrcpy (input, text);
  ms = udat_parse (format, input, -1, &position, &status);
  if (U_FAILURE (status))
    {
      g_autofree char *today = NULL, *use = NULL, *example = NULL, *hint = no_break (picker->hint);
      g_autofree char *use_line = NULL, *example_line = NULL;

      today = format_day (format, cal_day_number (g_get_real_time () / G_USEC_PER_SEC));
      example = no_break (today);
      use_line = g_strdup_printf (_("Use: %s"), hint);
      example_line = g_strdup_printf (_("Example: %s"), example);
      picker->pending_error = g_strconcat (_("Invalid format."), "\n", use_line, "\n", example_line, NULL);
    }
  else
    {
      gint64 days = (gint64) floor (ms / 86400000.0), first_days, last_days;

      g_date_clear (&epoch, 1);
      g_date_set_dmy (&epoch, 1, 1, 1970);
      g_date_clear (&first, 1);
      g_date_set_dmy (&first, 1, 1, YEAR_FIRST);
      g_date_clear (&last, 1);
      g_date_set_dmy (&last, 31, 12, YEAR_LAST);
      first_days = g_date_days_between (&epoch, &first);
      last_days = g_date_days_between (&epoch, &last);
      if (days >= first_days && days <= last_days)
        {
          /* one of the calendar's years: the day is chosen */
          day = first;
          g_date_add_days (&day, (guint) (days - first_days));
          picker->selected = (int) g_date_get_julian (&day);
          picker->month = month_of (picker->selected);
          update (picker);
        }
      else
        {
          /* the day as the header would show it; ICU's yMMMd for one GDate cannot hold (before year 1) */
          gint64 julian = (gint64) g_date_get_julian (&epoch) + days;
          g_autofree char *far = julian >= 1 && julian <= G_MAXINT32 / 2
                                 ? cal_format_picker_date ((int) julian) : format_far_day ((UDate) days * 86400000.0);
          g_autofree char *date = no_break (far);

          picker->pending_error = g_strdup_printf (_("Out of range: %s"), date);
        }
    }
  udat_close (format);
  if (picker->pending_error)
    picker->validation = g_timeout_add (VALIDATION_MS, on_validation, picker);
}

static void
on_date_changed (GtkEditable *editable, Picker *picker)
{
  const char *text = gtk_editable_get_text (editable);
  int length = (int) g_utf8_strlen (text, -1), hint_length = (int) g_utf8_strlen (picker->hint, -1);

  if (picker->setting_text)
    return;
  /* typing forward, the pattern's next character when it is a separator */
  if (length > 0 && length < hint_length && length > picker->last_length)
    {
      gunichar next = g_utf8_get_char (g_utf8_offset_to_pointer (picker->hint, length));

      if (!g_unichar_isalnum (next))
        {
          char separator[7] = { 0 };
          g_autofree char *longer = NULL;

          g_unichar_to_utf8 (next, separator);
          longer = g_strconcat (text, separator, NULL);
          picker->setting_text = TRUE;
          gtk_editable_set_text (editable, longer);
          gtk_editable_set_position (editable, -1);
          picker->setting_text = FALSE;
          text = gtk_editable_get_text (editable);
          length++;
        }
    }
  picker->last_length = length;
  validate (picker, text);
}

/* digits and the separators a date may have */
static void
on_date_insert (GtkEditable *editable, const char *text, int length, int *position, Picker *picker)
{
  for (const char *p = text; length < 0 ? *p : p < text + length; p++)
    if (!g_ascii_isdigit (*p) && !strchr ("/-.", *p))
      {
        g_signal_stop_emission_by_name (editable, "insert-text");
        return;
      }
}

static GtkWidget *
date_field (Picker *picker)
{
  GtkWidget *field = gtk_text_new ();

  gtk_text_set_placeholder_text (GTK_TEXT (field), picker->hint);
  gtk_text_set_input_purpose (GTK_TEXT (field), GTK_INPUT_PURPOSE_NUMBER);
  gtk_widget_add_css_class (field, "neo-field");
  gtk_accessible_update_property (GTK_ACCESSIBLE (field), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Date"), -1);
  g_signal_connect (field, "changed", G_CALLBACK (on_date_changed), picker);
  g_signal_connect (field, "insert-text", G_CALLBACK (on_date_insert), picker);
  gtk_widget_set_visible (field, FALSE);
  return field;
}

/* the pencil and the calendar icon */
static void
on_mode_toggle (NeoPressable *button, Picker *picker)
{
  GtkWidget *image = neo_pressable_get_child (button);

  picker->text_mode = !picker->text_mode;
  gtk_widget_set_visible (picker->nav, !picker->text_mode);
  gtk_widget_set_visible (picker->stack, !picker->text_mode);
  gtk_widget_set_visible (picker->field, picker->text_mode);
  gtk_image_set_from_icon_name (GTK_IMAGE (image), picker->text_mode ? "cal-calendar-symbolic" : "cal-pencil-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  picker->text_mode ? _("Switch to calendar input mode")
                                                    : _("Switch to text input mode"), -1);
  if (picker->text_mode)
    {
      g_autofree char *text = NULL;
      UDateFormat *format = pattern_format (picker->pattern);

      /* the chosen day in the input format, the cursor after it, the keyboard up */
      if (format && picker->selected != NO_DAY)
        text = format_day (format, picker->selected);
      if (format)
        udat_close (format);
      drop_error (picker);
      picker->setting_text = TRUE;
      gtk_editable_set_text (GTK_EDITABLE (picker->field), text ? text : "");
      picker->setting_text = FALSE;
      picker->last_length = (int) g_utf8_strlen (text ? text : "", -1);
      gtk_widget_grab_focus (picker->field);
      gtk_editable_set_position (GTK_EDITABLE (picker->field), -1);
    }
  else
    {
      drop_error (picker);
      gtk_stack_set_visible_child_name (GTK_STACK (picker->stack), "days");
      gtk_widget_set_visible (picker->prev, TRUE);
      gtk_widget_set_visible (picker->next, TRUE);
      if (picker->selected != NO_DAY)
        picker->month = month_of (picker->selected);
      gtk_widget_grab_focus (GTK_WIDGET (button));
      update (picker);
    }
}

static void
picker_free (gpointer data, GClosure *closure)
{
  Picker *picker = data;

  drop_error (picker);
  g_free (picker->pattern);
  g_free (picker->hint);
  g_free (picker);
}

void
cal_date_picker_show (GtkWidget *parent, const char *title, int day, int week_start, CalDateChosen chosen,
                      gpointer data)
{
  Picker *picker = g_new0 (Picker, 1);
  NeoDialog *dialog = neo_dialog_new (title);
  GtkWidget *content = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *head = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *nav = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *toggle_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 4);
  GtkWidget *toggle;
  CalDayGrid *grid;

  picker->dialog = dialog;
  picker->chosen = chosen;
  picker->data = data;
  picker->selected = day;
  picker->month = month_of (day);
  picker->week_start = week_start;
  picker->pattern = input_pattern ();
  picker->hint = input_hint (picker->pattern);

  /* the chosen date, the pencil at its end */
  picker->selection = gtk_label_new (NULL);
  gtk_label_set_xalign (GTK_LABEL (picker->selection), 0);
  gtk_label_set_ellipsize (GTK_LABEL (picker->selection), PANGO_ELLIPSIZE_END);
  gtk_widget_set_hexpand (picker->selection, TRUE);
  gtk_widget_add_css_class (picker->selection, "neo-row-title");
  gtk_box_append (GTK_BOX (head), picker->selection);
  picker->toggle = cal_page_action ("cal-pencil-symbolic", _("Switch to text input mode"));
  g_signal_connect (picker->toggle, "clicked", G_CALLBACK (on_mode_toggle), picker);
  gtk_box_append (GTK_BOX (head), picker->toggle);
  gtk_widget_add_css_class (head, "cal-date-line");
  gtk_box_append (GTK_BOX (content), head);

  /* the month: "November 2026 ▾" (the years), ‹ › */
  picker->nav = nav;
  picker->month_label = gtk_label_new (NULL);
  gtk_label_set_ellipsize (GTK_LABEL (picker->month_label), PANGO_ELLIPSIZE_END);
  gtk_box_append (GTK_BOX (toggle_box), picker->month_label);
  gtk_box_append (GTK_BOX (toggle_box), gtk_image_new_from_icon_name ("cal-drop-down-symbolic"));
  toggle = neo_pressable_new (toggle_box);
  gtk_widget_add_css_class (toggle, "neo-text-button");
  gtk_widget_add_css_class (toggle, "cal-date-month");
  neo_pressable_set_ripple (NEO_PRESSABLE (toggle), NEO_RIPPLE_BOUNDED, 24);
  gtk_accessible_update_property (GTK_ACCESSIBLE (toggle), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION,
                                  _("Switch to year view"), -1);
  g_signal_connect (toggle, "clicked", G_CALLBACK (on_month_toggle), picker);
  gtk_widget_set_halign (toggle, GTK_ALIGN_START);
  gtk_widget_set_hexpand (toggle, TRUE);
  gtk_box_append (GTK_BOX (nav), toggle);
  picker->prev = cal_page_action ("cal-chevron-left-symbolic", _("Change to previous month"));
  g_signal_connect (picker->prev, "clicked", G_CALLBACK (on_prev), picker);
  gtk_box_append (GTK_BOX (nav), picker->prev);
  picker->next = cal_page_action ("cal-chevron-right-symbolic", _("Change to next month"));
  g_signal_connect (picker->next, "clicked", G_CALLBACK (on_next), picker);
  gtk_box_append (GTK_BOX (nav), picker->next);
  gtk_widget_add_css_class (nav, "cal-date-line");
  gtk_box_append (GTK_BOX (content), nav);

  grid = g_object_new (CAL_TYPE_DAY_GRID, NULL);
  grid->picker = picker;
  picker->grid = GTK_WIDGET (grid);
  picker->stack = gtk_stack_new ();
  gtk_stack_add_named (GTK_STACK (picker->stack), picker->grid, "days");
  gtk_stack_add_named (GTK_STACK (picker->stack), years_list (picker), "years");
  gtk_box_append (GTK_BOX (content), picker->stack);
  picker->field = date_field (picker);
  gtk_box_append (GTK_BOX (content), picker->field);

  neo_dialog_set_content (dialog, content);
  neo_dialog_add_button (dialog, _("Cancel"), NEO_RESPONSE_CANCEL);
  picker->ok = neo_dialog_add_button (dialog, _("OK"), NEO_RESPONSE_OK);
  g_signal_connect_data (dialog, "response", G_CALLBACK (on_response), picker, picker_free, 0);
  update (picker);
  neo_dialog_present (dialog, parent);
}
