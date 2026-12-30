/* The event's info screen (event-info.h; spec/calendar.md §6). */
#include "event-info.h"
#include "cal-minerva.h"
#include "ns-mc.h"
#include "cal-alert-page.h"
#include "cal-color-picker.h"
#include "cal-dialogs.h"
#include "cal-format.h"
#include "cal-page.h"
#include "cal-prefs.h"
#include "cal-reminders.h"
#include "cal-settings.h"
#include "cal-window.h"
#include "avatar.h"

#include <errno.h>
#include <glib/gi18n.h>
#include <neo.h>
#include <string.h>

typedef struct {
  GtkWidget *page, *window;
  CalStore *store;
  CalEvent *event;
  GArray *saved_reminders;      /* the reminders as the calendar has them */
  GCancellable *cancellable;

  GtkWidget *cards;             /* its title is the event's */
  GPtrArray *actions;           /* the bar's buttons */
  GtkWidget *when, *dot, *where, *url;          /* rows of the first card */
  GtkWidget *calendar, *organizer, *email;      /* rows of the second one */
  GtkWidget *people_group;
  GtkWidget *description_box, *guests, *reminders;
} Info;

static void update_actions (Info *info);
static void fill_guests (Info *info);

static void
info_free (gpointer data)
{
  Info *info = data;

  g_cancellable_cancel (info->cancellable);
  g_clear_object (&info->cancellable);
  g_signal_handlers_disconnect_by_data (info->store, info);
  g_clear_pointer (&info->event, cal_event_unref);
  g_clear_pointer (&info->saved_reminders, g_array_unref);
  g_ptr_array_unref (info->actions);
  g_object_unref (info->store);
  g_free (info);
}

/* --- filling it in */

static gboolean
reminders_equal (GArray *a, GArray *b)
{
  if (!a || !b || a->len != b->len)
    return a == b || (!a && b && !b->len) || (!b && a && !a->len);
  for (guint i = 0; i < a->len; i++)
    if (g_array_index (a, CalReminder, i).minutes != g_array_index (b, CalReminder, i).minutes
        || g_array_index (a, CalReminder, i).method != g_array_index (b, CalReminder, i).method)
      return FALSE;
  return TRUE;
}

/* a row that is there only while it has something to say */
static void
set_row (GtkWidget *row, const char *title)
{
  gtk_label_set_label (GTK_LABEL (neo_row_get_title (row)), title ? title : "");
  gtk_widget_set_visible (row, title && *title);
}

/* the event's own text, whole, in a card of its own */
static void
set_description (Info *info, const char *text)
{
  GtkWidget *child, *title;

  while ((child = gtk_widget_get_first_child (info->description_box)))
    gtk_box_remove (GTK_BOX (info->description_box), child);
  if (!text || !*text)
    return;
  title = neo_row_get_title (neo_row_new (neo_group_new (info->description_box, NULL), "cal-notes-symbolic", "yellow",
                                          text, NULL));
  gtk_label_set_lines (GTK_LABEL (title), -1);
  gtk_label_set_ellipsize (GTK_LABEL (title), PANGO_ELLIPSIZE_NONE);
}

/* mIsOrganizer: the calendar's owner is the ORGANIZER; an event without one is the owner's own (the provider
 * writes the owner as the organizer of an event made on the phone) */
static gboolean
is_organizer (const CalEvent *event, const CalCalendar *calendar)
{
  if (!event->organizer)
    return TRUE;
  return calendar && calendar->email && g_ascii_strcasecmp (calendar->email, event->organizer) == 0;
}

/* A Minerva task's lines under its title (minerva-config schedule ui texts): its state, or a run's outcome and error,
 * whether its call will be put to the owner, a task Minerva made that is changed by asking her, and the whole text */
static char *
minerva_details (Info *info)
{
  CalMinervaInfo *m = info->event->minerva;
  JsonObject *ui = cal_store_minerva_ui (info->store);
  g_autofree char *state_key = g_strdup_printf ("state_%s", m->state);
  GString *text = g_string_new (ns_json_str (ui, state_key));

  if (m->error && *m->error)
    {
      g_autofree char *line = cal_minerva_fill (ns_json_str (ui, "run_error"), "error", m->error);

      g_string_append_printf (text, "\n%s", line);
    }
  if (m->approval)
    g_string_append_printf (text, "\n%s", ns_json_str (ui, "needs_approval"));
  if (!m->past && info->event->readonly)
    g_string_append_printf (text, "\n%s", ns_json_str (ui, "read_only"));
  if (m->goal && *m->goal && g_strcmp0 (m->goal, info->event->title) != 0)
    g_string_append_printf (text, "\n\n%s", m->goal);
  return g_string_free (text, FALSE);
}

static void
show_event (Info *info)
{
  CalEvent *event = info->event;
  const CalCalendar *calendar = cal_store_find_calendar (info->store, event->calendar);
  g_autofree char *when = cal_format_event_when (event->start, event->end, event->all_day,
                                                 g_get_real_time () / G_USEC_PER_SEC);
  g_autofree char *repeat = event->recurring ? cal_format_rrule (event->rrule, event->start) : NULL;
  gboolean writable = !event->readonly;

  g_autofree char *organizer = NULL;

  neo_page_set_title (info->cards, event->title && *event->title ? event->title : _("(No title)"));
  cal_dot_set (info->dot, cal_event_display_color (event), TRUE);
  set_row (info->when, when);
  neo_row_set_sub (info->when, repeat);
  set_row (info->where, event->location);
  set_row (info->url, event->url);
  set_row (info->calendar, calendar ? calendar->name : NULL);
  if (event->minerva)
    {
      g_autofree char *details = minerva_details (info);

      set_description (info, details);
    }
  else
    set_description (info, event->description);

  /* the organizer when someone else organizes it: their name (the organizer's ATTENDEE CN), else their address */
  if (!is_organizer (event, calendar))
    {
      for (guint i = 0; i < event->attendees->len && !organizer; i++)
        {
          const CalAttendee *guest = event->attendees->pdata[i];

          if (guest->organizer && guest->name)
            organizer = g_strdup (guest->name);
        }
      if (!organizer && !g_str_has_suffix (event->organizer, "calendar.google.com"))
        organizer = g_strdup (event->organizer);
    }
  set_row (info->organizer, organizer);

  /* Email guests (or the organizer), with a mail app to write with */
  {
    g_autofree char *to_guests = NULL;
    g_autofree char *uri = cal_can_mail () ? cal_event_mail_uri (event, calendar ? calendar->email : NULL, NULL)
                                           : NULL;
    gboolean guests = FALSE;

    for (guint i = 0; i < event->attendees->len && uri; i++)
      {
        const CalAttendee *guest = event->attendees->pdata[i];

        if (!calendar || !calendar->email || g_ascii_strcasecmp (guest->email, calendar->email) != 0)
          guests = TRUE;
      }
    set_row (info->email, !uri ? NULL : guests ? _("Email guests") : _("Email organizer"));
    gtk_widget_set_visible (info->people_group, calendar || organizer || uri);
  }
  fill_guests (info);

  /* Edit (the organizer, on a writable calendar), Delete and the colour (a writable calendar), Duplicate, Share,
   * Export */
  update_actions (info);

  /* The reminders: Etar keeps them in its own table, so even a read-only calendar's events have them. Here they are
   * the event's VALARMs, which only a writable calendar can store: a read-only one shows none, and no "Add". */
  g_clear_pointer (&info->saved_reminders, g_array_unref);
  info->saved_reminders = g_array_copy (event->reminders);
  cal_reminders_set (CAL_REMINDERS (info->reminders), event->reminders);
  /* a Minerva task has no VALARMs: a reminder is a task of its own (the editor's kind) */
  writable = writable && !event->minerva;
  gtk_widget_set_visible (info->reminders, writable);
}

/* the store changed: read the event again (it may have been edited, or be gone) */
static void
on_found (GObject *source, GAsyncResult *result, gpointer data)
{
  Info *info = data;
  g_autoptr(GError) error = NULL;
  CalEvent *event = cal_store_find_event_finish (CAL_STORE (source), result, &error);

  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;
  if (!event)
    {
      /* "Event not found.": it went from under us */
      cal_window_pop (info->window);
      return;
    }
  /* the reminders the user is changing stay as they are (and still differ from the calendar's) */
  {
    GArray *changing = cal_reminders_get (CAL_REMINDERS (info->reminders));
    GArray *stored = g_array_copy (event->reminders);
    gboolean changed = !reminders_equal (changing, info->saved_reminders);

    if (changed)
      {
        g_array_unref (event->reminders);
        event->reminders = g_array_ref (changing);
      }
    cal_event_unref (info->event);
    info->event = event;
    show_event (info);
    g_clear_pointer (&info->saved_reminders, g_array_unref);
    info->saved_reminders = stored;
    g_array_unref (changing);
  }
}

static void
on_store_changed (CalStore *store, Info *info)
{
  g_cancellable_cancel (info->cancellable);
  g_clear_object (&info->cancellable);
  info->cancellable = g_cancellable_new ();
  cal_store_find_event (store, info->event->calendar, info->event->uid, info->event->rid, info->event->start,
                        info->cancellable, on_found, info);
}

/* --- the reminders: saved on the way back (EventInfoFragment.saveReminders, onStop) */

static void
on_reminders_saved (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr(GError) error = NULL;

  if (!cal_store_save_finish (CAL_STORE (source), result, &error))
    g_warning ("reminders not saved: %s", error->message);
}

static void
save_reminders (Info *info)
{
  g_autoptr(GArray) now = cal_reminders_get (CAL_REMINDERS (info->reminders));
  CalEvent *edited;

  if (info->event->readonly || reminders_equal (now, info->saved_reminders))
    return;
  /* the reminders are the series' (Etar's Reminders rows belong to the event, not an instance) */
  edited = cal_event_copy (info->event);
  g_array_unref (edited->reminders);
  edited->reminders = g_array_ref (now);
  cal_store_save (info->store, info->event, edited, CAL_SCOPE_ALL, on_reminders_saved, NULL);
  cal_event_unref (edited);
  g_clear_pointer (&info->saved_reminders, g_array_unref);
  info->saved_reminders = g_array_copy (now);
}

static gboolean
on_back (CalPage *page, gpointer data)
{
  save_reminders (data);
  return FALSE;
}

/* --- the actions */

static void
on_edit (gpointer data)
{
  Info *info = data;
  g_autoptr(CalEvent) event = cal_event_ref (info->event);
  GtkWidget *window = info->window;

  /* doEdit, then the info screen finishes: the editor takes its place */
  save_reminders (info);
  cal_window_pop (window);
  cal_window_edit_event (window, event, FALSE);
}

static void
on_duplicate (gpointer data)
{
  Info *info = data;
  g_autoptr(CalEvent) event = cal_event_ref (info->event);
  GtkWidget *window = info->window;

  save_reminders (info);
  cal_window_pop (window);
  cal_window_edit_event (window, event, TRUE);
}

static void
on_deleted (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr(GError) error = NULL;

  if (!cal_store_delete_finish (CAL_STORE (source), result, &error))
    g_warning ("delete: %s", error->message);
}

typedef struct {
  GtkWidget *window;
  CalStore *store;
  CalEvent *event;
} Deleting;

static void
on_delete_answer (int index, gpointer data)
{
  Deleting *deleting = data;
  CalScope scopes[] = { CAL_SCOPE_THIS, CAL_SCOPE_THIS_AND_FUTURE, CAL_SCOPE_ALL };

  if (index >= 0)
    {
      /* a single event or a Minerva task (one task, whatever due time was opened): OK is index 0, the whole of it */
      CalScope scope = deleting->event->recurring && !deleting->event->minerva ? scopes[index] : CAL_SCOPE_ALL;

      cal_store_delete (deleting->store, deleting->event, scope, on_deleted, NULL);
      /* exitWhenDone: back to the views */
      cal_window_pop (deleting->window);
    }
  g_object_unref (deleting->store);
  cal_event_unref (deleting->event);
  g_free (deleting);
}

static void
on_delete (gpointer data)
{
  Info *info = data;
  Deleting *deleting = g_new0 (Deleting, 1);

  deleting->window = info->window;
  deleting->store = g_object_ref (info->store);
  deleting->event = cal_event_ref (info->event);
  if (info->event->recurring && !info->event->minerva)
    {
      static const char *labels[] = { N_("Only this event"), N_("This and future events"), N_("All events") };
      const char *translated[] = { _(labels[0]), _(labels[1]), _(labels[2]) };
      g_autofree char *title = g_strdup_printf (_("Delete %s?"), info->event->title && *info->event->title
                                                                 ? info->event->title : _("(No title)"));

      cal_radio_dialog (info->page, title, translated, 3, on_delete_answer, deleting);
    }
  else
    cal_confirm_dialog (info->page, _("Delete this event?"), _("OK"), on_delete_answer, deleting);
}

static void
on_export_saved (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr(GError) error = NULL;

  if (!g_file_replace_contents_finish (G_FILE (source), result, NULL, &error))
    g_warning ("export: %s", error->message);
  g_free (data);
}

static void
on_export_chosen (GObject *source, GAsyncResult *result, gpointer data)
{
  char *ics = data;
  g_autoptr(GError) error = NULL;
  g_autoptr(GFile) file = gtk_file_dialog_save_finish (GTK_FILE_DIALOG (source), result, &error);

  if (!file)
    {
      g_free (ics);
      return;
    }
  g_file_replace_contents_async (file, ics, strlen (ics), NULL, FALSE, G_FILE_CREATE_NONE, NULL, on_export_saved,
                                 ics);
}

static void
on_export (gpointer data)
{
  Info *info = data;
  g_autoptr(GError) error = NULL;
  char *ics = cal_store_export_sync (info->store, info->event, &error);
  g_autoptr(GtkFileDialog) dialog = NULL;
  g_autofree char *name = NULL;

  if (!ics)
    {
      g_warning ("export: %s", error->message);
      return;
    }
  /* shareEvent(EXPORT_SAF): the system's "save as", the file named after the event */
  name = g_strdup_printf ("%s.ics", info->event->title && *info->event->title ? info->event->title : "event");
  g_strdelimit (name, "/", '_');
  dialog = gtk_file_dialog_new ();
  gtk_file_dialog_set_title (dialog, _("Export event"));
  gtk_file_dialog_set_initial_name (dialog, name);
  gtk_file_dialog_save (dialog, GTK_WINDOW (info->window), NULL, on_export_chosen, ics);
}

/* Share (shareEvent(INTENT)): the event as an .ics in the cache, handed to an app the user picks, as Android's
 * share sheet offers the apps that take text/calendar; the portal's "open with" chooser (OpenFile, ask) is that
 * sheet here. It shows only when an app besides this one opens text/calendar. */
static gboolean
can_share (void)
{
  GList *apps = g_app_info_get_all_for_type ("text/calendar");
  gboolean other = FALSE;

  for (GList *l = apps; l && !other; l = l->next)
    other = g_strcmp0 (g_app_info_get_id (l->data), "de.yesman.Calendar.desktop") != 0;
  g_list_free_full (apps, g_object_unref);
  return other;
}

static void
on_shared (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr(GError) error = NULL;

  if (!gtk_file_launcher_launch_finish (GTK_FILE_LAUNCHER (source), result, &error)
      && !g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
    g_warning ("share: %s", error->message);
}

static void
on_share (gpointer data)
{
  Info *info = data;
  g_autoptr(GError) error = NULL;
  g_autofree char *ics = cal_store_export_sync (info->store, info->event, &error);
  g_autofree char *dir = g_build_filename (g_get_user_cache_dir (), "de.yesman.Calendar", "share", NULL);
  g_autofree char *name = NULL, *path = NULL;
  g_autoptr(GFile) file = NULL;
  g_autoptr(GtkFileLauncher) launcher = NULL;

  if (!ics)
    {
      g_warning ("share: %s", error->message);
      return;
    }
  name = g_strdup_printf ("%s.ics", info->event->title && *info->event->title ? info->event->title : "event");
  g_strdelimit (name, "/", '_');
  path = g_build_filename (dir, name, NULL);
  if (g_mkdir_with_parents (dir, 0700) != 0 || !g_file_set_contents (path, ics, -1, &error))
    {
      g_warning ("share: %s", error ? error->message : g_strerror (errno));
      return;
    }
  file = g_file_new_for_path (path);
  launcher = gtk_file_launcher_new (file);
  gtk_file_launcher_set_always_ask (launcher, TRUE);
  gtk_file_launcher_launch (launcher, GTK_WINDOW (info->window), NULL, on_shared, NULL);
}

/* Choose event color (EventColorPickerDialog): Etar's palette for an account without one of its own, the event's
 * COLOR written to the whole series as saveEventColor writes the event row; "Set to default calendar color" takes
 * the event's own colour away */
static void
on_color_saved (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr(GError) error = NULL;

  if (!cal_store_save_finish (CAL_STORE (source), result, &error))
    g_warning ("colour not saved: %s", error->message);
}

static void
on_color_chosen (guint32 rgb, gpointer data)
{
  Info *info = data;
  const CalCalendar *calendar = cal_store_find_calendar (info->store, info->event->calendar);
  gboolean own = !calendar || rgb != calendar->color;
  CalEvent *edited;

  if (rgb == info->event->color && own == info->event->own_color)
    return;
  edited = cal_event_copy (info->event);
  edited->color = rgb;
  edited->own_color = own;
  cal_store_save (info->store, info->event, edited, CAL_SCOPE_ALL, on_color_saved, NULL);
  cal_event_unref (edited);
}

static void
on_change_color (gpointer data)
{
  Info *info = data;
  const CalCalendar *calendar = cal_store_find_calendar (info->store, info->event->calendar);
  int n_colors;
  const guint32 *colors = cal_color_picker_default_colors (&n_colors);

  cal_event_color_picker_show (info->window, colors, n_colors, info->event->color,
                               calendar ? calendar->color : info->event->color, on_color_chosen, info);
}

/* Email guests (QuickResponseActivity): a quick response (sorted, as Etar lists them) or "Write your own…", then
 * the mail app with it, as from a reminder's notification */
static void
on_email (GtkWidget *row, gpointer data)
{
  Info *info = data;
  const CalCalendar *calendar = cal_store_find_calendar (info->store, info->event->calendar);

  cal_alert_email_guests (info->window, cal_window_get_settings (info->window), info->event,
                          calendar ? calendar->email : NULL);
}

/* --- the guests: a card each for "Yes", "No", "Maybe" and "No response" with their counts. A guest's own photo from the
 * address book is left out: the app reads no contacts. */

static void
add_guest (GtkWidget *group, const CalAttendee *guest)
{
  GtkWidget *row = neo_row_new (group, NULL, NULL, guest->name ? guest->name : guest->email,
                                guest->name ? guest->email : NULL);
  GtkWidget *face = dialer_avatar_new (40);

  dialer_avatar_set (DIALER_AVATAR (face), guest->email, guest->name, NULL);
  neo_row_set_leading (row, face);
}

static void
fill_guests (Info *info)
{
  static const CalStatus groups[] = { CAL_STATUS_ACCEPTED, CAL_STATUS_DECLINED, CAL_STATUS_TENTATIVE, CAL_STATUS_NONE };
  const char *labels[] = { _("Yes"), _("No"), _("Maybe"), _("No response") };
  GtkWidget *child;

  while ((child = gtk_widget_get_first_child (info->guests)))
    gtk_box_remove (GTK_BOX (info->guests), child);
  for (guint g = 0; g < G_N_ELEMENTS (groups); g++)
    {
      GtkWidget *group = NULL;
      int count = 0;

      for (guint i = 0; i < info->event->attendees->len; i++)
        {
          const CalAttendee *guest = info->event->attendees->pdata[i];
          CalStatus status = guest->status;

          /* "No response" takes every guest who has not said yes, no or maybe */
          if (status != CAL_STATUS_ACCEPTED && status != CAL_STATUS_DECLINED && status != CAL_STATUS_TENTATIVE)
            status = CAL_STATUS_NONE;
          if (status != groups[g])
            continue;
          if (!group)
            group = neo_group_new (info->guests, labels[g]);
          add_guest (group, guest);
          count++;
        }
      if (group)
        {
          g_autofree char *text = g_strdup_printf ("%s (%d)", labels[g], count);

          gtk_label_set_label (GTK_LABEL (neo_group_get_title (group)), text);
        }
    }
}

/* --- the bar's actions: as many as there is room for (three on a phone held upright, five from 600 px), one fewer and
 * "More options" when the rest go into its menu */

typedef struct {
  const char *icon, *label;
  NeoMenuAction activate;
} Action;

static void
on_action (NeoPressable *button, Info *info)
{
  NeoMenuAction activate = g_object_get_data (G_OBJECT (button), "cal-activate");

  activate (info);
}

static void
on_more (NeoPressable *button, Info *info)
{
  const Action *rest = g_object_get_data (G_OBJECT (button), "cal-actions");
  int n_rest = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (button), "cal-n-actions"));
  NeoMenu *menu = neo_menu_new ();

  for (int i = 0; i < n_rest; i++)
    neo_menu_append (menu, rest[i].label, rest[i].activate, info);
  neo_menu_present (menu, GTK_WIDGET (button), NEO_MENU_END);
}

static void
add_action (Info *info, GtkWidget *button)
{
  gtk_box_append (GTK_BOX (neo_page_get_header (info->cards)), button);
  g_ptr_array_add (info->actions, button);
}

static int
max_action_buttons (Info *info)
{
  int width = gtk_widget_get_width (info->window), height = gtk_widget_get_height (info->window);

  if (width > 600 || MIN (width, height) > 600)
    return 5;
  if (width >= 500 || (width > 640 && height > 480) || (width > 480 && height > 640))
    return 4;
  return width >= 360 || width == 0 ? 3 : 2;
}

static void
update_actions (Info *info)
{
  const CalCalendar *calendar = cal_store_find_calendar (info->store, info->event->calendar);
  gboolean writable = !info->event->readonly;
  Action all[6], *rest;
  int n = 0, shown;

  if (info->event->minerva)
    {
      /* a task of the scheduler: changed or cancelled there, nothing else (no file, no colour of its own) */
      if (writable)
        {
          all[n++] = (Action) { "cal-edit-symbolic", _("Edit"), on_edit };
          all[n++] = (Action) { "cal-delete-symbolic", _("Delete"), on_delete };
        }
      goto minerva_actions;
    }
  if (writable && is_organizer (info->event, calendar))
    all[n++] = (Action) { "cal-edit-symbolic", _("Edit"), on_edit };
  if (writable)
    all[n++] = (Action) { "cal-delete-symbolic", _("Delete"), on_delete };
  all[n++] = (Action) { "cal-duplicate-symbolic", _("Duplicate"), on_duplicate };
  if (can_share ())
    all[n++] = (Action) { "cal-share-symbolic", _("Share"), on_share };
  all[n++] = (Action) { "cal-export-symbolic", _("Export event"), on_export };
  if (writable)
    all[n++] = (Action) { "cal-color-symbolic", _("Choose event color"), on_change_color };

minerva_actions:
  shown = max_action_buttons (info);
  if (n > shown)
    shown--;
  for (guint i = 0; i < info->actions->len; i++)
    gtk_box_remove (GTK_BOX (neo_page_get_header (info->cards)), info->actions->pdata[i]);
  g_ptr_array_set_size (info->actions, 0);
  for (int i = 0; i < n && i < shown; i++)
    {
      GtkWidget *button = cal_page_action (all[i].icon, all[i].label);

      g_object_set_data (G_OBJECT (button), "cal-activate", all[i].activate);
      g_signal_connect (button, "clicked", G_CALLBACK (on_action), info);
      add_action (info, button);
    }
  if (n > shown)
    {
      GtkWidget *more = cal_page_action ("cal-more-symbolic", _("More options"));

      rest = g_memdup2 (all + shown, sizeof (Action) * (n - shown));
      g_object_set_data_full (G_OBJECT (more), "cal-actions", rest, g_free);
      g_object_set_data (G_OBJECT (more), "cal-n-actions", GINT_TO_POINTER (n - shown));
      g_signal_connect (more, "clicked", G_CALLBACK (on_more), info);
      add_action (info, more);
    }
}

/* --- building it */

GtkWidget *
event_info_new (GtkWidget *window, CalEvent *event)
{
  Info *info = g_new0 (Info, 1);
  GtkWidget *page = cal_page_new (window);
  GtkWidget *content, *group;

  info->page = page;
  info->window = window;
  info->store = g_object_ref (cal_window_get_store (window));
  info->event = cal_event_ref (event);
  info->actions = g_ptr_array_new ();
  g_object_set_data_full (G_OBJECT (page), "cal-info", info, info_free);
  cal_page_set_back_handler (CAL_PAGE (page), on_back, info);
  content = cal_page_column (CAL_PAGE (page), NULL, &info->cards);

  /* when (the event's own colour beside it) and how it repeats, where, its address on the web */
  group = neo_group_new (content, NULL);
  info->when = neo_row_new (group, NULL, NULL, NULL, NULL);
  info->dot = cal_dot_new (0, TRUE);
  neo_row_set_leading (info->when, info->dot);
  info->where = neo_row_new (group, "cal-place-symbolic", "red", NULL, NULL);
  info->url = neo_row_new (group, "cal-link-symbolic", "blue", NULL, NULL);

  info->description_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_box_append (GTK_BOX (content), info->description_box);

  /* whose it is: the calendar, the organizer when another one, and a mail to who comes */
  info->people_group = group = neo_group_new (content, NULL);
  info->calendar = neo_row_new (group, "cal-calendar-symbolic", "green", NULL, C_("event", "Calendar"));
  info->organizer = neo_row_new (group, "cal-account-symbolic", "purple", NULL, _("Organizer"));
  info->email = neo_row_new (group, "cal-email-symbolic", "blue", NULL, NULL);
  neo_row_on_activate (info->email, on_email, info);

  info->guests = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_box_append (GTK_BOX (content), info->guests);
  info->reminders = cal_reminders_new (cal_window_get_settings (window));
  gtk_box_append (GTK_BOX (content), info->reminders);

  g_signal_connect (info->store, "changed", G_CALLBACK (on_store_changed), info);
  show_event (info);
  return page;
}
