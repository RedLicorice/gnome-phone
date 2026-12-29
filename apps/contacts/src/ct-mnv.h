/* Contacts' one door to Minerva. Every call the Contacts app makes about a contact's notebook, voice or face samples
 * goes through this file and nothing else: they run `minerva-config people … --json`, and `minerva-config messaging …
 * --json` for the chats that become contacts, through Neo Settings' ns-mc.c.
 *
 * A person is an address book contact: the contact's UID is the person's id everywhere (voiceprint, face samples,
 * memory notebook). There is no archive of people beside the address book.
 *
 * Every call is asynchronous and answers (@root, @error): @error is NULL when it was done, else the message to show
 * (the program failed, or minerva-config refused: {"ok": false, "error": …}); @root is valid during the callback.
 * The texts, sizes and intervals are data: the "contacts" part of `people ui` (config/minerva_config/people_ui.json);
 * ct_mnv_text and ct_mnv_int read them once ct_mnv_ui_load has answered. */
#pragma once

#include <gio/gio.h>
#include <json-glib/json-glib.h>

#include "ct-contact.h"

G_BEGIN_DECLS

typedef void (*CtMnvDone) (JsonObject *root, const char *error, gpointer data);

/* whether `minerva-config` is installed: without it, none of the Minerva parts of Contacts shows */
gboolean    ct_mnv_available (void);

/* `people ui`, once per process; @done (or NULL) runs when it is here (at once when it already is). FALSE texts
 * until then. */
void        ct_mnv_ui_load  (GObject *owner, CtMnvDone done, gpointer data);
gboolean    ct_mnv_ui_ready (void);
/* a text of the data's "contacts" part, "" when it has none; the same with {name}-style fields filled in by
 * @pairs (key, value … NULL) */
const char *ct_mnv_text     (const char *key);
char       *ct_mnv_textf    (const char *key, const char *const *pairs);
int         ct_mnv_int      (const char *key);
/* how a chat channel id is written and read on a card, as Minerva's memory service does (the data's
 * im_write_field, im_read_fields); not usable (im_form_usable) until the data is here or when it has none */
const ImForm *ct_mnv_im_form (void);
double      ct_mnv_double   (const char *key);
/* the data's list under "contacts" (the channels), borrowed, NULL when absent */
JsonArray  *ct_mnv_list     (const char *key);
/* a messaging channel of the data's channel_list ({id, legacy_property, impp, title, hint, number_based}) by its
 * id, borrowed, NULL when it has none; and the IMPP scheme its ids are written with on a card (its "impp", else its
 * id) */
JsonObject *ct_mnv_channel        (const char *id);
const char *ct_mnv_channel_scheme (JsonObject *channel);

/* the person of the contact @uid: {"person": {id, voiceprint, faces}, "role": {…}}; every contact is one */
void ct_mnv_by_contact  (GObject *owner, const char *uid, CtMnvDone done, gpointer data);
/* signs @role and the @autonomy flags (comma-separated, "" for none) onto the contact's card, once the owner approved it on
 * the gate sheet: {role, autonomy} */
void ct_mnv_role_set    (GObject *owner, const char *uid, const char *role, const char *autonomy, CtMnvDone done,
                         gpointer data);
/* the notebook's text: {"text"} */
void ct_mnv_notebook    (GObject *owner, const char *uid, CtMnvDone done, gpointer data);
/* empties the notebook: {"text": ""} */
void ct_mnv_notebook_clear (GObject *owner, const char *uid, CtMnvDone done, gpointer data);
/* the voice service: {running, enrolling, person, got, need, voices, learn{learned, needed}} */
void ct_mnv_voice_status (GObject *owner, CtMnvDone done, gpointer data);
void ct_mnv_voice_enroll (GObject *owner, const char *uid, const char *consent, CtMnvDone done, gpointer data);
void ct_mnv_voice_forget (GObject *owner, const char *uid, CtMnvDone done, gpointer data);
/* the opt-in to learn the voice with the PIN, and the learned clips */
void ct_mnv_voice_learn  (GObject *owner, const char *uid, gboolean on, const char *consent, CtMnvDone done,
                          gpointer data);
void ct_mnv_clips_forget (GObject *owner, const char *uid, CtMnvDone done, gpointer data);
/* the contact's voiceprint and face samples, once the contact itself is gone (deleted, or merged into another):
 * {id, faces_removed, voice_forgotten, notes} */
void ct_mnv_forget      (GObject *owner, const char *uid, CtMnvDone done, gpointer data);

/* The memory service's side of deleting or merging a whole contact. No app asks the shell's sheets: minerva-config
 * asks the memory service for the intent and the owner's approval of its sentence through the token service (the
 * platform's gate sheet, finger then PIN, whose method, timing and texts are the token service's data), keeps the
 * approval, and answers {"intent": id} once the owner said yes (a no: the refusal's text). After the address book
 * did its part, the commit presents it. ct_mnv_memory_configured: whether this phone has the Contacts app's identity
 * (`people ui` contacts.memory_ops); without it there is no memory service to tell. */
gboolean ct_mnv_memory_configured (void);
void ct_mnv_contact_approve_delete (GObject *owner, const char *uid, CtMnvDone done, gpointer data);
void ct_mnv_contact_approve_merge  (GObject *owner, const char *from, const char *to, CtMnvDone done, gpointer data);
void ct_mnv_contact_commit         (GObject *owner, const char *intent, CtMnvDone done, gpointer data);

/* The messaging providers' chats that become contacts (`minerva-config messaging … --json`): a provider imports when
 * its channel says so (`messaging list` "import": contact-import of the channel's messaging section). Every ct_mnv_ui_load
 * reads the list again in the background; ct_mnv_imports_load answers with no root once there is one (at once when
 * it is here). ct_mnv_imports is then those providers ({id, label, …}, borrowed), NULL before. */
void        ct_mnv_imports_load    (GObject *owner, CtMnvDone done, gpointer data);
JsonArray  *ct_mnv_imports         (void);
/* one provider of that list by its id, NULL when it does not import */
JsonObject *ct_mnv_import_provider (const char *id);
/* a provider's chats with one person, never a group: {chats: [{chat, label, name, contact, …}]} */
void ct_mnv_user_chats   (GObject *owner, const char *provider, CtMnvDone done, gpointer data);
/* what one of them gives a new contact: {name, phone, channel, channel_id, photo} (photo: a local file, or "") */
void ct_mnv_chat_contact (GObject *owner, const char *provider, const char *chat, CtMnvDone done, gpointer data);

G_END_DECLS
