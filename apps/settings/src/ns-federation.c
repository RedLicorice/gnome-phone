/* Minerva > Federazione: the devices of the federation (a star on the master the owner chose; no star: all peers),
 * what this phone offers and its limits, adding a phone and leaving.
 * Everything comes from `minerva-config federation status --json` (Minerva's config/minerva_config/federation.py): the
 * texts (federation_ui.json, in the phone's language), this node, its choices, the nodes with their tags and
 * inventories. This phone's changes (offers, limits, the master: the starred device) wait until Save, which is
 * `minerva-config federation save JSON`: the node's root service (org.minerva.Inventory1.SetMany) asks the owner once
 * for all of them. Errors are popups, successes toasts: never a label in the page.
 * Other devices are shown read-only: only a device itself changes its offers and limits. Adding a phone is
 * Bluetooth LE: `federation candidates` lists the phones nearby that ask to join, `federation admit FINGERPRINT`
 * starts the owner's approval here; a phone not in the federation asks with `federation join`. */
#include "ns-pages.h"
#include "ns-mc.h"
#include "ns-ui.h"

#include <glib/gi18n.h>

#include <json-glib/json-glib.h>

#define str_of ns_json_str
#define obj_of ns_json_obj
#define arr_of ns_json_arr

typedef struct {
  AdwNavigationPage *page;
  GtkWidget  *content;
  GtkWidget  *offers_g, *limits_g, *nodes_g, *ws_g;
  GtkWidget  *bar, *save, *discard;   /* the Save bar: shown while changes wait */
  GHashTable *pending;    /* "section.key" -> the new value, until Save (one approval for all of them) */
  gboolean    saving;
  GHashTable *switches;   /* offer or boolean limit "section.key" -> GtkSwitch */
  GHashTable *values;     /* numeric limit key -> its row */
  JsonObject *st;         /* the last status */
  gboolean    built;
  gboolean    open_add;   /* opened from a notification: the "add" page follows the first status */
} Fd;

/* a numeric limit's row: what its callback needs (freed with the row) */
typedef struct {
  Fd   *fd;
  char *key;
} ValueCtx;

static void
value_ctx_free (ValueCtx *v)
{
  g_free (v->key);
  g_free (v);
}

static void fd_refresh (Fd *fd);

static void
fd_free (Fd *fd)
{
  g_hash_table_unref (fd->switches);
  g_hash_table_unref (fd->values);
  g_hash_table_unref (fd->pending);
  if (fd->st)
    json_object_unref (fd->st);
  g_free (fd);
}

static JsonObject *
ui (Fd *fd, const char *part)
{
  return obj_of (obj_of (fd->st, "ui"), part);
}

static const char *
label (Fd *fd, const char *name)
{
  return str_of (ui (fd, "labels"), name);
}

/* "{n} devices" with n */
static char *
subst (const char *tpl, const char *name, const char *value)
{
  g_autofree char *mark = g_strdup_printf ("{%s}", name);
  g_auto (GStrv) parts = g_strsplit (tpl, mark, -1);
  return g_strjoinv (value, parts);
}

static gboolean
bool_member (JsonObject *o, const char *name, gboolean dflt)
{
  return o && json_object_has_member (o, name) ? json_object_get_boolean_member_with_default (o, name, dflt) : dflt;
}

static gboolean
number_member (JsonObject *o, const char *name, double *out)
{
  JsonNode *n = o && json_object_has_member (o, name) ? json_object_get_member (o, name) : NULL;
  if (!n || JSON_NODE_TYPE (n) != JSON_NODE_VALUE)
    return FALSE;
  GType t = json_node_get_value_type (n);
  if (t != G_TYPE_INT64 && t != G_TYPE_DOUBLE)
    return FALSE;
  *out = json_node_get_double (n);
  return TRUE;
}

static gboolean
is_bool (JsonObject *o, const char *name)
{
  JsonNode *n = o && json_object_has_member (o, name) ? json_object_get_member (o, name) : NULL;
  return n && JSON_NODE_TYPE (n) == JSON_NODE_VALUE && json_node_get_value_type (n) == G_TYPE_BOOLEAN;
}

/* ---- this phone's choices: they wait in fd->pending until Save, which asks the owner once for all of them ---- */

static void fill (Fd *fd);
static void card_feedback (const char *event);

/* what the node holds now for "section.key", as the text a change would send ("true", "30", the chosen master) */
static char *
held_value (Fd *fd, const char *sk)
{
  if (!g_strcmp0 (sk, "self.master"))
    return g_strdup (str_of (obj_of (fd->st, "self"), "pick"));
  g_auto (GStrv) p = g_strsplit (sk, ".", 2);
  JsonObject *o = obj_of (fd->st, p[0]);
  double n;
  if (is_bool (o, p[1]))
    return g_strdup (bool_member (o, p[1], FALSE) ? "true" : "false");
  if (number_member (o, p[1], &n))
    return g_strdup_printf ("%g", n);
  return g_strdup (str_of (o, p[1]));
}

/* the value the page shows: the waiting change, else what the node holds */
static char *
shown_value (Fd *fd, const char *sk)
{
  const char *v = g_hash_table_lookup (fd->pending, sk);
  return v ? g_strdup (v) : held_value (fd, sk);
}

static void
bar_update (Fd *fd)
{
  guint n = g_hash_table_size (fd->pending);
  g_autofree char *num = g_strdup_printf ("%u", n);
  g_autofree char *text = subst (label (fd, "save_n"), "n", num);
  gtk_button_set_label (GTK_BUTTON (fd->save), fd->saving ? label (fd, "waiting_approval") : text);
  gtk_widget_set_sensitive (fd->save, !fd->saving);
  gtk_widget_set_sensitive (fd->discard, !fd->saving);
  gtk_action_bar_set_revealed (GTK_ACTION_BAR (fd->bar), n > 0 || fd->saving);
}

/* one change waits; back to what the node holds, it no longer does */
static void
pending_set (Fd *fd, const char *sk, const char *value)
{
  g_autofree char *held = held_value (fd, sk);
  if (!g_strcmp0 (held, value))
    g_hash_table_remove (fd->pending, sk);
  else
    g_hash_table_insert (fd->pending, g_strdup (sk), g_strdup (value));
  bar_update (fd);
}

static void
save_done (JsonObject *root, const char *err, gpointer data)
{
  Fd *fd = data;
  fd->saving = FALSE;
  if (root && json_object_get_boolean_member_with_default (root, "ok", FALSE)) {
    g_hash_table_remove_all (fd->pending);
    ns_toast (label (fd, "saved"));
    card_feedback (label (fd, "saved_event"));
  } else if (root && json_object_get_boolean_member_with_default (root, "refused", FALSE)) {
    ns_toast (label (fd, "not_saved"));   /* the owner said no himself: the changes stay, ready for another Save */
  } else {
    ns_error (fd->content, label (fd, "save_failed"), err ? err : str_of (root, "error"));
  }
  bar_update (fd);
  fd_refresh (fd);
}

static void
save_clicked (GtkButton *b, gpointer data)
{
  (void) b;
  Fd *fd = data;
  g_autoptr (JsonBuilder) jb = json_builder_new ();
  json_builder_begin_array (jb);
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init (&it, fd->pending);
  while (g_hash_table_iter_next (&it, &k, &v)) {
    g_auto (GStrv) p = g_strsplit (k, ".", 2);
    json_builder_begin_object (jb);
    json_builder_set_member_name (jb, "section");
    json_builder_add_string_value (jb, p[0]);
    json_builder_set_member_name (jb, "key");
    json_builder_add_string_value (jb, p[1]);
    json_builder_set_member_name (jb, "value");
    json_builder_add_string_value (jb, v);
    json_builder_end_object (jb);
  }
  json_builder_end_array (jb);
  g_autoptr (JsonNode) root = json_builder_get_root (jb);
  g_autofree char *changes = json_to_string (root, FALSE);
  const char *const args[] = { "federation", "save", changes, "--json", NULL };
  fd->saving = TRUE;
  bar_update (fd);
  ns_mc_run (G_OBJECT (fd->page), args, NULL, save_done, fd);
}

static void
discard_clicked (GtkButton *b, gpointer data)
{
  (void) b;
  Fd *fd = data;
  g_hash_table_remove_all (fd->pending);
  bar_update (fd);
  fill (fd);
}

static void
switch_moved (GObject *sw, GParamSpec *ps, gpointer data)
{
  (void) ps;
  Fd *fd = data;
  if (ns_switch_syncing (GTK_WIDGET (sw)))
    return;
  pending_set (fd, g_object_get_data (sw, "ns-fd-key"), gtk_switch_get_active (GTK_SWITCH (sw)) ? "true" : "false");
}

static void
value_entered (const char *text, gpointer data)
{
  ValueCtx *vc = data;
  Fd *fd = vc->fd;
  char *end = NULL;
  if (!text || !*text)
    return;
  double n = g_ascii_strtod (text, &end);
  /* a unit typed after the number ("30 %") is fine; anything else is not a number */
  const char *unit = str_of (obj_of (ui (fd, "limits"), vc->key), "unit");
  while (end && *end == ' ')
    end++;
  if (end == text || (end && *end && g_strcmp0 (end, unit))) {
    ns_error (fd->content, label (fd, "not_a_number"), text);
    fill (fd);
    return;
  }
  g_autofree char *num = g_strdup_printf ("%g", n);
  g_autofree char *sk = g_strdup_printf ("limits.%s", vc->key);
  pending_set (fd, sk, num);
}

/* the star of a device: it becomes the master; the starred one again: no master, all peers */
static void
star_clicked (GtkButton *b, gpointer data)
{
  Fd *fd = data;
  const char *name = g_object_get_data (G_OBJECT (b), "ns-fd-node");
  g_autofree char *now = shown_value (fd, "self.master");
  pending_set (fd, "self.master", g_strcmp0 (now, name) ? name : "");
  fill (fd);
}

static GtkWidget *
switch_row (Fd *fd, GtkWidget *g, const char *section, const char *key, JsonObject *texts)
{
  GtkWidget *r = ns_row_toggle (g, NULL, NULL, str_of (texts, "title"), str_of (texts, "subtitle"));
  GtkWidget *sw = ns_row_get_switch (r);
  g_object_set_data_full (G_OBJECT (sw), "ns-fd-key", g_strdup_printf ("%s.%s", section, key), g_free);
  g_signal_connect (sw, "notify::active", G_CALLBACK (switch_moved), fd);
  g_hash_table_insert (fd->switches, g_strdup_printf ("%s.%s", section, key), sw);
  return r;
}

/* ---- another device, read-only ---- */

static void
info_if (GtkWidget *g, const char *title, const char *value)
{
  if (value && *value)
    ns_row_info (g, title, value);
}

/* the names of a list of devices ({name, location}), one per line */
static char *
device_names (JsonArray *a, const char *none)
{
  if (!a || !json_array_get_length (a))
    return g_strdup (none);
  g_autoptr (GString) s = g_string_new (NULL);
  for (guint i = 0; i < json_array_get_length (a); i++) {
    JsonObject *d = json_array_get_object_element (a, i);
    if (s->len)
      g_string_append_c (s, '\n');
    g_string_append (s, str_of (d, "name"));
    if (*str_of (d, "location"))
      g_string_append_printf (s, " (%s)", str_of (d, "location"));
  }
  return g_strdup (s->str);
}

static char *
mb_text (double mb)
{
  return mb >= 1024 ? g_strdup_printf ("%.1f GB", mb / 1024) : g_strdup_printf ("%.0f MB", mb);
}

/* the yes/no of every key of an object of booleans and numbers, under the texts' titles */
static void
choices_card (Fd *fd, GtkWidget *content, const char *title, JsonObject *values, JsonObject *texts)
{
  JsonObject *d = ui (fd, "detail");
  GtkWidget *g = ns_group (content, title);
  g_autoptr (GList) keys = values ? json_object_get_members (values) : NULL;
  for (GList *k = keys; k; k = k->next) {
    const char *key = k->data, *t = str_of (obj_of (texts, key), "title");
    double v;
    g_autofree char *text = NULL;
    if (is_bool (values, key))
      text = g_strdup (str_of (d, bool_member (values, key, FALSE) ? "yes" : "no"));
    else if (number_member (values, key, &v))
      text = g_strdup_printf ("%g%s", v, str_of (obj_of (texts, key), "unit"));
    else
      text = g_strdup (str_of (values, key));
    ns_row_info (g, *t ? t : key, text);
  }
}

static void
detail_open (GtkWidget *row, gpointer data)
{
  (void) data;
  Fd *fd = g_object_get_data (G_OBJECT (row), "ns-fd");
  JsonObject *node = g_object_get_data (G_OBJECT (row), "ns-fd-node");
  JsonObject *inv = obj_of (node, "inventory"), *d = ui (fd, "detail"), *sens = ui (fd, "sensors");
  GtkWidget *content;
  AdwNavigationPage *page = ns_page_new (str_of (node, "name"), &content);
  if (!inv) {
    ns_note (content, label (fd, "unavailable"));
    ns_push (page);
    return;
  }
  GtkWidget *g = ns_group (content, str_of (d, "hardware"));
  info_if (g, str_of (d, "model"), str_of (inv, "model"));
  JsonObject *cpu = obj_of (inv, "cpu");
  JsonArray *cl = arr_of (cpu, "clusters");
  g_autoptr (GString) cs = g_string_new (NULL);
  g_autofree char *cores_n = g_strdup_printf ("%d", (int) json_object_get_int_member_with_default (cpu, "cores", 0));
  g_autofree char *cores = subst (str_of (d, "cores"), "n", cores_n);
  g_string_append (cs, cores);
  for (guint i = 0; cl && i < json_array_get_length (cl); i++) {
    JsonObject *c = json_array_get_object_element (cl, i);
    g_string_append_printf (cs, "%s%d × %d MHz", i ? " + " : " • ", (int) json_object_get_int_member_with_default (c, "cores", 0),
                            (int) json_object_get_int_member_with_default (c, "max_mhz", 0));
  }
  ns_row_info (g, str_of (d, "cpu"), cs->str);
  g_autofree char *ram = mb_text (json_object_get_int_member_with_default (inv, "ram_mb", 0));
  ns_row_info (g, str_of (d, "ram"), ram);
  JsonArray *sto = arr_of (inv, "storage");
  for (guint i = 0; sto && i < json_array_get_length (sto); i++) {
    JsonObject *s = json_array_get_object_element (sto, i);
    g_autofree char *fr = mb_text (json_object_get_int_member_with_default (s, "free_mb", 0));
    g_autofree char *to = mb_text (json_object_get_int_member_with_default (s, "total_mb", 0));
    g_autofree char *a = subst (str_of (d, "free"), "free", fr);
    g_autofree char *b = subst (a, "total", to);
    g_autofree char *t = g_strdup_printf ("%s %s", str_of (d, "storage"), str_of (s, "path"));
    ns_row_info (g, t, b);
  }

  g = ns_group (content, str_of (d, "sensors"));
  JsonArray *sa = arr_of (inv, "sensors");
  g_autoptr (GString) ss = g_string_new (NULL);
  for (guint i = 0; sa && i < json_array_get_length (sa); i++) {
    const char *id = json_array_get_string_element (sa, i), *t = str_of (sens, id);
    g_string_append_printf (ss, "%s%s", ss->len ? ", " : "", *t ? t : id);
  }
  ns_row_info (g, str_of (d, "sensors"), ss->len ? ss->str : str_of (d, "nothing"));
  g_autofree char *cams = device_names (arr_of (inv, "cameras"), str_of (d, "nothing"));
  ns_row_info (g, str_of (d, "cameras"), cams);
  g_autofree char *mics = device_names (arr_of (inv, "microphones"), str_of (d, "nothing"));
  ns_row_info (g, str_of (d, "microphones"), mics);
  JsonObject *loc = obj_of (inv, "location");
  g_autofree char *lt = g_strdup_printf ("%s: %s • %s: %s", str_of (d, "gps"), str_of (d, bool_member (loc, "gps", FALSE) ? "yes" : "no"),
                                         str_of (d, "geoclue"), str_of (d, bool_member (loc, "geoclue", FALSE) ? "yes" : "no"));
  ns_row_info (g, str_of (d, "location"), lt);
  g_autofree char *fp = device_names (arr_of (inv, "fingerprint"), str_of (d, "nothing"));
  ns_row_info (g, str_of (d, "fingerprint"), fp);
  JsonArray *mo = arr_of (inv, "modems");
  g_autoptr (GString) ms = g_string_new (NULL);
  for (guint i = 0; mo && i < json_array_get_length (mo); i++) {
    JsonObject *m = json_array_get_object_element (mo, i);
    g_string_append_printf (ms, "%s%s %s • %s • %s", ms->len ? "\n" : "", str_of (m, "manufacturer"), str_of (m, "model"),
                            str_of (m, "state"), bool_member (m, "sim", FALSE) ? str_of (d, "sim") : str_of (d, "no_sim"));
  }
  ns_row_info (g, str_of (d, "modems"), ms->len ? ms->str : str_of (d, "nothing"));

  choices_card (fd, content, str_of (d, "offers"), obj_of (inv, "offers"), ui (fd, "offers"));
  choices_card (fd, content, str_of (d, "limits"), obj_of (inv, "limits"), ui (fd, "limits"));
  gint64 up = json_object_get_int_member_with_default (inv, "updated", 0);
  if (up) {
    g_autoptr (GDateTime) dt = g_date_time_new_from_unix_local (up);
    g_autofree char *t = g_date_time_format (dt, "%d/%m %H:%M");
    g_autofree char *line = g_strdup_printf ("%s %s", str_of (d, "updated"), t);
    ns_note (content, line);
  }
  /* the page keeps the node it shows */
  g_object_set_data_full (G_OBJECT (page), "ns-fd-node", json_object_ref (node), (GDestroyNotify) json_object_unref);
  ns_push (page);
}

/* the capability chips of a node: what it offers to think and listen, and the hardware its inventory found */
static GtkWidget *
chips (Fd *fd, JsonObject *node)
{
  JsonObject *c = ui (fd, "chips"), *tags = obj_of (node, "tags"), *inv = obj_of (node, "inventory");
  GtkWidget *box = gtk_flow_box_new ();
  gtk_flow_box_set_selection_mode (GTK_FLOW_BOX (box), GTK_SELECTION_NONE);
  gtk_flow_box_set_max_children_per_line (GTK_FLOW_BOX (box), 8);
  gtk_widget_set_can_target (box, FALSE);
  struct { const char *id; gboolean on; } list[] = {
    { "think", bool_member (tags, "think", FALSE) },
    { "listen", bool_member (tags, "listen", FALSE) },
    { "cameras", arr_of (inv, "cameras") && json_array_get_length (arr_of (inv, "cameras")) },
    { "microphones", arr_of (inv, "microphones") && json_array_get_length (arr_of (inv, "microphones")) },
    { "gps", bool_member (obj_of (inv, "location"), "gps", FALSE) },
    { "fingerprint", arr_of (inv, "fingerprint") && json_array_get_length (arr_of (inv, "fingerprint")) },
    { "modem", arr_of (inv, "modems") && json_array_get_length (arr_of (inv, "modems")) },
  };
  for (guint i = 0; i < G_N_ELEMENTS (list); i++) {
    if (!list[i].on || !*str_of (c, list[i].id))
      continue;
    GtkWidget *l = gtk_label_new (str_of (c, list[i].id));
    gtk_widget_add_css_class (l, "ns-chip");
    gtk_flow_box_append (GTK_FLOW_BOX (box), l);
  }
  return box;
}

static char *
node_subtitle (Fd *fd, JsonObject *node)
{
  JsonObject *tags = obj_of (node, "tags");
  g_autoptr (GString) s = g_string_new (*str_of (tags, "name") ? str_of (tags, "name") : "");
  g_string_append_printf (s, "%s%s", s->len ? " • " : "", label (fd, bool_member (node, "alive", FALSE) ? "alive" : "offline"));
  double v;
  if (number_member (tags, "bat", &v))
    g_string_append_printf (s, " • %.0f %%%s%s", v, bool_member (tags, "chg", FALSE) ? " " : "",
                            bool_member (tags, "chg", FALSE) ? label (fd, "charging") : "");
  if (number_member (tags, "load1", &v))
    g_string_append_printf (s, " • %s %.2g", label (fd, "load"), v);
  if (*str_of (tags, "link"))
    g_string_append_printf (s, " • %s %s", label (fd, "link"), str_of (tags, "link"));
  return g_strdup (s->str);
}

/* ---- adding a phone nearby (Bluetooth LE pairing: docs/federation-ble.md of Minerva) ---- */

/* the "add" page: the phones nearby that ask to join, read again every scan_interval_s while the page lives */
typedef struct {
  Fd                *fd;
  AdwNavigationPage *page;
  GtkWidget         *group;
  gboolean           told;         /* the list could not be read: told once, until it can again */
  guint              timer;
  /* the admission card: from the owner's Admit to its end (minerva-config's candidates answer, "admission") */
  GtkWidget         *card, *card_icon, *card_spin, *card_title, *card_body, *card_bar;
  gint64             opened;       /* unix seconds: an admission that ended before the page opened is not shown */
  gint64             celebrated;   /* the "at" of the success already celebrated */
  char              *admitting;    /* the fingerprint the owner just admitted, before the daemon reports it */
} Add;

static void add_refresh (Add *a);

static void
add_free (Add *a)
{
  if (a->timer)
    g_source_remove (a->timer);
  g_free (a->admitting);
  g_free (a);
}

typedef enum { CARD_BUSY, CARD_DONE, CARD_FAILED } CardKind;

/* the card in one of its looks: busy (a spinner, a bar when @fraction >= 0), done (a big check that pops) or failed */
static void
card_show (Add *a, CardKind kind, const char *title, const char *body, double fraction)
{
  static const char *const looks[] = { "ns-fd-busy", "ns-fd-done", "ns-fd-failed" };
  for (guint i = 0; i < G_N_ELEMENTS (looks); i++)
    gtk_widget_remove_css_class (a->card, looks[i]);
  gtk_widget_add_css_class (a->card, looks[kind]);
  gtk_widget_set_visible (a->card_spin, kind == CARD_BUSY);
  gtk_spinner_set_spinning (GTK_SPINNER (a->card_spin), kind == CARD_BUSY);
  gtk_widget_set_visible (a->card_icon, kind != CARD_BUSY);
  gtk_image_set_from_icon_name (GTK_IMAGE (a->card_icon), kind == CARD_DONE ? "emblem-ok-symbolic" : "dialog-error-symbolic");
  gtk_label_set_text (GTK_LABEL (a->card_title), title ? title : "");
  gtk_label_set_text (GTK_LABEL (a->card_body), body ? body : "");
  gtk_widget_set_visible (a->card_body, body && *body);
  gtk_widget_set_visible (a->card_bar, kind == CARD_BUSY && fraction >= 0);
  if (fraction >= 0)
    gtk_progress_bar_set_fraction (GTK_PROGRESS_BAR (a->card_bar), CLAMP (fraction, 0, 1));
  gtk_widget_set_visible (a->card, TRUE);
}

/* the phone's own feedback for an event of feedbackd's theme (sound and vibration as the owner's profile allows) */
static void
card_feedback (const char *event)
{
  if (!event || !*event)
    return;
  g_autoptr (GDBusConnection) bus = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, NULL);
  if (!bus)
    return;
  g_dbus_connection_call (bus, "org.sigxcpu.Feedback", "/org/sigxcpu/Feedback", "org.sigxcpu.Feedback",
                          "TriggerFeedback",
                          g_variant_new ("(ss@a{sv}i)", "de.yesman.NeoSettings", event,
                                         g_variant_new_array (G_VARIANT_TYPE ("{sv}"), NULL, 0), -1),
                          NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
}

/* the joining phone's step in words: [add] steps' text of the step, its {name}, {done} and {of} filled in */
static char *
step_text (JsonObject *t, JsonObject *adm)
{
  const char *tpl = str_of (obj_of (t, "steps"), str_of (adm, "step"));
  if (!*tpl)
    return g_strdup ("");
  g_autofree char *done = g_strdup_printf ("%" G_GINT64_FORMAT, json_object_get_int_member_with_default (adm, "done", 0));
  g_autofree char *of = g_strdup_printf ("%" G_GINT64_FORMAT, json_object_get_int_member_with_default (adm, "of", 0));
  g_autofree char *a = subst (tpl, "name", str_of (adm, "name"));
  g_autofree char *b = subst (a, "done", done);
  return subst (b, "of", of);
}

/* the admission as the daemon reports it (NULL: none yet) */
static void
card_render (Add *a, JsonObject *adm)
{
  JsonObject *t = ui (a->fd, "add");
  const char *state = adm ? str_of (adm, "state") : "";
  gint64 at = adm ? json_object_get_int_member_with_default (adm, "at", 0) : 0;
  gboolean ended = g_str_equal (state, "admitted") || g_str_equal (state, "failed");
  if (!adm || (ended && at < a->opened && !a->admitting)) {
    if (!a->admitting)   /* an Admit the daemon has not reported yet keeps its card */
      gtk_widget_set_visible (a->card, FALSE);
    return;
  }
  const char *fp = str_of (adm, "fingerprint");
  if (g_str_equal (state, "approving")) {
    g_autofree char *body = subst (str_of (t, "approving_body"), "fingerprint", fp);
    card_show (a, CARD_BUSY, str_of (t, "approving_title"), body, -1);
  } else if (g_str_equal (state, "enrolling")) {
    gint64 of = json_object_get_int_member_with_default (adm, "of", 0);
    double fraction = of > 0 ? (double) json_object_get_int_member_with_default (adm, "done", 0) / (double) of : -1;
    g_autofree char *body = step_text (t, adm);
    card_show (a, CARD_BUSY, str_of (t, "enrolling_title"), body, fraction);
  } else if (g_str_equal (state, "admitted")) {
    const char *node = str_of (adm, "node");
    g_autofree char *title = subst (str_of (t, "admitted_title"), "node", *node ? node : fp);
    card_show (a, CARD_DONE, title, str_of (t, "admitted_body"), -1);
    if (a->celebrated != at) {
      a->celebrated = at;
      card_feedback (str_of (t, "feedback_event"));
    }
    g_clear_pointer (&a->admitting, g_free);
  } else if (g_str_equal (state, "failed")) {
    gtk_widget_set_visible (a->card, FALSE);
    if (a->celebrated != at) {   /* told once, as a popup */
      a->celebrated = at;
      g_autofree char *body = g_strdup_printf ("%s\n%s", str_of (adm, "error"), str_of (t, "failed_retry"));
      ns_error (a->group, str_of (t, "failed_title"), body);
    }
    g_clear_pointer (&a->admitting, g_free);
  }
}

/* the card, above the list of phones nearby; hidden until the owner admits one */
static void
card_build (Add *a, GtkWidget *content)
{
  a->card = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
  gtk_widget_add_css_class (a->card, "ns-card");
  gtk_widget_add_css_class (a->card, "ns-fd-card");
  a->card_spin = gtk_spinner_new ();
  gtk_widget_set_size_request (a->card_spin, 64, 64);
  a->card_icon = gtk_image_new ();
  gtk_image_set_pixel_size (GTK_IMAGE (a->card_icon), 96);
  gtk_widget_add_css_class (a->card_icon, "ns-fd-icon");
  a->card_title = gtk_label_new (NULL);
  gtk_widget_add_css_class (a->card_title, "ns-fd-title");
  gtk_label_set_wrap (GTK_LABEL (a->card_title), TRUE);
  gtk_label_set_justify (GTK_LABEL (a->card_title), GTK_JUSTIFY_CENTER);
  a->card_body = gtk_label_new (NULL);
  gtk_label_set_wrap (GTK_LABEL (a->card_body), TRUE);
  gtk_label_set_justify (GTK_LABEL (a->card_body), GTK_JUSTIFY_CENTER);
  a->card_bar = gtk_progress_bar_new ();
  gtk_box_append (GTK_BOX (a->card), a->card_spin);
  gtk_box_append (GTK_BOX (a->card), a->card_icon);
  gtk_box_append (GTK_BOX (a->card), a->card_title);
  gtk_box_append (GTK_BOX (a->card), a->card_body);
  gtk_box_append (GTK_BOX (a->card), a->card_bar);
  gtk_widget_set_visible (a->card, FALSE);
  gtk_box_append (GTK_BOX (content), a->card);
}

static void
admit_done (JsonObject *root, const char *err, gpointer data)
{
  Add *a = data;
  JsonObject *t = ui (a->fd, "add");
  if (root && json_object_get_boolean_member_with_default (root, "ok", FALSE)) {
    add_refresh (a);   /* the card follows the admission from now on */
    return;
  }
  g_clear_pointer (&a->admitting, g_free);
  gtk_widget_set_visible (a->card, FALSE);
  if (!json_object_get_boolean_member_with_default (root, "refused", FALSE)) {
    g_autofree char *body = g_strdup_printf ("%s\n%s", err ? err : str_of (root, "error"), str_of (t, "failed_retry"));
    ns_error (a->group, str_of (t, "failed_title"), body);
  }
  add_refresh (a);
}

static void
admit_clicked (GtkButton *b, gpointer data)
{
  Add *a = data;
  JsonObject *t = ui (a->fd, "add");
  const char *fp = g_object_get_data (G_OBJECT (b), "ns-fd-fp");
  const char *const args[] = { "federation", "admit", fp, "--json", NULL };
  gtk_widget_set_sensitive (GTK_WIDGET (b), FALSE);
  /* at once, before any answer: the owner sees the tap took */
  g_free (a->admitting);
  a->admitting = g_strdup (fp);
  g_autofree char *body = subst (str_of (t, "approving_body"), "fingerprint", fp);
  card_show (a, CARD_BUSY, str_of (t, "approving_title"), body, -1);
  ns_mc_run (G_OBJECT (a->page), args, NULL, admit_done, a);
}

static gboolean
add_tick (gpointer data)
{
  add_refresh (data);
  return G_SOURCE_CONTINUE;
}

static void
candidates_done (JsonObject *root, const char *err, gpointer data)
{
  Add *a = data;
  JsonObject *t = ui (a->fd, "add");
  if (!root || !json_object_get_boolean_member_with_default (root, "ok", FALSE)) {
    if (!a->told)
      ns_error (a->group, str_of (t, "list_failed"), err ? err : str_of (root, "error"));
    a->told = TRUE;
    return;
  }
  a->told = FALSE;
  if (!a->timer) {   /* the refresh period is data of minerva-config ([federation] scan_interval_s) */
    gint64 every = json_object_get_int_member_with_default (root, "scan_interval_s", 0);
    if (every > 0)
      a->timer = g_timeout_add_seconds ((guint) every, add_tick, a);
  }
  JsonObject *adm = obj_of (root, "admission");
  card_render (a, adm && json_object_get_size (adm) ? adm : NULL);
  const char *st = adm ? str_of (adm, "state") : "";
  /* the phone being admitted keeps no Admit button: a second tap would only be refused */
  const char *busy = g_str_equal (st, "approving") || g_str_equal (st, "enrolling") ? str_of (adm, "fingerprint")
                     : a->admitting;
  ns_group_clear (a->group);
  JsonArray *cs = arr_of (root, "candidates");
  guint n = cs ? json_array_get_length (cs) : 0;
  if (!n) {
    GtkWidget *r = ns_row (a->group, NULL, NULL, str_of (t, "none"), NULL);
    gtk_widget_set_focusable (r, FALSE);
    return;
  }
  for (guint i = 0; i < n; i++) {
    JsonObject *c = json_array_get_object_element (cs, i);
    double m = 0;
    number_member (c, "metres", &m);
    g_autofree char *num = g_strdup_printf ("%.1f", m);
    g_autofree char *title = subst (str_of (t, "key"), "fingerprint", str_of (c, "fingerprint"));
    g_autofree char *dist = subst (str_of (t, "metres"), "metres", num);
    gboolean done = bool_member (c, "admitted", FALSE);
    g_autofree char *sub = done ? g_strdup_printf ("%s • %s", dist, str_of (t, "admitted")) : g_strdup (dist);
    GtkWidget *r = ns_row (a->group, "phone-symbolic", done ? "green" : "blue", title, sub);
    gtk_widget_set_focusable (r, FALSE);
    if (!done && !(busy && g_str_equal (busy, str_of (c, "fingerprint")))) {
      GtkWidget *b = gtk_button_new_with_label (str_of (t, "admit"));
      gtk_widget_set_valign (b, GTK_ALIGN_CENTER);
      gtk_widget_add_css_class (b, "suggested-action");
      g_object_set_data_full (G_OBJECT (b), "ns-fd-fp", g_strdup (str_of (c, "fingerprint")), g_free);
      g_signal_connect (b, "clicked", G_CALLBACK (admit_clicked), a);
      ns_row_suffix (r, b);
    }
  }
}

static void
add_refresh (Add *a)
{
  static const char *const args[] = { "federation", "candidates", "--json", NULL };
  ns_mc_run (G_OBJECT (a->page), args, NULL, candidates_done, a);
}

static void
join_done (JsonObject *root, const char *err, gpointer data)
{
  Add *a = data;
  if (root && json_object_get_boolean_member_with_default (root, "ok", FALSE))
    ns_toast (str_of (ui (a->fd, "add"), "join_started"));
  else if (!(root && json_object_get_boolean_member_with_default (root, "refused", FALSE)))
    ns_error (a->page ? GTK_WIDGET (a->page) : NULL, str_of (ui (a->fd, "add"), "join_failed"), err ? err : str_of (root, "error"));
}

static void
join_asked (GtkWidget *row, gpointer data)
{
  (void) row;
  Add *a = data;
  static const char *const args[] = { "federation", "join", "--json", NULL };
  ns_mc_run (G_OBJECT (a->page), args, NULL, join_done, a);
}

/* a member lists the phones nearby and admits one (the owner approves on this device, and on the new one); a phone
 * not in the federation yet asks to join instead */
static void
add_open (GtkWidget *row, gpointer data)
{
  (void) row;
  Fd *fd = data;
  JsonObject *t = ui (fd, "add");
  Add *a = g_new0 (Add, 1);
  a->fd = fd;
  GtkWidget *content;
  a->page = ns_page_new (str_of (t, "title"), &content);
  g_object_set_data_full (G_OBJECT (a->page), "ns-fd-add", a, (GDestroyNotify) add_free);
  if (json_object_get_boolean_member_with_default (fd->st, "in_federation", FALSE)) {
    a->opened = g_get_real_time () / G_USEC_PER_SEC;
    card_build (a, content);
    a->group = ns_group (content, str_of (t, "heading"));
    GtkWidget *r = ns_row (a->group, NULL, NULL, str_of (t, "scanning"), NULL);
    gtk_widget_set_focusable (r, FALSE);
    ns_push (a->page);
    add_refresh (a);
    return;
  }
  GtkWidget *g = ns_group (content, NULL);
  GtkWidget *jr = ns_row (g, "bluetooth-symbolic", "blue", str_of (t, "join_title"), str_of (t, "join_subtitle"));
  ns_row_on_activate (jr, join_asked, a);
  ns_push (a->page);
}

/* ---- the page ---- */

static void
leave_done (JsonObject *root, const char *err, gpointer data)
{
  Fd *fd = data;
  JsonObject *l = ui (fd, "leave");
  if (root && json_object_get_boolean_member_with_default (root, "ok", FALSE))
    ns_toast (str_of (l, "started"));
  else if (root && json_object_get_boolean_member_with_default (root, "not_in_federation", FALSE))
    ns_toast (str_of (l, "not_in_federation"));
  else
    ns_error (fd->content, str_of (l, "failed"), err ? err : str_of (root, "error"));
}

static void
leave_answered (gboolean yes, gpointer data)
{
  Fd *fd = data;
  if (!yes)
    return;
  const char *const args[] = { "federation", "leave", "--json", NULL };
  ns_mc_run (G_OBJECT (fd->page), args, NULL, leave_done, fd);
}

static void
leave_ask (GtkWidget *row, gpointer data)
{
  Fd *fd = data;
  JsonObject *l = ui (fd, "leave");
  ns_confirm (row, str_of (l, "heading"), str_of (l, "body"), str_of (l, "confirm"), TRUE, leave_answered, fd);
}

/* The CA's backup (the phone that made the federation holds its keys): `minerva-setup backup`, the passphrase on its
 * standard input; the phone asks the finger or the PIN, then the sealed file lands in Downloads. */
typedef struct {
  GtkWidget *content, *pass, *again, *save, *note;
} CaBackup;

static void
ca_backup_saved (JsonObject *root, const char *err, gpointer data)
{
  CaBackup *b = data;
  gtk_widget_set_sensitive (b->save, TRUE);
  if (err) {
    gtk_label_set_text (GTK_LABEL (b->note), "");
    ns_error (b->content, _ ("The backup was not saved"), err);
    return;
  }
  g_autofree char *where = g_strdup_printf (_ ("Saved in %s. Keep it somewhere safe, away from the phone."),
                                            ns_json_str (root, "path"));
  gtk_label_set_text (GTK_LABEL (b->note), where);
  ns_toast (_ ("Backup saved"));
}

static void
ca_backup_save (GtkWidget *row, gpointer data)
{
  CaBackup *b = data;
  const char *pass = ns_row_value_get (b->pass), *again = ns_row_value_get (b->again);
  if (g_strcmp0 (pass, again) != 0) {
    ns_error (b->content, _ ("The two passphrases differ"), NULL);
    return;
  }
  g_autofree char *line = g_strdup_printf ("%s\n", pass ? pass : "");
  const char *args[] = { "backup", NULL };
  gtk_widget_set_sensitive (b->save, FALSE);
  gtk_label_set_text (GTK_LABEL (b->note), _ ("Approve on the phone…"));
  ns_mc_run_bin (G_OBJECT (b->content), "minerva-setup", args, line, ca_backup_saved, b);
}

static void
ca_backup_open (GtkWidget *row, gpointer data)
{
  GtkWidget *content;
  AdwNavigationPage *page = ns_page_new (_ ("Back up the keys"), &content);
  CaBackup *b = g_new0 (CaBackup, 1);
  g_object_set_data_full (G_OBJECT (page), "ns-fd-backup", b, g_free);
  b->content = content;
  ns_note (content, _ ("The phone that made your federation holds its keys. A copy, sealed with a passphrase you choose "
                       "(at least 12 characters), lets you recover the federation if that phone is lost."));
  GtkWidget *g = ns_group (content, NULL);
  b->pass = ns_row_value (g, _ ("Passphrase"), NULL, TRUE, NULL, NULL);
  b->again = ns_row_value (g, _ ("Again"), NULL, TRUE, NULL, NULL);
  b->save = ns_row_button (ns_group (content, NULL), _ ("Save the backup"), FALSE, ca_backup_save, b);
  b->note = ns_note (content, "");
  ns_push (page);
}

/* ---- shared workspaces: this phone's folders and the other devices' (WebDAV), opened in Files ---- */

static void
ws_open (GtkWidget *row, gpointer data)
{
  (void) data;
  const char *uri = g_object_get_data (G_OBJECT (row), "ns-fd-uri");
  const char *dir = g_object_get_data (G_OBJECT (row), "ns-fd-dir");
  if (dir)
    g_mkdir_with_parents (dir, 0755);   /* the root exists from the first workspace on; before it, opening makes it */
  const char *const argv[] = { "neo-files", uri, NULL };
  g_autoptr (GError) err = NULL;
  if (!g_spawn_async (NULL, (char **) argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, &err)) {
    Fd *fd = g_object_get_data (G_OBJECT (row), "ns-fd");
    ns_error (row, str_of (ui (fd, "workspaces"), "open_failed"), err->message);
  }
}

static void
ws_created (JsonObject *root, const char *err, gpointer data)
{
  Fd *fd = data;
  JsonObject *t = ui (fd, "workspaces");
  if (root && json_object_get_boolean_member_with_default (root, "ok", FALSE)) {
    g_autofree char *name = g_path_get_basename (str_of (root, "path"));
    g_autofree char *msg = subst (str_of (t, "created"), "name", name);
    ns_toast (msg);
    card_feedback (label (fd, "saved_event"));
    fd_refresh (fd);
  } else {
    ns_error (fd->content, str_of (t, "create_failed"), err ? err : str_of (root, "error"));
  }
}

static void
ws_named (const char *text, gpointer data)
{
  Fd *fd = data;
  g_autofree char *name = g_strstrip (g_strdup (text ? text : ""));
  if (!*name)
    return;
  const char *const args[] = { "federation", "workspace-new", name, "--json", NULL };
  ns_mc_run (G_OBJECT (fd->page), args, NULL, ws_created, fd);
}

static void
ws_new (GtkWidget *row, gpointer data)
{
  Fd *fd = data;
  JsonObject *t = ui (fd, "workspaces");
  ns_ask (row, str_of (t, "new"), str_of (t, "new_body"), "", FALSE, str_of (t, "create"), ws_named, fd);
}

static void
ws_fill (Fd *fd)
{
  JsonObject *t = ui (fd, "workspaces"), *ws = obj_of (fd->st, "workspaces");
  ns_group_clear (fd->ws_g);
  /* this phone: how many, shared or not (its Files offer, as it is now) */
  JsonArray *local = arr_of (ws, "local");
  guint n = local ? json_array_get_length (local) : 0;
  g_autofree char *num = g_strdup_printf ("%u", n);
  g_autofree char *count = n == 0 ? g_strdup (str_of (t, "none"))
                           : n == 1 ? g_strdup (str_of (t, "count_one")) : subst (str_of (t, "count_many"), "n", num);
  g_autofree char *files = held_value (fd, "offers.files");
  g_autoptr (GString) names = g_string_new (NULL);
  for (guint i = 0; i < n && i < 4; i++)
    g_string_append_printf (names, "%s%s", i ? ", " : " — ", json_array_get_string_element (local, i));
  if (n > 4)
    g_string_append (names, ", …");
  g_autofree char *sub = g_strdup_printf ("%s%s • %s", count, names->str,
                                          str_of (t, !g_strcmp0 (files, "true") ? "shared" : "not_shared"));
  GtkWidget *r = ns_row (fd->ws_g, "folder-symbolic", "blue", str_of (t, "this_phone"), sub);
  g_autofree char *uri = g_filename_to_uri (str_of (ws, "root"), NULL, NULL);
  g_object_set_data (G_OBJECT (r), "ns-fd", fd);
  g_object_set_data_full (G_OBJECT (r), "ns-fd-uri", g_strdup (uri ? uri : ""), g_free);
  g_object_set_data_full (G_OBJECT (r), "ns-fd-dir", g_strdup (str_of (ws, "root")), g_free);
  ns_row_on_activate (r, ws_open, NULL);
  /* the other devices: open while they share and answer */
  JsonArray *remote = arr_of (ws, "remote");
  for (guint i = 0; remote && i < json_array_get_length (remote); i++) {
    JsonObject *d = json_array_get_object_element (remote, i);
    gboolean alive = bool_member (d, "alive", FALSE), shared = bool_member (d, "shared", FALSE);
    g_autofree char *title = subst (str_of (t, "of_node"), "node", str_of (d, "name"));
    const char *s = !alive ? str_of (t, "offline") : shared ? str_of (t, "open") : str_of (t, "remote_off");
    GtkWidget *rr = ns_row (fd->ws_g, "folder-remote-symbolic", alive && shared ? "green" : "grey", title, s);
    if (alive && shared && *str_of (d, "uri")) {
      g_object_set_data (G_OBJECT (rr), "ns-fd", fd);
      g_object_set_data_full (G_OBJECT (rr), "ns-fd-uri", g_strdup (str_of (d, "uri")), g_free);
      ns_row_on_activate (rr, ws_open, NULL);
    } else {
      gtk_widget_set_focusable (rr, FALSE);
    }
  }
  ns_row_on_activate (ns_row (fd->ws_g, "list-add-symbolic", "blue", str_of (t, "new"), NULL), ws_new, fd);
}

static void
build (Fd *fd)
{
  JsonObject *sec = ui (fd, "sections"), *notes = ui (fd, "notes");
  ns_page_set_title (fd->page, str_of (obj_of (fd->st, "ui"), "title"));
  if (!json_object_get_boolean_member_with_default (fd->st, "in_federation", FALSE))
    ns_note (fd->content, str_of (notes, "not_in_federation"));

  /* the devices first: one row each, the star on the master */
  fd->nodes_g = ns_group (fd->content, str_of (sec, "nodes"));
  ns_note (fd->content, str_of (notes, "nodes"));

  fd->offers_g = ns_group (fd->content, str_of (sec, "offers"));
  JsonObject *offers = ui (fd, "offers"), *limits = ui (fd, "limits");
  g_autoptr (GList) ok = json_object_get_members (offers);
  for (GList *k = ok; k; k = k->next)
    switch_row (fd, fd->offers_g, "offers", k->data, obj_of (offers, k->data));
  ns_note (fd->content, str_of (notes, "offers"));

  fd->limits_g = ns_group (fd->content, str_of (sec, "limits"));
  g_autoptr (GList) lk = json_object_get_members (limits);
  JsonObject *cur = obj_of (fd->st, "limits");
  for (GList *k = lk; k; k = k->next) {
    const char *key = k->data;
    JsonObject *t = obj_of (limits, key);
    if (is_bool (cur, key)) {
      switch_row (fd, fd->limits_g, "limits", key, t);
    } else {
      ValueCtx *vc = g_new0 (ValueCtx, 1);
      vc->fd = fd;
      vc->key = g_strdup (key);
      GtkWidget *r = ns_row_value (fd->limits_g, str_of (t, "title"), "", FALSE, value_entered, vc);
      g_object_set_data_full (G_OBJECT (r), "ns-fd-value", vc, (GDestroyNotify) value_ctx_free);
      g_hash_table_insert (fd->values, g_strdup (key), r);
    }
  }

  fd->ws_g = ns_group (fd->content, str_of (sec, "workspaces"));
  ns_note (fd->content, str_of (notes, "workspaces"));

  GtkWidget *mg = ns_group (fd->content, str_of (sec, "manage"));
  JsonObject *add = ui (fd, "add"), *leave = ui (fd, "leave");
  GtkWidget *ar = ns_row (mg, "list-add-symbolic", "blue", str_of (add, "title"), str_of (add, "subtitle"));
  ns_row_on_activate (ar, add_open, fd);
  ns_row_on_activate (ns_row (mg, "document-save-symbolic", "orange", _ ("Back up the keys"),
                              _ ("A sealed copy of your federation's keys, in Downloads")), ca_backup_open, fd);
  if (json_object_get_boolean_member_with_default (fd->st, "in_federation", FALSE))
    ns_row_button (mg, str_of (leave, "title"), TRUE, leave_ask, fd);
  gtk_button_set_label (GTK_BUTTON (fd->discard), label (fd, "discard"));
  fd->built = TRUE;
}

static void
fill (Fd *fd)
{
  /* the switches and values show the waiting change, else what the node holds */
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init (&it, fd->switches);
  while (g_hash_table_iter_next (&it, &k, &v)) {
    g_autofree char *val = shown_value (fd, k);
    ns_switch_quiet (v, !g_strcmp0 (val, "true"));
  }
  g_hash_table_iter_init (&it, fd->values);
  while (g_hash_table_iter_next (&it, &k, &v)) {
    const char *unit = str_of (obj_of (ui (fd, "limits"), k), "unit");
    g_autofree char *sk = g_strdup_printf ("limits.%s", (char *) k);
    g_autofree char *val = shown_value (fd, sk);
    g_autofree char *t = *val ? g_strdup_printf ("%s%s%s", val, *unit ? " " : "", unit) : g_strdup ("");
    ns_row_value_set (v, t);
  }

  ws_fill (fd);

  /* the devices: a row each (a tap opens its inventory), the star on the master, its chips under it */
  g_autofree char *master = shown_value (fd, "self.master");
  ns_group_clear (fd->nodes_g);
  JsonArray *ns = arr_of (fd->st, "nodes");
  for (guint i = 0; ns && i < json_array_get_length (ns); i++) {
    JsonObject *n = json_array_get_object_element (ns, i);
    const char *name = *str_of (n, "name") ? str_of (n, "name") : label (fd, "unnamed");
    g_autofree char *title = bool_member (n, "self", FALSE) && *str_of (n, "name")
                               ? g_strdup_printf ("%s (%s)", name, label (fd, "you")) : g_strdup (name);
    g_autofree char *sub = node_subtitle (fd, n);
    GtkWidget *r = ns_row (fd->nodes_g, "phone-symbolic", bool_member (n, "alive", FALSE) ? "green" : "grey", title, sub);
    g_object_set_data (G_OBJECT (r), "ns-fd", fd);
    g_object_set_data_full (G_OBJECT (r), "ns-fd-node", json_object_ref (n), (GDestroyNotify) json_object_unref);
    ns_row_on_activate (r, detail_open, NULL);
    if (*str_of (n, "name")) {
      gboolean starred = !g_strcmp0 (master, str_of (n, "name"));
      GtkWidget *star = gtk_button_new_from_icon_name (starred ? "starred-symbolic" : "non-starred-symbolic");
      gtk_widget_set_valign (star, GTK_ALIGN_CENTER);
      gtk_widget_add_css_class (star, "flat");
      gtk_widget_add_css_class (star, "circular");
      gtk_widget_add_css_class (star, "ns-fd-star");
      if (starred)
        gtk_widget_add_css_class (star, "ns-fd-starred");
      gtk_widget_set_tooltip_text (star, label (fd, starred ? "no_master" : "make_master"));
      g_object_set_data_full (G_OBJECT (star), "ns-fd-node", g_strdup (str_of (n, "name")), g_free);
      g_signal_connect (star, "clicked", G_CALLBACK (star_clicked), fd);
      ns_row_suffix (r, star);
    }
    ns_row_widget (fd->nodes_g, NULL, chips (fd, n));
  }
}

static void
fd_status (JsonObject *root, const char *err, gpointer data)
{
  Fd *fd = data;
  if (err || !root || !*str_of (obj_of (root, "ui"), "title")) {
    ns_error (fd->content, _ ("Could not read the federation"), err);
    return;
  }
  if (fd->st)
    json_object_unref (fd->st);
  fd->st = json_object_ref (root);
  if (!fd->built)
    build (fd);
  /* a change the node now holds no longer waits */
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init (&it, fd->pending);
  while (g_hash_table_iter_next (&it, &k, &v)) {
    g_autofree char *held = held_value (fd, k);
    if (!g_strcmp0 (held, v))
      g_hash_table_iter_remove (&it);
  }
  bar_update (fd);
  fill (fd);
  if (fd->open_add) {
    fd->open_add = FALSE;
    add_open (NULL, fd);
  }
}

static void
fd_refresh (Fd *fd)
{
  static const char *const args[] = { "federation", "status", "--json", NULL };
  ns_mc_run (G_OBJECT (fd->page), args, NULL, fd_status, fd);
}

/* the Save bar at the bottom of the page: Discard and Save (the count of waiting changes), shown while any waits */
static void
bar_build (Fd *fd)
{
  fd->bar = gtk_action_bar_new ();
  gtk_widget_add_css_class (fd->bar, "ns-fd-bar");
  fd->discard = gtk_button_new_with_label ("");
  gtk_widget_add_css_class (fd->discard, "pill");
  g_signal_connect (fd->discard, "clicked", G_CALLBACK (discard_clicked), fd);
  fd->save = gtk_button_new_with_label ("");
  gtk_widget_add_css_class (fd->save, "pill");
  gtk_widget_add_css_class (fd->save, "suggested-action");
  g_signal_connect (fd->save, "clicked", G_CALLBACK (save_clicked), fd);
  gtk_action_bar_pack_start (GTK_ACTION_BAR (fd->bar), fd->discard);
  gtk_action_bar_pack_end (GTK_ACTION_BAR (fd->bar), fd->save);
  gtk_action_bar_set_revealed (GTK_ACTION_BAR (fd->bar), FALSE);
  GtkWidget *tv = adw_navigation_page_get_child (fd->page);
  if (tv && ADW_IS_TOOLBAR_VIEW (tv))
    adw_toolbar_view_add_bottom_bar (ADW_TOOLBAR_VIEW (tv), fd->bar);
  else
    gtk_box_append (GTK_BOX (fd->content), fd->bar);
}

static void
federation_open (gboolean add)
{
  Fd *fd = g_new0 (Fd, 1);
  fd->open_add = add;
  fd->switches = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  fd->values = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  fd->pending = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);
  fd->page = ns_page_new ("", &fd->content);
  g_object_set_data_full (G_OBJECT (fd->page), "ns-fd", fd, (GDestroyNotify) fd_free);
  bar_build (fd);
  ns_push (fd->page);
  fd_refresh (fd);
}

void
ns_page_federation (GtkWidget *row, gpointer data)
{
  (void) row;
  (void) data;
  federation_open (FALSE);
}

/* the federation page with its "add" page over it: a member's notification of a phone nearby that asks to join */
void
ns_page_federation_add (GtkWidget *row, gpointer data)
{
  (void) row;
  (void) data;
  federation_open (TRUE);
}
