/* gp-appmem KEY...: the memory each app in recents uses, printed as JSON {KEY: bytes}.
 *
 * A KEY is a window's process id, or "waydroid.PACKAGE" for an Android app. Recents (the extension's recents.js) runs
 * this in a process of its own under a timeout: reading /proc of a process stuck in the kernel blocks whoever reads it,
 * and that must never be the shell (its gestures would stop). A helper that hangs only leaves the figures out.
 *
 * An app's memory is the proportional set size (PSS) of its process and every process it started (a browser's web
 * processes): pages shared between processes are split among them, so the apps' figures add up. */
#include <stdio.h>
#include <string.h>

#include <json-glib/json-glib.h>

#define WAYDROID "waydroid."

static gboolean
is_number (const char *s)
{
  if (!*s)
    return FALSE;
  for (; *s; s++)
    if (!g_ascii_isdigit (*s))
      return FALSE;
  return TRUE;
}

/* The process ids in /proc */
static GPtrArray *
processes (void)
{
  GPtrArray *pids = g_ptr_array_new_with_free_func (g_free);
  g_autoptr (GDir) dir = g_dir_open ("/proc", 0, NULL);
  const char *name;

  while (dir && (name = g_dir_read_name (dir)))
    if (is_number (name))
      g_ptr_array_add (pids, g_strdup (name));
  return pids;
}

static char *
read_proc (const char *pid, const char *file)
{
  g_autofree char *path = g_build_filename ("/proc", pid, file, NULL);
  char *data = NULL;

  return g_file_get_contents (path, &data, NULL, NULL) ? data : NULL;
}

/* The kB figure of the line "@field: N kB" in @text, in bytes; 0 when there is none */
static guint64
kb_field (const char *text, const char *field)
{
  g_autofree char *prefix = g_strconcat (field, ":", NULL);
  guint64 kb = 0;

  for (const char *line = text; line; line = strchr (line, '\n') ? strchr (line, '\n') + 1 : NULL)
    if (g_str_has_prefix (line, prefix)) {
      if (sscanf (line + strlen (prefix), " %" G_GUINT64_FORMAT " kB", &kb) != 1)
        kb = 0;
      break;
    }
  return kb * 1024;
}

/* Every process's children (pid -> GPtrArray of pids), from the parent pid in /proc/PID/stat */
static GHashTable *
children_by_parent (GPtrArray *pids)
{
  GHashTable *kids = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, (GDestroyNotify) g_ptr_array_unref);

  for (guint i = 0; i < pids->len; i++) {
    const char *pid = pids->pdata[i];
    g_autofree char *stat = read_proc (pid, "stat");
    /* the command name is in parentheses and may hold spaces: the fields after it start at the last ')' */
    const char *rest = stat ? strrchr (stat, ')') : NULL;
    g_autofree char *parent = NULL;
    int ppid;
    GPtrArray *siblings;

    if (!rest || sscanf (rest + 1, " %*s %d", &ppid) != 1)
      continue;
    parent = g_strdup_printf ("%d", ppid);
    siblings = g_hash_table_lookup (kids, parent);
    if (!siblings) {
      siblings = g_ptr_array_new ();
      g_hash_table_insert (kids, g_steal_pointer (&parent), siblings);
    }
    g_ptr_array_add (siblings, (gpointer) pid);
  }
  return kids;
}

static guint64
tree_pss (const char *pid, GHashTable *kids)
{
  g_autoptr (GPtrArray) todo = g_ptr_array_new ();
  guint64 total = 0;

  g_ptr_array_add (todo, (gpointer) pid);
  while (todo->len) {
    const char *p = g_ptr_array_steal_index (todo, todo->len - 1);
    g_autofree char *rollup = read_proc (p, "smaps_rollup");
    GPtrArray *children = g_hash_table_lookup (kids, p);

    total += rollup ? kb_field (rollup, "Pss") : 0;
    if (children)
      g_ptr_array_extend (todo, children, NULL, NULL);
  }
  return total;
}

/* An Android app runs in Waydroid's container under Android's own uids: the process that opened the window is only
 * waydroid's bridge, the same for every app. Count the package's processes ("pkg" and "pkg:service"); their smaps are
 * not ours to read, so their private memory from status (RssAnon), which anyone may read. */
static guint64
android_app (const char *package, GPtrArray *pids)
{
  g_autofree char *service = g_strconcat (package, ":", NULL);
  guint64 total = 0;

  for (guint i = 0; i < pids->len; i++) {
    /* the command line's first argument ends at its NUL */
    g_autofree char *cmdline = read_proc (pids->pdata[i], "cmdline");
    g_autofree char *status = NULL;

    if (!cmdline || (strcmp (cmdline, package) != 0 && !g_str_has_prefix (cmdline, service)))
      continue;
    status = read_proc (pids->pdata[i], "status");
    total += status ? kb_field (status, "RssAnon") : 0;
  }
  return total;
}

int
main (int argc, char **argv)
{
  g_autoptr (GPtrArray) pids = processes ();
  g_autoptr (GHashTable) kids = children_by_parent (pids);
  g_autoptr (JsonObject) result = json_object_new ();
  g_autoptr (JsonNode) root = json_node_new (JSON_NODE_OBJECT);
  g_autofree char *out = NULL;

  for (int i = 1; i < argc; i++) {
    const char *key = argv[i];
    guint64 total;

    if (g_str_has_prefix (key, WAYDROID))
      total = android_app (key + strlen (WAYDROID), pids);
    else if (is_number (key))
      total = tree_pss (key, kids);
    else
      continue;
    if (total)
      json_object_set_int_member (result, key, (gint64) total);
  }
  json_node_set_object (root, result);
  out = json_to_string (root, FALSE);
  puts (out);
  return 0;
}
