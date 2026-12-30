/* SettingsPage: see settings-page.h.
 *
 * Left out, because the phone cannot do what they say ("the UI must not claim what the code can't back"):
 *  - "Device flip action" and "Device shake action". They need the accelerometer's readings as they come, and
 *    iio-sensor-proxy gives only the screen's orientation. DeskClock itself hides both on a phone without an
 *    accelerometer (SettingsActivity.refresh), which is what a GNOME phone is to an app.
 *  - "Select/enable screen saver" (Screen saver's third row). It opens Android's Daydream settings, and GNOME has
 *    no Daydream: nothing starts a screen saver app when the phone docks or charges. "Preview" (screensaver.c) and
 *    the screen saver's own settings are here; the owner chose to keep only those (spec/clock.md B5).
 *
 * The same widget is the screen saver's settings page (ScreensaverSettingsActivity, X/screensaver_settings.xml):
 * settings_page_new_screensaver. */
#include "settings-page.h"
#include "cities.h"
#include "clock-dialogs.h"
#include "clock-format.h"
#include "volume-slider.h"

#include <glib/gi18n.h>
#include <math.h>
#include <neo.h>
#include <stdlib.h>

/* Android's STREAM_ALARM steps, 1 … 7 (the slider's 0 … 6), as DeskClock shows them. Here they are only the slider's
 * stops: "alarm-volume" is their fraction of the sound server's full volume, which any phone has */
#define VOLUME_STEPS     7
#define PREVIEW_MS       2000   /* AlarmVolumePreference: the default alarm sound, two seconds */

/* a list row: its choices and what each stores */
typedef struct
{
  const char *title, *key;
  gboolean is_int;              /* an "i" key; else a string or enum key, read and written as its string */
  GPtrArray *labels, *values;
  GtkWidget *row;
} ListRow;

struct _SettingsPage
{
  GtkWidget parent;
  GSettings *settings;
  GtkWidget *page, *content, *group;     /* the page, its column, and the card rows go in now */
  GPtrArray *lists;             /* ListRow * */
  GtkWidget *home_zone, *timer_sound, *slider;
  /* the screen saver's page */
  gboolean saver;
  GtkWidget *saver_bold, *saver_ampm, *night_dnd, *night_color, *brightness_row, *brightness;
};

G_DEFINE_FINAL_TYPE (SettingsPage, settings_page, GTK_TYPE_WIDGET)

enum { CLOSED, PICK_TIMER_SOUND, SHOW_SCREENSAVER, SCREENSAVER_SETTINGS, N_SIGNALS };
static guint signals[N_SIGNALS];

/* --- list rows */

static void
list_row_free (gpointer data)
{
  ListRow *list = data;

  g_ptr_array_unref (list->labels);
  g_ptr_array_unref (list->values);
  g_free (list);
}

/* the stored value as one of the row's values; "Start week on" unset is the locale's first day (refresh) */
static char *
list_value (SettingsPage *self, ListRow *list)
{
  g_autofree char *value = NULL;

  if (list->is_int)
    return g_strdup_printf ("%d", g_settings_get_int (self->settings, list->key));
  value = g_settings_get_string (self->settings, list->key);
  if (g_str_equal (list->key, "week-start") && g_str_equal (value, "locale"))
    switch (clock_week_start (self->settings))
      {
      case G_DATE_SATURDAY: return g_strdup ("saturday");
      case G_DATE_SUNDAY: return g_strdup ("sunday");
      case G_DATE_MONDAY: return g_strdup ("monday");
      default: return g_strdup ("");
      }
  return g_steal_pointer (&value);
}

static int
list_index (SettingsPage *self, ListRow *list)
{
  g_autofree char *value = list_value (self, list);

  for (guint i = 0; i < list->values->len; i++)
    if (g_str_equal (list->values->pdata[i], value))
      return i;
  return -1;
}

/* the chosen entry under the title, or none */
static void
show_list (SettingsPage *self, ListRow *list)
{
  int index = list_index (self, list);

  neo_row_set_sub (list->row, index >= 0 ? list->labels->pdata[index] : NULL);
}

typedef struct
{
  SettingsPage *page;
  ListRow *list;
} Pick;

static void
on_chosen (int chosen, gpointer data)
{
  Pick *pick = data;
  ListRow *list = pick->list;
  const char *value = chosen >= 0 ? list->values->pdata[chosen] : NULL;

  if (value && list->is_int)
    g_settings_set_int (pick->page->settings, list->key, atoi (value));
  else if (value)
    g_settings_set_string (pick->page->settings, list->key, value);
  g_object_unref (pick->page);
  g_free (pick);
}

static void
on_list (GtkWidget *row, gpointer data)
{
  ListRow *list = data;
  SettingsPage *self = CLOCK_SETTINGS_PAGE (gtk_widget_get_ancestor (row, CLOCK_TYPE_SETTINGS_PAGE));
  Pick *pick = g_new0 (Pick, 1);

  pick->page = g_object_ref (self);
  pick->list = list;
  /* the dialog's title is the row's */
  clock_list_dialog (GTK_WIDGET (self), list->title, (const char *const *) list->labels->pdata, list->labels->len,
                     list_index (self, list), on_chosen, pick);
}

static ListRow *
add_list (SettingsPage *self, const char *title, const char *key, gboolean is_int)
{
  ListRow *list = g_new0 (ListRow, 1);

  list->title = title;
  list->key = key;
  list->is_int = is_int;
  list->labels = g_ptr_array_new_with_free_func (g_free);
  list->values = g_ptr_array_new_with_free_func (g_free);
  list->row = neo_row_new (self->group, NULL, NULL, title, NULL);
  neo_row_on_activate (list->row, on_list, list);
  g_ptr_array_add (self->lists, list);
  return list;
}

static void
add_choice (ListRow *list, char *label, char *value)
{
  g_ptr_array_add (list->labels, label);
  g_ptr_array_add (list->values, value);
}

/* the "Home time zone" choices (SettingsDAO.getTimeZones): "(GMT+1:00) Amsterdam, Berlin", by the offset now */
static int
by_offset (gconstpointer a, gconstpointer b, gpointer data)
{
  gint64 now = GPOINTER_TO_SIZE (data);
  g_autoptr(GTimeZone) za = clock_zone_new ((*(const HomeZoneData **) a)->zone);
  g_autoptr(GTimeZone) zb = clock_zone_new ((*(const HomeZoneData **) b)->zone);
  int oa = za ? clock_zone_offset (za, now) : 0, ob = zb ? clock_zone_offset (zb, now) : 0;

  return (oa > ob) - (oa < ob);
}

static void
add_home_zones (ListRow *list)
{
  gint64 now = g_get_real_time () / G_USEC_PER_SEC;
  g_autoptr(GArray) zones = g_array_new (FALSE, FALSE, sizeof (const HomeZoneData *));

  for (guint i = 0; i < home_zones_count (); i++)
    {
      const HomeZoneData *zone = home_zones_get (i);

      g_array_append_val (zones, zone);
    }
  /* Arrays.sort: stable, so zones with one offset keep the list's order */
  g_array_sort_with_data (zones, by_offset, GSIZE_TO_POINTER (now));
  for (guint i = 0; i < zones->len; i++)
    {
      const HomeZoneData *zone = g_array_index (zones, const HomeZoneData *, i);
      g_autoptr(GTimeZone) tz = clock_zone_new (zone->zone);
      int offset = tz ? clock_zone_offset (tz, now) : 0;

      add_choice (list, g_strdup_printf ("(GMT%c%d:%02d) %s", offset < 0 ? '-' : '+', ABS (offset) / 3600,
                                         ABS (offset) / 60 % 60, _(zone->name)),
                  g_strdup (zone->zone));
    }
}

/* --- switch rows; returns the row */

static GtkWidget *
add_switch (SettingsPage *self, const char *title, const char *summary, const char *key)
{
  GtkWidget *row, *toggle = neo_row_new_switch (self->group, title, summary, FALSE, &row);

  g_settings_bind (self->settings, key, toggle, "active", G_SETTINGS_BIND_DEFAULT);
  return row;
}

/* --- the alarm volume (AlarmVolumePreference) */

static void
on_volume (VolumeSlider *slider, int value, SettingsPage *self)
{
  /* onProgressChanged (fromUser): the volume at once */
  g_settings_set_double (self->settings, "alarm-volume", (value + 1) / (double) VOLUME_STEPS);
}

static void
on_volume_released (VolumeSlider *slider, SettingsPage *self)
{
  GDBusConnection *bus = g_application_get_dbus_connection (g_application_get_default ());

  /* onStopTrackingTouch: the default alarm sound for two seconds, at the new volume, by the service */
  if (bus)
    g_dbus_connection_call (bus, "de.yesman.Clock.Alarms", "/de/yesman/Clock/App", "de.yesman.Clock.App",
                            "PlaySound", g_variant_new ("(su)", "", PREVIEW_MS), NULL, G_DBUS_CALL_FLAGS_NONE, -1,
                            NULL, NULL, NULL);
}

/* a row with a slider under its title */
static GtkWidget *
add_slider (SettingsPage *self, const char *title, int max, GCallback changed, GtkWidget **slider)
{
  GtkWidget *row = neo_row_new (self->group, NULL, NULL, title, NULL);

  *slider = volume_slider_new (max);
  gtk_accessible_update_property (GTK_ACCESSIBLE (*slider), GTK_ACCESSIBLE_PROPERTY_LABEL, title, -1);
  g_signal_connect (*slider, "changed", changed, self);
  gtk_box_append (GTK_BOX (gtk_widget_get_parent (neo_row_get_title (row))), *slider);
  return row;
}

/* --- the night mode's brightness, 0 … 100, written as it moves */

static void
on_brightness (VolumeSlider *slider, int value, SettingsPage *self)
{
  g_settings_set_int (self->settings, "screensaver-night-mode-brightness", value);
}

/* --- plain rows */

static void
on_date_time_done (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr(GVariant) reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), result, NULL);
  GDBusConnection *bus = G_DBUS_CONNECTION (source);

  if (reply || data)
    return;
  /* no phone Settings app: GNOME's, which has the same action */
  g_dbus_connection_call (bus, "org.gnome.Settings", "/org/gnome/Settings", "org.freedesktop.Application",
                          "ActivateAction", g_variant_new_parsed ("('launch-panel', [<('datetime', @av [])>], "
                                                                  "@a{sv} {})"),
                          NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, on_date_time_done, GINT_TO_POINTER (1));
}

/* "Change date & time" (ACTION_DATE_SETTINGS): the phone's Settings app on its Date & Time page */
static void
on_date_time (GtkWidget *row, gpointer self)
{
  GDBusConnection *bus = g_application_get_dbus_connection (g_application_get_default ());

  if (bus)
    g_dbus_connection_call (bus, "de.yesman.NeoSettings", "/de/yesman/NeoSettings", "org.freedesktop.Application",
                            "ActivateAction", g_variant_new_parsed ("('launch-panel', [<('datetime', @av [])>], "
                                                                    "@a{sv} {})"),
                            NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, on_date_time_done, NULL);
}

static void
on_timer_sound (GtkWidget *row, gpointer self)
{
  g_signal_emit (self, signals[PICK_TIMER_SOUND], 0);
}

static void
on_preview (GtkWidget *row, gpointer self)
{
  g_signal_emit (self, signals[SHOW_SCREENSAVER], 0);
}

static void
on_screensaver_settings (GtkWidget *row, gpointer self)
{
  g_signal_emit (self, signals[SCREENSAVER_SETTINGS], 0);
}

static GtkWidget *
add_plain (SettingsPage *self, const char *title, const char *text, NeoRowActivate activate)
{
  GtkWidget *row = neo_row_new (self->group, NULL, NULL, title, text);

  neo_row_on_activate (row, activate, self);
  return row;
}

/* --- everything from the settings (refresh) */

/* ScreensaverSettingsActivity.refresh and setVisibility: "Bold clock text" and "Show AM/PM indicator" only for the
 * digital clock, the AM/PM greyed with 24-hour time, and the night mode's rows greyed with it off
 * (android:dependency) */
static void
refresh_screensaver (SettingsPage *self)
{
  gboolean digital = g_settings_get_enum (self->settings, "screensaver-clock-style") != 0;
  gboolean night = g_settings_get_boolean (self->settings, "screensaver-night-mode");
  int brightness = g_settings_get_int (self->settings, "screensaver-night-mode-brightness");
  g_autofree char *percent = g_strdup_printf (_("%d%%"), brightness);

  gtk_widget_set_visible (self->saver_bold, digital);
  gtk_widget_set_visible (self->saver_ampm, digital);
  gtk_widget_set_sensitive (self->saver_ampm, !neo_clock_uses_24h ());
  gtk_widget_set_sensitive (self->night_dnd, night);
  gtk_widget_set_sensitive (self->night_color, night);
  gtk_widget_set_sensitive (self->brightness_row, night);
  neo_row_set_sub (self->brightness_row, percent);
  volume_slider_set_value (CLOCK_VOLUME_SLIDER (self->brightness), brightness);
}

static void
refresh (SettingsPage *self)
{
  g_autofree char *timer_sound = NULL;
  double volume;

  for (guint i = 0; i < self->lists->len; i++)
    show_list (self, self->lists->pdata[i]);
  if (self->saver)
    {
      refresh_screensaver (self);
      return;
    }
  timer_sound = clock_timer_sound_title (self->settings);
  volume = g_settings_get_double (self->settings, "alarm-volume");
  /* the home time zone only counts with the automatic home clock */
  gtk_widget_set_sensitive (self->home_zone, g_settings_get_boolean (self->settings, "automatic-home-clock"));
  neo_row_set_sub (self->timer_sound, timer_sound);
  /* the alarm stream's 1 … 7 from the 0 … 1 volume, less its minimum */
  volume_slider_set_value (CLOCK_VOLUME_SLIDER (self->slider), CLAMP ((int) round (volume * VOLUME_STEPS), 1,
                                                                      VOLUME_STEPS) - 1);
}

static void
on_settings (GSettings *settings, const char *key, SettingsPage *self)
{
  refresh (self);
}

static void
on_up (NeoPressable *button, SettingsPage *self)
{
  g_signal_emit (self, signals[CLOSED], 0);
}

/* --- the widget */

static void
settings_page_map (GtkWidget *widget)
{
  GTK_WIDGET_CLASS (settings_page_parent_class)->map (widget);
  refresh (CLOCK_SETTINGS_PAGE (widget));
}

static void
settings_page_dispose (GObject *object)
{
  SettingsPage *self = CLOCK_SETTINGS_PAGE (object);

  if (self->settings)
    g_signal_handlers_disconnect_by_data (self->settings, self);
  g_clear_pointer (&self->page, gtk_widget_unparent);
  g_clear_pointer (&self->lists, g_ptr_array_unref);
  g_clear_object (&self->settings);
  G_OBJECT_CLASS (settings_page_parent_class)->dispose (object);
}

static void
settings_page_class_init (SettingsPageClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = settings_page_dispose;
  widget_class->map = settings_page_map;
  gtk_widget_class_set_layout_manager_type (widget_class, GTK_TYPE_BIN_LAYOUT);
  gtk_widget_class_set_css_name (widget_class, "settings-page");
  signals[CLOSED] = g_signal_new ("closed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                  G_TYPE_NONE, 0);
  signals[PICK_TIMER_SOUND] = g_signal_new ("pick-timer-sound", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0,
                                            NULL, NULL, NULL, G_TYPE_NONE, 0);
  signals[SHOW_SCREENSAVER] = g_signal_new ("show-screensaver", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0,
                                            NULL, NULL, NULL, G_TYPE_NONE, 0);
  signals[SCREENSAVER_SETTINGS] = g_signal_new ("show-screensaver-settings", G_TYPE_FROM_CLASS (klass),
                                                G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void
settings_page_init (SettingsPage *self)
{
  self->lists = g_ptr_array_new_with_free_func (list_row_free);
}

/* the rows, in X/settings.xml's order */
static void
build (SettingsPage *self)
{
  static const char *const minutes_values[] = { "1", "5", "10", "15", "20", "25" };
  ListRow *list;

  self->group = neo_group_new (self->content, _("Clock"));
  list = add_list (self, _("Style"), "clock-style", FALSE);
  add_choice (list, g_strdup (_("Analog")), g_strdup ("analog"));
  add_choice (list, g_strdup (_("Digital")), g_strdup ("digital"));
  add_switch (self, _("Display time with seconds"), NULL, "display-clock-seconds");
  add_switch (self, _("Automatic home clock"), NULL, "automatic-home-clock");
  list = add_list (self, _("Home time zone"), "home-time-zone", FALSE);
  add_home_zones (list);
  self->home_zone = list->row;
  add_plain (self, _("Change date & time"), NULL, on_date_time);

  self->group = neo_group_new (self->content, _("Screen saver"));
  add_plain (self, _("Preview"), _("Starts the screen saver immediately"), on_preview);
  add_plain (self, _("Settings"), _("Opens Clock's screen saver settings"), on_screensaver_settings);
  /* (no "Select/enable screen saver": see the top) */

  self->group = neo_group_new (self->content, _("Alarms"));
  list = add_list (self, _("Silence after"), "auto-silence", TRUE);
  for (guint i = 0; i < G_N_ELEMENTS (minutes_values); i++)
    {
      int n = atoi (minutes_values[i]);

      add_choice (list, g_strdup_printf (ngettext ("%d minute", "%d minutes", n), n), g_strdup (minutes_values[i]));
    }
  add_choice (list, g_strdup (_("Never")), g_strdup ("-1"));
  list = add_list (self, _("Snooze length"), "snooze-duration", TRUE);
  for (int n = 1; n <= 30; n++)
    add_choice (list, g_strdup_printf (ngettext ("%d minute", "%d minutes", n), n), g_strdup_printf ("%d", n));
  add_slider (self, _("Alarm volume"), VOLUME_STEPS - 1, G_CALLBACK (on_volume), &self->slider);
  g_signal_connect (self->slider, "released", G_CALLBACK (on_volume_released), self);
  list = add_list (self, _("Gradually increase volume"), "alarm-crescendo-duration", TRUE);
  for (int s = 0; s <= 60; s += 5)
    add_choice (list, s ? g_strdup_printf (ngettext ("%d second", "%d seconds", s), s) : g_strdup (_("Off")),
                g_strdup_printf ("%d", s));
  list = add_list (self, _("Volume buttons"), "volume-buttons", FALSE);
  add_choice (list, g_strdup (_("Snooze")), g_strdup ("snooze"));
  add_choice (list, g_strdup (_("Dismiss")), g_strdup ("dismiss"));
  add_choice (list, g_strdup (_("Control volume")), g_strdup ("nothing"));
  /* (no "Device flip action" or "Device shake action": see the top) */
  list = add_list (self, _("Start week on"), "week-start", FALSE);
  add_choice (list, g_strdup (_("Saturday")), g_strdup ("saturday"));
  add_choice (list, g_strdup (_("Sunday")), g_strdup ("sunday"));
  add_choice (list, g_strdup (_("Monday")), g_strdup ("monday"));

  self->group = neo_group_new (self->content, _("Timers"));
  self->timer_sound = add_plain (self, _("Timer sound"), NULL, on_timer_sound);
  list = add_list (self, _("Gradually increase volume"), "timer-crescendo-duration", TRUE);
  for (int s = 0; s <= 60; s += 5)
    add_choice (list, s ? g_strdup_printf (ngettext ("%d second", "%d seconds", s), s) : g_strdup (_("Off")),
                g_strdup_printf ("%d", s));
  /* not on a device without a vibrator (SettingsActivity.refresh) */
  if (clock_has_vibrator ())
    add_switch (self, _("Timer vibrate"), NULL, "timer-vibrate");
}

/* X/screensaver_settings.xml's rows */
static void
build_screensaver (SettingsPage *self)
{
  static const char *const colors[][2] = {
    { N_("White"), "white" }, { N_("Red"), "red" }, { N_("Green"), "green" }, { N_("Blue"), "blue" },
  };
  ListRow *list;

  self->group = neo_group_new (self->content, NULL);
  list = add_list (self, _("Style"), "screensaver-clock-style", FALSE);
  add_choice (list, g_strdup (_("Analog")), g_strdup ("analog"));
  add_choice (list, g_strdup (_("Digital")), g_strdup ("digital"));
  list = add_list (self, _("Color"), "screensaver-clock-color", FALSE);
  for (guint i = 0; i < G_N_ELEMENTS (colors); i++)
    add_choice (list, g_strdup (_(colors[i][0])), g_strdup (colors[i][1]));
  self->saver_bold = add_switch (self, _("Bold clock text"), NULL, "screensaver-bold-text");
  self->saver_ampm = add_switch (self, _("Show AM/PM indicator"), NULL, "screensaver-show-ampm");

  self->group = neo_group_new (self->content, _("Night mode"));
  add_switch (self, _("Enabled"), _("Very dim display (for dark rooms)"), "screensaver-night-mode");
  self->night_dnd = add_switch (self, _("Follow DND state"), _("Night mode follows Do Not Disturb state"),
                                "screensaver-night-mode-dnd");
  list = add_list (self, _("Color"), "screensaver-night-mode-color", FALSE);
  for (guint i = 0; i < G_N_ELEMENTS (colors); i++)
    add_choice (list, g_strdup (_(colors[i][0])), g_strdup (colors[i][1]));
  self->night_color = list->row;
  self->brightness_row = add_slider (self, _("Brightness"), 100, G_CALLBACK (on_brightness), &self->brightness);
}

static GtkWidget *
make (GSettings *settings, gboolean saver)
{
  SettingsPage *self = g_object_new (CLOCK_TYPE_SETTINGS_PAGE, NULL);

  self->settings = g_object_ref (settings);
  self->saver = saver;
  self->page = neo_page_new (saver ? _("Screen saver settings") : _("Settings"), G_CALLBACK (on_up), self,
                             &self->content);
  gtk_widget_set_parent (self->page, GTK_WIDGET (self));
  if (saver)
    build_screensaver (self);
  else
    build (self);
  g_signal_connect (settings, "changed", G_CALLBACK (on_settings), self);
  return GTK_WIDGET (self);
}

GtkWidget *
settings_page_new (GSettings *settings)
{
  return make (settings, FALSE);
}

GtkWidget *
settings_page_new_screensaver (GSettings *settings)
{
  return make (settings, TRUE);
}
