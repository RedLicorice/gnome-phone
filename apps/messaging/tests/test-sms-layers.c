/* messaging.conf in its configuration layers (Minerva's docs/packaging.md, "Configuration"): the owner's file holds
 * only the keys he changed, over the package's defaults; a layer that changes is read again. */
#include <glib.h>
#include <glib/gstdio.h>
#include <libintl.h>
#include <locale.h>

#include "../src/sms-provider.h"

static void
write (const char *dir, const char *name, const char *text)
{
  g_autofree char *path = g_build_filename (dir, name, NULL);

  g_mkdir_with_parents (dir, 0700);
  g_assert_true (g_file_set_contents (path, text, -1, NULL));
}

static void
test_layers (void)
{
  g_autofree char *root = g_dir_make_tmp ("sms-layers-XXXXXX", NULL);
  g_autofree char *shipped = g_build_filename (root, "shipped", NULL);
  g_autofree char *user = g_build_filename (root, "user", NULL);
  g_autofree char *layers = g_strdup_printf ("shipped_dir = %s\ndevice_dir = %s/device\nsystem_dir = %s/etc\n"
                                             "user_dir = %s\n", shipped, root, root, user);
  g_autofree char *text = NULL;

  write (root, "layers.conf", layers);
  g_autofree char *conf = g_build_filename (root, "layers.conf", NULL);
  g_setenv ("MINERVA_LAYERS_CONF", conf, TRUE);
  g_unsetenv ("MINERVA_MESSAGING_CONF");
  g_setenv ("MINERVA_CONFIG_BIN", "/nonexistent/minerva-config", TRUE);   /* no channel registry */
  write (shipped, "messaging.conf", "[live]\ncancelled = Annullato  ; the shipped word\nunheard = Non ho capito\n");
  write (user, "messaging.conf", "[live]\ncancelled = Lasciato stare\n");

  text = sms_provider_text ("live", "cancelled");
  g_assert_cmpstr (text, ==, "Lasciato stare");   /* the owner's key */
  g_clear_pointer (&text, g_free);
  text = sms_provider_text ("live", "unheard");
  g_assert_cmpstr (text, ==, "Non ho capito");    /* the package's, which the owner did not change */
  g_clear_pointer (&text, g_free);

  write (user, "messaging.conf", "[live]\n");     /* he takes his change back: the package's word again */
  text = sms_provider_text ("live", "cancelled");
  g_assert_cmpstr (text, ==, "Annullato");
}

/* the texts are English msgids of minerva-config's catalog (Minerva's docs/superpowers/specs/2026-12-04-languages-design.md):
 * the app shows them in the system language, and a text the owner wrote himself as it is */
static void
test_translated (void)
{
  g_autofree char *root = g_dir_make_tmp ("sms-texts-XXXXXX", NULL);
  g_autofree char *dir = g_build_filename (root, "locale", NULL);
  g_autofree char *messages = g_build_filename (dir, "it", "LC_MESSAGES", NULL);
  g_autofree char *mo = NULL;
  g_autofree char *mo_path = g_build_filename (messages, CONF_TEXT_DOMAIN ".mo", NULL);
  g_autofree char *conf = g_build_filename (root, "messaging.conf", NULL);
  g_autofree char *text = NULL;
  gsize len = 0;

  g_assert_true (g_file_get_contents (g_getenv ("CONF_TEXTS_MO"), &mo, &len, NULL));
  g_mkdir_with_parents (messages, 0700);
  g_assert_true (g_file_set_contents (mo_path, mo, len, NULL));
  if (!setlocale (LC_ALL, "it_IT.UTF-8"))   /* gettext speaks no language under C or C.UTF-8 */
    {
      g_test_skip ("no it_IT.UTF-8 locale here");
      return;
    }
  bindtextdomain (CONF_TEXT_DOMAIN, dir);
  bind_textdomain_codeset (CONF_TEXT_DOMAIN, "UTF-8");

  write (root, "messaging.conf", "[live]\nunheard = \"Didn't catch that\"\nmine = Lasciato stare\n");
  g_setenv ("MINERVA_MESSAGING_CONF", conf, TRUE);   /* one file: the layers were read once, by the test above */

  text = sms_provider_text ("live", "unheard");
  g_assert_cmpstr (text, ==, "Non ho capito");    /* the package's English text, translated */
  g_clear_pointer (&text, g_free);
  text = sms_provider_text ("live", "mine");
  g_assert_cmpstr (text, ==, "Lasciato stare");   /* the owner's own words */
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/sms-provider/layers", test_layers);
  g_test_add_func ("/sms-provider/translated", test_translated);
  return g_test_run ();
}
