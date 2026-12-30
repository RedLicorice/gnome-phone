/* Blocked contacts (blocked-contacts.h). */
#include "blocked-contacts.h"
#include "blocked-numbers.h"
#include "msg-avatar.h"
#include "msg-people.h"

#include <glib/gi18n.h>
#include <neo.h>

struct _BlockedContacts {
  GtkWidget parent;
  SmsClient *client;
  Contacts *contacts;
  BlockedNumbers *blocked;

  GtkWidget *page, *content;
};

G_DEFINE_FINAL_TYPE (BlockedContacts, blocked_contacts, GTK_TYPE_WIDGET)

enum { CLOSED, N_SIGNALS };
static guint signals[N_SIGNALS];

static const char *
country (BlockedContacts *self)
{
  return sms_client_get_country (self->client);
}

/* a tap anywhere on the row unblocks */
static void
on_row (GtkWidget *row, gpointer data)
{
  BlockedContacts *self = data;
  g_autoptr(GError) error = NULL;

  /* the list's "changed" takes the row away */
  if (!blocked_numbers_remove (self->blocked, g_object_get_data (G_OBJECT (row), "number"), country (self), &error))
    g_warning ("messaging: %s", error->message);
}

static void
add_row (BlockedContacts *self, GtkWidget *group, const char *number)
{
  g_autoptr(MsgPerson) person = msg_person_new (self->contacts, number, country (self));
  GtkWidget *avatar = msg_avatar_new (MSG_AVATAR_ROW);
  GtkWidget *unblock = gtk_label_new (_("Unblock"));
  GtkWidget *row = neo_row_new (group, NULL, NULL, person->name, NULL);

  msg_avatar_set_person (MSG_AVATAR (avatar), person->name, person->identifier, person->photo);
  neo_row_set_leading (row, avatar);
  gtk_widget_add_css_class (unblock, "neo-row-sub");
  gtk_widget_add_css_class (unblock, "neo-accent");
  neo_row_add_suffix (row, unblock);
  g_object_set_data_full (G_OBJECT (row), "number", g_strdup (number), g_free);
  gtk_accessible_update_property (GTK_ACCESSIBLE (row), GTK_ACCESSIBLE_PROPERTY_LABEL, person->name, -1);
  neo_row_on_activate (row, on_row, self);
}

/* every row again, on a change to the list (from here or another app), the contacts, or the network's country */
static void
reload (BlockedContacts *self)
{
  g_auto(GStrv) numbers = blocked_numbers_list (self->blocked);
  GtkWidget *child, *group;

  while ((child = gtk_widget_get_first_child (self->content)))
    gtk_box_remove (GTK_BOX (self->content), child);
  if (!numbers[0])
    {
      gtk_box_append (GTK_BOX (self->content),
                      neo_empty_new ("messaging-block-symbolic", _("Nobody is blocked"), NULL, NULL, NULL));
      return;
    }
  group = neo_group_new (self->content, NULL);
  for (guint i = 0; numbers[i]; i++)
    add_row (self, group, numbers[i]);
}

static void
on_back (GtkWidget *button, gpointer data)
{
  g_signal_emit (data, signals[CLOSED], 0);
}

static void
blocked_contacts_dispose (GObject *object)
{
  BlockedContacts *self = MSG_BLOCKED_CONTACTS (object);

  if (self->blocked)
    g_signal_handlers_disconnect_by_data (self->blocked, self);
  if (self->contacts)
    g_signal_handlers_disconnect_by_data (self->contacts, self);
  if (self->client)
    g_signal_handlers_disconnect_by_data (self->client, self);
  g_clear_object (&self->client);
  g_clear_object (&self->contacts);
  self->blocked = NULL;
  g_clear_pointer (&self->page, gtk_widget_unparent);
  G_OBJECT_CLASS (blocked_contacts_parent_class)->dispose (object);
}

static void
blocked_contacts_class_init (BlockedContactsClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = blocked_contacts_dispose;
  gtk_widget_class_set_layout_manager_type (widget_class, GTK_TYPE_BIN_LAYOUT);
  gtk_widget_class_set_css_name (widget_class, "msg-blocked-contacts");
  signals[CLOSED] = g_signal_new ("closed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                  G_TYPE_NONE, 0);
}

static void
blocked_contacts_init (BlockedContacts *self)
{
}

GtkWidget *
blocked_contacts_new (SmsClient *client, Contacts *contacts)
{
  BlockedContacts *self = g_object_new (MSG_TYPE_BLOCKED_CONTACTS, NULL);

  self->client = g_object_ref (client);
  self->contacts = g_object_ref (contacts);
  self->blocked = blocked_numbers_get_default ();
  self->page = neo_page_new (_("Blocked contacts"), G_CALLBACK (on_back), self, &self->content);
  gtk_widget_set_parent (self->page, GTK_WIDGET (self));

  g_signal_connect_swapped (self->blocked, "changed", G_CALLBACK (reload), self);
  g_signal_connect_swapped (contacts, "changed", G_CALLBACK (reload), self);
  g_signal_connect_swapped (client, "notify::country", G_CALLBACK (reload), self);
  reload (self);
  return GTK_WIDGET (self);
}
