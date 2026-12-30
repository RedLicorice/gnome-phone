/* «Behind the scenes» (msg-backstage.h). */
#include "msg-backstage.h"

#include <glib/gi18n.h>
#include <json-glib/json-glib.h>
#include <neo.h>

#define CHAT_NAME  "org.minerva.Chat1"
#define CHAT_PATH  "/org/minerva/Chat1"
#define CHAT_IFACE "org.minerva.Chat1"
#define PAGE_TURNS 80          /* the newest turns the list shows */
#define CALL_MS    20000       /* one call to the chat bridge (it asks the harness) */
#define FLASH_MS   900         /* a row that changed glows this long */
#define REVEAL_MS  280         /* a new row slides in */

struct _MsgBackstage {
  GtkWidget parent;
  char *destination;
  char *turn;                  /* NULL: the list; else this turn whole */
  GDBusConnection *bus;
  GCancellable *cancel;
  guint signal;

  GtkWidget *page, *content;
  GtkWidget *list, *empty;     /* the list's alone */
  GHashTable *rows;            /* turn -> its GtkRevealer in the list */
};

G_DEFINE_FINAL_TYPE (MsgBackstage, msg_backstage, GTK_TYPE_WIDGET)

enum { CLOSED, OPEN_TURN, N_SIGNALS };
static guint signals[N_SIGNALS];

/* --- what a turn says */

/* who played it, from its source ("event:pim.calendar", "wake:task-7", "agent:agent/pc-x.build") or its work
 * ("reflect", "consolidate:<chat>", "task:<id>", a role of the brain): the owner's words for it */
static const char *
kind_label (const char *kind)
{
  static const struct { const char *kind, *label; } kinds[] = {
    { "event", N_("Event") }, { "wake", N_("Wake-up") }, { "agent", N_("PC agent") }, { "group", N_("Group") },
    { "call", N_("Call") }, { "peer", N_("Assistant") }, { "reflect", N_("Reflection") },
    { "consolidate", N_("Memory") }, { "mailbox", N_("Memory") }, { "task", N_("Task") }, { "chat", N_("Chat") },
    { "matrix", "Matrix" }, { "voice", N_("Voice") }, { "eyes", N_("Eyes") },
  };

  for (guint i = 0; i < G_N_ELEMENTS (kinds); i++)
    if (g_str_equal (kind, kinds[i].kind))
      return _(kinds[i].label);
  return kind;
}

/* "Event · pim.calendar": its kind, and what set it off when it says */
static char *
who (const char *source)
{
  g_auto(GStrv) parts = g_strsplit (source ? source : "", ":", 3);
  const char *kind = parts[0] ? parts[0] : "";
  const char *what = parts[0] && parts[1] ? parts[1] : "";
  const char *slash = strrchr (what, '/');

  /* what set it off, where it is a name the owner knows: an event's app and channel, an agent, a group, a caller (a
   * task's, a wake's or a memory pass's id is not) */
  static const char *const named[] = { "event", "agent", "group", "matrix", "peer", "call", NULL };

  if (slash)
    what = slash + 1;
  if (!*what || g_str_equal (what, "owner") || !g_strv_contains (named, kind))
    return g_strdup (kind_label (kind));
  return g_strdup_printf ("%s · %s", kind_label (kind), what);
}

static char *
clock_of (gint64 ms)
{
  g_autoptr(GDateTime) when = g_date_time_new_from_unix_local (ms / 1000);
  g_autoptr(GDateTime) now = g_date_time_new_now_local ();

  if (!when)
    return g_strdup ("");
  if (g_date_time_get_day_of_year (when) == g_date_time_get_day_of_year (now)
      && g_date_time_get_year (when) == g_date_time_get_year (now))
    return g_date_time_format (when, "%H:%M");
  return g_date_time_format (when, "%d/%m %H:%M");
}

/* "€ 0.0004", "free", "€ ?" (a model no ledger prices); its space does not break */
static char *
cost_of (JsonObject *o)
{
  double eur = json_object_get_double_member_with_default (o, "cost_eur", 0);
  gboolean priced = json_object_get_boolean_member_with_default (o, "priced", TRUE);

  if (!priced)
    return g_strdup ("€ ?");
  if (eur <= 0)
    return g_strdup (_("free"));
  if (eur < 0.01)
    return g_strdup_printf ("€ %.4f", eur);
  return g_strdup_printf ("€ %.2f", eur);
}

static const char *
str (JsonObject *o, const char *name)
{
  return json_object_get_string_member_with_default (o, name, "");
}

static JsonArray *
arr (JsonObject *o, const char *name)
{
  JsonNode *n = o ? json_object_get_member (o, name) : NULL;

  return n && JSON_NODE_HOLDS_ARRAY (n) ? json_node_get_array (n) : NULL;
}

static GtkWidget *
label (const char *text, const char *css, gboolean wrap)
{
  GtkWidget *l = gtk_label_new (text);

  gtk_label_set_xalign (GTK_LABEL (l), 0);
  if (wrap)
    {
      gtk_label_set_wrap (GTK_LABEL (l), TRUE);
      gtk_label_set_wrap_mode (GTK_LABEL (l), PANGO_WRAP_WORD_CHAR);
    }
  else
    gtk_label_set_ellipsize (GTK_LABEL (l), PANGO_ELLIPSIZE_END);
  gtk_widget_add_css_class (l, css);
  return l;
}

/* how a turn, a tool or a model call went, as its row's badge */
static GtkWidget *
state_badge (const char *state)
{
  static const struct { const char *state, *icon, *tint; } badges[] = {
    { "running", "content-loading-symbolic", "blue" }, { "done", "object-select-symbolic", "green" },
    { "failed", "window-close-symbolic", "red" },      { "cut", "media-playback-stop-symbolic", "yellow" },
    { "lost", "dialog-warning-symbolic", "orange" },
  };

  for (guint i = 0; i < G_N_ELEMENTS (badges); i++)
    if (g_strcmp0 (state, badges[i].state) == 0)
      return neo_badge_new (badges[i].icon, badges[i].tint);
  return neo_badge_new ("content-loading-symbolic", "grey");
}

/* a tool's or a call's state, in a turn's own words */
static const char *
outcome_of (JsonObject *o, gboolean done)
{
  return !done ? "running" : json_object_get_boolean_member_with_default (o, "ok", FALSE) ? "done" : "failed";
}

/* what a turn took, in one line: its models (short names), its tools (✕ one that failed, … one still at work), the model
 * calls that failed, its cost */
static char *
effort_of (JsonObject *o)
{
  JsonArray *models = arr (o, "models"), *tools = arr (o, "tools");
  gint64 failed = json_object_get_int_member_with_default (o, "failed_calls", 0);
  g_autofree char *cost = cost_of (o);
  g_autoptr(GString) line = g_string_new (NULL);

  for (guint i = 0; models && i < json_array_get_length (models); i++)
    {
      const char *model = json_array_get_string_element (models, i), *slash = strrchr (model, '/');

      g_string_append_printf (line, "%s · ", slash ? slash + 1 : model);
    }
  for (guint i = 0; tools && i < json_array_get_length (tools); i++)
    {
      JsonObject *t = json_array_get_object_element (tools, i);
      const char *state = outcome_of (t, json_object_get_boolean_member_with_default (t, "done", FALSE));

      g_string_append_printf (line, "%s%s · ", str (t, "name"),
                              g_str_equal (state, "done") ? "" : g_str_equal (state, "failed") ? " ✕" : "…");
    }
  if (failed > 0)
    g_string_append_printf (line, "↻ %" G_GINT64_FORMAT " · ", failed);
  g_string_append (line, cost);
  return g_string_free (g_steal_pointer (&line), FALSE);
}

/* --- the list */

static void on_row_clicked (GtkWidget *row, gpointer data);

/* one turn's row: how it went; who and when; what it was asked, what came of it; what it took */
static GtkWidget *
row_content (JsonObject *o)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 18);
  GtkWidget *lines = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  GtkWidget *head = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *badge = state_badge (str (o, "state"));
  g_autofree char *name = who (str (o, "source"));
  g_autofree char *time = clock_of (json_object_get_int_member_with_default (o, "started", 0));
  g_autofree char *effort = effort_of (o);
  GtkWidget *title = label (name, "neo-row-title", FALSE), *when = label (time, "neo-row-sub", FALSE);
  const char *request = str (o, "request"), *outcome = str (o, "outcome");

  gtk_widget_set_valign (badge, GTK_ALIGN_START);
  gtk_box_append (GTK_BOX (box), badge);
  gtk_widget_set_hexpand (title, TRUE);
  gtk_label_set_ellipsize (GTK_LABEL (when), PANGO_ELLIPSIZE_NONE);
  gtk_box_append (GTK_BOX (head), title);
  gtk_box_append (GTK_BOX (head), when);
  gtk_box_append (GTK_BOX (lines), head);
  if (*request)
    gtk_box_append (GTK_BOX (lines), label (request, "neo-row-sub", FALSE));
  if (*outcome)
    {
      gboolean bad = g_strcmp0 (str (o, "state"), "failed") == 0 || g_strcmp0 (str (o, "state"), "lost") == 0;
      GtkWidget *l = label (outcome, bad ? "neo-danger" : "neo-row-sub", FALSE);

      gtk_widget_add_css_class (l, "msg-outcome");
      gtk_box_append (GTK_BOX (lines), l);
    }
  gtk_box_append (GTK_BOX (lines), label (effort, "msg-status", TRUE));
  gtk_widget_set_hexpand (lines, TRUE);
  gtk_box_append (GTK_BOX (box), lines);
  gtk_widget_add_css_class (box, "neo-row");
  return box;
}

static gboolean
unflash (gpointer data)
{
  gtk_widget_remove_css_class (GTK_WIDGET (data), "msg-flash");
  g_object_unref (data);
  return G_SOURCE_REMOVE;
}

/* the turn's row, made or made anew; a new one slides in at the top when it comes live */
static void
put_row (MsgBackstage *self, JsonObject *o, gboolean live)
{
  const char *turn = str (o, "turn");
  GtkWidget *revealer = g_hash_table_lookup (self->rows, turn);
  GtkWidget *row = neo_pressable_new (row_content (o));

  if (!*turn)
    return;
  g_object_set_data_full (G_OBJECT (row), "turn", g_strdup (turn), g_free);
  gtk_widget_add_css_class (row, "msg-turn");
  {
    g_autofree char *name = who (str (o, "source"));

    gtk_accessible_update_property (GTK_ACCESSIBLE (row), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
  }
  g_signal_connect (row, "clicked", G_CALLBACK (on_row_clicked), self);
  gtk_widget_set_visible (self->empty, FALSE);
  gtk_widget_set_visible (self->list, TRUE);
  if (revealer)
    gtk_revealer_set_child (GTK_REVEALER (revealer), row);
  else
    {
      revealer = gtk_revealer_new ();
      gtk_widget_add_css_class (revealer, "neo-li");
      gtk_revealer_set_transition_type (GTK_REVEALER (revealer), GTK_REVEALER_TRANSITION_TYPE_SLIDE_DOWN);
      gtk_revealer_set_transition_duration (GTK_REVEALER (revealer), REVEAL_MS);
      gtk_revealer_set_child (GTK_REVEALER (revealer), row);
      g_hash_table_insert (self->rows, g_strdup (turn), revealer);
      if (live)
        gtk_box_prepend (GTK_BOX (self->list), revealer);
      else
        gtk_box_append (GTK_BOX (self->list), revealer);
      gtk_revealer_set_reveal_child (GTK_REVEALER (revealer), !live);
      if (live)
        gtk_revealer_set_reveal_child (GTK_REVEALER (revealer), TRUE);
    }
  if (live)
    {
      /* what changed glows a moment: the owner sees it happen */
      gtk_widget_add_css_class (row, "msg-flash");
      g_timeout_add (FLASH_MS, unflash, g_object_ref (row));
    }
}

static JsonNode *
parse (const char *json)
{
  g_autoptr(JsonParser) parser = json_parser_new ();

  if (!json || !json_parser_load_from_data (parser, json, -1, NULL) || !JSON_NODE_HOLDS_OBJECT (json_parser_get_root (parser)))
    return NULL;
  return json_node_copy (json_parser_get_root (parser));
}

/* a call to the chat bridge that failed: told in a popup, never in the page */
static void
failed (MsgBackstage *self, GError *error)
{
  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;
  g_dbus_error_strip_remote_error (error);
  neo_dialog_alert (GTK_WIDGET (self), _("Behind the scenes is unavailable"), error->message);
}

static GVariant *
finish (GObject *source, GAsyncResult *res, MsgBackstage **self_out, gpointer data)
{
  g_autoptr(GError) error = NULL;
  GVariant *out = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), res, &error);

  *self_out = data;
  if (!out)
    {
      if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        failed (data, error);
      return NULL;
    }
  return out;
}

static void
on_listed (GObject *source, GAsyncResult *res, gpointer data)
{
  MsgBackstage *self;
  g_autoptr(GVariant) out = finish (source, res, &self, data);
  const char *json;
  g_autoptr(JsonNode) root = NULL;
  JsonArray *turns;

  if (!out)
    return;
  g_variant_get (out, "(&s)", &json);
  root = parse (json);
  turns = root ? arr (json_node_get_object (root), "turns") : NULL;
  for (guint i = 0; turns && i < json_array_get_length (turns); i++)
    put_row (self, json_array_get_object_element (turns, i), FALSE);
  gtk_widget_set_visible (self->empty, g_hash_table_size (self->rows) == 0);
}

static void
on_summary (GObject *source, GAsyncResult *res, gpointer data)
{
  MsgBackstage *self;
  g_autoptr(GVariant) out = finish (source, res, &self, data);
  const char *json;
  g_autoptr(JsonNode) root = NULL;

  if (!out)
    return;
  g_variant_get (out, "(&s)", &json);
  if ((root = parse (json)))
    put_row (self, json_node_get_object (root), TRUE);
}

/* the chat bridge's Backstage (destination, turn, state): a turn changed; its summary is asked for */
static void
on_changed (GDBusConnection *bus, const char *sender, const char *path, const char *iface, const char *name,
            GVariant *params, gpointer data)
{
  MsgBackstage *self = data;
  const char *destination, *turn, *state;

  g_variant_get (params, "(&s&s&s)", &destination, &turn, &state);
  if (g_strcmp0 (destination, self->destination) != 0)
    return;
  g_dbus_connection_call (self->bus, CHAT_NAME, CHAT_PATH, CHAT_IFACE, "BackstageTurn",
                          g_variant_new ("(ssb)", self->destination, turn, TRUE), G_VARIANT_TYPE ("(s)"),
                          G_DBUS_CALL_FLAGS_NONE, CALL_MS, self->cancel, on_summary, self);
}

static void
on_row_clicked (GtkWidget *row, gpointer data)
{
  g_signal_emit (data, signals[OPEN_TURN], 0, g_object_get_data (G_OBJECT (row), "turn"));
}

/* --- one turn whole */

/* a text the owner may copy, in a card under its heading */
static void
add_text (MsgBackstage *self, const char *title, const char *text)
{
  GtkWidget *l = gtk_label_new (text), *row = gtk_list_box_row_new ();

  gtk_label_set_xalign (GTK_LABEL (l), 0);
  gtk_label_set_wrap (GTK_LABEL (l), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (l), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_selectable (GTK_LABEL (l), TRUE);
  /* copyable, but never selected whole by the focus the page gives its first label when it opens */
  gtk_widget_set_focusable (l, FALSE);
  gtk_widget_add_css_class (l, "msg-text");
  gtk_list_box_row_set_child (GTK_LIST_BOX_ROW (row), l);
  gtk_list_box_row_set_activatable (GTK_LIST_BOX_ROW (row), FALSE);
  gtk_widget_add_css_class (row, "neo-row");
  gtk_list_box_append (GTK_LIST_BOX (neo_group_new (self->content, title)), row);
}

/* a row of a turn's page: how it went, its name, the line under it */
static GtkWidget *
state_row (GtkWidget *group, const char *state, const char *title, const char *sub)
{
  GtkWidget *row = neo_row_new (group, NULL, NULL, title, sub);

  neo_row_set_leading (row, state_badge (state));
  return row;
}

static void
on_turn (GObject *source, GAsyncResult *res, gpointer data)
{
  MsgBackstage *self;
  g_autoptr(GVariant) out = finish (source, res, &self, data);
  const char *json;
  g_autoptr(JsonNode) root = NULL;
  JsonObject *o;
  JsonArray *tools, *calls;

  if (!out)
    return;
  g_variant_get (out, "(&s)", &json);
  if (!(root = parse (json)))
    return;
  o = json_node_get_object (root);
  {
    g_autofree char *name = who (str (o, "source"));
    g_autoptr(GDateTime) started = g_date_time_new_from_iso8601 (str (o, "started"), NULL);
    g_autofree char *when = started ? g_date_time_format (started, "%d/%m %H:%M:%S") : NULL;

    state_row (neo_group_new (self->content, NULL), str (o, "state"), name, when);
  }
  if (*str (o, "text"))
    add_text (self, _("Request"), str (o, "text"));
  if (*str (o, "reply"))
    add_text (self, _("Answer"), str (o, "reply"));
  if (*str (o, "error"))
    add_text (self, _("Error"), str (o, "error"));
  tools = arr (o, "tools");
  if (tools && json_array_get_length (tools) > 0)
    {
      GtkWidget *group = neo_group_new (self->content, _("Tools"));

      for (guint i = 0; i < json_array_get_length (tools); i++)
        {
          JsonObject *t = json_array_get_object_element (tools, i);
          gboolean done = json_object_get_boolean_member_with_default (t, "done", FALSE);
          GtkWidget *sub = neo_row_get_sub (state_row (group, outcome_of (t, done), str (t, "name"), str (t, "result")));

          gtk_widget_add_css_class (sub, "neo-tabular");
          gtk_label_set_selectable (GTK_LABEL (sub), TRUE);
          gtk_widget_set_focusable (sub, FALSE);
        }
    }
  calls = arr (o, "calls");
  if (calls && json_array_get_length (calls) > 0)
    {
      GtkWidget *group = neo_group_new (self->content, _("Models"));

      for (guint i = 0; i < json_array_get_length (calls); i++)
        {
          JsonObject *c = json_array_get_object_element (calls, i);
          gboolean ok = json_object_get_boolean_member_with_default (c, "ok", FALSE);
          g_autofree char *cost = cost_of (c);
          g_autofree char *line = ok ? g_strdup_printf ("%" G_GINT64_FORMAT " → %" G_GINT64_FORMAT " · %s",
                                                        json_object_get_int_member_with_default (c, "in", 0),
                                                        json_object_get_int_member_with_default (c, "out", 0), cost)
                                     : g_strdup (str (c, "why"));

          state_row (group, outcome_of (c, TRUE), str (c, "model"), line);
        }
    }
}

/* --- the page */

static void
on_back (GtkWidget *button, gpointer data)
{
  g_signal_emit (data, signals[CLOSED], 0);
}

static void
msg_backstage_dispose (GObject *object)
{
  MsgBackstage *self = MSG_BACKSTAGE (object);

  if (self->cancel)
    g_cancellable_cancel (self->cancel);
  g_clear_object (&self->cancel);
  if (self->signal && self->bus)
    g_dbus_connection_signal_unsubscribe (self->bus, self->signal);
  self->signal = 0;
  g_clear_object (&self->bus);
  g_clear_pointer (&self->rows, g_hash_table_unref);
  g_clear_pointer (&self->destination, g_free);
  g_clear_pointer (&self->turn, g_free);
  g_clear_pointer (&self->page, gtk_widget_unparent);
  G_OBJECT_CLASS (msg_backstage_parent_class)->dispose (object);
}

static void
msg_backstage_class_init (MsgBackstageClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = msg_backstage_dispose;
  gtk_widget_class_set_layout_manager_type (widget_class, GTK_TYPE_BIN_LAYOUT);
  gtk_widget_class_set_css_name (widget_class, "msg-backstage");
  signals[CLOSED] = g_signal_new ("closed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                  G_TYPE_NONE, 0);
  signals[OPEN_TURN] = g_signal_new ("open-turn", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                     G_TYPE_NONE, 1, G_TYPE_STRING);
}

static void
msg_backstage_init (MsgBackstage *self)
{
  self->rows = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  self->cancel = g_cancellable_new ();
}

static MsgBackstage *
page_new (const char *destination, const char *turn)
{
  MsgBackstage *self = g_object_new (MSG_TYPE_BACKSTAGE, NULL);
  g_autoptr(GError) error = NULL;

  self->destination = g_strdup (destination);
  self->turn = g_strdup (turn);
  self->page = neo_page_new (_("Behind the scenes"), G_CALLBACK (on_back), self, &self->content);
  gtk_widget_set_parent (self->page, GTK_WIDGET (self));
  self->bus = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, &error);
  if (!self->bus)
    g_warning ("messaging: no session bus: %s", error->message);
  return self;
}

GtkWidget *
msg_backstage_new (const char *destination)
{
  MsgBackstage *self = page_new (destination, NULL);

  self->empty = neo_empty_new ("messaging-backstage-symbolic", _("Nothing behind the scenes yet"), NULL, NULL, NULL);
  gtk_box_append (GTK_BOX (self->content), self->empty);
  self->list = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (self->list, "neo-list");
  gtk_widget_set_overflow (self->list, GTK_OVERFLOW_HIDDEN);
  gtk_widget_set_visible (self->list, FALSE);
  gtk_box_append (GTK_BOX (self->content), self->list);

  if (self->bus)
    {
      self->signal = g_dbus_connection_signal_subscribe (self->bus, CHAT_NAME, CHAT_IFACE, "Backstage", CHAT_PATH,
                                                         NULL, G_DBUS_SIGNAL_FLAGS_NONE, on_changed, self, NULL);
      g_dbus_connection_call (self->bus, CHAT_NAME, CHAT_PATH, CHAT_IFACE, "Backstage",
                              g_variant_new ("(sxu)", destination, (gint64) 0, (guint32) PAGE_TURNS),
                              G_VARIANT_TYPE ("(s)"), G_DBUS_CALL_FLAGS_NONE, CALL_MS, self->cancel, on_listed, self);
    }
  return GTK_WIDGET (self);
}

GtkWidget *
msg_backstage_new_turn (const char *destination, const char *turn)
{
  MsgBackstage *self = page_new (destination, turn);

  if (self->bus)
    g_dbus_connection_call (self->bus, CHAT_NAME, CHAT_PATH, CHAT_IFACE, "BackstageTurn",
                            g_variant_new ("(ssb)", destination, turn, FALSE), G_VARIANT_TYPE ("(s)"),
                            G_DBUS_CALL_FLAGS_NONE, CALL_MS, self->cancel, on_turn, self);
  return GTK_WIDGET (self);
}
