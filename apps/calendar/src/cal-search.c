/* Search (cal-search.h): a page over the views, the search field in place of its bar.
 *
 *  - While one types it lists the searches made before (the "search-history" key), newest first, those containing the
 *    text typed.
 *  - Submitting, or tapping one of them, shows an agenda of the matching events from the shown calendars; the field
 *    tapped again brings the searches back over it.
 *  - The match is CalendarProvider2's instance search: the query cut into words (or "quoted phrases"), every word
 *    found in the title, the description, the place, or a guest's address or name. */
#include "cal-search.h"
#include "agenda-view.h"
#include "cal-model.h"
#include "cal-page.h"
#include "cal-settings.h"
#include "cal-store.h"
#include "cal-window.h"

#include <glib/gi18n.h>
#include <neo.h>
#include <spongy-gtk.h>

#define MAX_HISTORY 250         /* SearchRecentSuggestions.MAX_HISTORY_COUNT */

/* --- the history (SearchRecentSuggestions): newest first, each query once, 250 at most */

static void
history_save (GSettings *settings, const char *query)
{
  g_auto(GStrv) old = g_settings_get_strv (settings, "search-history");
  g_autoptr(GStrvBuilder) builder = g_strv_builder_new ();
  g_auto(GStrv) history = NULL;
  int n = 1;

  g_strv_builder_add (builder, query);
  for (int i = 0; old[i] && n < MAX_HISTORY; i++)
    if (g_strcmp0 (old[i], query) != 0)
      {
        g_strv_builder_add (builder, old[i]);
        n++;
      }
  history = g_strv_builder_end (builder);
  g_settings_set_strv (settings, "search-history", (const char *const *) history);
}

/* --- the match (CalendarProvider2.tokenizeSearchQuery and constructSearchWhere) */

static GPtrArray *
tokenize (const char *query)
{
  static GRegex *pattern;
  GPtrArray *tokens = g_ptr_array_new_with_free_func (g_free);
  g_autoptr(GMatchInfo) match = NULL;

  if (!pattern)
    pattern = g_regex_new ("[^\\s\"'.?!,]+|\"([^\"]*)\"", G_REGEX_OPTIMIZE, 0, NULL);
  g_regex_match (pattern, query, 0, &match);
  for (; g_match_info_matches (match); g_match_info_next (match, NULL))
    {
      g_autofree char *quoted = g_match_info_fetch (match, 1);
      g_autofree char *token = quoted && *quoted ? g_steal_pointer (&quoted) : g_match_info_fetch (match, 0);

      /* a quoted "" is a token of nothing, which every event matches (LIKE '%%') */
      if (token[0] == '"')
        token[0] = '\0';
      g_ptr_array_add (tokens, g_utf8_casefold (token, -1));
    }
  return tokens;
}

static gboolean
contains (const char *haystack, const char *token)
{
  g_autofree char *folded = NULL;

  if (!haystack)
    return !*token;
  folded = g_utf8_casefold (haystack, -1);
  return strstr (folded, token) != NULL;
}

/* every token in a column: title, description, place, or a guest's address or name (the organizer is one of them,
 * as Etar's Attendees rows have it) */
static gboolean
event_matches (const CalEvent *event, GPtrArray *tokens)
{
  for (guint t = 0; t < tokens->len; t++)
    {
      const char *token = tokens->pdata[t];
      gboolean found = contains (event->title, token) || contains (event->description, token)
                       || contains (event->location, token);

      for (guint i = 0; !found && event->attendees && i < event->attendees->len; i++)
        {
          const CalAttendee *attendee = event->attendees->pdata[i];

          found = contains (attendee->email, token) || contains (attendee->name, token);
        }
      if (!found)
        return FALSE;
    }
  return TRUE;
}

/* --- the page */

typedef struct {
  GtkWidget *window;
  GSettings *settings;
  CalStore *store;
  GtkWidget *text;                      /* the field */
  GtkWidget *views;                     /* GtkStack: the searches made before, the agenda of what was found */
  GtkWidget *history, *found, *agenda, *none;     /* found: the agenda, or that there is nothing */
  gboolean quiet;                       /* the page sets the text itself: the searches stay away */
  GCancellable *query;
  char *query_text;                     /* what the agenda shows; NULL before the first search */
  int day;
} Search;

static void
search_free (gpointer data)
{
  Search *search = data;

  g_signal_handlers_disconnect_by_data (search->store, search);
  g_object_unref (search->store);
  if (search->query)
    {
      g_cancellable_cancel (search->query);
      g_object_unref (search->query);
    }
  g_free (search->query_text);
  g_free (search);
}

static void
on_results (GPtrArray *events, gpointer data)
{
  Search *search = data;
  g_autoptr(GPtrArray) tokens = NULL;
  gboolean hide_declined;

  if (!events)
    return;             /* cancelled (perhaps with the page gone): a newer query is on its way */
  tokens = tokenize (search->query_text);
  hide_declined = g_settings_get_boolean (search->settings, "hide-declined");
  for (guint i = events->len; i-- > 0;)
    {
      CalEvent *event = events->pdata[i];

      if ((hide_declined && event->self_status == CAL_STATUS_DECLINED) || !event_matches (event, tokens))
        g_ptr_array_remove_index (events, i);
    }
  /* the agenda stays laid out under it: it asks for more days until there are none */
  gtk_widget_set_visible (search->none, !events->len);
  gtk_widget_set_opacity (search->agenda, events->len ? 1 : 0);
  cal_agenda_view_set_events (CAL_AGENDA_VIEW (search->agenda), events);
}

/* the days the agenda holds, in the shown calendars */
static void
run_query (Search *search)
{
  int first, last;

  if (!search->query_text)
    return;
  cal_agenda_view_get_range (CAL_AGENDA_VIEW (search->agenda), &first, &last);
  if (search->query)
    {
      g_cancellable_cancel (search->query);
      g_object_unref (search->query);
    }
  search->query = g_cancellable_new ();
  cal_store_query (search->store, cal_day_start (first), cal_day_start (last + 1), search->query, on_results, search);
}

static void
on_range_changed (CalAgendaView *agenda, Search *search)
{
  run_query (search);
}

static void
on_store_changed (CalStore *store, Search *search)
{
  run_query (search);
}

static void
on_event_activated (CalAgendaView *agenda, CalEvent *event, Search *search)
{
  cal_window_show_event (search->window, event);
}

static int
today (void)
{
  return cal_day_number (g_get_real_time () / G_USEC_PER_SEC);
}

/* the query into the history, into the field (unfocused), and the agenda searched from the day it was last sent to */
static void
submit (Search *search, const char *query)
{
  g_autofree char *copy = g_strdup (query);

  history_save (search->settings, copy);
  g_free (search->query_text);
  search->query_text = g_steal_pointer (&copy);
  search->quiet = TRUE;
  gtk_editable_set_text (GTK_EDITABLE (search->text), search->query_text);
  gtk_window_set_focus (GTK_WINDOW (search->window), NULL);
  search->quiet = FALSE;
  gtk_stack_set_visible_child (GTK_STACK (search->views), search->found);
  cal_agenda_view_go_to (CAL_AGENDA_VIEW (search->agenda), search->day);
  run_query (search);
}

/* --- the searches made before */

static const char *
row_query (GtkWidget *row)
{
  return gtk_label_get_label (GTK_LABEL (neo_row_get_title (row)));
}

static void
on_history (GtkWidget *row, gpointer data)
{
  submit (data, row_query (row));
}

/* the arrow: the search into the field, to change it */
static void
on_refine (NeoPressable *button, Search *search)
{
  g_autofree char *query = g_strdup (row_query (gtk_widget_get_ancestor (GTK_WIDGET (button), GTK_TYPE_LIST_BOX_ROW)));

  gtk_editable_set_text (GTK_EDITABLE (search->text), query);
  gtk_widget_grab_focus (search->text);
  gtk_editable_set_position (GTK_EDITABLE (search->text), -1);
}

static void
show_history (Search *search)
{
  g_auto(GStrv) history = g_settings_get_strv (search->settings, "search-history");
  g_autofree char *needle = g_utf8_casefold (gtk_editable_get_text (GTK_EDITABLE (search->text)), -1);
  GtkWidget *group = NULL, *child;

  while ((child = gtk_widget_get_first_child (search->history)))
    gtk_box_remove (GTK_BOX (search->history), child);
  for (int i = 0; history[i]; i++)
    if (!*needle || contains (history[i], needle))
      {
        GtkWidget *refine = cal_page_action ("cal-refine-symbolic", _("Edit query")), *row;

        if (!group)
          group = neo_group_new (search->history, NULL);
        row = neo_row_new (group, "cal-history-symbolic", "grey", history[i], NULL);
        g_signal_connect (refine, "clicked", G_CALLBACK (on_refine), search);
        neo_row_add_suffix (row, refine);
        neo_row_on_activate (row, on_history, search);
      }
  gtk_stack_set_visible_child_name (GTK_STACK (search->views), "history");
}

static void
on_text_changed (GtkEditable *text, Search *search)
{
  if (!search->quiet)
    show_history (search);
}

static void
on_focus_enter (GtkEventControllerFocus *focus, Search *search)
{
  if (!search->quiet)
    show_history (search);
}

static void
on_activate (GtkText *text, Search *search)
{
  g_autofree char *trimmed = g_strstrip (g_strdup (gtk_editable_get_text (GTK_EDITABLE (text))));

  if (*trimmed)
    submit (search, gtk_editable_get_text (GTK_EDITABLE (text)));
}

/* --- the ⋮ */

static void
on_today (gpointer data)
{
  Search *search = data;

  search->day = today ();
  cal_agenda_view_go_to (CAL_AGENDA_VIEW (search->agenda), search->day);
  run_query (search);
}

static void
on_settings (gpointer data)
{
  Search *search = data;

  cal_window_push (search->window, cal_settings_page_new (search->window));
}

static void
on_more (NeoPressable *button, Search *search)
{
  NeoMenu *menu = neo_menu_new ();

  neo_menu_append (menu, _("Today"), search->query_text ? on_today : NULL, search);
  neo_menu_append (menu, _("Settings"), on_settings, search);
  neo_menu_present (menu, GTK_WIDGET (button), NEO_MENU_END);
}

static void
on_back_clicked (NeoPressable *button, CalPage *page)
{
  cal_page_back (page);
}

/* Back: from the searches over what was found to it, else home */
static gboolean
on_back (CalPage *page, gpointer data)
{
  Search *search = data;

  if (!search->query_text || gtk_stack_get_visible_child (GTK_STACK (search->views)) == search->found)
    return FALSE;
  search->quiet = TRUE;
  gtk_editable_set_text (GTK_EDITABLE (search->text), search->query_text);
  gtk_window_set_focus (GTK_WINDOW (search->window), NULL);
  search->quiet = FALSE;
  gtk_stack_set_visible_child (GTK_STACK (search->views), search->found);
  return TRUE;
}

void
cal_search_open (GtkWidget *window)
{
  Search *search = g_new0 (Search, 1);
  GtkWidget *page = cal_page_new (window), *bar = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *field, *more = cal_page_action ("cal-more-symbolic", _("More options")), *scroll;
  GtkEventController *focus = gtk_event_controller_focus_new ();

  search->window = window;
  search->settings = cal_window_get_settings (window);
  search->store = g_object_ref (cal_window_get_store (window));
  search->day = today ();
  g_object_set_data_full (G_OBJECT (page), "cal-search", search, search_free);
  cal_page_set_back_handler (CAL_PAGE (page), on_back, search);

  field = neo_search_new (_("Search"), G_CALLBACK (on_back_clicked), page, &search->text);
  gtk_text_set_input_hints (GTK_TEXT (search->text), GTK_INPUT_HINT_NO_SPELLCHECK);
  gtk_accessible_update_property (GTK_ACCESSIBLE (search->text), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Search query"),
                                  -1);
  g_signal_connect (search->text, "changed", G_CALLBACK (on_text_changed), search);
  g_signal_connect (search->text, "activate", G_CALLBACK (on_activate), search);
  g_signal_connect (focus, "enter", G_CALLBACK (on_focus_enter), search);
  gtk_widget_add_controller (search->text, focus);
  g_signal_connect (more, "clicked", G_CALLBACK (on_more), search);
  gtk_widget_set_valign (more, GTK_ALIGN_CENTER);
  gtk_widget_set_hexpand (field, TRUE);
  gtk_widget_add_css_class (bar, "cal-search-bar");
  gtk_box_append (GTK_BOX (bar), field);
  gtk_box_append (GTK_BOX (bar), more);
  gtk_box_append (GTK_BOX (page), bar);

  search->history = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (search->history, "neo-column");
  scroll = spongy_scroll_view_new ();
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroll), search->history);
  search->agenda = cal_agenda_view_new ();
  g_signal_connect (search->agenda, "range-changed", G_CALLBACK (on_range_changed), search);
  g_signal_connect (search->agenda, "event-activated", G_CALLBACK (on_event_activated), search);
  search->views = gtk_stack_new ();
  gtk_widget_set_vexpand (search->views, TRUE);
  gtk_stack_add_named (GTK_STACK (search->views), scroll, "history");
  search->none = neo_empty_new ("cal-calendar-symbolic", _("No results found"), NULL, NULL, NULL);
  gtk_widget_set_visible (search->none, FALSE);
  search->found = gtk_overlay_new ();
  gtk_overlay_set_child (GTK_OVERLAY (search->found), search->agenda);
  gtk_overlay_add_overlay (GTK_OVERLAY (search->found), search->none);
  gtk_stack_add_named (GTK_STACK (search->views), search->found, "found");
  gtk_box_append (GTK_BOX (page), search->views);
  show_history (search);

  g_signal_connect (search->store, "changed", G_CALLBACK (on_store_changed), search);
  g_signal_connect (search->store, "calendars-changed", G_CALLBACK (on_store_changed), search);
  cal_window_push (window, page);
  gtk_widget_grab_focus (search->text);
}
