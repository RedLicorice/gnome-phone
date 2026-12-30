/* Adding calendars and a calendar's page (cal-accounts.h).
 *
 * Etar keeps calendars in Android's CalendarContract; here they are evolution-data-server's ESources, written
 * through its registry as GNOME Calendar and Evolution write them:
 *  - an offline calendar is a "local" calendar under "local-stub" (AddOfflineCalendarDialogFragment),
 *  - a CalDAV account is a "webdav" collection (Evolution's collection account): EDS's webdav collection backend
 *    discovers its calendars, keeps the list in step with the server and syncs them; the password is kept by
 *    e_source_store_password (the Secret Service). Etar hands this to DAVx⁵; its login screen ("Login with URL and
 *    user name", then "Create account") is what the page here follows,
 *  - a calendar's colour, name and visibility are ESourceSelectable's colour, the display name and :selected.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE             /* dladdr */
#endif
#include "cal-accounts.h"
#include "cal-color-picker.h"
#include "cal-dialogs.h"
#include "cal-page.h"
#include "cal-prefs.h"
#include "cal-store.h"
#include "cal-window.h"

#include <gio/gdesktopappinfo.h>
#include <glib/gi18n.h>
#include <neo.h>
#include <spongy-gtk.h>
#include <dlfcn.h>

/* --- a text field: what is wrong with it is told in a popup, never a line under it, and the field takes the focus */

static GtkWidget *
field_new (const char *hint, gboolean password, GtkInputPurpose purpose)
{
  GtkWidget *field = gtk_text_new ();

  gtk_text_set_visibility (GTK_TEXT (field), !password);
  gtk_text_set_input_purpose (GTK_TEXT (field), password ? GTK_INPUT_PURPOSE_PASSWORD : purpose);
  if (purpose == GTK_INPUT_PURPOSE_URL || purpose == GTK_INPUT_PURPOSE_EMAIL || password)
    gtk_text_set_input_hints (GTK_TEXT (field), GTK_INPUT_HINT_NO_SPELLCHECK | GTK_INPUT_HINT_LOWERCASE);
  gtk_text_set_placeholder_text (GTK_TEXT (field), hint);
  gtk_widget_add_css_class (field, "neo-field");
  gtk_accessible_update_property (GTK_ACCESSIBLE (field), GTK_ACCESSIBLE_PROPERTY_LABEL, hint, -1);
  return field;
}

static void
field_refuse (GtkWidget *field, const char *why)
{
  gtk_widget_grab_focus (field);
  neo_dialog_alert (field, why, NULL);
}

static char *
field_get (GtkWidget *field)
{
  return g_strstrip (g_strdup (gtk_editable_get_text (GTK_EDITABLE (field))));
}

/* "rgb(r,g,b)", as GNOME Calendar writes ESourceSelectable's colour (gdk_rgba_to_string) */
static char *
color_string (guint32 rgb)
{
  return g_strdup_printf ("rgb(%u,%u,%u)", (rgb >> 16) & 0xff, (rgb >> 8) & 0xff, rgb & 0xff);
}

static ESourceRegistry *
registry_of (GtkWidget *window)
{
  return cal_store_get_registry (cal_window_get_store (window));
}

/* --- Add offline calendar (AddOfflineCalendarDialogFragment) */

static void
on_offline_committed (GObject *registry, GAsyncResult *result, gpointer data)
{
  GtkWidget *window = data;
  g_autoptr(GError) error = NULL;

  if (!e_source_registry_commit_source_finish (E_SOURCE_REGISTRY (registry), result, &error))
    {
      g_warning ("add offline calendar: %s", error->message);
      neo_dialog_alert (window, _("The calendar could not be added."), error->message);
    }
  g_object_unref (window);
}

static void
add_offline (GtkWidget *window, const char *name)
{
  ESourceRegistry *registry = registry_of (window);
  g_autofree char *color = color_string (CAL_COLOR_PICKER_OFFLINE_DEFAULT);
  g_autoptr(ESource) source = NULL;
  ESourceBackend *calendar;

  if (!registry || !(source = e_source_new (NULL, NULL, NULL)))
    {
      neo_dialog_alert (window, _("The calendar could not be added."), NULL);
      return;
    }
  /* CalendarDataSource.buildLocalCalendarContentValues: visible, the colour of key "1"; GNOME Calendar's local
   * calendar: backend "local" under "local-stub" */
  e_source_set_display_name (source, name);
  e_source_set_parent (source, "local-stub");
  calendar = e_source_get_extension (source, E_SOURCE_EXTENSION_CALENDAR);
  e_source_backend_set_backend_name (calendar, "local");
  e_source_selectable_set_color (E_SOURCE_SELECTABLE (calendar), color);
  e_source_selectable_set_selected (E_SOURCE_SELECTABLE (calendar), TRUE);
  e_source_registry_commit_source (registry, source, NULL, on_offline_committed, g_object_ref (window));
}

/* only an empty name is refused */
static gboolean
offline_accept (NeoDialog *dialog, int response, gpointer field)
{
  if (response != NEO_RESPONSE_OK || *gtk_editable_get_text (GTK_EDITABLE (field)))
    return TRUE;
  field_refuse (field, _("Enter a calendar name!"));
  return FALSE;
}

static void
on_offline_response (NeoDialog *dialog, int response, GtkWidget *field)
{
  if (response == NEO_RESPONSE_OK)
    add_offline (GTK_WIDGET (gtk_widget_get_root (field)), gtk_editable_get_text (GTK_EDITABLE (field)));
}

static void
on_offline_activate (GtkText *text, NeoDialog *dialog)
{
  neo_dialog_respond (dialog, NEO_RESPONSE_OK);
}

void
cal_accounts_add_offline (GtkWidget *window)
{
  NeoDialog *dialog = neo_dialog_new (_("Add offline calendar"));
  GtkWidget *name = field_new (_("Name"), FALSE, GTK_INPUT_PURPOSE_FREE_FORM);

  gtk_text_set_input_hints (GTK_TEXT (name), GTK_INPUT_HINT_UPPERCASE_SENTENCES);
  g_signal_connect (name, "activate", G_CALLBACK (on_offline_activate), dialog);
  neo_dialog_set_content (dialog, name);
  neo_dialog_add_button (dialog, _("Cancel"), NEO_RESPONSE_CANCEL);
  neo_dialog_add_button (dialog, _("Add"), NEO_RESPONSE_OK);
  neo_dialog_set_accept (dialog, offline_accept, name);
  g_signal_connect (dialog, "response", G_CALLBACK (on_offline_response), name);
  neo_dialog_present (dialog, window);
  gtk_widget_grab_focus (name);
}

/* --- Add CalDAV calendar */

/* EDS's calendar backends and registry modules live in its private library directory (libedataserver-1.2's
 * privlibdir: /usr/lib/evolution-data-server on Debian, $libdir/evolution-data-server elsewhere). The CalDAV row
 * needs both the caldav calendar backend and the webdav collection module. */
static gboolean
eds_has (const char *relative)
{
  g_autoptr(GPtrArray) dirs = g_ptr_array_new_with_free_func (g_free);
  Dl_info info;

#ifdef CAL_EDS_PRIVLIBDIR
  g_ptr_array_add (dirs, g_strdup (CAL_EDS_PRIVLIBDIR));
#endif
  /* beside the libedataserver this app runs with */
  if (dladdr ((void *) e_source_new, &info) && info.dli_fname)
    {
      g_autofree char *libdir = g_path_get_dirname (info.dli_fname);

      g_ptr_array_add (dirs, g_build_filename (libdir, "evolution-data-server", NULL));
    }
  g_ptr_array_add (dirs, g_strdup ("/usr/lib/evolution-data-server"));
  g_ptr_array_add (dirs, g_strdup ("/usr/lib64/evolution-data-server"));
  g_ptr_array_add (dirs, g_strdup ("/usr/local/lib/evolution-data-server"));
  for (guint i = 0; i < dirs->len; i++)
    {
      g_autofree char *path = g_build_filename (dirs->pdata[i], relative, NULL);

      if (g_file_test (path, G_FILE_TEST_EXISTS))
        return TRUE;
    }
  return FALSE;
}

gboolean
cal_accounts_can_caldav (void)
{
  static int can = -1;

  if (can < 0)
    can = eds_has ("calendar-backends/libecalbackendcaldav.so")
          && eds_has ("registry-modules/module-webdav-backend.so");
  return can;
}

typedef struct {
  GtkWidget *window, *page;
  GtkWidget *url, *user, *password, *account;
  GtkWidget *login, *status, *found, *create_card, *create;
  GCancellable *cancellable;
  ESource *probe;               /* the discovery's source, not in the registry */
  char *uri;                    /* the URL discovered from */
  gboolean busy;
} Caldav;

static void
caldav_free (gpointer data)
{
  Caldav *caldav = data;

  g_cancellable_cancel (caldav->cancellable);
  g_object_unref (caldav->cancellable);
  g_clear_object (&caldav->probe);
  g_free (caldav->uri);
  g_free (caldav);
}

static void
caldav_status (Caldav *caldav, const char *text)
{
  gtk_label_set_label (GTK_LABEL (caldav->status), text ? text : "");
  gtk_widget_set_visible (caldav->status, text != NULL);
}

static void
caldav_busy (Caldav *caldav, gboolean busy)
{
  caldav->busy = busy;
  gtk_widget_set_sensitive (caldav->login, !busy);
  gtk_widget_set_sensitive (caldav->create, !busy);
  gtk_widget_set_sensitive (caldav->url, !busy);
  gtk_widget_set_sensitive (caldav->user, !busy);
  gtk_widget_set_sensitive (caldav->password, !busy);
}

/* the URL as typed, with https:// when it has no scheme (DAVx⁵ wants one; a bare host is meant as https) */
static GUri *
parse_url (const char *text)
{
  g_autofree char *full = strstr (text, "://") ? g_strdup (text) : g_strconcat ("https://", text, NULL);
  GUri *uri = g_uri_parse (full, SOUP_HTTP_URI_FLAGS, NULL);

  if (uri && (!g_uri_get_host (uri) || !*g_uri_get_host (uri)
              || (g_ascii_strcasecmp (g_uri_get_scheme (uri), "https") != 0
                  && g_ascii_strcasecmp (g_uri_get_scheme (uri), "http") != 0)))
    g_clear_pointer (&uri, g_uri_unref);
  return uri;
}

static void
set_auth (ESource *source, GUri *uri, const char *user)
{
  ESourceAuthentication *auth = e_source_get_extension (source, E_SOURCE_EXTENSION_AUTHENTICATION);
  ESourceSecurity *security = e_source_get_extension (source, E_SOURCE_EXTENSION_SECURITY);
  gboolean secure = g_ascii_strcasecmp (g_uri_get_scheme (uri), "https") == 0;

  e_source_authentication_set_host (auth, g_uri_get_host (uri));
  e_source_authentication_set_port (auth, g_uri_get_port (uri) > 0 ? g_uri_get_port (uri) : secure ? 443 : 80);
  e_source_authentication_set_user (auth, user);
  e_source_authentication_set_method (auth, "plain/password");
  e_source_authentication_set_remember_password (auth, TRUE);
  e_source_security_set_secure (security, secure);
  e_source_security_set_method (security, secure ? "tls" : "none");
}

static void
show_found (Caldav *caldav, GSList *found)
{
  GtkWidget *child, *group;

  while ((child = gtk_widget_get_first_child (caldav->found)))
    gtk_box_remove (GTK_BOX (caldav->found), child);
  group = neo_group_new (caldav->found, _("Calendars"));
  for (GSList *l = found; l; l = l->next)
    {
      EWebDAVDiscoveredSource *source = l->data;
      guint32 color = CAL_COLOR_PICKER_OFFLINE_DEFAULT;
      GdkRGBA rgba;
      GtkWidget *row;

      if (source->color && gdk_rgba_parse (&rgba, source->color))
        color = ((guint32) (rgba.red * 255) << 16) | ((guint32) (rgba.green * 255) << 8) | (guint32) (rgba.blue * 255);
      row = neo_row_new (group, NULL, NULL, source->display_name && *source->display_name ? source->display_name
                                                                                         : _("Unnamed calendar"), NULL);
      neo_row_set_leading (row, cal_dot_new (color, TRUE));
    }
  gtk_widget_set_visible (caldav->found, TRUE);
  gtk_widget_set_visible (caldav->create_card, TRUE);
  gtk_widget_set_visible (caldav->login, FALSE);
}

static void
on_discovered (GObject *object, GAsyncResult *result, gpointer data)
{
  Caldav *caldav = data;
  g_autoptr(GError) error = NULL;
  g_autofree char *pem = NULL;
  GTlsCertificateFlags certificate_errors = 0;
  GSList *found = NULL, *addresses = NULL;
  gboolean ok = e_webdav_discover_sources_finish (E_SOURCE (object), result, &pem, &certificate_errors, &found,
                                                   &addresses, &error);

  g_slist_free_full (addresses, g_free);
  if (!ok && g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;
  caldav_busy (caldav, FALSE);
  caldav_status (caldav, NULL);
  if (!ok)
    {
      if (g_error_matches (error, E_SOUP_SESSION_ERROR, SOUP_STATUS_UNAUTHORIZED)
          || g_error_matches (error, E_SOUP_SESSION_ERROR, SOUP_STATUS_FORBIDDEN))
        field_refuse (caldav->password, _("The server did not accept this user name and password."));
      else if (pem || certificate_errors)
        neo_dialog_alert (caldav->status, _("Server certificate not trusted"), NULL);
      else
        neo_dialog_alert (caldav->status, _("Could not reach the server"), error ? error->message : NULL);
      return;
    }
  if (!found)
    {
      neo_dialog_alert (caldav->status, _("The server has no calendars for this user."), NULL);
      return;
    }
  show_found (caldav, found);
  e_webdav_discover_free_discovered_sources (found);
}

static void
on_login (NeoPressable *button, Caldav *caldav)
{
  g_autofree char *text = field_get (caldav->url);
  g_autofree char *user = field_get (caldav->user);
  g_autofree char *password = g_strdup (gtk_editable_get_text (GTK_EDITABLE (caldav->password)));
  g_autoptr(GUri) uri = NULL;
  ENamedParameters *credentials;
  ESourceWebdav *webdav;

  if (caldav->busy)
    return;
  caldav_status (caldav, NULL);
  /* the first that is wrong */
  if (!*text || !(uri = parse_url (text)))
    {
      field_refuse (caldav->url, _("Enter a valid URL"));
      return;
    }
  if (!*user)
    {
      field_refuse (caldav->user, _("Enter a user name"));
      return;
    }
  if (!*password)
    {
      field_refuse (caldav->password, _("Enter a password"));
      return;
    }
  /* the discovery runs on a source of its own that is never saved: nothing is written before "Create account" */
  g_clear_object (&caldav->probe);
  caldav->probe = e_source_new (NULL, NULL, NULL);
  webdav = e_source_get_extension (caldav->probe, E_SOURCE_EXTENSION_WEBDAV_BACKEND);
  e_source_webdav_set_uri (webdav, uri);
  set_auth (caldav->probe, uri, user);
  g_free (caldav->uri);
  caldav->uri = g_uri_to_string (uri);
  credentials = e_named_parameters_new ();
  e_named_parameters_set (credentials, E_SOURCE_CREDENTIAL_USERNAME, user);
  e_named_parameters_set (credentials, E_SOURCE_CREDENTIAL_PASSWORD, password);
  caldav_busy (caldav, TRUE);
  caldav_status (caldav, _("Looking for calendars…"));
  e_webdav_discover_sources (caldav->probe, NULL, E_WEBDAV_DISCOVER_SUPPORTS_EVENTS, credentials,
                             caldav->cancellable, on_discovered, caldav);
  e_named_parameters_free (credentials);
  /* the account's name, as DAVx⁵ suggests it: the user name, with the host when it is not an address */
  if (!*gtk_editable_get_text (GTK_EDITABLE (caldav->account)))
    {
      g_autofree char *name = strchr (user, '@') ? g_strdup (user)
                                                 : g_strdup_printf ("%s@%s", user, g_uri_get_host (uri));

      gtk_editable_set_text (GTK_EDITABLE (caldav->account), name);
    }
}

typedef struct {
  Caldav *caldav;               /* gone once the page's cancellable is cancelled */
  GCancellable *cancellable;
  GtkWidget *window;
  ESource *collection;
} Create;

static void
create_free (Create *create)
{
  g_object_unref (create->cancellable);
  g_object_unref (create->window);
  g_object_unref (create->collection);
  g_free (create);
}

static void
on_collection_committed (GObject *registry, GAsyncResult *result, gpointer data)
{
  Create *create = data;
  g_autoptr(GError) error = NULL;

  if (!e_source_registry_commit_source_finish (E_SOURCE_REGISTRY (registry), result, &error))
    {
      g_warning ("add CalDAV account: %s", error->message);
      /* the password went in first: take it out again */
      e_source_delete_password (create->collection, NULL, NULL, NULL);
      if (!g_cancellable_is_cancelled (create->cancellable))
        {
          caldav_busy (create->caldav, FALSE);
          caldav_status (create->caldav, NULL);
          neo_dialog_alert (create->caldav->status, _("The account could not be added."), error->message);
        }
      create_free (create);
      return;
    }
  if (!g_cancellable_is_cancelled (create->cancellable))
    cal_window_pop (create->window);
  cal_window_toast (create->window, _("Account added. Its calendars appear once they are synchronized."));
  create_free (create);
}

static void
on_password_stored (GObject *source, GAsyncResult *result, gpointer data)
{
  Create *create = data;
  g_autoptr(GError) error = NULL;
  ESourceRegistry *registry = registry_of (create->window);

  if (!e_source_store_password_finish (E_SOURCE (source), result, &error) || !registry)
    {
      g_warning ("add CalDAV account: password: %s", error ? error->message : "no registry");
      if (!g_cancellable_is_cancelled (create->cancellable))
        {
          caldav_busy (create->caldav, FALSE);
          caldav_status (create->caldav, NULL);
          neo_dialog_alert (create->caldav->status, _("Password could not be saved"), NULL);
        }
      create_free (create);
      return;
    }
  e_source_registry_commit_source (registry, create->collection, NULL, on_collection_committed, create);
}

static void
on_create (NeoPressable *button, Caldav *caldav)
{
  g_autofree char *name = field_get (caldav->account);
  g_autofree char *user = field_get (caldav->user);
  g_autoptr(GUri) uri = g_uri_parse (caldav->uri, SOUP_HTTP_URI_FLAGS, NULL);
  Create *create;
  ESourceCollection *collection;

  if (caldav->busy || !uri)
    return;
  if (!*name)
    {
      field_refuse (caldav->account, _("Enter an account name"));
      return;
    }
  create = g_new0 (Create, 1);
  create->caldav = caldav;
  create->cancellable = g_object_ref (caldav->cancellable);
  create->window = g_object_ref (caldav->window);
  create->collection = e_source_new (NULL, NULL, NULL);
  /* Evolution's collection account for CalDAV: the "webdav" collection backend with the calendar URL, calendars
   * only (no address books, no mail) */
  e_source_set_display_name (create->collection, name);
  collection = e_source_get_extension (create->collection, E_SOURCE_EXTENSION_COLLECTION);
  e_source_backend_set_backend_name (E_SOURCE_BACKEND (collection), "webdav");
  e_source_collection_set_identity (collection, user);
  e_source_collection_set_calendar_url (collection, caldav->uri);
  e_source_collection_set_calendar_enabled (collection, TRUE);
  e_source_collection_set_contacts_enabled (collection, FALSE);
  e_source_collection_set_mail_enabled (collection, FALSE);
  set_auth (create->collection, uri, user);
  caldav_busy (caldav, TRUE);
  caldav_status (caldav, NULL);
  /* the password first, under the new account's uid, so the registry finds it when it first signs in */
  e_source_store_password (create->collection, gtk_editable_get_text (GTK_EDITABLE (caldav->password)), TRUE,
                           NULL, on_password_stored, create);
}

static void
show_login (Caldav *caldav)
{
  caldav_status (caldav, NULL);
  gtk_widget_set_visible (caldav->found, FALSE);
  gtk_widget_set_visible (caldav->create_card, FALSE);
  gtk_widget_set_visible (caldav->login, TRUE);
}

static void
on_caldav_url_changed (GtkEditable *editable, Caldav *caldav)
{
  /* a changed login is a new one: back to "Log in" */
  show_login (caldav);
}

static GtkWidget *
main_button (Caldav *caldav, const char *label, GCallback clicked)
{
  GtkWidget *button = neo_button_new (label, TRUE);

  gtk_widget_set_halign (button, GTK_ALIGN_END);
  g_signal_connect (button, "clicked", clicked, caldav);
  return button;
}

void
cal_accounts_add_caldav (GtkWidget *window)
{
  Caldav *caldav = g_new0 (Caldav, 1);
  GtkWidget *page = cal_page_new (window);
  GtkWidget *content = cal_page_column (CAL_PAGE (page), _("Add CalDAV calendar"), NULL);
  GtkWidget *card = gtk_box_new (GTK_ORIENTATION_VERTICAL, 10);

  caldav->window = window;
  caldav->page = page;
  caldav->cancellable = g_cancellable_new ();
  /* DAVx⁵'s "Login with URL and user name" */
  gtk_box_append (GTK_BOX (content), neo_group_title_new (_("Login with URL and user name")));
  caldav->url = field_new (_("Base URL"), FALSE, GTK_INPUT_PURPOSE_URL);
  caldav->user = field_new (_("User name"), FALSE, GTK_INPUT_PURPOSE_EMAIL);
  caldav->password = field_new (_("Password"), TRUE, GTK_INPUT_PURPOSE_PASSWORD);
  caldav->account = field_new (_("Account name"), FALSE, GTK_INPUT_PURPOSE_EMAIL);
  gtk_widget_add_css_class (card, "neo-card");
  gtk_widget_add_css_class (card, "neo-group");
  gtk_widget_add_css_class (card, "cal-fields");
  for (GtkWidget **f = (GtkWidget *[]) { caldav->url, caldav->user, caldav->password, NULL }; *f; f++)
    {
      g_signal_connect (*f, "changed", G_CALLBACK (on_caldav_url_changed), caldav);
      gtk_box_append (GTK_BOX (card), *f);
    }
  caldav->status = gtk_label_new (NULL);
  gtk_label_set_xalign (GTK_LABEL (caldav->status), 0);
  gtk_label_set_wrap (GTK_LABEL (caldav->status), TRUE);
  gtk_widget_add_css_class (caldav->status, "neo-row-sub");
  gtk_widget_add_css_class (caldav->status, "cal-field-note");
  gtk_widget_set_visible (caldav->status, FALSE);
  gtk_box_append (GTK_BOX (card), caldav->status);
  caldav->login = main_button (caldav, _("Log in"), G_CALLBACK (on_login));
  gtk_box_append (GTK_BOX (card), caldav->login);
  gtk_box_append (GTK_BOX (content), card);

  /* then what was found, the account's name and "Create account" */
  caldav->found = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_box_append (GTK_BOX (content), caldav->found);
  caldav->create_card = card = gtk_box_new (GTK_ORIENTATION_VERTICAL, 10);
  gtk_widget_add_css_class (card, "neo-card");
  gtk_widget_add_css_class (card, "neo-group");
  gtk_widget_add_css_class (card, "cal-fields");
  gtk_box_append (GTK_BOX (card), caldav->account);
  caldav->create = main_button (caldav, _("Create account"), G_CALLBACK (on_create));
  gtk_box_append (GTK_BOX (card), caldav->create);
  gtk_box_append (GTK_BOX (content), card);
  show_login (caldav);

  g_object_set_data_full (G_OBJECT (page), "cal-caldav", caldav, caldav_free);
  cal_window_push (window, page);
  gtk_widget_grab_focus (caldav->url);
}

/* --- a calendar's page (CalendarPreferences) */

typedef struct {
  GtkWidget *window, *cards;
  char *uid;
  gboolean local;
  GtkWidget *toggle, *dot, *count;
  gulong handler;
  CalStore *store;
  GCancellable *cancellable;
  ECalClient *client;           /* a connection of its own when the store has none (a hidden calendar) */
} CalendarPage;

static void
calendar_page_free (gpointer data)
{
  CalendarPage *page = data;

  g_signal_handler_disconnect (page->store, page->handler);
  g_object_unref (page->store);
  g_cancellable_cancel (page->cancellable);
  g_object_unref (page->cancellable);
  g_clear_object (&page->client);
  g_free (page->uid);
  g_free (page);
}

static ESource *
page_source (CalendarPage *page)
{
  ESourceRegistry *registry = registry_of (page->window);

  return registry ? e_source_registry_ref_source (registry, page->uid) : NULL;
}

static void
on_visible (GObject *toggle, GParamSpec *pspec, CalendarPage *page)
{
  cal_store_set_visible (page->store, page->uid, gtk_switch_get_active (GTK_SWITCH (toggle)));
}

static void
on_source_written (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr(GError) error = NULL;

  if (!e_source_write_finish (E_SOURCE (source), result, &error))
    g_warning ("calendar %s: %s", e_source_get_uid (E_SOURCE (source)), error->message);
}

static void
on_color_chosen (guint32 rgb, gpointer data)
{
  CalendarPage *page = data;
  g_autoptr(ESource) source = page_source (page);
  g_autofree char *color = color_string (rgb);

  if (!source || !e_source_has_extension (source, E_SOURCE_EXTENSION_CALENDAR))
    return;
  e_source_selectable_set_color (e_source_get_extension (source, E_SOURCE_EXTENSION_CALENDAR), color);
  e_source_write (source, NULL, on_source_written, NULL);
}

static void
show_color_picker (CalendarPage *page)
{
  const CalCalendar *calendar = cal_store_find_calendar (page->store, page->uid);
  int n;
  const guint32 *colors = cal_color_picker_default_colors (&n);

  if (calendar)
    cal_color_picker_show (page->window, _("Calendar color"), colors, n, calendar->color, on_color_chosen, page);
}

/* a calendar an account keeps in step with its server: its colour may come back from there */
static gboolean
synchronized (CalendarPage *page)
{
  g_autoptr(ESource) source = page_source (page);
  ESourceRegistry *registry = registry_of (page->window);
  g_autoptr(ESource) collection = source && registry ? e_source_registry_find_extension (registry, source,
                                                                                          E_SOURCE_EXTENSION_COLLECTION)
                                                     : NULL;

  return collection != NULL;
}

static void
on_color (GtkWidget *row, gpointer data)
{
  CalendarPage *page = data;

  /* CalendarColorPickerDialogX.useDefaultColors: an account without colours of its own gets the default ones,
   * after a warning that a sync may undo the change (its DAVx⁵ paragraph has nothing to say here) */
  if (!page->local && synchronized (page))
    {
      NeoDialog *dialog = neo_dialog_new (_("Sync may revert the color"));

      neo_dialog_add_button (dialog, _("I understand"), NEO_RESPONSE_OK);
      /* both at once, the warning over the palette (the picker fragment shows it as its colours load) */
      show_color_picker (page);
      neo_dialog_present (dialog, page->window);
      return;
    }
  show_color_picker (page);
}

static void
on_name_done (const char *text, gpointer data)
{
  CalendarPage *page = data;
  g_autoptr(ESource) source = NULL;

  if (!text || !(source = page_source (page)))
    return;
  e_source_set_display_name (source, text);
  e_source_write (source, NULL, on_source_written, NULL);
  neo_page_set_title (page->cards, *text ? text : _("Unnamed calendar"));
}

static void
on_name (GtkWidget *row, gpointer data)
{
  CalendarPage *page = data;
  const CalCalendar *calendar = cal_store_find_calendar (page->store, page->uid);

  cal_text_dialog (page->window, _("Change name"), calendar && calendar->name ? calendar->name : "", on_name_done,
                   page);
}

static void
on_removed (GObject *source, GAsyncResult *result, gpointer data)
{
  GtkWidget *window = data;
  g_autoptr(GError) error = NULL;

  if (!e_source_remove_finish (E_SOURCE (source), result, &error))
    {
      g_warning ("delete calendar: %s", error->message);
      neo_dialog_alert (window, _("The calendar could not be deleted."), error->message);
    }
  g_object_unref (window);
}

static void
on_delete_confirmed (int index, gpointer data)
{
  CalendarPage *page = data;
  g_autoptr(ESource) source = NULL;
  GtkWidget *window = page->window;

  if (index < 0 || !(source = page_source (page)) || !e_source_get_removable (source))
    return;
  e_source_remove (source, NULL, on_removed, g_object_ref (window));
  /* popBackStackImmediate: back to the list */
  cal_window_pop (window);
}

static void
on_delete (GtkWidget *row, gpointer data)
{
  CalendarPage *page = data;

  cal_confirm_dialog (page->window, _("Do you really want to delete this calendar?"), _("Delete calendar"),
                      on_delete_confirmed, page);
}

static void
on_configure (GtkWidget *row, gpointer data)
{
  g_app_info_launch (G_APP_INFO (g_object_get_data (G_OBJECT (row), "cal-app")), NULL, NULL, NULL);
}

static void
on_calendars_changed (CalStore *store, CalendarPage *page)
{
  const CalCalendar *calendar = cal_store_find_calendar (store, page->uid);

  if (!calendar)
    return;
  g_signal_handlers_block_matched (page->toggle, G_SIGNAL_MATCH_FUNC, 0, 0, NULL, on_visible, NULL);
  gtk_switch_set_active (GTK_SWITCH (page->toggle), calendar->visible);
  g_signal_handlers_unblock_matched (page->toggle, G_SIGNAL_MATCH_FUNC, 0, 0, NULL, on_visible, NULL);
  cal_dot_set (page->dot, calendar->color, TRUE);
  neo_page_set_title (page->cards, calendar->name && *calendar->name ? calendar->name : _("Unnamed calendar"));
}

static void
show_count (CalendarPage *page, int count)
{
  g_autofree char *text = g_strdup_printf (_("%d events"), count);

  gtk_label_set_label (GTK_LABEL (neo_row_get_title (page->count)), text);
}

static void
on_objects (GObject *client, GAsyncResult *result, gpointer data)
{
  CalendarPage *page = data;
  g_autoptr(GError) error = NULL;
  GSList *objects = NULL;

  /* an empty calendar answers FALSE without an error (no list to hand over): that is a count of 0 */
  if (!e_cal_client_get_object_list_finish (E_CAL_CLIENT (client), result, &objects, &error) && error)
    {
      if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        g_warning ("calendar %s: no count: %s", page->uid, error->message);
      return;
    }
  /* Events._COUNT for the calendar: every VEVENT, a moved occurrence of a series being one of its own */
  show_count (page, (int) g_slist_length (objects));
  g_slist_free_full (objects, g_object_unref);
}

static void
count_events (CalendarPage *page, ECalClient *client)
{
  e_cal_client_get_object_list (client, "#t", page->cancellable, on_objects, page);
}

static void
on_connected (GObject *source, GAsyncResult *result, gpointer data)
{
  CalendarPage *page = data;
  g_autoptr(GError) error = NULL;
  EClient *client = e_cal_client_connect_finish (result, &error);

  if (!client)
    {
      if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        g_warning ("calendar %s: no count: %s", page->uid, error->message);
      return;
    }
  page->client = E_CAL_CLIENT (client);
  count_events (page, page->client);
}

/* the account's label for "%s account": what kind of account EDS keeps it in (Etar: the sync adapter's label) */
static char *
account_label (CalendarPage *page, const CalCalendar *calendar)
{
  g_autoptr(ESource) source = page_source (page);
  ESourceRegistry *registry = registry_of (page->window);
  g_autoptr(ESource) collection = source ? e_source_registry_find_extension (registry, source,
                                                                              E_SOURCE_EXTENSION_COLLECTION)
                                         : NULL;
  static const struct { const char *backend, *label; } labels[] = {
    { "google", N_("Google") }, { "webdav", N_("CalDAV") }, { "caldav", N_("CalDAV") },
    { "owncloud", N_("Nextcloud") }, { "outlook", N_("Outlook") }, { "microsoft365", N_("Microsoft 365") },
    { "ews", N_("Exchange") }, { "yahoo", N_("Yahoo") }, { "webcal", N_("Web calendar") },
    { "contacts", N_("Contacts") }, { "weather", N_("Weather") },
  };
  const char *backend = NULL;

  if (collection)
    backend = e_source_backend_get_backend_name (e_source_get_extension (collection, E_SOURCE_EXTENSION_COLLECTION));
  else if (source && e_source_has_extension (source, E_SOURCE_EXTENSION_CALENDAR))
    backend = e_source_backend_get_backend_name (e_source_get_extension (source, E_SOURCE_EXTENSION_CALENDAR));
  for (guint i = 0; backend && i < G_N_ELEMENTS (labels); i++)
    if (g_str_equal (backend, labels[i].backend))
      return g_strdup (_(labels[i].label));
  return g_strdup (calendar->account);
}

/* "Configure calendar in %s": an account from GNOME Online Accounts opens its settings panel, when the system has
 * one (Etar opens the sync adapter's app); none for any other */
static GDesktopAppInfo *
configure_app (CalendarPage *page)
{
  g_autoptr(ESource) source = page_source (page);
  ESourceRegistry *registry = registry_of (page->window);
  g_autoptr(ESource) goa = source ? e_source_registry_find_extension (registry, source, E_SOURCE_EXTENSION_GOA)
                                  : NULL;

  return goa ? g_desktop_app_info_new ("gnome-online-accounts-panel.desktop") : NULL;
}

GtkWidget *
cal_calendar_page_new (GtkWidget *window, const CalCalendar *calendar)
{
  CalendarPage *data = g_new0 (CalendarPage, 1);
  g_autoptr(ESource) source = NULL;
  g_autoptr(GDesktopAppInfo) configure = NULL;
  GtkWidget *page = cal_page_new (window), *content, *group, *row;

  data->window = window;
  content = cal_page_column (CAL_PAGE (page), calendar->name && *calendar->name ? calendar->name : _("Unnamed calendar"),
                             &data->cards);
  data->uid = g_strdup (calendar->uid);
  data->store = g_object_ref (cal_window_get_store (window));
  data->cancellable = g_cancellable_new ();
  source = page_source (data);
  data->local = source && e_source_has_extension (source, E_SOURCE_EXTENSION_CALENDAR)
                && g_strcmp0 (e_source_backend_get_backend_name (e_source_get_extension (source,
                                                                                         E_SOURCE_EXTENSION_CALENDAR)),
                              "local") == 0;
  g_object_set_data_full (G_OBJECT (page), "cal-calendar", data, calendar_page_free);

  /* "Manage notifications" is left out: it opens Android's settings page of the calendar's notification channel,
   * and reminders here are one notification source for the whole app, with no per-calendar settings to open */
  group = neo_group_new (content, NULL);
  data->toggle = neo_row_new_switch (group, _("Display events"), NULL, calendar->visible, NULL);
  g_signal_connect (data->toggle, "notify::active", G_CALLBACK (on_visible), data);
  row = neo_row_new (group, NULL, NULL, _("Color"), NULL);
  data->dot = cal_dot_new (calendar->color, TRUE);
  neo_row_add_suffix (row, data->dot);
  neo_row_on_activate (row, on_color, data);

  /* Change name and Delete calendar: an offline calendar's only */
  if (data->local)
    neo_row_on_activate (neo_row_new (group, NULL, NULL, _("Change name"), NULL), on_name, data);
  else if ((configure = configure_app (data)))
    {
      g_autofree char *title = g_strdup_printf (_("Configure calendar in %s"),
                                                g_app_info_get_display_name (G_APP_INFO (configure)));

      row = neo_row_new (group, NULL, NULL, title, NULL);
      g_object_set_data_full (G_OBJECT (row), "cal-app", g_object_ref (configure), g_object_unref);
      neo_row_on_activate (row, on_configure, NULL);
    }

  /* Calendar information: the number of events, the account */
  group = neo_group_new (content, _("Calendar information"));
  data->count = neo_row_new (group, "cal-calendar-symbolic", "blue", NULL, NULL);
  if (data->local)
    neo_row_new (group, "cal-account-symbolic", "grey", _("Offline calendar"), NULL);
  else
    {
      g_autofree char *label = account_label (data, calendar);
      g_autofree char *title = g_strdup_printf (_("%s account"), label);

      neo_row_new (group, "cal-account-symbolic", "grey", title, NULL);
    }
  if (data->local && source && e_source_get_removable (source))
    {
      row = neo_row_new (neo_group_new (content, NULL), "cal-delete-symbolic", "red", _("Delete calendar"), NULL);
      gtk_widget_add_css_class (neo_row_get_title (row), "neo-danger");
      neo_row_on_activate (row, on_delete, data);
    }
  /* the count: from the store's connection, or one of the page's own for a calendar that is not shown */
  if (cal_store_get_client (data->store, data->uid))
    count_events (data, cal_store_get_client (data->store, data->uid));
  else if (source)
    e_cal_client_connect (source, E_CAL_CLIENT_SOURCE_TYPE_EVENTS, 30, data->cancellable, on_connected, data);

  data->handler = g_signal_connect (data->store, "calendars-changed", G_CALLBACK (on_calendars_changed), data);
  return page;
}
