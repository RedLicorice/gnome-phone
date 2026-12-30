/* Neo Remote's window: see nr-window.h.
 *
 * Pages: home (the remotes and the macros), remote (its buttons as a grid; a tap sends, a long press edits; a macro is
 * recorded by tapping buttons), brands and scan (the universal-remote scan: the brand's Power codes one at a time,
 * "reacted" keeps that remote), search (a model of the code database). Every action is a call of org.minerva.Ir1. */
#include "nr-window.h"
#include "nr-ir.h"

#include <neo.h>
#include <spongy-gtk.h>
#include <string.h>

typedef struct {
  GtkWindow  *win;
  JsonObject *ui;
  GtkWidget  *stack, *snackbar;
  GtkWidget  *record_btns[2], *wait_btns[2];   /* in the bars of home and of a remote: a macro may span remotes */
  GtkWidget  *home_box, *remote_page, *grid, *remote_empty;
  GtkWidget  *brand_entry, *brand_list, *brand_group, *brand_none;
  GtkWidget  *search_entry, *search_list;
  GtkWidget  *scan_page, *scan_row, *yes_btn, *next_btn, *resend_btn;
  guint       brands_shown;
  char       *page, *remote, *scan_id, *scan_brand;
  guint       settle_id, resend_id;
  gboolean    recording;
  JsonArray  *steps;
} Win;

typedef void (*NameDone) (Win *self, const char *text, gpointer data);

static void show_page (Win *self, const char *page);
static void open_remote (Win *self, const char *name);
static void home_fill (Win *self);

/* --- data: ui.json */

static const char *
T (Win *self, const char *key)
{
  g_auto(GStrv) parts = g_strsplit (key, ".", -1);
  JsonObject *o = self->ui;

  for (guint i = 0; o && parts[i]; i++)
    {
      if (!json_object_has_member (o, parts[i]))
        return key;
      if (!parts[i + 1])
        return json_object_get_string_member (o, parts[i]);
      o = json_object_get_object_member (o, parts[i]);
    }
  return key;
}

static double
conf_double (Win *self, const char *key)
{
  return json_object_get_double_member (json_object_get_object_member (self->ui, "conf"), key);
}

/* --- small widgets */

/* `name` is what a row or a key stands for ("nr-name") */
static void
set_name_of (GtkWidget *widget, const char *name)
{
  g_object_set_data_full (G_OBJECT (widget), "nr-name", g_strdup (name), g_free);
}

static const char *
name_of (GtkWidget *widget)
{
  return g_object_get_data (G_OBJECT (widget), "nr-name");
}

static GtkWidget *
row (GtkWidget *group, const char *icon, const char *color, const char *title, const char *sub, const char *name,
     NeoRowActivate activate, Win *self)
{
  GtkWidget *r = neo_row_new (group, icon ? T (self, icon) : NULL, color, title, sub);

  set_name_of (r, name);
  neo_row_on_activate (r, activate, self);
  return r;
}

static GtkWidget *
scroller (GtkWidget *child)
{
  GtkWidget *s = spongy_scroll_view_new ();

  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (s), child);
  gtk_widget_set_vexpand (s, TRUE);
  return s;
}

static void
clear (GtkWidget *container)
{
  GtkWidget *child;

  if (GTK_IS_BOX (container))
    while ((child = gtk_widget_get_first_child (container)))
      gtk_box_remove (GTK_BOX (container), child);
  else if (GTK_IS_FLOW_BOX (container))
    gtk_flow_box_remove_all (GTK_FLOW_BOX (container));
}

static void
toast (Win *self, const char *text, gboolean long_)
{
  neo_snackbar_show (NEO_SNACKBAR (self->snackbar), text, NULL, NULL, NULL,
                     long_ ? NEO_SNACKBAR_LONG : NEO_SNACKBAR_SHORT);
}

static void
toastf (Win *self, const char *key, const char *arg)
{
  g_autofree char *text = g_strdup_printf (T (self, key), arg);

  toast (self, text, FALSE);
}

/* a call's error, told in a popup (the snackbar tells only what worked), else FALSE */
static gboolean
failed (Win *self, const GError *error)
{
  if (!error)
    return FALSE;
  gboolean away = g_error_matches (error, G_DBUS_ERROR, G_DBUS_ERROR_SERVICE_UNKNOWN) ||
                  g_error_matches (error, G_DBUS_ERROR, G_DBUS_ERROR_NO_REPLY);
  neo_dialog_alert (self->snackbar, T (self, away ? "errors.service" : "errors.failed"), error->message);
  return TRUE;
}

static char *
json_text (JsonNode *node)
{
  return json_to_string (node, FALSE);
}

/* --- the name dialog */

typedef struct {
  Win          *self;
  GtkWidget    *entry;
  NameDone      done;
  gpointer      data;
  GDestroyNotify free;
} NameAsk;

static void
name_answered (NeoDialog *dialog, int response, gpointer user_data)
{
  NameAsk *ask = user_data;
  g_autofree char *text = g_strstrip (g_strdup (gtk_editable_get_text (GTK_EDITABLE (ask->entry))));

  if (response == NEO_RESPONSE_OK && *text)
    ask->done (ask->self, text, ask->data);
  if (ask->free)
    ask->free (ask->data);
  g_free (ask);
}

static void
ask_name (Win *self, const char *title, const char *hint, const char *initial, NameDone done, gpointer data,
          GDestroyNotify free_data)
{
  NeoDialog *dialog = neo_dialog_new (title);
  NameAsk *ask = g_new0 (NameAsk, 1);

  ask->self = self;
  ask->done = done;
  ask->data = data;
  ask->free = free_data;
  ask->entry = gtk_entry_new ();
  gtk_widget_add_css_class (ask->entry, "neo-field");
  gtk_entry_set_placeholder_text (GTK_ENTRY (ask->entry), hint);
  if (initial)
    gtk_editable_set_text (GTK_EDITABLE (ask->entry), initial);
  neo_dialog_set_content (dialog, ask->entry);
  neo_dialog_add_button (dialog, T (self, "name.cancel"), NEO_RESPONSE_CANCEL);
  neo_dialog_add_button (dialog, T (self, "name.ok"), NEO_RESPONSE_OK);
  g_signal_connect (dialog, "response", G_CALLBACK (name_answered), ask);
  neo_dialog_present (dialog, GTK_WIDGET (self->win));
}

/* "Delete …?": the question, Cancel and Delete */
static void
ask_delete (Win *self, const char *question, const char *name, GCallback answered, gpointer data)
{
  g_autofree char *title = g_strdup_printf (T (self, question), name);
  NeoDialog *dialog = neo_dialog_new (title);

  g_object_set_data (G_OBJECT (dialog), "nr-win", self);
  neo_dialog_add_button (dialog, T (self, "remote.cancel"), NEO_RESPONSE_CANCEL);
  neo_dialog_add_button (dialog, T (self, "remote.delete"), NEO_RESPONSE_OK);
  g_signal_connect (dialog, "response", answered, data);
  neo_dialog_present (dialog, GTK_WIDGET (self->win));
}

/* --- home: the remotes and the macros */

static void
on_remote_row (GtkWidget *row_widget, gpointer data)
{
  open_remote (data, name_of (row_widget));
}

static void
macro_ran (JsonNode *result, const GError *error, gpointer data)
{
  Win *self = data;

  if (!failed (self, error))
    toastf (self, "home.macro_done", json_object_get_string_member (json_node_get_object (result), "macro"));
}

static void
on_macro_row (GtkWidget *row_widget, gpointer data)
{
  nr_ir_call ("RunMacro", g_variant_new ("(s)", name_of (row_widget)), macro_ran, data);
}

static void
macro_deleted (JsonNode *result, const GError *error, gpointer data)
{
  Win *self = data;

  if (failed (self, error))
    return;
  toastf (self, "home.macro_deleted", json_object_get_string_member (json_node_get_object (result), "deleted"));
  home_fill (self);
}

static void
macro_delete_answered (NeoDialog *dialog, int response, gpointer data)
{
  Win *self = g_object_get_data (G_OBJECT (dialog), "nr-win");

  if (response == NEO_RESPONSE_OK)
    nr_ir_call ("DeleteMacro", g_variant_new ("(s)", (char *) data), macro_deleted, self);
  g_free (data);
}

static void
on_macro_long (GtkGestureLongPress *gesture, double x, double y, gpointer data)
{
  GtkWidget *row_widget = gtk_event_controller_get_widget (GTK_EVENT_CONTROLLER (gesture));

  /* the list's own click is off: the macro does not run */
  gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
  ask_delete (data, "home.delete_macro", name_of (row_widget), G_CALLBACK (macro_delete_answered),
              g_strdup (name_of (row_widget)));
}

static void
macros_got (JsonNode *result, const GError *error, gpointer data)
{
  Win *self = data;
  JsonObject *macros;
  g_autoptr(GList) names = NULL;
  GtkWidget *group;

  if (failed (self, error))
    return;
  macros = json_node_get_object (result);
  names = json_object_get_members (macros);
  if (!names)
    return;
  group = neo_group_new (self->home_box, T (self, "home.macros"));
  for (GList *l = names; l; l = l->next)
    {
      g_autofree char *sub = g_strdup_printf (T (self, "home.steps"),
                                              json_array_get_length (json_object_get_array_member (macros, l->data)));
      GtkWidget *r = row (group, "icons.macro", "green", l->data, sub, l->data, on_macro_row, self);
      GtkGesture *lp = gtk_gesture_long_press_new ();

      g_signal_connect (lp, "pressed", G_CALLBACK (on_macro_long), self);
      gtk_widget_add_controller (r, GTK_EVENT_CONTROLLER (lp));
    }
}

static void
remotes_got (JsonNode *result, const GError *error, gpointer data)
{
  Win *self = data;
  JsonArray *remotes;
  GtkWidget *group;

  clear (self->home_box);
  if (failed (self, error))
    return;
  remotes = json_node_get_array (result);
  if (json_array_get_length (remotes) == 0)
    gtk_box_append (GTK_BOX (self->home_box),
                    neo_empty_new (T (self, "icons.remote"), T (self, "home.no_remotes"), NULL, NULL, NULL));
  else
    {
      group = neo_group_new (self->home_box, T (self, "home.remotes"));
      for (guint i = 0; i < json_array_get_length (remotes); i++)
        {
          JsonObject *r = json_array_get_object_element (remotes, i);
          const char *name = json_object_get_string_member (r, "remote");
          g_autofree char *sub = NULL;

          if (json_object_has_member (r, "buttons"))
            sub = g_strdup_printf (T (self, "home.buttons"),
                                   json_array_get_length (json_object_get_array_member (r, "buttons")));
          row (group, "icons.remote", "blue", name, sub, name, on_remote_row, self);
        }
    }
  nr_ir_call ("Macros", NULL, macros_got, self);
}

static void
home_fill (Win *self)
{
  nr_ir_call ("Remotes", NULL, remotes_got, self);
}

/* --- a remote: its buttons */

static gboolean
is_power (const char *name)
{
  g_autofree char *low = g_ascii_strdown (name, -1);

  return strstr (low, "power") != NULL;
}

static void
pressed_done (JsonNode *result, const GError *error, gpointer data)
{
  Win *self = data;

  if (!failed (self, error) && !self->recording)
    toastf (self, "remote.sent", json_object_get_string_member (json_node_get_object (result), "button"));
}

static void
record_toast (Win *self)
{
  g_autofree char *text = g_strdup_printf (T (self, "remote.record_step"), json_array_get_length (self->steps));

  toast (self, text, FALSE);
}

static void
on_key (GtkWidget *key, gpointer data)
{
  Win *self = data;
  const char *button = name_of (key);

  nr_ir_call ("Press", g_variant_new ("(ssi)", self->remote, button, 1), pressed_done, self);
  if (self->recording)
    {
      JsonObject *step = json_object_new ();

      json_object_set_string_member (step, "remote", self->remote);
      json_object_set_string_member (step, "button", button);
      json_array_add_object_element (self->steps, step);
      record_toast (self);
    }
}

static void
button_deleted (JsonNode *result, const GError *error, gpointer data)
{
  Win *self = data;

  if (!failed (self, error))
    open_remote (self, self->remote);
}

static void
key_answered (NeoDialog *dialog, int response, gpointer data)
{
  Win *self = g_object_get_data (G_OBJECT (dialog), "nr-win");

  if (response == NEO_RESPONSE_OK)
    nr_ir_call ("DeleteButton", g_variant_new ("(ss)", self->remote, (char *) data), button_deleted, self);
  g_free (data);
}

static void
on_key_long (GtkWidget *key, gpointer data)
{
  ask_delete (data, "remote.delete_button", name_of (key), G_CALLBACK (key_answered), g_strdup (name_of (key)));
}

static GtkWidget *
key_new (Win *self, const char *name)
{
  GtkWidget *text = gtk_label_new (name);
  GtkWidget *key = neo_pressable_new (text);

  gtk_label_set_wrap (GTK_LABEL (text), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (text), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_lines (GTK_LABEL (text), 2);
  gtk_label_set_ellipsize (GTK_LABEL (text), PANGO_ELLIPSIZE_END);
  gtk_label_set_justify (GTK_LABEL (text), GTK_JUSTIFY_CENTER);
  gtk_widget_add_css_class (text, "neo-row-title");
  if (is_power (name))
    gtk_widget_add_css_class (text, "neo-danger");
  gtk_widget_add_css_class (key, "neo-card");
  gtk_widget_add_css_class (key, "nr-key");
  neo_pressable_set_ripple (NEO_PRESSABLE (key), NEO_RIPPLE_BOUNDED, 18);
  set_name_of (key, name);
  g_signal_connect (key, "clicked", G_CALLBACK (on_key), self);
  g_signal_connect (key, "long-pressed", G_CALLBACK (on_key_long), self);
  return key;
}

static void
remote_got (JsonNode *result, const GError *error, gpointer data)
{
  Win *self = data;
  JsonArray *remotes;
  JsonArray *buttons = NULL;

  clear (self->grid);
  if (failed (self, error))
    return;
  remotes = json_node_get_array (result);
  for (guint i = 0; i < json_array_get_length (remotes); i++)
    {
      JsonObject *r = json_array_get_object_element (remotes, i);

      if (g_strcmp0 (json_object_get_string_member (r, "remote"), self->remote) == 0 &&
          json_object_has_member (r, "buttons"))
        buttons = json_object_get_array_member (r, "buttons");
    }
  gtk_widget_set_visible (self->remote_empty, !buttons || json_array_get_length (buttons) == 0);
  for (guint i = 0; buttons && i < json_array_get_length (buttons); i++)
    gtk_flow_box_append (GTK_FLOW_BOX (self->grid), key_new (self, json_array_get_string_element (buttons, i)));
}

static void
open_remote (Win *self, const char *name)
{
  g_autofree char *keep = g_strdup (name);   /* `name` may be self->remote itself */

  g_free (self->remote);
  self->remote = g_steal_pointer (&keep);
  show_page (self, "remote");
  nr_ir_call ("Remotes", NULL, remote_got, self);
}

/* the new-button dialog */

static GtkWidget *
form_entry (GtkWidget *form, const char *hint)
{
  GtkWidget *entry = gtk_entry_new ();

  gtk_widget_add_css_class (entry, "neo-field");
  gtk_entry_set_placeholder_text (GTK_ENTRY (entry), hint);
  gtk_box_append (GTK_BOX (form), entry);
  return entry;
}

static const char *
entry_text (GtkWidget *form, const char *key)
{
  return gtk_editable_get_text (GTK_EDITABLE (g_object_get_data (G_OBJECT (form), key)));
}

static void
button_saved (JsonNode *result, const GError *error, gpointer data)
{
  Win *self = data;

  if (!failed (self, error))
    open_remote (self, self->remote);
}

static void
button_answered (NeoDialog *dialog, int response, gpointer data)
{
  Win *self = g_object_get_data (G_OBJECT (dialog), "nr-win");
  GtkWidget *form = data;
  g_autoptr(JsonNode) node = NULL;
  g_autofree char *text = NULL;
  JsonObject *b;
  const char *protocol;

  if (response != NEO_RESPONSE_OK)
    return;
  b = json_object_new ();
  json_object_set_string_member (b, "name", entry_text (form, "name"));
  protocol = entry_text (form, "protocol");
  if (*protocol)
    {
      json_object_set_string_member (b, "type", "parsed");
      json_object_set_string_member (b, "protocol", protocol);
      json_object_set_int_member (b, "address", g_ascii_strtoll (entry_text (form, "address"), NULL, 0));
      json_object_set_int_member (b, "command", g_ascii_strtoll (entry_text (form, "command"), NULL, 0));
    }
  else
    {
      g_auto(GStrv) values = g_strsplit_set (entry_text (form, "raw"), " ,\t", -1);
      JsonArray *raw = json_array_new ();

      for (guint i = 0; values[i]; i++)
        if (*values[i])
          json_array_add_int_element (raw, g_ascii_strtoll (values[i], NULL, 10));
      json_object_set_string_member (b, "type", "raw");
      json_object_set_int_member (b, "frequency", g_ascii_strtoll (entry_text (form, "frequency"), NULL, 10));
      json_object_set_array_member (b, "data", raw);
    }
  node = json_node_init_object (json_node_alloc (), b);
  json_object_unref (b);
  text = json_text (node);
  nr_ir_call ("SetButton", g_variant_new ("(ss)", self->remote, text), button_saved, self);
}

static void
on_add_button (GtkWidget *button, gpointer data)
{
  Win *self = data;
  NeoDialog *dialog = neo_dialog_new (T (self, "button.title"));
  GtkWidget *form = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8), *scroll = gtk_scrolled_window_new ();
  const char *keys[] = { "name", "protocol", "address", "command", "frequency", "raw" };

  for (guint i = 0; i < G_N_ELEMENTS (keys); i++)
    {
      g_autofree char *hint_key = g_strconcat ("button.", keys[i], NULL);

      if (g_str_equal (keys[i], "frequency"))
        {
          GtkWidget *or_raw = gtk_label_new (T (self, "button.or_raw"));

          gtk_label_set_xalign (GTK_LABEL (or_raw), 0);
          gtk_label_set_wrap (GTK_LABEL (or_raw), TRUE);
          gtk_widget_add_css_class (or_raw, "neo-row-sub");
          gtk_widget_set_margin_top (or_raw, 8);
          gtk_box_append (GTK_BOX (form), or_raw);
        }
      g_object_set_data (G_OBJECT (form), keys[i], form_entry (form, T (self, hint_key)));
    }
  /* over the keyboard the form scrolls */
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_propagate_natural_height (GTK_SCROLLED_WINDOW (scroll), TRUE);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scroll), form);
  gtk_widget_set_vexpand (scroll, TRUE);
  neo_dialog_set_content (dialog, scroll);
  g_object_set_data (G_OBJECT (dialog), "nr-win", self);
  neo_dialog_add_button (dialog, T (self, "button.cancel"), NEO_RESPONSE_CANCEL);
  neo_dialog_add_button (dialog, T (self, "button.ok"), NEO_RESPONSE_OK);
  g_signal_connect (dialog, "response", G_CALLBACK (button_answered), form);
  neo_dialog_present (dialog, GTK_WIDGET (self->win));
}

/* recording a macro */

static void
macro_saved (JsonNode *result, const GError *error, gpointer data)
{
  Win *self = data;

  if (!failed (self, error))
    toastf (self, "home.macro_done", json_object_get_string_member (json_node_get_object (result), "macro"));
}

static void
macro_named (Win *self, const char *name, gpointer data)
{
  JsonArray *steps = data;
  g_autoptr(JsonNode) node = json_node_init_array (json_node_alloc (), steps);
  g_autofree char *text = json_text (node);

  nr_ir_call ("SaveMacro", g_variant_new ("(ss)", name, text), macro_saved, self);
}

static void
set_recording (Win *self, gboolean on)
{
  self->recording = on;
  for (guint i = 0; i < G_N_ELEMENTS (self->record_btns); i++)
    {
      GtkWidget *button = self->record_btns[i];

      neo_fab_set_icon (NEO_PRESSABLE (button), T (self, on ? "icons.stop" : "icons.record"));
      gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                      T (self, on ? "remote.record_stop" : "remote.record"), -1);
      if (on)
        gtk_widget_add_css_class (button, "neo-danger");
      else
        gtk_widget_remove_css_class (button, "neo-danger");
      gtk_widget_set_visible (self->wait_btns[i], on);
    }
  gtk_widget_set_visible (self->record_btns[0], on);   /* home's: only to stop */
}

static void
on_record (GtkWidget *button, gpointer data)
{
  Win *self = data;

  if (!self->recording)
    {
      g_clear_pointer (&self->steps, json_array_unref);
      self->steps = json_array_new ();
      set_recording (self, TRUE);
      toast (self, T (self, "remote.record_on"), TRUE);
      return;
    }
  set_recording (self, FALSE);
  if (json_array_get_length (self->steps) == 0)
    {
      toast (self, T (self, "remote.record_empty"), FALSE);
      return;
    }
  ask_name (self, T (self, "name.title"), T (self, "name.macro_hint"), NULL, macro_named,
            json_array_ref (self->steps), (GDestroyNotify) json_array_unref);
}

static void
on_wait (GtkWidget *button, gpointer data)
{
  Win *self = data;
  JsonObject *step = json_object_new ();

  json_object_set_double_member (step, "wait", conf_double (self, "macro_wait_s"));
  json_array_add_object_element (self->steps, step);
  record_toast (self);
}

/* deleting a remote */

static void
remote_deleted (JsonNode *result, const GError *error, gpointer data)
{
  Win *self = data;

  if (!failed (self, error))
    show_page (self, "home");
}

static void
remote_delete_answered (NeoDialog *dialog, int response, gpointer data)
{
  Win *self = data;

  if (response == NEO_RESPONSE_OK)
    nr_ir_call ("DeleteRemote", g_variant_new ("(s)", self->remote), remote_deleted, self);
}

static void
on_delete (GtkWidget *button, gpointer data)
{
  Win *self = data;

  ask_delete (self, "remote.delete_remote", self->remote, G_CALLBACK (remote_delete_answered), self);
}

/* --- the scan by brand */

static void scan_state (JsonNode *result, const GError *error, gpointer data);

static void
answers_sensitive (Win *self, gboolean on)
{
  gtk_widget_set_sensitive (self->yes_btn, on);
  gtk_widget_set_sensitive (self->next_btn, on);
  gtk_widget_set_sensitive (self->resend_btn, on);
}

static void
scan_tell (Win *self, const char *key)
{
  gtk_label_set_text (GTK_LABEL (neo_row_get_title (self->scan_row)), T (self, key));
}

static void
scan_timers_stop (Win *self)
{
  g_clear_handle_id (&self->settle_id, g_source_remove);
  g_clear_handle_id (&self->resend_id, g_source_remove);
}

static gboolean
on_settled (gpointer data)
{
  Win *self = data;

  self->settle_id = 0;
  answers_sensitive (self, TRUE);
  scan_tell (self, "scan.question");
  return G_SOURCE_REMOVE;
}

static void
resend_ignored (JsonNode *result, const GError *error, gpointer data)
{
}

static gboolean
on_resend_due (gpointer data)
{
  Win *self = data;

  if (self->scan_id)
    nr_ir_call ("ScanResend", g_variant_new ("(s)", self->scan_id), resend_ignored, NULL);
  return G_SOURCE_CONTINUE;
}

static void
scan_saved (JsonNode *result, const GError *error, gpointer data)
{
  Win *self = data;
  const char *saved;

  if (failed (self, error))
    {
      answers_sensitive (self, TRUE);
      return;
    }
  saved = json_object_get_string_member (json_node_get_object (result), "saved");
  g_clear_pointer (&self->scan_id, g_free);
  toastf (self, "scan.saved", saved);
  open_remote (self, saved);
}

static void
scan_named (Win *self, const char *name, gpointer data)
{
  if (self->scan_id)
    nr_ir_call ("ScanHit", g_variant_new ("(ss)", self->scan_id, name), scan_saved, self);
}

static void
on_yes (GtkWidget *button, gpointer data)
{
  Win *self = data;

  scan_timers_stop (self);
  ask_name (self, T (self, "name.title"), T (self, "name.remote_hint"), self->scan_brand, scan_named, NULL, NULL);
}

static void
scan_send (Win *self, const char *method)
{
  scan_timers_stop (self);
  answers_sensitive (self, FALSE);
  scan_tell (self, "scan.wait");
  nr_ir_call (method, g_variant_new ("(s)", self->scan_id), scan_state, self);
}

static void
on_next (GtkWidget *button, gpointer data)
{
  scan_send (data, "ScanNext");
}

static void
on_resend (GtkWidget *button, gpointer data)
{
  scan_send (data, "ScanResend");
}

static void
scan_state (JsonNode *result, const GError *error, gpointer data)
{
  Win *self = data;
  JsonObject *s;
  g_autofree char *count = NULL;
  double resend_s;

  if (failed (self, error))
    {
      answers_sensitive (self, TRUE);
      return;
    }
  s = json_node_get_object (result);
  if (json_object_get_boolean_member (s, "done"))
    {
      neo_row_set_sub (self->scan_row, NULL);
      scan_tell (self, "scan.none");
      answers_sensitive (self, FALSE);
      return;
    }
  count = g_strdup_printf (T (self, "scan.count"), (int) json_object_get_int_member (s, "index"),
                           (int) json_object_get_int_member (s, "total"));
  neo_row_set_sub (self->scan_row, count);
  /* the timing is minerva-ir's ([scan] settle_s, resend_s), handed over with every step */
  self->settle_id = g_timeout_add ((guint) (json_object_get_double_member (s, "settle_s") * 1000), on_settled, self);
  resend_s = json_object_get_double_member (s, "resend_s");
  if (resend_s > 0)
    self->resend_id = g_timeout_add ((guint) (resend_s * 1000), on_resend_due, self);
}

static void
scan_started (JsonNode *result, const GError *error, gpointer data)
{
  Win *self = data;

  if (failed (self, error))
    return;
  g_free (self->scan_id);
  self->scan_id = g_strdup (json_object_get_string_member (json_node_get_object (result), "scan"));
  show_page (self, "scan");
  scan_send (self, "ScanNext");
}

static void
on_brand (GtkWidget *row_widget, gpointer data)
{
  Win *self = data;

  g_free (self->scan_brand);
  self->scan_brand = g_strdup (name_of (row_widget));
  nr_ir_call ("ScanStart", g_variant_new ("(ss)", self->scan_brand, ""), scan_started, self);
}

/* the brands are rows once; typing only shows and hides them */
static gboolean
brand_shown (GtkListBoxRow *row_widget, gpointer data)
{
  Win *self = data;
  g_autofree char *needle = g_utf8_casefold (gtk_editable_get_text (GTK_EDITABLE (self->brand_entry)), -1);
  gboolean shown = strstr (g_object_get_data (G_OBJECT (row_widget), "nr-folded"), needle) != NULL;

  if (shown)
    self->brands_shown++;
  return shown;
}

static void
brands_filter (Win *self)
{
  self->brands_shown = 0;
  gtk_list_box_invalidate_filter (GTK_LIST_BOX (self->brand_group));
  gtk_widget_set_visible (self->brand_group, self->brands_shown > 0);
  gtk_widget_set_visible (self->brand_none, self->brands_shown == 0);
}

static void
on_brand_filter (GtkEditable *entry, gpointer data)
{
  Win *self = data;

  if (self->brand_group)
    brands_filter (self);
}

static void
brands_got (JsonNode *result, const GError *error, gpointer data)
{
  Win *self = data;
  JsonArray *list;

  if (failed (self, error))
    return;
  list = json_node_get_array (result);
  clear (self->brand_list);
  self->brand_group = neo_group_new (self->brand_list, NULL);
  self->brand_none = neo_empty_new (T (self, "icons.search"), T (self, "brands.none"), NULL, NULL, NULL);
  gtk_box_append (GTK_BOX (self->brand_list), self->brand_none);
  for (guint i = 0; i < json_array_get_length (list); i++)
    {
      const char *brand = json_array_get_string_element (list, i);
      g_autofree char *title = g_strdelimit (g_strdup (brand), "_", ' ');
      GtkWidget *r = row (self->brand_group, NULL, NULL, title, NULL, brand, on_brand, self);

      g_object_set_data_full (G_OBJECT (r), "nr-folded", g_utf8_casefold (brand, -1), g_free);
    }
  gtk_list_box_set_filter_func (GTK_LIST_BOX (self->brand_group), brand_shown, self, NULL);
  brands_filter (self);
}

/* --- the database search */

static void
imported (JsonNode *result, const GError *error, gpointer data)
{
  Win *self = data;
  const char *name;

  if (failed (self, error))
    return;
  name = json_object_get_string_member (json_node_get_object (result), "remote");
  toastf (self, "search.imported", name);
  open_remote (self, name);
}

static void
import_named (Win *self, const char *name, gpointer data)
{
  nr_ir_call ("Import", g_variant_new ("(ss)", (char *) data, name), imported, self);
}

static void
on_result (GtkWidget *row_widget, gpointer data)
{
  Win *self = data;
  g_autofree char *base = g_path_get_basename (name_of (row_widget));
  char *dot = strrchr (base, '.');

  if (dot)
    *dot = '\0';
  ask_name (self, T (self, "name.title"), T (self, "name.remote_hint"), base, import_named,
            g_strdup (name_of (row_widget)), g_free);
}

static void
search_got (JsonNode *result, const GError *error, gpointer data)
{
  Win *self = data;
  JsonArray *list;
  GtkWidget *group;

  clear (self->search_list);
  if (failed (self, error))
    return;
  list = json_node_get_array (result);
  if (json_array_get_length (list) == 0)
    {
      gtk_box_append (GTK_BOX (self->search_list),
                      neo_empty_new (T (self, "icons.search"), T (self, "search.none"), NULL, NULL, NULL));
      return;
    }
  group = neo_group_new (self->search_list, NULL);
  for (guint i = 0; i < json_array_get_length (list); i++)
    {
      const char *path = json_array_get_string_element (list, i);
      g_autofree char *base = g_path_get_basename (path);
      g_autofree char *dir = g_path_get_dirname (path);

      row (group, NULL, NULL, base, dir, path, on_result, self);
    }
}

static void
on_search (GtkText *entry, gpointer data)
{
  const char *query = gtk_editable_get_text (GTK_EDITABLE (entry));

  if (*query)
    nr_ir_call ("Search", g_variant_new ("(ss)", query, ""), search_got, data);
}

/* --- adding a remote */

static void
remote_created (JsonNode *result, const GError *error, gpointer data)
{
  Win *self = data;

  if (!failed (self, error))
    open_remote (self, json_object_get_string_member (json_node_get_object (result), "remote"));
}

static void
empty_named (Win *self, const char *name, gpointer data)
{
  nr_ir_call ("NewRemote", g_variant_new ("(s)", name), remote_created, self);
}

enum { ADD_SCAN = 10, ADD_DB, ADD_EMPTY };

static void
add_answered (NeoDialog *dialog, int response, gpointer data)
{
  Win *self = data;

  if (response == ADD_SCAN)
    show_page (self, "brands");
  else if (response == ADD_DB)
    show_page (self, "search");
  else if (response == ADD_EMPTY)
    ask_name (self, T (self, "name.title"), T (self, "name.remote_hint"), NULL, empty_named, NULL, NULL);
}

static void
on_way (GtkWidget *row_widget, gpointer dialog)
{
  neo_dialog_respond (dialog, GPOINTER_TO_INT (g_object_get_data (G_OBJECT (row_widget), "nr-way")));
}

static void
on_add (GtkWidget *button, gpointer data)
{
  static const struct { const char *title, *icon, *color; int way; } ways[] = {
    { "add.scan", "icons.scan", "blue", ADD_SCAN },
    { "add.db", "icons.search", "green", ADD_DB },
    { "add.empty", "icons.empty", "orange", ADD_EMPTY },
  };
  Win *self = data;
  NeoDialog *dialog = neo_dialog_new (T (self, "add.title"));
  GtkWidget *list = neo_dialog_add_list (dialog);

  for (guint i = 0; i < G_N_ELEMENTS (ways); i++)
    {
      GtkWidget *r = neo_row_new (list, T (self, ways[i].icon), ways[i].color, T (self, ways[i].title), NULL);

      g_object_set_data (G_OBJECT (r), "nr-way", GINT_TO_POINTER (ways[i].way));
      neo_row_on_activate (r, on_way, dialog);
    }
  neo_dialog_add_button (dialog, T (self, "add.cancel"), NEO_RESPONSE_CANCEL);
  g_signal_connect (dialog, "response", G_CALLBACK (add_answered), self);
  neo_dialog_present (dialog, GTK_WIDGET (self->win));
}

/* --- the pages */

static void
show_page (Win *self, const char *page)
{
  if (!g_str_equal (page, "scan"))
    scan_timers_stop (self);
  g_free (self->page);
  self->page = g_strdup (page);
  gtk_stack_set_visible_child_name (GTK_STACK (self->stack), page);
  if (g_str_equal (page, "home"))
    home_fill (self);
  else if (g_str_equal (page, "remote"))
    neo_page_set_title (self->remote_page, self->remote);
  else if (g_str_equal (page, "brands"))
    nr_ir_call ("Brands", g_variant_new ("(s)", ""), brands_got, self);
  else if (g_str_equal (page, "scan"))
    {
      neo_page_set_title (self->scan_page, self->scan_brand);
      neo_row_set_sub (self->scan_row, NULL);
      answers_sensitive (self, FALSE);
    }
  else if (g_str_equal (page, "search"))
    gtk_widget_grab_focus (self->search_entry);
}

static void
on_back (GtkWidget *button, gpointer data)
{
  Win *self = data;

  if (g_strcmp0 (self->page, "scan") == 0)
    {
      g_clear_pointer (&self->scan_id, g_free);
      show_page (self, "brands");
    }
  else
    show_page (self, "home");
}

static void
bar_button (Win *self, GtkWidget *header, const char *icon, const char *name, GCallback cb)
{
  GtkWidget *b = neo_icon_button_new (T (self, icon));

  gtk_accessible_update_property (GTK_ACCESSIBLE (b), GTK_ACCESSIBLE_PROPERTY_LABEL, T (self, name), -1);
  g_signal_connect (b, "clicked", cb, self);
  gtk_box_append (GTK_BOX (header), b);
}

/* the macro's buttons in a bar: a pause and record, or stop */
static void
add_recorder (Win *self, GtkWidget *header, guint i)
{
  self->wait_btns[i] = neo_text_button_new (T (self, "remote.record_wait"));
  g_signal_connect (self->wait_btns[i], "clicked", G_CALLBACK (on_wait), self);
  gtk_box_append (GTK_BOX (header), self->wait_btns[i]);
  self->record_btns[i] = neo_icon_button_new (T (self, "icons.record"));
  g_signal_connect (self->record_btns[i], "clicked", G_CALLBACK (on_record), self);
  gtk_box_append (GTK_BOX (header), self->record_btns[i]);
}

static GtkWidget *
column_new (void)
{
  GtkWidget *column = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);

  gtk_widget_add_css_class (column, "neo-column");
  return column;
}

static GtkWidget *
home_page (Win *self)
{
  GtkWidget *overlay = gtk_overlay_new (), *page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *header = neo_header_new (T (self, "app.name"), TRUE);
  GtkWidget *add = neo_main_button_new (T (self, "icons.add"), T (self, "add.title"));

  add_recorder (self, header, 0);
  self->home_box = column_new ();
  gtk_widget_set_margin_bottom (self->home_box, NEO_MAIN_BUTTON_SPACE);
  gtk_box_append (GTK_BOX (page), header);
  gtk_box_append (GTK_BOX (page), scroller (self->home_box));
  g_signal_connect (add, "clicked", G_CALLBACK (on_add), self);
  gtk_overlay_set_child (GTK_OVERLAY (overlay), page);
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), add);
  return overlay;
}

static GtkWidget *
remote_page (Win *self)
{
  GtkWidget *content, *header;
  guint columns = (guint) conf_double (self, "grid_columns");

  self->remote_page = neo_page_new ("", G_CALLBACK (on_back), self, &content);
  header = neo_page_get_header (self->remote_page);
  add_recorder (self, header, 1);
  bar_button (self, header, "icons.delete", "remote.delete", G_CALLBACK (on_delete));
  bar_button (self, header, "icons.add", "button.title", G_CALLBACK (on_add_button));
  self->remote_empty = neo_empty_new (T (self, "icons.keys"), T (self, "remote.empty"), NULL, NULL, NULL);
  self->grid = gtk_flow_box_new ();
  gtk_flow_box_set_selection_mode (GTK_FLOW_BOX (self->grid), GTK_SELECTION_NONE);
  gtk_flow_box_set_homogeneous (GTK_FLOW_BOX (self->grid), TRUE);
  gtk_flow_box_set_min_children_per_line (GTK_FLOW_BOX (self->grid), columns);
  gtk_flow_box_set_max_children_per_line (GTK_FLOW_BOX (self->grid), columns);
  gtk_widget_add_css_class (self->grid, "nr-grid");
  gtk_box_append (GTK_BOX (content), self->remote_empty);
  gtk_box_append (GTK_BOX (content), self->grid);
  return self->remote_page;
}

static GtkWidget *
answer_button (const char *text, gboolean main_action, GCallback cb, Win *self)
{
  GtkWidget *b = neo_button_new (text, main_action);

  g_signal_connect (b, "clicked", cb, self);
  return b;
}

static GtkWidget *
scan_page (Win *self)
{
  GtkWidget *content, *answers = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12), *note;

  self->scan_page = neo_page_new ("", G_CALLBACK (on_back), self, &content);
  self->scan_row = neo_row_new (neo_group_new (content, NULL), T (self, "icons.remote"), "blue", "", NULL);
  note = gtk_label_new (T (self, "scan.point"));
  gtk_label_set_xalign (GTK_LABEL (note), 0);
  gtk_label_set_wrap (GTK_LABEL (note), TRUE);
  gtk_widget_add_css_class (note, "neo-note");
  gtk_box_append (GTK_BOX (content), note);
  gtk_widget_add_css_class (answers, "nr-answers");
  self->yes_btn = answer_button (T (self, "scan.yes"), TRUE, G_CALLBACK (on_yes), self);
  self->next_btn = answer_button (T (self, "scan.next"), FALSE, G_CALLBACK (on_next), self);
  self->resend_btn = answer_button (T (self, "scan.resend"), FALSE, G_CALLBACK (on_resend), self);
  gtk_box_append (GTK_BOX (answers), self->yes_btn);
  gtk_box_append (GTK_BOX (answers), self->next_btn);
  gtk_box_append (GTK_BOX (answers), self->resend_btn);
  gtk_box_append (GTK_BOX (content), answers);
  return self->scan_page;
}

/* a page that is a search: its field in the bar's place, what it finds under it */
static GtkWidget *
search_page (Win *self, const char *hint, GtkWidget **entry, GtkWidget **list)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);

  *list = column_new ();
  gtk_box_append (GTK_BOX (box), neo_search_new (T (self, hint), G_CALLBACK (on_back), self, entry));
  gtk_box_append (GTK_BOX (box), scroller (*list));
  return box;
}

static void
win_free (Win *self)
{
  scan_timers_stop (self);
  g_free (self->page);
  g_free (self->remote);
  g_free (self->scan_id);
  g_free (self->scan_brand);
  g_clear_pointer (&self->steps, json_array_unref);
  g_free (self);
}

GtkWidget *
nr_window_new (GtkApplication *app, JsonObject *ui)
{
  Win *self = g_new0 (Win, 1);
  GtkWidget *window = neo_window_new (app);
  GtkStack *stack;
  GtkOverlay *overlay;

  self->ui = ui;
  self->win = GTK_WINDOW (window);
  g_object_set_data_full (G_OBJECT (window), "nr-win", self, (GDestroyNotify) win_free);

  self->stack = gtk_stack_new ();
  stack = GTK_STACK (self->stack);
  gtk_stack_add_named (stack, home_page (self), "home");
  gtk_stack_add_named (stack, remote_page (self), "remote");
  gtk_stack_add_named (stack, search_page (self, "brands.filter", &self->brand_entry, &self->brand_list), "brands");
  g_signal_connect (self->brand_entry, "changed", G_CALLBACK (on_brand_filter), self);
  gtk_stack_add_named (stack, scan_page (self), "scan");
  gtk_stack_add_named (stack, search_page (self, "search.title", &self->search_entry, &self->search_list), "search");
  g_signal_connect (self->search_entry, "activate", G_CALLBACK (on_search), self);
  gtk_box_append (GTK_BOX (self->search_list),
                  neo_empty_new (T (self, "icons.search"), T (self, "search.hint"), NULL, NULL, NULL));

  self->snackbar = neo_snackbar_new ();
  neo_window_set_content (self->win, self->stack);
  overlay = neo_window_get_overlay (self->stack);
  if (overlay)
    gtk_overlay_add_overlay (overlay, self->snackbar);
  set_recording (self, FALSE);
  show_page (self, "home");
  return window;
}
