/* The logic of the Minerva parts of Contacts that needs neither GTK nor a running minerva-config: the texts of the
 * data with their {names} filled in. Tested on its own (tests/test-ct-mnv.c). */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

/* @tpl with each "{key}" replaced by its value; @pairs are key, value, key, value … NULL. A key not in @pairs stays. */
char      *ct_mnv_format (const char *tpl, const char *const *pairs);

/* the autonomy flags that are on, as `people role-set` takes them: comma-separated in the canonical order (read,
 * write, call), "" for none */
char      *ct_mnv_autonomy_join (gboolean read, gboolean write, gboolean call);

G_END_DECLS
