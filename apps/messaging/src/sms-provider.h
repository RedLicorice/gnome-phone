/* Who a destination belongs to. A conversation is addressed by a destination string, and a destination that
 * starts with a provider's address (``echo:+39333...``, ``agent:Minerva``) is that provider's, not the modem's: it
 * never touches SMS and its messages arrive and leave through the provider's process.
 *
 * The addresses are data. Each messaging channel's section (address, label, flags) is its manifest's "messaging"
 * object in the channel registry, which ``minerva-config channels --json`` prints (Minerva's docs/channels.md); it is
 * asked once per process. ``messaging.conf``'s layers (``[agent]``, and any key an owner changed in a channel's
 * section) go over them, read again when a layer changes. Nothing here names a channel. With neither, the registry
 * is empty and only the agent's built-in prefix keeps working, which is what a phone without the providers does. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

/* the destination's provider: its id, or NULL when no registered address fits */
char *sms_provider_owner (const char *destination);

/* the part of the destination after the provider's address, or NULL */
char *sms_provider_chat (const char *destination);

/* TRUE when the destination belongs to a provider at all */
gboolean sms_provider_is (const char *destination);

/* the group a conversation is listed under, from its destinations: the provider's id when the conversation is with
 * one provider's chat alone, else NULL (plain SMS/MMS, and groups of people) */
char *sms_provider_group (const char * const *destinations);

/* a provider's keys, from its section: the label to show, and how to treat a name it sends */
char *sms_provider_label (const char *provider_id);
gboolean sms_provider_flag (const char *provider_id, const char *key);
/* any key of a provider's section, trimmed, or NULL; its address */
char *sms_provider_value (const char *provider_id, const char *key);
char *sms_provider_address (const char *provider_id);
/* a text of any section ([agents] bubble_label, say) without the quotes that keep its spaces, translated into the
 * system language (CONF_TEXT_DOMAIN: messaging.conf's texts are English msgids), or NULL */
char *sms_provider_text (const char *section, const char *key);

/* a scalar of provider @provider_id's manifest at the dotted @path ("contact.impp"), or NULL: the registry's other
 * parts, beyond its "messaging" section */
char *sms_provider_manifest_text (const char *provider_id, const char *path);

/* @destination as a person's card holds it: "<impp>:<chat>", the impp the channel's manifest names (contact.impp,
 * the network's, shared by every channel of that network: a bot and an account), else the provider's id; NULL for a
 * destination of no provider */
char *sms_provider_handle (const char *destination);

/* every section that declares an address, as provider ids (the caller frees) */
GStrv sms_provider_ids (void);

/* the file being read (``MINERVA_MESSAGING_CONF``, else the phone's config dir) */
const char *sms_provider_conf_path (void);

/* forget what was read: the next call asks for the channels and reads the file again */
void sms_provider_reload (void);
/* another of the phone's INI files (``key = value  ; comment``) as a GKeyFile, or NULL */
GKeyFile *sms_provider_load_ini (const char *path);

G_END_DECLS
