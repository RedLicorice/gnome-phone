/* cam-dialogs: see cam-dialogs.h. */
#include "cam-dialogs.h"

#include <glib/gi18n.h>
#include <neo.h>

/* ---- the location prompt --------------------------------------------------------------------------------------- */

typedef struct {
  CamLocationDone done;
  gpointer        data;
} LocationAsk;

static void
ask_free (gpointer data, GClosure *closure)
{
  g_free (data);
}

static void
on_location_response (NeoDialog *dialog, int response, LocationAsk *ask)
{
  ask->done (response == NEO_RESPONSE_OK, ask->data);
}

void
cam_location_dialog (GtkWidget *parent, CamLocationDone done, gpointer data)
{
  NeoDialog *dialog = neo_dialog_new (_("Add photo and video locations"));
  LocationAsk *ask = g_new0 (LocationAsk, 1);

  ask->done = done;
  ask->data = data;
  neo_dialog_set_message (dialog, _("Map your memories by including location metadata with each capture."));
  neo_dialog_add_button (dialog, _("Later"), NEO_RESPONSE_CANCEL);
  neo_dialog_add_button (dialog, _("Turn on"), NEO_RESPONSE_OK);
  g_signal_connect_data (dialog, "response", G_CALLBACK (on_location_response), ask, ask_free, 0);
  neo_dialog_present (dialog, parent);
}

/* ---- the passphrase -------------------------------------------------------------------------------------------- */

typedef struct {
  GtkWidget         *entry;
  CamPassphraseDone  done;
  gpointer           data;
} PassphraseAsk;

static void
on_passphrase_response (NeoDialog *dialog, int response, PassphraseAsk *ask)
{
  /* GtkPasswordEntry keeps its text in secure memory; this copy is the caller's to wipe */
  char *passphrase = response == NEO_RESPONSE_OK ? g_strdup (gtk_editable_get_text (GTK_EDITABLE (ask->entry))) : NULL;

  ask->done (passphrase, ask->data);
}

static void
on_passphrase_activate (GtkPasswordEntry *entry, NeoDialog *dialog)
{
  neo_dialog_respond (dialog, NEO_RESPONSE_OK);
}

void
cam_passphrase_dialog (GtkWidget *parent, const char *message, CamPassphraseDone done, gpointer data)
{
  NeoDialog *dialog = neo_dialog_new (_("Passphrase"));
  GtkWidget *entry = gtk_password_entry_new ();
  PassphraseAsk *ask = g_new0 (PassphraseAsk, 1);

  gtk_password_entry_set_show_peek_icon (GTK_PASSWORD_ENTRY (entry), TRUE);
  gtk_widget_add_css_class (entry, "neo-entry");
  gtk_widget_set_hexpand (entry, TRUE);
  g_signal_connect (entry, "activate", G_CALLBACK (on_passphrase_activate), dialog);
  neo_dialog_set_message (dialog, message);
  neo_dialog_set_content (dialog, entry);
  neo_dialog_add_button (dialog, _("Cancel"), NEO_RESPONSE_CANCEL);
  neo_dialog_add_button (dialog, _("Import"), NEO_RESPONSE_OK);
  ask->entry = entry;
  ask->done = done;
  ask->data = data;
  g_signal_connect_data (dialog, "response", G_CALLBACK (on_passphrase_response), ask, ask_free, 0);
  neo_dialog_present (dialog, parent);
}
