/* See minerva-texts.h. */
#include "minerva-texts.h"

#include <libintl.h>
#include <string.h>

gboolean
minerva_texts_is_text (const char *s)
{
  gboolean letter = FALSE, blank = FALSE, foreign = FALSE;

  if (!s || !g_utf8_validate (s, -1, NULL))
    return FALSE;
  for (const char *p = s; *p; p = g_utf8_next_char (p))
    {
      gunichar c = g_utf8_get_char (p);

      letter |= g_unichar_isalpha (c);
      blank |= g_unichar_isspace (c);
      foreign |= c > 0x7f;
    }
  if (!letter)
    return FALSE;
  return blank || foreign || (g_unichar_isupper (g_utf8_get_char (s)) && !strpbrk (s, "_="));
}

void
minerva_texts_translate (JsonNode *node, const char *domain)
{
  if (JSON_NODE_HOLDS_OBJECT (node))
    {
      JsonObject *o = json_node_get_object (node);
      g_autoptr(GList) members = json_object_get_members (o);

      for (GList *l = members; l; l = l->next)
        if (((const char *) l->data)[0] != '_')
          minerva_texts_translate (json_object_get_member (o, l->data), domain);
    }
  else if (JSON_NODE_HOLDS_ARRAY (node))
    {
      JsonArray *array = json_node_get_array (node);

      for (guint i = 0; i < json_array_get_length (array); i++)
        minerva_texts_translate (json_array_get_element (array, i), domain);
    }
  else if (JSON_NODE_HOLDS_VALUE (node) && json_node_get_value_type (node) == G_TYPE_STRING
           && minerva_texts_is_text (json_node_get_string (node)))
    {
      const char *text = json_node_get_string (node);
      const char *translated = dgettext (domain, text);

      if (translated != text)
        {
          g_autofree char *copy = g_strdup (translated);   /* set_string frees the old text, which may be the key */

          json_node_set_string (node, copy);
        }
    }
}
