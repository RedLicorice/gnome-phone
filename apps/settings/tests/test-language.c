/* ns-language.c: the system language waits for a restart while the language this process speaks (its locale) is not
 * the system's current one; the C locale speaks the default language. */
#include "ns-language.h"

#include <locale.h>

static JsonObject *
list (const char *current)
{
  g_autofree char *text = g_strdup_printf ("{\"current\":\"%s\",\"default\":\"en\",\"languages\":"
                                           "[{\"code\":\"en\",\"name\":\"English\"},{\"code\":\"it\",\"name\":\"Italiano\"}]}",
                                           current);
  g_autoptr (JsonParser) p = json_parser_new ();
  g_assert_true (json_parser_load_from_data (p, text, -1, NULL));
  return json_object_ref (json_node_get_object (json_parser_get_root (p)));
}

static void
speaking (const char *lang)
{
  g_setenv ("LANGUAGE", "", TRUE);
  g_setenv ("LC_ALL", lang, TRUE);
  setlocale (LC_ALL, "");
}

static void
test_pending (void)
{
  g_autoptr (JsonObject) it = list ("it");
  g_autoptr (JsonObject) en = list ("en");
  speaking ("C");
  g_assert_true (ns_language_pending (it));
  g_assert_false (ns_language_pending (en));
  speaking ("it_IT.UTF-8");
  g_assert_false (ns_language_pending (it));
  g_assert_true (ns_language_pending (en));
  g_assert_cmpstr (ns_language_name (it, "it"), ==, "Italiano");
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/language/pending", test_pending);
  return g_test_run ();
}
