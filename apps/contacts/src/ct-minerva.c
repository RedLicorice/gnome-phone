/* QuickContact's Minerva section (ct-minerva.h). */
#include "ct-minerva.h"
#include "ct-contact.h"
#include "ct-dialogs.h"
#include "ct-mnv.h"
#include "ct-mnv-core.h"
#include "ct-page.h"
#include "ct-store.h"
#include "ct-ui.h"
#include "ns-mc.h"
#include "ct-window.h"

#include <glib/gi18n.h>
#include <neo.h>

typedef struct {
  GtkWidget *card, *window, *busy, *title, *body;
  GtkWidget *group;             /* the card of rows entry_row adds to */
  char *uid, *name;             /* the contact */
  JsonObject *person;           /* the "person" of `people by-contact` (a ref): {id, voiceprint, faces}, NULL until it
                                 * answered */
  JsonObject *voice;            /* `people voice-status` (a ref), NULL until it answered */
  JsonObject *role;             /* the "role" of `people by-contact` (a ref): the contact's role for Minerva, NULL when none came */
  char *text;                   /* the notebook */
  char *shown;                  /* what the body shows now, not to build the same again (and lose the scroll) */
  char *op_busy;                /* the busy line of the running action (a key of the data), NULL when none */
  int ops;                      /* actions running */
  gboolean loading, again;      /* a load running, and another wanted after it */
  guint loads;                  /* loads started */
  guint role_at;                /* which of the role's choices is chosen; past the last one: none */
  gboolean role_busy;           /* a change of the role or its flags is running, or the card was not read since */
  guint role_wait;              /* the first load that reads the card as the change left it, 0 while it runs */
  guint poll;
} M;

typedef struct {
  M *m;
  char *a, *b;                  /* what the dialog's answer needs */
  const char *done;             /* the key of the text that says it was done */
  const char *busy;             /* the key of the busy line */
} Ask;

static void load (M *m);
static void render (M *m);

/* ---- the data ---- */

static gint64
person_int (M *m, const char *member)
{
  return m->person ? json_object_get_int_member_with_default (m->person, member, 0) : 0;
}

static gboolean
person_flag (M *m, const char *member)
{
  return m->person && json_object_get_boolean_member_with_default (m->person, member, FALSE);
}

static gboolean
voice_flag (M *m, const char *member)
{
  return m->voice && json_object_get_boolean_member_with_default (m->voice, member, FALSE);
}

static gint64
voice_int (JsonObject *o, const char *member)
{
  return o ? json_object_get_int_member_with_default (o, member, 0) : 0;
}

static char *
number (gint64 n)
{
  return g_strdup_printf ("%" G_GINT64_FORMAT, n);
}

static char *
object_text (JsonObject *o)
{
  g_autoptr (JsonNode) node = o ? json_node_init_object (json_node_alloc (), o) : NULL;

  return node ? json_to_string (node, FALSE) : g_strdup ("");
}

static void
toast (M *m, const char *text)
{
  if (text && *text)
    ct_window_toast (m->window, text);
}

/* an action's end: a toast for what was done, a popup for why it was not (nothing for the owner's own no) */
static void
answer (M *m, const char *done, const char *err)
{
  if (!err && !done)
    return;                     /* nothing to say: the card shows it */
  if (!err)
    toast (m, ct_mnv_text (done));
  else
    {
      ct_window_toast_hide (m->window);
      neo_dialog_failed (m->window, _("Not done"), err);
    }
}

static gboolean
learning (M *m)
{
  JsonObject *learn = m->person ? ns_json_obj (m->person, "voice_learn") : NULL;

  return learn && json_object_get_boolean_member_with_default (learn, "enabled", FALSE);
}

static gboolean
enrolling_here (M *m)
{
  return voice_flag (m, "enrolling") && !g_strcmp0 (ns_json_str (m->voice, "person"), m->uid);
}

/* ---- dialogs' state ---- */

static Ask *
ask_new (M *m, const char *a, const char *b)
{
  Ask *ask = g_new0 (Ask, 1);

  ask->m = m;
  ask->a = g_strdup (a);
  ask->b = g_strdup (b);
  g_object_ref (m->card);       /* until the dialog answers */
  return ask;
}

static void
ask_free (Ask *ask)
{
  GtkWidget *card = ask->m->card;

  g_free (ask->a);
  g_free (ask->b);
  g_free (ask);
  g_object_unref (card);        /* last: it may be the card's end */
}

/* ---- the busy line ---- */

static void
busy_update (M *m)
{
  const char *what = NULL;
  g_autofree char *text = NULL;

  if (m->ops > 0 && m->op_busy)
    what = ct_mnv_text (m->op_busy);
  else if (enrolling_here (m))
    {
      g_autofree char *got = number (voice_int (m->voice, "got")), *need = number (voice_int (m->voice, "need"));
      const char *const pairs[] = { "got", got, "need", need, "name", m->name ? m->name : "", NULL };

      text = ct_mnv_textf ("voice_enrolling", pairs);
      what = text;
    }
  if (what)
    {
      ct_busy_start (m->busy, what, ct_mnv_text ("busy_slow"), (guint) ct_mnv_int ("busy_slow_s"));
      /* the card is long and the line is at its top: the toast says it where the person is looking */
      if (m->ops > 0)
        ct_window_toast_hold (m->window, what);
    }
  else
    ct_busy_stop (m->busy);
}

/* an action's answer: stop its busy line, say what was done (or why not), and look again */
static void
op_done (JsonObject *root, const char *err, gpointer data)
{
  Ask *ask = data;
  M *m = ask->m;

  m->ops--;
  if (m->ops <= 0)
    g_clear_pointer (&m->op_busy, g_free);
  answer (m, ask->done, err);
  busy_update (m);
  g_clear_pointer (&m->shown, g_free);
  load (m);
  ask_free (ask);
}

/* the action is about to start: its busy line shows at once */
static Ask *
op_begin (M *m, const char *busy, const char *done)
{
  Ask *ask = ask_new (m, NULL, NULL);

  ask->busy = busy;
  ask->done = done;
  m->ops++;
  g_free (m->op_busy);
  m->op_busy = g_strdup (busy);
  busy_update (m);
  return ask;
}

/* ---- widgets ---- */

/* a line that is no row, as long as it takes */
static GtkWidget *
text_label (const char *text, const char *css_class)
{
  GtkWidget *label = ct_label (text, css_class);

  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_NONE);
  gtk_label_set_wrap (GTK_LABEL (label), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (label), PANGO_WRAP_WORD_CHAR);
  return label;
}

/* a card of rows under a heading: entry_row's go to it */
static void
heading (M *m, const char *text)
{
  m->group = neo_group_new (m->body, text);
}

/* a row of the card under way; a tap on it does @clicked, one that is not offered now is greyed */
static GtkWidget *
entry_row (M *m, const char *icon, const char *tint, const char *title, const char *sub, NeoRowActivate clicked,
           gboolean enabled)
{
  GtkWidget *row = neo_row_new (m->group, icon, tint, title, sub);

  if (clicked)
    neo_row_on_activate (row, clicked, m);
  gtk_widget_set_sensitive (row, enabled);
  return row;
}

static GtkWidget *
action_button (const char *label, GCallback clicked, M *m)
{
  GtkWidget *button = neo_text_button_new (label);

  g_signal_connect (button, "clicked", clicked, m);
  return button;
}

/* ---- Modifica: the notebook in Neo Prompt, on this contact's document ---- */

static void
on_edit (GtkWidget *button, gpointer data)
{
  M *m = data;

  ns_prompt_open ("notebook", m->uid);
}

/* ---- Svuota ---- */

static void
clear_confirmed (int response, gpointer data)
{
  Ask *ask = data;
  M *m = ask->m;

  if (response == CT_DIALOG_OK)
    {
      Ask *op = op_begin (m, "busy_clear", "cleared");

      ct_mnv_notebook_clear (G_OBJECT (m->card), m->uid, op_done, op);
    }
  ask_free (ask);
}

static void
on_clear (GtkWidget *button, gpointer data)
{
  M *m = data;
  const char *const pairs[] = { "name", m->name ? m->name : "", NULL };
  g_autofree char *body = ct_mnv_textf ("clear_body", pairs);

  ct_confirm_dialog (m->window, ct_mnv_text ("clear_heading"), body, ct_mnv_text ("clear"), clear_confirmed,
                     ask_new (m, NULL, NULL));
}

/* ---- Voce ---- */

static void
enroll_confirmed (int response, gpointer data)
{
  Ask *ask = data;
  M *m = ask->m;

  if (response == CT_DIALOG_OK)
    {
      Ask *op = op_begin (m, "busy_voice", "voice_started");

      ct_mnv_voice_enroll (G_OBJECT (m->card), m->uid, ask->a, op_done, op);
    }
  ask_free (ask);
}

static void
on_enroll (GtkWidget *row, gpointer data)
{
  M *m = data;
  const char *const pairs[] = { "name", m->name ? m->name : "", NULL };
  g_autofree char *body = ct_mnv_textf ("consent_body", pairs);

  /* the consent's own words are what Minerva keeps as the consent */
  ct_confirm_dialog (m->window, ct_mnv_text ("consent_heading"), body, ct_mnv_text ("consent_ok"), enroll_confirmed,
                     ask_new (m, body, NULL));
}

static void
voice_forget_confirmed (int response, gpointer data)
{
  Ask *ask = data;
  M *m = ask->m;

  if (response == CT_DIALOG_OK)
    {
      Ask *op = op_begin (m, "busy_voice", "voice_forgotten");

      ct_mnv_voice_forget (G_OBJECT (m->card), m->uid, op_done, op);
    }
  ask_free (ask);
}

static void
on_voice_forget (GtkWidget *row, gpointer data)
{
  M *m = data;
  const char *const pairs[] = { "name", m->name ? m->name : "", NULL };
  g_autofree char *body = ct_mnv_textf ("voice_forget_body", pairs);

  ct_confirm_dialog (m->window, ct_mnv_text ("voice_forget_heading"), body, ct_mnv_text ("voice_forget"),
                     voice_forget_confirmed, ask_new (m, NULL, NULL));
}

static void
learn_confirmed (int response, gpointer data)
{
  Ask *ask = data;
  M *m = ask->m;

  if (response == CT_DIALOG_OK)
    {
      Ask *op = op_begin (m, "busy_voice", "learn_enabled");

      ct_mnv_voice_learn (G_OBJECT (m->card), m->uid, TRUE, ask->a, op_done, op);
    }
  ask_free (ask);
}

static void
on_learn (GtkWidget *row, gpointer data)
{
  M *m = data;
  const char *const pairs[] = { "name", m->name ? m->name : "", NULL };

  if (learning (m))
    {
      Ask *op = op_begin (m, "busy_voice", "learn_disabled");

      ct_mnv_voice_learn (G_OBJECT (m->card), m->uid, FALSE, NULL, op_done, op);
    }
  else
    {
      g_autofree char *heading_text = ct_mnv_textf ("learn_consent_heading", pairs);
      g_autofree char *body = ct_mnv_textf ("learn_consent_body", pairs);

      ct_confirm_dialog (m->window, heading_text, body, ct_mnv_text ("learn_consent_ok"), learn_confirmed,
                         ask_new (m, body, NULL));
    }
}

static void
clips_confirmed (int response, gpointer data)
{
  Ask *ask = data;
  M *m = ask->m;

  if (response == CT_DIALOG_OK)
    {
      Ask *op = op_begin (m, "busy_voice", "clips_forgotten");

      ct_mnv_clips_forget (G_OBJECT (m->card), m->uid, op_done, op);
    }
  ask_free (ask);
}

static void
on_clips (GtkWidget *row, gpointer data)
{
  M *m = data;
  JsonObject *learn = m->voice ? ns_json_obj (m->voice, "learn") : NULL;
  g_autofree char *clips = number (voice_int (learn, "learned"));
  const char *const pairs[] = { "name", m->name ? m->name : "", "clips", clips, NULL };
  g_autofree char *body = ct_mnv_textf ("clips_forget_body", pairs);

  ct_confirm_dialog (m->window, ct_mnv_text ("clips_forget_heading"), body, ct_mnv_text ("clips_forget"),
                     clips_confirmed, ask_new (m, NULL, NULL));
}

/* ---- the channels of the registry (people ui channel_list), IM rows of the contact ---- */

static JsonObject *
channel_at (guint index)
{
  JsonArray *channels = ct_mnv_list ("channel_list");

  return channels && index < json_array_get_length (channels) ? json_array_get_object_element (channels, index) : NULL;
}

static EContact *
contact_of (M *m)
{
  CtEntry *entry = ct_store_lookup (ct_window_get_store (m->window), m->uid);

  return entry ? entry->contact : NULL;
}

static void
channel_saved (const char *uid, const GError *error, gpointer data)
{
  Ask *ask = data;

  answer (ask->m, ask->done, error ? error->message : NULL);
  ask_free (ask);
}

/* the contact written again with the channel's IMPP id set to @value ("" removes it); the address book's own store
 * does it, as for any other edit of a contact */
static void
channel_write (M *m, guint index, const char *value, const char *done)
{
  EContact *contact = contact_of (m);
  JsonObject *channel = channel_at (index);
  g_autoptr (EContact) copy = NULL;
  g_autoptr (GPtrArray) changed = NULL;
  Ask *ask;

  if (!contact || !channel || !im_form_usable (ct_mnv_im_form ()))
    return;
  copy = e_contact_duplicate (contact);
  ct_contact_set_channel (copy, ct_mnv_channel_scheme (channel), ns_json_str (channel, "legacy_property"), ct_mnv_im_form (),
                          value);
  changed = g_ptr_array_new_with_free_func (g_object_unref);
  g_ptr_array_add (changed, g_object_ref (copy));
  ask = ask_new (m, NULL, NULL);
  ask->done = done;
  ct_store_modify (ct_window_get_store (m->window), changed, channel_saved, ask);
}

static void
channel_entered (const char *text, gpointer data)
{
  Ask *ask = data;

  if (text)
    channel_write (ask->m, (guint) g_ascii_strtoull (ask->a, NULL, 10), text, "channel_saved");
  ask_free (ask);
}

static void
channel_edit (M *m, guint index, const char *current)
{
  JsonObject *channel = channel_at (index);
  g_autofree char *at = g_strdup_printf ("%u", index);

  ct_text_dialog (m->window, ns_json_str (channel, "title"), current, ns_json_str (channel, "hint"),
                  ct_mnv_int ("channel_max_chars"), NULL, channel_entered, ask_new (m, at, NULL));
}

static void
channel_action (int response, gpointer data)
{
  Ask *ask = data;
  guint index = (guint) g_ascii_strtoull (ask->a, NULL, 10);

  if (response == 0)
    channel_edit (ask->m, index, ask->b);
  else if (response == 1)
    channel_write (ask->m, index, "", "channel_removed");
  ask_free (ask);
}

static void
on_channel (GtkWidget *row, gpointer data)
{
  M *m = data;
  guint index = GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (row), "ct-channel"));
  JsonObject *channel = channel_at (index);
  EContact *contact = contact_of (m);
  g_autofree char *value = contact && channel ? ct_contact_get_channel (contact, ct_mnv_channel_scheme (channel), ns_json_str (channel, "legacy_property"), ct_mnv_im_form ())
                                              : g_strdup ("");
  g_autofree char *at = g_strdup_printf ("%u", index);

  if (!*value)
    channel_edit (m, index, "");
  else
    {
      const char *const labels[] = { ct_mnv_text ("channel_edit"), ct_mnv_text ("channel_remove") };

      ct_list_dialog (m->window, ns_json_str (channel, "title"), labels, 2, TRUE, channel_action,
                      ask_new (m, at, value));
    }
}

static void
channel_rows (M *m)
{
  JsonArray *channels = ct_mnv_list ("channel_list");
  JsonArray *invites = ct_mnv_list ("invites");
  EContact *contact = contact_of (m);

  heading (m, ct_mnv_text ("channels"));
  for (guint i = 0; channels && i < json_array_get_length (channels); i++)
    {
      JsonObject *channel = json_array_get_object_element (channels, i);
      g_autofree char *value = contact ? ct_contact_get_channel (contact, ct_mnv_channel_scheme (channel), ns_json_str (channel, "legacy_property"), ct_mnv_im_form ())
                                       : g_strdup ("");
      GtkWidget *row = entry_row (m, "ct-message-symbolic", neo_tint_name (ns_json_str (channel, "title")),
                                  ns_json_str (channel, "title"), *value ? value : ct_mnv_text ("channel_none"), on_channel, contact != NULL && im_form_usable (ct_mnv_im_form ()));

      g_object_set_data (G_OBJECT (row), "ct-channel", GUINT_TO_POINTER (i));
    }
  /* the invitations (people ui contacts.invites: a channel whose manifest says contact.invite, where the person
   * writes to the channel's bot, which links her id to this contact), one row each; the invitation itself is a task
   * of its own */
  for (guint i = 0; invites && i < json_array_get_length (invites); i++)
    {
      JsonObject *invite = json_array_get_object_element (invites, i);

      entry_row (m, "ct-person-add-symbolic", "green", ns_json_str (invite, "title"), ns_json_str (invite, "note"), NULL,
                 FALSE);
    }
}

/* ---- the body ---- */

/* a role change's answer: what was signed is what the card now says, and the controls wait for a load that starts
 * after this (one already running may have read the card before the write) */
static void
role_done (JsonObject *root, const char *err, gpointer data)
{
  static const char *const signed_members[] = { "role", "autonomy" };
  Ask *ask = data;
  M *m = ask->m;

  for (guint i = 0; !err && m->role && i < G_N_ELEMENTS (signed_members); i++)
    if (json_object_has_member (root, signed_members[i]))
      json_object_set_member (m->role, signed_members[i], json_object_dup_member (root, signed_members[i]));
  answer (m, NULL, err);
  busy_update (m);
  m->role_wait = m->loads + 1;
  g_clear_pointer (&m->shown, g_free);
  load (m);
  ask_free (ask);
}

/* a load answered for the role: the one waited for gives the controls back, drawn from the role as last known (also
 * when it, or the notebook after it, failed) */
static void
role_read (M *m)
{
  if (!m->role_wait || m->loads < m->role_wait)
    return;
  m->role_wait = 0;
  m->role_busy = FALSE;
  g_clear_pointer (&m->shown, g_free);
  render (m);
}

/* A role or a flag was changed: all of it, as the widgets now say it, goes to the signer. The widgets wait until the
 * card was read again, which draws them from what it then says (also after a refusal). */
static void
role_changed (GtkWidget *controls)
{
  M *m = g_object_get_data (G_OBJECT (controls), "ct-m");
  GPtrArray *switches = g_object_get_data (G_OBJECT (controls), "ct-switches");
  JsonArray *choices = ns_json_arr (m->role, "choices");
  g_autoptr (GStrvBuilder) flags = g_strv_builder_new ();
  g_auto (GStrv) on = NULL;
  g_autofree char *autonomy = NULL;

  if (!choices || m->role_at >= json_array_get_length (choices))
    return;
  for (guint i = 0; i < switches->len; i++)
    if (gtk_switch_get_active (switches->pdata[i]))
      g_strv_builder_add (flags, g_object_get_data (switches->pdata[i], "ct-flag"));
  gtk_widget_set_sensitive (controls, FALSE);
  m->role_busy = TRUE;
  on = g_strv_builder_end (flags);
  autonomy = g_strjoinv (",", on);   /* the switches are the flags people role sent, in its order */
  ct_mnv_role_set (G_OBJECT (m->card), m->uid,
                   ns_json_str (json_array_get_object_element (choices, m->role_at), "id"), autonomy,
                   role_done, ask_new (m, NULL, NULL));
}

static void
on_role (GtkWidget *row, gpointer controls)
{
  M *m = g_object_get_data (G_OBJECT (controls), "ct-m");
  guint at = (guint) gtk_list_box_row_get_index (GTK_LIST_BOX_ROW (row));

  if (at == m->role_at)
    return;
  m->role_at = at;
  neo_row_choose (row);
  role_changed (controls);
}

static gboolean
has_flag (JsonArray *list, const char *id)
{
  for (guint i = 0; list && i < json_array_get_length (list); i++)
    if (!g_strcmp0 (json_array_get_string_element (list, i), id))
      return TRUE;
  return FALSE;
}

/* the roles, one chosen, and a switch per autonomy flag, for a contact that has them (greyed while they cannot be
 * changed) */
static void
role_controls (M *m)
{
  JsonArray *choices = ns_json_arr (m->role, "choices"), *flags = ns_json_arr (m->role, "flags");
  JsonArray *on = ns_json_arr (m->role, "autonomy");
  GtkWidget *controls, *group;
  GPtrArray *switches;
  guint n = choices ? json_array_get_length (choices) : 0;

  if (!n || !flags || !json_array_get_length (flags))
    return;
  controls = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  switches = g_ptr_array_new ();
  g_object_set_data (G_OBJECT (controls), "ct-m", m);
  g_object_set_data_full (G_OBJECT (controls), "ct-switches", switches, (GDestroyNotify) g_ptr_array_unref);
  /* a role that is not offered: the last choice, the one that gives the least. A card that needs confirming preselects
   * nothing, so that any pick signs, also the role it now shows */
  m->role_at = n - 1;
  for (guint i = 0; i < n; i++)
    if (!g_strcmp0 (ns_json_str (json_array_get_object_element (choices, i), "id"), ns_json_str (m->role, "role")))
      m->role_at = i;
  if (!g_strcmp0 (ns_json_str (m->role, "state"), "invalid"))
    m->role_at = n;
  group = neo_group_new (controls, NULL);
  for (guint i = 0; i < n; i++)
    neo_row_on_activate (neo_row_new_choice (group, ns_json_str (json_array_get_object_element (choices, i), "label"),
                                             i == m->role_at), on_role, controls);
  group = neo_group_new (controls, NULL);
  for (guint i = 0; i < json_array_get_length (flags); i++)
    {
      JsonObject *flag = json_array_get_object_element (flags, i);
      GtkWidget *row, *control = neo_row_new_switch (group, ns_json_str (flag, "label"), NULL,
                                                     has_flag (on, ns_json_str (flag, "id")), &row);

      gtk_widget_set_sensitive (row, m->role_at < n);   /* a flag is signed with a role */
      g_object_set_data_full (G_OBJECT (control), "ct-flag", g_strdup (ns_json_str (flag, "id")), g_free);
      g_signal_connect_object (control, "notify::active", G_CALLBACK (role_changed), controls, G_CONNECT_SWAPPED);
      g_ptr_array_add (switches, control);
    }
  gtk_widget_set_sensitive (controls, !m->role_busy
                            && json_object_get_boolean_member_with_default (m->role, "editable", FALSE));
  gtk_box_append (GTK_BOX (m->body), controls);
}

/* The contact's role for Minerva (docs/contacts-roles.md): the line minerva-config wrote, and how it is changed. */
static void
role_rows (M *m)
{
  GtkWidget *label;

  if (!m->role || !*ns_json_str (m->role, "text"))
    return;
  label = text_label (ns_json_str (m->role, "text"), "neo-note");
  if (json_object_get_boolean_member_with_default (m->role, "warning", FALSE))
    gtk_widget_add_css_class (label, "neo-danger");
  gtk_box_append (GTK_BOX (m->body), label);
  role_controls (m);
  if (*ns_json_str (m->role, "note"))
    gtk_box_append (GTK_BOX (m->body), text_label (ns_json_str (m->role, "note"), "neo-note"));
}

static void
notebook_rows (M *m)
{
  GtkWidget *card = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *scroll, *buttons;
  g_autofree char *stripped = g_strstrip (g_strdup (m->text ? m->text : ""));
  gboolean empty = !*stripped;  /* the text itself shows as it is */

  gtk_box_append (GTK_BOX (m->body), neo_group_title_new (ct_mnv_text ("notebook")));
  gtk_widget_add_css_class (card, "neo-card");
  gtk_widget_add_css_class (card, "neo-group");
  gtk_widget_add_css_class (card, "ct-notebook");
  scroll = gtk_scrolled_window_new ();
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_max_content_height (GTK_SCROLLED_WINDOW (scroll), ct_mnv_int ("max_height_dp"));
  gtk_scrolled_window_set_propagate_natural_height (GTK_SCROLLED_WINDOW (scroll), TRUE);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scroll),
                                 text_label (empty ? ct_mnv_text ("notebook_empty") : m->text, "neo-row-sub"));
  gtk_box_append (GTK_BOX (card), scroll);
  buttons = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_halign (buttons, GTK_ALIGN_END);
  if (!empty)
    gtk_box_append (GTK_BOX (buttons), action_button (ct_mnv_text ("clear"), G_CALLBACK (on_clear), m));
  gtk_box_append (GTK_BOX (buttons), action_button (ct_mnv_text ("edit"), G_CALLBACK (on_edit), m));
  gtk_box_append (GTK_BOX (card), buttons);
  gtk_box_append (GTK_BOX (m->body), card);
}

#define VOICE_ICON "audio-input-microphone-symbolic"

static void
recognition_rows (M *m)
{
  gboolean running = voice_flag (m, "running"), enrolled = person_flag (m, "voiceprint");
  gint64 faces = person_int (m, "faces");
  g_autofree char *faces_count = number (faces);
  g_autofree char *faces_text = faces ? ct_mnv_textf ("faces_value", (const char *const[]) { "n", faces_count, NULL })
                                      : g_strdup (ct_mnv_text ("faces_none"));
  JsonObject *learn = m->voice ? ns_json_obj (m->voice, "learn") : NULL;
  g_autofree char *clips = number (voice_int (learn, "learned")), *need = number (voice_int (learn, "needed"));
  g_autofree char *learn_text = NULL;
  const char *voice_text;

  heading (m, ct_mnv_text ("recognition"));
  entry_row (m, "ct-person-symbolic", "yellow", ct_mnv_text ("faces_row"), faces_text, NULL, TRUE);

  if (m->voice && !running)
    voice_text = ct_mnv_text ("voice_off");
  else
    voice_text = ct_mnv_text (enrolled ? "voice_enrolled" : "voice_none");
  entry_row (m, VOICE_ICON, "orange", ct_mnv_text ("voice_row"), voice_text, NULL, TRUE);
  if (running && !voice_flag (m, "enrolling"))
    entry_row (m, "ct-add-symbolic", "green", ct_mnv_text ("voice_enroll"), NULL, on_enroll, TRUE);
  if (running && enrolled && !enrolling_here (m))
    entry_row (m, "ct-delete-symbolic", "red", ct_mnv_text ("voice_forget"), NULL, on_voice_forget, TRUE);

  if (!learning (m))
    learn_text = g_strdup (ct_mnv_text ("learn_off"));
  else if (voice_int (learn, "learned") < voice_int (learn, "needed"))
    learn_text = ct_mnv_textf ("learn_progress", (const char *const[]) { "clips", clips, "need", need, NULL });
  else
    learn_text = ct_mnv_textf ("learn_progress_done", (const char *const[]) { "clips", clips, NULL });
  entry_row (m, VOICE_ICON, "purple", ct_mnv_text ("learn_row"), learn_text, on_learn, running);
  if (voice_int (learn, "learned") > 0)
    entry_row (m, "ct-delete-symbolic", "red", ct_mnv_text ("clips_forget"), NULL, on_clips, TRUE);
}

static void
set_title (M *m, const char *text)
{
  gtk_label_set_text (GTK_LABEL (m->title), text);
  gtk_widget_set_visible (m->title, text && *text);
}

static void
render (M *m)
{
  EContact *contact = contact_of (m);
  JsonArray *channels = ct_mnv_list ("channel_list");
  g_autofree char *person = object_text (m->person), *voice = object_text (m->voice), *role = object_text (m->role);
  g_autoptr (GString) now = g_string_new (NULL);
  GtkWidget *child;

  if (!ct_mnv_ui_ready ())
    return;
  /* what the card shows depends on all of this: the same again is not built again (the scroll would be lost) */
  g_string_append_printf (now, "%s\n%s\n%s\n%s\n%d\n%s", person, voice, m->text ? m->text : "",
                          m->name ? m->name : "", contact != NULL, role);
  for (guint i = 0; contact && channels && i < json_array_get_length (channels); i++)
    {
      JsonObject *channel = json_array_get_object_element (channels, i);
      g_autofree char *value = ct_contact_get_channel (contact, ct_mnv_channel_scheme (channel),
                                                       ns_json_str (channel, "legacy_property"), ct_mnv_im_form ());

      g_string_append_printf (now, "\n%s", value);
    }
  if (m->shown && g_str_equal (now->str, m->shown))
    {
      busy_update (m);
      return;
    }
  g_free (m->shown);
  m->shown = g_strdup (now->str);
  while ((child = gtk_widget_get_first_child (m->body)))
    gtk_box_remove (GTK_BOX (m->body), child);
  set_title (m, ct_mnv_text ("title"));
  role_rows (m);
  if (m->role && g_strcmp0 (ns_json_str (m->role, "state"), "self") == 0)
    {
      /* Minerva's own contact: hers, not one of the people; no notebook, her channels only */
      channel_rows (m);
      gtk_widget_set_visible (m->card, TRUE);
      return;
    }
  notebook_rows (m);
  channel_rows (m);
  recognition_rows (m);
  gtk_widget_set_visible (m->card, TRUE);
  busy_update (m);
}

/* ---- loading: `people by-contact`, `people notebook get`, `people voice-status` ---- */

static void
load_done (M *m)
{
  m->loading = FALSE;
  if (m->again)
    {
      m->again = FALSE;
      load (m);
    }
}

static void
voice_loaded (JsonObject *root, const char *err, gpointer data)
{
  M *m = data;

  if (!err)
    {
      g_clear_pointer (&m->voice, json_object_unref);
      m->voice = json_object_ref (root);
    }
  render (m);
  load_done (m);
}

static void
notebook_loaded (JsonObject *root, const char *err, gpointer data)
{
  M *m = data;

  if (err)
    {
      load_done (m);            /* keeps what it shows */
      return;
    }
  g_free (m->text);
  m->text = g_strdup (ns_json_str (root, "text"));
  /* the voice service every time while there is something to follow (a voice being recorded, the learning), else only
   * the first time */
  if (!m->voice || enrolling_here (m) || voice_flag (m, "enrolling") || learning (m))
    ct_mnv_voice_status (G_OBJECT (m->card), voice_loaded, m);
  else
    {
      render (m);
      load_done (m);
    }
}

static void
person_found (JsonObject *root, const char *err, gpointer data)
{
  M *m = data;
  JsonObject *who;

  if (err)
    {
      role_read (m);
      load_done (m);            /* keeps what it shows (hidden before the first answer) */
      return;
    }
  who = ns_json_obj (root, "person");
  /* a load from before a change's answer does not put the old role back */
  if (m->loads >= m->role_wait)
    {
      g_clear_pointer (&m->role, json_object_unref);
      if (ns_json_obj (root, "role"))
        m->role = json_object_ref (ns_json_obj (root, "role"));
    }
  g_clear_pointer (&m->person, json_object_unref);
  if (who)
    m->person = json_object_ref (who);
  role_read (m);
  ct_mnv_notebook (G_OBJECT (m->card), m->uid, notebook_loaded, m);
}

static void
load (M *m)
{
  if (!ct_mnv_ui_ready ())
    return;
  if (m->loading)
    {
      m->again = TRUE;
      return;
    }
  m->loading = TRUE;
  m->loads++;
  ct_mnv_by_contact (G_OBJECT (m->card), m->uid, person_found, m);
}

static gboolean
poll_tick (gpointer data)
{
  load (data);
  return G_SOURCE_CONTINUE;
}

static void
poll_start (M *m)
{
  if (!m->poll && ct_mnv_ui_ready () && ct_mnv_int ("poll_s") > 0)
    m->poll = g_timeout_add_seconds ((guint) ct_mnv_int ("poll_s"), poll_tick, m);
}

static void
on_map (GtkWidget *card, gpointer data)
{
  M *m = data;

  poll_start (m);
  if (!m->loading)              /* back on the card (from the editor, another app): as it is now */
    load (m);
}

static void
on_unmap (GtkWidget *card, gpointer data)
{
  M *m = data;

  g_clear_handle_id (&m->poll, g_source_remove);
}

static void
ui_loaded (JsonObject *root, const char *err, gpointer data)
{
  M *m = data;

  if (err)
    return;                     /* no Minerva people here: no card */
  if (gtk_widget_get_mapped (m->card))
    poll_start (m);
  load (m);
}

static void
m_free (gpointer data)
{
  M *m = data;

  g_clear_handle_id (&m->poll, g_source_remove);
  g_clear_pointer (&m->person, json_object_unref);
  g_clear_pointer (&m->voice, json_object_unref);
  g_clear_pointer (&m->role, json_object_unref);
  g_free (m->uid);
  g_free (m->name);
  g_free (m->text);
  g_free (m->shown);
  g_free (m->op_busy);
  g_free (m);
}

GtkWidget *
ct_minerva_card_new (GtkWidget *window, const char *uid)
{
  M *m;

  if (!uid || !*uid || !ct_mnv_available ())
    return NULL;
  m = g_new0 (M, 1);
  m->window = window;
  m->uid = g_strdup (uid);
  m->card = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_set_visible (m->card, FALSE);
  m->title = neo_group_title_new ("");
  gtk_box_append (GTK_BOX (m->card), m->title);
  m->busy = ct_busy_new ();
  gtk_box_append (GTK_BOX (m->card), m->busy);
  m->body = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_box_append (GTK_BOX (m->card), m->body);
  g_object_set_data_full (G_OBJECT (m->card), "ct-minerva", m, m_free);
  g_signal_connect (m->card, "map", G_CALLBACK (on_map), m);
  g_signal_connect (m->card, "unmap", G_CALLBACK (on_unmap), m);
  ct_mnv_ui_load (G_OBJECT (m->card), ui_loaded, m);
  return m->card;
}

void
ct_minerva_card_update (GtkWidget *card, const char *name)
{
  M *m = g_object_get_data (G_OBJECT (card), "ct-minerva");

  if (!m)
    return;
  g_free (m->name);
  m->name = g_strdup (name);
  if (ct_mnv_ui_ready () && m->shown)
    {
      set_title (m, ct_mnv_text ("title"));
      render (m);               /* the channels may have changed */
    }
}
