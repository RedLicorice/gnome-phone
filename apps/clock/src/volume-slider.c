/* VolumeSlider: see volume-slider.h. */
#include "volume-slider.h"
#include "clock-draw.h"

#include <math.h>
#include <neo.h>

#define TRACK       6           /* the track's height */
#define KNOB        24          /* the knob's diameter */

struct _VolumeSlider
{
  GtkWidget parent;
  int max, value;
  gboolean cancelled;           /* the touch went to the list */
};

G_DEFINE_FINAL_TYPE (VolumeSlider, volume_slider, GTK_TYPE_WIDGET)

enum { CHANGED, RELEASED, N_SIGNALS };
static guint signals[N_SIGNALS];

/* where the knob stands at step @value: inside the track's ends */
static double
step_x (VolumeSlider *self, double value)
{
  double start = KNOB / 2.0, end = gtk_widget_get_width (GTK_WIDGET (self)) - KNOB / 2.0;

  return start + (self->max ? value / self->max : 0) * (end - start);
}

static void
append_bar (GtkSnapshot *snapshot, const graphene_rect_t *bar, const GdkRGBA *color)
{
  GskRoundedRect shape;

  gsk_rounded_rect_init_from_rect (&shape, bar, bar->size.height / 2);
  gtk_snapshot_push_rounded_clip (snapshot, &shape);
  gtk_snapshot_append_color (snapshot, color, bar);
  gtk_snapshot_pop (snapshot);
}

static void
volume_slider_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  VolumeSlider *self = CLOCK_VOLUME_SLIDER (widget);
  double width = gtk_widget_get_width (widget), cy = gtk_widget_get_height (widget) / 2.0;
  double x = step_x (self, self->value);
  GdkRGBA rest = clock_ring_color (), on = neo_color (NEO_PRIMARY);

  append_bar (snapshot, &GRAPHENE_RECT_INIT (0, cy - TRACK / 2.0, width, TRACK), &rest);
  append_bar (snapshot, &GRAPHENE_RECT_INIT (0, cy - TRACK / 2.0, x, TRACK), &on);
  clock_snapshot_dot (snapshot, x, cy, KNOB / 2.0, &on);
}

static void
volume_slider_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *min, int *nat,
                       int *min_baseline, int *nat_baseline)
{
  /* a finger's height; as wide as it is given */
  *min = orientation == GTK_ORIENTATION_VERTICAL ? 48 : 2 * KNOB;
  *nat = *min;
}

/* --- touch: the nearest step to the finger, as it moves */

static void
move_to (VolumeSlider *self, double x)
{
  double start = step_x (self, 0), end = step_x (self, self->max);
  int value = end > start ? (int) round (CLAMP ((x - start) / (end - start), 0, 1) * self->max) : 0;

  if (value == self->value)
    return;
  self->value = value;
  gtk_widget_queue_draw (GTK_WIDGET (self));
  g_signal_emit (self, signals[CHANGED], 0, value);
}

/* In a scrolling list the Slider waits to see which way a finger goes (isInScrollingContainer): sideways past the
 * touch slop it is the slider's, and a tap moves it too; a vertical move is left to the list. */
#define TOUCH_SLOP 8

static gboolean
claimed (GtkGestureDrag *drag)
{
  GtkGesture *gesture = GTK_GESTURE (drag);

  return gtk_gesture_get_sequence_state (gesture, gtk_gesture_single_get_current_sequence (GTK_GESTURE_SINGLE (drag)))
         == GTK_EVENT_SEQUENCE_CLAIMED;
}

static void
on_drag_update (GtkGestureDrag *drag, double dx, double dy, VolumeSlider *self)
{
  double x, y;

  if (!claimed (drag))
    {
      if (fabs (dx) < TOUCH_SLOP || fabs (dx) < fabs (dy))
        return;
      gtk_gesture_set_state (GTK_GESTURE (drag), GTK_EVENT_SEQUENCE_CLAIMED);
    }
  gtk_gesture_drag_get_start_point (drag, &x, &y);
  move_to (self, x + dx);
}

/* The list took the touch (it scrolled): GTK still ends the drag, with whatever it had moved by then, which could
 * be less than the slop. That is no tap, and must neither move the slider nor play the preview. */
static void
on_cancel (GtkGesture *gesture, GdkEventSequence *sequence, VolumeSlider *self)
{
  self->cancelled = TRUE;
}

static void
on_drag_begin (GtkGestureDrag *drag, double x, double y, VolumeSlider *self)
{
  self->cancelled = FALSE;
}

static void
on_drag_end (GtkGestureDrag *drag, double dx, double dy, VolumeSlider *self)
{
  double x, y;

  if (self->cancelled || gtk_gesture_get_sequence_state (GTK_GESTURE (drag),
                                                         gtk_gesture_single_get_current_sequence (
                                                           GTK_GESTURE_SINGLE (drag)))
                         == GTK_EVENT_SEQUENCE_DENIED)
    return;
  if (!claimed (drag))
    {
      /* a tap: there */
      if (fabs (dx) >= TOUCH_SLOP || fabs (dy) >= TOUCH_SLOP)
        return;
      gtk_gesture_drag_get_start_point (drag, &x, &y);
      move_to (self, x);
    }
  /* onStopTrackingTouch: the preview */
  g_signal_emit (self, signals[RELEASED], 0);
}

static void
volume_slider_class_init (VolumeSliderClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  widget_class->snapshot = volume_slider_snapshot;
  widget_class->measure = volume_slider_measure;
  gtk_widget_class_set_css_name (widget_class, "volume-slider");
  gtk_widget_class_set_accessible_role (widget_class, GTK_ACCESSIBLE_ROLE_SLIDER);
  signals[CHANGED] = g_signal_new ("changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                   G_TYPE_NONE, 1, G_TYPE_INT);
  signals[RELEASED] = g_signal_new ("released", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                    G_TYPE_NONE, 0);
}

static void
volume_slider_init (VolumeSlider *self)
{
  GtkGesture *drag = gtk_gesture_drag_new ();

  g_signal_connect (drag, "drag-begin", G_CALLBACK (on_drag_begin), self);
  g_signal_connect (drag, "drag-update", G_CALLBACK (on_drag_update), self);
  g_signal_connect (drag, "cancel", G_CALLBACK (on_cancel), self);
  g_signal_connect (drag, "drag-end", G_CALLBACK (on_drag_end), self);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (drag));
}

GtkWidget *
volume_slider_new (int max)
{
  VolumeSlider *self = g_object_new (CLOCK_TYPE_VOLUME_SLIDER, NULL);

  self->max = max;
  return GTK_WIDGET (self);
}

int
volume_slider_get_value (VolumeSlider *self)
{
  return self->value;
}

void
volume_slider_set_value (VolumeSlider *self, int value)
{
  self->value = CLAMP (value, 0, self->max);
  gtk_accessible_update_property (GTK_ACCESSIBLE (self), GTK_ACCESSIBLE_PROPERTY_VALUE_MAX, (double) self->max,
                                  GTK_ACCESSIBLE_PROPERTY_VALUE_NOW, (double) self->value, -1);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}
