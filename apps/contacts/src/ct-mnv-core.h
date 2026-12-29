/* The logic of the Minerva parts of Contacts that needs neither GTK nor a running minerva-config: the texts of the
 * data with their {names} filled in. Tested on its own (tests/test-ct-mnv.c). */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

/* @tpl with each "{key}" replaced by its value; @pairs are key, value, key, value … NULL. A key not in @pairs stays. */
char      *ct_mnv_format (const char *tpl, const char *const *pairs);

G_END_DECLS
