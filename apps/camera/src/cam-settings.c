/* cam-settings: see cam-settings.h. Two pages of cards of rows (neo-parts.h): the settings, and the gestures. */
#include "cam-settings.h"

#include <glib/gi18n.h>
#include <neo.h>
#include <spongy-gtk.h>

typedef struct {
  const char *key;
  const char *title;
  const char *const *labels;
  const char *const *values;
  int         n;
  GtkWidget  *row;
} ListRow;

struct _CamSettings {
  GtkWidget        parent;
  GSettings       *settings;
  CamSettingsRows  rows;
  GtkWidget       *stack, *pages[2];
  GtkWidget       *invert_row;
  GPtrArray       *lists;       /* ListRow * */
  GtkWidget       *bright, *location, *location_switch, *leveler, *gestures, *photos, *video, *focus;
};

G_DEFINE_FINAL_TYPE (CamSettings, cam_settings, GTK_TYPE_WIDGET)

enum { SIG_CLOSED, N_SIGNALS };
static guint signals[N_SIGNALS];

/* ---- rows ------------------------------------------------------------------------------------------------------ */

static GtkWidget *
switch_row (CamSettings *self, GtkWidget *group, const char *key, const char *title, const char *sub)
{
  GtkWidget *row, *toggle = neo_row_new_switch (group, title, sub, FALSE, &row);

  g_settings_bind (self->settings, key, toggle, "active", G_SETTINGS_BIND_DEFAULT);
  return row;
}

static int
list_index (CamSettings *self, ListRow *list)
{
  g_autofree char *value = g_settings_get_string (self->settings, list->key);

  for (int i = 0; i < list->n; i++)
    if (g_str_equal (list->values[i], value))
      return i;
  return 0;
}

/* the choice in force, under the row's title */
static void
show_list (CamSettings *self, ListRow *list)
{
  neo_row_set_sub (list->row, list->labels[list_index (self, list)]);
}

static void
on_choice (GtkWidget *row, gpointer data)
{
  CamSettings *self = data;
  ListRow *list = g_object_get_data (G_OBJECT (row), "cam-list");

  g_settings_set_string (self->settings, list->key, g_object_get_data (G_OBJECT (row), "cam-value"));
  neo_dialog_respond (g_object_get_data (G_OBJECT (row), "cam-dialog"), NEO_RESPONSE_OK);
}

static void
on_list_row (GtkWidget *row, gpointer data)
{
  CamSettings *self = data;
  ListRow *list = g_object_get_data (G_OBJECT (row), "cam-list");
  NeoDialog *dialog = neo_dialog_new (list->title);
  GtkWidget *choices = neo_dialog_add_list (dialog);
  int chosen = list_index (self, list);

  for (int i = 0; i < list->n; i++)
    {
      GtkWidget *choice = neo_row_new_choice (choices, list->labels[i], i == chosen);

      g_object_set_data (G_OBJECT (choice), "cam-list", list);
      g_object_set_data (G_OBJECT (choice), "cam-value", (gpointer) list->values[i]);
      g_object_set_data (G_OBJECT (choice), "cam-dialog", dialog);
      neo_row_on_activate (choice, on_choice, self);
    }
  neo_dialog_add_button (dialog, _("Cancel"), NEO_RESPONSE_CANCEL);
  neo_dialog_present (dialog, GTK_WIDGET (self));
}

static void
list_row (CamSettings *self, GtkWidget *group, const char *key, const char *title, const char *const *labels,
          const char *const *values, int n)
{
  ListRow *list = g_new0 (ListRow, 1);

  *list = (ListRow) { key, title, labels, values, n, neo_row_new (group, NULL, NULL, title, NULL) };
  g_object_set_data (G_OBJECT (list->row), "cam-list", list);
  neo_row_on_activate (list->row, on_list_row, self);
  g_ptr_array_add (self->lists, list);
  show_list (self, list);
}

/* ---- pages ----------------------------------------------------------------------------------------------------- */

static void
on_gestures (GtkWidget *row, gpointer data)
{
  CamSettings *self = data;

  gtk_stack_set_visible_child (GTK_STACK (self->stack), self->pages[1]);
}

static void
go_back (CamSettings *self)
{
  if (gtk_stack_get_visible_child (GTK_STACK (self->stack)) == self->pages[1])
    gtk_stack_set_visible_child (GTK_STACK (self->stack), self->pages[0]);
  else
    g_signal_emit (self, signals[SIG_CLOSED], 0);
}

static void
on_back (GtkWidget *button, CamSettings *self)
{
  go_back (self);
}

static gboolean
on_key (GtkEventControllerKey *keys, guint keyval, guint keycode, GdkModifierType state, CamSettings *self)
{
  if (keyval != GDK_KEY_Escape && keyval != GDK_KEY_Back)
    return FALSE;
  go_back (self);
  return TRUE;
}

static void
on_changed (GSettings *settings, const char *key, CamSettings *self)
{
  for (guint i = 0; i < self->lists->len; i++)
    {
      ListRow *list = self->lists->pdata[i];

      if (g_str_equal (list->key, key))
        show_list (self, list);
    }
  if (g_str_equal (key, "volume-buttons-action"))
    {
      g_autofree char *action = g_settings_get_string (settings, key);

      /* "Invert volume buttons" means something only for Zoom */
      gtk_widget_set_sensitive (self->invert_row, g_str_equal (action, "zoom"));
    }
  if (g_str_equal (key, "save-location"))
    {
      g_autofree char *value = g_settings_get_string (settings, key);

      gtk_switch_set_active (GTK_SWITCH (self->location_switch), g_str_equal (value, "on"));
    }
}

static void
on_location_switch (GtkSwitch *toggle, GParamSpec *pspec, CamSettings *self)
{
  g_autofree char *value = g_settings_get_string (self->settings, "save-location");
  gboolean on = gtk_switch_get_active (toggle);

  /* a three-way key (unset asks once): the switch writes on or off; the window asks GeoClue and turns it back off
   * if it refuses */
  if (on != g_str_equal (value, "on"))
    g_settings_set_string (self->settings, "save-location", on ? "on" : "off");
}

static void
cam_settings_dispose (GObject *object)
{
  CamSettings *self = CAM_SETTINGS (object);

  if (self->settings)
    g_signal_handlers_disconnect_by_data (self->settings, self);
  g_clear_pointer (&self->stack, gtk_widget_unparent);
  g_clear_object (&self->settings);
  g_clear_pointer (&self->lists, g_ptr_array_unref);
  G_OBJECT_CLASS (cam_settings_parent_class)->dispose (object);
}

static void
cam_settings_class_init (CamSettingsClass *klass)
{
  G_OBJECT_CLASS (klass)->dispose = cam_settings_dispose;
  gtk_widget_class_set_layout_manager_type (GTK_WIDGET_CLASS (klass), GTK_TYPE_BIN_LAYOUT);
  signals[SIG_CLOSED] = g_signal_new ("closed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                      G_TYPE_NONE, 0);
}

static void
cam_settings_init (CamSettings *self)
{
  self->lists = g_ptr_array_new_with_free_func (g_free);
  gtk_widget_set_focusable (GTK_WIDGET (self), TRUE);
}

/* a card of its own under a heading, hidden with it (cam_settings_set_rows) */
static GtkWidget *
section (GtkWidget *content, const char *title, GtkWidget **group)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);

  *group = neo_group_new (box, title);
  gtk_box_append (GTK_BOX (content), box);
  return box;
}

static void
build (CamSettings *self)
{
  static const char *const mirror_values[] = { "off", "on", "front" };
  static const char *const action_values[] = { "shutter", "focus", "mic-mute", "zoom", "default", "nothing" };
  static const char *const af_values[] = { "auto", "tap", "manual" };
  static const char *mirror_labels[3], *action_labels[6], *af_labels[3];
  g_autofree char *save_location = g_settings_get_string (self->settings, "save-location");
  GtkEventController *keys = gtk_event_controller_key_new ();
  GtkWidget *content, *group;

  mirror_labels[0] = C_("mirror", "Off");
  mirror_labels[1] = C_("mirror", "On");
  mirror_labels[2] = _("Front facing camera only");
  af_labels[0] = _("Automatic");
  af_labels[1] = _("Tap to focus only");
  af_labels[2] = _("Manual");
  action_labels[0] = _("Shutter");
  action_labels[1] = _("Focus");
  action_labels[2] = _("Microphone mute");
  action_labels[3] = _("Zoom");
  /* Android's default: the system's volume change */
  action_labels[4] = _("System default");
  action_labels[5] = _("Nothing");

  self->stack = gtk_stack_new ();
  gtk_stack_set_transition_type (GTK_STACK (self->stack), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
  gtk_stack_set_transition_duration (GTK_STACK (self->stack), 150);

  self->pages[0] = neo_page_new (_("Settings"), G_CALLBACK (on_back), self, &content);
  gtk_stack_add_named (GTK_STACK (self->stack), self->pages[0], "settings");
  group = neo_group_new (content, _("General"));
  self->bright = switch_row (self, group, "bright-screen", _("Bright screen"), _("Locks brightness to 100%"));
  self->location_switch = neo_row_new_switch (group, _("Save location data"), _("Include GPS location in metadata"),
                                              g_str_equal (save_location, "on"), &self->location);
  g_signal_connect (self->location_switch, "notify::active", G_CALLBACK (on_location_switch), self);
  switch_row (self, group, "shutter-sound", _("Shutter sound"), _("Play a sound on capture"));
  self->leveler = switch_row (self, group, "leveler", _("Leveler"), _("Indicator that shows device orientation"));
  self->gestures = neo_row_new (group, NULL, NULL, _("Gestures"), NULL);
  neo_row_on_activate (self->gestures, on_gestures, self);
  self->photos = section (content, _("Photos"), &group);
  switch_row (self, group, "photo-ffc-mirror", _("Mirror front camera"),
              _("Save front camera photos as they appear in the preview"));
  self->focus = section (content, C_("settings", "Focus"), &group);
  list_row (self, group, "af-mode", _("Autofocus"), af_labels, af_values, 3);
  self->video = section (content, C_("settings", "Video"), &group);
  list_row (self, group, "video-mirror-mode", _("Enable video mirroring"), mirror_labels, mirror_values, 3);

  /* Gestures: one card per key the phone has; a GNOME phone has the volume keys */
  self->pages[1] = neo_page_new (_("Gestures"), G_CALLBACK (on_back), self, &content);
  gtk_stack_add_named (GTK_STACK (self->stack), self->pages[1], "gestures");
  group = neo_group_new (content, _("Volume buttons"));
  list_row (self, group, "volume-buttons-action", _("Volume buttons action"), action_labels, action_values, 6);
  self->invert_row = switch_row (self, group, "volume-buttons-invert", _("Invert volume buttons"),
                                 _("Invert volume up and down behavior"));
  on_changed (self->settings, "volume-buttons-action", self);
  g_signal_connect (self->settings, "changed", G_CALLBACK (on_changed), self);

  gtk_widget_set_parent (self->stack, GTK_WIDGET (self));
  g_signal_connect (keys, "key-pressed", G_CALLBACK (on_key), self);
  gtk_widget_add_controller (GTK_WIDGET (self), keys);
}

GtkWidget *
cam_settings_new (GSettings *settings, CamSettingsRows rows)
{
  CamSettings *self = g_object_new (CAM_TYPE_SETTINGS, NULL);

  self->settings = g_object_ref (settings);
  build (self);
  cam_settings_set_rows (self, rows);
  return GTK_WIDGET (self);
}

void
cam_settings_set_rows (CamSettings *self, CamSettingsRows rows)
{
  self->rows = rows;
  gtk_widget_set_visible (self->bright, rows & CAM_SETTINGS_BRIGHT);
  gtk_widget_set_visible (self->location, rows & CAM_SETTINGS_LOCATION);
  gtk_widget_set_visible (self->leveler, rows & CAM_SETTINGS_LEVELER);
  gtk_widget_set_visible (self->gestures, rows & CAM_SETTINGS_GESTURES);
  gtk_widget_set_visible (self->photos, rows & CAM_SETTINGS_FRONT);
  gtk_widget_set_visible (self->video, rows & CAM_SETTINGS_VIDEO);
  gtk_widget_set_visible (self->focus, rows & CAM_SETTINGS_FOCUS);
}

void
cam_settings_reset (CamSettings *self)
{
  gtk_stack_set_visible_child_full (GTK_STACK (self->stack), "settings", GTK_STACK_TRANSITION_TYPE_NONE);
  for (int i = 0; i < 2; i++)     /* a page of cards is its bar and its scroll view */
    spongy_scroll_view_scroll_to (SPONGY_SCROLL_VIEW (gtk_widget_get_last_child (self->pages[i])), 0);
}
