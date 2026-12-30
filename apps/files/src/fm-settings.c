/* The Settings page (fm-settings.h): cards of switches. */
#include "fm-settings.h"

#include <glib/gi18n.h>
#include <neo.h>

static void
on_back (NeoPressable *button, FmShell *shell)
{
  fm_shell_back (shell);
}

static void
switch_row (GtkWidget *group, GSettings *settings, const char *key, const char *title)
{
  GtkWidget *control = neo_row_new_switch (group, title, NULL, g_settings_get_boolean (settings, key), NULL);

  g_settings_bind (settings, key, control, "active", G_SETTINGS_BIND_DEFAULT);
}

GtkWidget *
fm_settings_page_new (FmShell *shell)
{
  GtkWidget *content, *group;
  GtkWidget *page = neo_page_new (_("Settings"), G_CALLBACK (on_back), shell, &content);

  group = neo_group_new (content, _("View"));
  switch_row (group, shell->settings, "show-hidden", _("Show hidden files"));
  switch_row (group, shell->settings, "show-thumbnails", _("Show thumbnails"));
  group = neo_group_new (content, _("Recycle Bin"));
  switch_row (group, shell->settings, "use-recycle-bin", _("Use the Recycle Bin by default"));
  switch_row (group, shell->settings, "recycle-confirmation", _("Show recycle confirmation"));
  group = neo_group_new (content, _("Advanced"));
  switch_row (group, shell->settings, "show-history", _("Show history"));
  switch_row (group, shell->settings, "show-system", _("Show system storage"));
  return page;
}
