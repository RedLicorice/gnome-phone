/* nb-settings: Settings (spec/jelly.md §8): a page of cards of rows. Advanced share, Web debugging and LookLock are left
 * out (§14). */
#include "nb.h"
#include "nb-suggest.h"
#include "nb-widgets.h"

#include <neo.h>

typedef struct {
  NbTab     *t;
  GtkWidget *engine, *provider, *home;      /* the rows that show what is set */
} Settings;

/* ---- the switches: a key of prefs.json each ---- */

typedef struct {
  const char *key;
  gboolean    fallback;
} SwitchPref;

static void
on_switch_changed (GtkSwitch *sw, GParamSpec *pspec, const SwitchPref *p)
{
  nb_store_set_bool (nb->store, p->key, gtk_switch_get_active (sw));
  nb_apply_settings ();
}

static void
switch_row (GtkWidget *group, const char *title, const char *summary, const SwitchPref *p)
{
  GtkWidget *sw = neo_row_new_switch (group, title, summary, nb_store_get_bool (nb->store, p->key, p->fallback), NULL);

  g_signal_connect (sw, "notify::active", G_CALLBACK (on_switch_changed), (gpointer) p);
}

static const SwitchPref reach_mode = { "reachMode", FALSE };
static const SwitchPref fullscreen_shortcuts = { "fullscreenShortcuts", FALSE };
static const SwitchPref dynamic_popups = { "dynamicPopups", FALSE };
static const SwitchPref javascript = { "javascript", TRUE };
static const SwitchPref location = { "location", TRUE };
static const SwitchPref do_not_track = { "doNotTrack", FALSE };
static const SwitchPref cookies = { "cookies", TRUE };

/* ---- the list preferences ---- */

static int
engine_index (void)
{
  const char *url = nb_store_get_string (nb->store, "searchEngine", NB_DEFAULT_ENGINE);
  for (int i = 0; nb_engine_urls[i]; i++)
    if (g_str_equal (nb_engine_urls[i], url))
      return i;
  return -1;
}

static int
provider_index (void)
{
  const char *id = nb_store_get_string (nb->store, "suggestionProvider", "GOOGLE");
  for (int i = 0; nb_suggest_ids[i]; i++)
    if (g_str_equal (nb_suggest_ids[i], id))
      return i;
  return -1;
}

/* ---- one of a few: a dialog with a check at the one chosen ---- */

typedef struct {
  NeoDialog *dialog;
  void     (*picked) (int index, Settings *s);
  Settings  *s;
} Pick;

static void
on_pick (GtkWidget *row, gpointer data)
{
  Pick *p = data;

  neo_row_choose (row);
  p->picked (gtk_list_box_row_get_index (GTK_LIST_BOX_ROW (row)), p->s);
  neo_dialog_respond (p->dialog, NEO_RESPONSE_CANCEL);
}

static void
pick_dialog (Settings *s, const char *title, const char *const *items, int selected,
             void (*picked) (int index, Settings *s))
{
  NeoDialog *d = neo_dialog_new (title);
  GtkWidget *list = neo_dialog_add_list (d);
  Pick *p = g_new0 (Pick, 1);

  p->dialog = d;
  p->picked = picked;
  p->s = s;
  g_object_set_data_full (G_OBJECT (d), "nb-pick", p, g_free);
  for (int i = 0; items[i]; i++)
    neo_row_on_activate (neo_row_new_choice (list, _ (items[i]), i == selected), on_pick, p);
  neo_dialog_add_button (d, _ ("Cancel"), NEO_RESPONSE_CANCEL);
  neo_dialog_present (d, s->t->win);
}

static void
on_engine_picked (int index, Settings *s)
{
  nb_store_set_string (nb->store, "searchEngine", nb_engine_urls[index]);
  neo_row_set_sub (s->engine, nb_engine_names[index]);
}

static void
on_engine (GtkWidget *row, gpointer data)
{
  pick_dialog (data, _ ("Search engine"), nb_engine_names, engine_index (), on_engine_picked);
}

static void
on_provider_picked (int index, Settings *s)
{
  nb_store_set_string (nb->store, "suggestionProvider", nb_suggest_ids[index]);
  neo_row_set_sub (s->provider, _ (nb_suggest_names[index]));
}

static void
on_provider (GtkWidget *row, gpointer data)
{
  pick_dialog (data, _ ("Suggestions provider"), nb_suggest_names, provider_index (), on_provider_picked);
}

/* ---- the home page (editHomePage) ---- */

static void
sync_home (Settings *s)
{
  neo_row_set_sub (s->home, nb_home_autoload () ? nb_home_page () : _ ("Disabled"));
}

typedef struct {
  Settings  *s;
  GtkWidget *enabled, *entry;
} HomeEdit;

static void
on_home_response (NeoDialog *d, int response, HomeEdit *h)
{
  if (response == NEO_RESPONSE_OK) {
    const char *url = gtk_editable_get_text (GTK_EDITABLE (h->entry));
    nb_store_set_string (nb->store, "homePage", *url ? url : NB_DEFAULT_HOME);
    nb_store_set_bool (nb->store, "homePageAutoload", gtk_switch_get_active (GTK_SWITCH (h->enabled)));
  } else if (response == NB_RESPONSE_NEUTRAL) {
    nb_store_set_string (nb->store, "homePage", NB_DEFAULT_HOME);
    nb_store_set_bool (nb->store, "homePageAutoload", TRUE);
  }
  sync_home (h->s);
}

static void
on_home (GtkWidget *row, gpointer data)
{
  HomeEdit *h = g_new0 (HomeEdit, 1);
  NeoDialog *d = neo_dialog_new (_ ("Home page"));
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 14);
  GtkWidget *line = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 14);
  GtkWidget *label = nb_label (_ ("Enabled"), "neo-row-title"), *field;

  h->s = data;
  h->enabled = gtk_switch_new ();
  gtk_switch_set_active (GTK_SWITCH (h->enabled), nb_home_autoload ());
  gtk_widget_set_valign (h->enabled, GTK_ALIGN_CENTER);
  gtk_accessible_update_property (GTK_ACCESSIBLE (h->enabled), GTK_ACCESSIBLE_PROPERTY_LABEL, _ ("Enabled"), -1);
  gtk_widget_set_hexpand (label, TRUE);
  gtk_widget_set_size_request (line, -1, 48);
  gtk_box_append (GTK_BOX (line), label);
  gtk_box_append (GTK_BOX (line), h->enabled);
  gtk_box_append (GTK_BOX (box), line);
  field = nb_field_new (_ ("URL"), nb_home_page (), FALSE, &h->entry);
  gtk_text_set_input_purpose (GTK_TEXT (h->entry), GTK_INPUT_PURPOSE_URL);
  g_object_bind_property (h->enabled, "active", field, "sensitive", G_BINDING_SYNC_CREATE);
  gtk_box_append (GTK_BOX (box), field);
  neo_dialog_set_content (d, box);
  neo_dialog_add_button (d, _ ("Reset"), NB_RESPONSE_NEUTRAL);
  neo_dialog_add_button (d, _ ("Cancel"), NEO_RESPONSE_CANCEL);
  neo_dialog_add_button (d, _ ("OK"), NEO_RESPONSE_OK);
  g_object_set_data_full (G_OBJECT (d), "nb-data", h, g_free);
  g_signal_connect (d, "response", G_CALLBACK (on_home_response), h);
  neo_dialog_present (d, h->s->t->win);
}

/* ---- the page ---- */

static void
on_clear_cookies (GtkWidget *row, gpointer data)
{
  Settings *s = data;

  nb_clear_cookies ();
  nb_tab_snackbar (s->t, _ ("Cleared all the cookies"), NULL, NULL, NULL);
}

static void
on_back (GtkWidget *button, Settings *s)
{
  nb_tab_pop_page (s->t);
}

GtkWidget *
nb_settings_page_new (NbTab *t)
{
  Settings *s = g_new0 (Settings, 1);
  GtkWidget *content, *page = neo_page_new (_ ("Settings"), G_CALLBACK (on_back), s, &content), *group;
  int e = engine_index (), p = provider_index ();

  s->t = t;
  g_object_set_data_full (G_OBJECT (page), "nb-settings", s, g_free);

  group = neo_group_new (content, NULL);
  s->engine = neo_row_new (group, NULL, NULL, _ ("Search engine"), e >= 0 ? nb_engine_names[e] : NULL);
  neo_row_on_activate (s->engine, on_engine, s);
  s->provider = neo_row_new (group, NULL, NULL, _ ("Suggestions provider"), p >= 0 ? _ (nb_suggest_names[p]) : NULL);
  neo_row_on_activate (s->provider, on_provider, s);
  s->home = neo_row_new (group, NULL, NULL, _ ("Home page"), NULL);
  neo_row_on_activate (s->home, on_home, s);
  sync_home (s);

  group = neo_group_new (content, NULL);
  switch_row (group, _ ("Reach mode"), _ ("Relocate interface elements for easier one-hand usage"), &reach_mode);
  switch_row (group, _ ("Fullscreen shortcuts"), _ ("Force shortcuts to open in fullscreen mode"),
              &fullscreen_shortcuts);

  group = neo_group_new (content, _ ("Privacy & security"));
  switch_row (group, _ ("Dynamic popups"), _ ("Allow JavaScript to open popups without user interaction"),
              &dynamic_popups);
  switch_row (group, _ ("JavaScript"), _ ("Enable JavaScript"), &javascript);
  switch_row (group, _ ("Location"), _ ("Allow websites to request access to your location"), &location);
  switch_row (group, _ ("Do Not Track"), _ ("Send a Do Not Track request to websites you visit"), &do_not_track);
  switch_row (group, _ ("Cookies"), _ ("Allow websites to save and load cookies"), &cookies);
  neo_row_on_activate (neo_row_new (group, NULL, NULL, _ ("Clear cookies"), NULL), on_clear_cookies, s);
  return page;
}
