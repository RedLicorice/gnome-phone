/* Settings › Web Cockpit (a top-level entry): the phone's web control (Minerva's minerva-cockpit-auth, owner 2026-12-04).
 * On top its state: the master switch, the addresses it is reachable at, the last access. Then where it may be opened
 * from (the phone's own browser, LAN/WAN, Tailscale), Settings in the browser (Broadway), the administrative access,
 * the passkeys that open it and the open sessions. `minerva-cockpit-auth status | switch NAME on|off | list |
 * revoke ID | sessions | close ID` do the work; a switch turned on is approved on the phone with the finger or the PIN,
 * and the service's root apply turns the units on or off. A passkey is added from the cockpit itself, approved here. */
#include "ns-mc.h"
#include "ns-pages.h"
#include "ns-ui.h"

#include <glib/gi18n.h>

#define PROG "minerva-cockpit-auth"

/* the switches, by the service's names (its Access JSON) */
typedef enum { SW_ON, SW_LOCALHOST, SW_LAN, SW_TAILSCALE, SW_BROADWAY, SW_ADMIN, SW_ADMIN_APPROVAL, SW_COUNT } Switch;
static const char *const sw_names[SW_COUNT] = { "on", "localhost", "lan", "tailscale", "broadway", "admin", "admin_approval" };

typedef struct {
  AdwNavigationPage *page;
  GtkWidget         *content;
  GtkWidget         *rows[SW_COUNT];
  GtkWidget         *addresses, *last, *passkeys, *sessions, *note;   /* note: "approve it on the phone" */
  gboolean           read_failed;   /* one popup for the three reads of a fill */
} Cockpit;

typedef struct {
  Cockpit *ck;
  Switch   which;
} SwitchRef;

static void fill (AdwNavigationPage *page);

static void
read_failed (Cockpit *ck, const char *err)
{
  if (!ck->read_failed)
    ns_error (GTK_WIDGET (ck->page), _ ("Could not read the cockpit's state"), err);
  ck->read_failed = TRUE;
}

/* a date of the service ("2026-12-01T01:41:33.5+01:00") as a row shows it */
static char *
when (const char *iso)
{
  if (!iso || !*iso)
    return NULL;
  g_autoptr (GDateTime) t = g_date_time_new_from_iso8601 (iso, NULL);
  if (!t)
    return NULL;
  g_autoptr (GDateTime) local = g_date_time_to_local (t);
  return g_date_time_format (local, "%d/%m/%Y %H:%M");
}

/* an access's name as the page shows it */
static const char *
access_label (const char *access)
{
  if (!g_strcmp0 (access, "localhost"))
    return _ ("This phone");
  if (!g_strcmp0 (access, "lan"))
    return _ ("LAN/WAN");
  if (!g_strcmp0 (access, "tailscale"))
    return _ ("Tailscale");
  return access ? access : "";
}

/* ---- the switches ---- */

static void
switched (JsonObject *root, const char *err, gpointer data)
{
  Cockpit *ck = data;
  gtk_label_set_text (GTK_LABEL (ck->note), "");
  if (err)
    ns_fail (GTK_WIDGET (ck->page), _ ("The cockpit was not changed"), err);
  fill (ck->page);
}

static void
switch_moved (GtkSwitch *sw, GParamSpec *pspec, gpointer data)
{
  SwitchRef *ref = data;
  if (ns_switch_syncing (GTK_WIDGET (sw)))
    return;
  gboolean on = gtk_switch_get_active (sw);
  const char *args[] = { "switch", sw_names[ref->which], on ? "on" : "off", NULL };
  if (on)
    gtk_label_set_text (GTK_LABEL (ref->ck->note), _ ("Approve it on the phone…"));
  ns_mc_run_bin (G_OBJECT (ref->ck->page), PROG, args, NULL, switched, ref->ck);
}

static GtkWidget *
toggle (Cockpit *ck, GtkWidget *group, Switch which, const char *icon, const char *color, const char *title,
        const char *subtitle)
{
  GtkWidget *row = ns_row_toggle (group, icon, color, title, subtitle);
  SwitchRef *ref = g_new0 (SwitchRef, 1);
  ref->ck = ck;
  ref->which = which;
  g_object_set_data_full (G_OBJECT (row), "ns-cockpit-switch", ref, g_free);
  g_signal_connect (ns_row_get_switch (row), "notify::active", G_CALLBACK (switch_moved), ref);
  ck->rows[which] = row;
  return row;
}

static void
status_read (JsonObject *root, const char *err, gpointer data)
{
  Cockpit *ck = data;
  if (err) {
    read_failed (ck, err);
    return;
  }
  JsonObject *access = ns_json_obj (root, "access");
  for (int i = 0; i < SW_COUNT; i++) {
    gboolean on = access && json_object_has_member (access, sw_names[i]) &&
                  json_object_get_boolean_member (access, sw_names[i]);
    ns_switch_quiet (ns_row_get_switch (ck->rows[i]), on);
  }
  gboolean lan = json_object_has_member (root, "lan_available") && json_object_get_boolean_member (root, "lan_available");
  gboolean lan_on = access && json_object_has_member (access, "lan") && json_object_get_boolean_member (access, "lan");
  /* LAN/WAN stays off until a certificate the browsers trust exists (one already on may still be turned off) */
  gtk_widget_set_sensitive (ck->rows[SW_LAN], lan || lan_on);
  ns_row_set_subtitle (ck->rows[SW_LAN], lan ? _ ("Home Wi-Fi and the Internet")
                                             : _ ("Needs an HTTPS certificate the browsers trust: not available yet"));
  ns_row_set_subtitle (ck->rows[SW_ON], gtk_switch_get_active (GTK_SWITCH (ns_row_get_switch (ck->rows[SW_ON])))
                                            ? _ ("On") : _ ("Off: nothing of the cockpit listens"));
  gboolean admin = gtk_switch_get_active (GTK_SWITCH (ns_row_get_switch (ck->rows[SW_ADMIN])));
  gboolean ask = gtk_switch_get_active (GTK_SWITCH (ns_row_get_switch (ck->rows[SW_ADMIN_APPROVAL])));
  gtk_widget_set_sensitive (ck->rows[SW_ADMIN_APPROVAL], admin);
  ns_row_set_subtitle (ck->rows[SW_ADMIN], ask ? _ ("Root, approved on the phone each time")
                                               : _ ("Root, without asking the phone"));

  JsonArray *addrs = ns_json_arr (root, "addresses");
  g_autoptr (GString) shown = g_string_new (NULL);
  for (guint i = 0; addrs && i < json_array_get_length (addrs); i++) {
    if (shown->len)
      g_string_append_c (shown, '\n');
    g_string_append (shown, json_array_get_string_element (addrs, i));
  }
  ns_row_set_subtitle (ck->addresses, shown->len ? shown->str : _ ("Not reachable"));
  g_autofree char *last = when (ns_json_str (root, "last_access"));
  ns_row_set_subtitle (ck->last, last ? last : _ ("Never"));
}

/* ---- the passkeys ---- */

typedef struct {
  Cockpit *ck;
  char    *id, *name;
} Revoke;

static void
revoke_free (Revoke *r)
{
  g_free (r->id);
  g_free (r->name);
  g_free (r);
}

static void
revoked (JsonObject *root, const char *err, gpointer data)
{
  Revoke *r = data;
  if (err)
    ns_fail (GTK_WIDGET (r->ck->page), _ ("The passkey was not revoked"), err);
  fill (r->ck->page);
  revoke_free (r);
}

static void
revoke_answered (gboolean yes, gpointer data)
{
  Revoke *r = data;
  if (!yes) {
    revoke_free (r);
    return;
  }
  const char *args[] = { "revoke", r->id, NULL };
  ns_mc_run_bin (G_OBJECT (r->ck->page), PROG, args, NULL, revoked, r);
}

static void
revoke_tapped (GtkWidget *row, gpointer data)
{
  Revoke *r = g_new0 (Revoke, 1);
  r->ck = data;
  r->id = g_strdup (g_object_get_data (G_OBJECT (row), "ns-passkey-id"));
  r->name = g_strdup (g_object_get_data (G_OBJECT (row), "ns-passkey-name"));
  g_autofree char *body = g_strdup_printf (_ ("The passkey «%s» will no longer open the cockpit."), r->name);
  ns_confirm (row, _ ("Revoke the passkey?"), body, _ ("Revoke"), TRUE, revoke_answered, r);
}

static void
listed (JsonObject *root, const char *err, gpointer data)
{
  Cockpit *ck = data;
  ns_group_clear (ck->passkeys);
  if (err) {
    read_failed (ck, err);
    return;
  }
  JsonArray *list = ns_json_arr (root, "passkeys");
  guint n = list ? json_array_get_length (list) : 0;
  if (!n)
    ns_row (ck->passkeys, NULL, NULL, _ ("No passkeys"),
            _ ("The first time, the cockpit asks for the code the phone shows"));
  for (guint i = 0; i < n; i++) {
    JsonObject *p = json_array_get_object_element (list, i);
    g_autofree char *created = when (ns_json_str (p, "created"));
    g_autofree char *used = when (ns_json_str (p, "last_used"));
    const char *from = access_label (ns_json_str (p, "access"));
    g_autofree char *sub = used ? g_strdup_printf (_ ("%s • Added %s • Used %s"), from, created ? created : "?", used)
                                : g_strdup_printf (_ ("%s • Added %s • Never used"), from, created ? created : "?");
    ns_row (ck->passkeys, "dialog-password-symbolic", "blue", ns_json_str (p, "name"), sub);
    GtkWidget *revoke = ns_row_button (ck->passkeys, _ ("Revoke"), TRUE, revoke_tapped, ck);
    g_object_set_data_full (G_OBJECT (revoke), "ns-passkey-id", g_strdup (ns_json_str (p, "id")), g_free);
    g_object_set_data_full (G_OBJECT (revoke), "ns-passkey-name", g_strdup (ns_json_str (p, "name")), g_free);
  }
}

/* ---- the open sessions ---- */

static void
closed (JsonObject *root, const char *err, gpointer data)
{
  Cockpit *ck = data;
  if (err)
    ns_fail (GTK_WIDGET (ck->page), _ ("The session was not closed"), err);
  fill (ck->page);
}

static void
close_tapped (GtkWidget *row, gpointer data)
{
  Cockpit *ck = data;
  const char *args[] = { "close", g_object_get_data (G_OBJECT (row), "ns-session-id"), NULL };
  ns_mc_run_bin (G_OBJECT (ck->page), PROG, args, NULL, closed, ck);
}

static void
sessions_read (JsonObject *root, const char *err, gpointer data)
{
  Cockpit *ck = data;
  ns_group_clear (ck->sessions);
  if (err) {
    read_failed (ck, err);
    return;
  }
  JsonArray *list = ns_json_arr (root, "sessions");
  guint n = list ? json_array_get_length (list) : 0;
  if (!n)
    ns_row (ck->sessions, NULL, NULL, _ ("No open sessions"), NULL);
  for (guint i = 0; i < n; i++) {
    JsonObject *s = json_array_get_object_element (list, i);
    g_autofree char *start = when (ns_json_str (s, "start"));
    g_autofree char *last = when (ns_json_str (s, "last"));
    const char *from = ns_json_str (s, "from");
    g_autofree char *sub = g_strdup_printf (_ ("%s • Passkey %s • Since %s • Last %s"),
                                            access_label (ns_json_str (s, "access")), ns_json_str (s, "passkey"),
                                            start ? start : "?", last ? last : "?");
    ns_row (ck->sessions, "computer-symbolic", "green", from && *from ? from : _ ("Unknown browser"), sub);
    GtkWidget *close = ns_row_button (ck->sessions, _ ("Close"), TRUE, close_tapped, ck);
    g_object_set_data_full (G_OBJECT (close), "ns-session-id", g_strdup (ns_json_str (s, "id")), g_free);
  }
}

static void
fill (AdwNavigationPage *page)
{
  Cockpit *ck = g_object_get_data (G_OBJECT (page), "ns-cockpit");
  ck->read_failed = FALSE;
  const char *status[] = { "status", NULL }, *list[] = { "list", NULL }, *sessions[] = { "sessions", NULL };
  ns_mc_run_bin (G_OBJECT (page), PROG, status, NULL, status_read, ck);
  ns_mc_run_bin (G_OBJECT (page), PROG, list, NULL, listed, ck);
  ns_mc_run_bin (G_OBJECT (page), PROG, sessions, NULL, sessions_read, ck);
}

void
ns_page_cockpit (GtkWidget *row, gpointer data)
{
  GtkWidget *c;
  AdwNavigationPage *page = ns_page_new (_ ("Web Cockpit"), &c);
  Cockpit *ck = g_new0 (Cockpit, 1);
  g_object_set_data_full (G_OBJECT (page), "ns-cockpit", ck, g_free);
  ck->page = page;
  ck->content = c;

  GtkWidget *g = ns_group (c, NULL);
  toggle (ck, g, SW_ON, "web-browser-symbolic", "blue", _ ("Web Cockpit"), NULL);
  ck->addresses = ns_row (g, NULL, NULL, _ ("Addresses"), "");
  ck->last = ns_row (g, NULL, NULL, _ ("Last access"), "");

  g = ns_group (c, _ ("Access from"));
  toggle (ck, g, SW_LOCALHOST, "phone-symbolic", "violet", _ ("This phone"), _ ("Its own browser, at localhost"));
  toggle (ck, g, SW_LAN, "network-wireless-symbolic", "orange", _ ("LAN/WAN"), NULL);
  toggle (ck, g, SW_TAILSCALE, "network-vpn-symbolic", "purple", _ ("Tailscale"), _ ("Your tailnet, in HTTPS"));

  g = ns_group (c, _ ("In the cockpit"));
  toggle (ck, g, SW_BROADWAY, "preferences-system-symbolic", "grey", _ ("Settings in the browser"),
          _ ("This app, in the cockpit's page"));
  toggle (ck, g, SW_ADMIN, "security-high-symbolic", "red", _ ("Administrative access"), NULL);
  toggle (ck, g, SW_ADMIN_APPROVAL, "auth-fingerprint-symbolic", "red", _ ("Ask the phone each time"),
          _ ("Off: root at once, without the finger or the PIN"));

  ck->passkeys = ns_group (c, _ ("Passkeys"));
  ns_note (c, _ ("Add them from the cockpit: the phone asks to turn them on. Each address has its own."));
  ck->sessions = ns_group (c, _ ("Open sessions"));
  ck->note = ns_note (c, "");
  ns_later_init (page, fill);
  fill (page);
  ns_push (page);
}
