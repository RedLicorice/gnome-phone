/* The texts of Neo Prompt's data files are English msgids of minerva-config's catalog (common/minerva-texts.h): the
 * same strings the catalog's extractor takes are translated, identifiers and documentation are not. */
#include <locale.h>
#include <libintl.h>
#include <glib.h>

#include "minerva-texts.h"

static void
test_rule (void)
{
  const char *texts[] = { "Wake word", "Sensitivity (0-1)", "Prompt", "Perché", NULL };
  const char *not_texts[] = { "voice", "de.yesman.NeoVoice.desktop", "SYSLOG_IDENTIFIER",
                              "MESSAGE_ID=fc2e22bc6ee647b6b90729ab34a250b1", "42", "", NULL };

  for (guint i = 0; texts[i]; i++)
    g_assert_true (minerva_texts_is_text (texts[i]));
  for (guint i = 0; not_texts[i]; i++)
    g_assert_false (minerva_texts_is_text (not_texts[i]));
}

static void
test_translate (void)
{
  g_autofree char *root = g_dir_make_tmp ("np-texts-XXXXXX", NULL);
  g_autofree char *dir = g_build_filename (root, "locale", NULL);
  g_autofree char *messages = g_build_filename (dir, "it", "LC_MESSAGES", NULL);
  g_autofree char *mo_path = g_build_filename (messages, CONF_TEXT_DOMAIN ".mo", NULL);
  g_autofree char *mo = NULL;
  g_autoptr(JsonNode) node = NULL;
  JsonObject *o;
  gsize len = 0;

  if (!setlocale (LC_ALL, "it_IT.UTF-8"))   /* gettext speaks no language under C or C.UTF-8 */
    {
      g_test_skip ("no it_IT.UTF-8 locale here");
      return;
    }
  g_assert_true (g_file_get_contents (g_getenv ("CONF_TEXTS_MO"), &mo, &len, NULL));
  g_mkdir_with_parents (messages, 0700);
  g_assert_true (g_file_set_contents (mo_path, mo, len, NULL));
  bindtextdomain (CONF_TEXT_DOMAIN, dir);
  bind_textdomain_codeset (CONF_TEXT_DOMAIN, "UTF-8");

  node = json_from_string ("{\"_doc\": \"Edit {assistant}\", \"title\": \"Edit {assistant}\", \"kind\": \"Edit\","
                           " \"rows\": [\"Edit {assistant}\", \"edit\"]}", NULL);
  minerva_texts_translate (node, CONF_TEXT_DOMAIN);
  o = json_node_get_object (node);
  g_assert_cmpstr (json_object_get_string_member (o, "title"), ==, "Modifica {assistant}");
  g_assert_cmpstr (json_object_get_string_member (o, "_doc"), ==, "Edit {assistant}");
  g_assert_cmpstr (json_object_get_string_member (o, "kind"), ==, "Modifica");
  g_assert_cmpstr (json_array_get_string_element (json_object_get_array_member (o, "rows"), 0), ==,
                   "Modifica {assistant}");
  g_assert_cmpstr (json_array_get_string_element (json_object_get_array_member (o, "rows"), 1), ==, "edit");
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/texts/rule", test_rule);
  g_test_add_func ("/texts/translate", test_translate);
  return g_test_run ();
}
