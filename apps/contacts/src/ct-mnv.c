/* Contacts' one door to Minerva (ct-mnv.h). */
#include "ct-mnv.h"
#include "ct-mnv-core.h"

#include "ns-mc.h"

#include <string.h>

static JsonObject *ui;          /* `people ui` once per process: the texts do not change under a running app */
static JsonArray *imports;      /* the providers whose chats import (`messaging list` "import"), read again with every
                                 * ct_mnv_ui_load */
static gboolean imports_loading;

static void imports_fetch (GObject *owner, CtMnvDone done, gpointer data);

gboolean
ct_mnv_available (void)
{
  return ns_minerva_available ();
}

/* ---- the data ---- */

static JsonObject *
contacts_part (void)
{
  return ui ? ns_json_obj (ui, "contacts") : NULL;
}

const char *
ct_mnv_text (const char *key)
{
  return ns_json_str (contacts_part (), key);
}

char *
ct_mnv_textf (const char *key, const char *const *pairs)
{
  return ct_mnv_format (ct_mnv_text (key), pairs);
}

int
ct_mnv_int (const char *key)
{
  JsonObject *part = contacts_part ();

  return part ? (int) json_object_get_int_member_with_default (part, key, 0) : 0;
}

double
ct_mnv_double (const char *key)
{
  JsonObject *part = contacts_part ();

  return part ? json_object_get_double_member_with_default (part, key, 0) : 0;
}

JsonArray *
ct_mnv_list (const char *key)
{
  return ns_json_arr (contacts_part (), key);
}

JsonObject *
ct_mnv_channel (const char *id)
{
  JsonArray *list = ct_mnv_list ("channel_list");

  for (guint i = 0; id && list && i < json_array_get_length (list); i++)
    {
      JsonObject *channel = json_array_get_object_element (list, i);

      if (g_strcmp0 (ns_json_str (channel, "id"), id) == 0)
        return channel;
    }
  return NULL;
}

const char *
ct_mnv_channel_scheme (JsonObject *channel)
{
  const char *impp = ns_json_str (channel, "impp");

  return *impp ? impp : ns_json_str (channel, "id");
}

const ImForm *
ct_mnv_im_form (void)
{
  static ImForm form;
  static GStrv reads;
  JsonArray *list;
  GStrvBuilder *builder;

  if (reads || !ui)
    return &form;
  builder = g_strv_builder_new ();
  list = ct_mnv_list ("im_read_fields");
  for (guint i = 0; list && i < json_array_get_length (list); i++)
    g_strv_builder_add (builder, json_array_get_string_element (list, i));
  reads = g_strv_builder_end (builder);
  g_strv_builder_unref (builder);
  form.write_field = ct_mnv_text ("im_write_field");
  form.read_fields = (const char *const *) reads;
  return &form;
}

/* ---- the calls ---- */

typedef struct {
  CtMnvDone done;
  gpointer data;
} Call;

/* why an answer is no answer: the program failed, or minerva-config refused ({"ok": false, "error": …}) */
static const char *
refusal (JsonObject *root, const char *err)
{
  const char *why;

  if (err)
    return err;
  if (root && json_object_get_boolean_member_with_default (root, "ok", FALSE))
    return NULL;
  why = ns_json_str (root, "error");
  return *why ? why : ct_mnv_text ("error");
}

static void
answered (JsonObject *root, const char *err, gpointer data)
{
  Call *call = data;
  const char *why = refusal (root, err);

  if (call->done)
    call->done (why ? NULL : root, why, call->data);
  g_free (call);
}

/* `minerva-config GROUP ACTION [OPTIONS…] --json -- [ARGS…]`: the arguments come after "--", so an id that starts
 * with '-' (a chat's, a contact's) is never read as an option; @options (NULL-terminated, or NULL) and @args are
 * borrowed */
static void
run (GObject *owner, const char *stdin_text, CtMnvDone done, gpointer data, const char *group, const char *action,
     const char *const *options, const char *const *args)
{
  g_autoptr(GPtrArray) argv = g_ptr_array_new ();
  Call *call = g_new0 (Call, 1);

  call->done = done;
  call->data = data;
  g_ptr_array_add (argv, (gpointer) group);
  g_ptr_array_add (argv, (gpointer) action);
  for (guint i = 0; options && options[i]; i++)
    g_ptr_array_add (argv, (gpointer) options[i]);
  g_ptr_array_add (argv, (gpointer) "--json");
  g_ptr_array_add (argv, (gpointer) "--");
  for (guint i = 0; args && args[i]; i++)
    g_ptr_array_add (argv, (gpointer) args[i]);
  g_ptr_array_add (argv, NULL);
  ns_mc_run (owner, (const char *const *) argv->pdata, stdin_text, answered, call);
}

/* run() with the positional arguments as a NULL-terminated variadic list */
static void
run_v (GObject *owner, CtMnvDone done, gpointer data, const char *group, const char *action,
       const char *const *options, va_list ap)
{
  g_autoptr(GPtrArray) args = g_ptr_array_new ();

  for (const char *arg = va_arg (ap, const char *); arg; arg = va_arg (ap, const char *))
    g_ptr_array_add (args, (gpointer) arg);
  g_ptr_array_add (args, NULL);
  run (owner, NULL, done, data, group, action, options, (const char *const *) args->pdata);
}

/* `minerva-config people ACTION [OPTIONS…] --json -- ARGS…`, the ARGS ending at NULL */
static void
people (GObject *owner, const char *const *options, CtMnvDone done, gpointer data, const char *action, ...)
{
  va_list ap;

  va_start (ap, action);
  run_v (owner, done, data, "people", action, options, ap);
  va_end (ap);
}

/* `minerva-config messaging ACTION [OPTIONS…] --json -- ARGS…`, the ARGS ending at NULL */
static void
messaging (GObject *owner, const char *const *options, CtMnvDone done, gpointer data, const char *action, ...)
{
  va_list ap;

  va_start (ap, action);
  run_v (owner, done, data, "messaging", action, options, ap);
  va_end (ap);
}

typedef struct {
  CtMnvDone done;
  gpointer data;
} UiWait;

static void
ui_answered (JsonObject *root, const char *err, gpointer data)
{
  UiWait *wait = data;

  if (!err && root && ns_json_obj (root, "contacts") && !ui)
    {
      JsonArray *channels;

      ui = json_object_ref (root);
      /* the registry's channels name their IM rows (ct-contact.h) */
      channels = ct_mnv_list ("channel_list");
      for (guint i = 0; channels && i < json_array_get_length (channels); i++)
        {
          JsonObject *channel = json_array_get_object_element (channels, i);

          ct_contact_register_channel (ct_mnv_channel_scheme (channel), ns_json_str (channel, "legacy_property"),
                                       ns_json_str (channel, "title"));
        }
    }
  if (wait->done)
    wait->done (ui ? root : NULL, ui ? NULL : (err ? err : "?"), wait->data);
  g_free (wait);
}

void
ct_mnv_ui_load (GObject *owner, CtMnvDone done, gpointer data)
{
  UiWait *wait;

  /* the providers that import may change under a running app (messaging.conf, a provider turned off): read again */
  if (!imports_loading)
    imports_fetch (owner, NULL, NULL);
  if (ui)
    {
      if (done)
        done (ui, NULL, data);
      return;
    }
  wait = g_new0 (UiWait, 1);
  wait->done = done;
  wait->data = data;
  people (owner, NULL, ui_answered, wait, "ui", NULL);
}

gboolean
ct_mnv_ui_ready (void)
{
  return ui != NULL;
}

void
ct_mnv_by_contact (GObject *owner, const char *uid, CtMnvDone done, gpointer data)
{
  people (owner, NULL, done, data, "by-contact", uid, NULL);
}

void
ct_mnv_role_set (GObject *owner, const char *uid, const char *role, const char *autonomy, CtMnvDone done, gpointer data)
{
  people (owner, NULL, done, data, "role-set", uid, role, autonomy, NULL);
}

void
ct_mnv_notebook (GObject *owner, const char *uid, CtMnvDone done, gpointer data)
{
  people (owner, NULL, done, data, "notebook", uid, "get", NULL);
}

void
ct_mnv_notebook_clear (GObject *owner, const char *uid, CtMnvDone done, gpointer data)
{
  people (owner, NULL, done, data, "notebook", uid, "clear", NULL);
}

void
ct_mnv_voice_status (GObject *owner, CtMnvDone done, gpointer data)
{
  people (owner, NULL, done, data, "voice-status", NULL);
}

void
ct_mnv_voice_enroll (GObject *owner, const char *uid, const char *consent, CtMnvDone done, gpointer data)
{
  people (owner, (const char *const[]) { "--consent", consent, NULL }, done, data, "voice-enroll", uid, NULL);
}

void
ct_mnv_voice_forget (GObject *owner, const char *uid, CtMnvDone done, gpointer data)
{
  people (owner, NULL, done, data, "voice-forget", uid, NULL);
}

void
ct_mnv_voice_learn (GObject *owner, const char *uid, gboolean on, const char *consent, CtMnvDone done, gpointer data)
{
  if (on)
    people (owner, (const char *const[]) { "--consent", consent, NULL }, done, data, "voice-learn", uid, "on", NULL);
  else
    people (owner, NULL, done, data, "voice-learn", uid, "off", NULL);
}

void
ct_mnv_clips_forget (GObject *owner, const char *uid, CtMnvDone done, gpointer data)
{
  people (owner, NULL, done, data, "voice-clips", uid, "clear", NULL);
}

void
ct_mnv_forget (GObject *owner, const char *uid, CtMnvDone done, gpointer data)
{
  people (owner, NULL, done, data, "delete", uid, NULL);
}

/* ---- the memory service: through minerva-config, which asks the platform's approval (ct-mnv.h) ---- */

gboolean
ct_mnv_memory_configured (void)
{
  JsonObject *part = contacts_part ();

  return part && json_object_get_boolean_member_with_default (part, "memory_ops", FALSE);
}

void
ct_mnv_contact_approve_delete (GObject *owner, const char *uid, CtMnvDone done, gpointer data)
{
  people (owner, NULL, done, data, "contact-approve", "delete", uid, NULL);
}

void
ct_mnv_contact_approve_merge (GObject *owner, const char *from, const char *to, CtMnvDone done, gpointer data)
{
  people (owner, NULL, done, data, "contact-approve", "merge", from, to, NULL);
}

void
ct_mnv_contact_commit (GObject *owner, const char *intent, CtMnvDone done, gpointer data)
{
  people (owner, NULL, done, data, "contact-commit", intent, NULL);
}

/* ---- the messaging providers: chats that become contacts ---- */

typedef struct {
  CtMnvDone done;
  gpointer data;
} ImportsWait;

static void
imports_answered (JsonObject *root, const char *err, gpointer data)
{
  ImportsWait *wait = data;
  JsonArray *providers = err ? NULL : ns_json_arr (root, "providers");

  imports_loading = FALSE;
  /* a list that could not be read leaves the one there was */
  if (providers)
    {
      g_clear_pointer (&imports, json_array_unref);
      imports = json_array_new ();
      for (guint i = 0; i < json_array_get_length (providers); i++)
        {
          JsonObject *p = json_array_get_object_element (providers, i);

          /* a provider that is off has no daemon to list its chats */
          if (p && *ns_json_str (p, "id") && json_object_get_boolean_member_with_default (p, "import", FALSE)
              && json_object_get_boolean_member_with_default (p, "enabled", TRUE))
            json_array_add_object_element (imports, json_object_ref (p));
        }
    }
  if (wait->done)
    wait->done (NULL, imports ? NULL : (err ? err : ct_mnv_text ("error")), wait->data);
  g_free (wait);
}

static void
imports_fetch (GObject *owner, CtMnvDone done, gpointer data)
{
  ImportsWait *wait = g_new0 (ImportsWait, 1);

  wait->done = done;
  wait->data = data;
  imports_loading = TRUE;
  messaging (owner, NULL, imports_answered, wait, "list", NULL);
}

void
ct_mnv_imports_load (GObject *owner, CtMnvDone done, gpointer data)
{
  if (imports)
    {
      if (done)
        done (NULL, NULL, data);
      return;
    }
  imports_fetch (owner, done, data);
}

JsonArray *
ct_mnv_imports (void)
{
  return imports;
}

JsonObject *
ct_mnv_import_provider (const char *id)
{
  for (guint i = 0; imports && id && i < json_array_get_length (imports); i++)
    {
      JsonObject *p = json_array_get_object_element (imports, i);

      if (!g_strcmp0 (ns_json_str (p, "id"), id))
        return p;
    }
  return NULL;
}

void
ct_mnv_user_chats (GObject *owner, const char *provider, CtMnvDone done, gpointer data)
{
  messaging (owner, (const char *const[]) { "--kind", "user", NULL }, done, data, "chats", provider, NULL);
}

void
ct_mnv_chat_contact (GObject *owner, const char *provider, const char *chat, CtMnvDone done, gpointer data)
{
  messaging (owner, NULL, done, data, "contact", provider, chat, NULL);
}
