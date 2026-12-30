/* RingtonePicker: see ringtone-picker.h. */
#include "ringtone-picker.h"
#include "alarms-client.h"
#include "clock-format.h"

#include <glib/gi18n.h>
#include <neo.h>

/* the choices, as this page names them; saving turns them into the setting's or the alarm's own way of saying so */
#define DEFAULT "@default"
#define SILENT  "@silent"

struct _RingtonePicker
{
  GtkWidget parent;
  GSettings *settings;
  guint alarm_id;               /* 0: the timer sound */
  GtkWidget *page, *own, *device;       /* the cards of "Your sounds" and "Device sounds" */
  char *selected;               /* DEFAULT, SILENT or a URI */
  gboolean playing;
  GtkFileDialog *chooser;
};

G_DEFINE_FINAL_TYPE (RingtonePicker, ringtone_picker, GTK_TYPE_WIDGET)

enum { CLOSED, N_SIGNALS };
static guint signals[N_SIGNALS];

static void show_list (RingtonePicker *self);

/* --- the preview, by the service at the alarm volume (RingtonePreviewKlaxon) */

static void
call_service (const char *method, GVariant *parameters)
{
  GDBusConnection *bus = g_application_get_dbus_connection (g_application_get_default ());

  if (bus)
    g_dbus_connection_call (bus, "de.yesman.Clock.Alarms", "/de/yesman/Clock/App", "de.yesman.Clock.App", method,
                            parameters, NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
  else if (parameters)
    g_variant_unref (g_variant_ref_sink (parameters));
}

static void
stop_preview (RingtonePicker *self)
{
  if (self->playing)
    call_service ("StopSound", NULL);
  self->playing = FALSE;
}

/* the selection plays, looping, until it is stopped; Silent plays nothing */
static void
start_preview (RingtonePicker *self)
{
  const char *sound = self->selected;

  if (g_str_equal (sound, SILENT))
    return;
  if (g_str_equal (sound, DEFAULT))
    sound = self->alarm_id ? "" : "timer";
  call_service ("PlaySound", g_variant_new ("(su)", sound, 0));
  self->playing = TRUE;
}

/* --- the sounds */

/* the media store's order: by title, ignoring case */
static int
compare_titles (gconstpointer a, gconstpointer b)
{
  g_autofree char *name_a = clock_sound_name (a), *name_b = clock_sound_name (b);
  g_autofree char *key_a = g_utf8_casefold (name_a, -1), *key_b = g_utf8_casefold (name_b, -1);

  return g_utf8_collate (key_a, key_b);
}

/* every alarm sound of the system (RingtoneManager.TYPE_ALARM): the files in sounds/android/alarms of the data dirs,
 * by title */
static GPtrArray *
system_sounds (void)
{
  GPtrArray *uris = g_ptr_array_new_with_free_func (g_free);
  g_autoptr(GHashTable) seen = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  const char *const *dirs = g_get_system_data_dirs ();

  for (guint i = 0; dirs[i]; i++)
    {
      g_autofree char *path = g_build_filename (dirs[i], "sounds", "android", "alarms", NULL);
      g_autoptr(GDir) dir = g_dir_open (path, 0, NULL);
      const char *name;

      while (dir && (name = g_dir_read_name (dir)))
        {
          g_autofree char *file = g_build_filename (path, name, NULL);

          if (!g_hash_table_contains (seen, name) && g_file_test (file, G_FILE_TEST_IS_REGULAR))
            {
              g_hash_table_add (seen, g_strdup (name));
              g_ptr_array_add (uris, g_filename_to_uri (file, NULL, NULL));
            }
        }
    }
  g_ptr_array_sort_values (uris, compare_titles);
  return uris;
}

static void
on_sound (GtkWidget *row, gpointer data)
{
  RingtonePicker *self = data;
  const char *sound = g_object_get_data (G_OBJECT (row), "sound");

  /* the selected one: its preview stops, or starts again */
  if (g_str_equal (sound, self->selected))
    {
      if (self->playing)
        stop_preview (self);
      else
        start_preview (self);
      return;
    }
  stop_preview (self);
  g_free (self->selected);
  self->selected = g_strdup (sound);
  show_list (self);
  start_preview (self);
}

/* --- removing a sound the user added */

static void
on_remove_answer (NeoDialog *dialog, int response, gpointer data)
{
  RingtonePicker *self = g_object_get_data (G_OBJECT (dialog), "picker");
  const char *uri = data;
  g_auto(GStrv) custom = g_settings_get_strv (self->settings, "custom-ringtones");
  g_autoptr(GStrvBuilder) rest = g_strv_builder_new ();
  g_auto(GStrv) left = NULL;
  GPtrArray *alarms = alarms_client_get_alarms (alarms_client_get ());

  if (response != NEO_RESPONSE_OK)
    return;
  for (guint i = 0; custom[i]; i++)
    if (!g_str_equal (custom[i], uri))
      g_strv_builder_add (rest, custom[i]);
  left = g_strv_builder_end (rest);
  g_settings_set_strv (self->settings, "custom-ringtones", (const char *const *) left);
  /* "Alarms and timers using this sound will play the default sound instead." */
  for (guint i = 0; alarms && i < alarms->len; i++)
    {
      ClockAlarm *alarm = alarms->pdata[i];

      if (alarm->ringtone && g_str_equal (alarm->ringtone, uri))
        alarms_client_update (alarms_client_get (), alarm->id, g_variant_new_parsed ("{'ringtone': <'default'>}"));
    }
  for (guint i = 0; i < 2; i++)
    {
      const char *key = i ? "timer-ringtone" : "default-alarm-ringtone";
      g_autofree char *value = g_settings_get_string (self->settings, key);

      if (g_str_equal (value, uri))
        g_settings_set_string (self->settings, key, "");
    }
  if (g_str_equal (self->selected, uri))
    {
      stop_preview (self);
      g_free (self->selected);
      self->selected = g_strdup (DEFAULT);
    }
  show_list (self);
}

typedef struct
{
  RingtonePicker *picker;
  char *uri;
} Removal;

static void
on_remove (gpointer data)
{
  Removal *removal = data;
  NeoDialog *dialog = neo_dialog_new (_("Remove this sound?"));

  neo_dialog_add_button (dialog, _("Cancel"), NEO_RESPONSE_CANCEL);
  neo_dialog_add_button (dialog, _("Remove"), NEO_RESPONSE_OK);
  g_object_set_data (G_OBJECT (dialog), "picker", removal->picker);
  g_signal_connect_data (dialog, "response", G_CALLBACK (on_remove_answer), g_steal_pointer (&removal->uri),
                         (GClosureNotify) (void (*) (void)) g_free, 0);
  neo_dialog_present (dialog, GTK_WIDGET (removal->picker));
}

static void
on_overflow (NeoPressable *button, RingtonePicker *self)
{
  NeoMenu *menu = neo_menu_new ();
  Removal *removal = g_new0 (Removal, 1);

  removal->picker = self;
  removal->uri = g_strdup (g_object_get_data (G_OBJECT (button), "sound"));
  /* the removal lives as long as the menu */
  g_object_set_data_full (G_OBJECT (menu), "removal", removal, g_free);
  neo_menu_append (menu, _("Remove"), on_remove, removal);
  neo_menu_present (menu, GTK_WIDGET (button), NEO_MENU_END);
}

/* a sound: its name, a check on the selected one, and ⋮ on the user's own */
static void
add_sound (RingtonePicker *self, GtkWidget *group, const char *sound, const char *name, const char *icon,
           const char *color)
{
  GtkWidget *row = neo_row_new_choice (group, name, g_str_equal (sound, self->selected));

  neo_row_set_leading (row, neo_badge_new (icon, color));
  g_object_set_data_full (G_OBJECT (row), "sound", g_strdup (sound), g_free);
  neo_row_on_activate (row, on_sound, self);
  if (group == self->own)
    {
      GtkWidget *more = neo_icon_button_new ("view-more-symbolic");

      gtk_accessible_update_property (GTK_ACCESSIBLE (more), GTK_ACCESSIBLE_PROPERTY_LABEL, _("More options"), -1);
      g_object_set_data_full (G_OBJECT (more), "sound", g_strdup (sound), g_free);
      g_signal_connect (more, "clicked", G_CALLBACK (on_overflow), self);
      neo_row_add_suffix (row, more);
    }
}

/* --- adding a sound (the document picker, for audio files) */

static void
on_chosen (GObject *source, GAsyncResult *result, gpointer data)
{
  RingtonePicker *self = data;
  g_autoptr(GFile) file = gtk_file_dialog_open_finish (GTK_FILE_DIALOG (source), result, NULL);
  g_auto(GStrv) custom = NULL;
  g_autoptr(GStrvBuilder) builder = g_strv_builder_new ();
  g_auto(GStrv) all = NULL;
  g_autofree char *uri = NULL;

  if (file)
    {
      uri = g_file_get_uri (file);
      custom = g_settings_get_strv (self->settings, "custom-ringtones");
      if (!g_strv_contains ((const char *const *) custom, uri))
        {
          g_strv_builder_addv (builder, (const char **) custom);
          g_strv_builder_add (builder, uri);
          all = g_strv_builder_end (builder);
          g_settings_set_strv (self->settings, "custom-ringtones", (const char *const *) all);
        }
      /* the new sound, selected and playing */
      g_free (self->selected);
      self->selected = g_strdup (uri);
      show_list (self);
      start_preview (self);
    }
  g_object_unref (self);
}

static void
on_add (GtkWidget *row, gpointer data)
{
  RingtonePicker *self = data;
  GtkWidget *root = GTK_WIDGET (gtk_widget_get_root (GTK_WIDGET (self)));
  g_autoptr(GtkFileFilter) filter = gtk_file_filter_new ();
  g_autoptr(GListStore) filters = g_list_store_new (GTK_TYPE_FILE_FILTER);

  stop_preview (self);
  gtk_file_filter_add_mime_type (filter, "audio/*");
  gtk_file_filter_set_name (filter, _("Audio"));
  g_list_store_append (filters, filter);
  g_clear_object (&self->chooser);
  self->chooser = gtk_file_dialog_new ();
  gtk_file_dialog_set_filters (self->chooser, G_LIST_MODEL (filters));
  gtk_file_dialog_set_default_filter (self->chooser, filter);
  gtk_file_dialog_open (self->chooser, GTK_WINDOW (root), NULL, on_chosen, g_object_ref (self));
}

/* RingtoneLoader: the rows, in order */
static void
show_list (RingtonePicker *self)
{
  g_auto(GStrv) custom = g_settings_get_strv (self->settings, "custom-ringtones");
  g_autoptr(GPtrArray) sounds = system_sounds ();

  gtk_list_box_remove_all (GTK_LIST_BOX (self->own));
  gtk_list_box_remove_all (GTK_LIST_BOX (self->device));
  for (guint i = 0; custom[i]; i++)
    {
      g_autofree char *name = clock_sound_name (custom[i]);

      add_sound (self, self->own, custom[i], name, "clock-ringtone-symbolic", "purple");
    }
  neo_row_on_activate (neo_row_new (self->own, "clock-add-symbolic", "blue", _("Add new"), NULL), on_add, self);
  add_sound (self, self->device, SILENT, _("Silent"), "clock-ringtone-silent-symbolic", "grey");
  add_sound (self, self->device, DEFAULT, self->alarm_id ? _("Default alarm sound") : _("Timer expired"),
             "clock-ringtone-symbolic", "purple");
  for (guint i = 0; i < sounds->len; i++)
    {
      g_autofree char *name = clock_sound_name (sounds->pdata[i]);

      add_sound (self, self->device, sounds->pdata[i], name, "clock-ringtone-symbolic", "purple");
    }
}

/* --- load and save */

static void
load (RingtonePicker *self)
{
  g_autofree char *value = NULL;

  g_free (self->selected);
  if (self->alarm_id)
    {
      /* the alarm's own: NULL the default, "" silent */
      ClockAlarm *alarm = alarms_client_find (alarms_client_get (), self->alarm_id);
      const char *ringtone = alarm ? alarm->ringtone : NULL;

      self->selected = g_strdup (!ringtone ? DEFAULT : !*ringtone ? SILENT : ringtone);
      return;
    }
  /* the setting's: "" the default, CLOCK_SILENT none */
  value = g_settings_get_string (self->settings, "timer-ringtone");
  self->selected = g_strdup (!*value ? DEFAULT : g_str_equal (value, CLOCK_SILENT) ? SILENT : value);
}

/* onPause: an alarm's sound and the default for new alarms; or the timer sound */
static void
save (RingtonePicker *self)
{
  gboolean is_default = g_str_equal (self->selected, DEFAULT), is_silent = g_str_equal (self->selected, SILENT);
  const char *setting = is_default ? "" : is_silent ? CLOCK_SILENT : self->selected;

  if (!self->alarm_id)
    {
      g_autofree char *old = g_settings_get_string (self->settings, "timer-ringtone");

      if (!g_str_equal (old, setting))
        g_settings_set_string (self->settings, "timer-ringtone", setting);
      return;
    }
  if (alarms_client_find (alarms_client_get (), self->alarm_id))
    {
      ClockAlarm *alarm = alarms_client_find (alarms_client_get (), self->alarm_id);
      const char *ringtone = is_default ? "default" : is_silent ? "" : self->selected;
      const char *old = !alarm->ringtone ? "default" : alarm->ringtone;

      if (!g_str_equal (old, ringtone))
        alarms_client_update (alarms_client_get (), self->alarm_id,
                              g_variant_new_parsed ("{'ringtone': <%s>}", ringtone));
    }
  /* the default for future alarms: what was picked, except that "Default" is the default */
  if (!is_default)
    g_settings_set_string (self->settings, "default-alarm-ringtone", setting);
}

/* --- the widget */

static void
on_up (NeoPressable *button, RingtonePicker *self)
{
  g_signal_emit (self, signals[CLOSED], 0);
}

static void
ringtone_picker_unmap (GtkWidget *widget)
{
  RingtonePicker *self = CLOCK_RINGTONE_PICKER (widget);

  /* onPause saves, onStop stops the preview */
  save (self);
  stop_preview (self);
  GTK_WIDGET_CLASS (ringtone_picker_parent_class)->unmap (widget);
}

static void
ringtone_picker_dispose (GObject *object)
{
  RingtonePicker *self = CLOCK_RINGTONE_PICKER (object);

  g_clear_pointer (&self->page, gtk_widget_unparent);
  g_clear_object (&self->chooser);
  g_clear_object (&self->settings);
  G_OBJECT_CLASS (ringtone_picker_parent_class)->dispose (object);
}

static void
ringtone_picker_finalize (GObject *object)
{
  g_free (CLOCK_RINGTONE_PICKER (object)->selected);
  G_OBJECT_CLASS (ringtone_picker_parent_class)->finalize (object);
}

static void
ringtone_picker_class_init (RingtonePickerClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = ringtone_picker_dispose;
  G_OBJECT_CLASS (klass)->finalize = ringtone_picker_finalize;
  widget_class->unmap = ringtone_picker_unmap;
  gtk_widget_class_set_layout_manager_type (widget_class, GTK_TYPE_BIN_LAYOUT);
  gtk_widget_class_set_css_name (widget_class, "ringtone-picker");
  signals[CLOSED] = g_signal_new ("closed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                  G_TYPE_NONE, 0);
}

static void
ringtone_picker_init (RingtonePicker *self)
{
}

static GtkWidget *
make (GSettings *settings, guint alarm_id)
{
  RingtonePicker *self = g_object_new (CLOCK_TYPE_RINGTONE_PICKER, NULL);
  GtkWidget *content;

  self->settings = g_object_ref (settings);
  self->alarm_id = alarm_id;
  self->page = neo_page_new (alarm_id ? _("Alarm sound") : _("Timer sound"), G_CALLBACK (on_up), self, &content);
  gtk_widget_set_parent (self->page, GTK_WIDGET (self));
  self->own = neo_group_new (content, _("Your sounds"));
  self->device = neo_group_new (content, _("Device sounds"));
  load (self);
  show_list (self);
  return GTK_WIDGET (self);
}

GtkWidget *
ringtone_picker_new_for_alarm (GSettings *settings, guint alarm_id)
{
  return make (settings, alarm_id);
}

GtkWidget *
ringtone_picker_new_for_timer (GSettings *settings)
{
  return make (settings, 0);
}
