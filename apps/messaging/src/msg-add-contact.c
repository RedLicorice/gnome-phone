/* Adding someone to the contacts (msg-add-contact.h). */
#include "msg-add-contact.h"
#include "contacts-app.h"
#include "msg-avatar.h"

#include <glib/gi18n.h>
#include <neo.h>

gboolean
msg_contact_can_add (const MsgPerson *person)
{
  return person && !person->is_contact && person->destination && *person->destination && contacts_app_installed ();
}

static void
on_response (NeoDialog *dialog, int response, gpointer data)
{
  if (response == NEO_RESPONSE_OK)
    contacts_app_insert_or_edit (GTK_WIDGET (dialog), g_object_get_data (G_OBJECT (dialog), "destination"));
}

void
msg_contact_confirm_add (GtkWidget *from, const MsgPerson *person)
{
  NeoDialog *dialog = neo_dialog_new (_("Add to Contacts?"));
  GtkWidget *avatar = msg_avatar_new (MSG_AVATAR_ROW);

  /* the destination as it is stored (getNormalizedDestination) */
  msg_avatar_set_person (MSG_AVATAR (avatar), person->name, person->identifier, person->photo);
  neo_row_set_leading (neo_row_new (neo_dialog_add_list (dialog), NULL, NULL, person->destination, NULL), avatar);
  neo_dialog_add_button (dialog, _("Cancel"), NEO_RESPONSE_CANCEL);
  neo_dialog_add_button (dialog, _("Add contact"), NEO_RESPONSE_OK);
  g_object_set_data_full (G_OBJECT (dialog), "destination", g_strdup (person->destination), g_free);
  g_signal_connect (dialog, "response", G_CALLBACK (on_response), NULL);
  neo_dialog_present (dialog, from);
}

void
msg_contact_show_or_add (GtkWidget *from, const MsgPerson *person)
{
  if (!person)
    return;
  if (person->is_contact)
    contacts_app_view (from, person->identifier);
  else if (msg_contact_can_add (person))
    msg_contact_confirm_add (from, person);
}
