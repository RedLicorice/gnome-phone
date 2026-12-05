/* The texts of a data file (Minerva's docs/superpowers/specs/2026-12-04-languages-design.md): a JSON file a package
 * ships holds its texts as English msgids of the package's gettext catalog; a reader translates them into the system
 * language before it fills them. What counts as a text is Minerva's i18n/extract-data.sh rule, the one that puts them
 * in the catalog (minerva_assistant.translate is the Python reader's copy). GLib and json-glib only. */
#pragma once

#include <json-glib/json-glib.h>

G_BEGIN_DECLS

/* A string is a text when it has a letter, and a blank, a letter outside ASCII, or is one word with a leading capital
 * and no "_" or "=" (a field name or a journal match is not a text). */
gboolean minerva_texts_is_text   (const char *s);

/* Every text under node made dgettext (domain, text), in place; a member whose name starts with "_" (documentation)
 * is left as it is, with everything under it. */
void     minerva_texts_translate (JsonNode *node, const char *domain);

G_END_DECLS
