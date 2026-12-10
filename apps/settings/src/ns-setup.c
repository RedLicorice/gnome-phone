/* The first run setup on the phone (`neo-settings --setup`, Minerva's minerva-setup-app user unit): the system
 * language (owner, 2026-12-04), the assistant's name, the Wi-Fi, the screen lock (a PIN, a pattern, or none), whether
 * the phone is a new one or joins a federation, the owner's contact, then (owner, 2026-12-07: no PC) the phone makes
 * its own federation and its CA (`minerva-setup found`), offers the CA's backup (`minerva-setup backup`) and Tailscale's
 * login as a QR code (`minerva-setup tailscale`), and ends the setup (`minerva-setup finish`). A phone signed from the
 * PC's page before (the address and the code to type there, owner 2026-11-30) ends there. Portrait, one step a page, each page replacing the one before (no way back into a
 * step that is done). The steps' work is Minerva's programs': `minerva-language set` (ns-language.c) makes the system
 * language, and the phone restarts in it before the next step; `minerva-setup name` names the assistant (before her
 * leaves are made: they carry her id), the Wi-Fi is Settings' own page, `minerva-setup pin` or `minerva-setup pattern` sets the account's secret, or `minerva-setup none` chooses no lock (the
 * service refuses a second one; a pattern is libminerva-pattern's digits, drawn on its pad) and the lock screen's
 * de.yesman.neo lock-type follows, `minerva-contacts create` makes the owner's card with the id `minerva-setup
 * state` names. Joining a federation (`minerva-setup join`): the phone asks over Bluetooth LE and publishes its door on the
 * LAN; a phone of the federation lets it in and its web cockpit gives the PC this phone's page. Minerva's design:
 * docs/superpowers/specs/2026-11-28-first-run-setup-design.md. */
#include "ns-setup.h"
#include "ns-language.h"
#include "ns-look.h"
#include "ns-mc.h"
#include "ns-net.h"
#include "ns-pages.h"
#include "ns-pattern-pad.h"
#include "ns-ui.h"

#include <glib/gi18n.h>

#define STEPS 7

static AdwNavigationView *nav;
static char *owner_id;      /* [setup] owner_contact, from `minerva-setup state` */
static char *setup_path;    /* [setup] setup_path */
static char *assistant_name; /* her name in assistant.conf: the name step's first value */
static GtkWindow *setup_win; /* the setup's window, set in ns_setup_open */
static gboolean joining;     /* the owner chose "Join a federation" (`minerva-setup state` joining, on a resume) */

static void show_language (void);
static void show_name (void);
static void show_wifi (void);
static void show_lock (void);
static void show_pin (GtkWidget *row, gpointer data);
static void show_pattern (GtkWidget *row, gpointer data);
static void show_none (GtkWidget *row, gpointer data);
static void show_choice (void);
static void show_contact (GtkWidget *row, gpointer data);
static void show_address (void);
static void choose_join (GtkWidget *row, gpointer data);
static void join_start (GtkWidget *content);
static void state_known (JsonObject *root, const char *err, gpointer data);
static void show_found (void);
static void show_backup (void);
static void show_remote (void);
static gboolean signed_here; /* `minerva-setup state` signed: the phone holds its identities (a resume goes past them) */
static gboolean holds_ca;    /* `minerva-setup state` has_ca: the phone made its federation's CA (its backup is offered) */

/* the step's page replaces every page before it */
static void
replace (AdwNavigationPage *page)
{
  AdwNavigationPage *pages[] = { page };
  adw_navigation_view_replace (nav, pages, 1);
}

/* a step's page: its number, the title, what it is for, the column to add to */
static AdwNavigationPage *
step_page (const char *title, int step, const char *what, GtkWidget **content)
{
  AdwNavigationPage *page = ns_page_new (title, content);
  g_autofree char *note = step ? g_strdup_printf (_ ("Step %d of %d · %s"), step, STEPS, what) : g_strdup (what);
  ns_note (*content, note);
  return page;
}

/* the line under the cards that says what went wrong, made once per page */
static void
say (GtkWidget *content, const char *text)
{
  GtkWidget *note = g_object_get_data (G_OBJECT (content), "ns-setup-error");
  if (!note) {
    note = ns_note (content, "");
    gtk_widget_add_css_class (note, "error");
    g_object_set_data (G_OBJECT (content), "ns-setup-error", note);
  }
  gtk_label_set_text (GTK_LABEL (note), text);
}

/* ---- 1. The system language: first, so the restart it asks for comes before anything else is set ---- */

static void
language_done (void)
{
  g_autoptr (GSettings) s = ns_settings ("de.yesman.NeoSettings");
  if (s)
    g_settings_set_boolean (s, "setup-language-chosen", TRUE);
}

static void
language_set (gboolean ok, gpointer data)
{
  GtkWidget *content = data;
  if (!ok) {
    say (content, _ ("Could not change the language, try again"));
    return;
  }
  language_done ();
  GtkWidget *c;
  replace (step_page (_ ("Restarting…"), 0, _ ("The phone restarts in the new language, then the setup goes on."), &c));
  ns_reboot ();
}

static void
language_picked (GtkWidget *row, gpointer code)
{
  GtkWidget *content = g_object_get_data (G_OBJECT (row), "ns-setup-content");
  g_autofree char *running = ns_language_running ("");
  if (!g_strcmp0 (running, code)) {      /* the phone already speaks it: nothing to restart */
    language_done ();
    show_name ();
    return;
  }
  ns_language_set (G_OBJECT (content), code, language_set, content);
}

static void
languages_listed (JsonObject *list, const char *err, gpointer data)
{
  GtkWidget *content = data;
  JsonArray *langs = list ? ns_json_arr (list, "languages") : NULL;
  if (!langs) {                          /* no helper: the language stays as it is */
    language_done ();
    show_name ();
    return;
  }
  GtkWidget *g = ns_group (content, NULL);
  for (guint i = 0; i < json_array_get_length (langs); i++) {
    JsonObject *o = json_array_get_object_element (langs, i);
    GtkWidget *r = ns_row (g, NULL, NULL, ns_json_str (o, "name"), NULL);
    g_object_set_data (G_OBJECT (r), "ns-setup-content", content);
    char *code = g_strdup (ns_json_str (o, "code"));
    g_object_set_data_full (G_OBJECT (r), "ns-setup-code", code, g_free);
    ns_row_on_activate (r, language_picked, code);
  }
}

static void
show_language (void)
{
  GtkWidget *content;
  AdwNavigationPage *page = step_page (_ ("Language"), 1, _ ("The phone's language: the voice speaks it too. Settings "
                                       "can change both later."), &content);
  ns_language_list (G_OBJECT (page), languages_listed, content);
  replace (page);
}

/* ---- 2. The assistant's name ---- */

typedef struct {
  GtkWidget *content, *name, *next;
} Name;

static void
name_set (JsonObject *root, const char *err, gpointer data)
{
  Name *n = data;
  gtk_widget_set_sensitive (n->next, TRUE);
  if (err) {
    say (n->content, err);
    return;
  }
  show_wifi ();
}

static void
name_next (GtkWidget *row, gpointer data)
{
  Name *n = data;
  const char *name = ns_row_value_get (n->name);
  if (!name || !*name) {
    say (n->content, _ ("Write her name."));
    return;
  }
  g_autofree char *line = g_strconcat (name, "\n", NULL);
  const char *args[] = { "name", NULL };
  gtk_widget_set_sensitive (n->next, FALSE);
  ns_mc_run_bin (G_OBJECT (n->content), "minerva-setup", args, line, name_set, n);
}

static void
show_name (void)
{
  GtkWidget *content;
  AdwNavigationPage *page = step_page (_ ("What is her name?"), 2, _ ("Your assistant's name: you wake her by calling it."),
                                       &content);
  Name *n = g_new0 (Name, 1);
  g_object_set_data_full (G_OBJECT (page), "ns-setup", n, g_free);
  n->content = content;
  n->name = ns_row_value (ns_group (content, NULL), _ ("Name"), assistant_name, FALSE, NULL, NULL);
  n->next = ns_row_button (ns_group (content, NULL), _ ("Next"), FALSE, name_next, n);
  replace (page);
}

/* ---- 3. The Wi-Fi: Settings' own page, then on ---- */

typedef struct {
  GtkWidget *state, *next;
} Wifi;

static void
wifi_fill (AdwNavigationPage *page)
{
  Wifi *w = g_object_get_data (G_OBJECT (page), "ns-setup");
  g_autofree char *ip = ns_net_primary_ipv4 ();
  ns_row_set_subtitle (w->state, ip ? ip : _ ("Not connected"));
  gtk_widget_set_sensitive (w->next, ip != NULL);
}

static void
wifi_next (GtkWidget *row, gpointer data)
{
  /* the service says which step is next: a resumed setup whose lock is already set goes past the lock step (the
   * Wi-Fi page also shows on a resume that starts before the network is up) */
  const char *args[] = { "state", NULL };
  ns_mc_run_bin (G_OBJECT (setup_win), "minerva-setup", args, NULL, state_known, setup_win);
}

static void
show_wifi (void)
{
  GtkWidget *content;
  AdwNavigationPage *page = step_page (_ ("Wi-Fi"), 3, _ ("Connect the phone to your PC's network."), &content);
  Wifi *w = g_new0 (Wifi, 1);
  g_object_set_data_full (G_OBJECT (page), "ns-setup", w, g_free);
  GtkWidget *g = ns_group (content, NULL);
  ns_row_on_activate (ns_row (g, "network-wireless-symbolic", "blue", _ ("Choose the network"), _ ("The networks in range")),
                      ns_page_wifi, NULL);
  w->state = ns_row (g, NULL, NULL, _ ("Phone address"), _ ("Not connected"));
  w->next = ns_row_button (ns_group (content, NULL), _ ("Next"), FALSE, wifi_next, NULL);
  ns_later_init (page, wifi_fill);
  ns_net_follow (page);
  replace (page);
}

/* ---- 4. The screen lock: a PIN or a pattern, the account's password ---- */

static void
show_lock (void)
{
  GtkWidget *content;
  AdwNavigationPage *page = step_page (_ ("Screen lock"), 4, _ ("Unlocks the phone and approves important actions. It is also "
                                       "the phone's password."), &content);
  GtkWidget *g = ns_group (content, NULL);
  ns_row_on_activate (ns_row (g, "dialpad-symbolic", "blue", _ ("PIN"), _ ("Digits only")), show_pin, NULL);
  if (ns_pattern_pad_available ())
    ns_row_on_activate (ns_row (g, "view-grid-symbolic", "blue", _ ("Pattern"), _ ("Join the dots with your finger")),
                        show_pattern, NULL);
  ns_row_on_activate (ns_row (g, "changes-allow-symbolic", "orange", _ ("No lock"), _ ("The phone always stays open")),
                      show_none, NULL);
  replace (page);
}

/* back to the lock step: the other kind of secret */
static void
lock_again (GtkWidget *row, gpointer data)
{
  show_lock ();
}

/* the secret is the account's password: the lock screen's kind follows (de.yesman.neo lock-type), then step 4 */
static void
secret_set (const char *kind, GtkWidget *content, const char *err)
{
  if (err) {
    say (content, err);
    return;
  }
  g_autoptr (GSettings) neo = ns_settings ("de.yesman.neo");
  if (neo && ns_has_key (neo, "lock-type"))
    g_settings_set_string (neo, "lock-type", kind);
  show_choice ();
}

typedef struct {
  GtkWidget *content, *pin, *again, *next;
  int        length;   /* the PIN's digits, kept for the lock screen (never the PIN) */
} Pin;

/* The lock screen submits a PIN at its length without OK once it knows it (it learns it from two unlocks of the same
 * length): the PIN just set tells it now, so the first unlock needs no OK either */
static void
pin_length_known (int length)
{
  g_autoptr (GSettings) lock = ns_settings ("mobi.phosh.shell.lockscreen");
  if (!lock || !ns_has_key (lock, "auto-unlock-length") || !ns_has_key (lock, "auto-unlock-last-length"))
    return;
  g_settings_set_int (lock, "auto-unlock-length", length);
  g_settings_set_int (lock, "auto-unlock-last-length", length);
}

static void
pin_set (JsonObject *root, const char *err, gpointer data)
{
  Pin *p = data;
  gtk_widget_set_sensitive (p->next, TRUE);
  if (!err)
    pin_length_known (p->length);
  secret_set ("pin", p->content, err);
}

static void
pin_next (GtkWidget *row, gpointer data)
{
  Pin *p = data;
  const char *pin = ns_row_value_get (p->pin), *again = ns_row_value_get (p->again);
  if (!pin || !*pin || g_strcmp0 (pin, again) != 0) {
    say (p->content, _ ("The two PINs are different: enter them again."));
    return;
  }
  p->length = (int) strlen (pin);
  g_autofree char *line = g_strconcat (pin, "\n", NULL);
  const char *args[] = { "pin", NULL };
  gtk_widget_set_sensitive (p->next, FALSE);
  ns_mc_run_bin (G_OBJECT (p->content), "minerva-setup", args, line, pin_set, p);
}

static void
show_pin (GtkWidget *row, gpointer data)
{
  GtkWidget *content;
  AdwNavigationPage *page = step_page (_ ("Choose the PIN"), 4, _ ("Digits only."), &content);
  Pin *p = g_new0 (Pin, 1);
  g_object_set_data_full (G_OBJECT (page), "ns-setup", p, g_free);
  p->content = content;
  GtkWidget *g = ns_group (content, NULL);
  p->pin = ns_row_value (g, _ ("PIN"), NULL, TRUE, NULL, NULL);
  p->again = ns_row_value (g, _ ("Again"), NULL, TRUE, NULL, NULL);
  ns_row_value_set_purpose (p->pin, GTK_INPUT_PURPOSE_PIN);
  ns_row_value_set_purpose (p->again, GTK_INPUT_PURPOSE_PIN);
  p->next = ns_row_button (ns_group (content, NULL), _ ("Next"), FALSE, pin_next, p);
  ns_row_on_activate (ns_row (ns_group (content, NULL), NULL, NULL, _ ("Choose another lock"), NULL),
                      lock_again, NULL);
  replace (page);
}

typedef struct {
  GtkWidget *content, *pad, *message;
  char      *first;   /* the pattern drawn the first time; NULL: none yet */
} Pattern;

static void
pattern_free (Pattern *p)
{
  g_free (p->first);
  g_free (p);
}

static void
pattern_set (JsonObject *root, const char *err, gpointer data)
{
  Pattern *p = data;
  if (err) {
    g_clear_pointer (&p->first, g_free);
    gtk_label_set_text (GTK_LABEL (p->message), _ ("Draw the pattern."));
  }
  secret_set ("pattern", p->content, err);
}

/* the finger was lifted: the first drawing, then the same again; a short one (libminerva-pattern's min_dots) is
 * none */
static void
pattern_finished (Pattern *p)
{
  NsPatternPad *pad = NS_PATTERN_PAD (p->pad);
  const char *digits = ns_pattern_pad_get_digits (pad);
  if (!ns_pattern_pad_complete (pad)) {
    ns_pattern_pad_set_error (pad, TRUE);
    gtk_label_set_text (GTK_LABEL (p->message), _ ("Too short: join more dots."));
    return;
  }
  if (!p->first) {
    p->first = g_strdup (digits);
    ns_pattern_pad_clear (pad);
    gtk_label_set_text (GTK_LABEL (p->message), _ ("Draw it again."));
    return;
  }
  if (g_strcmp0 (digits, p->first) != 0) {
    ns_pattern_pad_set_error (pad, TRUE);
    gtk_label_set_text (GTK_LABEL (p->message), _ ("That was a different pattern: draw it again."));
    return;
  }
  g_autofree char *line = g_strconcat (digits, "\n", NULL);
  const char *args[] = { "pattern", NULL };
  ns_pattern_pad_clear (pad);
  gtk_label_set_text (GTK_LABEL (p->message), _ ("One moment…"));
  ns_mc_run_bin (G_OBJECT (p->content), "minerva-setup", args, line, pattern_set, p);
}

static void
pattern_again (GtkWidget *row, gpointer data)
{
  Pattern *p = data;
  g_clear_pointer (&p->first, g_free);
  ns_pattern_pad_clear (NS_PATTERN_PAD (p->pad));
  gtk_label_set_text (GTK_LABEL (p->message), _ ("Draw the pattern."));
}

static void
show_pattern (GtkWidget *row, gpointer data)
{
  GtkWidget *content;
  AdwNavigationPage *page = step_page (_ ("Choose the pattern"), 4, _ ("Join the dots with your finger, then do it again the same way."),
                                       &content);
  Pattern *p = g_new0 (Pattern, 1);
  g_object_set_data_full (G_OBJECT (page), "ns-setup", p, (GDestroyNotify) pattern_free);
  p->content = content;
  p->message = ns_note (content, _ ("Draw the pattern."));
  p->pad = ns_pattern_pad_new ();
  gtk_widget_set_size_request (p->pad, NS_PATTERN_PAD_SIDE, NS_PATTERN_PAD_SIDE);
  gtk_widget_set_halign (p->pad, GTK_ALIGN_CENTER);
  g_signal_connect_swapped (p->pad, "finished", G_CALLBACK (pattern_finished), p);
  gtk_box_append (GTK_BOX (content), p->pad);
  GtkWidget *g = ns_group (content, NULL);
  ns_row_button (g, _ ("Start over"), FALSE, pattern_again, p);
  ns_row_on_activate (ns_row (g, NULL, NULL, _ ("Choose another lock"), NULL), lock_again, NULL);
  replace (page);
}

typedef struct {
  GtkWidget *content, *next;
} NoLock;

static void
none_set (JsonObject *root, const char *err, gpointer data)
{
  NoLock *n = data;
  gtk_widget_set_sensitive (n->next, TRUE);
  secret_set ("swipe", n->content, err);
}

static void
none_next (GtkWidget *row, gpointer data)
{
  NoLock *n = data;
  const char *args[] = { "none", NULL };
  gtk_widget_set_sensitive (n->next, FALSE);
  ns_mc_run_bin (G_OBJECT (n->content), "minerva-setup", args, NULL, none_set, n);
}

/* no lock: the account gets a password nobody knows, the phone never locks, the keys open by themselves at boot and
 * the sheets take a tap (minerva-setup none; owner 2026-11-30: who chooses it accepts that) */
static void
show_none (GtkWidget *row, gpointer data)
{
  GtkWidget *content;
  AdwNavigationPage *page = step_page (_ ("No lock"), 4, _ ("The phone never locks and the keys open by themselves at startup: whoever holds it "
                                       "uses it and approves important actions with a tap."), &content);
  NoLock *n = g_new0 (NoLock, 1);
  g_object_set_data_full (G_OBJECT (page), "ns-setup", n, g_free);
  n->content = content;
  GtkWidget *g = ns_group (content, NULL);
  n->next = ns_row_button (g, _ ("Use no lock"), TRUE, none_next, n);
  ns_row_on_activate (ns_row (g, NULL, NULL, _ ("Choose another lock"), NULL), lock_again, NULL);
  replace (page);
}

/* ---- 5. A new phone, or one that joins a federation ---- */

static void
show_choice (void)
{
  GtkWidget *content;
  AdwNavigationPage *page = step_page (_ ("This phone"), 5, _ ("Is it your first phone, or does it join the ones you already have?"),
                                       &content);
  GtkWidget *g = ns_group (content, NULL);
  ns_row_on_activate (ns_row (g, "phone-symbolic", "blue", _ ("New phone"), _ ("It makes your federation: no PC needed")),
                      show_contact, NULL);
  ns_row_on_activate (ns_row (g, "network-workgroup-symbolic", "blue", _ ("Join a federation"),
                              _ ("Your other phone lets it in")),
                      choose_join, NULL);
  replace (page);
}

/* a joining phone asks no contact card: the owner's card comes from the federation's address book */
static void
choose_join (GtkWidget *row, gpointer data)
{
  GtkWidget *content;
  joining = TRUE;
  replace (step_page (_ ("Setup"), 0, _ ("One moment…"), &content));
  join_start (content);
}

/* ---- 6. The owner's contact ---- */

typedef struct {
  GtkWidget *content, *name, *surname, *phone, *email, *next;
} Contact;

static void
contact_made (JsonObject *root, const char *err, gpointer data)
{
  Contact *c = data;
  gtk_widget_set_sensitive (c->next, TRUE);
  if (err) {
    say (c->content, err);
    return;
  }
  show_found ();
}

static void
contact_next (GtkWidget *row, gpointer data)
{
  Contact *c = data;
  const char *name = ns_row_value_get (c->name), *surname = ns_row_value_get (c->surname);
  const char *phone = ns_row_value_get (c->phone), *email = ns_row_value_get (c->email);
  if (!name || !*name) {
    say (c->content, _ ("Write at least your first name."));
    return;
  }
  g_autoptr (GStrvBuilder) b = g_strv_builder_new ();
  g_strv_builder_add_many (b, "create", name, NULL);
  if (surname && *surname)
    g_strv_builder_add (b, surname);
  g_strv_builder_add_many (b, "--id", owner_id, NULL);
  if (phone && *phone)
    g_strv_builder_add_many (b, "--phone", phone, NULL);
  if (email && *email)
    g_strv_builder_add_many (b, "--email", email, NULL);
  g_auto (GStrv) args = g_strv_builder_end (b);
  gtk_widget_set_sensitive (c->next, FALSE);
  ns_mc_run_bin (G_OBJECT (c->content), "minerva-contacts", (const char *const *) args, NULL, contact_made, c);
}

static void
show_contact (GtkWidget *row, gpointer data)
{
  GtkWidget *content;
  AdwNavigationPage *page = step_page (_ ("Who are you?"), 6, _ ("This is your contact card: your assistant will know the phone "
                                       "is yours."), &content);
  Contact *c = g_new0 (Contact, 1);
  g_object_set_data_full (G_OBJECT (page), "ns-setup", c, g_free);
  c->content = content;
  GtkWidget *g = ns_group (content, NULL);
  c->name = ns_row_value (g, _ ("Name"), NULL, FALSE, NULL, NULL);
  c->surname = ns_row_value (g, _ ("Surname"), NULL, FALSE, NULL, NULL);
  c->phone = ns_row_value (g, _ ("Phone"), NULL, FALSE, NULL, NULL);
  c->email = ns_row_value (g, _ ("Email"), NULL, FALSE, NULL, NULL);
  c->next = ns_row_button (ns_group (content, NULL), _ ("Next"), FALSE, contact_next, c);
  replace (page);
}

/* ---- 7. The address to open on the PC, and the code to type there ---- */

typedef struct {
  GtkWidget *content, *url, *code, *until, *again;
  GtkWidget *key;   /* joining: the key fingerprint on the air */
  guint      poll;  /* joining: the state read again until the key is on the air */
} Address;

static void
address_free (Address *a)
{
  if (a->poll)
    g_source_remove (a->poll);
  g_free (a);
}

static void
address_fill (AdwNavigationPage *page)
{
  Address *a = g_object_get_data (G_OBJECT (page), "ns-setup");
  g_autofree char *ip = ns_net_primary_ipv4 ();
  g_autofree char *url = ip ? g_strdup_printf ("http://%s%s", ip, setup_path) : NULL;
  gtk_label_set_text (GTK_LABEL (a->url), url ? url : _ ("The phone is not connected: go back to Wi-Fi."));
}

/* the code as it is now (minerva-setup code --watch: a new one when asked for, voided by wrong tries or expired; the
 * page's pairing once it used it) */
static void
code_seen (JsonObject *root, const char *err, gpointer data)
{
  Address *a = data;
  if (err) {            /* the service ended the watch: the setup is over, or it restarted */
    say (a->content, err);
    return;
  }
  if (json_object_get_boolean_member_with_default (root, "paired", FALSE)) {
    gtk_label_set_text (GTK_LABEL (a->code), "✓");
    gtk_label_set_text (GTK_LABEL (a->until), joining ? _ ("Your other phone is setting this one up…")
                                                      : _ ("The PC is connected: continue the setup on the page."));
    return;
  }
  gtk_label_set_text (GTK_LABEL (a->code), ns_json_str (root, "code"));
  if (joining) {        /* no code to type: the frame carries it */
    gtk_label_set_text (GTK_LABEL (a->until), "");
    return;
  }
  g_autoptr (GDateTime) end = g_date_time_new_from_unix_local (json_object_get_int_member_with_default (root, "expires", 0));
  g_autofree char *hm = end ? g_date_time_format (end, "%H:%M") : NULL;
  g_autofree char *until = g_strdup_printf (_ ("Valid once only, until %s."), hm ? hm : "?");
  gtk_label_set_text (GTK_LABEL (a->until), until);
}

/* a new code was asked for: the watch shows it */
static void
code_made (JsonObject *root, const char *err, gpointer data)
{
  Address *a = data;
  gtk_widget_set_sensitive (a->again, TRUE);
  if (err)
    say (a->content, err);
}

static void
code_new (GtkWidget *row, gpointer data)
{
  Address *a = data;
  const char *args[] = { "code", NULL };
  gtk_widget_set_sensitive (a->again, FALSE);
  ns_mc_run_bin (G_OBJECT (a->content), "minerva-setup", args, NULL, code_made, a);
}

static void
show_address (void)
{
  GtkWidget *content;
  AdwNavigationPage *page = step_page (_ ("Continue on the PC"), 7, _ ("On the PC, on the same network, open:"), &content);
  Address *a = g_new0 (Address, 1);
  g_object_set_data_full (G_OBJECT (page), "ns-setup", a, (GDestroyNotify) address_free);
  a->content = content;
  a->url = gtk_label_new (NULL);
  gtk_label_set_selectable (GTK_LABEL (a->url), TRUE);
  gtk_label_set_wrap (GTK_LABEL (a->url), TRUE);
  gtk_widget_add_css_class (a->url, "title-2");
  gtk_widget_add_css_class (a->url, "ns-setup-url");
  ns_row_widget (ns_group (content, NULL), NULL, a->url);
  ns_note (content, _ ("Then type this code on the page:"));
  a->code = gtk_label_new ("…");
  gtk_label_set_selectable (GTK_LABEL (a->code), TRUE);
  gtk_widget_add_css_class (a->code, "title-1");
  gtk_widget_add_css_class (a->code, "ns-setup-code");
  GtkWidget *g = ns_group (content, NULL);
  ns_row_widget (g, NULL, a->code);
  a->again = ns_row_button (g, _ ("New code"), FALSE, code_new, a);
  a->until = ns_note (content, "");
  ns_row_on_activate (ns_row (ns_group (content, NULL), "network-wireless-symbolic", "blue", _ ("Wi-Fi"),
                              _ ("Change network")), ns_page_wifi, NULL);
  ns_later_init (page, address_fill);
  ns_net_follow (page);
  replace (page);
  const char *watch[] = { "code", "--watch", NULL };
  ns_mc_watch_bin (G_OBJECT (content), "minerva-setup", watch, code_seen, a);
}

/* ---- 7, joining a federation: this phone asks over Bluetooth LE (its key on the air, the code as the frame's nonce)
 * and publishes its door on the LAN (`minerva-setup join`); a phone of the federation lets it in (its owner taps the
 * notification), and its web cockpit gives the PC the link to this phone's page, the code already in it. The address
 * and the code stay on screen: the PC can still open the page by hand. ---- */

static void state_polled (JsonObject *root, const char *err, gpointer data);

static gboolean
join_poll (gpointer data)
{
  Address *a = data;
  a->poll = 0;
  const char *args[] = { "state", NULL };
  ns_mc_run_bin (G_OBJECT (a->content), "minerva-setup", args, NULL, state_polled, a);
  return G_SOURCE_REMOVE;
}

/* the key on the air shows once pair-offer said it; until then the state is read again */
static void
state_polled (JsonObject *root, const char *err, gpointer data)
{
  Address *a = data;
  const char *key = root ? ns_json_str (root, "join_key") : "";
  if (key && *key) {
    g_autofree char *line = g_strdup_printf (_ ("On the air with the key %s"), key);
    gtk_label_set_text (GTK_LABEL (a->key), line);
    return;
  }
  if (err)
    say (a->content, err);
  gint64 every = root ? json_object_get_int_member_with_default (root, "join_poll_s", 0) : 0;
  if (every > 0)
    a->poll = g_timeout_add_seconds ((guint) every, join_poll, a);
}

static void
show_join (void)
{
  GtkWidget *content;
  AdwNavigationPage *page = step_page (_ ("Join the federation"), 7, _ ("This phone asks your other phone to let it in."),
                                       &content);
  Address *a = g_new0 (Address, 1);
  g_object_set_data_full (G_OBJECT (page), "ns-setup", a, (GDestroyNotify) address_free);
  a->content = content;
  GtkWidget *steps = ns_group (content, NULL);
  gtk_widget_set_focusable (ns_row (steps, "bluetooth-symbolic", "blue", _ ("1. On your other phone"),
                                    _ ("Tap the notification “A phone wants to join”, then “Admit”.")), FALSE);
  gtk_widget_set_focusable (ns_row (steps, "emblem-ok-symbolic", "blue", _ ("2. Here, nothing"),
                                    _ ("Your other phone sets this one up: the setup closes by itself.")), FALSE);
  a->key = ns_note (content, _ ("Going on the air…"));
  /* the code travels in the frame (the other phone uses it): kept for the watch, not shown */
  a->code = gtk_label_new ("…");
  a->until = ns_note (content, "");
  ns_row_on_activate (ns_row (ns_group (content, NULL), "network-wireless-symbolic", "blue", _ ("Wi-Fi"),
                              _ ("Change network")), ns_page_wifi, NULL);
  g_object_set_data_full (G_OBJECT (page), "ns-setup-code", g_object_ref_sink (a->code), g_object_unref);
  replace (page);
  const char *watch[] = { "code", "--watch", NULL };
  ns_mc_watch_bin (G_OBJECT (content), "minerva-setup", watch, code_seen, a);
  join_poll (a);
}

static void
join_started (JsonObject *root, const char *err, gpointer data)
{
  if (err) {
    say (data, err);
    return;
  }
  show_join ();
}

/* the join on (again, on a resume: the service keeps one), then its page */
static void
join_start (GtkWidget *content)
{
  const char *args[] = { "join", NULL };
  ns_mc_run_bin (G_OBJECT (content), "minerva-setup", args, NULL, join_started, content);
}

/* ---- 7. A new phone makes its federation: the CA made here, its identities signed and loaded, its federation
 * started (`minerva-setup found`, one line a step); owner 2026-12-07: "minted right on the phone, I don't want to
 * bother" ---- */

typedef struct {
  GtkWidget *content, *now, *again;
  gboolean   over;   /* the last line came: the program's end is no news */
} Found;

static void found_start (Found *f);

static void
found_line (JsonObject *root, const char *err, gpointer data)
{
  Found *f = data;
  if (f->over)
    return;
  const char *why = err ? err : (root ? ns_json_str (root, "error") : NULL);
  if (why && *why) {
    f->over = TRUE;
    gtk_label_set_text (GTK_LABEL (f->now), _ ("It did not work."));
    say (f->content, why);
    gtk_widget_set_visible (f->again, TRUE);
    return;
  }
  if (json_object_get_boolean_member_with_default (root, "done", FALSE) &&
      !json_object_has_member (root, "step")) {
    f->over = TRUE;
    signed_here = holds_ca = TRUE;
    show_backup ();
    return;
  }
  const char *step = ns_json_str (root, "step");
  gint64 done = json_object_get_int_member_with_default (root, "done", 0);
  gint64 of = json_object_get_int_member_with_default (root, "of", 0);
  g_autofree char *text = NULL;
  if (!g_strcmp0 (step, "ca"))
    text = g_strdup (_ ("Making your federation's certificate authority…"));
  else if (!g_strcmp0 (step, "load"))
    text = g_strdup_printf (_ ("Loading the identities: %d of %d"), (int) done, (int) of);
  else if (!g_strcmp0 (step, "card"))
    text = g_strdup (_ ("Signing your contact card…"));
  else if (!g_strcmp0 (step, "restart"))
    text = g_strdup_printf (_ ("Restarting the services: %d of %d"), (int) done, (int) of);
  else if (!g_strcmp0 (step, "federation"))
    text = g_strdup (_ ("Starting the federation…"));
  if (text)
    gtk_label_set_text (GTK_LABEL (f->now), text);
}

static void
found_again (GtkWidget *row, gpointer data)
{
  found_start (data);
}

static void
found_start (Found *f)
{
  f->over = FALSE;
  gtk_widget_set_visible (f->again, FALSE);
  say (f->content, "");
  gtk_label_set_text (GTK_LABEL (f->now), _ ("Starting…"));
  const char *args[] = { "found", NULL };
  ns_mc_watch_bin (G_OBJECT (f->content), "minerva-setup", args, found_line, f);
}

static void
show_found (void)
{
  GtkWidget *content;
  AdwNavigationPage *page = step_page (_ ("Your federation"), 7, _ ("The phone makes your federation and its keys, "
                                       "by itself. It takes a minute."), &content);
  Found *f = g_new0 (Found, 1);
  g_object_set_data_full (G_OBJECT (page), "ns-setup", f, g_free);
  f->content = content;
  f->now = ns_note (content, "");
  f->again = ns_row_button (ns_group (content, NULL), _ ("Try again"), FALSE, found_again, f);
  replace (page);
  found_start (f);
}

/* ---- 8. The CA's backup: the owner's choice (a file sealed with his passphrase, in Downloads) ---- */

typedef struct {
  GtkWidget *content, *pass, *again, *save, *skip, *saved, *next;
} Backup;

static void
backup_saved (JsonObject *root, const char *err, gpointer data)
{
  Backup *b = data;
  gtk_widget_set_sensitive (b->save, TRUE);
  if (err) {
    say (b->content, err);
    return;
  }
  g_autofree char *where = g_strdup_printf (_ ("Saved in %s. Keep it somewhere safe, away from the phone."),
                                            ns_json_str (root, "path"));
  gtk_label_set_text (GTK_LABEL (b->saved), where);
  gtk_widget_set_visible (b->save, FALSE);
  gtk_widget_set_visible (b->skip, FALSE);
  gtk_widget_set_visible (b->next, TRUE);
}

static void
backup_save (GtkWidget *row, gpointer data)
{
  Backup *b = data;
  const char *pass = ns_row_value_get (b->pass), *again = ns_row_value_get (b->again);
  if (g_strcmp0 (pass, again) != 0) {
    say (b->content, _ ("The two passphrases differ."));
    return;
  }
  g_autofree char *line = g_strdup_printf ("%s\n", pass ? pass : "");
  const char *args[] = { "backup", NULL };
  gtk_widget_set_sensitive (b->save, FALSE);
  ns_mc_run_bin (G_OBJECT (b->content), "minerva-setup", args, line, backup_saved, b);
}

static void
backup_skip (GtkWidget *row, gpointer data)
{
  show_remote ();
}

static void
show_backup (void)
{
  GtkWidget *content;
  AdwNavigationPage *page = step_page (_ ("Back up the keys"), 8, _ ("Optional. Only this phone holds your federation's "
                                       "keys: a copy lets you recover it if the phone is lost. The copy is sealed with a "
                                       "passphrase you choose, at least 12 characters."), &content);
  Backup *b = g_new0 (Backup, 1);
  g_object_set_data_full (G_OBJECT (page), "ns-setup", b, g_free);
  b->content = content;
  GtkWidget *g = ns_group (content, NULL);
  b->pass = ns_row_value (g, _ ("Passphrase"), NULL, TRUE, NULL, NULL);
  b->again = ns_row_value (g, _ ("Again"), NULL, TRUE, NULL, NULL);
  GtkWidget *acts = ns_group (content, NULL);
  b->save = ns_row_button (acts, _ ("Save the backup"), FALSE, backup_save, b);
  b->skip = ns_row_button (acts, _ ("Skip"), FALSE, backup_skip, b);
  b->next = ns_row_button (acts, _ ("Next"), FALSE, backup_skip, b);
  gtk_widget_set_visible (b->next, FALSE);
  b->saved = ns_note (content, "");
  replace (page);
}

/* ---- 9. Remote access: Tailscale's login link as a QR code to open on any device of the owner's (optional) ---- */

typedef struct {
  GtkWidget *content, *box;
} Remote;

static void
finished (JsonObject *root, const char *err, gpointer data)
{
  if (err)
    say (data, err);   /* the service closes this app when the setup ends */
}

static void
setup_finish (GtkWidget *content)
{
  const char *args[] = { "finish", NULL };
  ns_mc_run_bin (G_OBJECT (content), "minerva-setup", args, NULL, finished, content);
}

static void
remote_done (GtkWidget *row, gpointer data)
{
  setup_finish (((Remote *) data)->content);
}

static void
remote_joined (JsonObject *root, const char *err, gpointer data)
{
  Remote *r = data;
  if (err) {
    say (r->content, err);
    return;
  }
  setup_finish (r->content);
}

static void
remote_link (JsonObject *root, const char *err, gpointer data)
{
  Remote *r = data;
  if (err) {
    say (r->content, err);
    return;
  }
  const char *url = ns_json_str (root, "auth_url");
  if (!url || !*url) {           /* logged in already */
    setup_finish (r->content);
    return;
  }
  GtkWidget *qr = ns_qr_new (url);
  if (qr)
    gtk_box_append (GTK_BOX (r->box), qr);
  GtkWidget *link = gtk_label_new (url);
  gtk_label_set_selectable (GTK_LABEL (link), TRUE);
  gtk_label_set_wrap (GTK_LABEL (link), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (link), PANGO_WRAP_CHAR);
  gtk_box_append (GTK_BOX (r->box), link);
  const char *args[] = { "tailscale-wait", NULL };
  ns_mc_run_bin (G_OBJECT (r->content), "minerva-setup", args, NULL, remote_joined, r);
}

static void
show_remote (void)
{
  GtkWidget *content;
  AdwNavigationPage *page = step_page (_ ("Remote access"), 9, _ ("Optional. Scan the code with a device logged in to your "
                                       "Tailscale account to reach this phone's web cockpit from anywhere."), &content);
  Remote *r = g_new0 (Remote, 1);
  g_object_set_data_full (G_OBJECT (page), "ns-setup", r, g_free);
  r->content = content;
  r->box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
  gtk_widget_set_halign (r->box, GTK_ALIGN_CENTER);
  ns_row_widget (ns_group (content, NULL), NULL, r->box);
  ns_row_button (ns_group (content, NULL), _ ("Done"), FALSE, remote_done, r);
  replace (page);
  const char *args[] = { "tailscale", NULL };
  ns_mc_run_bin (G_OBJECT (content), "minerva-setup", args, NULL, remote_link, r);
}

/* ---- Where to start: the first step not done yet ---- */

static void
contact_known (JsonObject *root, const char *err, gpointer data)
{
  if (err)        /* no owner's card yet: the choice comes before it */
    show_choice ();
  else if (signed_here && holds_ca)
    show_backup ();
  else if (signed_here)   /* signed from the PC's page: it ends there */
    show_address ();
  else
    show_found ();
}

static void
state_known (JsonObject *root, const char *err, gpointer data)
{
  GtkWindow *win = data;
  if (err) {
    GtkWidget *content;
    AdwNavigationPage *page = step_page (_ ("Setup"), 0, _ ("The setup service does not answer."), &content);
    say (content, err);
    replace (page);
    return;
  }
  if (json_object_get_boolean_member_with_default (root, "done", FALSE)) {
    gtk_window_close (win);
    return;
  }
  g_free (owner_id);
  owner_id = g_strdup (ns_json_str (root, "owner_contact"));
  g_free (setup_path);
  setup_path = g_strdup (ns_json_str (root, "path"));
  g_free (assistant_name);
  assistant_name = g_strdup (ns_json_str (root, "assistant_name"));
  joining = json_object_get_boolean_member_with_default (root, "joining", FALSE);
  signed_here = json_object_get_boolean_member_with_default (root, "signed", FALSE);
  holds_ca = json_object_get_boolean_member_with_default (root, "has_ca", FALSE);
  if (!json_object_get_boolean_member_with_default (root, "named", FALSE)) {
    g_autoptr (GSettings) s = ns_settings ("de.yesman.NeoSettings");
    if (s && !g_settings_get_boolean (s, "setup-language-chosen"))
      show_language ();
    else
      show_name ();
  } else if (json_object_get_boolean_member_with_default (root, "pin", FALSE)) {
    /* the lock is set: the Wi-Fi step came before it (and the network is not known yet when a resumed setup
     * starts: ns-net's client is made on demand); a joining phone goes on with its join (it asks no card) */
    if (joining) {
      choose_join (NULL, NULL);
      return;
    }
    const char *args[] = { "get", owner_id, NULL };
    ns_mc_run_bin (G_OBJECT (win), "minerva-contacts", args, NULL, contact_known, NULL);
  } else if (ns_net_primary_ipv4 () == NULL) {
    show_wifi ();
  } else {
    show_lock ();
  }
}

void
ns_setup_open (GtkApplication *app)
{
  GtkWidget *win = adw_application_window_new (app);
  setup_win = GTK_WINDOW (win);
  gtk_window_set_title (GTK_WINDOW (win), _ ("Setup"));
  gtk_window_set_default_size (GTK_WINDOW (win), 360, 720);
  gtk_widget_add_css_class (win, "ns-window");
  /* the setup cannot be skipped (owner 2026-12-01: "full screen, no little buttons"): the whole screen, and no
   * window control (a window that is not deletable gets no close button in its header bars) */
  gtk_window_set_deletable (GTK_WINDOW (win), FALSE);
  gtk_window_fullscreen (GTK_WINDOW (win));
  ns_look_init (win);
  nav = ADW_NAVIGATION_VIEW (adw_navigation_view_new ());
  ns_ui_init (nav);
  adw_application_window_set_content (ADW_APPLICATION_WINDOW (win), GTK_WIDGET (nav));
  GtkWidget *content;
  replace (step_page (_ ("Setup"), 0, _ ("One moment…"), &content));
  gtk_window_present (GTK_WINDOW (win));
  const char *args[] = { "state", NULL };
  ns_mc_run_bin (G_OBJECT (win), "minerva-setup", args, NULL, state_known, win);
}
