/* The system language through Minerva's minerva-language (MINERVA_LANGUAGE, meson option minerva-language): `list`
 * as the user, `set` behind pkexec (its polkit action lets the phone's own user, without a prompt). */
#include "ns-language.h"

#include <glib/gi18n.h>
#include <string.h>

typedef struct {
  NsLanguagesDone done;
  gpointer        data;
  GObject        *owner;
} List;

static void
list_got (GObject *src, GAsyncResult *res, gpointer data)
{
  List *l = data;
  g_autofree char *out = NULL;
  g_autoptr (GError) error = NULL;
  g_autoptr (JsonParser) parser = json_parser_new ();
  if (!g_subprocess_communicate_utf8_finish (G_SUBPROCESS (src), res, &out, NULL, &error))
    l->done (NULL, error->message, l->data);
  else if (!g_subprocess_get_successful (G_SUBPROCESS (src)) || !json_parser_load_from_data (parser, out, -1, NULL)
           || !JSON_NODE_HOLDS_OBJECT (json_parser_get_root (parser)))
    l->done (NULL, _ ("Could not list the languages"), l->data);
  else
    l->done (json_node_get_object (json_parser_get_root (parser)), NULL, l->data);
  g_object_unref (l->owner);
  g_free (l);
}

void
ns_language_list (GObject *owner, NsLanguagesDone done, gpointer data)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GSubprocess) p = g_subprocess_new (G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE,
                                                &error, MINERVA_LANGUAGE, "list", NULL);
  if (!p) {
    done (NULL, error->message, data);
    return;
  }
  List *l = g_new0 (List, 1);
  *l = (List) { done, data, g_object_ref (owner) };
  g_subprocess_communicate_utf8_async (p, NULL, NULL, list_got, l);
}

typedef struct {
  NsLanguageSet done;
  gpointer      data;
  GObject      *owner;
} Set;

static void
set_done (GObject *src, GAsyncResult *res, gpointer data)
{
  Set *s = data;
  gboolean ok = g_subprocess_wait_check_finish (G_SUBPROCESS (src), res, NULL);
  s->done (ok, s->data);
  g_object_unref (s->owner);
  g_free (s);
}

void
ns_language_set (GObject *owner, const char *code, NsLanguageSet done, gpointer data)
{
  g_autoptr (GSubprocess) p = g_subprocess_new (G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_SILENCE,
                                                NULL, "pkexec", MINERVA_LANGUAGE, "set", code, NULL);
  if (!p) {
    done (FALSE, data);
    return;
  }
  Set *s = g_new0 (Set, 1);
  *s = (Set) { done, data, g_object_ref (owner) };
  g_subprocess_wait_check_async (p, NULL, set_done, s);
}

char *
ns_language_running (const char *fallback)
{
  const char *lang = g_get_language_names ()[0];
  if (!lang || !g_strcmp0 (lang, "C") || !g_strcmp0 (lang, "POSIX") || g_str_has_prefix (lang, "C."))
    return g_strdup (fallback);
  return g_strndup (lang, strcspn (lang, "_.@"));
}

gboolean
ns_language_pending (JsonObject *list)
{
  g_autofree char *running = ns_language_running (json_object_get_string_member_with_default (list, "default", ""));
  return g_strcmp0 (running, json_object_get_string_member_with_default (list, "current", "")) != 0;
}

const char *
ns_language_name (JsonObject *list, const char *code)
{
  JsonArray *a = json_object_has_member (list, "languages") ? json_object_get_array_member (list, "languages") : NULL;
  for (guint i = 0; a && i < json_array_get_length (a); i++) {
    JsonObject *o = json_array_get_object_element (a, i);
    if (!g_strcmp0 (json_object_get_string_member_with_default (o, "code", ""), code))
      return json_object_get_string_member_with_default (o, "name", code);
  }
  return code;
}

void
ns_reboot (void)
{
  g_autoptr (GDBusConnection) sys = g_bus_get_sync (G_BUS_TYPE_SYSTEM, NULL, NULL);
  if (sys)
    g_dbus_connection_call (sys, "org.freedesktop.login1", "/org/freedesktop/login1", "org.freedesktop.login1.Manager",
                            "Reboot", g_variant_new ("(b)", TRUE), NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
}
