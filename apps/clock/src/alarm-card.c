/* AlarmCard: see alarm-card.h. A card of rows (neo-parts.h): the first has the time, the days and the switch, the ones
 * after it show while the card is open. */
#include "alarm-card.h"
#include "alarm-model.h"
#include "clock-dialogs.h"
#include "clock-draw.h"
#include "clock-format.h"

#include <glib/gi18n.h>
#include <neo.h>

#define DAY_CIRCLE      38
#define DISABLED_ALPHA  0.69      /* AlarmItemViewHolder.CLOCK_DISABLED_ALPHA */
#define CHANGE_MS       150       /* the list's change duration */

/* --- a day button: a round toggle with the day's letter */

#define ALARM_TYPE_DAY (alarm_day_get_type ())
G_DECLARE_FINAL_TYPE (AlarmDay, alarm_day, ALARM, DAY, GtkWidget)

struct _AlarmDay
{
  GtkWidget parent;
  char letter[8];
  gboolean checked;
};

G_DEFINE_FINAL_TYPE (AlarmDay, alarm_day, GTK_TYPE_WIDGET)

static void
alarm_day_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  AlarmDay *self = ALARM_DAY (widget);
  g_autoptr(PangoLayout) letter = gtk_widget_create_pango_layout (widget, self->letter);
  double w = gtk_widget_get_width (widget), h = gtk_widget_get_height (widget), size = MIN (DAY_CIRCLE, w - 2);
  GskRoundedRect circle;
  PangoRectangle text;
  GdkRGBA ink;

  gsk_rounded_rect_init_from_rect (&circle, &GRAPHENE_RECT_INIT ((w - size) / 2, (h - size) / 2, size, size), size / 2);
  if (self->checked)
    ink = neo_toggle_append (snapshot, &circle, TRUE);
  else
    {
      /* the quiet disc of a toggle is a card's: on a card it needs a shade of its own */
      GdkRGBA quiet = neo_color_alpha (NEO_ON_SURFACE, 0.08f);

      clock_snapshot_dot (snapshot, w / 2, h / 2, size / 2, &quiet);
      ink = neo_color (NEO_ON_SURFACE);
    }
  neo_layout_set_font (letter, 16, 600);
  pango_layout_get_pixel_extents (letter, NULL, &text);
  gtk_snapshot_save (snapshot);
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT ((w - text.width) / 2, (h - text.height) / 2));
  gtk_snapshot_append_layout (snapshot, letter, &ink);
  gtk_snapshot_restore (snapshot);
}

static void
alarm_day_set (AlarmDay *self, const char *letter, gboolean checked)
{
  if (letter != self->letter)
    g_strlcpy (self->letter, letter, sizeof self->letter);
  self->checked = checked;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
alarm_day_class_init (AlarmDayClass *klass)
{
  GTK_WIDGET_CLASS (klass)->snapshot = alarm_day_snapshot;
  g_signal_new ("toggled", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void
on_day_released (GtkGestureClick *click, int n_press, double x, double y, AlarmDay *self)
{
  g_signal_emit_by_name (self, "toggled");
}

static void
alarm_day_init (AlarmDay *self)
{
  GtkGesture *click = gtk_gesture_click_new ();

  gtk_widget_set_size_request (GTK_WIDGET (self), 36, 48);
  gtk_widget_set_hexpand (GTK_WIDGET (self), TRUE);
  g_signal_connect (click, "released", G_CALLBACK (on_day_released), self);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (click));
}

/* --- the card */

struct _AlarmCard
{
  GtkWidget parent;
  ClockAlarm *alarm;
  GSettings *settings;

  gboolean expanded;            /* the state it is in, or going to */
  NeoAnim *change;              /* its height going from one state's to the other's, in steps of 0 .. 1 */
  double from, to, shown;       /* those heights; how much of the rows shows */
  double presence;              /* the list's add/remove: 0 no space .. 1 */
  NeoAnim *appear;
  gboolean leaving;
  GCallback gone;
  gpointer gone_data;

  GtkWidget *rows, *head;
  GtkWidget *label, *time, *time_text, *caret, *toggle, *dismiss;
  GtkWidget *days_row, *days[7], *label_row, *ringtone, *vibrate, *vibrate_switch, *delete;    /* while it is open */
  gboolean syncing;             /* the widgets are being set from the alarm: their handlers stay quiet */
};

G_DEFINE_FINAL_TYPE (AlarmCard, alarm_card, GTK_TYPE_WIDGET)

enum { TOGGLE_EXPANDED, MESSAGE, DELETED, PICK_RINGTONE, N_SIGNALS };
static guint signals[N_SIGNALS];

static gboolean
has_label (AlarmCard *self)
{
  return self->alarm->label && *self->alarm->label;
}

/* Alarm.canPreemptivelyDismiss: an instance that is coming soon or snoozed can be dismissed from the list */
static gboolean
can_dismiss (AlarmCard *self)
{
  int state = self->alarm->instance ? self->alarm->instance_state : -1;

  return state == ALARM_STATE_SNOOZE || state == ALARM_STATE_HIGH_NOTIFICATION ||
         state == ALARM_STATE_LOW_NOTIFICATION || state == ALARM_STATE_HIDE_NOTIFICATION;
}

static double
clamp01 (double v)
{
  return v < 0 ? 0 : v > 1 ? 1 : v;
}

/* --- opening and closing */

static void
show_rows (AlarmCard *self, gboolean shown, double opacity)
{
  GtkWidget *rows[] = { self->days_row, self->label_row, self->ringtone, self->vibrate, self->delete };

  for (guint i = 0; i < G_N_ELEMENTS (rows); i++)
    {
      /* Vibrate only on a phone that can (ExpandedAlarmViewHolder.bindVibrator) */
      gtk_widget_set_visible (rows[i], shown && (rows[i] != self->vibrate || clock_has_vibrator ()));
      gtk_widget_set_opacity (rows[i], opacity);
    }
}

static int
rows_height (AlarmCard *self)
{
  int height;

  gtk_widget_measure (self->rows, GTK_ORIENTATION_VERTICAL, gtk_widget_get_width (GTK_WIDGET (self)), &height, NULL,
                      NULL, NULL);
  return height;
}

static void
on_change (NeoAnim *anim, double value, gpointer data)
{
  AlarmCard *self = data;
  gboolean moving = neo_anim_is_running (anim);

  self->shown = value;
  show_rows (self, self->expanded || moving, self->expanded ? value : 1 - value);
  /* only while it moves: a card's shadow falls outside it */
  gtk_widget_set_overflow (GTK_WIDGET (self), moving ? GTK_OVERFLOW_HIDDEN : GTK_OVERFLOW_VISIBLE);
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

void
alarm_card_set_expanded (AlarmCard *self, gboolean expanded, gboolean animate)
{
  if (self->expanded == expanded)
    return;
  self->expanded = expanded;
  gtk_image_set_from_icon_name (GTK_IMAGE (self->caret), expanded ? "pan-up-symbolic" : "pan-down-symbolic");
  if (!animate)
    {
      neo_anim_stop (self->change);
      on_change (self->change, 1, self);
      return;
    }
  show_rows (self, !expanded, 1);
  self->from = rows_height (self);
  show_rows (self, expanded, 1);
  self->to = rows_height (self);
  neo_anim_start (self->change, 0, 1, CHANGE_MS, 0, SPONGY_FAST_OUT_SLOW_IN);
}

gboolean
alarm_card_get_expanded (AlarmCard *self)
{
  return self->expanded;
}

/* --- the list's item animations */

static void
on_appear (NeoAnim *anim, double value, gpointer data)
{
  AlarmCard *self = data;
  gboolean appearing = !self->leaving;
  /* `value` is the time: 0..150 ms the space, 150..270 ms the fade (appearing); 0..120 the fade, 120..270 the
   * space (leaving) */
  double space = appearing ? spongy_curve (SPONGY_FAST_OUT_SLOW_IN, clamp01 (value / 150))
                           : 1 - spongy_curve (SPONGY_FAST_OUT_SLOW_IN, clamp01 ((value - 120) / 150));
  double alpha = appearing ? clamp01 ((value - 150) / 120) : 1 - clamp01 (value / 120);

  self->presence = space;
  gtk_widget_set_opacity (GTK_WIDGET (self), alpha);
  gtk_widget_queue_resize (GTK_WIDGET (self));
  if (!neo_anim_is_running (anim) && !appearing && self->gone)
    {
      GCallback gone = self->gone;

      self->gone = NULL;
      ((void (*) (AlarmCard *, gpointer)) gone) (self, self->gone_data);
    }
}

void
alarm_card_appear (AlarmCard *self)
{
  self->leaving = FALSE;
  neo_anim_start (self->appear, 0, 270, 270, 0, SPONGY_LINEAR);
}

void
alarm_card_disappear (AlarmCard *self, GCallback gone, gpointer data)
{
  self->gone = gone;
  self->gone_data = data;
  self->leaving = TRUE;
  gtk_widget_set_sensitive (GTK_WIDGET (self), FALSE);
  neo_anim_start (self->appear, 0, 270, 270, 0, SPONGY_LINEAR);
}

/* --- layout: the card of rows at its own height, of which as much shows as the animations say */

static void
alarm_card_measure (GtkWidget *widget, GtkOrientation orientation, int for_size,
                    int *minimum, int *natural, int *minimum_baseline, int *natural_baseline)
{
  AlarmCard *self = ALARM_CARD (widget);
  double height;

  gtk_widget_measure (self->rows, orientation, for_size, minimum, natural, NULL, NULL);
  if (orientation == GTK_ORIENTATION_HORIZONTAL)
    return;
  height = neo_anim_is_running (self->change) ? self->from + (self->to - self->from) * self->shown : *natural;
  *minimum = *natural = (int) (height * self->presence + 0.5);
}

static void
alarm_card_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  AlarmCard *self = ALARM_CARD (widget);
  int minimum;

  gtk_widget_measure (self->rows, GTK_ORIENTATION_VERTICAL, width, &minimum, NULL, NULL, NULL);
  gtk_widget_allocate (self->rows, width, MAX (minimum, height), -1, NULL);
}

static GtkSizeRequestMode
alarm_card_get_request_mode (GtkWidget *widget)
{
  return GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH;
}

/* --- showing the alarm */

static void
show_alarm (AlarmCard *self)
{
  ClockAlarm *alarm = self->alarm;
  gboolean use_24h = neo_clock_uses_24h (), moving = neo_anim_is_running (self->change);
  g_autofree char *time = clock_time_markup (alarm->hour, alarm->minute, use_24h, 0.45);
  g_autofree char *repeat = NULL, *sound = NULL;
  GDateWeekday first = clock_week_start (self->settings);
  double state = alarm->enabled ? 1 : DISABLED_ALPHA;

  self->syncing = TRUE;
  gtk_label_set_text (GTK_LABEL (self->label), has_label (self) ? alarm->label : "");
  gtk_widget_set_visible (self->label, has_label (self));
  neo_row_set_sub (self->label_row, has_label (self) ? alarm->label : _("Add label"));
  gtk_label_set_markup (GTK_LABEL (self->time_text), time);

  if (alarm->days)
    repeat = alarm_days_text (alarm->days, first);
  else
    {
      /* Alarm.isTomorrow: a one-time alarm whose time of day has passed rings tomorrow */
      g_autoptr(GDateTime) now = g_date_time_new_now_local ();
      int now_minutes = g_date_time_get_hour (now) * 60 + g_date_time_get_minute (now);

      repeat = g_strdup (alarm->hour * 60 + alarm->minute <= now_minutes &&
                         alarm->instance_state != ALARM_STATE_SNOOZE ? _("Tomorrow") : _("Today"));
    }
  neo_row_set_sub (self->head, repeat);
  gtk_switch_set_active (GTK_SWITCH (self->toggle), alarm->enabled);
  gtk_widget_set_opacity (gtk_widget_get_parent (self->time), state);

  gtk_widget_set_visible (self->dismiss, can_dismiss (self));
  if (can_dismiss (self))
    {
      g_autofree char *text = NULL;

      if (alarm->instance_state == ALARM_STATE_SNOOZE)
        {
          g_autoptr(GDateTime) until = g_date_time_new_from_unix_local (alarm->instance_time);
          g_autofree char *when = clock_time_text (g_date_time_get_hour (until), g_date_time_get_minute (until),
                                                   use_24h);

          text = g_strdup_printf (_("Snoozing until %s"), when);
        }
      neo_row_set_sub (self->dismiss, text);
    }

  /* the days in the week's order: button i is the week's i-th day (day: Monday 0 .. Sunday 6) */
  for (int i = 0; i < 7; i++)
    {
      int day = (first - G_DATE_MONDAY + i) % 7;
      g_autofree char *letter = clock_weekday_letter (day);

      g_object_set_data (G_OBJECT (self->days[i]), "day", GINT_TO_POINTER (day));
      alarm_day_set (ALARM_DAY (self->days[i]), letter, (alarm->days >> day) & 1);
    }

  sound = clock_ringtone_title (alarm->ringtone, self->settings);
  neo_row_set_sub (self->ringtone, sound);
  gtk_image_set_from_icon_name (GTK_IMAGE (neo_row_get_badge (self->ringtone)),
                                alarm->ringtone && !*alarm->ringtone ? "clock-ringtone-silent-symbolic"
                                                                     : "clock-ringtone-symbolic");
  gtk_switch_set_active (GTK_SWITCH (self->vibrate_switch), alarm->vibrate);
  if (!moving)
    show_rows (self, self->expanded, 1);
  self->syncing = FALSE;
}

/* --- what the user does */

static void
update (AlarmCard *self, GVariant *changes)
{
  alarms_client_update (alarms_client_get (), self->alarm->id, changes);
}

/* the "Alarm set for ..." snackbar, for the alarm as it now is (AlarmUtils.popAlarmSetSnackbar) */
static void
tell_alarm_set (AlarmCard *self, int hour, int minute, guint days)
{
  g_autoptr(Alarm) alarm = alarm_new ();
  g_autoptr(GDateTime) now = g_date_time_new_now_local ();
  g_autoptr(GDateTime) next = NULL;
  g_autofree char *text = NULL;

  alarm->hour = hour;
  alarm->minute = minute;
  alarm->days = days;
  next = alarm_next_time (alarm, now);
  text = clock_alarm_set_text (g_date_time_difference (next, now) / G_TIME_SPAN_SECOND);
  g_signal_emit (self, signals[MESSAGE], 0, text);
}

static void
on_switch (GtkSwitch *toggle, GParamSpec *pspec, AlarmCard *self)
{
  gboolean on = gtk_switch_get_active (toggle);

  if (self->syncing || on == self->alarm->enabled)
    return;
  update (self, g_variant_new_parsed ("{'enabled': <%b>}", on));
  if (on)
    tell_alarm_set (self, self->alarm->hour, self->alarm->minute, self->alarm->days);
}

static void
on_time_chosen (int hour, int minute, gpointer data)
{
  AlarmCard *self = data;

  /* AlarmTimeClickHandler.onTimeSet: the new time, and the alarm switched on */
  update (self, g_variant_new_parsed ("{'hour': <%i>, 'minute': <%i>, 'enabled': <true>}", hour, minute));
  tell_alarm_set (self, hour, minute, self->alarm->days);
}

static void
on_time (NeoPressable *time, AlarmCard *self)
{
  /* a tap on the time of a closed card opens it as well as the picker */
  if (!self->expanded)
    g_signal_emit (self, signals[TOGGLE_EXPANDED], 0);
  neo_time_picker_dialog (GTK_WIDGET (self), self->alarm->hour, self->alarm->minute, on_time_chosen,
                          g_object_ref (self), g_object_unref);
}

static void
on_day (AlarmDay *day, AlarmCard *self)
{
  int index = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (day), "day"));
  guint days = self->alarm->days ^ (1u << index);
  g_autoptr(Alarm) before = alarm_new (), after = alarm_new ();
  g_autoptr(GDateTime) now = g_date_time_new_now_local ();
  g_autoptr(GDateTime) was = NULL, will = NULL;

  alarm_day_set (day, day->letter, !day->checked);
  update (self, g_variant_new_parsed ("{'days': <%u>}", days));
  /* the snackbar only when the next ring moved (AlarmTimeClickHandler.setDayOfWeekEnabled) */
  before->hour = after->hour = self->alarm->hour;
  before->minute = after->minute = self->alarm->minute;
  before->days = self->alarm->days;
  after->days = days;
  was = alarm_next_time (before, now);
  will = alarm_next_time (after, now);
  if (self->alarm->enabled && !g_date_time_equal (was, will))
    tell_alarm_set (self, self->alarm->hour, self->alarm->minute, days);
}

static void
on_labelled (const char *label, gpointer data)
{
  update (data, g_variant_new_parsed ("{'label': <%s>}", label));
}

static void
on_label (GtkWidget *row, gpointer data)
{
  AlarmCard *self = data;

  clock_label_dialog (row, self->alarm->label, on_labelled, g_object_ref (self), g_object_unref);
}

static void
on_ringtone (GtkWidget *row, gpointer self)
{
  g_signal_emit (self, signals[PICK_RINGTONE], 0);
}

/* a short buzz as a preview of the vibration (AlarmTimeClickHandler.setAlarmVibrationEnabled: 300 ms) */
static void
buzz (void)
{
  g_autoptr(GDBusConnection) bus = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, NULL);
  GVariantBuilder pattern;

  if (!bus)
    return;
  g_variant_builder_init (&pattern, G_VARIANT_TYPE ("a(du)"));
  g_variant_builder_add (&pattern, "(du)", 1.0, 300);
  g_dbus_connection_call (bus, "org.sigxcpu.Feedback", "/org/sigxcpu/Feedback", "org.sigxcpu.Feedback.Haptic",
                          "Vibrate", g_variant_new ("(sa(du))", "de.yesman.Clock", &pattern), NULL,
                          G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
}

static void
on_vibrate (GtkSwitch *toggle, GParamSpec *pspec, AlarmCard *self)
{
  gboolean on = gtk_switch_get_active (toggle);

  if (self->syncing || on == self->alarm->vibrate)
    return;
  update (self, g_variant_new_parsed ("{'vibrate': <%b>}", on));
  if (on)
    buzz ();
}

static void
on_vibrate_row (GtkWidget *row, gpointer data)
{
  gtk_switch_set_active (data, !gtk_switch_get_active (data));
}

static void
on_dismiss (GtkWidget *row, gpointer data)
{
  AlarmCard *self = data;
  g_autofree char *time = clock_time_text (self->alarm->hour, self->alarm->minute, neo_clock_uses_24h ());
  g_autofree char *text = g_strdup_printf (_("%s alarm dismissed"), time);

  alarms_client_dismiss (alarms_client_get (), self->alarm->instance);
  g_signal_emit (self, signals[MESSAGE], 0, text);
}

static void
on_delete (GtkWidget *row, gpointer data)
{
  AlarmCard *self = data;

  g_signal_emit (self, signals[DELETED], 0, self->alarm);
}

static void
on_head (GtkWidget *row, gpointer self)
{
  g_signal_emit (self, signals[TOGGLE_EXPANDED], 0);
}

/* --- building it */

static void
alarm_card_dispose (GObject *object)
{
  AlarmCard *self = ALARM_CARD (object);

  g_clear_pointer (&self->change, neo_anim_free);
  g_clear_pointer (&self->appear, neo_anim_free);
  g_clear_pointer (&self->rows, gtk_widget_unparent);
  g_clear_pointer (&self->alarm, clock_alarm_free);
  if (self->settings)
    g_signal_handlers_disconnect_by_data (self->settings, self);
  g_clear_object (&self->settings);
  G_OBJECT_CLASS (alarm_card_parent_class)->dispose (object);
}

static void
alarm_card_class_init (AlarmCardClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  object_class->dispose = alarm_card_dispose;
  widget_class->measure = alarm_card_measure;
  widget_class->size_allocate = alarm_card_size_allocate;
  widget_class->get_request_mode = alarm_card_get_request_mode;
  gtk_widget_class_set_css_name (widget_class, "alarm-card");

  signals[TOGGLE_EXPANDED] = g_signal_new ("toggle-expanded", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0,
                                           NULL, NULL, NULL, G_TYPE_NONE, 0);
  signals[MESSAGE] = g_signal_new ("message", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0,
                                   NULL, NULL, NULL, G_TYPE_NONE, 1, G_TYPE_STRING);
  signals[DELETED] = g_signal_new ("deleted", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0,
                                   NULL, NULL, NULL, G_TYPE_NONE, 1, G_TYPE_POINTER);
  signals[PICK_RINGTONE] = g_signal_new ("pick-ringtone", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0,
                                         NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void
alarm_card_init (AlarmCard *self)
{
  GtkWidget *days = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);

  self->presence = 1;
  self->change = neo_anim_new (GTK_WIDGET (self), on_change, self);
  self->appear = neo_anim_new (GTK_WIDGET (self), on_appear, self);
  self->rows = neo_group_new (NULL, NULL);
  gtk_widget_set_parent (self->rows, GTK_WIDGET (self));

  /* the label over the time over the days it rings, then whether the card opens and whether the alarm is on. The time
   * has a tap of its own; a tap anywhere else opens or closes the card */
  self->head = neo_row_new (self->rows, NULL, NULL, NULL, NULL);
  neo_row_on_activate (self->head, on_head, self);
  self->label = neo_row_get_title (self->head);
  gtk_label_set_lines (GTK_LABEL (self->label), 1);
  self->time_text = gtk_label_new (NULL);
  gtk_widget_add_css_class (self->time_text, "alarm-time");
  self->time = neo_pressable_new (self->time_text);
  neo_pressable_set_ripple (NEO_PRESSABLE (self->time), NEO_RIPPLE_BOUNDED, 12);
  gtk_widget_set_halign (self->time, GTK_ALIGN_START);
  g_signal_connect (self->time, "clicked", G_CALLBACK (on_time), self);
  gtk_box_insert_child_after (GTK_BOX (gtk_widget_get_parent (self->label)), self->time, self->label);
  self->caret = gtk_image_new_from_icon_name ("pan-down-symbolic");
  gtk_widget_add_css_class (self->caret, "neo-row-sub");
  neo_row_add_suffix (self->head, self->caret);
  self->toggle = gtk_switch_new ();
  g_signal_connect (self->toggle, "notify::active", G_CALLBACK (on_switch), self);
  neo_row_add_suffix (self->head, self->toggle);

  self->dismiss = neo_row_new (self->rows, "clock-alarm-off-symbolic", "orange", _("Dismiss"), NULL);
  neo_row_on_activate (self->dismiss, on_dismiss, self);

  self->days_row = gtk_list_box_row_new ();
  gtk_list_box_row_set_activatable (GTK_LIST_BOX_ROW (self->days_row), FALSE);
  gtk_widget_add_css_class (self->days_row, "alarm-days");
  for (int i = 0; i < 7; i++)
    {
      self->days[i] = g_object_new (ALARM_TYPE_DAY, NULL);
      g_signal_connect (self->days[i], "toggled", G_CALLBACK (on_day), self);
      gtk_box_append (GTK_BOX (days), self->days[i]);
    }
  gtk_list_box_row_set_child (GTK_LIST_BOX_ROW (self->days_row), days);
  gtk_list_box_append (GTK_LIST_BOX (self->rows), self->days_row);

  self->label_row = neo_row_new (self->rows, "clock-label-symbolic", "blue", _("Label"), NULL);
  neo_row_on_activate (self->label_row, on_label, self);
  self->ringtone = neo_row_new (self->rows, "clock-ringtone-symbolic", "purple", _("Alarm sound"), NULL);
  neo_row_on_activate (self->ringtone, on_ringtone, self);
  self->vibrate = neo_row_new (self->rows, "clock-vibrate-symbolic", "green", _("Vibrate"), NULL);
  self->vibrate_switch = gtk_switch_new ();
  g_signal_connect (self->vibrate_switch, "notify::active", G_CALLBACK (on_vibrate), self);
  neo_row_add_suffix (self->vibrate, self->vibrate_switch);
  neo_row_on_activate (self->vibrate, on_vibrate_row, self->vibrate_switch);
  self->delete = neo_row_new (self->rows, "clock-delete-symbolic", "red", _("Delete"), NULL);
  neo_row_on_activate (self->delete, on_delete, self);
}

static ClockAlarm *
copy_alarm (const ClockAlarm *alarm)
{
  ClockAlarm *copy = g_memdup2 (alarm, sizeof *alarm);

  copy->label = g_strdup (alarm->label);
  copy->ringtone = g_strdup (alarm->ringtone);
  return copy;
}

GtkWidget *
alarm_card_new (const ClockAlarm *alarm, GSettings *settings)
{
  AlarmCard *self = g_object_new (ALARM_TYPE_CARD, NULL);

  self->settings = g_object_ref (settings);
  self->alarm = copy_alarm (alarm);
  /* the days follow "Start week on", and "Default (…)" follows the default sound */
  g_signal_connect_swapped (settings, "changed::week-start", G_CALLBACK (show_alarm), self);
  g_signal_connect_swapped (settings, "changed::default-alarm-ringtone", G_CALLBACK (show_alarm), self);
  show_alarm (self);
  return GTK_WIDGET (self);
}

void
alarm_card_update (AlarmCard *self, const ClockAlarm *alarm)
{
  g_clear_pointer (&self->alarm, clock_alarm_free);
  self->alarm = copy_alarm (alarm);
  show_alarm (self);
}

guint
alarm_card_get_id (AlarmCard *self)
{
  return self->alarm->id;
}

const ClockAlarm *
alarm_card_get_alarm (AlarmCard *self)
{
  return self->alarm;
}
