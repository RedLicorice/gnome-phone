/* People & options (people-options.h). */
#include "people-options.h"
#include "blocked-numbers.h"
#include "msg-add-contact.h"
#include "msg-avatar.h"
#include "msg-people.h"
#include "msg-directory.h"
#include "phone-number.h"

#include <glib/gi18n.h>
#include <neo.h>

struct _PeopleOptions {
  GtkWidget parent;
  SmsClient *client;
  Contacts *contacts;
  gint64 id;
  gboolean had_conversation;

  GtkWidget *page, *content;
};

G_DEFINE_FINAL_TYPE (PeopleOptions, people_options, GTK_TYPE_WIDGET)

enum { CLOSED, BLOCKED, N_SIGNALS };
static guint signals[N_SIGNALS];

static const char *
country (PeopleOptions *self)
{
  return sms_client_get_country (self->client);
}

/* --- Block / Unblock */

static void
on_block_response (NeoDialog *dialog, int response, gpointer data)
{
  PeopleOptions *self = data;
  const char *destination = g_object_get_data (G_OBJECT (dialog), "destination");
  g_autoptr(GError) error = NULL;

  if (response != NEO_RESPONSE_OK)
    return;
  if (!blocked_numbers_add (blocked_numbers_get_default (), destination, country (self), &error))
    {
      g_warning ("messaging: %s", error->message);
      return;
    }
  sms_client_set_archived (self->client, self->id, TRUE);
  g_signal_emit (self, signals[BLOCKED], 0);
}

static void
on_block (GtkWidget *row, gpointer data)
{
  PeopleOptions *self = data;
  const char *destination = g_object_get_data (G_OBJECT (row), "destination");
  g_autoptr(GError) error = NULL;
  g_autofree char *shown = NULL, *title = NULL;
  NeoDialog *dialog;

  /* Unblock is at once, and the conversation comes back out of the archive */
  if (blocked_numbers_contains (blocked_numbers_get_default (), destination, country (self)))
    {
      if (!blocked_numbers_remove (blocked_numbers_get_default (), destination, country (self), &error))
        g_warning ("messaging: %s", error->message);
      else
        sms_client_set_archived (self->client, self->id, FALSE);
      return;
    }
  shown = phone_number_format (destination, country (self));
  title = g_strdup_printf (_("Block %s?"), shown);
  dialog = neo_dialog_new (title);
  neo_dialog_add_button (dialog, _("Cancel"), NEO_RESPONSE_CANCEL);
  neo_dialog_add_button (dialog, _("OK"), NEO_RESPONSE_OK);
  g_object_set_data_full (G_OBJECT (dialog), "destination", g_strdup (destination), g_free);
  g_signal_connect_object (dialog, "response", G_CALLBACK (on_block_response), self, 0);
  neo_dialog_present (dialog, row);
}

static void
add_block_row (PeopleOptions *self, GtkWidget *group, const char *destination)
{
  gboolean blocked = blocked_numbers_contains (blocked_numbers_get_default (), destination, country (self));
  g_autofree char *shown = phone_number_format (destination, country (self));
  g_autofree char *text = g_strdup_printf (blocked ? _("Unblock %s") : _("Block %s"), shown);
  GtkWidget *row = neo_row_new (group, "messaging-block-symbolic", "red", text, NULL);

  g_object_set_data_full (G_OBJECT (row), "destination", g_strdup (destination), g_free);
  neo_row_on_activate (row, on_block, self);
}

/* --- the people */

static void
on_person (GtkWidget *row, gpointer data)
{
  /* PersonItemView: the contact's card, or "Add to Contacts?" (ContactUtil.showOrAddContact) */
  msg_contact_show_or_add (row, g_object_get_data (G_OBJECT (row), "person"));
}

static void
on_copy_response (NeoDialog *dialog, int response, gpointer data)
{
  if (response == NEO_RESPONSE_OK)
    gdk_clipboard_set_text (gtk_widget_get_clipboard (GTK_WIDGET (data)),
                            g_object_get_data (G_OBJECT (dialog), "number"));
}

/* "Copy to clipboard?" with the number, Cancel and Copy */
static void
on_person_held (GtkGestureLongPress *hold, double x, double y, gpointer data)
{
  PeopleOptions *self = data;
  GtkWidget *row = gtk_event_controller_get_widget (GTK_EVENT_CONTROLLER (hold));
  const char *number = g_object_get_data (G_OBJECT (row), "number");
  NeoDialog *dialog = neo_dialog_new (_("Copy to clipboard?"));

  gtk_gesture_set_state (GTK_GESTURE (hold), GTK_EVENT_SEQUENCE_CLAIMED);   /* no tap when it is let go */
  neo_dialog_set_message (dialog, number);
  neo_dialog_add_button (dialog, _("Cancel"), NEO_RESPONSE_CANCEL);
  neo_dialog_add_button (dialog, _("Copy"), NEO_RESPONSE_OK);
  g_object_set_data_full (G_OBJECT (dialog), "number", g_strdup (number), g_free);
  g_signal_connect_object (dialog, "response", G_CALLBACK (on_copy_response), self, 0);
  neo_dialog_present (dialog, row);
}

static void
add_person_row (PeopleOptions *self, GtkWidget *group, MsgPerson *person)
{
  g_autofree char *number = phone_number_format (person->destination, country (self));
  GtkWidget *avatar = msg_avatar_new (MSG_AVATAR_ROW);
  /* the number under a contact's name; someone not in the contacts is named by the number already */
  GtkWidget *row = neo_row_new (group, NULL, NULL, person->name, person->is_contact ? number : NULL);
  GtkGesture *hold = gtk_gesture_long_press_new ();

  msg_avatar_set_person (MSG_AVATAR (avatar), person->name, person->identifier, person->photo);
  neo_row_set_leading (row, avatar);
  g_object_set_data_full (G_OBJECT (row), "number", g_strdup (number), g_free);
  g_object_set_data_full (G_OBJECT (row), "person", msg_person_copy (person), (GDestroyNotify) msg_person_free);
  gtk_accessible_update_property (GTK_ACCESSIBLE (row), GTK_ACCESSIBLE_PROPERTY_LABEL, person->name, -1);
  neo_row_on_activate (row, on_person, self);
  g_signal_connect (hold, "pressed", G_CALLBACK (on_person_held), self);
  gtk_widget_add_controller (row, GTK_EVENT_CONTROLLER (hold));
}

/* --- the page */

static void
reload (PeopleOptions *self)
{
  SmsStore *store = sms_client_get_store (self->client);
  g_autoptr(SmsConversation) conversation = store ? sms_store_get (store, self->id) : NULL;
  g_autoptr(GPtrArray) people = NULL;
  GtkWidget *child, *group;

  if (!conversation)
    {
      /* deleted while this was open (here or elsewhere) */
      if (self->had_conversation)
        g_signal_emit (self, signals[CLOSED], 0);
      return;
    }
  self->had_conversation = TRUE;
  people = msg_people_new (self->contacts, (const char * const *) conversation->destinations, country (self));
  while ((child = gtk_widget_get_first_child (self->content)))
    gtk_box_remove (GTK_BOX (self->content), child);
  if (people->len == 1)
    add_block_row (self, neo_group_new (self->content, _("General")), ((MsgPerson *) people->pdata[0])->destination);
  group = neo_group_new (self->content, _("People in this conversation"));
  for (guint i = 0; i < people->len; i++)
    add_person_row (self, group, people->pdata[i]);
}

static void
on_changed (SmsClient *client, gint64 conversation, gpointer data)
{
  PeopleOptions *self = data;

  if (conversation == 0 || conversation == self->id)
    reload (self);
}

static void
on_back (GtkWidget *button, gpointer data)
{
  g_signal_emit (data, signals[CLOSED], 0);
}

static void
people_options_dispose (GObject *object)
{
  PeopleOptions *self = MSG_PEOPLE_OPTIONS (object);

  g_signal_handlers_disconnect_by_data (blocked_numbers_get_default (), self);
  if (self->client)
    g_signal_handlers_disconnect_by_data (self->client, self);
  if (self->contacts)
    g_signal_handlers_disconnect_by_data (self->contacts, self);
  g_clear_object (&self->client);
  g_clear_object (&self->contacts);
  g_clear_pointer (&self->page, gtk_widget_unparent);
  G_OBJECT_CLASS (people_options_parent_class)->dispose (object);
}

static void
people_options_class_init (PeopleOptionsClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = people_options_dispose;
  gtk_widget_class_set_layout_manager_type (widget_class, GTK_TYPE_BIN_LAYOUT);
  gtk_widget_class_set_css_name (widget_class, "msg-people-options");
  signals[CLOSED] = g_signal_new ("closed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                  G_TYPE_NONE, 0);
  signals[BLOCKED] = g_signal_new ("blocked", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                   G_TYPE_NONE, 0);
}

static void
people_options_init (PeopleOptions *self)
{
}

GtkWidget *
people_options_new (SmsClient *client, Contacts *contacts, gint64 conversation)
{
  PeopleOptions *self = g_object_new (MSG_TYPE_PEOPLE_OPTIONS, NULL);

  self->client = g_object_ref (client);
  self->contacts = g_object_ref (contacts);
  self->id = conversation;
  self->page = neo_page_new (_("People & options"), G_CALLBACK (on_back), self, &self->content);
  gtk_widget_set_parent (self->page, GTK_WIDGET (self));

  g_signal_connect (client, "changed", G_CALLBACK (on_changed), self);
  g_signal_connect_swapped (client, "notify::country", G_CALLBACK (reload), self);
  g_signal_connect_swapped (contacts, "changed", G_CALLBACK (reload), self);
  /* a provider names a chat later, or renames a group: the titles read again */
  g_signal_connect_object (msg_directory_get_default (), "changed", G_CALLBACK (reload), self, G_CONNECT_SWAPPED);
  /* blocked or unblocked here, in the list, or in the Phone: the row says which it is now */
  g_signal_connect_swapped (blocked_numbers_get_default (), "changed", G_CALLBACK (reload), self);
  reload (self);
  return GTK_WIDGET (self);
}
