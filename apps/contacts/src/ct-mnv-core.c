/* The logic of the Minerva parts of Contacts (ct-mnv-core.h). */
#include "ct-mnv-core.h"

char *
ct_mnv_format (const char *tpl, const char *const *pairs)
{
  GString *out = g_string_new (tpl ? tpl : "");

  for (guint i = 0; pairs && pairs[i] && pairs[i + 1]; i += 2)
    {
      g_autofree char *mark = g_strdup_printf ("{%s}", pairs[i]);

      g_string_replace (out, mark, pairs[i + 1], 0);
    }
  return g_string_free (out, FALSE);
}

char *
ct_mnv_autonomy_join (gboolean read, gboolean write, gboolean call)
{
  const struct { gboolean on; const char *id; } flags[] = { { read, "read" }, { write, "write" }, { call, "call" } };
  GString *out = g_string_new (NULL);

  for (guint i = 0; i < G_N_ELEMENTS (flags); i++)
    if (flags[i].on)
      g_string_append_printf (out, "%s%s", out->len ? "," : "", flags[i].id);
  return g_string_free (out, FALSE);
}
