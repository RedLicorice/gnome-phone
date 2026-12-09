/* Running `minerva-config` (and the other programs beside it); see ns-mc.h. */
#include "ns-mc.h"

#include <glib/gi18n.h>

#include <gio/gdesktopappinfo.h>

/* the program's path: `prog`'s own env var ("minerva-perm" -> MINERVA_PERM_BIN), else the directory the Minerva
 * packages install it in (MINERVA_BIN_DIR, the meson option minerva-bin-dir) */
static char *
prog_bin (const char *prog)
{
  g_autofree char *name = g_ascii_strup (prog, -1);
  for (char *p = name; *p; p++)
    if (*p == '-')
      *p = '_';
  g_autofree char *var = g_strconcat (name, "_BIN", NULL);
  const char *env = g_getenv (var);
  if (env && *env)
    return g_strdup (env);
  return g_build_filename (MINERVA_BIN_DIR, prog, NULL);
}

gboolean
ns_mc_prog_available (const char *prog)
{
  g_autofree char *bin = prog_bin (prog);
  return g_file_test (bin, G_FILE_TEST_IS_EXECUTABLE);
}

gboolean
ns_minerva_available (void)
{
  g_autofree char *bin = prog_bin ("minerva-config");
  gboolean there = g_file_test (bin, G_FILE_TEST_IS_EXECUTABLE);

  g_debug ("minerva-config: %s (%s)", bin, there ? "available" : "missing");
  return there;
}

/* the program's answer: its JSON in @parser when it exited 0 and printed one; else why not, in the return value */
static char *
answer_parse (GSubprocess *p, const char *out, const char *err, const GError *e, JsonParser *parser)
{
  gboolean ok = !e && g_subprocess_get_if_exited (p) && g_subprocess_get_exit_status (p) == 0;
  if (ok) {
    if (out && *out)
      json_parser_load_from_data (parser, out, -1, NULL);
    return NULL;
  }
  /* a --json answer says why on stdout: its "message", else its "error" (stderr may hold only a warning) */
  g_autoptr (JsonParser) failed = json_parser_new ();
  JsonNode *n = out && *out && json_parser_load_from_data (failed, out, -1, NULL) ? json_parser_get_root (failed) : NULL;
  if (n && JSON_NODE_HOLDS_OBJECT (n)) {
    JsonObject *o = json_node_get_object (n);
    const char *why = json_object_get_string_member_with_default (o, "message", NULL);
    if (!why || !*why)
      why = json_object_get_string_member_with_default (o, "error", NULL);
    if (why && *why)
      return g_strdup (why);
  }
  if (err && *err) {
    g_autofree char *copy = g_strdup (err);
    return g_strdup (g_strstrip (copy));
  }
  return g_strdup (e ? e->message : _ ("minerva-config failed"));
}

typedef struct {
  GObject      *owner;
  NsMcDone      done;        /* one of these two */
  NsMcListDone  list_done;
  gpointer      data;
} Job;

static void
job_done (GObject *src, GAsyncResult *res, gpointer data)
{
  Job *j = data;
  g_autofree char *out = NULL, *err = NULL;
  g_autoptr (GError) e = NULL;
  g_subprocess_communicate_utf8_finish (G_SUBPROCESS (src), res, &out, &err, &e);
  g_autoptr (JsonParser) parser = json_parser_new ();
  g_autofree char *why = answer_parse (G_SUBPROCESS (src), out, err, e, parser);
  JsonNode *n = json_parser_get_root (parser);
  JsonObject *root = n && JSON_NODE_HOLDS_OBJECT (n) ? json_node_get_object (n) : NULL;
  JsonArray *list = n && JSON_NODE_HOLDS_ARRAY (n) ? json_node_get_array (n) : NULL;
  if (j->done)
    j->done (root, why, j->data);
  else
    j->list_done (list, why, j->data);
  g_object_unref (j->owner);
  g_free (j);
}

/* `prog ARGS`, its output piped (and its input, with @stdin_text) */
static GSubprocess *
spawn (const char *prog, const char *const *args, gboolean with_stdin, GError **err)
{
  g_autofree char *bin = prog_bin (prog);
  g_autoptr (GPtrArray) argv = g_ptr_array_new ();
  g_ptr_array_add (argv, bin);
  for (guint i = 0; args[i]; i++)
    g_ptr_array_add (argv, (char *) args[i]);
  g_ptr_array_add (argv, NULL);
  return g_subprocess_newv ((const char *const *) argv->pdata,
                            G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE |
                            (with_stdin ? G_SUBPROCESS_FLAGS_STDIN_PIPE : G_SUBPROCESS_FLAGS_NONE), err);
}

static void
job_start (GObject *owner, const char *prog, const char *const *args, const char *stdin_text, Job *j)
{
  g_autoptr (GError) err = NULL;
  GSubprocess *p = spawn (prog, args, stdin_text != NULL, &err);
  if (!p) {
    if (j->done)
      j->done (NULL, err->message, j->data);
    else
      j->list_done (NULL, err->message, j->data);
    g_free (j);
    return;
  }
  j->owner = g_object_ref (owner);
  g_subprocess_communicate_utf8_async (p, stdin_text, NULL, job_done, j);
  g_object_unref (p);
}

void
ns_mc_run_bin (GObject *owner, const char *prog, const char *const *args, const char *stdin_text, NsMcDone done,
               gpointer data)
{
  Job *j = g_new0 (Job, 1);
  j->done = done;
  j->data = data;
  job_start (owner, prog, args, stdin_text, j);
}

void
ns_mc_run (GObject *owner, const char *const *args, const char *stdin_text, NsMcDone done, gpointer data)
{
  ns_mc_run_bin (owner, "minerva-config", args, stdin_text, done, data);
}

void
ns_mc_run_list (GObject *owner, const char *prog, const char *const *args, NsMcListDone done, gpointer data)
{
  Job *j = g_new0 (Job, 1);
  j->list_done = done;
  j->data = data;
  job_start (owner, prog, args, NULL, j);
}

/* ---- a program that prints one JSON object a line as things change ---- */

typedef struct {
  GObject          *owner;      /* not held: gone tells when it went */
  char             *key;        /* the watch's data on the owner */
  GSubprocess      *proc;
  GDataInputStream *in;
  GCancellable     *cancel;
  NsMcDone          each;
  gpointer          data;
  gboolean          gone;
} Watch;

static void
watch_free (Watch *w)
{
  g_object_unref (w->cancel);
  g_object_unref (w->in);
  g_object_unref (w->proc);
  g_free (w->key);
  g_free (w);
}

/* the owner is going: stop reading and end the program; the pending read frees the watch */
static void
watch_stop (gpointer data)
{
  Watch *w = data;
  w->gone = TRUE;
  g_cancellable_cancel (w->cancel);
  g_subprocess_force_exit (w->proc);
}

static void
watch_line (GObject *src, GAsyncResult *res, gpointer user)
{
  Watch *w = user;
  g_autoptr (GError) err = NULL;
  g_autofree char *line = g_data_input_stream_read_line_finish_utf8 (w->in, res, NULL, &err);
  if (!line) {          /* the program ended, or the owner went */
    if (!w->gone) {
      g_object_steal_data (w->owner, w->key);
      g_subprocess_force_exit (w->proc);
      w->each (NULL, err ? err->message : _ ("the program ended"), w->data);
    }
    watch_free (w);
    return;
  }
  g_autoptr (JsonParser) parser = json_parser_new ();
  JsonNode *root = json_parser_load_from_data (parser, line, -1, NULL) ? json_parser_get_root (parser) : NULL;
  if (root && JSON_NODE_HOLDS_OBJECT (root) && !w->gone)
    w->each (json_node_get_object (root), NULL, w->data);
  g_data_input_stream_read_line_async (w->in, G_PRIORITY_DEFAULT, w->cancel, watch_line, w);
}

void
ns_mc_watch_bin (GObject *owner, const char *prog, const char *const *args, NsMcDone each, gpointer data)
{
  g_autoptr (GError) err = NULL;
  GSubprocess *p = spawn (prog, args, FALSE, &err);
  if (!p) {
    each (NULL, err->message, data);
    return;
  }
  Watch *w = g_new0 (Watch, 1);
  w->owner = owner;
  w->proc = p;
  w->in = g_data_input_stream_new (g_subprocess_get_stdout_pipe (p));
  w->cancel = g_cancellable_new ();
  w->each = each;
  w->data = data;
  w->key = g_strdup_printf ("ns-mc-watch-%p", (void *) w);
  g_object_set_data_full (owner, w->key, w, watch_stop);
  g_data_input_stream_read_line_async (w->in, G_PRIORITY_DEFAULT, w->cancel, watch_line, w);
}

JsonNode *
ns_mc_run_sync (const char *prog, const char *const *args, char **err)
{
  g_autoptr (GError) e = NULL;
  g_autoptr (GSubprocess) p = spawn (prog, args, FALSE, &e);
  g_autofree char *out = NULL, *errs = NULL;
  g_autoptr (JsonParser) parser = json_parser_new ();
  if (p)
    g_subprocess_communicate_utf8 (p, NULL, NULL, &out, &errs, &e);
  g_autofree char *why = p ? answer_parse (p, out, errs, e, parser) : g_strdup (e->message);
  JsonNode *n = json_parser_get_root (parser);
  if (why || !n) {
    if (err)
      *err = why ? g_steal_pointer (&why) : g_strdup (_ ("no answer"));
    return NULL;
  }
  return json_node_copy (n);
}

const char *
ns_json_str (JsonObject *o, const char *member)
{
  return o && json_object_has_member (o, member) && JSON_NODE_HOLDS_VALUE (json_object_get_member (o, member)) &&
         json_object_get_string_member (o, member)
           ? json_object_get_string_member (o, member) : "";
}

JsonObject *
ns_json_obj (JsonObject *o, const char *member)
{
  return o && json_object_has_member (o, member) && JSON_NODE_HOLDS_OBJECT (json_object_get_member (o, member))
           ? json_object_get_object_member (o, member) : NULL;
}

JsonArray *
ns_json_arr (JsonObject *o, const char *member)
{
  return o && json_object_has_member (o, member) && JSON_NODE_HOLDS_ARRAY (json_object_get_member (o, member))
           ? json_object_get_array_member (o, member) : NULL;
}

gboolean
ns_prompt_installed (void)
{
  g_autoptr (GDesktopAppInfo) info = g_desktop_app_info_new ("de.yesman.NeoPrompt.desktop");
  return info != NULL;
}

gboolean
ns_prompt_open (const char *id, const char *person)
{
  g_autoptr (GDesktopAppInfo) info = g_desktop_app_info_new ("de.yesman.NeoPrompt.desktop");
  g_autoptr (GError) error = NULL;
  g_autoptr (GFile) file = NULL;
  g_autofree char *uri = NULL;
  GList files = { NULL, NULL, NULL };

  if (!info)
    {
      g_message ("neo-prompt is not installed");
      return FALSE;
    }
  uri = person && *person ? g_strdup_printf ("neoprompt://open/%s?person=%s", id, person)
                          : g_strdup_printf ("neoprompt://open/%s", id);
  file = g_file_new_for_uri (uri);
  files.data = file;
  if (!g_app_info_launch (G_APP_INFO (info), &files, NULL, &error))
    {
      g_message ("neo-prompt: %s", error ? error->message : "not launched");
      return FALSE;
    }
  return TRUE;
}
