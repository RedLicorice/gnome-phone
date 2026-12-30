/* NeoDialog: an Android alert dialog, drawn inside the app's own window (neo_window_new) over a 60 % black scrim.
 *
 * A 28 dp-cornered card in surfaceContainerHighest: an optional title, a message or any content, and text buttons
 * at the bottom end. It comes in with Android's Animation.Material.Dialog (alpha 0 -> 1 while rising 20 dp, 220 ms,
 * the standard curve) and leaves the same way (alpha 1 -> 0 while rising 10 dp, 150 ms, standard-accelerate).
 *
 *   NeoDialog *d = neo_dialog_new ("Label");
 *   neo_dialog_set_content (d, entry);
 *   neo_dialog_add_button (d, "Cancel", NEO_RESPONSE_CANCEL);
 *   neo_dialog_add_button (d, "OK", NEO_RESPONSE_OK);
 *   g_signal_connect (d, "response", G_CALLBACK (on_label_response), self);
 *   neo_dialog_present (d, GTK_WIDGET (self));
 *
 * "response" fires once with the button's response (a tap on the scrim, Escape or Back give NEO_RESPONSE_CANCEL),
 * then the dialog animates out and destroys itself. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

enum {
  NEO_RESPONSE_CANCEL = -1,
  NEO_RESPONSE_OK = 1,
};

#define NEO_TYPE_DIALOG (neo_dialog_get_type ())
G_DECLARE_FINAL_TYPE (NeoDialog, neo_dialog, NEO, DIALOG, GtkWidget)

NeoDialog *neo_dialog_new          (const char *title);
void       neo_dialog_set_message  (NeoDialog *self, const char *message);
void       neo_dialog_set_content  (NeoDialog *self, GtkWidget *content);
/* buttons are added from the start: Android puts the negative one before the positive one */
GtkWidget *neo_dialog_add_button   (NeoDialog *self, const char *label, int response);
/* asked before a button's `response` is taken: FALSE keeps the dialog open (a name that is taken: `accept` says so) */
typedef gboolean (*NeoDialogAccept) (NeoDialog *self, int response, gpointer data);
void       neo_dialog_set_accept   (NeoDialog *self, NeoDialogAccept accept, gpointer data);
/* the card's own padding off (the time picker draws its header to the edges) */
void       neo_dialog_set_flush    (NeoDialog *self, gboolean flush);
/* shows it over the window `parent` is in */
void       neo_dialog_present      (NeoDialog *self, GtkWidget *parent);
/* answers with `response` and closes, as a button would */
void       neo_dialog_respond      (NeoDialog *self, int response);

/* what went wrong, told in a popup over `parent`'s window: `title` a short sentence, `message` (or NULL) the details,
 * one OK. Never a line inside the page: every app tells a failure this way. */
void       neo_dialog_alert        (GtkWidget *parent, const char *title, const char *message);
/* the same for an action that failed with `why`, unless `why` is the owner's own no ("did not approve", "refused",
 * "cancel"): he said it himself, so nothing is shown */
void       neo_dialog_failed       (GtkWidget *parent, const char *title, const char *why);
gboolean   neo_dialog_is_refusal   (const char *why);

/* Signals: "response" (int) */

G_END_DECLS
