/* Settings (msg-settings.h). */
#include "msg-settings.h"

#include <glib/gi18n.h>
#include <neo.h>

struct _MsgSettings {
  GtkWidget parent;
  GSettings *settings;

  GtkWidget *box;
};

G_DEFINE_FINAL_TYPE (MsgSettings, msg_settings, GTK_TYPE_WIDGET)

enum { CLOSED, SHOW_ADVANCED, N_SIGNALS };
static guint signals[N_SIGNALS];

/* a row with its switch, bound to the setting both ways */
static void
switch_row (MsgSettings *self, GtkWidget *group, const char *title, const char *summary, const char *key)
{
  GtkWidget *toggle = neo_row_new_switch (group, title, summary, g_settings_get_boolean (self->settings, key), NULL);

  g_settings_bind (self->settings, key, toggle, "active", G_SETTINGS_BIND_DEFAULT);
}

static void
on_advanced (GtkWidget *row, gpointer data)
{
  g_signal_emit (data, signals[SHOW_ADVANCED], 0);
}

static void
on_back (GtkWidget *button, gpointer data)
{
  g_signal_emit (data, signals[CLOSED], 0);
}

static void
msg_settings_dispose (GObject *object)
{
  MsgSettings *self = MSG_SETTINGS (object);

  g_clear_pointer (&self->box, gtk_widget_unparent);
  g_clear_object (&self->settings);
  G_OBJECT_CLASS (msg_settings_parent_class)->dispose (object);
}

static void
msg_settings_class_init (MsgSettingsClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = msg_settings_dispose;
  gtk_widget_class_set_layout_manager_type (widget_class, GTK_TYPE_BIN_LAYOUT);
  gtk_widget_class_set_css_name (widget_class, "msg-settings");
  signals[CLOSED] = g_signal_new ("closed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                  G_TYPE_NONE, 0);
  signals[SHOW_ADVANCED] = g_signal_new ("show-advanced", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                         NULL, G_TYPE_NONE, 0);
}

static void
msg_settings_init (MsgSettings *self)
{
}

/* a settings page: @title over a column of cards, which @content is set to */
static MsgSettings *
settings_page (const char *title, GtkWidget **content)
{
  MsgSettings *self = g_object_new (MSG_TYPE_SETTINGS, NULL);

  self->settings = g_settings_new ("de.yesman.Messaging");
  self->box = neo_page_new (title, G_CALLBACK (on_back), self, content);
  gtk_widget_set_parent (self->box, GTK_WIDGET (self));
  return self;
}

GtkWidget *
msg_settings_new (void)
{
  GtkWidget *content, *group;
  MsgSettings *self = settings_page (_("Settings"), &content);

  /* preferences_application.xml's order, less what msg-settings.h leaves out */
  group = neo_group_new (content, NULL);
  switch_row (self, group, _("Outgoing message sounds"), NULL, "send-sound");
  switch_row (self, group, _("Swipe to delete"), _("Swipe to the right to delete a conversation"), "swipe-right-deletes");
  /* the top level's PreferenceScreen: the SIM's settings */
  neo_row_on_activate (neo_row_new (neo_group_new (content, NULL), NULL, NULL, _("Advanced"), NULL), on_advanced, self);
  return GTK_WIDGET (self);
}

GtkWidget *
msg_settings_new_advanced (void)
{
  GtkWidget *content;
  MsgSettings *self = settings_page (_("Advanced settings"), &content);

  /* preferences_per_subscription.xml, less its MMS category (msg-settings.h) */
  switch_row (self, neo_group_new (content, NULL), _("SMS delivery reports"),
              _("Request a delivery report for each SMS you send"), "delivery-reports");
  return GTK_WIDGET (self);
}
