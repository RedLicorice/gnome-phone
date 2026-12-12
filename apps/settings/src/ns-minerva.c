/* The Minerva page: which model the phone's agent thinks with, its fallbacks, per-role models, voice, budgets, and
 * whether the keys are there. Everything is read and written through `minerva-config` (Minerva's repository,
 * config/): `status --json` to read, `set key=value --apply --json` to write. The page keeps no state of its own,
 * and never shows a key: it takes one in a password dialog, hands it to `minerva-config key set` on stdin (never in
 * argv) and shows only "set, …last4" or "missing". */
#include <gio/gdesktopappinfo.h>
#include <glib/gi18n.h>
#include "ns-pages.h"
#include "ns-mc.h"
#include "ns-ui.h"
#include "ns-voice-enroll.h"

#include <json-glib/json-glib.h>

#define str_of ns_json_str
#define obj_of ns_json_obj
#define arr_of ns_json_arr

typedef struct Mn Mn;

/* which of Minerva's pages this is: the index and the pages it lists. Each builds only the cards it has, so a
 * refresh fills what is there and skips the rest. MN_GROUPS is a page made only of data: the setting groups and the
 * link rows that name its id (`gpage`), Minerva's own (Memory, Smart network) or a system page's (Display,
 * Connections...) that takes them in (ns_minerva_embed). */
typedef enum { MN_INDEX, MN_BRAIN, MN_VOICE, MN_PROMPT, MN_BUDGET, MN_GROUPS } MnKind;

struct Mn {
  MnKind     kind;
  char      *gpage;                     /* MN_GROUPS: the page id its groups and links name */
  gboolean   embedded;                  /* MN_GROUPS inside a system page: the page's title is the system page's */
  AdwNavigationPage *page;
  GtkWidget *content;                   /* the page's column: its cards are appended here */
  GtkWidget *msg;                       /* what is being applied (a result is a toast, an error a popup) */
  GtkWidget *brain_g, *roles_g, *voice_g; /* filled once, with the first status (the pickers need the model list) */
  GtkWidget *chain, *stt, *notes;       /* rebuilt on every refresh (no pickers inside) */
  GtkWidget *stt_timeout;               /* the cloud recognizers' time limit row */
  GtkWidget *voice_id, *voice_cap, *budget_g; /* rows updated in place */
  GtkWidget *keys_g;                    /* Budget: a row per key in Account, its monthly cap and spend (rebuilt) */
  GtkWidget *events, *bypass;           /* the events' day (the harness's daily cap of them), and the harness's Bypass */
  GtkWidget *sg_box;                    /* the data-driven groups (setting_groups of the status) go in here */
  GtkWidget *status_model, *status_spend; /* the index's status card: the model in use, this month's spend */
  GtkWidget *vp_info;                   /* the voiceprint's state row (a group's "voiceprint" data) */
  char      *vp_text[3];                /* its texts: enrolled, none, enrolling ({got}, {need}) */
  GPtrArray *vp_actions;                /* the voiceprint buttons: "mn-when" says in which state each shows */
  GtkWidget *ph_info;                   /* the owner's secret phrase: its row (a group's "phrase" data) */
  char      *ph_help, *ph_remote;       /* its subtitle: the help, or the remote recogniser's warning ({engines}) */
  guint      poll_id;                   /* refreshes while an enrollment runs */
  guint      poll_s;
  GPtrArray *srows;                     /* their rows: "mn-key", "mn-kind" (and "mn-ids" for a picker) */
  GPtrArray *caps;                      /* the budget rows: each has its brain.conf key in "mn-key" */
  JsonObject *st;                       /* the last status */
  GStrv      chain_ids;                 /* the configured fallbacks, in order */
  GStrv      stt_ids;                   /* the speech recognizers, in order (voice.stt_chain) */
  JsonObject *stt_probe;                /* the recognizers' slow checks (stt-status), once they come */
  gboolean   picks_built;               /* the pickers are built once: a refresh must not free what a picker page points to */
  gboolean   entries_built;             /* the index's rows are built once, from minerva_ui.json */
  gboolean   busy;
  gboolean   read_failed;               /* its popup shown: once until a status comes */
  /* the phone's language models (a group's "llm" data): a switch each, one on at most; the one on shows its server */
  JsonObject *llm_ui;                   /* its texts */
  GtkWidget *llm_g, *llm_stats_g;       /* the models' switches; the server card of the one on */
  GtkWidget *llm_state, *llm_in, *llm_out, *llm_mem, *llm_bat;
  NsBusy    *llm_busy;                  /* while a model starts or stops */
  guint      llm_poll;                  /* asks the server's statistics again while one is on */
  gboolean   llm_switching, llm_asking, llm_read_failed;
};

/* ---- running minerva-config (ns-mc.c) ---- */

typedef void (*MnDone) (Mn *m, JsonObject *root, const char *err, gpointer data);

typedef struct {
  Mn      *m;
  MnDone   done;
  gpointer data;
} Job;

static void
job_done (JsonObject *root, const char *err, gpointer data)
{
  Job *j = data;
  j->done (j->m, root, err, j->data);
  g_free (j);
}

/* `stdin_text` (or NULL) goes to the program's standard input: how a key travels, so it is in no process list */
static void
mn_run_in (Mn *m, const char *const *args, const char *stdin_text, MnDone done, gpointer data)
{
  Job *j = g_new0 (Job, 1);
  j->m = m;
  j->done = done;
  j->data = data;
  ns_mc_run (G_OBJECT (m->page), args, stdin_text, job_done, j);
}

static void
mn_run (Mn *m, const char *const *args, MnDone done, gpointer data)
{
  mn_run_in (m, args, NULL, done, data);
}

static void
say (Mn *m, const char *text)
{
  gtk_label_set_text (GTK_LABEL (m->msg), text);
  gtk_widget_set_visible (m->msg, text && *text);
}

/* ---- reading the status ---- */

static const char *
setting (Mn *m, const char *key)
{
  return str_of (obj_of (m->st, "brain"), key);
}

/* the index page's own texts (minerva_ui.json, through the status) */
static JsonObject *
mn_ui (Mn *m)
{
  return obj_of (m->st, "minerva_ui");
}

static JsonObject *
mn_ui_page (Mn *m, const char *id)
{
  JsonObject *p = obj_of (obj_of (mn_ui (m), "pages"), id);
  return p ? p : obj_of (obj_of (mn_ui (m), "subpages"), id);   /* a page of its own that is no index entry */
}

/* a text of minerva_ui.json's "labels": the ones every page shares (`page` NULL), or a page's own. Like every text of
 * these pages it is data only: an older minerva-config without it shows nothing, nothing is guessed */
static const char *
mn_label (Mn *m, const char *page, const char *key)
{
  return str_of (obj_of (page ? mn_ui_page (m, page) : mn_ui (m), "labels"), key);
}

/* `tmpl` with each "{name}" of the NULL-terminated name, value pairs replaced by its value */
static char *
mn_fill (const char *tmpl, ...)
{
  GString *t = g_string_new (tmpl);
  va_list ap;
  va_start (ap, tmpl);
  for (const char *name; (name = va_arg (ap, const char *));) {
    const char *value = va_arg (ap, const char *);
    g_string_replace (t, name, value ? value : "", 0);
  }
  va_end (ap);
  return g_string_free (t, FALSE);
}

/* the tags after a model's name: Minerva's pages take theirs from the data (mn_tags), the model picker of
 * Permissions (an English page, ns-perm.c) has its own */
typedef struct {
  const char *sees, *free, *not_listed;
} ModelTags;

static const ModelTags PICK_TAGS = { N_ ("sees images"), N_ ("free"), N_ ("not listed") };

static ModelTags
mn_tags (Mn *m)
{
  return (ModelTags) { mn_label (m, NULL, "sees_images"), mn_label (m, NULL, "free"),
                       mn_label (m, NULL, "not_listed") };
}

/* " • tag" after `s`, when the tag is wanted and has a text */
static void
tag_append (GString *s, gboolean on, const char *tag)
{
  if (on && tag && *tag)
    g_string_append_printf (s, " • %s", tag);
}

/* whether the catalog lists a model of this provider (a group with "needs_provider": the phone's own model) */
static gboolean
provider_listed (Mn *m, const char *provider)
{
  JsonArray *a = arr_of (m->st, "models");
  for (guint i = 0; a && i < json_array_get_length (a); i++)
    if (!g_strcmp0 (str_of (json_array_get_object_element (a, i), "provider"), provider))
      return TRUE;
  return FALSE;
}

/* the catalog entry of a model id, or NULL */
static JsonObject *
model_of (Mn *m, const char *id)
{
  JsonArray *a = arr_of (m->st, "models");
  for (guint i = 0; a && i < json_array_get_length (a); i++) {
    JsonObject *o = json_array_get_object_element (a, i);
    if (!g_strcmp0 (str_of (o, "id"), id))
      return o;
  }
  return NULL;
}

static char *
model_label (JsonObject *o, const ModelTags *tags)
{
  const char *name = str_of (o, "name");
  GString *s = g_string_new (*name ? name : str_of (o, "id"));
  gboolean vision = json_object_has_member (o, "vision") && json_object_get_boolean_member (o, "vision");
  gboolean free = json_object_has_member (o, "free") && json_object_get_boolean_member (o, "free");
  if (g_strcmp0 (str_of (o, "provider"), "opencode"))   /* the provider tells equal names apart */
    g_string_append_printf (s, " (%s)", str_of (o, "provider"));
  tag_append (s, vision, tags->sees);
  tag_append (s, free, tags->free);
  return g_string_free (s, FALSE);
}

/* a label for an id that may be missing from the catalog */
static char *
id_label (Mn *m, const char *id)
{
  JsonObject *o = model_of (m, id);
  ModelTags tags = mn_tags (m);
  if (o)
    return model_label (o, &tags);
  GString *s = g_string_new (id);
  tag_append (s, TRUE, tags.not_listed);
  return g_string_free (s, FALSE);
}

/* ---- writing ---- */

static void mn_refresh (Mn *m);
static void build_rows (Mn *m);
static void build_page (Mn *m);
static void index_fill (Mn *m);

static void
set_done (Mn *m, JsonObject *root, const char *err, gpointer data)
{
  m->busy = FALSE;
  say (m, "");
  if (err) {
    ns_fail (GTK_WIDGET (m->page), _ ("Not saved"), err);
  } else {
    JsonArray *restarted = arr_of (root, "restarted");
    g_autoptr (GString) s = g_string_new (mn_label (m, NULL, data ? "saved" : "saved_applied"));
    g_autoptr (GString) names = g_string_new (NULL);
    for (guint i = 0; restarted && i < json_array_get_length (restarted); i++)
      g_string_append_printf (names, "%s%s", i ? ", " : "", json_array_get_string_element (restarted, i));
    if (names->len) {
      g_autofree char *r = mn_fill (mn_label (m, NULL, "restarted"), "{services}", names->str, NULL);
      g_string_append (s, r);
    }
    ns_toast (s->str);
  }
  mn_refresh (m);
}

static void
mn_set_ex (Mn *m, const char *key, const char *value, gboolean apply)
{
  if (m->busy) {
    ns_toast (mn_label (m, NULL, "busy"));
    return;
  }
  m->busy = TRUE;
  say (m, mn_label (m, NULL, "applying"));
  g_autofree char *pair = g_strdup_printf ("%s=%s", key, value);
  const char *const with[] = { "set", "--apply", "--json", "--quiet", pair, NULL };
  const char *const without[] = { "set", "--json", "--quiet", pair, NULL };
  mn_run (m, apply ? with : without, set_done, apply ? NULL : GINT_TO_POINTER (1));
}

static void
mn_set (Mn *m, const char *key, const char *value)
{
  mn_set_ex (m, key, value, TRUE);
}

/* ---- pickers (built once) ---- */

/* ---- the voice test (a picker row's "try" data): a text field and a button at the top of the voice picker; a voice
 * picked, or the button, speaks the field's text with that voice (`minerva-config voice preview`) ---- */

#define TRY_SCHEMA "de.yesman.NeoSettings"
#define TRY_KEY    "voice-test-text"   /* the owner's test text; empty: the data's own */

typedef struct {
  Mn         *m;
  JsonObject *conf;       /* label, text, button, playing, failed */
  GSettings  *s;          /* where the owner's text is kept (NULL: an older schema, the data's text each time) */
  char       *text;       /* the text to speak: the owner's, else the data's */
  GtkWidget  *field;      /* the picker page's text row and button (weak: the page may be gone), the button's looks */
  GtkWidget  *button, *idle, *busy;
  guint       running;    /* tests asked and not answered (a newer one cuts the one that plays) */
} Try;

static void
try_clear (Try *t)
{
  g_clear_object (&t->s);
  g_free (t->text);
  json_object_unref (t->conf);
}

static void
try_unref (Try *t)
{
  g_rc_box_release_full (t, (GDestroyNotify) try_clear);
}

/* the button: its label, or a spinner and "Speaking…" while a test plays */
static void
try_show (Try *t)
{
  if (!t->button)
    return;
  gtk_widget_set_visible (t->idle, t->running == 0);
  gtk_widget_set_visible (t->busy, t->running > 0);
}

static void
try_done (Mn *m, JsonObject *root, const char *err, gpointer data)
{
  Try *t = data;
  t->running--;
  try_show (t);
  if (err)
    ns_fail (t->button ? t->button : GTK_WIDGET (m->page), str_of (t->conf, "failed"), err);
  try_unref (t);
}

/* the field's text kept as the owner's (none when emptied or back to the data's) */
static void
try_entered (const char *text, gpointer data)
{
  Try *t = data;
  if (!text)
    return;
  g_autofree char *trimmed = g_strstrip (g_strdup (text));
  gboolean own = *trimmed && g_strcmp0 (trimmed, str_of (t->conf, "text"));
  g_free (t->text);
  t->text = g_strdup (*trimmed ? trimmed : str_of (t->conf, "text"));
  if (t->s)
    g_settings_set_string (t->s, TRY_KEY, own ? trimmed : "");
}

static void
try_speak (Try *t, const char *voice)
{
  if (t->field)
    try_entered (ns_row_value_get (t->field), t);   /* what the field shows now, even before Enter */
  const char *const args[] = { "voice", "preview", "--json", "--voice", voice, NULL };
  t->running++;
  try_show (t);
  mn_run_in (t->m, args, t->text, try_done, g_rc_box_acquire (t));
}

typedef struct {
  Mn    *m;
  char  *key;
  GStrv  ids;
  gboolean preview;   /* a sound picker ("preview": "tune"): a pick plays the sound too */
  Try   *try;         /* a voice picker ("try"): a pick speaks the test text */
  GtkWidget *row;
} Choice;

static void
try_clicked (GtkButton *b, gpointer data)
{
  Choice *c = data;
  guint i = ns_row_pick_selected (c->row);
  try_speak (c->try, i < g_strv_length (c->ids) ? c->ids[i] : "");
}

/* the top of the voice picker: the test text, then the button */
static void
try_header (GtkWidget *content, gpointer data)
{
  Choice *c = data;
  Try *t = c->try;
  GtkWidget *g = ns_group (content, NULL);
  t->field = ns_row_value (g, str_of (t->conf, "label"), t->text, FALSE, try_entered, t);
  g_object_add_weak_pointer (G_OBJECT (t->field), (gpointer *) &t->field);
  t->button = gtk_button_new ();
  gtk_widget_add_css_class (t->button, "suggested-action");
  gtk_widget_add_css_class (t->button, "pill");
  gtk_widget_set_halign (t->button, GTK_ALIGN_CENTER);
  gtk_widget_set_margin_top (t->button, 12);
  gtk_widget_set_margin_bottom (t->button, 12);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  t->idle = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_box_append (GTK_BOX (t->idle), gtk_image_new_from_icon_name ("media-playback-start-symbolic"));
  gtk_box_append (GTK_BOX (t->idle), gtk_label_new (str_of (t->conf, "button")));
  t->busy = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *spin = gtk_spinner_new ();
  gtk_spinner_set_spinning (GTK_SPINNER (spin), TRUE);
  gtk_box_append (GTK_BOX (t->busy), spin);
  gtk_box_append (GTK_BOX (t->busy), gtk_label_new (str_of (t->conf, "playing")));
  gtk_box_append (GTK_BOX (box), t->idle);
  gtk_box_append (GTK_BOX (box), t->busy);
  gtk_button_set_child (GTK_BUTTON (t->button), box);
  g_object_add_weak_pointer (G_OBJECT (t->button), (gpointer *) &t->button);
  g_signal_connect (t->button, "clicked", G_CALLBACK (try_clicked), c);
  gtk_box_append (GTK_BOX (content), t->button);
  try_show (t);
}

/* a picker with the voice test at the top of its page */
static void
choice_try (Choice *c, JsonObject *conf)
{
  Try *t = g_rc_box_new0 (Try);
  t->m = c->m;
  t->conf = json_object_ref (conf);
  t->s = ns_settings (TRY_SCHEMA);
  if (t->s && !ns_has_key (t->s, TRY_KEY))
    g_clear_object (&t->s);
  g_autofree char *kept = t->s ? g_settings_get_string (t->s, TRY_KEY) : NULL;
  t->text = g_strdup (kept && *kept ? kept : str_of (conf, "text"));
  c->try = t;
  ns_row_pick_set_header (c->row, try_header, c);
}

static void
choice_free (Choice *c)
{
  g_free (c->key);
  g_strfreev (c->ids);
  if (c->try)
    try_unref (c->try);
  g_free (c);
}

/* a sound that does not play says nothing: the pick is saved all the same */
static void
preview_done (Mn *m, JsonObject *root, const char *err, gpointer data)
{
}

static void
choice_picked (GtkWidget *row, guint index, gpointer data)
{
  Choice *c = data;
  if (index >= g_strv_length (c->ids))
    return;
  const char *id = c->ids[index];
  if (c->preview && *id && g_strcmp0 (id, "-")) {
    const char *const args[] = { "sound", "preview", id, "--json", NULL };
    mn_run (c->m, args, preview_done, NULL);
    if (!g_strcmp0 (id, setting (c->m, c->key)))
      return;   /* tapped again to hear it: nothing to save */
  }
  if (c->try) {
    try_speak (c->try, id);
    if (!g_strcmp0 (id, setting (c->m, c->key)))
      return;   /* tapped again to hear it: nothing to save */
  }
  mn_set (c->m, c->key, id);
}

/* A picker for `key`: the catalog (only the models that see images when `vision`), with "Same as main" first when
 * `default_label`. A current value the catalog does not list stays selectable as "… • not listed". */
static GtkWidget *
choice_row (Mn *m, GtkWidget *group, const char *title, const char *key, const char *default_label, gboolean vision)
{
  const char *current = setting (m, key);
  g_autoptr (GPtrArray) ids = g_ptr_array_new_with_free_func (g_free);
  g_autoptr (GPtrArray) labels = g_ptr_array_new_with_free_func (g_free);
  if (default_label) {
    g_ptr_array_add (ids, g_strdup (""));
    g_ptr_array_add (labels, g_strdup (default_label));
  }
  JsonArray *a = arr_of (m->st, "models");
  ModelTags tags = mn_tags (m);
  gboolean seen = FALSE;
  for (guint i = 0; a && i < json_array_get_length (a); i++) {
    JsonObject *o = json_array_get_object_element (a, i);
    if (vision && !(json_object_has_member (o, "vision") && json_object_get_boolean_member (o, "vision")))
      continue;
    g_ptr_array_add (ids, g_strdup (str_of (o, "id")));
    g_ptr_array_add (labels, model_label (o, &tags));
    seen = seen || !g_strcmp0 (str_of (o, "id"), current);
  }
  if (*current && !seen) {
    g_ptr_array_add (ids, g_strdup (current));
    g_ptr_array_add (labels, id_label (m, current));
  }
  g_ptr_array_add (ids, NULL);
  g_ptr_array_add (labels, NULL);
  guint selected = default_label ? 0 : G_MAXUINT;
  for (guint i = 0; ids->pdata[i]; i++)
    if (!g_strcmp0 (ids->pdata[i], current) && (*current || !default_label))
      selected = i;
  Choice *c = g_new0 (Choice, 1);
  c->m = m;
  c->key = g_strdup (key);
  c->ids = g_strdupv ((char **) ids->pdata);
  GtkWidget *row = ns_row_pick (group, title, (const char *const *) labels->pdata, selected, choice_picked, c);
  g_object_set_data_full (G_OBJECT (row), "mn-choice", c, (GDestroyNotify) choice_free);
  return row;
}

static void
engine_picked (GtkWidget *row, guint index, gpointer data)
{
  Mn *m = data;
  JsonArray *a = arr_of (m->st, "voice_engines");
  if (a && index < json_array_get_length (a))
    mn_set (m, "voice.engine", str_of (json_array_get_object_element (a, index), "id"));
}

typedef struct {
  Mn   *m;
  char *key;
} Field;

static void
field_entered (const char *text, gpointer data)
{
  Field *f = data;
  if (text)
    mn_set (f->m, f->key, text);
}

static void
field_free (Field *f)
{
  g_free (f->key);
  g_free (f);
}

/* a typed setting; `kind` "int" or "float" (the row's kind in the data) gives the keyboard's number pad */
static GtkWidget *
field_row (Mn *m, GtkWidget *group, const char *title, const char *key, const char *kind)
{
  Field *f = g_new0 (Field, 1);
  f->m = m;
  f->key = g_strdup (key);
  GtkWidget *row = ns_row_value (group, title, "", FALSE, field_entered, f);
  g_object_set_data_full (G_OBJECT (row), "mn-field", f, (GDestroyNotify) field_free);
  if (!g_strcmp0 (kind, "int"))
    ns_row_value_set_purpose (row, GTK_INPUT_PURPOSE_DIGITS);
  else if (!g_strcmp0 (kind, "float"))
    ns_row_value_set_purpose (row, GTK_INPUT_PURPOSE_NUMBER);
  return row;
}

/* The harness's Bypass of its caps for the month (the daily ones, the events', too): the page only asks
 * `minerva-config budget-bypass`, which asks the owner's approval on the gate sheet. Setting it back relocks. */
static void
bypass_done (Mn *m, JsonObject *root, const char *err, gpointer data)
{
  m->busy = FALSE;
  say (m, "");
  if (err)
    ns_fail (GTK_WIDGET (m->page), _ ("Not saved"), err);
  mn_refresh (m);
}

static void
bypass_toggled (GtkWidget *sw, GParamSpec *pspec, gpointer data)
{
  Mn *m = data;
  if (ns_switch_syncing (sw) || m->busy)
    return;
  m->busy = TRUE;
  say (m, mn_label (m, NULL, "applying"));
  const char *const args[] = { "budget-bypass", gtk_switch_get_active (GTK_SWITCH (sw)) ? "on" : "off",
                              "--json", NULL };
  mn_run (m, args, bypass_done, NULL);
}

/* ---- the fallback chain ---- */

/* an ordered list in brain.conf (the fallback chain, the speech recognizers): `ids` is the list as shown, `key` where
 * it is saved. A row's buttons carry the index of its entry. */
typedef struct {
  Mn         *m;
  guint       index;
  const char *key;
  GStrv      *ids;
} ChainOp;

static void
chain_save (Mn *m, const char *key, GStrv ids)
{
  g_autofree char *joined = g_strjoinv (", ", ids);
  mn_set (m, key, joined);
}

/* "a, b c" -> {"a", "b", "c"}; `skip` (or NULL) is left out */
static GStrv
split_ids (const char *text, const char *skip)
{
  g_auto (GStrv) raw = g_strsplit_set (text, ", ", -1);
  GPtrArray *out = g_ptr_array_new ();
  for (guint i = 0; raw[i]; i++)
    if (*raw[i] && g_strcmp0 (raw[i], skip))
      g_ptr_array_add (out, g_strdup (raw[i]));
  g_ptr_array_add (out, NULL);
  return (GStrv) g_ptr_array_free (out, FALSE);
}

static void
chain_move (GtkButton *b, gpointer data)
{
  ChainOp *op = data;
  Mn *m = op->m;
  int by = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (b), "mn-by"));
  guint n = g_strv_length (*op->ids);
  int to = (int) op->index + by;
  if (to < 0 || to >= (int) n)
    return;
  g_auto (GStrv) ids = g_strdupv (*op->ids);
  char *t = ids[op->index];
  ids[op->index] = ids[to];
  ids[to] = t;
  chain_save (m, op->key, ids);
}

static void
chain_remove (GtkButton *b, gpointer data)
{
  ChainOp *op = data;
  Mn *m = op->m;
  g_autoptr (GPtrArray) keep = g_ptr_array_new ();
  for (guint i = 0; (*op->ids)[i]; i++)
    if (i != op->index)
      g_ptr_array_add (keep, (*op->ids)[i]);
  g_ptr_array_add (keep, NULL);
  chain_save (m, op->key, (GStrv) keep->pdata);
}

static GtkWidget *
icon_button (const char *icon, const char *tip, GCallback cb, gpointer data, int by, gboolean sensitive)
{
  GtkWidget *b = gtk_button_new_from_icon_name (icon);
  gtk_widget_add_css_class (b, "flat");
  gtk_widget_add_css_class (b, "circular");
  gtk_widget_set_tooltip_text (b, tip);
  gtk_widget_set_sensitive (b, sensitive);
  g_object_set_data (G_OBJECT (b), "mn-by", GINT_TO_POINTER (by));
  g_signal_connect (b, "clicked", cb, data);
  return b;
}

static void
add_picked (GtkWidget *row, gpointer data)
{
  Mn *m = data;
  const char *id = g_object_get_data (G_OBJECT (row), "mn-id");
  g_auto (GStrv) ids = NULL;
  GPtrArray *a = g_ptr_array_new ();
  for (guint i = 0; m->chain_ids && m->chain_ids[i]; i++)
    g_ptr_array_add (a, m->chain_ids[i]);
  g_ptr_array_add (a, (char *) id);
  g_ptr_array_add (a, NULL);
  g_autofree char *joined = g_strjoinv (", ", (GStrv) a->pdata);
  g_ptr_array_free (a, TRUE);
  mn_set (m, "fallback.chain", joined);
  gtk_widget_activate_action (row, "navigation.pop", NULL);   /* back to Minerva */
}

static void
chain_add (GtkWidget *row, gpointer data)
{
  Mn *m = data;
  GtkWidget *c;
  AdwNavigationPage *page = ns_page_new (mn_label (m, "brain", "add_fallback_title"), &c);
  GtkWidget *g = ns_group (c, NULL);
  JsonArray *a = arr_of (m->st, "models");
  ModelTags tags = mn_tags (m);
  guint shown = 0;
  for (guint i = 0; a && i < json_array_get_length (a); i++) {
    JsonObject *o = json_array_get_object_element (a, i);
    const char *id = str_of (o, "id");
    if (!g_strcmp0 (id, setting (m, "brain.main")) || g_strv_contains ((const char *const *) m->chain_ids, id))
      continue;
    g_autofree char *label = model_label (o, &tags);
    GtkWidget *r = ns_row (g, NULL, NULL, label, id);
    g_object_set_data_full (G_OBJECT (r), "mn-id", g_strdup (id), g_free);
    ns_row_on_activate (r, add_picked, m);
    shown++;
  }
  if (!shown)
    ns_note (c, mn_label (m, "brain", "none_to_add"));
  ns_push (page);
}

static void
chain_free_op (ChainOp *op)
{
  g_free (op);
}

static void
chain_fill (Mn *m)
{
  ns_group_clear (m->chain);
  g_strfreev (m->chain_ids);
  m->chain_ids = split_ids (setting (m, "fallback.chain"), NULL);
  guint n = g_strv_length (m->chain_ids);
  ModelTags tags = mn_tags (m);
  const char *up = mn_label (m, NULL, "earlier"), *down = mn_label (m, NULL, "later");
  const char *rm = mn_label (m, NULL, "remove");
  for (guint i = 0; i < n; i++) {
    JsonObject *o = model_of (m, m->chain_ids[i]);
    const char *name = o ? str_of (o, "name") : "";
    g_autofree char *title = g_strdup (*name ? name : m->chain_ids[i]);
    gboolean vision = o && json_object_has_member (o, "vision") && json_object_get_boolean_member (o, "vision");
    g_autoptr (GString) sub = g_string_new (m->chain_ids[i]);
    tag_append (sub, vision, tags.sees);
    tag_append (sub, !o, tags.not_listed);
    GtkWidget *row = ns_row (m->chain, NULL, NULL, title, sub->str);
    ChainOp *op = g_new0 (ChainOp, 1);
    op->m = m;
    op->index = i;
    op->key = "fallback.chain";
    op->ids = &m->chain_ids;
    g_object_set_data_full (G_OBJECT (row), "mn-op", op, (GDestroyNotify) chain_free_op);
    GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_box_append (GTK_BOX (box), icon_button ("go-up-symbolic", up, G_CALLBACK (chain_move), op, -1, i > 0));
    gtk_box_append (GTK_BOX (box), icon_button ("go-down-symbolic", down, G_CALLBACK (chain_move), op, 1, i + 1 < n));
    gtk_box_append (GTK_BOX (box), icon_button ("list-remove-symbolic", rm, G_CALLBACK (chain_remove), op, 0, TRUE));
    ns_row_suffix (row, box);
  }
  GtkWidget *add = ns_row_button (m->chain, mn_label (m, "brain", "add_fallback"), FALSE, chain_add, m);
  (void) add;
}

/* ---- speech recognition: the engines tried in order, every one movable ---- */

/* the recognizers a chain can name come from minerva-config (status: stt_engines): the installed recognizers; one
 * with "removable": false (Vosk, on the phone) stays in the chain */
static JsonObject *
stt_engine (Mn *m, const char *id)
{
  JsonArray *a = arr_of (m->st, "stt_engines");
  for (guint i = 0; a && i < json_array_get_length (a); i++) {
    JsonObject *o = json_array_get_object_element (a, i);
    if (!g_strcmp0 (str_of (o, "id"), id))
      return o;
  }
  return NULL;
}

/* an engine or a choice the status says can be chosen today (an older minerva-config says nothing: it can) */
static gboolean
selectable (JsonObject *o)
{
  return json_object_get_boolean_member_with_default (o, "selectable", TRUE);
}

/* the recognizers the chain could still take: selectable and not in it yet */
static guint
stt_addable_count (Mn *m)
{
  JsonArray *a = arr_of (m->st, "stt_engines");
  guint n = 0;
  for (guint i = 0; a && i < json_array_get_length (a); i++) {
    JsonObject *o = json_array_get_object_element (a, i);
    if (selectable (o) && !g_strv_contains ((const char *const *) m->stt_ids, str_of (o, "id")))
      n++;
  }
  return n;
}

static const char *
stt_label (Mn *m, const char *id)
{
  const char *n = str_of (stt_engine (m, id), "name");
  return *n ? n : id;
}

/* what to say under an engine: its slow check once it came, else the status's hint */
static const char *
stt_hint (Mn *m, const char *id)
{
  const char *h = m->stt_probe ? str_of (m->stt_probe, id) : "";
  if (!*h)
    h = str_of (obj_of (m->st, "stt_hints"), id);
  return *h ? h : mn_label (m, "voice", "unknown");
}

static void
stt_add_picked (GtkWidget *row, gpointer data)
{
  Mn *m = data;
  const char *id = g_object_get_data (G_OBJECT (row), "mn-id");
  g_autoptr (GPtrArray) a = g_ptr_array_new ();
  for (guint i = 0; m->stt_ids && m->stt_ids[i]; i++)
    g_ptr_array_add (a, m->stt_ids[i]);
  g_ptr_array_add (a, (char *) id);
  g_ptr_array_add (a, NULL);
  chain_save (m, "voice.stt_chain", (GStrv) a->pdata);
  gtk_widget_activate_action (row, "navigation.pop", NULL);   /* back to Minerva */
}

static void
stt_add (GtkWidget *row, gpointer data)
{
  Mn *m = data;
  GtkWidget *c;
  AdwNavigationPage *page = ns_page_new (mn_label (m, "voice", "add_recognizer_title"), &c);
  GtkWidget *g = ns_group (c, NULL);
  JsonArray *a = arr_of (m->st, "stt_engines");
  guint shown = 0;
  for (guint i = 0; a && i < json_array_get_length (a); i++) {
    JsonObject *o = json_array_get_object_element (a, i);
    const char *id = str_of (o, "id");
    if (g_strv_contains ((const char *const *) m->stt_ids, id))
      continue;
    shown++;
    if (!selectable (o)) {   /* listed with why it cannot be added today */
      GtkWidget *r = ns_row (g, NULL, NULL, stt_label (m, id), str_of (o, "reason"));
      gtk_widget_set_sensitive (r, FALSE);
      continue;
    }
    GtkWidget *r = ns_row (g, NULL, NULL, stt_label (m, id), stt_hint (m, id));
    g_object_set_data_full (G_OBJECT (r), "mn-id", g_strdup (id), g_free);
    ns_row_on_activate (r, stt_add_picked, m);
  }
  if (!shown)
    ns_note (c, mn_label (m, "voice", "none_to_add"));
  ns_push (page);
}

static void
stt_fill (Mn *m)
{
  ns_group_clear (m->stt);
  g_strfreev (m->stt_ids);
  m->stt_ids = split_ids (setting (m, "voice.stt_chain"), NULL);
  guint n = g_strv_length (m->stt_ids);
  const char *up = mn_label (m, NULL, "earlier"), *down = mn_label (m, NULL, "later");
  const char *rm = mn_label (m, NULL, "remove");
  for (guint i = 0; i < n; i++) {
    GtkWidget *row = ns_row (m->stt, NULL, NULL, stt_label (m, m->stt_ids[i]), stt_hint (m, m->stt_ids[i]));
    ChainOp *op = g_new0 (ChainOp, 1);
    op->m = m;
    op->index = i;
    op->key = "voice.stt_chain";
    op->ids = &m->stt_ids;
    g_object_set_data_full (G_OBJECT (row), "mn-op", op, (GDestroyNotify) chain_free_op);
    GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_box_append (GTK_BOX (box), icon_button ("go-up-symbolic", up, G_CALLBACK (chain_move), op, -1, i > 0));
    gtk_box_append (GTK_BOX (box), icon_button ("go-down-symbolic", down, G_CALLBACK (chain_move), op, 1, i + 1 < n));
    /* an engine the chain always keeps (Vosk, "removable": false) has no remove button */
    JsonObject *eng = stt_engine (m, m->stt_ids[i]);
    if (!eng || json_object_get_boolean_member_with_default (eng, "removable", TRUE))
      gtk_box_append (GTK_BOX (box), icon_button ("list-remove-symbolic", rm, G_CALLBACK (chain_remove), op, 0, TRUE));
    ns_row_suffix (row, box);
  }
  if (stt_addable_count (m))
    ns_row_button (m->stt, mn_label (m, "voice", "add_recognizer"), FALSE, stt_add, m);
}

static void
stt_status_done (Mn *m, JsonObject *root, const char *err, gpointer data)
{
  g_clear_pointer (&m->stt_probe, json_object_unref);
  if (!err && root)
    m->stt_probe = json_object_ref (root);
  if (m->st && m->stt)
    stt_fill (m);
}

/* ---- refresh ---- */

static void
note (Mn *m, const char *text)
{
  ns_note (m->notes, text);
}

static void
notes_fill (Mn *m)
{
  GtkWidget *c;
  while ((c = gtk_widget_get_first_child (m->notes)))
    gtk_box_remove (GTK_BOX (m->notes), c);
  JsonObject *eff = obj_of (m->st, "effective");
  const char *in_use = str_of (eff, "main");
  if (*in_use && g_strcmp0 (in_use, setting (m, "brain.main"))) {
    g_autofree char *t = mn_fill (mn_label (m, "brain", "in_use"), "{model}", in_use, NULL);
    note (m, t);
  }
  JsonArray *notes = arr_of (m->st, "notes");
  for (guint i = 0; notes && i < json_array_get_length (notes); i++)
    note (m, json_array_get_string_element (notes, i));
  JsonObject *oc = obj_of (m->st, "opencode");
  JsonArray *models = arr_of (m->st, "models");   /* the phone's own models are listed without opencode */
  if (oc && json_object_has_member (oc, "reachable") && !json_object_get_boolean_member (oc, "reachable") &&
      !(models && json_array_get_length (models)))
    note (m, mn_label (m, "brain", "unreachable"));
}

static void
fill_value (GtkWidget *row, const char *value)
{
  ns_row_value_set (row, value);
}

/* ---- the phone's language models (a group's "llm" data, minerva-config llm): a switch per installed model, one on
 * at most (turning one on serves it and turns the others off); the one on shows its server's state and statistics in a
 * card of its own, asked again every two seconds while the page is shown. No model installed: one greyed row. ---- */

#define LLM_POLL_S 2

static const char *
llm_text (Mn *m, const char *key)
{
  return str_of (m->llm_ui, key);
}

/* a model's name (the status's "llm" list), its id when it has none */
static const char *
llm_name (Mn *m, const char *id)
{
  JsonArray *ms = arr_of (obj_of (m->st, "llm"), "models");
  for (guint i = 0; ms && i < json_array_get_length (ms); i++) {
    JsonObject *o = json_array_get_object_element (ms, i);
    if (!g_strcmp0 (str_of (o, "id"), id) && *str_of (o, "name"))
      return str_of (o, "name");
  }
  return id;
}

static double
llm_num (JsonObject *o, const char *key)
{
  return o && json_object_has_member (o, key) ? json_object_get_double_member (o, key) : 0;
}

static void
llm_stats_done (Mn *m, JsonObject *root, const char *err, gpointer data)
{
  m->llm_asking = FALSE;
  if (err || !root) {
    if (!m->llm_read_failed)   /* it polls: one popup */
      ns_error (GTK_WIDGET (m->page), llm_text (m, "state"), err);
    m->llm_read_failed = TRUE;
    return;
  }
  m->llm_read_failed = FALSE;
  const char *st = str_of (root, "state");
  if (!g_strcmp0 (st, "running") && json_object_get_boolean_member_with_default (root, "busy", FALSE))
    st = "busy";
  const char *shown = str_of (obj_of (m->llm_ui, "states"), st);
  ns_row_set_subtitle (m->llm_state, *shown ? shown : st);

  struct { GtkWidget *row; const char *rate, *live; } rates[] = {
    { m->llm_in, "in_tps", "live_in" }, { m->llm_out, "out_tps", "live_out" } };
  for (guint i = 0; i < G_N_ELEMENTS (rates); i++) {
    g_autofree char *v = g_strdup_printf ("%.1f", llm_num (root, rates[i].rate));
    gboolean live = json_object_get_boolean_member_with_default (root, rates[i].live, FALSE);
    g_autofree char *t = mn_fill (llm_text (m, live ? "rate_now" : "rate_avg"), "{rate}", v, NULL);
    ns_row_set_subtitle (rates[i].row, t);
  }

  double rss = llm_num (root, "rss_kib"), gpu = llm_num (root, "gpu_kib");
  g_autofree char *total = g_strdup_printf ("%.0f", (rss + gpu) / 1024), *gmb = g_strdup_printf ("%.0f", gpu / 1024);
  g_autofree char *mem = mn_fill (llm_text (m, "memory_value"), "{total}", total, "{gpu}", gmb, NULL);
  ns_row_set_subtitle (m->llm_mem, mem);

  JsonObject *b = obj_of (root, "battery");
  gint64 calls = b ? (gint64) llm_num (b, "calls") : 0;
  if (calls > 0) {
    g_autofree char *pct = g_strdup_printf ("%.2f", llm_num (b, "percent"));
    g_autofree char *mwh = g_strdup_printf ("%.1f", llm_num (b, "mwh"));
    g_autofree char *n = g_strdup_printf ("%" G_GINT64_FORMAT, calls);
    g_autofree char *v = mn_fill (llm_text (m, "battery_value"), "{percent}", pct, "{mwh}", mwh, "{calls}", n, NULL);
    g_autofree char *t = g_strdup_printf ("%s\n%s", v, llm_text (m, "battery_help"));
    ns_row_set_subtitle (m->llm_bat, t);
  } else {
    ns_row_set_subtitle (m->llm_bat, llm_text (m, "battery_none"));
  }
}

static void
llm_ask (Mn *m)
{
  if (m->llm_asking || m->llm_switching)
    return;
  m->llm_asking = TRUE;
  const char *const args[] = { "llm", "stats", "--json", NULL };
  mn_run (m, args, llm_stats_done, NULL);
}

static gboolean
llm_tick (gpointer data)
{
  Mn *m = data;
  if (gtk_widget_get_mapped (m->llm_stats_g))
    llm_ask (m);
  return G_SOURCE_CONTINUE;
}

typedef struct {
  gboolean on;
  char    *name;
} LlmOp;

static void
llm_done (Mn *m, JsonObject *root, const char *err, gpointer data)
{
  LlmOp *op = data;
  m->llm_switching = FALSE;
  ns_busy_stop (m->llm_busy);
  if (err) {
    g_autofree char *h = mn_fill (llm_text (m, op->on ? "not_started" : "not_stopped"), "{model}", op->name, NULL);
    ns_error (GTK_WIDGET (m->page), h, err);
  } else {
    g_autofree char *t = mn_fill (llm_text (m, op->on ? "done_on" : "done_off"), "{model}", op->name, NULL);
    ns_toast (t);
  }
  g_free (op->name);
  g_free (op);
  mn_refresh (m);
}

static void
llm_toggled (GtkWidget *sw, GParamSpec *pspec, gpointer data)
{
  Mn *m = data;
  if (ns_switch_syncing (sw) || m->llm_switching)
    return;
  const char *id = g_object_get_data (G_OBJECT (sw), "mn-llm-id");
  LlmOp *op = g_new0 (LlmOp, 1);
  op->on = gtk_switch_get_active (GTK_SWITCH (sw));
  op->name = g_strdup (llm_name (m, id));
  m->llm_switching = TRUE;
  /* one on at most: the others go off at once; nothing can be touched until it is done */
  for (GtkWidget *row = gtk_widget_get_first_child (m->llm_g); row; row = gtk_widget_get_next_sibling (row)) {
    GtkWidget *other = ns_row_get_switch (row);
    if (other && other != sw && op->on)
      ns_switch_quiet (other, FALSE);
    gtk_widget_set_sensitive (row, FALSE);
  }
  ns_group_set_visible (m->llm_stats_g, FALSE);
  g_autofree char *what = mn_fill (llm_text (m, op->on ? "starting" : "stopping"), "{model}", op->name, NULL);
  NsBusyText t = { .what = what, .slow = llm_text (m, "slow"), .slow_s = 5 };
  ns_busy_start (m->llm_busy, &t);
  const char *const use[] = { "llm", "use", id, "--json", NULL };
  const char *const off[] = { "llm", "off", "--json", NULL };
  mn_run (m, op->on ? use : off, llm_done, op);
}

static void
build_llm (Mn *m, JsonObject *lm)
{
  m->llm_ui = json_object_ref (lm);
  m->llm_busy = ns_busy_new (m->sg_box);
  m->llm_stats_g = ns_group (m->sg_box, "");
  m->llm_state = ns_row (m->llm_stats_g, NULL, NULL, llm_text (m, "state"), "");
  m->llm_in = ns_row (m->llm_stats_g, NULL, NULL, llm_text (m, "in"), "");
  m->llm_out = ns_row (m->llm_stats_g, NULL, NULL, llm_text (m, "out"), "");
  m->llm_mem = ns_row (m->llm_stats_g, NULL, NULL, llm_text (m, "memory"), "");
  m->llm_bat = ns_row (m->llm_stats_g, NULL, NULL, llm_text (m, "battery"), "");
  ns_group_set_visible (m->llm_stats_g, FALSE);
}

/* the switches anew from the status; the server card for the one on */
static void
fill_llm (Mn *m)
{
  if (!m->llm_g || m->llm_switching)
    return;
  JsonArray *ms = arr_of (obj_of (m->st, "llm"), "models");
  guint n = ms ? json_array_get_length (ms) : 0;
  const char *on = NULL;
  ns_group_clear (m->llm_g);
  if (!n)
    gtk_widget_set_sensitive (ns_row (m->llm_g, NULL, NULL, llm_text (m, "none"), NULL), FALSE);
  for (guint i = 0; i < n; i++) {
    JsonObject *o = json_array_get_object_element (ms, i);
    gboolean active = json_object_get_boolean_member_with_default (o, "active", FALSE);
    GtkWidget *row = ns_row_switch (m->llm_g, llm_name (m, str_of (o, "id")), NULL, NULL, NULL);
    GtkWidget *sw = ns_row_get_switch (row);
    gtk_switch_set_active (GTK_SWITCH (sw), active);
    g_object_set_data_full (G_OBJECT (sw), "mn-llm-id", g_strdup (str_of (o, "id")), g_free);
    g_signal_connect (sw, "notify::active", G_CALLBACK (llm_toggled), m);
    if (active)
      on = str_of (o, "id");
  }
  GtkWidget *title = g_object_get_data (G_OBJECT (m->llm_stats_g), "ns-group-title");
  if (on && title)
    gtk_label_set_text (GTK_LABEL (title), llm_name (m, on));
  ns_group_set_visible (m->llm_stats_g, on != NULL);
  if (on) {
    llm_ask (m);
    if (!m->llm_poll)
      m->llm_poll = g_timeout_add_seconds (LLM_POLL_S, llm_tick, m);
  } else if (m->llm_poll) {
    g_source_remove (m->llm_poll);
    m->llm_poll = 0;
  }
}

/* ---- the data-driven groups ----
 * `setting_groups` of the status (minerva-config, settings_ui.json) lists titled groups of rows: a key of brain.conf
 * with its label, kind (bool, choice, text, int, float), choices, and help. The page keeps no list of settings of its
 * own: a setting is a line of data there. */

static void
sw_toggled (GtkWidget *sw, GParamSpec *pspec, gpointer data)
{
  Mn *m = data;
  if (ns_switch_syncing (sw) || m->busy)
    return;
  mn_set (m, g_object_get_data (G_OBJECT (sw), "mn-key"), gtk_switch_get_active (GTK_SWITCH (sw)) ? "true" : "false");
}

/* ---- the owner's voiceprint (speaker check of the wake word): a state row and its buttons, all texts from the data ---- */

typedef struct {
  Mn         *m;
  GStrv       args;
  JsonObject *dialog;   /* the enrollment dialog's data, for an action that opens it ("dialog": true) */
} VpAction;

static void
vp_action_done (Mn *m, JsonObject *root, const char *err, gpointer data)
{
  if (err)
    ns_fail (GTK_WIDGET (m->page), _ ("That did not work"), err);
  mn_refresh (m);
}

/* the dialog closed: the voiceprint's row says the new state (the page is kept alive while the dialog is open) */
static void
vp_dialog_done (gpointer data)
{
  AdwNavigationPage *page = data;
  Mn *m = g_object_get_data (G_OBJECT (page), "mn");
  if (m == NULL)
    m = g_object_get_data (G_OBJECT (page), "mn-embed");
  if (m != NULL)
    mn_refresh (m);
  g_object_unref (page);
}

static void
vp_action_run (GtkWidget *row, gpointer data)
{
  VpAction *a = data;
  if (a->dialog) {
    ns_voice_enroll_open (GTK_WIDGET (a->m->page), a->dialog, vp_dialog_done, g_object_ref (a->m->page));
    return;
  }
  mn_run (a->m, (const char *const *) a->args, vp_action_done, NULL);
}

static void
vp_action_free (VpAction *a)
{
  g_strfreev (a->args);
  g_clear_pointer (&a->dialog, json_object_unref);
  g_free (a);
}

static void
build_voiceprint (Mn *m, GtkWidget *grp, JsonObject *vp)
{
  const char *keys[3] = { "enrolled", "none", "enrolling" };
  for (int i = 0; i < 3; i++) {
    g_free (m->vp_text[i]);
    m->vp_text[i] = g_strdup (str_of (vp, keys[i]));
  }
  m->poll_s = (guint) json_object_get_int_member_with_default (vp, "poll_s", 2);
  m->vp_info = ns_row_info (grp, str_of (vp, "label"), "");
  JsonArray *acts = arr_of (vp, "actions");
  for (guint i = 0; acts && i < json_array_get_length (acts); i++) {
    JsonObject *o = json_array_get_object_element (acts, i);
    JsonArray *av = arr_of (o, "args");
    g_autoptr (GPtrArray) v = g_ptr_array_new ();
    for (guint k = 0; av && k < json_array_get_length (av); k++)
      g_ptr_array_add (v, g_strdup (json_array_get_string_element (av, k)));
    g_ptr_array_add (v, NULL);
    VpAction *a = g_new0 (VpAction, 1);
    a->m = m;
    a->args = g_strdupv ((char **) v->pdata);
    if (json_object_get_boolean_member_with_default (o, "dialog", FALSE) && obj_of (vp, "dialog"))
      a->dialog = json_object_ref (obj_of (vp, "dialog"));
    GtkWidget *row = ns_row_button (grp, str_of (o, "label"), json_object_get_boolean_member_with_default (o, "destructive", FALSE),
                                    vp_action_run, a);
    g_object_set_data_full (G_OBJECT (row), "mn-vp-action", a, (GDestroyNotify) vp_action_free);
    g_object_set_data_full (G_OBJECT (row), "mn-when", g_strdup (str_of (o, "when")), g_free);
    g_ptr_array_add (m->vp_actions, row);
  }
}

/* ---- the owner's secret phrase (Minerva's docs/secret-phrase.md): a row and two buttons, every text from the data.
 * The phrase is typed once in a password dialog and goes to `minerva-config people phrase set` on stdin; the page
 * never keeps or shows it, and never says whether one is set. minerva-config asks the owner's finger or PIN on the
 * gate sheet before the memory service takes it. ---- */

typedef struct {
  Mn       *m;
  char     *heading, *body, *ok, *done;
  gboolean  entry, destructive;   /* set: a password entry first; remove: a confirmation */
  GStrv     args;
} PhAction;

static void
ph_action_free (PhAction *a)
{
  g_free (a->heading);
  g_free (a->body);
  g_free (a->ok);
  g_free (a->done);
  g_strfreev (a->args);
  g_free (a);
}

static void
ph_done (Mn *m, JsonObject *root, const char *err, gpointer data)
{
  PhAction *a = data;
  if (err)
    ns_fail (GTK_WIDGET (m->page), _ ("That did not work"), err);
  else if (root && json_object_has_member (root, "ok") && !json_object_get_boolean_member (root, "ok"))
    ns_fail (GTK_WIDGET (m->page), _ ("That did not work"), str_of (root, "error"));
  else
    ns_toast (a->done);
}

static void
ph_entered (const char *text, gpointer data)
{
  PhAction *a = data;
  if (text && *text)
    mn_run_in (a->m, (const char *const *) a->args, text, ph_done, a);
}

static void
ph_answered (gboolean yes, gpointer data)
{
  PhAction *a = data;
  if (yes)
    mn_run (a->m, (const char *const *) a->args, ph_done, a);
}

static void
ph_action_run (GtkWidget *row, gpointer data)
{
  PhAction *a = data;
  if (a->entry)
    ns_ask (row, a->heading, a->body, NULL, TRUE, a->ok, ph_entered, a);
  else
    ns_confirm (row, a->heading, a->body, a->ok, a->destructive, ph_answered, a);
}

static void
ph_button (Mn *m, GtkWidget *grp, JsonObject *o, gboolean entry)
{
  if (!o)
    return;
  PhAction *a = g_new0 (PhAction, 1);
  a->m = m;
  a->heading = g_strdup (str_of (o, "heading"));
  a->body = g_strdup (str_of (o, "body"));
  a->ok = g_strdup (str_of (o, "ok"));
  a->done = g_strdup (str_of (o, "done"));
  a->entry = entry;
  a->destructive = json_object_get_boolean_member_with_default (o, "destructive", FALSE);
  JsonArray *av = arr_of (o, "args");
  g_autoptr (GPtrArray) v = g_ptr_array_new ();
  for (guint k = 0; av && k < json_array_get_length (av); k++)
    g_ptr_array_add (v, g_strdup (json_array_get_string_element (av, k)));
  g_ptr_array_add (v, NULL);
  a->args = g_strdupv ((char **) v->pdata);
  GtkWidget *row = ns_row_button (grp, str_of (o, "label"), a->destructive, ph_action_run, a);
  g_object_set_data_full (G_OBJECT (row), "mn-ph-action", a, (GDestroyNotify) ph_action_free);
}

static void
build_phrase (Mn *m, GtkWidget *grp, JsonObject *ph)
{
  g_free (m->ph_help);
  g_free (m->ph_remote);
  m->ph_help = g_strdup (str_of (ph, "help"));
  m->ph_remote = g_strdup (str_of (ph, "remote"));
  m->ph_info = ns_row_info (grp, str_of (ph, "label"), m->ph_help);
  ph_button (m, grp, obj_of (ph, "set"), TRUE);
  ph_button (m, grp, obj_of (ph, "remove"), FALSE);
}

/* the status's "phrase": {local, remote: [engines]}; a remote recogniser in the chain gives the phrase no weight */
static void
fill_phrase (Mn *m)
{
  JsonObject *ph = obj_of (m->st, "phrase");
  if (!ph || !m->ph_info || !json_object_has_member (ph, "local"))
    return;
  if (json_object_get_boolean_member_with_default (ph, "local", FALSE)) {
    ns_row_set_subtitle (m->ph_info, m->ph_help);
    return;
  }
  JsonArray *remote = arr_of (ph, "remote");
  g_autoptr (GString) names = g_string_new (NULL);
  for (guint i = 0; remote && i < json_array_get_length (remote); i++)
    g_string_append_printf (names, "%s%s", i ? ", " : "", json_array_get_string_element (remote, i));
  g_autoptr (GString) t = g_string_new (m->ph_remote);
  g_string_replace (t, "{engines}", names->str, 0);
  ns_row_set_subtitle (m->ph_info, t->str);
}

static gboolean
poll_tick (gpointer data)
{
  Mn *m = data;
  JsonObject *vp = obj_of (m->st, "voiceprint");
  if (!vp || !json_object_get_boolean_member_with_default (vp, "enrolling", FALSE)) {
    m->poll_id = 0;
    return G_SOURCE_REMOVE;
  }
  mn_refresh (m);
  return G_SOURCE_CONTINUE;
}

static void
fill_voiceprint (Mn *m)
{
  JsonObject *vp = obj_of (m->st, "voiceprint");
  if (!vp || !m->vp_info)
    return;
  gboolean enrolled = json_object_get_boolean_member_with_default (vp, "enrolled", FALSE);
  gboolean enrolling = json_object_get_boolean_member_with_default (vp, "enrolling", FALSE);
  g_autoptr (GString) t = g_string_new (m->vp_text[enrolling ? 2 : enrolled ? 0 : 1]);
  g_autofree char *got = g_strdup_printf ("%d", (int) json_object_get_int_member_with_default (vp, "got", 0));
  g_autofree char *need = g_strdup_printf ("%d", (int) json_object_get_int_member_with_default (vp, "need", 0));
  g_string_replace (t, "{got}", got, 0);
  g_string_replace (t, "{need}", need, 0);
  ns_row_set_subtitle (m->vp_info, t->str);
  for (guint i = 0; i < m->vp_actions->len; i++) {
    GtkWidget *row = m->vp_actions->pdata[i];
    const char *when = g_object_get_data (G_OBJECT (row), "mn-when");
    /* when: "" always, "idle" while no enrollment runs, "enrolled" with a voiceprint and none running */
    gboolean show = !*when || (!g_strcmp0 (when, "idle") && !enrolling) || (!g_strcmp0 (when, "enrolled") && enrolled && !enrolling);
    gtk_widget_set_visible (row, show);
  }
  for (guint i = 0; i < m->srows->len; i++) {
    GtkWidget *row = m->srows->pdata[i];
    if (g_object_get_data (G_OBJECT (row), "mn-needs-vp"))
      gtk_widget_set_sensitive (row, enrolled);
  }
  if (enrolling && !m->poll_id)
    m->poll_id = g_timeout_add_seconds (m->poll_s, poll_tick, m);
}

static void
launch_app_row (GtkWidget *row, gpointer data)
{
  g_autoptr (GDesktopAppInfo) info = g_desktop_app_info_new (g_object_get_data (G_OBJECT (row), "mn-desktop"));
  g_autoptr (GError) error = NULL;

  (void) data;
  if (info && !g_app_info_launch (G_APP_INFO (info), NULL, NULL, &error))
    g_message ("%s: %s", g_app_info_get_id (G_APP_INFO (info)), error ? error->message : "not launched");
}

/* a group's "app": {"desktop": id, "help": subtitle}: the app's own row (its name and icon), only when installed */
static void
build_app_row (GtkWidget *grp, JsonObject *ap)
{
  g_autoptr (GDesktopAppInfo) info = g_desktop_app_info_new (str_of (ap, "desktop"));
  GtkWidget *row = NULL;

  if (!info)
    return;
  row = ns_row_app (grp, G_APP_INFO (info), str_of (ap, "help"));
  g_object_set_data_full (G_OBJECT (row), "mn-desktop", g_strdup (str_of (ap, "desktop")), g_free);
  ns_row_on_activate (row, launch_app_row, NULL);
}

/* ---- a setting that is a list ("list": its items; "flags": the chosen ids of its choices), stored as the items
 * joined by ", " ---- */

/* "a, b c,d" -> {"a", "b c", "d"}: an item keeps its inner spaces, an empty one goes */
static GStrv
split_list (const char *text)
{
  g_auto (GStrv) raw = g_strsplit (text ? text : "", ",", -1);
  GPtrArray *out = g_ptr_array_new ();
  for (guint i = 0; raw[i]; i++) {
    char *t = g_strstrip (raw[i]);
    if (*t)
      g_ptr_array_add (out, g_strdup (t));
  }
  g_ptr_array_add (out, NULL);
  return (GStrv) g_ptr_array_free (out, FALSE);
}

static void
list_save (Mn *m, const char *key, GPtrArray *items)
{
  g_ptr_array_add (items, NULL);
  g_autofree char *joined = g_strjoinv (", ", (GStrv) items->pdata);
  mn_set (m, key, joined);
}

/* a "list" row: its own card, one row per item with a remove button, then the add row */
typedef struct {
  Mn   *m;
  char *key, *value;               /* the value the rows show (NULL: not filled yet) */
  char *add, *heading, *body, *ok; /* the add row and its dialog: the row's "add" data */
} MnList;

static void
mn_list_free (MnList *l)
{
  g_free (l->key);
  g_free (l->value);
  g_free (l->add);
  g_free (l->heading);
  g_free (l->body);
  g_free (l->ok);
  g_free (l);
}

static void
list_remove (GtkButton *b, gpointer data)
{
  MnList *l = data;
  int at = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (b), "mn-by"));
  g_auto (GStrv) items = split_list (setting (l->m, l->key));
  g_autoptr (GPtrArray) keep = g_ptr_array_new ();
  for (int i = 0; items[i]; i++)
    if (i != at)
      g_ptr_array_add (keep, items[i]);
  list_save (l->m, l->key, keep);
}

static void
list_entered (const char *text, gpointer data)
{
  MnList *l = data;
  if (!text)
    return;
  g_autoptr (GString) t = g_string_new (text);
  g_string_replace (t, ",", "", 0);   /* a comma would split the item */
  g_strstrip (t->str);
  if (!*t->str)
    return;
  g_auto (GStrv) items = split_list (setting (l->m, l->key));
  g_autoptr (GPtrArray) all = g_ptr_array_new ();
  for (guint i = 0; items[i]; i++)
    g_ptr_array_add (all, items[i]);
  g_ptr_array_add (all, t->str);
  list_save (l->m, l->key, all);
}

static void
list_add (GtkWidget *row, gpointer data)
{
  MnList *l = data;
  ns_ask (row, l->heading, *l->body ? l->body : NULL, NULL, FALSE, l->ok, list_entered, l);
}

static void
list_fill (GtkWidget *grp, const char *value)
{
  MnList *l = g_object_get_data (G_OBJECT (grp), "mn-list");
  if (!l || !g_strcmp0 (l->value, value))
    return;
  g_free (l->value);
  l->value = g_strdup (value);
  ns_group_clear (grp);
  g_auto (GStrv) items = split_list (value);
  const char *rm = mn_label (l->m, NULL, "remove");
  for (guint i = 0; items[i]; i++) {
    GtkWidget *row = ns_row (grp, NULL, NULL, items[i], NULL);
    ns_row_suffix (row, icon_button ("list-remove-symbolic", rm, G_CALLBACK (list_remove), l, (int) i, TRUE));
  }
  ns_row_button (grp, l->add, FALSE, list_add, l);
}

static GtkWidget *
list_build (Mn *m, JsonObject *r)
{
  const char *label = str_of (r, "label");
  JsonObject *add = obj_of (r, "add");
  MnList *l = g_new0 (MnList, 1);
  l->m = m;
  l->key = g_strdup (str_of (r, "key"));
  l->add = g_strdup (*str_of (add, "label") ? str_of (add, "label") : mn_label (m, "voice", "add"));
  l->heading = g_strdup (*str_of (add, "heading") ? str_of (add, "heading") : label);
  l->body = g_strdup (str_of (add, "body"));
  l->ok = g_strdup (*str_of (add, "ok") ? str_of (add, "ok") : l->add);
  GtkWidget *grp = ns_group (m->sg_box, *label ? label : NULL);
  g_object_set_data_full (G_OBJECT (grp), "mn-list", l, (GDestroyNotify) mn_list_free);
  return grp;
}

/* a "flags" choice switched: the chosen set saved without it, or with it at the end */
static void
flag_toggled (GtkWidget *sw, GParamSpec *pspec, gpointer data)
{
  Mn *m = data;
  if (ns_switch_syncing (sw) || m->busy)
    return;
  const char *key = g_object_get_data (G_OBJECT (sw), "mn-key"), *id = g_object_get_data (G_OBJECT (sw), "mn-flag");
  g_auto (GStrv) items = split_list (setting (m, key));
  g_autoptr (GPtrArray) set = g_ptr_array_new ();
  for (guint i = 0; items[i]; i++)
    if (g_strcmp0 (items[i], id))
      g_ptr_array_add (set, items[i]);
  if (gtk_switch_get_active (GTK_SWITCH (sw)))
    g_ptr_array_add (set, (char *) id);
  list_save (m, key, set);
}

static void
srow_add (Mn *m, GtkWidget *row, JsonObject *r, const char *kind)
{
  g_object_set_data_full (G_OBJECT (row), "mn-key", g_strdup (str_of (r, "key")), g_free);
  g_object_set_data_full (G_OBJECT (row), "mn-kind", g_strdup (kind), g_free);
  g_object_set_data (G_OBJECT (row), "mn-needs-vp", GINT_TO_POINTER (!g_strcmp0 (str_of (r, "needs"), "voiceprint")));
  if (!json_object_get_boolean_member_with_default (r, "selectable", TRUE))   /* this phone cannot have it: greyed out */
    gtk_widget_set_sensitive (row, FALSE);
  g_ptr_array_add (m->srows, row);
}

/* the groups of one page: a group of settings_ui.json names its page, the Voice page when it names none; `after`
 * takes the ones placed after the page's own cards ("place": "after_engines": the Voice page's Comandi, Avanzate).
 * A group's voiceprint and phrase come first, then its rows; a list or a set of flags is a card of its own, titled
 * with its label, and the rows after it go on in a new card. */
static void
build_groups (Mn *m, const char *page, gboolean after)
{
  JsonArray *gs = arr_of (m->st, "setting_groups");
  for (guint i = 0; gs && i < json_array_get_length (gs); i++) {
    JsonObject *g = json_array_get_object_element (gs, i);
    const char *gp = str_of (g, "page");
    if (g_strcmp0 (*gp ? gp : "voice", page) || (*str_of (g, "place") != '\0') != after)
      continue;
    const char *needs = str_of (g, "needs_provider");   /* a phone without that provider has nothing to set there */
    if (*needs && !provider_listed (m, needs))
      continue;
    GtkWidget *grp = ns_group (m->sg_box, str_of (g, "title"));
    gboolean split = FALSE;   /* a list or flags card cut the group: a card left with no row is hidden */
    JsonObject *vp = obj_of (g, "voiceprint");
    if (vp)
      build_voiceprint (m, grp, vp);
    JsonObject *ph = obj_of (g, "phrase");
    if (ph)
      build_phrase (m, grp, ph);
    JsonArray *rows = arr_of (g, "rows");
    for (guint j = 0; rows && j < json_array_get_length (rows); j++) {
      JsonObject *r = json_array_get_object_element (rows, j);
      const char *key = str_of (r, "key"), *kind = str_of (r, "kind"), *label = str_of (r, "label");
      const char *help = str_of (r, "help");
      GtkWidget *row;
      if (!g_strcmp0 (kind, "list") || !g_strcmp0 (kind, "flags")) {
        if (!gtk_widget_get_first_child (grp))
          ns_group_set_visible (grp, FALSE);   /* nothing above it: the list card comes first */
        split = TRUE;
        if (!g_strcmp0 (kind, "list")) {
          srow_add (m, list_build (m, r), r, kind);
        } else {
          GtkWidget *fg = ns_group (m->sg_box, *label ? label : NULL);
          JsonArray *ch = arr_of (r, "choices");
          for (guint k = 0; ch && k < json_array_get_length (ch); k++) {
            JsonObject *o = json_array_get_object_element (ch, k);
            row = ns_row_switch (fg, str_of (o, "label"), NULL, NULL, NULL);
            GtkWidget *sw = ns_row_get_switch (row);
            g_object_set_data_full (G_OBJECT (sw), "mn-key", g_strdup (key), g_free);
            g_object_set_data_full (G_OBJECT (sw), "mn-flag", g_strdup (str_of (o, "id")), g_free);
            g_object_set_data_full (G_OBJECT (row), "mn-flag", g_strdup (str_of (o, "id")), g_free);
            g_signal_connect (sw, "notify::active", G_CALLBACK (flag_toggled), m);
            srow_add (m, row, r, kind);
          }
        }
        grp = ns_group (m->sg_box, NULL);   /* the rows after it */
        continue;
      }
      if (!g_strcmp0 (kind, "bool")) {
        row = ns_row_switch (grp, label, *help ? help : NULL, NULL, NULL);
        GtkWidget *sw = ns_row_get_switch (row);
        g_object_set_data_full (G_OBJECT (sw), "mn-key", g_strdup (key), g_free);
        g_signal_connect (sw, "notify::active", G_CALLBACK (sw_toggled), m);
      } else if (!g_strcmp0 (kind, "choice")) {
        JsonArray *ch = arr_of (r, "choices");
        g_autoptr (GPtrArray) ids = g_ptr_array_new_with_free_func (g_free);
        g_autoptr (GPtrArray) labels = g_ptr_array_new_with_free_func (g_free);
        g_autoptr (GPtrArray) reasons = g_ptr_array_new ();   /* "" = can be chosen; else why not, greyed out */
        for (guint k = 0; ch && k < json_array_get_length (ch); k++) {
          JsonObject *o = json_array_get_object_element (ch, k);
          g_ptr_array_add (ids, g_strdup (str_of (o, "id")));
          g_ptr_array_add (labels, g_strdup (str_of (o, "label")));
          g_ptr_array_add (reasons, (char *) (selectable (o) ? "" : str_of (o, "reason")));
        }
        g_ptr_array_add (ids, NULL);
        g_ptr_array_add (labels, NULL);
        g_ptr_array_add (reasons, NULL);
        Choice *c = g_new0 (Choice, 1);
        c->m = m;
        c->key = g_strdup (key);
        c->ids = g_strdupv ((char **) ids->pdata);
        c->preview = !g_strcmp0 (str_of (r, "preview"), "tune");
        row = ns_row_pick (grp, label, (const char *const *) labels->pdata, 0, choice_picked, c);
        ns_row_pick_set_reasons (row, (const char *const *) reasons->pdata);
        c->row = row;
        if (obj_of (r, "try"))
          choice_try (c, obj_of (r, "try"));
        g_object_set_data_full (G_OBJECT (row), "mn-choice", c, (GDestroyNotify) choice_free);
        if (*help)
          ns_row_set_subtitle (row, help);
      } else {
        row = field_row (m, grp, label, key, kind);
        if (*help)
          ns_row_set_subtitle (row, help);
      }
      srow_add (m, row, r, kind);
    }
    JsonObject *lm = obj_of (g, "llm");   /* the phone's language models: a switch each, then the server card */
    if (lm && !m->llm_g) {
      m->llm_g = grp;
      build_llm (m, lm);
    }
    JsonObject *ap = obj_of (g, "app");   /* a row that opens an app of the group's subject (Neo Voice) */
    if (ap)
      build_app_row (grp, ap);
    if (split && !gtk_widget_get_first_child (grp))
      ns_group_set_visible (grp, FALSE);   /* nothing after the last list card */
    const char *nt = str_of (g, "note");
    if (*nt)
      ns_note (m->sg_box, nt);
  }
}

static void
fill_groups (Mn *m)
{
  for (guint i = 0; i < m->srows->len; i++) {
    GtkWidget *row = m->srows->pdata[i];
    const char *key = g_object_get_data (G_OBJECT (row), "mn-key"), *kind = g_object_get_data (G_OBJECT (row), "mn-kind");
    const char *v = setting (m, key);
    if (!g_strcmp0 (kind, "bool")) {
      ns_switch_quiet (ns_row_get_switch (row), !g_strcmp0 (v, "true"));
    } else if (!g_strcmp0 (kind, "choice")) {
      Choice *c = g_object_get_data (G_OBJECT (row), "mn-choice");
      for (guint k = 0; c && c->ids[k]; k++)
        if (!g_strcmp0 (c->ids[k], v))
          ns_row_pick_select (row, k);
    } else if (!g_strcmp0 (kind, "list")) {
      list_fill (row, v);
    } else if (!g_strcmp0 (kind, "flags")) {
      g_auto (GStrv) items = split_list (v);
      ns_switch_quiet (ns_row_get_switch (row), g_strv_contains ((const char *const *) items,
                                                                 g_object_get_data (G_OBJECT (row), "mn-flag")));
    } else {
      fill_value (row, v);
    }
  }
}

/* this month's spend on the paid keys (EUR, every phone's), as the index's status card shows it */
static char *
spend_text (Mn *m)
{
  JsonObject *labels = obj_of (mn_ui (m), "status");
  JsonArray *a = arr_of (m->st, "key_budgets");
  double eur = 0;
  gboolean any = FALSE, over = FALSE;
  for (guint i = 0; a && i < json_array_get_length (a); i++) {
    JsonObject *o = json_array_get_object_element (a, i);
    if (!json_object_get_boolean_member_with_default (o, "metered", FALSE) || !g_strcmp0 (str_of (o, "unit"), "chars"))
      continue;
    any = TRUE;
    eur += json_object_get_double_member_with_default (o, "used", 0);
    over = over || json_object_get_boolean_member_with_default (o, "over", FALSE);
  }
  if (!any)
    return g_strdup (str_of (labels, "no_cap"));
  g_autofree char *usage = g_strdup_printf ("%.2f", eur);
  g_autofree char *line = mn_fill (str_of (labels, "spend_used"), "{usage}", usage, NULL);
  GString *s = g_string_new (line);
  tag_append (s, over, str_of (labels, "over_cap"));
  return g_string_free (s, FALSE);
}

/* ---- Budget: the keys' monthly caps, one row per key in Account (`minerva-config cap ID VALUE`) ---- */

typedef struct {
  Mn   *m;
  char *id;
} CapAsk;

/* an amount in a key's unit: "€{v}" or "{v} characters" */
static char *
key_amount (Mn *m, const char *unit, double v)
{
  gboolean chars = !g_strcmp0 (unit, "chars");
  g_autofree char *n = g_strdup_printf (chars ? "%.0f" : "%.2f", v);
  return mn_fill (mn_label (m, "budget", chars ? "chars" : "money"), "{v}", n, NULL);
}

static void
cap_saved (Mn *m, JsonObject *root, const char *err, gpointer data)
{
  if (err)
    ns_fail (GTK_WIDGET (m->page), mn_label (m, "budget", "cap_failed"), err);
  else
    ns_toast (mn_label (m, "budget", "cap_saved"));
  mn_refresh (m);
}

static void
cap_entered (const char *text, gpointer data)
{
  CapAsk *a = data;
  if (text) {
    const char *const args[] = { "cap", a->id, text, "--json", NULL };
    mn_run (a->m, args, cap_saved, NULL);
  }
  g_free (a->id);
  g_free (a);
}

static void
key_row_tapped (GtkWidget *row, gpointer data)
{
  Mn *m = data;
  CapAsk *a = g_new0 (CapAsk, 1);
  a->m = m;
  a->id = g_strdup (g_object_get_data (G_OBJECT (row), "mn-id"));
  const char *unit = g_object_get_data (G_OBJECT (row), "mn-unit");
  ns_ask (GTK_WIDGET (m->page), g_object_get_data (G_OBJECT (row), "mn-name"),
          mn_label (m, "budget", !g_strcmp0 (unit, "chars") ? "cap_ask_chars" : "cap_ask_money"),
          g_object_get_data (G_OBJECT (row), "mn-cap"), FALSE, mn_label (m, "budget", "cap_ok"), cap_entered, a);
}

/* the rows again, from the status: a key added in Account appears, a key removed goes */
static void
keys_fill (Mn *m)
{
  if (!m->keys_g)
    return;
  ns_group_clear (m->keys_g);
  JsonArray *a = arr_of (m->st, "key_budgets");
  if (!a || !json_array_get_length (a)) {
    GtkWidget *r = ns_row (m->keys_g, NULL, NULL, mn_label (m, "budget", "no_keys"), NULL);
    gtk_widget_set_sensitive (r, FALSE);
    return;
  }
  for (guint i = 0; i < json_array_get_length (a); i++) {
    JsonObject *o = json_array_get_object_element (a, i);
    const char *unit = str_of (o, "unit"), *cap = str_of (o, "cap");
    gboolean metered = json_object_get_boolean_member_with_default (o, "metered", FALSE);
    gboolean read = json_object_get_boolean_member_with_default (o, "read", FALSE);
    double used = json_object_get_double_member_with_default (o, "used", 0), capv = g_ascii_strtod (cap, NULL);
    g_autofree char *u = key_amount (m, unit, used), *c = key_amount (m, unit, capv), *sub = NULL;
    if (!metered)
      sub = g_strdup (mn_label (m, "budget", "key_unmetered"));
    else if (!read)
      sub = *cap ? mn_fill (mn_label (m, "budget", "key_cap"), "{cap}", c, NULL)
                 : g_strdup (mn_label (m, "budget", "key_no_limit"));
    else if (*cap)
      sub = mn_fill (mn_label (m, "budget", "key_spent_of"), "{used}", u, "{cap}", c, NULL);
    else
      sub = mn_fill (mn_label (m, "budget", "key_spent"), "{used}", u, NULL);
    GString *line = g_string_new (sub);
    tag_append (line, json_object_get_boolean_member_with_default (o, "over", FALSE), mn_label (m, "budget", "key_over"));
    GtkWidget *r = ns_row (m->keys_g, NULL, NULL, str_of (o, "name"), line->str);
    g_string_free (line, TRUE);
    if (!metered) {   /* nothing counts its spend: a cap could not hold, so the row is there but greyed */
      gtk_widget_set_sensitive (r, FALSE);
      continue;
    }
    if (*cap && read) {
      GtkWidget *bar = gtk_level_bar_new_for_interval (0, 1);
      gtk_level_bar_remove_offset_value (GTK_LEVEL_BAR (bar), GTK_LEVEL_BAR_OFFSET_LOW);
      gtk_level_bar_remove_offset_value (GTK_LEVEL_BAR (bar), GTK_LEVEL_BAR_OFFSET_HIGH);
      gtk_level_bar_remove_offset_value (GTK_LEVEL_BAR (bar), GTK_LEVEL_BAR_OFFSET_FULL);
      gtk_level_bar_add_offset_value (GTK_LEVEL_BAR (bar), GTK_LEVEL_BAR_OFFSET_HIGH, 0.9);
      gtk_level_bar_add_offset_value (GTK_LEVEL_BAR (bar), GTK_LEVEL_BAR_OFFSET_LOW, 1.0);
      gtk_level_bar_set_value (GTK_LEVEL_BAR (bar), capv > 0 ? MIN (used / capv, 1.0) : 1.0);
      gtk_widget_set_size_request (bar, 64, -1);
      gtk_widget_set_valign (bar, GTK_ALIGN_CENTER);
      ns_row_suffix (r, bar);
    }
    g_object_set_data_full (G_OBJECT (r), "mn-id", g_strdup (str_of (o, "id")), g_free);
    g_object_set_data_full (G_OBJECT (r), "mn-name", g_strdup (str_of (o, "name")), g_free);
    g_object_set_data_full (G_OBJECT (r), "mn-unit", g_strdup (unit), g_free);
    g_object_set_data_full (G_OBJECT (r), "mn-cap", g_strdup (cap), g_free);
    ns_row_on_activate (r, key_row_tapped, m);
  }
}

/* the model in use, named as the pickers name it: the effective one, else the configured one */
static char *
model_text (Mn *m)
{
  const char *id = str_of (obj_of (m->st, "effective"), "main");
  if (!*id)
    id = setting (m, "brain.main");
  return *id ? id_label (m, id) : g_strdup (str_of (obj_of (mn_ui (m), "status"), "no_model"));
}

static void
update_fields (Mn *m)
{
  if (m->voice_id)
    fill_value (m->voice_id, setting (m, "voice.voice"));
  if (m->voice_cap)
    fill_value (m->voice_cap, setting (m, "voice.daily_chars"));
  if (m->stt_timeout)
    fill_value (m->stt_timeout, setting (m, "voice.stt_timeout_s"));
  for (guint i = 0; m->caps && i < m->caps->len; i++)
    fill_value (m->caps->pdata[i], setting (m, g_object_get_data (m->caps->pdata[i], "mn-key")));
  JsonObject *ev = obj_of (m->st, "events");
  if (ev && m->events) {
    double used = json_object_get_double_member_with_default (ev, "used_eur", 0);
    double budget = json_object_get_double_member_with_default (ev, "cap_eur", 0);
    int online = (int) json_object_get_int_member (ev, "online_daily");
    int online_used = (int) json_object_get_int_member (ev, "online_used");
    g_autofree char *s_used = g_strdup_printf ("%.2f", used), *s_budget = g_strdup_printf ("%.2f", budget);
    g_autofree char *s_online = g_strdup_printf ("%d", online), *s_online_used = g_strdup_printf ("%d", online_used);
    gboolean bypassed = json_object_get_boolean_member (ev, "bypass");
    gboolean running = json_object_get_boolean_member (ev, "running");
    gboolean read = json_object_get_boolean_member_with_default (ev, "read", FALSE);
    g_autofree char *t = mn_fill (mn_label (m, "budget", read ? "events_line" : "events_unread"),
                                  "{used}", s_used, "{budget}", s_budget,
                                  "{bypassed}", bypassed ? mn_label (m, "budget", "bypassed") : "",
                                  "{online_used}", s_online_used, "{online}", s_online,
                                  "{service}", mn_label (m, "budget", running ? "running" : "not_running"), NULL);
    ns_row_set_subtitle (m->events, t);
    if (m->bypass)
      ns_switch_quiet (ns_row_get_switch (m->bypass), json_object_get_boolean_member (ev, "bypass"));
  }
  keys_fill (m);
}

static void
status_done (Mn *m, JsonObject *root, const char *err, gpointer data)
{
  if (err || !root) {
    if (!m->read_failed)   /* a page that polls: one popup */
      ns_error (GTK_WIDGET (m->page), _ ("Could not read Minerva's settings"), err);
    m->read_failed = TRUE;
    return;
  }
  m->read_failed = FALSE;
  if (m->st)
    json_object_unref (m->st);
  m->st = json_object_ref (root);
  if (m->kind == MN_INDEX) {
    index_fill (m);
    return;
  }
  if (!m->picks_built) {
    m->picks_built = TRUE;
    build_page (m);
  }
  if (m->chain)
    chain_fill (m);
  if (m->stt)
    stt_fill (m);
  if (m->notes)
    notes_fill (m);
  update_fields (m);
  fill_groups (m);
  fill_voiceprint (m);
  fill_llm (m);
  fill_phrase (m);
}

static void
mn_refresh (Mn *m)
{
  const char *const args[] = { "status", "--json", "--fast", NULL };
  mn_run (m, args, status_done, NULL);
}

/* ---- the page ---- */

static void
mn_free (Mn *m)
{
  if (m->st)
    json_object_unref (m->st);
  if (m->caps)
    g_ptr_array_free (m->caps, TRUE);
  if (m->srows)
    g_ptr_array_free (m->srows, TRUE);
  if (m->poll_id)
    g_source_remove (m->poll_id);
  if (m->llm_poll)
    g_source_remove (m->llm_poll);
  g_clear_pointer (&m->llm_ui, json_object_unref);
  if (m->vp_actions)
    g_ptr_array_free (m->vp_actions, TRUE);
  for (int i = 0; i < 3; i++)
    g_free (m->vp_text[i]);
  g_strfreev (m->chain_ids);
  g_strfreev (m->stt_ids);
  g_clear_pointer (&m->stt_probe, json_object_unref);
  g_free (m->ph_help);
  g_free (m->ph_remote);
  g_free (m->gpage);
  g_free (m);
}

/* ---- the pages: the index and the four it lists, all built from minerva_ui.json ----
 * The index shows the model in use and this month's spend, then one row per page in the file's order, with its
 * icon, colour, title and subtitle. Each sub-page builds only the cards it has; a refresh fills what is there and
 * skips the rest. No setting, label or order lives in this file: they are lines of the data. */

/* which page a key of minerva_ui.json's "pages" opens: the data names it, this table says where it goes. One entry
 * opens a document in Neo Prompt instead of a sub-page (Minerva's own notebook, which is hers to edit). */
static void
open_self_notebook (GtkWidget *row, gpointer data)
{
  (void) row;
  (void) data;
  ns_prompt_open ("self-notebook", NULL);
}

/* an opener of another app's page: shown only while that app is there (a row that does nothing is worse than none) */
static gboolean
opener_available (const char *id)
{
  if (!g_strcmp0 (id, "self_notebook"))
    return ns_prompt_installed ();
  return TRUE;
}

static const struct {
  const char *id;
  NsActivate  page;
} minerva_pages[] = {
  { "brain", ns_page_minerva_brain },
  { "voice", ns_page_minerva_voice },
  { "prompt", ns_page_prompt },
  { "events", ns_page_events },
  { "messaging", ns_page_messaging },
  { "federation", ns_page_federation },
  { "budget", ns_page_minerva_budget },
  { "memory", ns_page_minerva_memory },
  { "smart_network", ns_page_minerva_smart_network },
  { "avatar", ns_page_minerva_avatar },
  { "self_notebook", open_self_notebook },
};

static NsActivate
page_opener (const char *id)
{
  for (guint k = 0; k < G_N_ELEMENTS (minerva_pages); k++)
    if (!g_strcmp0 (minerva_pages[k].id, id))
      return opener_available (id) ? minerva_pages[k].page : NULL;
  return NULL;
}

/* a sub-page's title, from the data (it arrives with the status: the page opens with a blank one) */
static void
page_title (Mn *m, const char *id)
{
  const char *t = str_of (mn_ui_page (m, id), "title");
  if (*t)
    ns_page_set_title (m->page, t);
}

/* a card's title: a missing or empty one in the data is an untitled card */
static const char *
ui_title (JsonObject *o, const char *name)
{
  const char *t = str_of (o, name);
  return *t ? t : NULL;
}

static void
note_if (JsonObject *notes, const char *name, GtkWidget *content)
{
  const char *t = str_of (notes, name);
  if (*t)
    ns_note (content, t);
}

/* the index's status card and its rows, once, with the first status */
static void
index_build (Mn *m)
{
  JsonObject *ui = mn_ui (m), *labels = obj_of (ui, "status"), *pages = obj_of (ui, "pages");
  GtkWidget *g = ns_group (m->content, NULL);
  m->status_model = ns_row_info (g, str_of (labels, "model"), "");
  m->status_spend = ns_row_info (g, str_of (labels, "spend"), "");
  JsonArray *order = arr_of (ui, "order");
  GtkWidget *eg = NULL;
  for (guint i = 0; order && i < json_array_get_length (order); i++) {
    const char *id = json_array_get_string_element (order, i);
    JsonObject *p = obj_of (pages, id);
    NsActivate page = page_opener (id);
    if (!page || !*str_of (p, "title"))
      continue;   /* a page this build does not have */
    if (!eg)
      eg = ns_group (m->content, NULL);
    GtkWidget *r = ns_row (eg, str_of (p, "icon"), str_of (p, "color"), str_of (p, "title"), str_of (p, "subtitle"));
    ns_row_on_activate (r, page, NULL);
  }
  m->entries_built = TRUE;
}

static void
index_fill (Mn *m)
{
  JsonObject *ui = mn_ui (m);
  if (!*str_of (ui, "title"))
    return;   /* no data file, or an older minerva-config: the page stays empty, nothing is guessed */
  ns_page_set_title (m->page, str_of (ui, "title"));
  if (!m->entries_built)
    index_build (m);
  g_autofree char *model = model_text (m), *spend = spend_text (m);
  ns_row_set_subtitle (m->status_model, model);
  ns_row_set_subtitle (m->status_spend, spend);
}

/* the sub-pages: their cards' titles and notes come from minerva_ui.json too */
static void
brain_build (Mn *m)
{
  JsonObject *p = mn_ui_page (m, "brain"), *s = obj_of (p, "sections"), *n = obj_of (p, "notes");
  page_title (m, "brain");
  m->brain_g = ns_group (m->content, ui_title (s, "model"));
  m->sg_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);   /* settings_ui.json's groups of this page (the phone's model) */
  gtk_box_append (GTK_BOX (m->content), m->sg_box);
  build_groups (m, "brain", FALSE);
  m->notes = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
  gtk_box_append (GTK_BOX (m->content), m->notes);
  m->chain = ns_group (m->content, ui_title (s, "chain"));
  note_if (n, "chain", m->content);
  m->roles_g = ns_group (m->content, ui_title (s, "roles"));
  note_if (n, "roles", m->content);
}

static void
voice_build (Mn *m)
{
  JsonObject *p = mn_ui_page (m, "voice"), *s = obj_of (p, "sections"), *n = obj_of (p, "notes");
  page_title (m, "voice");
  m->sg_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);   /* the wake word (the voiceprint), the reply */
  gtk_box_append (GTK_BOX (m->content), m->sg_box);
  build_groups (m, "voice", FALSE);
  m->voice_g = ns_group (m->content, ui_title (s, "engine"));   /* the engines */
  m->stt = ns_group (m->content, ui_title (s, "stt"));
  GtkWidget *sg = ns_group (m->content, NULL);
  m->stt_timeout = field_row (m, sg, mn_label (m, "voice", "stt_timeout"), "voice.stt_timeout_s", "float");
  note_if (n, "stt", m->content);
  m->sg_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);   /* the commands, the advanced groups */
  gtk_box_append (GTK_BOX (m->content), m->sg_box);
  build_groups (m, "voice", TRUE);
  const char *const stt_args[] = { "stt-status", "--json", NULL };
  mn_run (m, stt_args, stt_status_done, NULL);   /* the slow checks, shown when they come */
}

/* the link rows minerva_ui.json's "links" gives page `id`: each opens a page or another app's (page_opener), its
 * title, subtitle, icon and colour its own or that page's */
static void
build_links (Mn *m, const char *id)
{
  JsonArray *links = arr_of (obj_of (mn_ui (m), "links"), id);
  GtkWidget *g = NULL;
  for (guint i = 0; links && i < json_array_get_length (links); i++) {
    JsonObject *l = json_array_get_object_element (links, i), *target = mn_ui_page (m, str_of (l, "open"));
    NsActivate open = page_opener (str_of (l, "open"));
    if (!open)
      continue;
#define LINK_FIELD(f) (*str_of (l, f) ? str_of (l, f) : str_of (target, f))
    if (!g)
      g = ns_group (m->sg_box, NULL);
    GtkWidget *r = ns_row (g, LINK_FIELD ("icon"), LINK_FIELD ("color"), LINK_FIELD ("title"), LINK_FIELD ("subtitle"));
#undef LINK_FIELD
    ns_row_on_activate (r, open, NULL);
  }
}

/* a page of data only: its groups, then its links (Memory; Smart network; a system page's part) */
static void
groups_build (Mn *m)
{
  if (!m->embedded) {
    page_title (m, m->gpage);
    note_if (mn_ui_page (m, m->gpage), "note", m->content);
  }
  m->sg_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_box_append (GTK_BOX (m->content), m->sg_box);
  build_groups (m, m->gpage, FALSE);
  build_groups (m, m->gpage, TRUE);
  build_links (m, m->gpage);
}

static void
budget_build (Mn *m)
{
  JsonObject *p = mn_ui_page (m, "budget"), *s = obj_of (p, "sections"), *n = obj_of (p, "notes");
  page_title (m, "budget");
  m->keys_g = ns_group (m->content, ui_title (s, "keys"));
  m->budget_g = ns_group (m->content, ui_title (s, "budget"));
  note_if (n, "budget", m->content);
}

static void
prompt_build (Mn *m)
{
  page_title (m, "prompt");
  ns_prompt_build (m->content, G_OBJECT (m->page), obj_of (m->st, "prompt_ui"));
}

/* called once, with the first status: the page's cards, then the pickers that need the model list */
static void
build_page (Mn *m)
{
  switch (m->kind) {
  case MN_BRAIN: brain_build (m); break;
  case MN_VOICE: voice_build (m); break;
  case MN_BUDGET: budget_build (m); break;
  case MN_GROUPS: groups_build (m); break;
  case MN_PROMPT: prompt_build (m); break;
  default: break;
  }
  build_rows (m);
}

/* a page of Minerva's: its title and its texts arrive with the status, so it opens blank and fills */
static Mn *
mn_new (MnKind kind, GtkWidget **content)
{
  AdwNavigationPage *page = ns_page_new ("", content);
  Mn *m = g_new0 (Mn, 1);
  m->kind = kind;
  m->page = page;
  m->content = *content;
  g_object_set_data_full (G_OBJECT (page), "mn", m, (GDestroyNotify) mn_free);
  m->msg = ns_note (*content, "");
  gtk_widget_set_visible (m->msg, FALSE);
  gtk_widget_set_margin_top (m->msg, 0);
  m->srows = g_ptr_array_new ();
  m->vp_actions = g_ptr_array_new ();
  return m;
}

static void
mn_page_open (MnKind kind)
{
  GtkWidget *c;
  Mn *m = mn_new (kind, &c);
  mn_refresh (m);
  ns_push (m->page);
}

static void
mn_groups_open (const char *id)
{
  GtkWidget *c;
  Mn *m = mn_new (MN_GROUPS, &c);
  m->gpage = g_strdup (id);
  mn_refresh (m);
  ns_push (m->page);
}

/* Minerva's part of a system page (Connections, Display, Lock screen, Notifications, Mobile network): the setting groups
 * and link rows of minerva_ui.json and settings_ui.json that name `id`, appended to `content` when the status comes.
 * The same rows as Minerva's own pages, reading and writing the same keys; nothing when Minerva is not there. */
void
ns_minerva_embed (AdwNavigationPage *page, GtkWidget *content, const char *id)
{
  if (!ns_minerva_available ())
    return;
  Mn *m = g_new0 (Mn, 1);
  m->kind = MN_GROUPS;
  m->gpage = g_strdup (id);
  m->embedded = TRUE;
  m->page = page;
  m->content = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_box_append (GTK_BOX (content), m->content);
  g_object_set_data_full (G_OBJECT (page), "mn-embed", m, (GDestroyNotify) mn_free);
  m->msg = ns_note (m->content, "");
  gtk_widget_set_visible (m->msg, FALSE);
  m->srows = g_ptr_array_new ();
  m->vp_actions = g_ptr_array_new ();
  mn_refresh (m);
}

/* Minerva (`--page minerva`): the index. Model in use and this month's spend, then the pages */
void
ns_page_minerva (GtkWidget *row, gpointer data)
{
  mn_page_open (MN_INDEX);
}

/* Minerva > Cervello (`--page brain`): the model, its fallback chain, the models by role */
void
ns_page_minerva_brain (GtkWidget *row, gpointer data)
{
  mn_page_open (MN_BRAIN);
}

/* Minerva > Voice (`--page voice`): the speech engines, the recognizers, the wake word and the reply */
void
ns_page_minerva_voice (GtkWidget *row, gpointer data)
{
  mn_page_open (MN_VOICE);
}

/* Minerva > Budget (`--page budget`): every quota, the events' day and their bypass */
void
ns_page_minerva_budget (GtkWidget *row, gpointer data)
{
  mn_page_open (MN_BUDGET);
}

/* Minerva > Memory (`--page memory`): what she learns, her recall, her notebook (Neo Prompt) */
void
ns_page_minerva_memory (GtkWidget *row, gpointer data)
{
  mn_groups_open ("memory");
}

/* Connections > Smart network (`--page smart-network`): Wi-Fi first, mobile data, the internet check, the repair
 * ladder (minerva-net) */
void
ns_page_minerva_smart_network (GtkWidget *row, gpointer data)
{
  mn_groups_open ("smart_network");
}

/* Minerva > Prompt (`--page prompt`): the system prompt and the state template (ns-prompt.c) */
void
ns_page_prompt (GtkWidget *row, gpointer data)
{
  mn_page_open (MN_PROMPT);
}

/* the pickers and the voice card need the model list and the values, so they wait for the first status. A page has
 * only its own cards (the others are NULL), so each block checks for its group: the index and the Prompt page build
 * none. */
static void
build_rows (Mn *m)
{
  m->picks_built = TRUE;
  if (m->brain_g)
    choice_row (m, m->brain_g, mn_label (m, "brain", "main_model"), "brain.main", NULL, FALSE);
  if (m->roles_g) {
    const char *same = mn_label (m, "brain", "same_as_main");
    choice_row (m, m->roles_g, mn_label (m, "brain", "chat"), "roles.chat", same, FALSE);
    choice_row (m, m->roles_g, mn_label (m, "brain", "eyes"), "roles.eyes", same, TRUE);
    choice_row (m, m->roles_g, mn_label (m, "brain", "mailbox"), "roles.mailbox", same, FALSE);
  }
  if (m->voice_g) {
    /* the phone's own (id ""), then every cloud voice; the stored value may be the id or one of its aliases */
    JsonArray *ve = arr_of (m->st, "voice_engines");
    const char *engine = setting (m, "voice.engine");
    g_autoptr (GPtrArray) labels = g_ptr_array_new ();
    guint sel = 0;
    for (guint i = 0; ve && i < json_array_get_length (ve); i++) {
      JsonObject *o = json_array_get_object_element (ve, i);
      g_ptr_array_add (labels, (char *) str_of (o, "label"));
      gboolean match = !g_strcmp0 (str_of (o, "id"), engine);
      JsonArray *al = arr_of (o, "aliases");
      for (guint k = 0; !match && *engine && al && k < json_array_get_length (al); k++)
        match = !g_strcmp0 (json_array_get_string_element (al, k), engine);
      if (match)
        sel = i;
    }
    g_ptr_array_add (labels, NULL);
    ns_row_pick (m->voice_g, mn_label (m, "voice", "engine"), (const char *const *) labels->pdata, sel,
                 engine_picked, m);
    m->voice_id = field_row (m, m->voice_g, mn_label (m, "voice", "cloud_voice"), "voice.voice", NULL);
    m->voice_cap = field_row (m, m->voice_g, mn_label (m, "voice", "daily_chars"), "voice.daily_chars", "int");
  }
  if (m->budget_g) {
    m->caps = g_ptr_array_new ();
    JsonArray *br = arr_of (m->st, "budget_rows");
    for (guint i = 0; br && i < json_array_get_length (br); i++) {
      JsonObject *o = json_array_get_object_element (br, i);
      const char *kind = str_of (o, "kind");   /* a number: "int" or "float", "float" when the data says none */
      GtkWidget *r = field_row (m, m->budget_g, str_of (o, "label"), str_of (o, "key"), *kind ? kind : "float");
      g_object_set_data_full (G_OBJECT (r), "mn-key", g_strdup (str_of (o, "key")), g_free);
      g_ptr_array_add (m->caps, r);
    }
    m->events = ns_row_info (m->budget_g, mn_label (m, "budget", "events_today"), "");
    m->bypass = ns_row_switch (m->budget_g, mn_label (m, "budget", "bypass"), mn_label (m, "budget", "bypass_help"),
                               NULL, NULL);
    g_signal_connect (ns_row_get_switch (m->bypass), "notify::active", G_CALLBACK (bypass_toggled), m);
  }
}

/* ---- the model list as a page of its own (Permissions > Classifier) ----
 * The same source as this page's pickers, `minerva-config models --json`, and the same labels; `picked` gets the id
 * of the row that was tapped. */

struct _ModelPick {
  char         *title, *current;
  NsModelPicked picked;
  gpointer      data;
};

typedef struct _ModelPick ModelPick;

static void
model_pick_free (ModelPick *p)
{
  g_free (p->title);
  g_free (p->current);
  g_free (p);
}

static void
model_row_tapped (GtkWidget *row, gpointer data)
{
  ModelPick *p = data;
  g_autofree char *id = g_strdup (g_object_get_data (G_OBJECT (row), "mp-id"));
  NsModelPicked picked = p->picked;
  gpointer into = p->data;   /* the page, and p with it, may go at once */
  gtk_widget_activate_action (row, "navigation.pop", NULL);
  if (picked)
    picked (id, into);
}

static void
model_pick_done (JsonArray *list, const char *err, gpointer data)
{
  ModelPick *p = data;
  GtkWidget *c;
  AdwNavigationPage *page = ns_page_new (p->title, &c);
  g_object_set_data_full (G_OBJECT (page), "mp", p, (GDestroyNotify) model_pick_free);
  GtkWidget *g = ns_group (c, NULL);
  guint n = 0;
  for (guint i = 0; list && i < json_array_get_length (list); i++) {
    JsonObject *o = json_array_get_object_element (list, i);
    const char *id = str_of (o, "id");
    ModelTags tags = { _ (PICK_TAGS.sees), _ (PICK_TAGS.free), _ (PICK_TAGS.not_listed) };
    g_autofree char *label = model_label (o, &tags);
    gboolean cur = !g_strcmp0 (id, p->current);
    GtkWidget *r = ns_row (g, NULL, NULL, label, cur ? _ ("In use now") : NULL);
    g_object_set_data_full (G_OBJECT (r), "mp-id", g_strdup (id), g_free);
    if (cur) {
      GtkWidget *mark = gtk_image_new_from_icon_name ("object-select-symbolic");
      gtk_widget_add_css_class (mark, "ns-accent");
      ns_row_suffix (r, mark);
    }
    ns_row_on_activate (r, model_row_tapped, p);
    n++;
  }
  if (err && *err)
    ns_error (GTK_WIDGET (page), _ ("Could not read the models"), err);
  else if (!n) {
    ns_note (c, _ ("No model is listed. Is the agent server running?"));
  }
  ns_push (page);
}

void
ns_model_pick (GtkWidget *from, const char *title, const char *current, NsModelPicked picked, gpointer data)
{
  static const char *const args[] = { "models", "--json", NULL };
  ModelPick *p = g_new0 (ModelPick, 1);
  p->title = g_strdup (title);
  p->current = g_strdup (current);
  p->picked = picked;
  p->data = data;
  ns_mc_run_list (G_OBJECT (from), "minerva-config", args, model_pick_done, p);
}
