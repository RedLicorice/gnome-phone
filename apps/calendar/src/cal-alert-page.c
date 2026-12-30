/* The reminder screens (cal-alert-page.h): what has gone off, how long to snooze, what to write to the guests.
 *
 *  - The list is a dialog over the views: the reminders the service holds as fired (its GetFired()), by start then
 *    title, scrolled to the last one. A tap on one dismisses it, opens its event and closes the list; "Dismiss all"
 *    dismisses them all, their notifications too. It follows the service's FiredChanged(); an emptied list closes, and
 *    none opens when nothing is fired (a notification swiped before the app came up).
 *  - The snooze delay is libneo's NeoTimePicker, always 24-hour: hours and minutes of delay, not a time of day. OK
 *    snoozes the reminder that long through the service's Snooze().
 *  - The quick responses, sorted, and "Write your own…": a tap opens the mail app (the guests but the calendar's owner,
 *    "Re: <title>", the response as the body). */
#include "cal-alert-page.h"
#include "cal-alerts.h"
#include "cal-dialogs.h"
#include "cal-prefs.h"
#include "cal-window.h"

#include <glib/gi18n.h>
#include <neo.h>
#include <string.h>

#define SERVICE         "de.yesman.Calendar.Reminders"
#define SERVICE_PATH    "/de/yesman/Calendar/Reminders"

/* --- the reminder service */

static GDBusConnection *
session (void)
{
  GApplication *app = g_application_get_default ();

  return app ? g_application_get_dbus_connection (app) : NULL;
}

static void
service_call (const char *method, GVariant *parameters)
{
  GDBusConnection *bus = session ();

  if (bus)
    g_dbus_connection_call (bus, SERVICE, SERVICE_PATH, SERVICE, method, parameters, NULL, G_DBUS_CALL_FLAGS_NONE,
                            -1, NULL, NULL, NULL);
  else if (parameters)
    g_variant_unref (g_variant_ref_sink (parameters));
}

/* --- what has gone off */

typedef struct {
  char *occurrence, *calendar, *uid, *rid;
  gint64 start;
} Item;

typedef struct {
  GtkWidget *window;
  NeoDialog *dialog;            /* NULL until the first list has come */
  GtkWidget *list;
  GDBusConnection *bus;
  guint changed;                /* the FiredChanged subscription */
  GCancellable *cancellable;    /* the GetFired call in flight */
} Page;

static Page *page;              /* singleInstance: one at a time */

static void refresh (Page *self);

static void
item_free (gpointer data)
{
  Item *item = data;

  g_free (item->occurrence);
  g_free (item->calendar);
  g_free (item->uid);
  g_free (item->rid);
  g_free (item);
}

static void
page_free (Page *self)
{
  if (self->changed)
    g_dbus_connection_signal_unsubscribe (self->bus, self->changed);
  g_cancellable_cancel (self->cancellable);
  g_clear_object (&self->cancellable);
  g_clear_object (&self->bus);
  g_object_unref (self->window);
  if (page == self)
    page = NULL;
  g_free (self);
}

static void
on_response (NeoDialog *dialog, int response, Page *self)
{
  if (response == NEO_RESPONSE_OK)
    service_call ("DismissAll", NULL);
  page_free (self);
}

static void
on_row (GtkWidget *row, gpointer data)
{
  Page *self = data;
  Item *item = g_object_get_data (G_OBJECT (row), "cal-item");
  const char *occurrences[] = { item->occurrence, NULL };

  service_call ("Dismiss", g_variant_new ("(^as)", occurrences));
  cal_window_open_reminder (self->window, item->calendar, item->uid, item->rid, item->start);
  neo_dialog_respond (self->dialog, NEO_RESPONSE_CANCEL);
}

/* the event's title under its colour, a ring once it has ended; under it when, and where */
static void
add_alert (Page *self, const char *occurrence, GVariant *fields)
{
  GSettings *settings = cal_window_get_settings (self->window);
  const char *calendar = "", *uid = "", *rid = "", *title = "", *location = "";
  gint64 start = 0, end = 0, now = g_get_real_time () / G_USEC_PER_SEC;
  gboolean all_day = FALSE;
  guint32 color = 0;
  g_autofree char *when = NULL, *sub = NULL;
  GtkWidget *row;
  Item *item = g_new0 (Item, 1);

  g_variant_lookup (fields, "calendar", "&s", &calendar);
  g_variant_lookup (fields, "uid", "&s", &uid);
  g_variant_lookup (fields, "rid", "&s", &rid);
  g_variant_lookup (fields, "title", "&s", &title);
  g_variant_lookup (fields, "location", "&s", &location);
  g_variant_lookup (fields, "start", "x", &start);
  g_variant_lookup (fields, "end", "x", &end);
  g_variant_lookup (fields, "all-day", "b", &all_day);
  g_variant_lookup (fields, "color", "u", &color);

  when = cal_alert_when (start, end, all_day, now);
  sub = *location ? g_strconcat (when, "\n", location, NULL) : g_strdup (when);
  row = neo_row_new (self->list, NULL, NULL, *title ? title : _("(No title)"), sub);
  neo_row_set_leading (row, cal_dot_new (cal_display_color (color, g_settings_get_boolean (settings,
                                                                                           "real-event-colors")),
                                         end >= now));
  item->occurrence = g_strdup (occurrence);
  item->calendar = g_strdup (calendar);
  item->uid = g_strdup (uid);
  item->rid = g_strdup (rid);
  item->start = start;
  g_object_set_data_full (G_OBJECT (row), "cal-item", item, item_free);
  neo_row_on_activate (row, on_row, self);
}

/* the last one in sight, once the list is laid out */
static gboolean
to_last (GtkWidget *list, GdkFrameClock *clock, gpointer data)
{
  GtkWidget *scroll = gtk_widget_get_ancestor (list, GTK_TYPE_SCROLLED_WINDOW);
  GtkAdjustment *adjustment;

  if (!scroll)
    return G_SOURCE_REMOVE;
  if (gtk_widget_get_height (scroll) <= 0)
    return G_SOURCE_CONTINUE;
  adjustment = gtk_scrolled_window_get_vadjustment (GTK_SCROLLED_WINDOW (scroll));
  gtk_adjustment_set_value (adjustment, gtk_adjustment_get_upper (adjustment));
  return G_SOURCE_REMOVE;
}

static void
build (Page *self)
{
  self->dialog = neo_dialog_new (_("Calendar notifications"));
  self->list = neo_dialog_add_list (self->dialog);
  neo_dialog_add_button (self->dialog, _("Close"), NEO_RESPONSE_CANCEL);
  neo_dialog_add_button (self->dialog, _("Dismiss all"), NEO_RESPONSE_OK);
  g_signal_connect (self->dialog, "response", G_CALLBACK (on_response), self);
}

static void
on_fired (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr(GError) error = NULL;
  g_autoptr(GVariant) reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), result, &error);
  g_autoptr(GVariant) list = NULL;
  GVariantIter iter;
  const char *occurrence;
  GVariant *fields;
  GtkWidget *child;
  Page *self = data;

  /* the page went (or a newer call took over) before the answer: self is not to be touched */
  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;
  g_clear_object (&self->cancellable);
  if (reply)
    list = g_variant_get_child_value (reply, 0);
  else
    g_warning ("%s: %s", SERVICE, error->message);
  if (!list || g_variant_n_children (list) == 0)
    {
      if (self->dialog)
        neo_dialog_respond (self->dialog, NEO_RESPONSE_CANCEL);
      else
        page_free (self);
      return;
    }
  if (!self->dialog)
    build (self);
  while ((child = gtk_widget_get_first_child (self->list)))
    gtk_list_box_remove (GTK_LIST_BOX (self->list), child);
  g_variant_iter_init (&iter, list);
  while (g_variant_iter_next (&iter, "(&s@a{sv})", &occurrence, &fields))
    {
      add_alert (self, occurrence, fields);
      g_variant_unref (fields);
    }
  if (!gtk_widget_get_parent (GTK_WIDGET (self->dialog)))
    neo_dialog_present (self->dialog, self->window);
  gtk_widget_add_tick_callback (self->list, to_last, NULL, NULL);
}

static void
refresh (Page *self)
{
  g_cancellable_cancel (self->cancellable);
  g_clear_object (&self->cancellable);
  self->cancellable = g_cancellable_new ();
  g_dbus_connection_call (self->bus, SERVICE, SERVICE_PATH, SERVICE, "GetFired", NULL, G_VARIANT_TYPE ("(a(sa{sv}))"),
                          G_DBUS_CALL_FLAGS_NONE, -1, self->cancellable, on_fired, self);
}

static void
on_changed (GDBusConnection *bus, const char *sender, const char *path, const char *interface, const char *signal,
            GVariant *parameters, gpointer data)
{
  refresh (data);
}

void
cal_alert_page_show (GtkWidget *window)
{
  GDBusConnection *bus = session ();
  Page *self;

  if (page)
    {
      refresh (page);
      return;
    }
  if (!bus)
    return;
  self = page = g_new0 (Page, 1);
  self->window = g_object_ref (window);
  self->bus = g_object_ref (bus);
  self->changed = g_dbus_connection_signal_subscribe (bus, NULL, SERVICE, "FiredChanged", SERVICE_PATH, NULL,
                                                      G_DBUS_SIGNAL_FLAGS_NONE, on_changed, self, NULL);
  refresh (self);
}

/* --- the snooze delay */

static char *snoozing;          /* the reminder the picker is open for (singleInstance: one at a time) */

static void
on_snooze_delay (NeoDialog *dialog, int response, NeoTimePicker *picker)
{
  int hour, minute;

  /* a cancel leaves the reminder as it was */
  neo_time_picker_get_time (picker, &hour, &minute);
  if (response == NEO_RESPONSE_OK && snoozing)
    service_call ("Snooze", g_variant_new ("(si)", snoozing, hour * 60 + minute));
  g_clear_pointer (&snoozing, g_free);
}

void
cal_alert_snooze_delay (GtkWidget *window, const char *occurrence, int minutes)
{
  NeoDialog *dialog;
  GtkWidget *picker;

  if (minutes < 0)
    minutes = 5;
  g_free (snoozing);
  snoozing = g_strdup (occurrence);
  dialog = neo_dialog_new (_("Snooze for"));
  neo_dialog_set_flush (dialog, TRUE);
  picker = neo_time_picker_new (minutes / 60 % 24, minutes % 60, TRUE);
  neo_dialog_set_content (dialog, picker);
  neo_dialog_add_button (dialog, _("Cancel"), NEO_RESPONSE_CANCEL);
  neo_dialog_add_button (dialog, _("OK"), NEO_RESPONSE_OK);
  g_signal_connect (dialog, "response", G_CALLBACK (on_snooze_delay), picker);
  neo_dialog_present (dialog, window);
}

/* --- the quick responses */

typedef struct {
  GtkWidget *window;
  CalEvent *event;
  char *me;
  char **responses;
} Mailing;

static void
on_quick_response (int index, gpointer data)
{
  Mailing *mailing = data;

  if (index >= 0)
    {
      /* the last row, "Write your own…", has no body */
      const char *body = index < (int) g_strv_length (mailing->responses) ? mailing->responses[index] : NULL;
      g_autofree char *uri = cal_event_mail_uri (mailing->event, mailing->me, body);
      g_autoptr(GtkUriLauncher) launcher = uri ? gtk_uri_launcher_new (uri) : NULL;

      if (launcher)
        gtk_uri_launcher_launch (launcher, GTK_WINDOW (gtk_widget_get_root (mailing->window)), NULL, NULL, NULL);
    }
  g_object_unref (mailing->window);
  cal_event_unref (mailing->event);
  g_free (mailing->me);
  g_strfreev (mailing->responses);
  g_free (mailing);
}

static int
compare_responses (gconstpointer a, gconstpointer b)
{
  /* Arrays.sort: String.compareTo, code unit by code unit (UTF-8 bytes order the same but for the astral planes) */
  return strcmp (*(const char *const *) a, *(const char *const *) b);
}

void
cal_alert_email_guests (GtkWidget *window, GSettings *settings, const CalEvent *event, const char *me)
{
  Mailing *mailing = g_new0 (Mailing, 1);
  g_autoptr(GPtrArray) labels = g_ptr_array_new ();
  guint n;

  mailing->window = g_object_ref (window);
  mailing->event = cal_event_copy (event);
  mailing->me = g_strdup (me);
  mailing->responses = g_settings_get_strv (settings, "quick-responses");
  n = g_strv_length (mailing->responses);
  qsort (mailing->responses, n, sizeof (char *), compare_responses);
  for (guint i = 0; i < n; i++)
    g_ptr_array_add (labels, mailing->responses[i]);
  g_ptr_array_add (labels, (gpointer) _("Write your own…"));
  cal_choice_dialog (window, _("Choose quick response"), (const char *const *) labels->pdata, labels->len,
                     on_quick_response, mailing);
}
