/* Settings and About (cal-settings.h). */
#include "cal-settings.h"
#include "cal-accounts.h"
#include "cal-alerts.h"
#include "cal-tz-picker.h"
#include "cal-dialogs.h"
#include "cal-format.h"
#include "cal-page.h"
#include "cal-prefs.h"
#include "cal-window.h"

#include <glib/gi18n.h>
#include <neo.h>

#ifndef CAL_VERSION
#define CAL_VERSION "0"
#endif

/* --- General settings (GeneralPreferences). Etar's Theme and Pure black night mode have no row: the look is the
 * phone's, chosen in Neo Settings for every app. */

typedef struct {
  GtkWidget *window;
  GSettings *settings;
  GtkWidget *home_tz, *custom_snooze;
  gulong handlers[2];
} General;

static void
general_free (gpointer data)
{
  General *general = data;

  for (guint i = 0; i < G_N_ELEMENTS (general->handlers); i++)
    g_signal_handler_disconnect (general->settings, general->handlers[i]);
  g_object_unref (general->settings);
  g_free (general);
}

/* Home time zone: the zone's name as the picker shows it; disabled unless "Use home time zone" is on
 * (app:dependency) */
static void
show_home_tz (General *general)
{
  g_autofree char *tzid = g_settings_get_string (general->settings, "home-tz");
  g_autofree char *label = cal_tz_label (*tzid ? tzid : cal_phone_zone (), g_get_real_time () / G_USEC_PER_SEC);

  neo_row_set_sub (general->home_tz, label);
  gtk_widget_set_sensitive (general->home_tz, g_settings_get_boolean (general->settings, "home-tz-enabled"));
}

static void
on_home_tz_setting (GSettings *settings, const char *key, General *general)
{
  show_home_tz (general);
}

static void
on_home_tz_chosen (const char *tzid, gpointer data)
{
  General *general = data;

  g_settings_set_string (general->settings, "home-tz", tzid);
}

static void
on_home_tz (GtkWidget *row, gpointer data)
{
  General *general = data;
  g_autofree char *tzid = g_settings_get_string (general->settings, "home-tz");

  cal_tz_picker_show (row, *tzid ? tzid : cal_phone_zone (), g_get_real_time () / G_USEC_PER_SEC,
                      on_home_tz_chosen, general);
}

static void
on_home_tz_switch (GObject *control, GParamSpec *pspec, General *general)
{
  gboolean on = gtk_switch_get_active (GTK_SWITCH (control));
  g_autofree char *tzid = g_settings_get_string (general->settings, "home-tz");

  /* Etar keeps the zone it last had: the phone's at the time, the first time */
  if (on && !*tzid)
    g_settings_set_string (general->settings, "home-tz", cal_phone_zone ());
  g_settings_set_boolean (general->settings, "home-tz-enabled", on);
}

static void
on_clear_history (GtkWidget *row, gpointer data)
{
  General *general = data;

  g_settings_reset (general->settings, "search-history");
  cal_window_toast (general->window, _("Search history cleared."));
}

/* Ask for reminder snooze delay: enabled only with a snooze delay (handleUseCustomSnoozeDelayVisibility), its
 * summary per state (summaryOn, summaryOff) */
static void
show_custom_snooze (General *general)
{
  gboolean on = g_settings_get_boolean (general->settings, "custom-snooze");

  gtk_widget_set_sensitive (general->custom_snooze, g_settings_get_int (general->settings, "default-snooze") >= 0);
  neo_row_set_sub (general->custom_snooze, on ? _("Ask for snooze delay whenever snoozing reminders")
                                              : _("Always use default snooze delay"));
}

static void
on_snooze_setting (GSettings *settings, const char *key, General *general)
{
  show_custom_snooze (general);
}

static void
on_notifications (GtkWidget *row, gpointer data)
{
  General *general = data;

  cal_window_push (general->window, cal_notifications_page_new (general->window));
}

static void
on_display_options (GtkWidget *row, gpointer data)
{
  General *general = data;

  cal_window_push (general->window, cal_display_options_page_new (general->window));
}

static void
on_quick_responses (GtkWidget *row, gpointer data)
{
  General *general = data;

  cal_window_push (general->window, cal_quick_responses_page_new (general->window));
}

static GtkWidget *
general_page (GtkWidget *window)
{
  GSettings *settings = cal_window_get_settings (window);
  GtkWidget *list, *group, *home, *page = cal_pref_page (window, _("General settings"), &list);
  General *general = g_new0 (General, 1);
  CalListPref *pref;
  /* preferences_default_duration_values */
  static const int durations[] = { 0, 15, 30, 60, 90, 120 };
  static const char *duration_labels[] = { N_("0 minutes"), N_("15 minutes"), N_("30 minutes"), N_("1 hour"),
                                           N_("1.5 hours"), N_("2 hours") };
  /* preferences_days_per_week_labels */
  static const char *days_labels[] = { N_("2 days"), N_("3 days"), N_("4 days"), N_("5 days"), N_("6 days"),
                                       N_("7 days") };
  /* preferences_default_snooze_delay_values ("None": no Snooze button) */
  static const int snoozes[] = { -1, 5, 10, 15, 20, 25, 30, 45, 60, 120, 180, 720 };
  /* preferences_default_reminder_values (Integer.MIN_VALUE "None" is -1 here) */
  static const int reminders[] = { -1, 0, 1, 5, 10, 15, 20, 25, 30, 45, 60, 120, 180, 360, 540, 720, 1440, 2880,
                                   10080, 20160, 40320 };

  general->window = window;
  general->settings = g_object_ref (settings);
  g_object_set_data_full (G_OBJECT (page), "cal-general", general, general_free);

  group = neo_group_new (list, _("Views"));
  /* default_start_entries */
  pref = cal_list_pref_new (settings, "default-view", _("Default view"), TRUE);
  cal_list_pref_add (pref, g_strdup (_("Previously used view")), g_strdup ("previous"));
  cal_list_pref_add (pref, g_strdup (_("Day")), g_strdup ("day"));
  cal_list_pref_add (pref, g_strdup (_("Week")), g_strdup ("week"));
  cal_list_pref_add (pref, g_strdup (_("Month")), g_strdup ("month"));
  cal_list_pref_add (pref, g_strdup (_("Agenda")), g_strdup ("agenda"));
  cal_list_pref_widget (pref, group);
  neo_row_on_activate (neo_row_new (group, NULL, NULL, _("Display options"), NULL), on_display_options, general);
  cal_pref_switch (group, settings, "real-event-colors", _("Use real event colors"), NULL);
  cal_pref_switch (group, settings, "hide-declined", _("Hide declined events"), NULL);
  cal_pref_switch (group, settings, "staggered", _("Staggered display"),
                   _("Display overlapping events in a staggered layout"));

  group = neo_group_new (list, _("Week"));
  /* buildWeekStartEntries: "Locale default", then the weekdays from Sunday (values 1 … 7) */
  pref = cal_list_pref_new (settings, "week-start", _("Week starts on"), FALSE);
  cal_list_pref_add (pref, g_strdup (_("Locale default")), g_strdup ("-1"));
  for (int i = 0; i < 7; i++)
    {
      g_autoptr(GDateTime) sunday = g_date_time_new_local (2023, 1, 1 + i, 12, 0, 0);    /* 2023-01-01 a Sunday */

      cal_list_pref_add (pref, cal_format_weekday (cal_day_number (g_date_time_to_unix (sunday))),
                         g_strdup_printf ("%d", i + 1));
    }
  cal_list_pref_widget (pref, group);
  pref = cal_list_pref_new (settings, "days-per-week", _("Days per week"), FALSE);
  for (int i = 0; i < 6; i++)
    cal_list_pref_add (pref, g_strdup (_(days_labels[i])), g_strdup_printf ("%d", i + 2));
  cal_list_pref_widget (pref, group);
  cal_pref_switch (group, settings, "show-week-number", _("Show week number"), NULL);

  group = neo_group_new (list, _("Events"));
  pref = cal_list_pref_new (settings, "default-event-duration", _("Default event duration"), FALSE);
  for (guint i = 0; i < G_N_ELEMENTS (durations); i++)
    cal_list_pref_add (pref, g_strdup (_(duration_labels[i])), g_strdup_printf ("%d", durations[i]));
  cal_list_pref_widget (pref, group);
  home = neo_row_new_switch (group, _("Use home time zone"), NULL,
                             g_settings_get_boolean (settings, "home-tz-enabled"), NULL);
  g_signal_connect (home, "notify::active", G_CALLBACK (on_home_tz_switch), general);
  general->home_tz = neo_row_new (group, NULL, NULL, _("Home time zone"), NULL);
  neo_row_on_activate (general->home_tz, on_home_tz, general);
  show_home_tz (general);
  general->handlers[0] = g_signal_connect (settings, "changed", G_CALLBACK (on_home_tz_setting), general);
  neo_row_on_activate (neo_row_new (group, NULL, NULL, _("Clear search history"),
                                    _("Remove all the searches you've performed")), on_clear_history, general);

  /* Notifications & reminders: "Notifications" opens the channel's page on Android, its sound and vibration;
   * here the app's own (cal_notifications_page_new), what the reminder service does */
  group = neo_group_new (list, _("Notifications & reminders"));
  neo_row_on_activate (neo_row_new (group, NULL, NULL, _("Notifications"), NULL), on_notifications, general);
  cal_pref_switch (group, settings, "popup", _("Pop-up notification"), NULL);
  general->custom_snooze = cal_pref_switch (group, settings, "custom-snooze", _("Ask for reminder snooze delay"), NULL);
  cal_pref_minutes (group, settings, "default-snooze", _("Default snooze delay time"), snoozes, G_N_ELEMENTS (snoozes));
  show_custom_snooze (general);
  general->handlers[1] = g_signal_connect (settings, "changed", G_CALLBACK (on_snooze_setting), general);
  cal_pref_minutes (group, settings, "default-reminder", _("Default reminder time"), reminders,
                    G_N_ELEMENTS (reminders));
  /* Quick responses are the texts of "Email guests", which needs a mail app: without one there is nothing to
   * answer with, and the row goes */
  if (cal_can_mail ())
    neo_row_on_activate (neo_row_new (group, NULL, NULL, _("Quick responses"),
                                      _("Edit default responses when emailing guests")), on_quick_responses, general);

  /* Experimental: Skip Reminders (preferences_skip_reminders_labels; no default, so no line until one is chosen).
   * "Don't check battery optimization" is Android's Doze and has nothing here to stand for. */
  group = neo_group_new (list, _("Experimental"));
  pref = cal_list_pref_new (settings, "skip-reminders", _("Skip reminders"), TRUE);
  cal_list_pref_add (pref, g_strdup (_("Only if declined")), g_strdup ("declined"));
  cal_list_pref_add (pref, g_strdup (_("If declined or not responded")), g_strdup ("not_responded"));
  cal_list_pref_widget (pref, group);
  return page;
}

/* --- Display options (ViewDetailsPreferences, view_details_preferences.xml): the Month view's events, upright and
 * on its side */

static void
month_view_prefs (GSettings *settings, GtkWidget *list, const char *title, const char *which)
{
  g_autofree char *lines = g_strconcat ("month-lines-", which, NULL);
  g_autofree char *time = g_strconcat ("month-time-", which, NULL);
  g_autofree char *location = g_strconcat ("month-location-", which, NULL);
  CalListPref *pref;
  GtkWidget *group = neo_group_new (list, title);

  pref = cal_list_pref_new (settings, lines, _("Max number of lines in event"), FALSE);
  for (int i = 1; i <= 7; i++)
    cal_list_pref_add (pref, g_strdup_printf ("%d", i), g_strdup_printf ("%d", i));
  cal_list_pref_widget (pref, group);
  /* show_time: a phone (show_time_in_month false) drops the last entry, "Start and end time below the event",
   * and shows no time by default */
  pref = cal_list_pref_new (settings, time, _("Display time"), FALSE);
  cal_list_pref_add (pref, g_strdup (_("Don't show time")), g_strdup ("0"));
  cal_list_pref_add (pref, g_strdup (_("Only start time")), g_strdup ("1"));
  cal_list_pref_add (pref, g_strdup (_("Start and end time")), g_strdup ("2"));
  cal_list_pref_widget (pref, group);
  cal_pref_switch (group, settings, location, _("Display location"), NULL);
}

GtkWidget *
cal_display_options_page_new (GtkWidget *window)
{
  GSettings *settings = cal_window_get_settings (window);
  GtkWidget *list, *page = cal_pref_page (window, _("Display options"), &list);

  month_view_prefs (settings, list, _("Month (portrait)"), "portrait");
  month_view_prefs (settings, list, _("Month (landscape)"), "landscape");
  return page;
}

/* --- Notifications: what Android's page for Etar's reminder channel holds that the reminder service does: whether
 * it notifies, the sound, the vibration (the last only on a phone that vibrates) */

GtkWidget *
cal_notifications_page_new (GtkWidget *window)
{
  GSettings *settings = cal_window_get_settings (window);
  GtkWidget *list, *page = cal_pref_page (window, _("Notifications"), &list);
  GtkWidget *group = neo_group_new (list, NULL);
  CalListPref *pref;
  g_autoptr(GPtrArray) sounds = cal_alerts_sounds ();

  cal_pref_switch (group, settings, "notifications", _("Show notifications"), NULL);
  /* RingtonePreference's picker: the default sound, none, the phone's notification sounds */
  pref = cal_list_pref_new (settings, "reminder-sound", _("Sound"), TRUE);
  cal_list_pref_add (pref, cal_alerts_sound_label ("default"), g_strdup ("default"));
  cal_list_pref_add (pref, cal_alerts_sound_label (""), g_strdup (""));
  for (guint i = 0; i < sounds->len; i++)
    {
      CalSound *s = sounds->pdata[i];

      cal_list_pref_add (pref, g_strdup (s->name), g_strdup (s->path));
    }
  g_settings_bind (settings, "notifications", cal_list_pref_widget (pref, group), "sensitive", G_SETTINGS_BIND_GET);
  if (cal_alerts_can_vibrate ())
    g_settings_bind (settings, "notifications", cal_pref_switch (group, settings, "reminder-vibrate", _("Vibrate"), NULL),
                     "sensitive", G_SETTINGS_BIND_GET);
  return page;
}

/* --- Quick responses (QuickResponsePreferences): the responses sorted, each an EditTextPreference */

typedef struct {
  GtkWidget *group;
  GSettings *settings;
} Responses;

static void fill_responses (Responses *responses);

static void
responses_free (gpointer data)
{
  Responses *responses = data;

  g_object_unref (responses->settings);
  g_free (responses);
}

typedef struct {
  Responses *responses;
  int index;
} ResponseEdit;

static void
on_response_edited (const char *text, gpointer data)
{
  ResponseEdit *edit = data;
  g_auto(GStrv) all = g_settings_get_strv (edit->responses->settings, "quick-responses");

  if (text && edit->index < (int) g_strv_length (all) && g_strcmp0 (all[edit->index], text) != 0)
    {
      g_free (all[edit->index]);
      all[edit->index] = g_strdup (text);
      g_settings_set_strv (edit->responses->settings, "quick-responses", (const char *const *) all);
      fill_responses (edit->responses);
    }
  g_free (edit);
}

static void
on_response_row (GtkWidget *row, gpointer data)
{
  Responses *responses = data;
  ResponseEdit *edit = g_new0 (ResponseEdit, 1);
  g_auto(GStrv) all = g_settings_get_strv (responses->settings, "quick-responses");

  edit->responses = responses;
  edit->index = gtk_list_box_row_get_index (GTK_LIST_BOX_ROW (row));
  cal_text_dialog (row, _("Quick response"), all[edit->index], on_response_edited, edit);
}

static int
compare_strings (gconstpointer a, gconstpointer b)
{
  return g_utf8_collate (*(char * const *) a, *(char * const *) b);
}

static void
fill_responses (Responses *responses)
{
  g_auto(GStrv) all = g_settings_get_strv (responses->settings, "quick-responses");
  guint n = g_strv_length (all);

  /* Arrays.sort, written back sorted so the rows' indices are the key's */
  qsort (all, n, sizeof (char *), compare_strings);
  g_settings_set_strv (responses->settings, "quick-responses", (const char *const *) all);
  gtk_list_box_remove_all (GTK_LIST_BOX (responses->group));
  for (guint i = 0; i < n; i++)
    neo_row_on_activate (neo_row_new (responses->group, NULL, NULL, all[i], NULL), on_response_row, responses);
}

GtkWidget *
cal_quick_responses_page_new (GtkWidget *window)
{
  Responses *responses = g_new0 (Responses, 1);
  GtkWidget *list, *page = cal_pref_page (window, _("Quick responses"), &list);

  responses->group = neo_group_new (list, NULL);
  responses->settings = g_object_ref (cal_window_get_settings (window));
  g_object_set_data_full (G_OBJECT (page), "cal-responses", responses, responses_free);
  fill_responses (responses);
  return page;
}

/* a mail app to write with (Email guests, Quick responses): the mailto: handler */
gboolean
cal_can_mail (void)
{
  g_autoptr(GAppInfo) app = g_app_info_get_default_for_uri_scheme ("mailto");

  return app != NULL;
}

/* --- the main list (MainListPreferences) */

typedef struct {
  GtkWidget *window, *calendars;
  gulong handler;
  CalStore *store;
} Settings;

static void
settings_free (gpointer data)
{
  Settings *settings = data;

  g_signal_handler_disconnect (settings->store, settings->handler);
  g_object_unref (settings->store);
  g_free (settings);
}

static void
on_general (GtkWidget *row, gpointer data)
{
  Settings *settings = data;

  cal_window_push (settings->window, general_page (settings->window));
}

static void
on_calendar (GtkWidget *row, gpointer data)
{
  Settings *settings = data;
  const CalCalendar *calendar = cal_store_find_calendar (settings->store, g_object_get_data (G_OBJECT (row), "cal-uid"));

  if (calendar)
    cal_window_push (settings->window, cal_calendar_page_new (settings->window, calendar));
}

static void
fill_calendars (Settings *settings)
{
  GPtrArray *calendars = cal_store_get_calendars (settings->store);
  const char *account = NULL;
  GtkWidget *child, *group = NULL;

  while ((child = gtk_widget_get_first_child (settings->calendars)))
    gtk_box_remove (GTK_BOX (settings->calendars), child);
  /* a card per account: its calendars, each with its own colour, a ring when its events are not displayed */
  for (guint i = 0; i < calendars->len; i++)
    {
      const CalCalendar *calendar = calendars->pdata[i];
      GtkWidget *row;

      if (!account || g_strcmp0 (account, calendar->account) != 0)
        {
          account = calendar->account;
          group = neo_group_new (settings->calendars, account);
        }
      row = neo_row_new (group, NULL, NULL, calendar->name && *calendar->name ? calendar->name : _("Unnamed calendar"),
                         calendar->visible ? NULL : _("Events are not displayed"));
      neo_row_set_leading (row, cal_dot_new (calendar->color, calendar->visible));
      g_object_set_data_full (G_OBJECT (row), "cal-uid", g_strdup (calendar->uid), g_free);
      neo_row_on_activate (row, on_calendar, settings);
    }
}

static void
on_calendars_changed (CalStore *store, Settings *settings)
{
  fill_calendars (settings);
}

static void
on_add_caldav (GtkWidget *row, gpointer data)
{
  cal_accounts_add_caldav (((Settings *) data)->window);
}

static void
on_add_offline (GtkWidget *row, gpointer data)
{
  cal_accounts_add_offline (((Settings *) data)->window);
}

GtkWidget *
cal_settings_page_new (GtkWidget *window)
{
  Settings *settings = g_new0 (Settings, 1);
  GtkWidget *list, *group, *page = cal_pref_page (window, _("Settings"), &list);

  settings->window = window;
  settings->store = g_object_ref (cal_window_get_store (window));
  g_object_set_data_full (G_OBJECT (page), "cal-settings", settings, settings_free);

  group = neo_group_new (list, NULL);
  neo_row_on_activate (neo_row_new (group, "cal-settings-symbolic", "grey", _("General settings"), NULL), on_general,
                       settings);
  /* MainListPreferences' "Add CalDAV calendar" (DAVx⁵ on Android; EDS's webdav backend here, hidden without it),
   * "Add offline calendar". "Add EteSync calendar" is left out: EDS has no EteSync backend on Debian, and the row
   * would only promise one. */
  if (cal_accounts_can_caldav ())
    neo_row_on_activate (neo_row_new (group, "cal-add-symbolic", "green", _("Add CalDAV calendar"), NULL),
                         on_add_caldav, settings);
  neo_row_on_activate (neo_row_new (group, "cal-add-symbolic", "green", _("Add offline calendar"), NULL),
                       on_add_offline, settings);

  settings->calendars = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_box_append (GTK_BOX (list), settings->calendars);
  fill_calendars (settings);
  settings->handler = g_signal_connect (settings->store, "calendars-changed", G_CALLBACK (on_calendars_changed),
                                        settings);
  return page;
}

/* --- About: the app's icon, then "Build version" */

GtkWidget *
cal_about_page_new (GtkWidget *window)
{
  GtkWidget *list, *page = cal_pref_page (window, _("About Calendar"), &list);
  GtkWidget *icon = gtk_image_new_from_icon_name ("de.yesman.Calendar");

  gtk_image_set_pixel_size (GTK_IMAGE (icon), 120);
  gtk_widget_set_halign (icon, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (icon, "cal-about-icon");
  gtk_box_append (GTK_BOX (list), icon);
  /* Authors, the licence and the source code link to Etar's project pages: left out, they are not this app's */
  neo_row_new (neo_group_new (list, NULL), "cal-info-symbolic", "blue", _("Build version"), CAL_VERSION);
  return page;
}
