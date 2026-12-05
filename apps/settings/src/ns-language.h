/* The system language (Minerva's minerva-language: languages.conf, the system locale and the user's AccountsService
 * language) and the voice language (`minerva-config voice languages`, voice.language), for Language and region and
 * the setup's first step. A new system language applies after a restart. */
#pragma once

#include <gio/gio.h>
#include <json-glib/json-glib.h>

/* `minerva-language list`: {current, default, languages: [{code, name}]} (valid during the call), NULL with `err` */
typedef void (*NsLanguagesDone) (JsonObject *list, const char *err, gpointer data);
void ns_language_list (GObject *owner, NsLanguagesDone done, gpointer data);

/* `pkexec minerva-language set CODE`: `done` gets whether it was set. `owner` is kept alive until then. */
typedef void (*NsLanguageSet) (gboolean ok, gpointer data);
void ns_language_set (GObject *owner, const char *code, NsLanguageSet done, gpointer data);

/* the code of the language this process speaks ("it" of it_IT.UTF-8), or `fallback` for the C locale */
char *ns_language_running (const char *fallback);

/* whether the system language waits for a restart: the list's current one is not the one this process speaks */
gboolean ns_language_pending (JsonObject *list);

/* the name of a language code in itself (the list's), the code when the list has no such language */
const char *ns_language_name (JsonObject *list, const char *code);

/* restarts the phone (logind) */
void ns_reboot (void);
