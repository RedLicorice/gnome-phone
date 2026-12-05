/* Security and privacy › Cockpit passkeys: the passkeys that open the phone's web control (Minerva's
 * minerva-cockpit-auth, owner 2026-11-30). `minerva-cockpit-auth list` gives them, `revoke ID` removes one; with the
 * last one gone the cockpit asks again for the code the phone shows, to register a first one. A passkey is added from
 * the cockpit itself, approved here with the finger or the PIN. */
#include "ns-mc.h"
#include "ns-pages.h"
#include "ns-ui.h"

#include <glib/gi18n.h>

#define PROG "minerva-cockpit-auth"

typedef struct {
  AdwNavigationPage *page;
  GtkWidget         *content, *group, *note;
} Cockpit;

static void fill (AdwNavigationPage *page);

/* a date of the list ("2026-12-01T01:41:33.5+01:00") as the row shows it */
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
    gtk_label_set_text (GTK_LABEL (r->ck->note), err);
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
  ns_group_clear (ck->group);
  if (err) {
    gtk_label_set_text (GTK_LABEL (ck->note), err);
    return;
  }
  JsonArray *list = ns_json_arr (root, "passkeys");
  guint n = list ? json_array_get_length (list) : 0;
  gtk_label_set_text (GTK_LABEL (ck->note), n ? _ ("Add them from the cockpit: the phone asks to turn them on.")
                                              : _ ("No passkeys: the first time, the cockpit asks for the code the phone "
                                                   "shows."));
  for (guint i = 0; i < n; i++) {
    JsonObject *p = json_array_get_object_element (list, i);
    g_autofree char *created = when (ns_json_str (p, "created"));
    g_autofree char *used = when (ns_json_str (p, "last_used"));
    g_autofree char *sub = used ? g_strdup_printf (_ ("Added %s • Used %s"), created ? created : "?", used)
                                : g_strdup_printf (_ ("Added %s • Never used"), created ? created : "?");
    ns_row (ck->group, "dialog-password-symbolic", "blue", ns_json_str (p, "name"), sub);
    GtkWidget *revoke = ns_row_button (ck->group, _ ("Revoke"), TRUE, revoke_tapped, ck);
    g_object_set_data_full (G_OBJECT (revoke), "ns-passkey-id", g_strdup (ns_json_str (p, "id")), g_free);
    g_object_set_data_full (G_OBJECT (revoke), "ns-passkey-name", g_strdup (ns_json_str (p, "name")), g_free);
  }
}

static void
fill (AdwNavigationPage *page)
{
  Cockpit *ck = g_object_get_data (G_OBJECT (page), "ns-cockpit");
  const char *args[] = { "list", NULL };
  ns_mc_run_bin (G_OBJECT (page), PROG, args, NULL, listed, ck);
}

void
ns_page_cockpit_passkeys (GtkWidget *row, gpointer data)
{
  GtkWidget *c;
  AdwNavigationPage *page = ns_page_new (_ ("Cockpit passkeys"), &c);
  Cockpit *ck = g_new0 (Cockpit, 1);
  g_object_set_data_full (G_OBJECT (page), "ns-cockpit", ck, g_free);
  ck->page = page;
  ck->content = c;
  ck->group = ns_group (c, NULL);
  ck->note = ns_note (c, "");
  ns_later_init (page, fill);
  ns_push (page);
}
