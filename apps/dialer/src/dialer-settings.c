/* Settings: see dialer-settings.h. The pages and rows are libneo's (neo-parts.h).
 *
 * Left out of the top list, and why:
 *   Quick responses      the incoming call's "Reply" sends a text message: the phone has no messages app yet
 *   Phone number lookup  Lineage's lookup providers are web services this phone has no client for
 *   Calling accounts     Telecom's page for SIP and other accounts: calls here only go over the modem
 *   Voicemail            its rows open Telecom's and the carrier's pages; the phone has no visual voicemail
 *   Accessibility        TTY mode: the modem's TTY setting, which ModemManager does not reach
 * In Sounds and vibration, "Enable Do Not Disturb during calls" and Call recording are left out too: the phone has
 * no do-not-disturb to turn on, and nothing records calls. */
#include "dialer-settings.h"
#include "blocked-numbers.h"
#include "calls-client.h"
#include "phone-number.h"
#include "ringer.h"

#include <glib/gi18n.h>
#include <neo.h>
#include <spongy-gtk.h>
#include <string.h>

#define RINGTONES_DIR   "sounds/android/ringtones"
#define DEFAULT_TITLE   "Orion" /* LineageOS's ro.config.ringtone (ringer.c) */
#define DEFAULT_FILE    RINGTONES_DIR "/" DEFAULT_TITLE ".ogg"

/* ---- the screen ---------------------------------------------------------------------------------------------- */

struct _DialerSettings
{
  GtkWidget parent;
  GSettings *settings;
  GtkWidget *stack;
  GPtrArray *levels;            /* the pages: the top list, then those opened from it */
  GtkWidget *sort_row, *format_row, *ringtone_row;
};

G_DEFINE_FINAL_TYPE (DialerSettings, dialer_settings, GTK_TYPE_WIDGET)

enum { CLOSED, N_SIGNALS };
static guint signals[N_SIGNALS];

/* a page opened over the one shown */
static void
push_page (DialerSettings *self, GtkWidget *page)
{
  g_ptr_array_add (self->levels, page);
  gtk_stack_add_child (GTK_STACK (self->stack), page);
  gtk_stack_set_visible_child (GTK_STACK (self->stack), page);
}

/* Back pops the page; on the top list the screen goes */
static void
go_back (DialerSettings *self)
{
  GtkWidget *gone;

  if (self->levels->len <= 1)
    {
      g_signal_emit (self, signals[CLOSED], 0);
      return;
    }
  gone = g_ptr_array_steal_index (self->levels, self->levels->len - 1);
  gtk_stack_set_visible_child (GTK_STACK (self->stack), self->levels->pdata[self->levels->len - 1]);
  /* the ringtone picker's preview stops with it */
  if (g_object_get_data (G_OBJECT (gone), "previews"))
    calls_client_preview_ringtone (calls_client_get (), NULL);
  gtk_stack_remove (GTK_STACK (self->stack), gone);
}

static void
on_back (GtkWidget *button, DialerSettings *self)
{
  go_back (self);
}

static gboolean
on_key (GtkEventControllerKey *keys, guint keyval, guint keycode, GdkModifierType state, DialerSettings *self)
{
  if (keyval != GDK_KEY_Escape && keyval != GDK_KEY_Back)
    return FALSE;
  go_back (self);
  return TRUE;
}

/* ---- rows ---------------------------------------------------------------------------------------------------- */

static GtkWidget *
page_new (DialerSettings *self, const char *title, GtkWidget **content)
{
  return neo_page_new (title, G_CALLBACK (on_back), self, content);
}

static void
on_switched (GObject *sw, GParamSpec *pspec, gpointer data)
{
  DialerSettings *self = data;

  g_settings_set_boolean (self->settings, g_object_get_data (sw, "key"), gtk_switch_get_active (GTK_SWITCH (sw)));
}

/* a switch on a boolean key; a tap anywhere on the row turns it */
static void
add_switch_row (DialerSettings *self, GtkWidget *group, const char *title, const char *key)
{
  GtkWidget *sw = neo_row_new_switch (group, title, NULL, g_settings_get_boolean (self->settings, key), NULL);

  g_object_set_data (G_OBJECT (sw), "key", (gpointer) key);
  g_signal_connect (sw, "notify::active", G_CALLBACK (on_switched), self);
}

/* ---- a choice's dialog: its entries, a check on the one chosen, and Cancel ------------------------------------ */

typedef void (*ChoiceFunc) (DialerSettings *self, int index);

typedef struct
{
  DialerSettings *self;
  NeoDialog *dialog;
  ChoiceFunc chosen;
} Choice;

static void
on_choice_clicked (GtkWidget *row, gpointer data)
{
  Choice *choice = data;

  /* selecting an entry applies it and closes the dialog */
  choice->chosen (choice->self, gtk_list_box_row_get_index (GTK_LIST_BOX_ROW (row)));
  neo_dialog_respond (choice->dialog, NEO_RESPONSE_OK);
}

static void
show_choice (DialerSettings *self, const char *title, const char * const *entries, int selected, ChoiceFunc chosen)
{
  NeoDialog *dialog = neo_dialog_new (title);
  GtkWidget *list = neo_dialog_add_list (dialog);
  Choice *choice = g_new0 (Choice, 1);

  choice->self = self;
  choice->dialog = dialog;
  choice->chosen = chosen;
  g_object_set_data_full (G_OBJECT (dialog), "choice", choice, g_free);
  for (int i = 0; entries[i]; i++)
    neo_row_on_activate (neo_row_new_choice (list, entries[i], i == selected), on_choice_clicked, choice);
  neo_dialog_add_button (dialog, _("Cancel"), NEO_RESPONSE_CANCEL);
  neo_dialog_present (dialog, GTK_WIDGET (self));
}

/* ---- Display options (§9.3) ---------------------------------------------------------------------------------- */

static void
sync_display_summaries (DialerSettings *self)
{
  /* the summary is the chosen entry (%s) */
  neo_row_set_sub (self->sort_row, g_settings_get_enum (self->settings, "sort-order") ? _("Last name") : _("First name"));
  neo_row_set_sub (self->format_row, g_settings_get_enum (self->settings, "display-order") ? _("Last name first")
                                                                                           : _("First name first"));
}

static void
on_sort_chosen (DialerSettings *self, int index)
{
  g_settings_set_enum (self->settings, "sort-order", index);
  sync_display_summaries (self);
}

static void
on_format_chosen (DialerSettings *self, int index)
{
  g_settings_set_enum (self->settings, "display-order", index);
  sync_display_summaries (self);
}

static void
on_sort_clicked (GtkWidget *row, gpointer data)
{
  DialerSettings *self = data;
  const char *entries[] = { _("First name"), _("Last name"), NULL };

  show_choice (self, _("Sort by"), entries, g_settings_get_enum (self->settings, "sort-order"), on_sort_chosen);
}

static void
on_format_clicked (GtkWidget *row, gpointer data)
{
  DialerSettings *self = data;
  const char *entries[] = { _("First name first"), _("Last name first"), NULL };

  show_choice (self, _("Name format"), entries, g_settings_get_enum (self->settings, "display-order"),
               on_format_chosen);
}

static void
on_display_options (GtkWidget *row, gpointer data)
{
  DialerSettings *self = data;
  GtkWidget *content, *page = page_new (self, _("Display options"), &content);
  GtkWidget *group = neo_group_new (content, NULL);

  self->sort_row = neo_row_new (group, NULL, NULL, _("Sort by"), NULL);
  neo_row_on_activate (self->sort_row, on_sort_clicked, self);
  self->format_row = neo_row_new (group, NULL, NULL, _("Name format"), NULL);
  neo_row_on_activate (self->format_row, on_format_clicked, self);
  sync_display_summaries (self);
  push_page (self, page);
}

/* ---- the ringtone picker: the phone's ringtones, "None" first (RingtonePickerActivity, EXTRA_RINGTONE_SHOW_SILENT;
 * the default is not offered, as this row sets it) ----------------------------------------------------------- */

typedef struct
{
  char *uri;
  char *title;
} Ringtone;

static void
ringtone_free (Ringtone *ringtone)
{
  g_free (ringtone->uri);
  g_free (ringtone->title);
  g_free (ringtone);
}

static int
by_title (gconstpointer a, gconstpointer b)
{
  return g_utf8_collate ((*(Ringtone **) a)->title, (*(Ringtone **) b)->title);
}

/* a sound's title: its file's name without the extension (the ringtones' TITLE tags are the same) */
static char *
title_of (const char *uri)
{
  g_autofree char *path = g_filename_from_uri (uri, NULL, NULL);
  g_autofree char *base = g_path_get_basename (path ? path : uri);
  char *dot = strrchr (base, '.');

  if (dot && dot != base)
    *dot = 0;
  return g_strdup (base);
}

/* every ringtone in the data dirs, by title; a name in two dirs is the first dir's */
static GPtrArray *
list_ringtones (void)
{
  GPtrArray *ringtones = g_ptr_array_new_with_free_func ((GDestroyNotify) ringtone_free);
  g_autoptr(GHashTable) seen = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  const char * const *dirs = g_get_system_data_dirs ();

  for (guint i = 0; dirs[i]; i++)
    {
      g_autofree char *path = g_build_filename (dirs[i], RINGTONES_DIR, NULL);
      g_autoptr(GDir) dir = g_dir_open (path, 0, NULL);
      const char *name;

      while (dir && (name = g_dir_read_name (dir)))
        {
          g_autofree char *file = g_build_filename (path, name, NULL);
          Ringtone *ringtone;

          if (!g_str_has_suffix (name, ".ogg") && !g_str_has_suffix (name, ".wav") && !g_str_has_suffix (name, ".mp3")
              && !g_str_has_suffix (name, ".flac"))
            continue;
          ringtone = g_new0 (Ringtone, 1);
          ringtone->uri = g_filename_to_uri (file, NULL, NULL);
          ringtone->title = title_of (ringtone->uri);
          if (!ringtone->uri || g_hash_table_contains (seen, ringtone->title))
            {
              ringtone_free (ringtone);
              continue;
            }
          g_hash_table_add (seen, g_strdup (ringtone->title));
          g_ptr_array_add (ringtones, ringtone);
        }
    }
  g_ptr_array_sort (ringtones, by_title);
  return ringtones;
}

/* Orion is installed (the Android sounds are not in the packages): else the default ringtone is the sound theme's
 * ring (ringer.c), which the picker lists as "Default" */
static gboolean
have_default_title (void)
{
  const char * const *dirs = g_get_system_data_dirs ();

  for (guint i = 0; dirs[i]; i++)
    {
      g_autofree char *path = g_build_filename (dirs[i], DEFAULT_FILE, NULL);

      if (g_file_test (path, G_FILE_TEST_IS_REGULAR))
        return TRUE;
    }
  return FALSE;
}

/* what the "Phone ringtone" row says: the ringtone's title, or "None" */
static char *
ringtone_title (DialerSettings *self)
{
  g_autofree char *setting = g_settings_get_string (self->settings, "ringtone");

  if (g_str_equal (setting, RINGER_SILENT))
    return g_strdup (_("None"));
  if (!*setting || g_str_equal (setting, RINGER_DEFAULT))
    return g_strdup (have_default_title () ? DEFAULT_TITLE : _("Default"));
  return title_of (setting);
}

/* whether @uri (NULL: None) is the ringtone set; an unset one is the default's file */
static gboolean
is_current (DialerSettings *self, const char *uri)
{
  g_autofree char *setting = g_settings_get_string (self->settings, "ringtone");
  g_autofree char *title = NULL;

  if (!uri)
    return g_str_equal (setting, RINGER_SILENT);
  if (g_str_equal (uri, RINGER_DEFAULT))
    return !*setting || g_str_equal (setting, RINGER_DEFAULT);
  if (!*setting || g_str_equal (setting, RINGER_DEFAULT))
    {
      title = title_of (uri);
      return g_str_equal (title, DEFAULT_TITLE);
    }
  return g_str_equal (setting, uri);
}

static void
on_ringtone_clicked (GtkWidget *row, gpointer data)
{
  DialerSettings *self = data;
  const char *uri = g_object_get_data (G_OBJECT (row), "uri");
  g_autofree char *title = NULL;

  /* the tapped one is checked and plays (none for None); the choice is kept at once */
  neo_row_choose (row);
  g_settings_set_string (self->settings, "ringtone", uri ? uri : RINGER_SILENT);
  calls_client_preview_ringtone (calls_client_get (), uri);
  title = ringtone_title (self);
  neo_row_set_sub (self->ringtone_row, title);
}

static void
add_ringtone_row (DialerSettings *self, GtkWidget *group, const char *title, const char *uri)
{
  GtkWidget *row = neo_row_new_choice (group, title, is_current (self, uri));

  g_object_set_data_full (G_OBJECT (row), "uri", g_strdup (uri), g_free);
  neo_row_on_activate (row, on_ringtone_clicked, self);
}

static void
on_ringtone (GtkWidget *row, gpointer data)
{
  DialerSettings *self = data;
  GtkWidget *content, *page = page_new (self, _("Phone ringtone"), &content);
  GtkWidget *group = neo_group_new (content, NULL);
  g_autoptr(GPtrArray) ringtones = list_ringtones ();

  add_ringtone_row (self, group, _("None"), NULL);
  if (!have_default_title ())
    add_ringtone_row (self, group, _("Default"), RINGER_DEFAULT);
  for (guint i = 0; i < ringtones->len; i++)
    {
      Ringtone *ringtone = ringtones->pdata[i];

      add_ringtone_row (self, group, ringtone->title, ringtone->uri);
    }
  g_object_set_data (G_OBJECT (page), "previews", GINT_TO_POINTER (TRUE));
  push_page (self, page);
}

/* ---- Sounds and vibration (§9.4) ----------------------------------------------------------------------------- */

static void
on_sounds (GtkWidget *row, gpointer data)
{
  DialerSettings *self = data;
  GtkWidget *content, *page = page_new (self, _("Sounds and vibration"), &content);
  GtkWidget *group = neo_group_new (content, NULL);
  g_autofree char *title = ringtone_title (self);

  self->ringtone_row = neo_row_new (group, NULL, NULL, _("Phone ringtone"), title);
  neo_row_on_activate (self->ringtone_row, on_ringtone, self);
  /* the vibrator-gated rows: the phone has one (feedbackd) */
  add_switch_row (self, group, _("Also vibrate for calls"), "vibrate-when-ringing");
  add_switch_row (self, group, _("Keypad tones"), "dtmf-tone-when-dialing");
  group = neo_group_new (content, _("In-call"));
  add_switch_row (self, group, _("Vibrate on answer"), "incall-vibrate-outgoing");
  add_switch_row (self, group, _("Vibrate on call waiting"), "incall-vibrate-call-waiting");
  add_switch_row (self, group, _("Vibrate on hang up"), "incall-vibrate-hangup");
  add_switch_row (self, group, _("Vibrate every minute"), "incall-vibrate-45secs");
  push_page (self, page);
}

/* ---- Blocked numbers --------------------------------------------------------------------------------------------
 *
 * A note, then a card: "Add a number", and each blocked number with an X that unblocks it. Left out: Android's "Unknown /
 * Block calls from unidentified callers" switch. A caller's number can come a moment after the call starts ringing, so "no
 * number yet" is not "unidentified", and blocking on it would turn away callers who are not withheld at all. */

static const char *
blocked_country (void)
{
  const char *country = calls_client_get_country (calls_client_get ());

  return country && *country ? country : phone_number_locale_country ();
}

static void
on_unblock_response (NeoDialog *dialog, int response, gpointer data)
{
  const char *number = g_object_get_data (G_OBJECT (dialog), "number");
  g_autoptr(GError) error = NULL;

  if (response == NEO_RESPONSE_OK
      && !blocked_numbers_remove (blocked_numbers_get_default (), number, blocked_country (), &error))
    g_warning ("settings: %s", error->message);
}

/* the X on a row: "Unblock %s?", Cancel and Unblock */
static void
on_unblock_clicked (GtkWidget *button, gpointer data)
{
  const char *number = g_object_get_data (G_OBJECT (button), "number");
  g_autofree char *shown = phone_number_format (number, blocked_country ());
  g_autofree char *question = g_strdup_printf (_("Unblock %s?"), shown);
  NeoDialog *dialog = neo_dialog_new (question);

  neo_dialog_add_button (dialog, _("Cancel"), NEO_RESPONSE_CANCEL);
  neo_dialog_add_button (dialog, _("Unblock"), NEO_RESPONSE_OK);
  g_object_set_data_full (G_OBJECT (dialog), "number", g_strdup (number), g_free);
  g_signal_connect (dialog, "response", G_CALLBACK (on_unblock_response), NULL);
  neo_dialog_present (dialog, button);
}

/* the rows after "Add a number": one per blocked number, the last blocked first; made again on every change, from
 * this app or another (the Messaging blocks into the same list) */
static void
fill_blocked (GtkWidget *rows)
{
  g_auto(GStrv) numbers = blocked_numbers_list (blocked_numbers_get_default ());
  GtkWidget *add = g_object_get_data (G_OBJECT (rows), "add"), *child;

  while ((child = gtk_widget_get_last_child (rows)) && child != add)
    gtk_list_box_remove (GTK_LIST_BOX (rows), child);
  for (guint i = 0; numbers[i]; i++)
    {
      g_autofree char *shown = phone_number_format (numbers[i], blocked_country ());
      GtkWidget *row = neo_row_new (rows, "dialer-block-symbolic", "grey", shown, NULL);
      GtkWidget *unblock = neo_icon_button_new ("dialer-close-symbolic");

      gtk_accessible_update_property (GTK_ACCESSIBLE (unblock), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Unblock"), -1);
      g_object_set_data_full (G_OBJECT (unblock), "number", g_strdup (numbers[i]), g_free);
      g_signal_connect (unblock, "clicked", G_CALLBACK (on_unblock_clicked), NULL);
      neo_row_add_suffix (row, unblock);
    }
}

static void
on_add_response (NeoDialog *dialog, int response, gpointer data)
{
  GtkWidget *entry = g_object_get_data (G_OBJECT (dialog), "entry");
  g_autofree char *number = g_strstrip (g_strdup (gtk_editable_get_text (GTK_EDITABLE (entry))));
  g_autoptr(GError) error = NULL;

  if (response != NEO_RESPONSE_OK || !*number)
    return;
  /* Telecom refuses to block an emergency number */
  if (phone_number_is_emergency (number))
    return;
  if (!blocked_numbers_add (blocked_numbers_get_default (), number, blocked_country (), &error))
    g_warning ("settings: %s", error->message);
}

static void
on_add_activate (GtkEntry *entry, NeoDialog *dialog)
{
  neo_dialog_respond (dialog, NEO_RESPONSE_OK);
}

/* "Add a number": one line for the number (the phone keypad), Cancel and Block */
static void
on_add_clicked (GtkWidget *link, gpointer data)
{
  NeoDialog *dialog = neo_dialog_new (_("Add a number"));
  GtkWidget *entry = gtk_entry_new ();

  gtk_entry_set_placeholder_text (GTK_ENTRY (entry), _("Phone number"));
  gtk_entry_set_input_purpose (GTK_ENTRY (entry), GTK_INPUT_PURPOSE_PHONE);
  gtk_widget_add_css_class (entry, "neo-entry");
  g_signal_connect (entry, "activate", G_CALLBACK (on_add_activate), dialog);
  neo_dialog_set_content (dialog, entry);
  neo_dialog_add_button (dialog, _("Cancel"), NEO_RESPONSE_CANCEL);
  neo_dialog_add_button (dialog, _("Block"), NEO_RESPONSE_OK);
  g_object_set_data (G_OBJECT (dialog), "entry", entry);
  g_signal_connect (dialog, "response", G_CALLBACK (on_add_response), NULL);
  neo_dialog_present (dialog, link);
  gtk_widget_grab_focus (entry);
}

static void
on_blocked (GtkWidget *row, gpointer data)
{
  DialerSettings *self = data;
  GtkWidget *content, *page = page_new (self, _("Blocked numbers"), &content);
  GtkWidget *note = gtk_label_new (_("You won't receive calls or texts from blocked numbers."));
  GtkWidget *rows, *add;

  gtk_label_set_wrap (GTK_LABEL (note), TRUE);
  gtk_label_set_xalign (GTK_LABEL (note), 0);
  gtk_widget_add_css_class (note, "neo-note");
  gtk_box_append (GTK_BOX (content), note);
  rows = neo_group_new (content, NULL);
  add = neo_row_new (rows, "list-add-symbolic", "blue", _("Add a number"), NULL);
  neo_row_on_activate (add, on_add_clicked, NULL);
  g_object_set_data (G_OBJECT (rows), "add", add);
  fill_blocked (rows);
  g_signal_connect_object (blocked_numbers_get_default (), "changed", G_CALLBACK (fill_blocked), rows,
                           G_CONNECT_SWAPPED);
  push_page (self, page);
}

/* ---- the screen ---------------------------------------------------------------------------------------------- */

static void
dialer_settings_dispose (GObject *object)
{
  DialerSettings *self = DIALER_SETTINGS (object);

  g_clear_pointer (&self->stack, gtk_widget_unparent);
  g_clear_pointer (&self->levels, g_ptr_array_unref);
  g_clear_object (&self->settings);
  G_OBJECT_CLASS (dialer_settings_parent_class)->dispose (object);
}

static void
dialer_settings_class_init (DialerSettingsClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = dialer_settings_dispose;
  gtk_widget_class_set_layout_manager_type (widget_class, GTK_TYPE_BIN_LAYOUT);
  gtk_widget_class_set_css_name (widget_class, "dialer-settings");
  signals[CLOSED] = g_signal_new ("closed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                  G_TYPE_NONE, 0);
}

static void
dialer_settings_init (DialerSettings *self)
{
}

GtkWidget *
dialer_settings_new (GSettings *settings)
{
  DialerSettings *self = g_object_new (DIALER_TYPE_SETTINGS, NULL);
  GtkEventController *keys = gtk_event_controller_key_new ();
  GtkWidget *top, *content, *group;

  self->settings = g_object_ref (settings);
  self->levels = g_ptr_array_new ();
  self->stack = gtk_stack_new ();
  gtk_widget_set_parent (self->stack, GTK_WIDGET (self));

  top = page_new (self, _("Settings"), &content);
  group = neo_group_new (content, NULL);
  neo_row_on_activate (neo_row_new (group, "dialer-person-symbolic", "blue", _("Display options"), NULL),
                       on_display_options, self);
  neo_row_on_activate (neo_row_new (group, "dialer-volume-up-symbolic", "purple", _("Sounds and vibration"), NULL),
                       on_sounds, self);
  neo_row_on_activate (neo_row_new (group, "dialer-block-symbolic", "red", _("Blocked numbers"), NULL), on_blocked, self);
  push_page (self, top);

  g_signal_connect (keys, "key-pressed", G_CALLBACK (on_key), self);
  gtk_widget_add_controller (GTK_WIDGET (self), keys);
  gtk_widget_set_focusable (GTK_WIDGET (self), TRUE);
  return GTK_WIDGET (self);
}
