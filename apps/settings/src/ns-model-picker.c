/* The one model picker (ns-model-picker.h). */
#include <glib/gi18n.h>
#include <neo.h>
#include "ns-model-picker.h"
#include "ns-look.h"
#include "ns-mc.h"
#include "ns-ui.h"

#include <math.h>

#define str_of ns_json_str

/* ---- one item ---- */

static gboolean
flag (JsonObject *o, const char *member)
{
  return o && json_object_get_boolean_member_with_default (o, member, FALSE);
}

static const char *
item_name (JsonObject *o)
{
  const char *n = str_of (o, "name");
  if (!*n)
    n = str_of (o, "label");
  return *n ? n : str_of (o, "id");
}

/* the provider of an item: its own field, else the id's part before "/" ("" when none) */
static char *
item_provider (JsonObject *o, const char *id)
{
  const char *p = o ? str_of (o, "provider") : "";
  if (*p)
    return g_strdup (p);
  const char *slash = id ? strchr (id, '/') : NULL;
  return slash ? g_strndup (id, slash - id) : g_strdup ("");
}

static const char *
item_provider_name (JsonObject *o, const char *provider)
{
  const char *n = o ? str_of (o, "provider_name") : "";
  return *n ? n : provider;
}

static JsonObject *
item_of (JsonArray *items, const char *id)
{
  for (guint i = 0; items && id && i < json_array_get_length (items); i++) {
    JsonObject *o = json_array_get_object_element (items, i);
    if (!g_strcmp0 (str_of (o, "id"), id))
      return o;
  }
  return NULL;
}

const char *
ns_model_provider_icon (const char *provider)
{
  static GHashTable *names;   /* provider -> the icon name found for it */
  if (!names)
    names = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);
  const char *have = g_hash_table_lookup (names, provider ? provider : "");
  if (have)
    return have;
  g_autofree char *want = g_strdup_printf ("neo-provider-%s-symbolic", provider ? provider : "");
  GdkDisplay *d = gdk_display_get_default ();
  gboolean found = d && provider && *provider && gtk_icon_theme_has_icon (gtk_icon_theme_get_for_display (d), want);
  char *name = found ? g_steal_pointer (&want) : g_strdup ("neo-provider-generic-symbolic");
  g_hash_table_insert (names, g_strdup (provider ? provider : ""), name);
  return name;
}

/* the provider's bubble colour: the phone's own green, every other one of the palette by its id */
static const char *
provider_color (const char *provider)
{
  static const char *const colors[] = { "blue", "violet", "orange", "purple", "pink", "red", "yellow", "lime" };
  if (!g_strcmp0 (provider, "local"))
    return "green";
  return colors[g_str_hash (provider ? provider : "") % G_N_ELEMENTS (colors)];
}

/* the model's icons: each with its meaning as tooltip and accessible name, no word in the row */
static GtkWidget *
caps_box (JsonObject *o)
{
  static const struct {
    const char *member, *icon, *meaning;
  } caps[] = {
    { "local", "neo-cap-local-symbolic", N_ ("Runs on the phone") },
    { "free", "neo-cap-free-symbolic", N_ ("Free") },
    { "vision", "neo-cap-vision-symbolic", N_ ("Sees images") },
    { "tools", "neo-cap-tools-symbolic", N_ ("Uses tools") },
    { "reasoning", "neo-cap-reasoning-symbolic", N_ ("Thinks before answering") },
  };
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_widget_add_css_class (box, "ns-caps");
  for (guint i = 0; i < G_N_ELEMENTS (caps); i++) {
    if (!flag (o, caps[i].member))
      continue;
    GtkWidget *img = gtk_image_new_from_icon_name (caps[i].icon);
    gtk_image_set_pixel_size (GTK_IMAGE (img), 16);
    gtk_widget_add_css_class (img, "ns-cap");
    gtk_widget_set_tooltip_text (img, _ (caps[i].meaning));
    gtk_accessible_update_property (GTK_ACCESSIBLE (img), GTK_ACCESSIBLE_PROPERTY_LABEL, _ (caps[i].meaning), -1);
    gtk_box_append (GTK_BOX (box), img);
  }
  return box;
}

/* the model's icons after the text under its name, on the next line when that text leaves no room (at the row's end,
 * with its own buttons, they made it wider than the screen); set again, they replace the ones there */
static void
row_caps (GtkWidget *row, JsonObject *o)
{
  GtkWidget *line = g_object_get_data (G_OBJECT (row), "mp-line");
  if (!line) {
    GtkWidget *sub = g_object_get_data (G_OBJECT (row), "ns-subtitle");
    GtkWidget *text = gtk_widget_get_parent (sub);
    line = adw_wrap_box_new ();
    adw_wrap_box_set_line_spacing (ADW_WRAP_BOX (line), 2);
    adw_wrap_box_set_child_spacing (ADW_WRAP_BOX (line), 6);
    g_object_ref (sub);
    gtk_box_remove (GTK_BOX (text), sub);
    adw_wrap_box_append (ADW_WRAP_BOX (line), sub);
    g_object_unref (sub);
    gtk_box_append (GTK_BOX (text), line);
    g_object_set_data (G_OBJECT (row), "mp-line", line);
  }
  GtkWidget *old = g_object_get_data (G_OBJECT (row), "mp-caps");
  if (old)
    adw_wrap_box_remove (ADW_WRAP_BOX (line), old);
  GtkWidget *caps = caps_box (o);
  gtk_widget_set_valign (caps, GTK_ALIGN_CENTER);
  adw_wrap_box_append (ADW_WRAP_BOX (line), caps);
  g_object_set_data (G_OBJECT (row), "mp-caps", caps);
}

/* the row's own icon set again (ns_row made it, or none) */
static void
row_icon (GtkWidget *row, const char *provider)
{
  GtkWidget *bubble = g_object_get_data (G_OBJECT (row), "neo-badge");
  if (!bubble)
    return;
  ns_look_set_icon (GTK_IMAGE (bubble), ns_model_provider_icon (provider));
  static const char *const all[] = { "neo-tint-blue", "neo-tint-violet", "neo-tint-orange", "neo-tint-purple", "neo-tint-pink", "neo-tint-red",
                                     "neo-tint-yellow", "neo-tint-lime", "neo-tint-green", "neo-tint-grey" };
  for (guint i = 0; i < G_N_ELEMENTS (all); i++)
    gtk_widget_remove_css_class (bubble, all[i]);
  g_autofree char *cls = g_strconcat ("neo-tint-", provider_color (provider), NULL);
  gtk_widget_add_css_class (bubble, cls);
}

/* ---- the picker page ---- */

typedef struct {
  GtkWidget *card, *header, *arrow;
  GPtrArray *rows;        /* its model rows */
  gboolean   available, open;
  gboolean   derived;     /* made from the items (no providers list): usable when one of its items is */
} Section;

typedef struct {
  NsModelChosen chosen;
  gpointer      data;
  GtkWidget    *from;       /* the page that opened the picker: it holds what `data` points to */
  GPtrArray    *sections;
  GtkWidget    *search, *none_card;
} Picker;

/* a model that takes a temperature: its slider, from the catalog row's "temperature" (minerva-config) */
typedef struct {
  double   min, max, step, def, value;
  gboolean set;             /* the owner set one (else value is the default) */
} Temp;

static void
section_free (Section *s)
{
  g_ptr_array_unref (s->rows);
  g_free (s);
}

static void
picker_free (Picker *p)
{
  g_ptr_array_unref (p->sections);
  g_free (p);
}

static void
section_open (Section *s, gboolean open)
{
  s->open = open && s->available && s->rows->len;
  for (guint i = 0; i < s->rows->len; i++)
    gtk_widget_set_visible (s->rows->pdata[i], s->open);
  gtk_image_set_from_icon_name (GTK_IMAGE (s->arrow), s->open ? "pan-up-symbolic" : "pan-down-symbolic");
}

static gboolean
searching (Picker *p)
{
  return *gtk_editable_get_text (GTK_EDITABLE (p->search)) != '\0';
}

/* a header tapped: its card opens, the others close (an accordion) */
static void
header_tapped (GtkWidget *row, gpointer data)
{
  Picker *p = data;
  Section *mine = g_object_get_data (G_OBJECT (row), "mp-section");
  gboolean open = !mine->open;
  if (searching (p))
    gtk_editable_set_text (GTK_EDITABLE (p->search), "");
  for (guint i = 0; i < p->sections->len; i++)
    section_open (p->sections->pdata[i], FALSE);
  section_open (mine, open);
}

static void
search_changed (GtkSearchEntry *e, gpointer data)
{
  Picker *p = data;
  g_autofree char *want = g_utf8_casefold (gtk_editable_get_text (GTK_EDITABLE (e)), -1);
  gboolean all = !*want;
  if (p->none_card)
    gtk_widget_set_visible (p->none_card, all);
  for (guint i = 0; i < p->sections->len; i++) {
    Section *s = p->sections->pdata[i];
    gboolean any = FALSE;
    for (guint k = 0; k < s->rows->len; k++) {
      GtkWidget *r = s->rows->pdata[k];
      const char *hay = g_object_get_data (G_OBJECT (r), "mp-hay");
      gboolean hit = !all && s->available && strstr (hay, want);
      gtk_widget_set_visible (r, hit);
      any = any || hit;
    }
    if (all)
      section_open (s, FALSE);
    else {
      s->open = any;
      gtk_image_set_from_icon_name (GTK_IMAGE (s->arrow), any ? "pan-up-symbolic" : "pan-down-symbolic");
    }
  }
}

/* ---- a pick, with its temperature first when the model takes one ---- */

typedef struct {
  char         *id;
  NsModelChosen chosen;
  gpointer      data;
  GtkWidget    *from;       /* held until the pick is told: `data` lives as long as it */
  GtkWidget    *scale;
  Temp          t;
} Pick;

static void
pick_free (Pick *k)
{
  g_free (k->id);
  g_clear_object (&k->from);
  g_free (k);
}

static void
pick_tell (Pick *k)
{
  if (k->chosen)
    k->chosen (k->id, k->data);
  pick_free (k);
}

/* the temperature is saved before the model is set: both write the brain's file, one after the other */
static void
temperature_saved (JsonObject *root, const char *err, gpointer data)
{
  Pick *k = data;
  if (err)
    ns_fail (k->from, _ ("Not saved"), err);
  pick_tell (k);
}

static void
temperature_answered (NeoDialog *d, int response, Pick *k)
{
  if (response != NEO_RESPONSE_OK) {
    pick_free (k);
    return;
  }
  double v = round (gtk_range_get_value (GTK_RANGE (k->scale)) / k->t.step) * k->t.step;
  gboolean is_def = fabs (v - k->t.def) < k->t.step / 2;
  if (is_def ? !k->t.set : (k->t.set && fabs (v - k->t.value) < k->t.step / 2)) {
    pick_tell (k);   /* nothing to save: the default kept, or the same value */
    return;
  }
  char value[G_ASCII_DTOSTR_BUF_SIZE] = "";
  if (!is_def)
    g_ascii_formatd (value, sizeof value, "%.2f", v);   /* a point, whatever the locale's decimal mark */
  const char *const args[] = { "temperature", k->id, value, "--json", NULL };
  ns_mc_run (G_OBJECT (k->from), args, NULL, temperature_saved, k);
}

static void
temperature_moved (GtkRange *range, GtkLabel *shown)
{
  g_autofree char *t = g_strdup_printf ("%.1f", gtk_range_get_value (range));
  gtk_label_set_text (shown, t);
}

/* the model's temperature, before it is picked: a slider on the value in use (the owner's, else the default, which
 * a mark shows); OK keeps it, Cancel picks nothing */
static void
temperature_ask (Pick *k, GtkWidget *parent)
{
  NeoDialog *d = neo_dialog_new (_ ("Temperature"));
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  GtkWidget *shown = gtk_label_new (NULL);
  gtk_widget_add_css_class (shown, "ns-temp-value");
  k->scale = gtk_scale_new_with_range (GTK_ORIENTATION_HORIZONTAL, k->t.min, k->t.max, k->t.step);
  gtk_scale_set_draw_value (GTK_SCALE (k->scale), FALSE);
  gtk_scale_add_mark (GTK_SCALE (k->scale), k->t.def, GTK_POS_BOTTOM, _ ("Default"));
  gtk_widget_set_hexpand (k->scale, TRUE);
  g_signal_connect (k->scale, "value-changed", G_CALLBACK (temperature_moved), shown);
  gtk_range_set_value (GTK_RANGE (k->scale), k->t.value);
  temperature_moved (GTK_RANGE (k->scale), GTK_LABEL (shown));
  gtk_box_append (GTK_BOX (box), shown);
  gtk_box_append (GTK_BOX (box), k->scale);
  neo_dialog_set_content (d, box);
  neo_dialog_add_button (d, _ ("Cancel"), NEO_RESPONSE_CANCEL);
  neo_dialog_add_button (d, _ ("OK"), NEO_RESPONSE_OK);
  g_signal_connect (d, "response", G_CALLBACK (temperature_answered), k);
  neo_dialog_present (d, parent);
}

/* a tap anywhere on a model's row picks it: the picker goes, and the model is told (after its temperature, when it
 * takes one) */
static void
item_tapped (GtkWidget *row, gpointer data)
{
  Picker *p = data;
  Pick *k = g_new0 (Pick, 1);
  k->id = g_strdup (g_object_get_data (G_OBJECT (row), "mp-id"));
  k->chosen = p->chosen;
  k->data = p->data;   /* the picker page, and p with it, goes now */
  k->from = p->from ? g_object_ref (p->from) : NULL;
  Temp *t = g_object_get_data (G_OBJECT (row), "mp-temp");
  if (t)
    k->t = *t;
  gtk_widget_activate_action (row, "navigation.pop", NULL);
  if (!t || !k->from) {
    pick_tell (k);
    return;
  }
  temperature_ask (k, k->from);
}

static void
tick (GtkWidget *row)
{
  GtkWidget *mark = gtk_image_new_from_icon_name ("object-select-symbolic");
  gtk_widget_add_css_class (mark, "neo-accent");
  gtk_accessible_update_property (GTK_ACCESSIBLE (mark), GTK_ACCESSIBLE_PROPERTY_LABEL, _ ("In use"), -1);
  ns_row_suffix (row, mark);
}

static Section *
section_new (Picker *p, GtkWidget *content, const char *provider, const char *name, gboolean available,
             const char *reason)
{
  Section *s = g_new0 (Section, 1);
  s->rows = g_ptr_array_new ();
  s->available = available;
  s->card = ns_group (content, NULL);
  s->header = ns_row (s->card, "neo-provider-generic-symbolic", NULL, name, NULL);
  row_icon (s->header, provider);
  s->arrow = gtk_image_new_from_icon_name ("pan-down-symbolic");
  ns_row_suffix (s->header, s->arrow);
  g_object_set_data (G_OBJECT (s->header), "mp-section", s);
  if (available)
    ns_row_on_activate (s->header, header_tapped, p);
  else {
    ns_row_set_subtitle (s->header, reason && *reason ? reason : _ ("Not available"));
    gtk_widget_set_visible (s->arrow, FALSE);
    gtk_widget_add_css_class (s->header, "ns-unavailable");
    gtk_widget_set_sensitive (s->header, FALSE);   /* greyed out, never hidden */
  }
  g_ptr_array_add (p->sections, s);
  return s;
}

static Section *
section_find (Picker *p, const char *provider)
{
  for (guint i = 0; i < p->sections->len; i++) {
    Section *s = p->sections->pdata[i];
    if (!g_strcmp0 (g_object_get_data (G_OBJECT (s->card), "mp-provider"), provider))
      return s;
  }
  return NULL;
}

static void
item_row (Picker *p, Section *s, JsonObject *o, const char *id, const char *provider, const char *current,
          const char *extra)
{
  const char *pname = item_provider_name (o, provider);
  g_autofree char *sub = NULL;
  gboolean can = !o || json_object_get_boolean_member_with_default (o, "selectable", TRUE);
  const char *reason = o ? str_of (o, "reason") : "";
  if (!can && *reason)
    sub = g_strdup_printf ("%s • %s", pname, reason);
  else if (extra)
    sub = g_strdup_printf ("%s • %s", pname, extra);
  else
    sub = g_strdup (pname);
  GtkWidget *r = ns_row (s->card, "neo-provider-generic-symbolic", NULL, o ? item_name (o) : id, sub);
  row_icon (r, provider);
  row_caps (r, o);
  if (!g_strcmp0 (id, current))
    tick (r);
  g_autofree char *hay = g_strdup_printf ("%s %s %s", o ? item_name (o) : id, id, pname);
  g_object_set_data_full (G_OBJECT (r), "mp-hay", g_utf8_casefold (hay, -1), g_free);
  g_object_set_data_full (G_OBJECT (r), "mp-id", g_strdup (id), g_free);
  g_object_set_data (G_OBJECT (r), "mp-can", GINT_TO_POINTER (can));
  JsonObject *temp = o && json_object_has_member (o, "temperature") &&
                     JSON_NODE_HOLDS_OBJECT (json_object_get_member (o, "temperature"))
                         ? json_object_get_object_member (o, "temperature") : NULL;
  if (temp) {
    Temp *t = g_new0 (Temp, 1);
    t->min = json_object_get_double_member_with_default (temp, "min", 0);
    t->max = json_object_get_double_member_with_default (temp, "max", 2);
    t->step = json_object_get_double_member_with_default (temp, "step", 0.1);
    t->def = json_object_get_double_member_with_default (temp, "default", t->min);
    t->value = json_object_get_double_member_with_default (temp, "value", t->def);
    t->set = json_object_get_boolean_member_with_default (temp, "set", FALSE);
    if (t->step <= 0 || t->max <= t->min)
      g_free (t);
    else
      g_object_set_data_full (G_OBJECT (r), "mp-temp", t, g_free);
  }
  g_object_set_data_full (G_OBJECT (r), "mp-why", g_strdup (reason), g_free);
  if (can)
    ns_row_on_activate (r, item_tapped, p);
  else
    gtk_widget_set_sensitive (r, FALSE);
  g_ptr_array_add (s->rows, r);
}

void
ns_model_picker (GtkWidget *from, JsonArray *providers, JsonArray *items, const NsModelPick *o,
                 NsModelChosen chosen, gpointer data)
{
  GtkWidget *c;
  AdwNavigationPage *page = ns_page_new (o->title, &c);
  Picker *p = g_new0 (Picker, 1);
  p->chosen = chosen;
  p->data = data;
  p->from = from;
  p->sections = g_ptr_array_new_with_free_func ((GDestroyNotify) section_free);
  g_object_set_data_full (G_OBJECT (page), "mp", p, (GDestroyNotify) picker_free);
  const char *current = o->current ? o->current : "";

  p->search = gtk_search_entry_new ();
  gtk_search_entry_set_placeholder_text (GTK_SEARCH_ENTRY (p->search), _ ("Search every provider"));
  gtk_widget_add_css_class (p->search, "ns-picker-search");
  gtk_widget_set_margin_start (p->search, 14);
  gtk_widget_set_margin_end (p->search, 14);
  gtk_widget_set_margin_bottom (p->search, 14);
  gtk_box_append (GTK_BOX (c), p->search);
  g_signal_connect (p->search, "search-changed", G_CALLBACK (search_changed), p);

  if (o->none_label) {
    p->none_card = ns_group (c, NULL);
    GtkWidget *r = ns_row (p->none_card, "insert-link-symbolic", "grey", o->none_label, NULL);
    g_object_set_data_full (G_OBJECT (r), "mp-id", g_strdup (""), g_free);
    if (!*current)
      tick (r);
    ns_row_on_activate (r, item_tapped, p);
  }

  /* the cards: the providers' list in its order, else the items' providers as they come */
  for (guint i = 0; providers && i < json_array_get_length (providers); i++) {
    JsonObject *po = json_array_get_object_element (providers, i);
    Section *s = section_new (p, c, str_of (po, "id"), str_of (po, "name"),
                              json_object_get_boolean_member_with_default (po, "available", TRUE),
                              str_of (po, "reason"));
    g_object_set_data_full (G_OBJECT (s->card), "mp-provider", g_strdup (str_of (po, "id")), g_free);
  }
  gboolean seen = !*current;
  for (guint i = 0; items && i < json_array_get_length (items); i++) {
    JsonObject *it = json_array_get_object_element (items, i);
    const char *id = str_of (it, "id");
    if ((o->exclude && g_strv_contains (o->exclude, id)) || (o->vision_only && !flag (it, "vision")))
      continue;
    g_autofree char *prov = item_provider (it, id);
    Section *s = section_find (p, prov);
    if (!s) {
      s = section_new (p, c, prov, item_provider_name (it, prov), TRUE, NULL);
      s->derived = TRUE;
      g_object_set_data_full (G_OBJECT (s->card), "mp-provider", g_strdup (prov), g_free);
    }
    item_row (p, s, it, id, prov, current, NULL);
    seen = seen || !g_strcmp0 (id, current);
  }
  if (!seen && !(o->exclude && g_strv_contains (o->exclude, current))) {   /* in use, though no list names it */
    g_autofree char *prov = item_provider (NULL, current);
    Section *s = section_find (p, prov);
    if (!s) {
      s = section_new (p, c, prov, prov, TRUE, NULL);
      g_object_set_data_full (G_OBJECT (s->card), "mp-provider", g_strdup (prov), g_free);
    }
    s->available = TRUE;
    item_row (p, s, NULL, current, prov, current, _ ("not listed"));
  }

  /* each header says how many it offers; the card of the one in use starts open */
  for (guint i = 0; i < p->sections->len; i++) {
    Section *s = p->sections->pdata[i];
    gboolean any = FALSE;
    for (guint k = 0; k < s->rows->len; k++)
      any = any || GPOINTER_TO_INT (g_object_get_data (G_OBJECT (s->rows->pdata[k]), "mp-can"));
    if (s->derived && s->rows->len && !any) {   /* none of its items can be chosen: greyed with the first one's why */
      const char *why = g_object_get_data (G_OBJECT (s->rows->pdata[0]), "mp-why");
      s->available = FALSE;
      ns_row_set_subtitle (s->header, why && *why ? why : _ ("Not available"));
      gtk_widget_set_visible (s->arrow, FALSE);
      gtk_widget_set_sensitive (s->header, FALSE);
    }
    if (s->available) {
      g_autofree char *n = g_strdup_printf (ngettext ("%u model", "%u models", s->rows->len), s->rows->len);
      ns_row_set_subtitle (s->header, s->rows->len ? n : _ ("Nothing to add"));
    }
    gboolean has_current = FALSE;
    for (guint k = 0; k < s->rows->len; k++)
      has_current = has_current || !g_strcmp0 (g_object_get_data (G_OBJECT (s->rows->pdata[k]), "mp-id"), current);
    section_open (s, has_current);
  }
  ns_push (page);
}

/* ---- reading the lists first ---- */

typedef struct {
  NsModelPick   o;
  char         *title, *current, *none_label;
  GStrv         exclude;
  NsModelChosen chosen;
  gpointer      data;
  GtkWidget    *from;
} Load;

static void
load_done (JsonObject *root, const char *err, gpointer data)
{
  Load *l = data;
  if (!root)
    ns_error (l->from, _ ("Could not read the models"), err);
  else
    ns_model_picker (l->from, ns_json_arr (root, "providers"), ns_json_arr (root, "models"), &l->o, l->chosen,
                     l->data);
  g_object_unref (l->from);
  g_free (l->title);
  g_free (l->current);
  g_free (l->none_label);
  g_strfreev (l->exclude);
  g_free (l);
}

void
ns_model_picker_load (GtkWidget *from, const NsModelPick *o, NsModelChosen chosen, gpointer data)
{
  static const char *const args[] = { "models", "--json", NULL };
  if (!ns_minerva_available ()) {
    ns_error (from, _ ("The model list needs minerva-config, which is not installed."), NULL);
    return;
  }
  Load *l = g_new0 (Load, 1);
  l->title = g_strdup (o->title);
  l->current = g_strdup (o->current);
  l->none_label = g_strdup (o->none_label);
  l->exclude = o->exclude ? g_strdupv ((char **) o->exclude) : NULL;
  l->o = (NsModelPick) { l->title, l->current, (const char *const *) l->exclude, l->none_label, o->vision_only };
  l->chosen = chosen;
  l->data = data;
  l->from = g_object_ref (from);
  ns_mc_run (G_OBJECT (from), args, NULL, load_done, l);
}

/* ---- rows that show a choice ---- */

GtkWidget *
ns_model_row (GtkWidget *group, const char *title)
{
  return ns_row (group, "neo-provider-generic-symbolic", "grey", title, NULL);
}

void
ns_model_row_show (GtkWidget *row, JsonArray *items, const char *id, const char *empty, const char *unlisted)
{
  row_caps (row, NULL);
  if ((!id || !*id) && item_of (items, ""))   /* an item of id "" (the voice's "phone only") is a choice like any */
    id = "";
  else if (!id || !*id) {   /* "Same as main", or not set: the picker's own mark for it */
    ns_row_set_subtitle (row, empty);
    row_icon (row, "");
    GtkWidget *bubble = g_object_get_data (G_OBJECT (row), "neo-badge");
    if (bubble) {
      ns_look_set_icon (GTK_IMAGE (bubble), "insert-link-symbolic");
      g_autofree char *cls = g_strconcat ("neo-tint-", provider_color (""), NULL);
      gtk_widget_remove_css_class (bubble, cls);
      gtk_widget_add_css_class (bubble, "neo-tint-grey");
    }
    return;
  }
  JsonObject *o = item_of (items, id);
  g_autofree char *prov = item_provider (o, id);
  g_autofree char *sub = o ? g_strdup_printf ("%s • %s", item_name (o), item_provider_name (o, prov))
                           : unlisted ? g_strdup_printf ("%s • %s", id, unlisted) : g_strdup (id);
  ns_row_set_subtitle (row, sub);
  row_icon (row, prov);
  row_caps (row, o);
}

GtkWidget *
ns_model_list_row (GtkWidget *group, JsonArray *items, const char *id, const char *subtitle)
{
  JsonObject *o = item_of (items, id);
  g_autofree char *prov = item_provider (o, id);
  g_autofree char *sub = subtitle ? g_strdup_printf ("%s • %s", item_provider_name (o, prov), subtitle)
                                  : g_strdup (item_provider_name (o, prov));
  GtkWidget *r = ns_row (group, "neo-provider-generic-symbolic", NULL, o ? item_name (o) : id, sub);
  row_icon (r, prov);
  row_caps (r, o);
  return r;
}
