/* TimerCard: see timer-card.h. */
#include "timer-card.h"
#include "clock-dialogs.h"
#include "clock-draw.h"
#include "timers-client.h"

#include <glib/gi18n.h>
#include <math.h>
#include <neo.h>

#define PADDING         16      /* the card's padding */
#define BUTTON          48      /* the close and reset buttons, the label's row, "+ 1:00" and play/pause */
#define BIG_BUTTON      72      /* the last two on the lock screen, where a sleepy hand looks for Stop */
#define GAP             8       /* between them, and around the ring */
#define STROKE          6       /* circletimer_circle_size: the ring, and twice the dot's radius */
#define MAX_CIRCLE      240     /* max_timer_circle_size */
#define TIME_SIZE       40      /* timer_time_text, at most: it shrinks to fit (AutoSizingTextView) */
#define TIME_PADDING    24      /* ... and its padding either side */

#define HOUR (60 * 60 * 1000)

struct _TimerCard
{
  GtkWidget parent;
  guint id;
  gboolean ringing;

  TimerState state;             /* as last shown (mLastState); 0 before the first update */
  double elapsed;               /* how much of the length has gone, 0..1, for the ring */
  gboolean ring_hidden;         /* an expired timer's ring blinking off */
  char *label;                  /* the timer's, as shown */

  GtkWidget *label_button, *label_text, *close, *time, *reset, *add, *play, *play_icon;
  graphene_rect_t ring;         /* the ring's box (circle_container) */
  double fitted;                /* the width the time was last fitted to */
  guint refit;
};

G_DEFINE_FINAL_TYPE (TimerCard, timer_card, GTK_TYPE_WIDGET)

guint
timer_card_get_id (TimerCard *self)
{
  return self->id;
}

/* --- the time (TimerTextController) */

/* the time left rounded up to the next second, "1:02:03", "2:03" or "3"; in overtime counting on behind a minus
 * sign, rounded down */
static char *
time_text (gint64 remaining)
{
  gboolean negative = remaining < 0;
  int hours, minutes, seconds, rest;
  g_autofree char *time = NULL;

  if (negative)
    remaining = -remaining;
  hours = remaining / HOUR;
  minutes = remaining % HOUR / 60000;
  seconds = remaining % 60000 / 1000;
  rest = remaining % 1000;
  if (!negative && rest)
    {
      if (++seconds == 60)
        {
          seconds = 0;
          if (++minutes == 60)
            {
              minutes = 0;
              hours++;
            }
        }
    }
  if (hours)
    time = g_strdup_printf ("%d:%02d:%02d", hours, minutes, seconds);
  else if (minutes)
    time = g_strdup_printf ("%d:%02d", minutes, seconds);
  else
    time = g_strdup_printf ("%d", seconds);
  return negative && (hours || minutes || seconds) ? g_strconcat ("−", time, NULL) : g_steal_pointer (&time);
}

static void
fit_time (TimerCard *self)
{
  clock_label_fit (self->time, TIME_SIZE, self->ring.size.width - 2 * TIME_PADDING);
}

static gboolean
on_refit (gpointer data)
{
  TimerCard *self = data;

  self->refit = 0;
  fit_time (self);
  return G_SOURCE_REMOVE;
}

/* --- the buttons (TimerViewHolder) */

static void
on_labelled (const char *label, gpointer data)
{
  timers_client_set_label (timers_client_get (), ((TimerCard *) data)->id, label);
}

static void
on_label (NeoPressable *button, TimerCard *self)
{
  clock_label_dialog (GTK_WIDGET (self), self->label, on_labelled, g_object_ref (self), g_object_unref);
}

static void
on_close (NeoPressable *button, TimerCard *self)
{
  timers_client_delete (timers_client_get (), self->id);
}

/* resetOrDeleteTimer: the service deletes a timer another app asked to have gone once it rang */
static void
on_reset (NeoPressable *button, TimerCard *self)
{
  timers_client_reset (timers_client_get (), self->id);
}

static void
on_add (NeoPressable *button, TimerCard *self)
{
  timers_client_add_minute (timers_client_get (), self->id);
}

/* start a paused or reset one, pause a running one, stop one that rang */
static void
on_play (NeoPressable *button, TimerCard *self)
{
  TimersClient *client = timers_client_get ();

  switch (self->state)
    {
    case TIMER_PAUSED:
    case TIMER_RESET:
      timers_client_start (client, self->id);
      break;
    case TIMER_RUNNING:
      timers_client_pause (client, self->id);
      break;
    case TIMER_EXPIRED:
    case TIMER_MISSED:
      timers_client_reset (client, self->id);
      break;
    }
}

static void
describe (GtkWidget *widget, const char *description)
{
  gtk_accessible_update_property (GTK_ACCESSIBLE (widget), GTK_ACCESSIBLE_PROPERTY_LABEL, description, -1);
}

/* --- updating (TimerItem.update) */

static void
show_label (TimerCard *self, const char *label)
{
  gboolean empty = !label || !*label;

  if (!g_strcmp0 (label, self->label) && self->state)
    return;
  g_free (self->label);
  self->label = g_strdup (label);
  /* the hint "Label" until it has one; on the expired screen no hint, and no label at all without one */
  gtk_label_set_text (GTK_LABEL (self->label_text), empty ? _("Label") : label);
  if (empty)
    gtk_widget_add_css_class (self->label_text, "neo-hint");
  else
    gtk_widget_remove_css_class (self->label_text, "neo-hint");
  if (self->ringing)
    gtk_widget_set_visible (self->label_button, !empty);
}

/* the buttons for the state, changed only when it changes */
static void
show_state (TimerCard *self, TimerState state)
{
  const char *icon = "clock-pause-play-symbolic", *description = _("Start");

  if (state == self->state)
    return;
  self->state = state;
  gtk_widget_set_visible (self->reset, !self->ringing && state != TIMER_RESET && state != TIMER_EXPIRED
                                         && state != TIMER_MISSED);
  /* a reset timer keeps the room of "+ 1:00" (INVISIBLE) */
  gtk_widget_set_child_visible (self->add, state != TIMER_RESET);
  if (state == TIMER_RUNNING)
    {
      icon = "clock-play-pause-symbolic";
      description = _("Pause");
    }
  else if (state == TIMER_EXPIRED || state == TIMER_MISSED)
    {
      icon = "clock-stop-play-symbolic";
      description = _("Stop");
    }
  gtk_image_set_from_icon_name (GTK_IMAGE (self->play_icon), icon);
  describe (self->play, description);
  /* in the accent while it counts or rings */
  if (state == TIMER_RUNNING || state == TIMER_EXPIRED || state == TIMER_MISSED)
    gtk_widget_add_css_class (self->play, "neo-on");
  else
    gtk_widget_remove_css_class (self->play, "neo-on");
  /* the ring's colours go with the state */
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
timer_card_update (TimerCard *self, const Timer *timer, gint64 now)
{
  g_autofree char *text = time_text (timer_remaining (timer, now));
  const char *shown = gtk_label_get_text (GTK_LABEL (self->time));
  gint64 total = timer_total_length (timer);
  gboolean blink_off = now % 1000 < 500, hidden;
  double elapsed;

  if (!g_str_equal (text, shown))
    {
      gboolean longer = g_utf8_strlen (text, -1) != g_utf8_strlen (shown, -1);

      gtk_label_set_text (GTK_LABEL (self->time), text);
      if (longer)
        fit_time (self);
    }
  show_label (self, timer->label);
  show_state (self, timer->state);

  /* the ring: how much has gone, and an expired or missed one's ring off for the first half of each second;
   * drawn again only when that changed, which a paused timer's never does */
  hidden = (timer->state == TIMER_EXPIRED || timer->state == TIMER_MISSED) && blink_off;
  elapsed = total > 0 ? MIN (1, (double) timer_elapsed (timer, now) / total) : 0;
  if (hidden != self->ring_hidden || elapsed != self->elapsed)
    {
      self->ring_hidden = hidden;
      self->elapsed = elapsed;
      gtk_widget_queue_draw (GTK_WIDGET (self));
    }
}

/* --- layout */

typedef struct
{
  graphene_rect_t label, close, add, play, ring;
  double height;
} Layout;

/* The label's row with the close button at its end; under it the ring, as wide as the room beside the buttons, which
 * are "+ 1:00" over play/pause at the card's end, on its foot. */
static void
compute_layout (TimerCard *self, int width, Layout *layout)
{
  double x = PADDING, right = width - PADDING, top = PADDING;
  gboolean label = gtk_widget_get_visible (self->label_button), close = gtk_widget_get_visible (self->close);
  int button = self->ringing ? BIG_BUTTON : BUTTON, add, play, label_height, pill;
  double size, body;

  gtk_widget_measure (self->add, GTK_ORIENTATION_HORIZONTAL, -1, NULL, &add, NULL, NULL);
  gtk_widget_measure (self->play, GTK_ORIENTATION_HORIZONTAL, -1, NULL, &play, NULL, NULL);
  pill = MAX (add, play);
  if (label || close)
    {
      gtk_widget_measure (self->label_button, GTK_ORIENTATION_VERTICAL, -1, NULL, &label_height, NULL, NULL);
      label_height = MAX (label_height, BUTTON);
      /* the row's text and glyph are in the middle of its height, so it stands closer to the card's edge */
      top = GAP;
      layout->close = GRAPHENE_RECT_INIT (right + GAP - BUTTON, top, BUTTON, BUTTON);
      layout->label = GRAPHENE_RECT_INIT (GAP, top, (close ? right + GAP - BUTTON : right) - GAP, label_height);
      top += label_height + GAP / 2.0;
    }
  size = CLAMP (right - pill - PADDING - x, 0, MAX_CIRCLE);
  body = MAX (size, 2 * button + GAP);
  layout->ring = GRAPHENE_RECT_INIT (x, top + (body - size) / 2, size, size);
  layout->play = GRAPHENE_RECT_INIT (right - pill, top + body - button, pill, button);
  layout->add = GRAPHENE_RECT_INIT (right - pill, layout->play.origin.y - GAP - button, pill, button);
  layout->height = top + body + PADDING;
}

static void
place (GtkWidget *child, const graphene_rect_t *rect)
{
  GskTransform *transform = gsk_transform_translate (NULL, &rect->origin);

  gtk_widget_allocate (child, (int) round (rect->size.width), (int) round (rect->size.height), -1, transform);
}

double
timer_card_get_ring_height (TimerCard *self, int width)
{
  Layout layout;

  compute_layout (self, width, &layout);
  return layout.ring.size.height;
}

static GtkSizeRequestMode
timer_card_get_request_mode (GtkWidget *widget)
{
  return GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH;
}

static void
timer_card_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                    int *minimum_baseline, int *natural_baseline)
{
  Layout layout;

  if (orientation == GTK_ORIENTATION_HORIZONTAL)
    {
      *minimum = *natural = 0;
      return;
    }
  compute_layout (TIMER_CARD (widget), for_size < 0 ? 328 : for_size, &layout);
  *minimum = *natural = (int) ceil (layout.height);
}

static void
timer_card_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  TimerCard *self = TIMER_CARD (widget);
  Layout layout;
  int time_width, time_height;

  compute_layout (self, width, &layout);
  self->ring = layout.ring;
  if (gtk_widget_get_visible (self->label_button))
    place (self->label_button, &layout.label);
  if (gtk_widget_get_visible (self->close))
    place (self->close, &layout.close);
  place (self->add, &layout.add);
  place (self->play, &layout.play);

  /* the time in the middle of the ring (includeFontPadding off: the label's own line), the reset button at its
   * foot, an eighth of the ring's inner diameter up (CircleButtonsLayout) */
  if (layout.ring.size.width != self->fitted && !self->refit)
    self->refit = g_idle_add (on_refit, self);
  self->fitted = layout.ring.size.width;
  gtk_widget_measure (self->time, GTK_ORIENTATION_HORIZONTAL, -1, NULL, &time_width, NULL, NULL);
  gtk_widget_measure (self->time, GTK_ORIENTATION_VERTICAL, time_width, NULL, &time_height, NULL, NULL);
  place (self->time, &GRAPHENE_RECT_INIT (layout.ring.origin.x + (layout.ring.size.width - time_width) / 2,
                                          layout.ring.origin.y + (layout.ring.size.height - time_height) / 2,
                                          time_width, time_height));
  if (gtk_widget_get_visible (self->reset))
    place (self->reset, &GRAPHENE_RECT_INIT (layout.ring.origin.x + (layout.ring.size.width - BUTTON) / 2,
                                             layout.ring.origin.y + layout.ring.size.height - BUTTON
                                               - floor ((layout.ring.size.width - 2 * STROKE) / 8),
                                             BUTTON, BUTTON));
}

/* --- drawing */

/* TimerCircleView. A reset timer: the whole ring in primary. Running or paused: what is left in primary clockwise
 * from 12 o'clock, what has gone quiet the other way, the dot between them. Expired: the
 * whole ring quiet, the dot at the top. */
static void
snapshot_ring (TimerCard *self, GtkSnapshot *snapshot)
{
  int scale = neo_device_scale (GTK_WIDGET (self));
  /* Android's centre is in whole pixels (getWidth () / 2) */
  double half = floor (self->ring.size.width * scale / 2) / scale;
  double cx = self->ring.origin.x + half, cy = self->ring.origin.y + half;
  double radius = half - STROKE, gone;
  GdkRGBA left = neo_color (NEO_PRIMARY), rest = clock_ring_color ();

  if (radius <= 0 || self->ring_hidden || !self->state)
    return;
  gone = self->state == TIMER_RESET ? 0 : self->state == TIMER_EXPIRED ? 1 : self->elapsed;
  clock_snapshot_arcs (snapshot, scale, cx, cy, radius, STROKE,
                       (ClockArc[]) { { 270, (1 - gone) * 360, left }, { 270, -gone * 360, rest } }, 2);
  clock_snapshot_dot (snapshot, cx + radius * cos ((270 - gone * 360) * G_PI / 180),
                      cy + radius * sin ((270 - gone * 360) * G_PI / 180), STROKE / 2.0, &left);
}

static void
timer_card_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  TimerCard *self = TIMER_CARD (widget);

  snapshot_ring (self, snapshot);
  GTK_WIDGET_CLASS (timer_card_parent_class)->snapshot (widget, snapshot);
}

/* --- GObject */

static void
timer_card_dispose (GObject *object)
{
  TimerCard *self = TIMER_CARD (object);
  GtkWidget *child;

  g_clear_handle_id (&self->refit, g_source_remove);
  while ((child = gtk_widget_get_first_child (GTK_WIDGET (self))))
    gtk_widget_unparent (child);
  G_OBJECT_CLASS (timer_card_parent_class)->dispose (object);
}

static void
timer_card_finalize (GObject *object)
{
  g_free (TIMER_CARD (object)->label);
  G_OBJECT_CLASS (timer_card_parent_class)->finalize (object);
}

static void
timer_card_class_init (TimerCardClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = timer_card_dispose;
  G_OBJECT_CLASS (klass)->finalize = timer_card_finalize;
  widget_class->get_request_mode = timer_card_get_request_mode;
  widget_class->measure = timer_card_measure;
  widget_class->size_allocate = timer_card_size_allocate;
  widget_class->snapshot = timer_card_snapshot;
  gtk_widget_class_set_css_name (widget_class, "timer-card");
}

static void
timer_card_init (TimerCard *self)
{
  gtk_widget_add_css_class (GTK_WIDGET (self), "neo-card");

  /* the label, cut at the start when long; a tap edits it */
  self->label_text = gtk_label_new (NULL);
  gtk_widget_add_css_class (self->label_text, "neo-row-title");
  gtk_label_set_ellipsize (GTK_LABEL (self->label_text), PANGO_ELLIPSIZE_START);
  gtk_label_set_single_line_mode (GTK_LABEL (self->label_text), TRUE);
  gtk_label_set_xalign (GTK_LABEL (self->label_text), 0);
  gtk_widget_set_margin_start (self->label_text, PADDING - GAP);
  gtk_widget_set_margin_end (self->label_text, GAP);
  self->label_button = neo_pressable_new (self->label_text);
  neo_pressable_set_ripple (NEO_PRESSABLE (self->label_button), NEO_RIPPLE_BOUNDED, BUTTON / 2.0);
  g_signal_connect (self->label_button, "clicked", G_CALLBACK (on_label), self);
  gtk_widget_set_parent (self->label_button, GTK_WIDGET (self));

  self->close = neo_icon_button_new ("window-close-symbolic");
  describe (self->close, _("Delete"));
  g_signal_connect (self->close, "clicked", G_CALLBACK (on_close), self);
  gtk_widget_set_parent (self->close, GTK_WIDGET (self));

  self->time = gtk_label_new ("");
  gtk_widget_add_css_class (self->time, "timer-time");
  gtk_widget_set_parent (self->time, GTK_WIDGET (self));

  self->reset = neo_icon_button_new ("clock-reset-symbolic");
  describe (self->reset, _("Reset"));
  g_signal_connect (self->reset, "clicked", G_CALLBACK (on_reset), self);
  gtk_widget_set_parent (self->reset, GTK_WIDGET (self));

  self->add = neo_button_new (_("+ 1:00"), FALSE);
  describe (self->add, _("Add 1 Minute"));
  g_signal_connect (self->add, "clicked", G_CALLBACK (on_add), self);
  gtk_widget_set_parent (self->add, GTK_WIDGET (self));

  self->play = neo_button_new (NULL, FALSE);
  self->play_icon = gtk_image_new_from_icon_name ("clock-pause-play-symbolic");
  gtk_image_set_pixel_size (GTK_IMAGE (self->play_icon), 24);
  neo_pressable_set_child (NEO_PRESSABLE (self->play), self->play_icon);
  g_signal_connect (self->play, "clicked", G_CALLBACK (on_play), self);
  gtk_widget_set_parent (self->play, GTK_WIDGET (self));
}

GtkWidget *
timer_card_new (guint id, gboolean ringing)
{
  TimerCard *self = g_object_new (TIMER_TYPE_CARD, NULL);

  self->id = id;
  self->ringing = ringing;
  if (ringing)
    {
      /* ExpiredTimersActivity.addTimer: no close, no reset, no hint */
      gtk_widget_set_visible (self->close, FALSE);
      gtk_widget_set_visible (self->reset, FALSE);
      gtk_widget_set_visible (self->label_button, FALSE);
    }
  return GTK_WIDGET (self);
}
