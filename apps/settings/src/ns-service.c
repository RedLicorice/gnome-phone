/* A service's row: its switch, its live state with the reason, its one-tap fix (ns-service.h). */
#include "ns-service.h"

#include <glib/gi18n.h>

#include "ns-mc.h"
#include "ns-ui.h"

typedef struct {
  GtkWidget        *row, *sw, *fix, *spin, *badge;
  char             *id, *scope, *unit, *tint, *state;
  gboolean          running, asking, again;   /* a status question out; another one wanted after it */
  NsServiceChanged  changed;
  gpointer          data;
  GDBusConnection  *bus;                      /* the unit's manager's bus, once followed */
  guint             sub;
} Svc;

static void
svc_free (Svc *s)
{
  if (s->sub && s->bus)
    g_dbus_connection_signal_unsubscribe (s->bus, s->sub);
  g_clear_object (&s->bus);
  g_free (s->id);
  g_free (s->scope);
  g_free (s->unit);
  g_free (s->tint);
  g_free (s->state);
  g_free (s);
}

static Svc *
svc_of (GtkWidget *row)
{
  return g_object_get_data (G_OBJECT (row), "ns-service");
}

static const char *
str_of (JsonObject *o, const char *k)
{
  return o ? json_object_get_string_member_with_default (o, k, "") : "";
}

/* the badge's color says the state at a glance: green runs, red fails, grey is off or paused */
static void
svc_tint (Svc *s, const char *state)
{
  const char *tint = !g_strcmp0 (state, "on") ? "green" : !g_strcmp0 (state, "failing") ? "red"
                   : !g_strcmp0 (state, "starting") ? "orange" : "gray";
  if (s->tint) {
    g_autofree char *old = g_strconcat ("neo-tint-", s->tint, NULL);
    gtk_widget_remove_css_class (s->badge, old);
  }
  g_free (s->tint);
  s->tint = g_strdup (tint);
  g_autofree char *cls = g_strconcat ("neo-tint-", tint, NULL);
  gtk_widget_add_css_class (s->badge, cls);
}

static void svc_follow (Svc *s);
static void svc_refresh (Svc *s);

static void
svc_busy (Svc *s, gboolean busy, const char *what)
{
  gtk_widget_set_visible (s->spin, busy);
  gtk_spinner_set_spinning (GTK_SPINNER (s->spin), busy);
  gtk_widget_set_sensitive (s->sw, !busy);
  if (busy) {
    gtk_widget_set_visible (s->fix, FALSE);
    ns_row_set_subtitle (s->row, what);
  }
}

/* an answer of `service status|on|off|fix`: the row as it says */
static void
svc_show (Svc *s, JsonObject *root)
{
  const char *state = str_of (root, "state"), *reason = str_of (root, "reason");
  gboolean was = s->running;
  s->running = !g_strcmp0 (state, "on");
  GtkWidget *title = g_object_get_data (G_OBJECT (s->row), "ns-title-label");
  if (*str_of (root, "label"))
    gtk_label_set_text (GTK_LABEL (title), str_of (root, "label"));
  g_autofree char *sub = *reason ? g_strdup_printf ("%s \xc2\xb7 %s", str_of (root, "text"), reason)
                                 : g_strdup (str_of (root, "text"));
  ns_row_set_subtitle (s->row, sub);
  ns_switch_quiet (s->sw, json_object_get_boolean_member_with_default (root, "on", FALSE));
  /* a paused or missing service has nothing the switch could do here */
  gtk_widget_set_sensitive (s->sw, g_strcmp0 (state, "held") && g_strcmp0 (state, "missing"));
  const char *fix = str_of (root, "fix_label");
  gtk_button_set_label (GTK_BUTTON (s->fix), fix);
  gtk_widget_set_visible (s->fix, *fix);
  svc_tint (s, state);
  gboolean first = !s->scope;
  if (first) {
    s->scope = g_strdup (str_of (root, "scope"));
    s->unit = g_strdup (str_of (root, "unit"));
    svc_follow (s);
  }
  /* only while the row is on screen: the page that asked may be gone */
  if (s->changed && gtk_widget_get_root (s->row) && !first && (was != s->running || g_strcmp0 (s->state, state)))
    s->changed (s->running, s->data);
  g_free (s->state);
  s->state = g_strdup (state);
}

static void
status_done (JsonObject *root, const char *err, gpointer data)
{
  Svc *s = svc_of (data);
  if (!s)
    return;
  s->asking = FALSE;
  if (!err && root)
    svc_show (s, root);
  else
    ns_row_set_subtitle (s->row, err);
  if (s->again) {
    s->again = FALSE;
    svc_refresh (s);
  }
}

/* one question at a time; a change while one is out asks once more after it */
static void
svc_refresh (Svc *s)
{
  if (s->asking) {
    s->again = TRUE;
    return;
  }
  s->asking = TRUE;
  const char *args[] = { "service", "status", s->id, "--json", NULL };
  ns_mc_run (G_OBJECT (s->row), args, NULL, status_done, s->row);
}

/* the unit's own changes (systemd's PropertiesChanged on its object): the row follows them, with no polling */
static void
unit_changed (GDBusConnection *c, const char *sender, const char *path, const char *iface, const char *signal,
              GVariant *params, gpointer data)
{
  Svc *s = svc_of (data);
  if (s)
    svc_refresh (s);
}

static void
unit_loaded (GObject *src, GAsyncResult *res, gpointer data)
{
  GtkWidget *row = data;
  Svc *s = svc_of (row);
  g_autoptr (GVariant) v = g_dbus_connection_call_finish (G_DBUS_CONNECTION (src), res, NULL);
  if (s && v && !s->sub) {
    const char *path = NULL;
    g_variant_get (v, "(&o)", &path);
    s->sub = g_dbus_connection_signal_subscribe (s->bus, "org.freedesktop.systemd1", "org.freedesktop.DBus.Properties",
                                                 "PropertiesChanged", path, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
                                                 unit_changed, row, NULL);
  }
  g_object_unref (row);
}

static void
svc_follow (Svc *s)
{
  if (!*s->unit || (g_strcmp0 (s->scope, "user") && g_strcmp0 (s->scope, "system")))
    return;   /* a brain setting changes only through this row */
  s->bus = g_bus_get_sync (!g_strcmp0 (s->scope, "user") ? G_BUS_TYPE_SESSION : G_BUS_TYPE_SYSTEM, NULL, NULL);
  if (!s->bus)
    return;
  /* systemd sends its units' signals only to a client that subscribed */
  g_dbus_connection_call (s->bus, "org.freedesktop.systemd1", "/org/freedesktop/systemd1",
                          "org.freedesktop.systemd1.Manager", "Subscribe", NULL, NULL, G_DBUS_CALL_FLAGS_NONE, -1,
                          NULL, NULL, NULL);
  g_dbus_connection_call (s->bus, "org.freedesktop.systemd1", "/org/freedesktop/systemd1",
                          "org.freedesktop.systemd1.Manager", "LoadUnit", g_variant_new ("(s)", s->unit),
                          G_VARIANT_TYPE ("(o)"), G_DBUS_CALL_FLAGS_NONE, -1, NULL, unit_loaded, g_object_ref (s->row));
}

/* the answer of a switch or a fix: the new state, a toast that says it, or a popup with why it failed */
static void
action_done (JsonObject *root, const char *err, gpointer data)
{
  Svc *s = svc_of (data);
  if (!s)
    return;
  svc_busy (s, FALSE, NULL);
  if (err || !root) {
    ns_error (s->row, _ ("The service did not change"), err);
    svc_refresh (s);
    return;
  }
  svc_show (s, root);
  g_autofree char *said = g_strdup_printf ("%s: %s", str_of (root, "label"), str_of (root, "text"));
  ns_toast (said);
}

static gboolean
switch_set (GtkSwitch *sw, gboolean on, gpointer data)
{
  Svc *s = svc_of (data);
  if (!s || ns_switch_syncing (GTK_WIDGET (sw)))
    return FALSE;
  svc_busy (s, TRUE, on ? _ ("Turning on…") : _ ("Turning off…"));
  const char *args[] = { "service", on ? "on" : "off", s->id, "--json", NULL };
  ns_mc_run (G_OBJECT (s->row), args, NULL, action_done, s->row);
  return FALSE;
}

static void
fix_clicked (GtkButton *b, gpointer data)
{
  Svc *s = svc_of (data);
  if (!s)
    return;
  svc_busy (s, TRUE, _ ("Fixing…"));
  const char *args[] = { "service", "fix", s->id, "--json", NULL };
  ns_mc_run (G_OBJECT (s->row), args, NULL, action_done, s->row);
}

GtkWidget *
ns_service_row (GtkWidget *group, const char *id, NsServiceChanged changed, gpointer data)
{
  Svc *s = g_new0 (Svc, 1);
  s->id = g_strdup (id);
  s->changed = changed;
  s->data = data;
  s->row = ns_row (group, "system-run-symbolic", "gray", _ ("Service"), _ ("Checking…"));
  s->badge = g_object_get_data (G_OBJECT (s->row), "neo-badge");
  s->tint = g_strdup ("gray");
  s->spin = gtk_spinner_new ();
  gtk_widget_set_visible (s->spin, FALSE);
  ns_row_suffix (s->row, s->spin);
  s->fix = gtk_button_new ();
  gtk_widget_add_css_class (s->fix, "suggested-action");
  gtk_widget_set_visible (s->fix, FALSE);
  ns_row_suffix (s->row, s->fix);
  s->sw = gtk_switch_new ();
  ns_row_suffix (s->row, s->sw);
  g_object_set_data_full (G_OBJECT (s->row), "ns-service", s, (GDestroyNotify) svc_free);
  g_signal_connect (s->sw, "state-set", G_CALLBACK (switch_set), s->row);
  g_signal_connect (s->fix, "clicked", G_CALLBACK (fix_clicked), s->row);
  svc_refresh (s);
  return s->row;
}

gboolean
ns_service_running (GtkWidget *row)
{
  Svc *s = svc_of (row);
  return s && s->running;
}
