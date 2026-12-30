/* StopwatchPage: see stopwatch-page.h. */
#include "stopwatch-page.h"
#include "clock-draw.h"
#include "clock-tab.h"
#include "elapsed.h"
#include "stopwatch-client.h"

#include <glib/gi18n.h>
#include <locale.h>
#include <math.h>
#include <spongy-gtk.h>

#define GUIDELINE       0.1     /* the ring between vertical guidelines at 10 % and 90 % of the width */
#define MAX_CIRCLE      320     /* max_stopwatch_circle_size */
#define STROKE          12      /* stopwatch_circle_size: the ring's width, and twice the dot's radius */
#define TIME_SIZE       72      /* stopwatch_time_text, at most: it shrinks to fit (AutoSizingTextView) */
#define TIME_OUTER      30      /* the time's paddingStart and the hundredths' paddingEnd */
#define TIME_INNER      3       /* the time's paddingEnd and the hundredths' paddingStart */
#define LAPS_TOP        18      /* between the ring and the laps */
#define RUNNING_PERIOD  25      /* REDRAW_PERIOD_RUNNING */
#define PAUSED_PERIOD   500     /* REDRAW_PERIOD_PAUSED */
#define TRANSITION_MS   300     /* AutoTransition: each of its steps, one after the other */

#define TEN_MINUTES   (10 * 60 * 1000)
#define HOUR          (60 * 60 * 1000)
#define TEN_HOURS     (10 * HOUR)
#define HUNDRED_HOURS ((gint64) 100 * HOUR)
#define LRM_SPACE     "‎ "  /* the laps' separator: a space that keeps the digits left to right */

struct _StopwatchPage
{
  GtkWidget parent;
  NeoSnackbar *snackbar;
  StopwatchClient *client;

  GtkWidget *main_text, *hundredths;            /* the time, centred in the ring (place_time) */
  GtkWidget *scroller, *laps;                   /* the laps, a row each, the one running first */
  graphene_rect_t ring;                         /* the time's box (stopwatch_time_wrapper) */

  guint update;                 /* the next update of the time (TimeUpdateRunnable) */
  guint refit;                  /* the time fitted again to a new ring size */
  double fitted;                /* the ring size it was fitted to */
  gint64 shown_time;            /* the time last written (mLastTime) */
  int lap_length, total_length; /* how long the laps' columns were written (mLastFormatted...Length) */
  guint rows;
  gboolean pressed;             /* the ring held down: the time in the accent */
  guint inhibit;                /* the screen kept on while it runs */

  /* the laps coming and going (TransitionManager.beginDelayedTransition): the ring moving between the middle and
   * the top, the list fading */
  gboolean laps_shown;
  NeoAnim *transition;
  double move, fade;            /* 0 in the middle .. 1 at the top; the list's opacity */
  double move_from, fade_from;
  double first_ms;              /* how long the first of the two steps takes */
};

static void stopwatch_page_tab_init (ClockTabInterface *iface);

G_DEFINE_FINAL_TYPE_WITH_CODE (StopwatchPage, stopwatch_page, GTK_TYPE_WIDGET,
                               G_IMPLEMENT_INTERFACE (CLOCK_TYPE_TAB, stopwatch_page_tab_init))

static const Stopwatch *
stopwatch (StopwatchPage *self)
{
  return stopwatch_client_get_stopwatch (self->client);
}

/* --- the time */

/* Utils.getTimeString: "1:02:03", "2:03" or "3" */
static char *
time_string (gint64 time)
{
  int hours = time / HOUR, minutes = time / 60000 % 60, seconds = time / 1000 % 60;

  if (hours)
    return g_strdup_printf ("%d:%02d:%02d", hours, minutes, seconds);
  if (minutes)
    return g_strdup_printf ("%d:%02d", minutes, seconds);
  return g_strdup_printf ("%d", seconds);
}

/* the time shrinks to fit beside the hundredths in the ring ("1:00:00" does not, at 72 sp) */
static void
fit_main_text (StopwatchPage *self)
{
  int hundredths;

  gtk_widget_measure (self->hundredths, GTK_ORIENTATION_HORIZONTAL, -1, NULL, &hundredths, NULL, NULL);
  clock_label_fit (self->main_text, TIME_SIZE, self->ring.size.width - hundredths - 2 * (TIME_OUTER + TIME_INNER));
}

static gboolean
on_refit (gpointer data)
{
  StopwatchPage *self = data;

  self->refit = 0;
  fit_main_text (self);
  return G_SOURCE_REMOVE;
}

/* StopwatchTextController.setTimeString: the hundredths every time they change, the rest every second */
static void
show_time (StopwatchPage *self, gint64 total)
{
  g_autofree char *hundredths = NULL;

  if (self->shown_time / 10 == total / 10)
    return;
  hundredths = g_strdup_printf ("%02d", (int) (total % 1000 / 10));
  gtk_label_set_text (GTK_LABEL (self->hundredths), hundredths);
  if (self->shown_time / 1000 != total / 1000)
    {
      g_autofree char *text = time_string (total);

      gtk_label_set_text (GTK_LABEL (self->main_text), text);
      fit_main_text (self);
    }
  self->shown_time = total;
}

/* --- the laps (LapsAdapter) */

/* LapsAdapter.formatTime: hours and minutes as wide as `max` needs, then seconds and hundredths */
static char *
format_time (gint64 max, gint64 time, const char *separator)
{
  GString *text = g_string_new (NULL);
  gint64 hours = 0;
  int minutes = 0, seconds = 0, hundredths = 0;

  if (time > 0)
    {
      hours = time / HOUR;
      minutes = time % HOUR / 60000;
      seconds = time % 60000 / 1000;
      hundredths = time % 1000 / 10;
    }
  if (max < TEN_MINUTES)
    g_string_append_printf (text, "%d", minutes);
  else if (max < HOUR)
    g_string_append_printf (text, "%02d", minutes);
  else if (max < TEN_HOURS)
    g_string_append_printf (text, "%d%s%02d", (int) hours, separator, minutes);
  else if (max < HUNDRED_HOURS)
    g_string_append_printf (text, "%02d%s%02d", (int) hours, separator, minutes);
  else
    g_string_append_printf (text, "%03d%s%02d", (int) hours, separator, minutes);
  g_string_append_printf (text, "%s%02d%s%02d", separator, seconds, localeconv ()->decimal_point, hundredths);
  return g_string_free (text, FALSE);
}

/* the longest lap sets the lap column's format, the time on the stopwatch the total's */
static char *
format_lap_time (StopwatchPage *self, gint64 lap_time, gint64 now_total)
{
  gint64 longest = MAX (stopwatch_longest_lap_time (stopwatch (self), now_total), lap_time);

  return format_time (longest, lap_time, LRM_SPACE);
}

static char *
format_total (StopwatchPage *self, gint64 total, gint64 now_total)
{
  return format_time (MAX (now_total, total), total, LRM_SPACE);
}

/* the lap's number, its own time, and the total at its end */
static void
add_lap_row (StopwatchPage *self)
{
  GtkWidget *row = neo_row_new (self->laps, NULL, NULL, NULL, NULL);
  GtkWidget *lap_time = gtk_label_new (NULL), *total = gtk_label_new (NULL);

  gtk_widget_add_css_class (lap_time, "neo-row-title");
  gtk_widget_add_css_class (lap_time, "lap-time");
  gtk_widget_add_css_class (total, "neo-row-sub");
  gtk_widget_add_css_class (total, "lap-time");
  neo_row_add_suffix (row, lap_time);
  neo_row_add_suffix (row, total);
}

/* the row at `position`; `number` NULL: as it is */
static void
set_row (StopwatchPage *self, int position, const char *number, const char *lap_time, const char *total)
{
  GtkWidget *row = GTK_WIDGET (gtk_list_box_get_row_at_index (GTK_LIST_BOX (self->laps), position));
  GtkWidget *total_label = gtk_widget_get_last_child (neo_row_get_box (row));

  if (number)
    gtk_label_set_text (GTK_LABEL (neo_row_get_title (row)), number);
  gtk_label_set_text (GTK_LABEL (gtk_widget_get_prev_sibling (total_label)), lap_time);
  gtk_label_set_text (GTK_LABEL (total_label), total);
}

static void refresh_rows (StopwatchPage *self);

/* LapsAdapter.updateCurrentLap: the top row follows the stopwatch; when that makes a column wider, every row is
 * written again in the new format (notifyDataSetChanged) */
static void
update_current_lap (StopwatchPage *self, gint64 total)
{
  const Stopwatch *sw = stopwatch (self);
  g_autofree char *lap_time = NULL, *total_text = NULL;
  int lap_length, total_length;

  if (!self->rows)
    return;
  lap_time = format_lap_time (self, stopwatch_current_lap_time (sw, total), total);
  total_text = format_total (self, total, total);
  lap_length = g_utf8_strlen (lap_time, -1);
  total_length = g_utf8_strlen (total_text, -1);
  if (lap_length != self->lap_length || total_length != self->total_length)
    {
      self->lap_length = lap_length;
      self->total_length = total_length;
      refresh_rows (self);
      return;
    }
  set_row (self, 0, NULL, lap_time, total_text);
}

/* onBindViewHolder for every row: "# 7" while there are fewer than ten, "# 07" from ten */
static void
refresh_rows (StopwatchPage *self)
{
  const Stopwatch *sw = stopwatch (self);
  gint64 now_total = stopwatch_total (sw, elapsed_now ());

  for (guint position = 0; position < self->rows; position++)
    {
      guint number = position ? sw->laps->len - position + 1 : sw->laps->len + 1;
      gint64 lap_time = position ? stopwatch_lap_time (sw, number) : stopwatch_current_lap_time (sw, now_total);
      gint64 total = position ? g_array_index (sw->laps, gint64, number - 1) : now_total;
      g_autofree char *number_text = g_strdup_printf (self->rows < 10 ? _("# %d") : _("# %02d"), number);
      g_autofree char *lap_text = format_lap_time (self, lap_time, now_total);
      g_autofree char *total_text = format_total (self, total, now_total);

      set_row (self, position, number_text, lap_text, total_text);
    }
}

/* one row per lap and one for the lap running, built again when a lap is added */
static void
build_rows (StopwatchPage *self)
{
  guint laps = stopwatch (self)->laps->len;
  guint rows = laps ? laps + 1 : 0;

  if (rows == self->rows)
    return;
  gtk_list_box_remove_all (GTK_LIST_BOX (self->laps));
  for (guint i = 0; i < rows; i++)
    add_lap_row (self);
  self->rows = rows;
  self->lap_length = self->total_length = 0;
  refresh_rows (self);
}

/* --- the laps coming and going */

static void
apply_transition (StopwatchPage *self)
{
  gtk_widget_set_opacity (self->scroller, self->fade);
  gtk_widget_set_child_visible (self->scroller, self->fade > 0);
  /* the old laps fade out as they were (the transition draws the list it captured); now they can go */
  if (!self->laps_shown && self->fade == 0)
    build_rows (self);
  gtk_widget_queue_allocate (GTK_WIDGET (self));
}

/* AutoTransition, in order: what goes fades out, everything moves, what comes fades in, 300 ms each on the default
 * curve. Laps coming have nothing to fade out, so the ring rises and then they fade in; going, they fade out and
 * then the ring sinks back. */
static void
on_transition (NeoAnim *anim, double value, gpointer data)
{
  StopwatchPage *self = data;
  double first = self->first_ms ? spongy_curve (SPONGY_ACCELERATE_DECELERATE, CLAMP (value / self->first_ms, 0, 1)) : 1;
  double second = spongy_curve (SPONGY_ACCELERATE_DECELERATE, CLAMP ((value - self->first_ms) / TRANSITION_MS, 0, 1));

  if (self->laps_shown)
    {
      self->move = self->move_from + (1 - self->move_from) * first;
      self->fade = self->fade_from + (1 - self->fade_from) * second;
    }
  else
    {
      self->fade = self->fade_from * (1 - first);
      self->move = self->move_from * (1 - second);
    }
  apply_transition (self);
}

/* StopwatchFragment.showOrHideLaps */
static void
show_or_hide_laps (StopwatchPage *self, gboolean shown)
{
  double total;

  if (shown == self->laps_shown)
    return;
  self->laps_shown = shown;
  self->move_from = self->move;
  self->fade_from = self->fade;
  self->first_ms = shown ? (self->move < 1 ? TRANSITION_MS : 0) : (self->fade > 0 ? TRANSITION_MS : 0);
  total = self->first_ms + TRANSITION_MS;
  neo_anim_start (self->transition, 0, total, total, 0, SPONGY_LINEAR);
}

/* --- the ring (StopwatchCircleView) */

/* The plain ring; with laps, the first lap is the measure: the part of it the running lap has
 * covered in the accent, the rest quiet, a 2 dp mark in the text's colour where the last lap ended, and a dot where this
 * one is. */
static void
snapshot_ring (StopwatchPage *self, GtkSnapshot *snapshot)
{
  const Stopwatch *sw = stopwatch (self);
  int scale = neo_device_scale (GTK_WIDGET (self));
  /* Android's centre is in whole pixels (getWidth () / 2) */
  double half = floor (self->ring.size.width * scale / 2) / scale;
  double cx = self->ring.origin.x + half, cy = self->ring.origin.y + half;
  double radius = half - STROKE;
  GdkRGBA circle = clock_ring_color (), completed = neo_color (NEO_PRIMARY);
  GdkRGBA marker = neo_color (NEO_ON_SURFACE);
  guint laps = sw->laps->len;
  gint64 total, first, last;
  double done, left;

  if (radius <= 0)
    return;
  if (laps == 0 || laps >= STOPWATCH_MAX_LAPS)
    {
      clock_snapshot_arcs (snapshot, scale, cx, cy, radius, STROKE, (ClockArc[]) { { 0, 360, circle } }, 1);
      return;
    }
  total = stopwatch_total (sw, elapsed_now ());
  first = MAX (g_array_index (sw->laps, gint64, 0), 1);
  last = g_array_index (sw->laps, gint64, laps - 1);
  done = (double) (total - last) / first;
  left = 1 - MIN (done, 1);
  clock_snapshot_arcs (snapshot, scale, cx, cy, radius, STROKE,
                       (ClockArc[]) {
                         { 270 + (1 - left) * 360, left * 360, circle },
                         { 270, done * 360, completed },
                         { 270 + (double) stopwatch_lap_time (sw, laps) / first * 360, 360 / (radius * G_PI), marker },
                       }, laps > 1 ? 3 : 2);
  clock_snapshot_dot (snapshot, cx + radius * cos ((270 + done * 360) * G_PI / 180),
                      cy + radius * sin ((270 + done * 360) * G_PI / 180), STROKE / 2.0, &completed);
}

/* --- updating */

static void
update_time (StopwatchPage *self)
{
  gint64 total = stopwatch_total (stopwatch (self), elapsed_now ());

  show_time (self, total);
  if (stopwatch (self)->state != STOPWATCH_RESET)
    update_current_lap (self, total);
}

/* the paused time blinks */
static void
set_time_opacity (StopwatchPage *self, double opacity)
{
  gtk_widget_set_opacity (self->main_text, opacity);
  gtk_widget_set_opacity (self->hundredths, opacity);
}

static gboolean
on_update (gpointer data)
{
  StopwatchPage *self = data;
  const Stopwatch *sw = stopwatch (self);
  gint64 start = elapsed_now ();
  /* paused, the time blinks: hidden for the first half of every second. DeskClock skips that while "pressed", but
   * asks the ring, which a press on the time never reaches, so in fact it always blinks. */
  gboolean blink = sw->state == STOPWATCH_PAUSED && start % 1000 < 500;

  self->update = 0;
  update_time (self);
  set_time_opacity (self, blink ? 0 : 1);
  /* the ring moves with the lap running, redrawn with the time (StopwatchCircleView.update), not every frame: a
   * frame costs this phone's GL driver more than the drawing in it */
  gtk_widget_queue_draw (GTK_WIDGET (self));
  if (sw->state != STOPWATCH_RESET)
    {
      int period = sw->state == STOPWATCH_PAUSED ? PAUSED_PERIOD : RUNNING_PERIOD;

      self->update = g_timeout_add (MAX (0, start + period - elapsed_now ()), on_update, self);
    }
  return G_SOURCE_REMOVE;
}

/* the screen stays on while it runs in front (adjustWakeLock: FLAG_KEEP_SCREEN_ON) */
static void
adjust_wake_lock (StopwatchPage *self)
{
  GtkApplication *app = GTK_APPLICATION (g_application_get_default ());
  GtkRoot *root = gtk_widget_get_root (GTK_WIDGET (self));
  gboolean keep = stopwatch (self)->state == STOPWATCH_RUNNING && gtk_widget_get_mapped (GTK_WIDGET (self));

  if (keep && !self->inhibit && GTK_IS_WINDOW (root))
    self->inhibit = gtk_application_inhibit (app, GTK_WINDOW (root), GTK_APPLICATION_INHIBIT_IDLE,
                                             _("The stopwatch is running"));
  else if (!keep && self->inhibit)
    {
      gtk_application_uninhibit (app, self->inhibit);
      self->inhibit = 0;
    }
}

/* StopwatchFragment.updateUI */
static void
update_ui (StopwatchPage *self)
{
  const Stopwatch *sw = stopwatch (self);

  adjust_wake_lock (self);
  update_time (self);
  gtk_widget_queue_draw (GTK_WIDGET (self));
  g_clear_handle_id (&self->update, g_source_remove);
  if (sw->state != STOPWATCH_RESET && gtk_widget_get_mapped (GTK_WIDGET (self)))
    on_update (self);
  else
    set_time_opacity (self, 1);
  show_or_hide_laps (self, sw->laps->len > 0);
}

static void
on_changed (StopwatchClient *client, StopwatchPage *self)
{
  guint rows = self->rows;

  /* rows going away stay while they fade out (apply_transition) */
  if (stopwatch (self)->laps->len || !self->laps_shown)
    build_rows (self);
  /* a new lap is scrolled to */
  if (self->rows > rows)
    spongy_scroll_view_scroll_to (SPONGY_SCROLL_VIEW (self->scroller), 0);
  update_ui (self);
  /* the FAB's icon changes at once (DeskClock morphs it, an animated vector this app does not have) */
  clock_tab_update_buttons (CLOCK_TAB (self), CLOCK_ALL_IMMEDIATE);
}

/* --- a tap on the time */

/* CircleTouchListener: only a touch inside the ring's circle is a tap on the time */
static void
on_pressed (GtkGestureClick *gesture, int n_press, double x, double y, StopwatchPage *self)
{
  double r = self->ring.size.width / 2;
  double dx = x - (self->ring.origin.x + r), dy = y - (self->ring.origin.y + r);

  if (dx * dx + dy * dy > r * r)
    {
      gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_DENIED);
      return;
    }
  self->pressed = TRUE;
  gtk_widget_add_css_class (self->main_text, "pressed");
  gtk_widget_add_css_class (self->hundredths, "pressed");
}

static void
unpress (StopwatchPage *self)
{
  self->pressed = FALSE;
  gtk_widget_remove_css_class (self->main_text, "pressed");
  gtk_widget_remove_css_class (self->hundredths, "pressed");
}

static void
toggle (StopwatchPage *self)
{
  if (stopwatch (self)->state == STOPWATCH_RUNNING)
    stopwatch_client_pause (self->client);
  else
    stopwatch_client_start (self->client);
}

static void
on_released (GtkGestureClick *gesture, int n_press, double x, double y, StopwatchPage *self)
{
  if (!self->pressed)
    return;
  unpress (self);
  toggle (self);
}

static void
on_stopped (GtkGesture *gesture, StopwatchPage *self)
{
  unpress (self);
}

/* --- sharing */

/* LapsAdapter.getShareText. Android hands it to a share sheet; this phone has none, so it goes on the clipboard. */
static void
share (StopwatchPage *self)
{
  const Stopwatch *sw = stopwatch (self);
  gint64 total = stopwatch_total (sw, elapsed_now ());
  g_autofree char *time = format_time (total, total, ":");
  g_autofree char *separator = g_strconcat (localeconv ()->decimal_point, " ", NULL);
  g_autoptr(GString) text = g_string_new (NULL);

  g_string_append_printf (text, _("My time is %s"), time);
  g_string_append_c (text, '\n');
  if (sw->laps->len)
    {
      g_string_append (text, _("Lap times:"));
      g_string_append_c (text, '\n');
      for (guint number = 1; number <= sw->laps->len + 1; number++)
        {
          gint64 lap = number <= sw->laps->len ? stopwatch_lap_time (sw, number)
                                               : stopwatch_current_lap_time (sw, total);
          g_autofree char *lap_text = format_time (lap, lap, " ");

          g_string_append_printf (text, "%u%s%s\n", number, separator, lap_text);
        }
    }
  gdk_clipboard_set_text (gtk_widget_get_clipboard (GTK_WIDGET (self)), text->str);
  neo_snackbar_show (self->snackbar, _("Copied to clipboard"), NULL, NULL, NULL, NEO_SNACKBAR_SHORT);
}

/* --- the buttons (onUpdateFab, onUpdateFabButtons) */

static void
stopwatch_page_get_buttons (ClockTab *tab, ClockButton *buttons)
{
  const Stopwatch *sw = stopwatch (STOPWATCH_PAGE (tab));

  if (sw->state == STOPWATCH_RUNNING)
    buttons[CLOCK_FAB] = (ClockButton) { "clock-play-pause-symbolic", _("Pause") };
  else
    buttons[CLOCK_FAB] = (ClockButton) { "clock-pause-play-symbolic", _("Start") };
  if (sw->state == STOPWATCH_RESET)
    return;
  buttons[CLOCK_LEFT] = (ClockButton) { NULL, _("Reset") };
  if (sw->state == STOPWATCH_PAUSED)
    buttons[CLOCK_RIGHT] = (ClockButton) { NULL, _("Share") };
  else if (sw->laps->len < STOPWATCH_MAX_LAPS)
    buttons[CLOCK_RIGHT] = (ClockButton) { NULL, _("Lap") };
}

static void
stopwatch_page_clicked (ClockTab *tab, ClockButtonPosition button)
{
  StopwatchPage *self = STOPWATCH_PAGE (tab);
  const Stopwatch *sw = stopwatch (self);

  if (button == CLOCK_FAB)
    toggle (self);
  else if (button == CLOCK_LEFT)
    stopwatch_client_reset (self->client);
  else if (sw->state == STOPWATCH_RUNNING)
    stopwatch_client_lap (self->client);
  else if (sw->state == STOPWATCH_PAUSED)
    share (self);
}

static void
stopwatch_page_tab_init (ClockTabInterface *iface)
{
  iface->get_buttons = stopwatch_page_get_buttons;
  iface->clicked = stopwatch_page_clicked;
}

/* --- GtkWidget */

/* stopwatch_fragment.xml: the ring's box is square, between the guidelines and at most 320 dp. With no laps it is
 * centred over the buttons; with laps it is at the top and the list fills the
 * rest. */
/* The time and the hundredths in the ring as stopwatch_time.xml's LinearLayout lays them out, in whole device
 * pixels: each text view as wide as its text rounded up, plus its padding; the two side by side, centred, left to
 * right whatever the language; on one baseline at the larger ascent, the row centred by that ascent and the larger
 * descent, each rounded as Paint.getFontMetricsInt rounds them. A GtkBox would align them in whole dp, and
 * GtkLabel cuts its baseline to a whole dp: 1 dp low and 2 px to the left. */
static void
place_time (StopwatchPage *self, int scale)
{
  GtkWidget *labels[2] = { self->main_text, self->hundredths };
  double before[2] = { TIME_OUTER, TIME_INNER }, after[2] = { TIME_INNER, TIME_OUTER };
  double widths[2], baselines[2], row = 0, ascent = 0, descent = 0, size = self->ring.size.width, x, y;

  for (int i = 0; i < 2; i++)
    {
      PangoLayout *layout = gtk_label_get_layout (GTK_LABEL (labels[i]));
      PangoRectangle line;

      pango_layout_get_extents (layout, NULL, &line);
      baselines[i] = (double) pango_layout_get_baseline (layout) / PANGO_SCALE;
      widths[i] = ceil ((double) line.width / PANGO_SCALE * scale) / scale;
      ascent = MAX (ascent, round (baselines[i] * scale) / scale);
      descent = MAX (descent, round (((double) line.height / PANGO_SCALE - baselines[i]) * scale) / scale);
      row += before[i] + widths[i] + after[i];
    }
  x = floor (scale * (size - row) / 2 + 0.5) / scale;
  y = floor (scale * (size - ascent - descent) / 2 + 0.5) / scale + ascent;
  for (int i = 0; i < 2; i++)
    {
      graphene_point_t at = GRAPHENE_POINT_INIT (self->ring.origin.x + x + before[i],
                                                 self->ring.origin.y + y - baselines[i]);
      int width, height;

      gtk_widget_measure (labels[i], GTK_ORIENTATION_HORIZONTAL, -1, NULL, &width, NULL, NULL);
      gtk_widget_measure (labels[i], GTK_ORIENTATION_VERTICAL, width, NULL, &height, NULL, NULL);
      gtk_widget_allocate (labels[i], width, height, -1, gsk_transform_translate (NULL, &at));
      x += before[i] + widths[i] + after[i];
    }
}

static void
stopwatch_page_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  StopwatchPage *self = STOPWATCH_PAGE (widget);
  int scale = neo_device_scale (widget);
  int left = (int) round (GUIDELINE * width), right = (int) round ((1 - GUIDELINE) * width);
  double size = MIN (MIN (right - left, MAX_CIRCLE), height);
  double middle;

  /* in whole device pixels, as ConstraintLayout places them, where GTK's own allocation would round to whole dp
   * (up to 4 px off): the ring centred over the button row, or at the top with laps */
  middle = MAX (floor (scale * (height - NEO_MAIN_BUTTON_SPACE - size) / 2 + 0.5) / scale, 0);
  self->ring = GRAPHENE_RECT_INIT (left + (right - left - size) / 2,
                                   floor (scale * middle * (1 - self->move) + 0.5) / scale, size, size);
  /* a new size changes what fits; the label cannot change in the middle of the layout */
  if (size != self->fitted && !self->refit)
    self->refit = g_idle_add (on_refit, self);
  self->fitted = size;
  place_time (self, scale);
  if (gtk_widget_get_child_visible (self->scroller))
    gtk_widget_size_allocate (self->scroller, &(GtkAllocation) { 0, size, width, MAX (height - size, 0) }, -1);
}

static void
stopwatch_page_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                        int *minimum_baseline, int *natural_baseline)
{
  *minimum = *natural = 0;
}

static void
stopwatch_page_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  snapshot_ring (STOPWATCH_PAGE (widget), snapshot);
  GTK_WIDGET_CLASS (stopwatch_page_parent_class)->snapshot (widget, snapshot);
}

static void
stopwatch_page_map (GtkWidget *widget)
{
  StopwatchPage *self = STOPWATCH_PAGE (widget);

  GTK_WIDGET_CLASS (stopwatch_page_parent_class)->map (widget);
  /* (onStart) the laps may have changed while the tab was away */
  self->lap_length = self->total_length = 0;
  refresh_rows (self);
  update_ui (self);
}

static void
stopwatch_page_unmap (GtkWidget *widget)
{
  StopwatchPage *self = STOPWATCH_PAGE (widget);

  /* (onStop) nothing updates while the tab is away */
  g_clear_handle_id (&self->update, g_source_remove);
  GTK_WIDGET_CLASS (stopwatch_page_parent_class)->unmap (widget);
  adjust_wake_lock (self);
}

static void
stopwatch_page_dispose (GObject *object)
{
  StopwatchPage *self = STOPWATCH_PAGE (object);

  g_clear_handle_id (&self->update, g_source_remove);
  g_clear_handle_id (&self->refit, g_source_remove);
  if (self->inhibit)
    gtk_application_uninhibit (GTK_APPLICATION (g_application_get_default ()), self->inhibit);
  self->inhibit = 0;
  if (self->client)
    g_signal_handlers_disconnect_by_data (self->client, self);
  g_clear_pointer (&self->transition, neo_anim_free);
  g_clear_pointer (&self->main_text, gtk_widget_unparent);
  g_clear_pointer (&self->hundredths, gtk_widget_unparent);
  g_clear_pointer (&self->scroller, gtk_widget_unparent);
  G_OBJECT_CLASS (stopwatch_page_parent_class)->dispose (object);
}

static void
stopwatch_page_class_init (StopwatchPageClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = stopwatch_page_dispose;
  widget_class->measure = stopwatch_page_measure;
  widget_class->size_allocate = stopwatch_page_size_allocate;
  widget_class->snapshot = stopwatch_page_snapshot;
  widget_class->map = stopwatch_page_map;
  widget_class->unmap = stopwatch_page_unmap;
  gtk_widget_class_set_css_name (widget_class, "stopwatch-page");
}

static void
stopwatch_page_init (StopwatchPage *self)
{
  GtkGesture *click;

  self->shown_time = G_MININT64;

  /* stopwatch_time.xml: the time at 72 sp and the hundredths at 42 sp, includeFontPadding off, so a label's own
   * line is right; place_time puts them on one baseline */
  self->main_text = gtk_label_new ("0");
  gtk_widget_add_css_class (self->main_text, "stopwatch-main");
  self->hundredths = gtk_label_new ("00");
  gtk_widget_add_css_class (self->hundredths, "stopwatch-hundredths");
  /* each with its text at its top left, where place_time puts it */
  gtk_label_set_xalign (GTK_LABEL (self->main_text), 0);
  gtk_label_set_yalign (GTK_LABEL (self->main_text), 0);
  gtk_label_set_xalign (GTK_LABEL (self->hundredths), 0);
  gtk_label_set_yalign (GTK_LABEL (self->hundredths), 0);
  gtk_widget_set_parent (self->main_text, GTK_WIDGET (self));
  gtk_widget_set_parent (self->hundredths, GTK_WIDGET (self));

  /* the laps in a card, with room for the buttons under it */
  self->laps = neo_group_new (NULL, NULL);
  gtk_widget_set_margin_top (self->laps, LAPS_TOP);
  gtk_widget_set_margin_bottom (self->laps, NEO_MAIN_BUTTON_SPACE);
  gtk_widget_set_valign (self->laps, GTK_ALIGN_START);
  self->scroller = spongy_scroll_view_new ();
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (self->scroller), self->laps);
  gtk_widget_set_parent (self->scroller, GTK_WIDGET (self));
  gtk_widget_set_child_visible (self->scroller, FALSE);
  self->transition = neo_anim_new (GTK_WIDGET (self), on_transition, self);

  click = gtk_gesture_click_new ();
  g_signal_connect (click, "pressed", G_CALLBACK (on_pressed), self);
  g_signal_connect (click, "released", G_CALLBACK (on_released), self);
  g_signal_connect (click, "stopped", G_CALLBACK (on_stopped), self);
  g_signal_connect (click, "cancel", G_CALLBACK (on_stopped), self);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (click));
}

GtkWidget *
stopwatch_page_new (NeoSnackbar *snackbar)
{
  StopwatchPage *self = g_object_new (STOPWATCH_TYPE_PAGE, NULL);

  self->snackbar = snackbar;
  self->client = stopwatch_client_get ();
  g_signal_connect (self->client, "changed", G_CALLBACK (on_changed), self);
  on_changed (self->client, self);
  return GTK_WIDGET (self);
}
