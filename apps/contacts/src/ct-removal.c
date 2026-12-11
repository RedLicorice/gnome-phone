/* Deleting and merging contacts, with Minerva (ct-removal.h). */
#include "ct-removal.h"
#include "ct-contact.h"
#include "ct-dialogs.h"
#include "ct-mnv.h"
#include "ct-picker.h"
#include "ct-store.h"
#include "ct-ui.h"
#include "ct-window.h"
#include "ns-mc.h"

#include <glib/gi18n.h>
#include <neo.h>

gboolean
ct_removal_active (void)
{
  return ct_mnv_available () && ct_mnv_ui_ready ();
}

/* ---- shared ---- */

static char *
name_of (GtkWidget *window, const char *uid)
{
  CtEntry *entry = ct_store_lookup (ct_window_get_store (window), uid);
  g_autofree char *name = entry ? ct_contact_display_name (entry->contact, ct_display_order (ct_window_get_settings (window)))
                                : NULL;

  return name && *name ? g_steal_pointer (&name) : g_strdup (uid);
}

static void
toast (GtkWidget *window, const char *text)
{
  if (text && *text)
    ct_window_toast (window, text);
}

/* a failure of a step: a popup with what the service said, in the data's words; nothing for the owner's own no */
static void
fail (GtkWidget *window, const char *key, const char *why)
{
  g_autofree char *text = ct_mnv_textf (key, (const char *const[]) { "why", why ? why : "", NULL });

  ct_window_toast_hide (window);   /* the busy line it may have held */
  if (!neo_dialog_is_refusal (why))
    neo_dialog_alert (window, _("Not done"), text);
}

/* the intent of an approved operation (`contact-approve` answered {"intent": id}); NULL for a refusal */
static char *
intent_of (JsonObject *root)
{
  const char *id = ns_json_str (root, "intent");

  return *id ? g_strdup (id) : NULL;
}

/* whether a `people by-contact` answer is the owner's contact (its role line's role) */
static gboolean
is_owner (JsonObject *root)
{
  return !g_strcmp0 (ns_json_str (ns_json_obj (root, "role"), "role"), "owner");
}

/* the owner's name typed, for the owner's contact: the second, stronger confirmation */
typedef struct {
  char *name;
} Typed;

static const char *
typed_check (const char *text, gpointer data)
{
  Typed *typed = data;
  g_autofree char *plain = g_strstrip (g_strdup (text));

  return g_strcmp0 (plain, typed->name) ? ct_mnv_text ("owner_mismatch") : NULL;
}

/* ---- deleting ---- */

typedef struct {
  GtkWidget *window;
  GPtrArray *uids;              /* strings */
  guint next, deleted;
  guint probe;                  /* the contact whose role is being asked, before the dialog */
  gboolean memory;
  char *intent;                 /* the approved intent of the contact being deleted, committed after the book */
  Typed typed;
  CtRemovalDone done;
  gpointer data;
} Del;

static void
del_finish (Del *del)
{
  if (del->deleted)
    {
      g_autofree char *n = g_strdup_printf ("%u", del->deleted);

      if (del->deleted == 1)
        toast (del->window, ct_mnv_text ("contact_deleted_done"));
      else
        {
          g_autofree char *text = ct_mnv_textf ("contacts_deleted_done", (const char *const[]) { "n", n, NULL });

          toast (del->window, text);
        }
    }
  if (del->done)
    del->done (del->deleted, del->data);
  g_object_unref (del->window);
  g_ptr_array_unref (del->uids);
  g_free (del->intent);
  g_free (del->typed.name);
  g_free (del);
}

static void del_next (Del *del);

/* the contact's voiceprint and face samples forgotten (or it failed: the contact is gone all the same) */
static void
del_forgotten (JsonObject *root, const char *err, gpointer data)
{
  Del *del = data;

  if (err)
    fail (del->window, "archive_failed", err);
  del->deleted++;
  del_next (del);
}

static void
del_forget (Del *del)
{
  ct_mnv_forget (G_OBJECT (del->window), del->uids->pdata[del->next - 1], del_forgotten, del);
}

/* the memory service told (or it failed: the contact is gone from the book all the same, the intent expires) */
static void
del_committed (JsonObject *root, const char *err, gpointer data)
{
  Del *del = data;

  if (err)
    fail (del->window, "memory_failed", err);
  g_clear_pointer (&del->intent, g_free);
  del_forget (del);
}

static void
del_stored (const char *uid, const GError *error, gpointer data)
{
  Del *del = data;

  if (error)
    {
      fail (del->window, "delete_failed", error->message);
      del_finish (del);
      return;
    }
  if (del->intent)
    {
      ct_mnv_contact_commit (G_OBJECT (del->window), del->intent, del_committed, del);
      return;
    }
  del_forget (del);
}

static void
del_store (Del *del)
{
  g_autoptr (GPtrArray) uids = g_ptr_array_new_with_free_func (g_free);

  g_ptr_array_add (uids, g_strdup (del->uids->pdata[del->next - 1]));
  ct_store_delete (ct_window_get_store (del->window), uids, del_stored, del);
}

/* the owner's answer on the platform's sheet: only a yes goes on */
static void
del_approved (JsonObject *root, const char *err, gpointer data)
{
  Del *del = data;

  del->intent = err ? NULL : intent_of (root);
  if (!del->intent)
    {
      if (err)              /* without one it was the owner's no: nothing to say */
        fail (del->window, "proof_failed", err);
      del_finish (del);
      return;
    }
  ct_window_toast_hold (del->window, ct_mnv_text ("busy_contact_delete"));
  del_store (del);
}

static void
del_next (Del *del)
{
  const char *uid;

  if (del->next >= del->uids->len)
    {
      del_finish (del);
      return;
    }
  uid = del->uids->pdata[del->next++];
  if (!del->memory)
    {
      del_store (del);
      return;
    }
  ct_mnv_contact_approve_delete (G_OBJECT (del->window), uid, del_approved, del);
}

static void
del_typed (const char *text, gpointer data)
{
  Del *del = data;

  if (!text)
    {
      del_finish (del);
      return;
    }
  del_next (del);
}

static void
del_confirmed (int response, gpointer data)
{
  Del *del = data;

  if (response != CT_DIALOG_OK)
    {
      del_finish (del);
      return;
    }
  if (del->typed.name)
    {
      g_autofree char *title = ct_mnv_textf ("owner_heading", (const char *const[]) { "name", del->typed.name, NULL });

      ct_text_dialog (del->window, title, NULL, ct_mnv_text ("owner_hint"), ct_mnv_int ("name_max_chars"), typed_check,
                      del_typed, &del->typed);
      return;
    }
  del_next (del);
}

static void
del_ask (Del *del)
{
  g_autofree char *count = g_strdup_printf ("%u", del->uids->len);
  g_autofree char *heading = NULL, *body = NULL;
  g_autoptr (GString) text = g_string_new (NULL);
  g_autofree char *first = NULL;

  del->memory = ct_mnv_memory_configured ();
  first = name_of (del->window, del->uids->pdata[0]);
  heading = del->uids->len == 1
    ? ct_mnv_textf ("delete_contact_heading", (const char *const[]) { "name", first, NULL })
    : ct_mnv_textf ("delete_contacts_heading", (const char *const[]) { "n", count, NULL });
  g_string_append (text, ct_mnv_text ("delete_contact_body"));
  if (!del->memory)
    g_string_append_printf (text, "\n\n%s", ct_mnv_text ("memory_off"));
  body = g_strdup (text->str);
  ct_confirm_dialog (del->window, heading, body, ct_mnv_text ("delete_contact_ok"), del_confirmed, del);
}

static void del_probe (Del *del);

/* the owner's contact among the ones going: her name is to be typed */
static void
del_probed (JsonObject *root, const char *err, gpointer data)
{
  Del *del = data;
  const char *uid = del->uids->pdata[del->probe++];

  if (err)
    {
      fail (del->window, "archive_failed", err);
      del_finish (del);
      return;
    }
  if (is_owner (root) && !del->typed.name)
    del->typed.name = name_of (del->window, uid);
  del_probe (del);
}

static void
del_probe (Del *del)
{
  if (del->probe >= del->uids->len)
    {
      del_ask (del);
      return;
    }
  ct_mnv_by_contact (G_OBJECT (del->window), del->uids->pdata[del->probe], del_probed, del);
}

void
ct_removal_delete (GtkWidget *window, GPtrArray *uids, CtRemovalDone done, gpointer data)
{
  Del *del = g_new0 (Del, 1);

  del->window = g_object_ref (window);
  del->uids = g_ptr_array_new_with_free_func (g_free);
  for (guint i = 0; i < uids->len; i++)
    g_ptr_array_add (del->uids, g_strdup (uids->pdata[i]));
  del->done = done;
  del->data = data;
  if (!del->uids->len)
    {
      del_finish (del);
      return;
    }
  del_probe (del);
}

/* ---- merging ---- */

typedef struct {
  GtkWidget *window;
  char *to, *from;              /* the contact that stays, the one that goes */
  char *to_name, *from_name;
  gboolean memory;
  gboolean failed;              /* a step after the book's merge failed and said so: no "merged" toast */
  char *intent;                 /* the approved intent, committed once the book merged */
  Typed typed;
  CtMergeDone done;
  gpointer data;
} Mrg;

static void
mrg_finish (Mrg *mrg, gboolean merged)
{
  if (mrg->done)
    mrg->done (merged, mrg->data);
  g_object_unref (mrg->window);
  g_free (mrg->to);
  g_free (mrg->from);
  g_free (mrg->to_name);
  g_free (mrg->from_name);
  g_free (mrg->intent);
  g_free (mrg->typed.name);
  g_free (mrg);
}

/* the voiceprint and face samples of the contact that went are forgotten */
static void
mrg_forgotten (JsonObject *root, const char *err, gpointer data)
{
  Mrg *mrg = data;

  if (err)
    fail (mrg->window, "archive_failed", err);
  else if (!mrg->failed)
    toast (mrg->window, ct_mnv_text ("contact_merged_done"));
  mrg_finish (mrg, TRUE);
}

static void
mrg_committed (JsonObject *root, const char *err, gpointer data)
{
  Mrg *mrg = data;

  if (err)
    {
      fail (mrg->window, "memory_failed", err);
      mrg->failed = TRUE;
    }
  ct_mnv_forget (G_OBJECT (mrg->window), mrg->from, mrg_forgotten, mrg);
}

static void
mrg_removed (const char *uid, const GError *error, gpointer data)
{
  Mrg *mrg = data;

  if (error)
    {
      fail (mrg->window, "delete_failed", error->message);
      mrg_finish (mrg, FALSE);
      return;
    }
  if (mrg->intent)
    {
      ct_mnv_contact_commit (G_OBJECT (mrg->window), mrg->intent, mrg_committed, mrg);
      return;
    }
  mrg_committed (NULL, NULL, mrg);
}

static void
mrg_written (const char *uid, const GError *error, gpointer data)
{
  Mrg *mrg = data;
  g_autoptr (GPtrArray) uids = g_ptr_array_new_with_free_func (g_free);

  if (error)
    {
      fail (mrg->window, "merge_failed", error->message);
      mrg_finish (mrg, FALSE);
      return;
    }
  g_ptr_array_add (uids, g_strdup (mrg->from));
  ct_store_delete (ct_window_get_store (mrg->window), uids, mrg_removed, mrg);
}

/* approved (or no memory service to tell): the merged card is written into the contact that stays */
static void
mrg_write (Mrg *mrg)
{
  CtStore *store = ct_window_get_store (mrg->window);
  CtEntry *to = ct_store_lookup (store, mrg->to), *from = ct_store_lookup (store, mrg->from);
  g_autoptr (EContact) merged = NULL;
  g_autoptr (GPtrArray) changed = NULL;

  if (!to || !from)
    {
      fail (mrg->window, "merge_failed", "?");
      mrg_finish (mrg, FALSE);
      return;
    }
  ct_window_toast_hold (mrg->window, ct_mnv_text ("busy_contact_merge"));
  merged = e_contact_duplicate (to->contact);
  ct_contact_merge (merged, from->contact);
  changed = g_ptr_array_new_with_free_func (g_object_unref);
  g_ptr_array_add (changed, g_object_ref (merged));
  ct_store_modify (store, changed, mrg_written, mrg);
}

/* the owner's answer on the platform's sheet: only a yes goes on */
static void
mrg_approved (JsonObject *root, const char *err, gpointer data)
{
  Mrg *mrg = data;

  mrg->intent = err ? NULL : intent_of (root);
  if (!mrg->intent)
    {
      if (err)              /* without one it was the owner's no: nothing to say */
        fail (mrg->window, "proof_failed", err);
      mrg_finish (mrg, FALSE);
      return;
    }
  mrg_write (mrg);
}

static void
mrg_approve (Mrg *mrg)
{
  if (!mrg->memory)
    {
      mrg_write (mrg);
      return;
    }
  ct_mnv_contact_approve_merge (G_OBJECT (mrg->window), mrg->from, mrg->to, mrg_approved, mrg);
}

static void
mrg_typed (const char *text, gpointer data)
{
  Mrg *mrg = data;

  if (!text)
    {
      mrg_finish (mrg, FALSE);
      return;
    }
  mrg_approve (mrg);
}

static void
mrg_confirmed (int response, gpointer data)
{
  Mrg *mrg = data;

  if (response != CT_DIALOG_OK)
    {
      mrg_finish (mrg, FALSE);
      return;
    }
  /* the card that goes is the owner's: her name typed, as for a deletion */
  if (mrg->typed.name)
    {
      g_autofree char *title = ct_mnv_textf ("owner_heading", (const char *const[]) { "name", mrg->typed.name, NULL });

      ct_text_dialog (mrg->window, title, NULL, ct_mnv_text ("owner_hint"), ct_mnv_int ("name_max_chars"), typed_check,
                      mrg_typed, &mrg->typed);
      return;
    }
  mrg_approve (mrg);
}

/* the dialog's text: what happens, the rule for the merged card, where the two differ, and what Minerva does */
static char *
merge_text (Mrg *mrg, guint conflicts)
{
  const char *const pairs[] = { "from", mrg->from_name, "to", mrg->to_name, NULL };
  g_autoptr (GString) text = g_string_new (NULL);
  static const struct { guint bit; const char *key; } lines[] = {
    { CT_MERGE_NAME, "merge_conflict_name" }, { CT_MERGE_PHOTO, "merge_conflict_photo" },
    { CT_MERGE_ORGANIZATION, "merge_conflict_org" }, { CT_MERGE_BIRTHDAY, "merge_conflict_birthday" },
  };
  g_autofree char *line = ct_mnv_textf ("merge_contacts_body", pairs);

  g_string_append (text, line);
  g_free (line);
  line = ct_mnv_textf ("merge_rule", pairs);
  g_string_append_printf (text, "\n\n%s", line);
  for (guint i = 0; i < G_N_ELEMENTS (lines); i++)
    if (conflicts & lines[i].bit)
      {
        g_free (line);
        line = ct_mnv_textf (lines[i].key, pairs);
        g_string_append_printf (text, "\n- %s", line);
      }
  g_free (line);
  line = ct_mnv_textf (mrg->memory ? "merge_minerva" : "memory_off", pairs);
  g_string_append_printf (text, "\n\n%s", line);
  return g_string_free (g_steal_pointer (&text), FALSE);
}

/* `people by-contact` of the contact that goes: its role says whether it is the owner's */
static void
mrg_probed (JsonObject *root, const char *err, gpointer data)
{
  Mrg *mrg = data;
  CtStore *store = ct_window_get_store (mrg->window);
  CtEntry *to = ct_store_lookup (store, mrg->to), *from = ct_store_lookup (store, mrg->from);
  g_autoptr (EContact) scratch = NULL;
  g_autofree char *heading = NULL, *body = NULL;
  guint conflicts;

  if (err || !to || !from)
    {
      fail (mrg->window, "archive_failed", err ? err : "?");
      mrg_finish (mrg, FALSE);
      return;
    }
  mrg->memory = ct_mnv_memory_configured ();
  if (is_owner (root))
    mrg->typed.name = g_strdup (mrg->from_name);
  /* the rule is run on a copy first, to say where the two differ before anything is written */
  scratch = e_contact_duplicate (to->contact);
  conflicts = ct_contact_merge (scratch, from->contact);
  heading = ct_mnv_textf ("merge_contacts_heading", (const char *const[]) { "from", mrg->from_name, "to", mrg->to_name,
                                                                            NULL });
  body = merge_text (mrg, conflicts);
  ct_confirm_dialog (mrg->window, heading, body, ct_mnv_text ("merge_contacts_ok"), mrg_confirmed, mrg);
}

static void
mrg_picked (GPtrArray *uids, gpointer data)
{
  Mrg *mrg = data;

  if (!uids->len)
    {
      mrg_finish (mrg, FALSE);
      return;
    }
  mrg->from = g_strdup (uids->pdata[0]);
  mrg->from_name = name_of (mrg->window, mrg->from);
  ct_mnv_by_contact (G_OBJECT (mrg->window), mrg->from, mrg_probed, mrg);
}

void
ct_removal_merge (GtkWidget *window, const char *uid, CtMergeDone done, gpointer data)
{
  Mrg *mrg = g_new0 (Mrg, 1);
  g_autoptr (GPtrArray) exclude = g_ptr_array_new_with_free_func (g_free);
  g_autofree char *title = NULL;

  mrg->window = g_object_ref (window);
  mrg->to = g_strdup (uid);
  mrg->to_name = name_of (window, uid);
  mrg->done = done;
  mrg->data = data;
  g_ptr_array_add (exclude, g_strdup (uid));
  title = ct_mnv_textf ("merge_pick", (const char *const[]) { "name", mrg->to_name, NULL });
  /* the picker calls back only when something was picked: the job ends there if it is left */
  ct_window_push (window, ct_picker_new (window, title, exclude, FALSE, mrg_picked, mrg));
}
