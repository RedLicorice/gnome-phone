/* ns-gsettings: GSettings of a schema that may not be installed (a phone without the app that owns it). No widgets. */
#pragma once

#include <gio/gio.h>

/* a settings schema if it is installed, else NULL */
GSettings *ns_settings (const char *schema);
gboolean   ns_settings_exists (const char *schema);
/* whether the installed schema has `key` (an older one may not) */
gboolean   ns_has_key (GSettings *s, const char *key);
