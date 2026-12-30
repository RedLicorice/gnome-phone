/* Shared pieces of the Files screens (fm-ui.h). */
#include "fm-ui.h"

#include <math.h>
#include <neo.h>
#include <spongy-gtk.h>

GtkWidget *
fm_label (const char *text, const char *css_class, gboolean wrap)
{
  GtkWidget *label = gtk_label_new (text);

  gtk_widget_add_css_class (label, css_class);
  gtk_label_set_xalign (GTK_LABEL (label), 0);
  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
  if (wrap)
    {
      gtk_label_set_wrap (GTK_LABEL (label), TRUE);
      gtk_label_set_wrap_mode (GTK_LABEL (label), PANGO_WRAP_WORD_CHAR);
      gtk_label_set_lines (GTK_LABEL (label), 4);
    }
  return label;
}

GtkWidget *
fm_icon_button (const char *icon_name, const char *name)
{
  GtkWidget *button = neo_icon_button_new (icon_name);

  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
  return button;
}

/* ---- for the dialogs -------------------------------------------------------------------------------------------- */

static void
on_switch_row (NeoPressable *row, GtkSwitch *control)
{
  gtk_switch_set_active (control, !gtk_switch_get_active (control));
}

GtkWidget *
fm_switch_row (const char *label, gboolean active, GtkWidget **control)
{
  GtkWidget *line = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 14);
  GtkWidget *text = fm_label (label, "neo-row-title", TRUE);
  GtkWidget *row = neo_pressable_new (line);

  *control = gtk_switch_new ();
  gtk_switch_set_active (GTK_SWITCH (*control), active);
  gtk_widget_set_valign (*control, GTK_ALIGN_CENTER);
  g_object_set_data (G_OBJECT (*control), "neo-tappable", GINT_TO_POINTER (1));
  gtk_accessible_update_property (GTK_ACCESSIBLE (*control), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
  gtk_widget_set_hexpand (text, TRUE);
  gtk_box_append (GTK_BOX (line), text);
  gtk_box_append (GTK_BOX (line), *control);
  gtk_widget_add_css_class (row, "fm-switch-row");
  neo_pressable_set_ripple (NEO_PRESSABLE (row), NEO_RIPPLE_NONE, 0);
  g_signal_connect (row, "clicked", G_CALLBACK (on_switch_row), *control);
  gtk_accessible_update_property (GTK_ACCESSIBLE (row), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
  return row;
}

GtkWidget *
fm_choice_new (const char *const *labels, int n_labels, int columns, int chosen)
{
  GtkWidget *grid = gtk_grid_new ();
  GtkToggleButton *first = NULL;

  gtk_grid_set_column_homogeneous (GTK_GRID (grid), TRUE);
  gtk_grid_set_column_spacing (GTK_GRID (grid), 8);
  gtk_grid_set_row_spacing (GTK_GRID (grid), 8);
  for (int i = 0; i < n_labels; i++)
    {
      GtkWidget *chip = gtk_toggle_button_new_with_label (labels[i]);

      gtk_label_set_ellipsize (GTK_LABEL (gtk_button_get_child (GTK_BUTTON (chip))), PANGO_ELLIPSIZE_END);
      gtk_widget_add_css_class (chip, "neo-chip");
      gtk_widget_add_css_class (chip, "fm-choice");
      if (first)
        gtk_toggle_button_set_group (GTK_TOGGLE_BUTTON (chip), first);
      else
        first = GTK_TOGGLE_BUTTON (chip);
      gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (chip), i == chosen);
      gtk_grid_attach (GTK_GRID (grid), chip, i % columns, i / columns, 1, 1);
    }
  return grid;
}

int
fm_choice_get (GtkWidget *choice)
{
  int i = 0;

  for (GtkWidget *chip = gtk_widget_get_first_child (choice); chip; chip = gtk_widget_get_next_sibling (chip), i++)
    if (gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (chip)))
      return i;
  return -1;
}

/* ---- a long press ----------------------------------------------------------------------------------------------- */

static void
claim_press (GtkGesture *gesture, double x, double y, gpointer data)
{
  gtk_gesture_set_state (gesture, GTK_EVENT_SEQUENCE_CLAIMED);
}

void
fm_on_long_press (GtkWidget *widget, GCallback pressed, gpointer data)
{
  GtkGesture *press = gtk_gesture_long_press_new ();

  /* before the list's own click, which it takes the press from */
  gtk_event_controller_set_propagation_phase (GTK_EVENT_CONTROLLER (press), GTK_PHASE_CAPTURE);
  g_signal_connect (press, "pressed", G_CALLBACK (claim_press), NULL);
  g_signal_connect (press, "pressed", pressed, data);
  gtk_widget_add_controller (widget, GTK_EVENT_CONTROLLER (press));
}

/* ---- the thin progress line ------------------------------------------------------------------------------------ */

#define FM_TYPE_PROGRESS (fm_progress_get_type ())
G_DECLARE_FINAL_TYPE (FmProgress, fm_progress, FM, PROGRESS, GtkWidget)

struct _FmProgress {
  GtkWidget parent;
  double height, fraction;
  guint tick;
  gint64 start;
};

G_DEFINE_FINAL_TYPE (FmProgress, fm_progress, GTK_TYPE_WIDGET)

static void
fm_progress_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                     int *minimum_baseline, int *natural_baseline)
{
  FmProgress *self = FM_PROGRESS (widget);

  *minimum = *natural = orientation == GTK_ORIENTATION_VERTICAL ? (int) ceil (self->height) : 0;
}

static void
segment (GtkSnapshot *snapshot, double width, double height, double from, double to, const GdkRGBA *color)
{
  from = CLAMP (from, 0, 1);
  to = CLAMP (to, 0, 1);
  if (to > from)
    gtk_snapshot_append_color (snapshot, color,
                               &GRAPHENE_RECT_INIT ((float) (from * width), 0, (float) ((to - from) * width),
                                                    (float) height));
}

static void
fm_progress_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  FmProgress *self = FM_PROGRESS (widget);
  double width = gtk_widget_get_width (widget);
  GskRoundedRect shape;
  GdkRGBA accent = neo_color (NEO_PRIMARY);
  GdkRGBA track = accent;

  track.alpha = 0.25f;
  gsk_rounded_rect_init_from_rect (&shape, &GRAPHENE_RECT_INIT (0, 0, (float) width, (float) self->height),
                                   (float) self->height / 2);
  gtk_snapshot_push_rounded_clip (snapshot, &shape);
  if (self->fraction >= 0)
    {
      segment (snapshot, width, self->height, 0, 1, &track);
      segment (snapshot, width, self->height, 0, self->fraction, &accent);
    }
  else
  /* Material's indeterminate line: two segments chase across in 2 s, the first long, the second short */
  {
    double t = fmod ((g_get_monotonic_time () - self->start) / 2000000.0, 1.0);
    double head1 = spongy_curve (SPONGY_FAST_OUT_SLOW_IN, CLAMP (t / 0.75, 0, 1)) * 1.4;
    double tail1 = spongy_curve (SPONGY_FAST_OUT_SLOW_IN, CLAMP ((t - 0.25) / 0.75, 0, 1)) * 1.4 - 0.1;
    double head2 = spongy_curve (SPONGY_FAST_OUT_SLOW_IN, CLAMP ((t - 0.5) / 0.5, 0, 1)) * 1.2;
    double tail2 = spongy_curve (SPONGY_FAST_OUT_SLOW_IN, CLAMP ((t - 0.6) / 0.4, 0, 1)) * 1.2 - 0.05;

    segment (snapshot, width, self->height, tail1, head1, &accent);
    segment (snapshot, width, self->height, tail2, head2, &accent);
  }
  gtk_snapshot_pop (snapshot);
}

static gboolean
on_progress_tick (GtkWidget *widget, GdkFrameClock *clock, gpointer data)
{
  gtk_widget_queue_draw (widget);
  return G_SOURCE_CONTINUE;
}

static void
fm_progress_class_init (FmProgressClass *klass)
{
  GTK_WIDGET_CLASS (klass)->measure = fm_progress_measure;
  GTK_WIDGET_CLASS (klass)->snapshot = fm_progress_snapshot;
  gtk_widget_class_set_css_name (GTK_WIDGET_CLASS (klass), "fm-progress");
}

static void
fm_progress_init (FmProgress *self)
{
  gtk_widget_set_can_target (GTK_WIDGET (self), FALSE);
}

GtkWidget *
fm_progress_new (double height)
{
  FmProgress *self = g_object_new (FM_TYPE_PROGRESS, NULL);

  self->height = height;
  fm_progress_set_fraction (GTK_WIDGET (self), 0);
  return GTK_WIDGET (self);
}

void
fm_progress_set_fraction (GtkWidget *progress, double fraction)
{
  FmProgress *self = FM_PROGRESS (progress);

  self->fraction = fraction < 0 ? -1 : CLAMP (fraction, 0, 1);
  if (fraction < 0 && !self->tick)
    {
      self->start = g_get_monotonic_time ();
      self->tick = gtk_widget_add_tick_callback (progress, on_progress_tick, NULL, NULL);
    }
  else if (fraction >= 0 && self->tick)
    {
      gtk_widget_remove_tick_callback (progress, self->tick);
      self->tick = 0;
    }
  gtk_widget_queue_draw (progress);
}
