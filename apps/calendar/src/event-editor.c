/* The event editor (event-editor.h; spec/calendar.md §7). */
#include "event-editor.h"
#include "cal-minerva.h"
#include "ns-mc.h"
#include "cal-color-picker.h"
#include "cal-date-picker.h"
#include "cal-dialogs.h"
#include "cal-format.h"
#include "cal-page.h"
#include "cal-prefs.h"
#include "cal-recurrence-picker.h"
#include "cal-reminders.h"
#include "cal-time-picker.h"
#include "cal-tz-picker.h"
#include "cal-window.h"

#include <glib/gi18n.h>
#include <neo.h>
#include <spongy-gtk.h>
#include <string.h>

typedef struct {
  GtkWidget *page, *window;
  CalStore *store;
  GSettings *settings;
  CalEvent *original;           /* the event changed, or NULL for a new one */
  CalScope scope;
  CalEvent *source;             /* what the fields started from (a copy for Duplicate and Import) */

  char *calendar;
  int start_day, end_day;       /* the dates shown: an all-day event's end is its last day */
  int start_minute, end_minute; /* the times shown, minutes into the day */
  gboolean all_day;
  char *rrule;
  char *tzid;                   /* the zone the times are in (the event's, else the app's) */
  gboolean tz_changed;          /* chosen in the picker: the event takes it */
  guint32 color;                /* the event's colour: its own when own_color, else its calendar's */
  gboolean own_color;

  GtkWidget *title, *guests, *location, *description, *url;     /* what is typed */
  GtkWidget *fields;            /* the card of the last four */
  GtkWidget *calendar_row, *calendar_dot, *color_button;
  CalPick *kind;                /* the Minerva calendar's: what the task is (minerva-config schedule ui kinds), or NULL */
  GtkWidget *all_day_switch, *all_day_row;
  GtkWidget *start_row, *start_time, *end_row, *end_time, *tz_row;
  GtkWidget *repeat_row, *reminders, *status_group;
  CalPick *availability, *access;
  gboolean saving;
} Editor;

static void
editor_free (gpointer data)
{
  Editor *editor = data;

  g_clear_pointer (&editor->original, cal_event_unref);
  g_clear_pointer (&editor->source, cal_event_unref);
  g_free (editor->calendar);
  g_free (editor->rrule);
  g_free (editor->tzid);
  g_object_unref (editor->store);
  g_object_unref (editor->settings);
  g_free (editor);
}

/* --- times: day numbers and minutes into the day, in the event's zone (EditEventView shows the times in
 * mTimezone; choosing another zone keeps them on the clock and moves the moment) */

static GTimeZone *
editor_zone (Editor *editor)
{
  GTimeZone *zone = editor->tzid ? g_time_zone_new_identifier (editor->tzid) : NULL;

  return zone ? zone : g_time_zone_new_local ();
}

static gint64
local_time (Editor *editor, int day, int minute)
{
  GDate date;
  g_autoptr(GTimeZone) zone = editor_zone (editor);
  g_autoptr(GDateTime) time = NULL;

  g_date_clear (&date, 1);
  g_date_set_julian (&date, day);
  time = g_date_time_new (zone, g_date_get_year (&date), g_date_get_month (&date), g_date_get_day (&date),
                          minute / 60, minute % 60, 0);
  return g_date_time_to_unix (time);
}

static void
split_time (Editor *editor, gint64 time, int *day, int *minute)
{
  g_autoptr(GTimeZone) zone = editor_zone (editor);
  g_autoptr(GDateTime) utc = g_date_time_new_from_unix_utc (time);
  g_autoptr(GDateTime) there = g_date_time_to_timezone (utc, zone);
  GDate date;

  g_date_clear (&date, 1);
  g_date_set_dmy (&date, g_date_time_get_day_of_month (there), g_date_time_get_month (there),
                  g_date_time_get_year (there));
  *day = (int) g_date_get_julian (&date);
  *minute = g_date_time_get_hour (there) * 60 + g_date_time_get_minute (there);
}

static gint64
start_time (Editor *editor)
{
  return editor->all_day ? cal_day_start (editor->start_day)
                         : local_time (editor, editor->start_day, editor->start_minute);
}

static gint64
end_time (Editor *editor)
{
  return editor->all_day ? cal_day_start (editor->end_day + 1)
                         : local_time (editor, editor->end_day, editor->end_minute);
}

static char *
format_minute (int minute)
{
  GDate date;
  g_autoptr(GDateTime) time = NULL;
  int today = cal_day_number (g_get_real_time () / G_USEC_PER_SEC);

  /* the clock time itself, whatever the zone */
  g_date_clear (&date, 1);
  g_date_set_julian (&date, today);
  time = g_date_time_new_local (g_date_get_year (&date), g_date_get_month (&date), g_date_get_day (&date),
                                minute / 60, minute % 60, 0);
  return cal_format_time (g_date_time_to_unix (time));
}

/* --- showing the values */

static void
set_button_text (GtkWidget *button, const char *text)
{
  gtk_label_set_label (GTK_LABEL (neo_pressable_get_child (NEO_PRESSABLE (button))), text);
}

/* a task of Minerva's scheduler: one due time, no end, no zone of its own (the scheduler's) */
static gboolean
is_minerva (Editor *editor)
{
  return g_strcmp0 (editor->calendar, CAL_MINERVA_CALENDAR) == 0;
}

static void
show_times (Editor *editor)
{
  g_autofree char *start_date = cal_format_editor_date (editor->start_day);
  g_autofree char *end_date = cal_format_editor_date (editor->end_day);
  g_autofree char *start = format_minute (editor->start_minute);
  g_autofree char *end = format_minute (editor->end_minute);
  g_autofree char *zone = NULL;

  neo_row_set_sub (editor->start_row, start_date);
  neo_row_set_sub (editor->end_row, end_date);
  set_button_text (editor->start_time, start);
  set_button_text (editor->end_time, end);
  gtk_widget_set_visible (editor->start_time, !editor->all_day);
  gtk_widget_set_visible (editor->end_time, !editor->all_day);
  gtk_widget_set_visible (editor->end_row, !is_minerva (editor));
  /* the time zone: hidden with All day (an all-day event has none) */
  zone = cal_tz_label (editor->tzid, start_time (editor));
  neo_row_set_sub (editor->tz_row, zone);
  gtk_widget_set_visible (editor->tz_row, !editor->all_day && !is_minerva (editor));
}

static void
show_repeat (Editor *editor)
{
  g_autofree char *text = editor->rrule ? cal_format_rrule (editor->rrule, start_time (editor)) : NULL;

  /* a rule without words is "Custom (can't customize on phone)" and cannot be tapped, as one the dialog cannot show
   * (canHandleRecurrenceRule); either stays as it is, made elsewhere */
  neo_row_set_sub (editor->repeat_row, text ? text : editor->rrule ? _("Custom (can't customize on phone)")
                                                                   : _("One-time event"));
  gtk_widget_set_sensitive (editor->repeat_row, !editor->rrule
                                                || (text && cal_recurrence_picker_can_handle (editor->rrule)));
}

/* The Minerva calendar takes what the scheduler does: a text, when, a repeat, and what kind of task it is; the
 * place, the guests, the zone, the reminders, the colour, availability and privacy are an EDS event's only */
static void
show_minerva (Editor *editor)
{
  gboolean minerva = is_minerva (editor);
  JsonObject *ui = cal_store_minerva_ui (editor->store);

  gtk_widget_set_visible (editor->fields, !minerva);
  gtk_widget_set_visible (editor->reminders, !minerva);
  gtk_widget_set_visible (editor->status_group, !minerva);
  gtk_widget_set_visible (editor->color_button, !minerva);
  if (editor->kind)
    gtk_widget_set_visible (cal_pick_get_row (editor->kind), minerva);
  /* a task is due at a time: All day off (its handler shows the times again) */
  if (minerva)
    gtk_switch_set_active (GTK_SWITCH (editor->all_day_switch), FALSE);
  gtk_widget_set_visible (editor->all_day_row, !minerva);
  show_times (editor);
  gtk_text_set_placeholder_text (GTK_TEXT (editor->title), minerva && ui ? ns_json_str (ui, "text_hint_prompt")
                                                                         : _("Event name"));
}

/* the account is said only when it adds something: a calendar named as its account ("Minerva") is its name alone */
static gboolean
has_own_account (const CalCalendar *calendar)
{
  return calendar->account && *calendar->account && g_strcmp0 (calendar->account, calendar->name) != 0;
}

static void
show_calendar (Editor *editor)
{
  const CalCalendar *calendar = cal_store_find_calendar (editor->store, editor->calendar);

  gtk_label_set_label (GTK_LABEL (neo_row_get_title (editor->calendar_row)), calendar ? calendar->name : "");
  neo_row_set_sub (editor->calendar_row, calendar && has_own_account (calendar) ? calendar->account : NULL);
  /* the event's colour when it has its own, else the calendar's */
  cal_dot_set (editor->calendar_dot, editor->own_color ? editor->color : calendar ? calendar->color : 0x3f51b5, TRUE);
  show_minerva (editor);
}

/* --- the values the user changed (EditEventFragment.isModelChanged) */

static char *
entry_text (GtkWidget *entry)
{
  return g_strstrip (g_strdup (gtk_editable_get_text (GTK_EDITABLE (entry))));
}

static char *
description_text (Editor *editor)
{
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (editor->description));
  GtkTextIter a, b;

  gtk_text_buffer_get_bounds (buffer, &a, &b);
  return g_strstrip (gtk_text_buffer_get_text (buffer, &a, &b, FALSE));
}

/* the guests typed (RecipientEditTextView's text): addresses split at commas, semicolons and spaces, each once */
static char **
typed_guests (Editor *editor)
{
  const char *text = gtk_editable_get_text (GTK_EDITABLE (editor->guests));
  g_auto(GStrv) parts = g_regex_split_simple ("[,;\\s]+", text, 0, 0);
  g_autoptr(GPtrArray) out = g_ptr_array_new ();

  for (char **p = parts; *p; p++)
    {
      gboolean seen = FALSE;

      if (!**p || !strchr (*p, '@'))
        continue;
      for (guint i = 0; i < out->len && !seen; i++)
        seen = g_ascii_strcasecmp (out->pdata[i], *p) == 0;
      if (!seen)
        g_ptr_array_add (out, g_strdup (*p));
    }
  g_ptr_array_add (out, NULL);
  return (char **) g_ptr_array_free (g_steal_pointer (&out), FALSE);
}

/* a guest the field lists: not the organizer, not the calendar's owner (EditEventHelper leaves both out) */
static gboolean
listed_guest (Editor *editor, const CalAttendee *guest)
{
  const CalCalendar *calendar = cal_store_find_calendar (editor->store, editor->calendar);

  return !guest->organizer
         && !(calendar && calendar->email && g_ascii_strcasecmp (guest->email, calendar->email) == 0);
}

static CalEvent *
edited_event (Editor *editor)
{
  CalEvent *event = cal_event_new ();
  CalEvent *source = editor->source;

  event->calendar = g_strdup (editor->calendar);
  event->uid = g_strdup (editor->original ? editor->original->uid : NULL);
  event->rid = g_strdup (editor->original ? editor->original->rid : NULL);
  event->title = entry_text (editor->title);
  event->location = entry_text (editor->location);
  event->description = description_text (editor);
  event->url = entry_text (editor->url);
  event->all_day = editor->all_day;
  event->start = start_time (editor);
  event->end = MAX (end_time (editor), event->start);
  /* a rule chosen here, or All day switched under one: its end of the kind the start now is (a rule left alone
   * keeps its text, as another client wrote it) */
  event->rrule = !source || source->all_day != editor->all_day || g_strcmp0 (source->rrule, editor->rrule) != 0
                 ? cal_recurrence_fit_until (editor->rrule, event->start, editor->all_day ? NULL : editor->tzid)
                 : g_strdup (editor->rrule);
  event->recurring = editor->rrule != NULL;
  event->color = editor->color;
  event->own_color = editor->own_color;
  /* the zone: the one chosen, else the event's own (a UTC or floating time stays so) */
  event->tzid = editor->all_day ? NULL : g_strdup (editor->tz_changed || !source ? editor->tzid : source->tzid);
  event->availability = cal_pick_get_selected (editor->availability) == 1 ? CAL_AVAILABILITY_FREE : CAL_AVAILABILITY_BUSY;
  event->access = (CalAccess) MAX (0, cal_pick_get_selected (editor->access));
  if (source)
    {
      event->organizer = g_strdup (source->organizer);
      event->self_status = source->self_status;
    }
  if (g_strcmp0 (editor->calendar, CAL_MINERVA_CALENDAR) == 0)
    {
      JsonArray *kinds = ns_json_arr (cal_store_minerva_ui (editor->store), "kinds");
      int k = editor->kind ? cal_pick_get_selected (editor->kind) : 0;

      event->minerva = source && source->minerva ? cal_minerva_info_copy (source->minerva)
                                                 : g_new0 (CalMinervaInfo, 1);
      if (kinds && k >= 0 && k < (int) json_array_get_length (kinds))
        {
          g_free (event->minerva->kind);
          event->minerva->kind = g_strdup (json_array_get_string_element (kinds, (guint) k));
        }
    }
  /* the guests: the organizer and the owner as they were, those still typed as they were (their answers kept),
   * the new ones not answered yet */
  {
    g_auto(GStrv) typed = typed_guests (editor);

    for (guint i = 0; source && i < source->attendees->len; i++)
      {
        const CalAttendee *guest = source->attendees->pdata[i];

        if (!listed_guest (editor, guest) || g_strv_contains ((const char *const *) typed, guest->email))
          g_ptr_array_add (event->attendees, cal_attendee_copy (guest));
      }
    for (char **t = typed; *t; t++)
      {
        gboolean known = FALSE;

        for (guint i = 0; i < event->attendees->len && !known; i++)
          known = g_ascii_strcasecmp (((CalAttendee *) event->attendees->pdata[i])->email, *t) == 0;
        if (!known)
          {
            CalAttendee *guest = g_new0 (CalAttendee, 1);

            guest->email = g_strdup (*t);
            guest->status = CAL_STATUS_INVITED;
            g_ptr_array_add (event->attendees, guest);
          }
      }
  }
  g_array_unref (event->reminders);
  event->reminders = cal_reminders_get (CAL_REMINDERS (editor->reminders));
  return event;
}

static gboolean
text_equal (const char *a, const char *b)
{
  return g_strcmp0 (a && *a ? a : NULL, b && *b ? b : NULL) == 0;
}

static gboolean
changed (Editor *editor)
{
  g_autoptr(CalEvent) now = edited_event (editor);
  CalEvent *before = editor->source;

  if (!before)
    {
      /* a new event: anything typed counts, the times and the default reminder do not */
      return (now->title && *now->title) || (now->location && *now->location)
             || (now->description && *now->description) || (now->url && *now->url) || now->attendees->len > 0;
    }
  if (now->own_color != before->own_color || (now->own_color && now->color != before->color)
      || now->availability != before->availability || now->access != before->access
      || g_strcmp0 (now->tzid, before->tzid) != 0 || now->attendees->len != before->attendees->len)
    return TRUE;
  for (guint i = 0; i < now->attendees->len; i++)
    if (g_ascii_strcasecmp (((CalAttendee *) now->attendees->pdata[i])->email,
                            ((CalAttendee *) before->attendees->pdata[i])->email) != 0)
      return TRUE;
  if (!text_equal (now->title, before->title) || !text_equal (now->location, before->location)
      || !text_equal (now->description, before->description) || !text_equal (now->url, before->url)
      || !text_equal (now->rrule, before->rrule) || now->all_day != before->all_day || now->start != before->start
      || now->end != before->end || g_strcmp0 (now->calendar, before->calendar) != 0)
    return TRUE;
  if (now->reminders->len != before->reminders->len)
    return TRUE;
  for (guint i = 0; i < now->reminders->len; i++)
    if (g_array_index (now->reminders, CalReminder, i).minutes
        != g_array_index (before->reminders, CalReminder, i).minutes)
      return TRUE;
  return FALSE;
}

/* --- Save and Back */

static void
on_saved (GObject *source, GAsyncResult *result, gpointer data)
{
  GtkWidget *window = data;
  g_autoptr(GError) error = NULL;

  if (!cal_store_save_finish (CAL_STORE (source), result, &error))
    {
      g_warning ("save: %s", error->message);
      neo_dialog_alert (window, _("The event was not saved."), error->message);
    }
  g_object_unref (window);
}

static void
done (Editor *editor)
{
  g_autoptr(CalEvent) edited = edited_event (editor);
  gboolean is_new = editor->original == NULL;

  /* EditEventFragment.onActionBarItemSelected: a new event with nothing in it is not made */
  if (is_new && !(edited->title && *edited->title) && !(edited->location && *edited->location)
      && !(edited->description && *edited->description) && edited->attendees->len == 0)
    {
      cal_window_toast (editor->window, _("Empty event not created."));
      cal_window_pop (editor->window);
      return;
    }
  if (!is_new && !changed (editor))
    {
      cal_window_pop (editor->window);
      return;
    }
  if (is_new)
    g_settings_set_string (editor->settings, "last-calendar", editor->calendar);
  cal_store_save (editor->store, editor->original, edited, editor->scope, on_saved, g_object_ref (editor->window));
  cal_window_toast (editor->window, is_new ? _("Event created.") : _("Event saved."));
  cal_window_pop (editor->window);
}

static void
on_done (NeoPressable *button, Editor *editor)
{
  done (editor);
}

static void
on_discard_answer (int index, gpointer data)
{
  Editor *editor = data;

  if (index == 0)
    cal_window_pop (editor->window);
  g_object_unref (editor->page);
}

/* Back: "Do you want to discard changes?" when something changed */
static gboolean
on_back (CalPage *page, gpointer data)
{
  Editor *editor = data;

  if (!changed (editor))
    return FALSE;
  cal_confirm_dialog (editor->page, _("Do you want to discard changes?"), _("Discard"), on_discard_answer,
                      g_object_ref (editor->page));
  return TRUE;
}

/* --- the calendar */

static void
on_calendar_chosen (int index, gpointer data)
{
  Editor *editor = data;
  g_autoptr(GPtrArray) writable = g_ptr_array_new ();
  GPtrArray *calendars = cal_store_get_calendars (editor->store);

  for (guint i = 0; i < calendars->len; i++)
    if (!((CalCalendar *) calendars->pdata[i])->readonly)
      g_ptr_array_add (writable, calendars->pdata[i]);
  if (index < 0 || index >= (int) writable->len)
    return;
  g_free (editor->calendar);
  editor->calendar = g_strdup (((CalCalendar *) writable->pdata[index])->uid);
  show_calendar (editor);
}

static void
on_calendar (GtkWidget *row, gpointer data)
{
  Editor *editor = data;
  GPtrArray *calendars = cal_store_get_calendars (editor->store);
  g_autoptr(GPtrArray) labels = g_ptr_array_new_with_free_func (g_free);
  int selected = -1;

  /* the writable calendars, as Etar's calendars spinner lists them (name, then account) */
  for (guint i = 0; i < calendars->len; i++)
    {
      CalCalendar *calendar = calendars->pdata[i];

      if (calendar->readonly)
        continue;
      if (g_strcmp0 (calendar->uid, editor->calendar) == 0)
        selected = (int) labels->len;
      g_ptr_array_add (labels, has_own_account (calendar)
                               ? g_strdup_printf ("%s (%s)", calendar->name, calendar->account)
                               : g_strdup (calendar->name));
    }
  cal_list_dialog (row, C_("event", "Calendar"), (const char *const *) labels->pdata, (int) labels->len, selected,
                   on_calendar_chosen, editor);
}

/* --- dates and times (EditEventView.DateListener, TimeListener) */

static void
on_all_day (GObject *object, GParamSpec *pspec, Editor *editor)
{
  gboolean all_day = gtk_switch_get_active (GTK_SWITCH (object));

  if (all_day == editor->all_day)
    return;
  editor->all_day = all_day;
  if (all_day)
    {
      /* an end at midnight is the day before's end */
      if (editor->end_minute == 0 && editor->end_day > editor->start_day)
        editor->end_day--;
    }
  else if (editor->end_minute == 0 && editor->end_day >= editor->start_day
           && !(editor->end_day == editor->start_day && editor->end_minute > editor->start_minute))
    {
      /* back to times: the end at midnight after the last day */
      if (editor->start_minute == 0)
        editor->end_day++;
    }
  if (editor->end_day < editor->start_day)
    editor->end_day = editor->start_day;
  show_times (editor);
}

static void
on_start_date (int day, gpointer data)
{
  Editor *editor = data;
  int shift = day - editor->start_day;

  /* the end keeps the duration */
  editor->start_day = day;
  editor->end_day += shift;
  show_times (editor);
  show_repeat (editor);
}

static void
on_end_date (int day, gpointer data)
{
  Editor *editor = data;

  /* an end before the start is the start's date */
  editor->end_day = MAX (day, editor->start_day);
  if (editor->end_day == editor->start_day && !editor->all_day && editor->end_minute < editor->start_minute)
    editor->end_minute = editor->start_minute;
  show_times (editor);
}

static void
on_start_minute (int hour, int minute, gpointer data)
{
  Editor *editor = data;
  gint64 duration = local_time (editor, editor->end_day, editor->end_minute)
                    - local_time (editor, editor->start_day, editor->start_minute);
  gint64 end;

  editor->start_minute = hour * 60 + minute;
  end = local_time (editor, editor->start_day, editor->start_minute) + duration;
  split_time (editor, end, &editor->end_day, &editor->end_minute);
  show_times (editor);
}

static void
on_end_minute (int hour, int minute, gpointer data)
{
  Editor *editor = data;

  editor->end_minute = hour * 60 + minute;
  /* an end time before the start on the same day: the next day */
  if (editor->end_day == editor->start_day && editor->end_minute < editor->start_minute)
    editor->end_day++;
  show_times (editor);
}

static int
week_start (Editor *editor)
{
  /* MaterialDatePicker starts the week on the locale's first day */
  return cal_week_start (-1);
}

/* EditEventView titles its date pickers "Go to…" as well (R.string.goto_date, :1681) */
static void
on_start_date_clicked (GtkWidget *row, gpointer data)
{
  Editor *editor = data;

  cal_date_picker_show (editor->page, _("Start date"), editor->start_day, week_start (editor), on_start_date,
                        editor);
}

static void
on_end_date_clicked (GtkWidget *row, gpointer data)
{
  Editor *editor = data;

  cal_date_picker_show (editor->page, _("End date"), editor->end_day, week_start (editor), on_end_date, editor);
}

static void
on_start_time_clicked (NeoPressable *button, Editor *editor)
{
  cal_time_picker_show (editor->page, editor->start_minute / 60, editor->start_minute % 60, on_start_minute, editor);
}

static void
on_end_time_clicked (NeoPressable *button, Editor *editor)
{
  cal_time_picker_show (editor->page, editor->end_minute / 60, editor->end_minute % 60, on_end_minute, editor);
}

/* --- repeat (RecurrencePickerDialog) */

static void
on_repeat_chosen (const char *rrule, gpointer data)
{
  Editor *editor = data;

  /* onRecurrenceSet: the rule, or none ("does not repeat") */
  g_free (editor->rrule);
  editor->rrule = g_strdup (rrule);
  show_repeat (editor);
}

static void
on_repeat (GtkWidget *row, gpointer data)
{
  Editor *editor = data;

  /* EditEventView.onClick: the start, its zone (an all-day event's dates have none) and the rule */
  cal_recurrence_picker_show (editor->page, editor->rrule, start_time (editor), editor->all_day ? NULL : editor->tzid,
                              on_repeat_chosen, editor);
}

/* --- building it */

/* the event's colour (change_color → EventColorPickerDialog): Etar's palette, as for an account without one of
 * its own; "Set to default calendar color" goes back to following the calendar */
static void
on_color_chosen (guint32 rgb, gpointer data)
{
  Editor *editor = data;
  const CalCalendar *calendar = cal_store_find_calendar (editor->store, editor->calendar);

  editor->color = rgb;
  editor->own_color = !calendar || rgb != calendar->color;
  show_calendar (editor);
}

static void
on_color (NeoPressable *button, Editor *editor)
{
  const CalCalendar *calendar = cal_store_find_calendar (editor->store, editor->calendar);
  guint32 calendar_color = calendar ? calendar->color : 0x3f51b5;
  int n_colors;
  const guint32 *colors = cal_color_picker_default_colors (&n_colors);

  cal_event_color_picker_show (editor->window, colors, n_colors, editor->own_color ? editor->color : calendar_color,
                               calendar_color, on_color_chosen, editor);
}

/* the time zone (TimeZonePickerDialog): the times stay on the clock, in the zone chosen */
static void
on_tz_chosen (const char *tzid, gpointer data)
{
  Editor *editor = data;

  if (!tzid || g_strcmp0 (tzid, editor->tzid) == 0)
    return;
  g_free (editor->tzid);
  editor->tzid = g_strdup (tzid);
  editor->tz_changed = TRUE;
  show_times (editor);
}

static void
on_tz (GtkWidget *row, gpointer data)
{
  Editor *editor = data;

  cal_tz_picker_show (editor->window, editor->tzid, start_time (editor), on_tz_chosen, editor);
}

static void
on_description_changed (GtkTextBuffer *buffer, GtkWidget *hint)
{
  gtk_widget_set_visible (hint, gtk_text_buffer_get_char_count (buffer) == 0);
}

/* a field for @hint in @card: its GtkText, or a GtkTextView for @lines that wrap */
static GtkWidget *
add_field (GtkWidget *card, const char *hint, const char *text, gboolean lines, GtkInputPurpose purpose)
{
  GtkWidget *field = gtk_overlay_new (), *input;

  gtk_widget_add_css_class (field, "neo-field");
  if (lines)
    {
      GtkWidget *placeholder = gtk_label_new (hint);
      GtkTextBuffer *buffer;

      input = gtk_text_view_new ();
      buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (input));
      gtk_text_view_set_wrap_mode (GTK_TEXT_VIEW (input), GTK_WRAP_WORD_CHAR);
      gtk_text_view_set_accepts_tab (GTK_TEXT_VIEW (input), FALSE);
      gtk_text_buffer_set_text (buffer, text ? text : "", -1);
      gtk_label_set_xalign (GTK_LABEL (placeholder), 0);
      gtk_widget_add_css_class (placeholder, "neo-hint");
      gtk_widget_set_can_target (placeholder, FALSE);
      gtk_overlay_set_child (GTK_OVERLAY (field), input);
      gtk_overlay_add_overlay (GTK_OVERLAY (field), placeholder);
      on_description_changed (buffer, placeholder);
      g_signal_connect (buffer, "changed", G_CALLBACK (on_description_changed), placeholder);
    }
  else
    {
      input = gtk_text_new ();
      gtk_text_set_placeholder_text (GTK_TEXT (input), hint);
      gtk_text_set_input_purpose (GTK_TEXT (input), purpose);
      gtk_editable_set_text (GTK_EDITABLE (input), text ? text : "");
      gtk_overlay_set_child (GTK_OVERLAY (field), input);
    }
  gtk_accessible_update_property (GTK_ACCESSIBLE (input), GTK_ACCESSIBLE_PROPERTY_LABEL, hint, -1);
  gtk_box_append (GTK_BOX (card), field);
  return input;
}

/* a card of fields */
static GtkWidget *
field_card (GtkWidget *content)
{
  GtkWidget *card = gtk_box_new (GTK_ORIENTATION_VERTICAL, 10);

  gtk_widget_add_css_class (card, "neo-card");
  gtk_widget_add_css_class (card, "neo-group");
  gtk_widget_add_css_class (card, "cal-fields");
  gtk_box_append (GTK_BOX (content), card);
  return card;
}

/* a date's row, a tap on it picks the date; its time is the button at the end (*@time) */
static GtkWidget *
date_row (GtkWidget *group, const char *name, const char *time_name, NeoRowActivate on_date, GCallback on_time,
          Editor *editor, GtkWidget **time)
{
  GtkWidget *row = neo_row_new (group, NULL, NULL, name, NULL);

  *time = neo_button_new (NULL, FALSE);
  gtk_widget_set_valign (*time, GTK_ALIGN_CENTER);
  gtk_accessible_update_property (GTK_ACCESSIBLE (*time), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, time_name, -1);
  g_signal_connect (*time, "clicked", on_time, editor);
  neo_row_add_suffix (row, *time);
  neo_row_on_activate (row, on_date, editor);
  return row;
}

/* the Minerva calendar's kind of task: a prompt to Minerva or a reminder (its texts from minerva-config) */
static CalPick *
kind_pick (Editor *editor, GtkWidget *group)
{
  JsonObject *ui = cal_store_minerva_ui (editor->store);
  JsonArray *kinds = ui ? ns_json_arr (ui, "kinds") : NULL;
  g_autoptr(GPtrArray) labels = g_ptr_array_new_with_free_func (g_free);
  int selected = 0;

  for (guint i = 0; kinds && i < json_array_get_length (kinds); i++)
    {
      const char *kind = json_array_get_string_element (kinds, i);
      g_autofree char *key = g_strdup_printf ("kind_%s", kind);

      g_ptr_array_add (labels, g_strdup (ns_json_str (ui, key)));
      if (editor->source && editor->source->minerva && g_strcmp0 (editor->source->minerva->kind, kind) == 0)
        selected = (int) i;
    }
  return labels->len ? cal_pick_new (group, "cal-notify-symbolic", "purple", _("Kind"),
                                     (const char *const *) labels->pdata, (int) labels->len, selected)
                     : NULL;
}

static void
build (Editor *editor)
{
  CalEvent *source = editor->source;
  GtkWidget *bar = cal_page_header (CAL_PAGE (editor->page), editor->original ? _("Edit event") : _("New event"));
  GtkWidget *content = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *scroll = spongy_scroll_view_new ();
  GtkWidget *save = neo_text_button_new (_("Save")), *group, *note;
  const char *availability[] = { _("Busy"), _("Available") };
  const char *access[] = { _("Default"), _("Confidential"), _("Private"), _("Public") };

  gtk_widget_set_valign (save, GTK_ALIGN_CENTER);
  g_signal_connect (save, "clicked", G_CALLBACK (on_done), editor);
  gtk_box_append (GTK_BOX (bar), save);
  gtk_widget_add_css_class (content, "neo-column");

  editor->title = add_field (field_card (content), _("Event name"), source ? source->title : NULL, FALSE,
                             GTK_INPUT_PURPOSE_FREE_FORM);

  /* the calendar: chosen for a new event; an existing one stays in its calendar. The colour beside it is the event's:
   * a writable calendar takes one (the editor only opens on one) */
  group = neo_group_new (content, NULL);
  editor->calendar_row = neo_row_new (group, NULL, NULL, NULL, NULL);
  editor->calendar_dot = cal_dot_new (0, TRUE);
  neo_row_set_leading (editor->calendar_row, editor->calendar_dot);
  editor->color_button = cal_page_action ("cal-color-symbolic", _("Choose event color"));
  gtk_widget_set_valign (editor->color_button, GTK_ALIGN_CENTER);
  g_signal_connect (editor->color_button, "clicked", G_CALLBACK (on_color), editor);
  neo_row_add_suffix (editor->calendar_row, editor->color_button);
  if (!editor->original)
    {
      gtk_accessible_update_property (GTK_ACCESSIBLE (editor->calendar_row), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                      C_("event", "Calendar"), -1);
      neo_row_on_activate (editor->calendar_row, on_calendar, editor);
    }
  editor->kind = kind_pick (editor, group);

  /* when */
  group = neo_group_new (content, NULL);
  editor->all_day_switch = neo_row_new_switch (group, _("All day"), NULL, editor->all_day, &editor->all_day_row);
  gtk_accessible_update_property (GTK_ACCESSIBLE (editor->all_day_switch), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  _("All day event"), -1);
  g_signal_connect (editor->all_day_switch, "notify::active", G_CALLBACK (on_all_day), editor);
  editor->start_row = date_row (group, _("Start date"), _("Start time"), on_start_date_clicked,
                                G_CALLBACK (on_start_time_clicked), editor, &editor->start_time);
  editor->end_row = date_row (group, _("End date"), _("End time"), on_end_date_clicked,
                              G_CALLBACK (on_end_time_clicked), editor, &editor->end_time);
  editor->tz_row = neo_row_new (group, NULL, NULL, _("Time zone"), NULL);
  neo_row_on_activate (editor->tz_row, on_tz, editor);
  /* repeat: not for one occurrence of a series (it is an exception, it repeats nothing) */
  editor->repeat_row = neo_row_new (group, NULL, NULL, _("Repeat event"), NULL);
  neo_row_on_activate (editor->repeat_row, on_repeat, editor);
  gtk_widget_set_visible (editor->repeat_row, !(editor->original && editor->scope == CAL_SCOPE_THIS
                                                && editor->original->recurring));

  /* where, what, who. Nothing invites the guests: they go in with SCHEDULE-AGENT=CLIENT and no ORGANIZER, so no server
   * mails them either, and the line under the field says so. */
  editor->fields = field_card (content);
  editor->location = add_field (editor->fields, _("Location"), source ? source->location : NULL, FALSE,
                                GTK_INPUT_PURPOSE_FREE_FORM);
  editor->description = add_field (editor->fields, _("Description"), source ? source->description : NULL, TRUE,
                                   GTK_INPUT_PURPOSE_FREE_FORM);
  editor->url = add_field (editor->fields, _("URL"), source ? source->url : NULL, FALSE, GTK_INPUT_PURPOSE_URL);
  {
    g_autoptr(GString) text = g_string_new (NULL);

    for (guint i = 0; source && i < source->attendees->len; i++)
      {
        const CalAttendee *guest = source->attendees->pdata[i];

        if (listed_guest (editor, guest))
          g_string_append_printf (text, "%s%s", text->len ? ", " : "", guest->email);
      }
    editor->guests = add_field (editor->fields, _("Guests"), text->str, FALSE, GTK_INPUT_PURPOSE_EMAIL);
  }
  note = gtk_label_new (_("Guests are not sent an invitation"));
  gtk_label_set_xalign (GTK_LABEL (note), 0);
  gtk_label_set_wrap (GTK_LABEL (note), TRUE);
  gtk_widget_add_css_class (note, "neo-row-sub");
  gtk_widget_add_css_class (note, "cal-field-note");
  gtk_box_append (GTK_BOX (editor->fields), note);

  editor->reminders = cal_reminders_new (editor->settings);
  gtk_box_append (GTK_BOX (content), editor->reminders);

  /* Show me as (TRANSP): Tentative is left out, iCalendar having only these two. Privacy is CLASS. */
  group = editor->status_group = neo_group_new (content, NULL);
  editor->availability = cal_pick_new (group, "cal-business-symbolic", "green", _("Show me as"), availability,
                                       G_N_ELEMENTS (availability),
                                       source && source->availability == CAL_AVAILABILITY_FREE ? 1 : 0);
  editor->access = cal_pick_new (group, "cal-lock-symbolic", "grey", _("Privacy"), access, G_N_ELEMENTS (access),
                                 source ? (int) source->access : 0);

  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroll), content);
  gtk_widget_set_vexpand (scroll, TRUE);
  gtk_box_append (GTK_BOX (editor->page), scroll);
}

/* the cursor at the title's end, nothing selected (an EditText's focus selects nothing; GtkText's selects all) */
static void
focus_title (GtkWidget *title)
{
  gtk_widget_grab_focus (title);
  gtk_editable_set_position (GTK_EDITABLE (title), -1);
}

static GtkWidget *
editor_page (GtkWidget *window, CalEvent *original, CalEvent *source, gint64 start, gboolean all_day,
             CalScope scope)
{
  Editor *editor = g_new0 (Editor, 1);
  GtkWidget *page = cal_page_new (window);
  GSettings *settings = cal_window_get_settings (window);

  editor->page = page;
  editor->window = window;
  editor->store = g_object_ref (cal_window_get_store (window));
  editor->settings = g_object_ref (settings);
  editor->original = original ? cal_event_ref (original) : NULL;
  editor->source = source ? cal_event_ref (source) : NULL;
  editor->scope = scope;
  g_object_set_data_full (G_OBJECT (page), "cal-editor", editor, editor_free);
  cal_page_set_back_handler (CAL_PAGE (page), on_back, editor);

  /* the zone: the event's, else the app's (the home time zone when it is used: Utils.getTimeZone) */
  if (source && source->tzid && !source->all_day)
    editor->tzid = g_strdup (source->tzid);
  else if (g_settings_get_boolean (settings, "home-tz-enabled"))
    {
      g_autofree char *home = g_settings_get_string (settings, "home-tz");

      editor->tzid = g_strdup (*home ? home : cal_phone_zone ());
    }
  else
    editor->tzid = g_strdup (cal_phone_zone ());
  if (source)
    {
      editor->color = source->color;
      editor->own_color = source->own_color;
    }
  if (source)
    {
      const CalCalendar *calendar = cal_store_find_calendar (editor->store, source->calendar);

      editor->all_day = source->all_day;
      split_time (editor, source->start, &editor->start_day, &editor->start_minute);
      split_time (editor, source->end, &editor->end_day, &editor->end_minute);
      if (source->all_day)
        editor->end_day = MAX (editor->start_day, cal_event_last_day (source));
      editor->rrule = g_strdup (source->rrule);
      /* a copy goes to a calendar it can be written to */
      editor->calendar = g_strdup (calendar && (!calendar->readonly || original) ? calendar->uid : NULL);
    }
  else
    {
      /* resetToDefaultDuration: the default length from the start */
      gint64 end = start + (all_day ? 24 * 3600 : g_settings_get_int (settings, "default-event-duration") * 60);

      editor->all_day = all_day;
      split_time (editor, start, &editor->start_day, &editor->start_minute);
      split_time (editor, end, &editor->end_day, &editor->end_minute);
      if (all_day)
        editor->end_day = editor->start_day;
    }
  if (!editor->calendar)
    {
      g_autofree char *last = g_settings_get_string (settings, "last-calendar");
      const CalCalendar *calendar = cal_store_default_calendar (editor->store, last);

      editor->calendar = g_strdup (calendar ? calendar->uid : NULL);
    }

  build (editor);
  if (source)
    cal_reminders_set (CAL_REMINDERS (editor->reminders), source->reminders);
  else
    {
      /* a new event: one reminder at the default time ("None" is −1) */
      int minutes = g_settings_get_int (settings, "default-reminder");

      if (minutes >= 0)
        {
          g_autoptr(GArray) reminders = g_array_new (FALSE, FALSE, sizeof (CalReminder));
          CalReminder reminder = { minutes, CAL_METHOD_NOTIFICATION };

          g_array_append_val (reminders, reminder);
          cal_reminders_set (CAL_REMINDERS (editor->reminders), reminders);
        }
    }
  show_calendar (editor);
  show_times (editor);
  show_repeat (editor);
  /* Etar focuses the title of a new event only (an existing one opens with nothing focused: cal_window_push) */
  if (!original)
    g_signal_connect_object (page, "map", G_CALLBACK (focus_title), editor->title, G_CONNECT_SWAPPED);
  return page;
}

/* --- entry points */

typedef struct {
  GtkWidget *window, *placeholder;
  CalEvent *event;
} Which;

static void
on_which (int index, gpointer data)
{
  Which *which = data;
  /* EditEventFragment: modify_event, modify_all_following, modify_all */
  CalScope scopes[] = { CAL_SCOPE_THIS, CAL_SCOPE_THIS_AND_FUTURE, CAL_SCOPE_ALL };
  GtkWidget *window = which->window;

  /* the editor stood behind the question: Cancel closes it, a choice fills it in */
  cal_window_pop (window);
  if (index >= 0)
    cal_window_push (window, editor_page (window, which->event, which->event, which->event->start,
                                          which->event->all_day, scopes[index]));
  cal_event_unref (which->event);
  g_object_unref (which->placeholder);
  g_free (which);
}

static GtkWidget *
ask_which (GtkWidget *window, CalEvent *event)
{
  static const char *labels[] = { N_("Change only this event"), N_("Change this and all future events"),
                                  N_("Change all events in the series") };
  const char *translated[] = { _(labels[0]), _(labels[1]), _(labels[2]) };
  Which *which = g_new0 (Which, 1);
  GtkWidget *placeholder = cal_page_new (window);

  /* displayEditWhichDialog: asked before the editor shows anything */
  which->window = window;
  which->placeholder = g_object_ref (placeholder);
  which->event = cal_event_ref (event);
  cal_choice_dialog (window, _("Details"), translated, 3, on_which, which);
  return placeholder;
}

GtkWidget *
event_editor_new (GtkWidget *window, CalEvent *event, gint64 start, gboolean all_day, gboolean duplicate)
{
  if (!event)
    return editor_page (window, NULL, NULL, start, all_day, CAL_SCOPE_ALL);
  if (duplicate)
    return editor_page (window, NULL, event, event->start, event->all_day, CAL_SCOPE_ALL);
  /* a Minerva task is one task, whatever due time was opened: no "this or all" */
  if (event->recurring && !event->minerva)
    return ask_which (window, event);
  return editor_page (window, event, event, event->start, event->all_day, CAL_SCOPE_ALL);
}

void
event_editor_import (GtkWidget *window, GFile *file)
{
  g_autoptr(GError) error = NULL;
  g_autofree char *contents = NULL;
  g_autoptr(ICalComponent) root = NULL;
  ICalComponent *vevent = NULL;
  CalCalendar dummy = { NULL, NULL, NULL, 0x3f51b5, FALSE, TRUE, TRUE };

  if (!g_file_load_contents (file, NULL, &contents, NULL, NULL, &error))
    {
      neo_dialog_alert (window, _("The file could not be read."), error->message);
      return;
    }
  root = i_cal_parser_parse_string (contents);
  if (root && i_cal_component_isa (root) == I_CAL_VEVENT_COMPONENT)
    vevent = g_object_ref (root);
  else if (root)
    vevent = i_cal_component_get_first_component (root, I_CAL_VEVENT_COMPONENT);
  if (!vevent)
    {
      /* ImportActivity's "no events" */
      neo_dialog_alert (window, _("Invalid iCalendar file"), NULL);
      return;
    }
  {
    g_autoptr(ECalComponent) comp = e_cal_component_new_from_icalcomponent (vevent);
    ECalComponentDateTime *dtstart = comp ? e_cal_component_get_dtstart (comp) : NULL;
    ECalComponentDateTime *dtend = comp ? e_cal_component_get_dtend (comp) : NULL;
    g_autoptr(CalEvent) event = NULL;

    if (!dtstart)
      {
        g_clear_pointer (&dtend, e_cal_component_datetime_free);
        neo_dialog_alert (window, _("Invalid iCalendar file"), NULL);
        return;
      }
    event = cal_event_from_component (comp, &dummy, e_cal_component_datetime_get_value (dtstart),
                                      dtend ? e_cal_component_datetime_get_value (dtend)
                                            : e_cal_component_datetime_get_value (dtstart));
    e_cal_component_datetime_free (dtstart);
    g_clear_pointer (&dtend, e_cal_component_datetime_free);
    /* a new event in the default calendar, with the file's contents */
    g_clear_pointer (&event->calendar, g_free);
    cal_window_push (window, editor_page (window, NULL, event, event->start, event->all_day, CAL_SCOPE_ALL));
  }
}
