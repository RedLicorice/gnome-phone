/* The buttons of Messaging's bars (msg-ui.h). */
#include "msg-ui.h"

#include <glib/gi18n.h>

static GtkWidget *
icon_button (const char *icon, const char *name)
{
  GtkWidget *button = neo_icon_button_new (icon);

  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
  return button;
}

GtkWidget *
msg_header_add_button (GtkWidget *header, const char *icon, const char *name)
{
  GtkWidget *button = icon_button (icon, name);

  gtk_box_append (GTK_BOX (header), button);
  return button;
}

GtkWidget *
msg_header_add_close (GtkWidget *header, const char *description)
{
  GtkWidget *button = icon_button ("messaging-cancel-symbolic", _("Back"));

  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, description, -1);
  gtk_box_prepend (GTK_BOX (header), button);
  return button;
}

GtkWidget *
msg_chip_new (GtkWidget *row, const char *label)
{
  GtkWidget *before = gtk_widget_get_last_child (row), *chip = gtk_toggle_button_new ();
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);

  gtk_box_append (GTK_BOX (box), gtk_label_new (label));
  gtk_button_set_child (GTK_BUTTON (chip), box);
  gtk_widget_add_css_class (chip, "neo-chip");
  gtk_widget_add_css_class (chip, "msg-chip");
  if (before)
    gtk_toggle_button_set_group (GTK_TOGGLE_BUTTON (chip), GTK_TOGGLE_BUTTON (before));
  gtk_box_append (GTK_BOX (row), chip);
  return chip;
}
