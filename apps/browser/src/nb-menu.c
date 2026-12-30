/* nb-menu: the menu, a link's menu (spec/jelly.md §5.1), "Send to" (§5.3) and the add-shortcut dialog (§7.2). */
#include "nb.h"
#include "nb-widgets.h"

#include <neo.h>

/* ==== the menu ==== */

static void
go_back (gpointer data)
{
  webkit_web_view_go_back (((NbTab *) data)->view);
}

static void
go_forward (gpointer data)
{
  webkit_web_view_go_forward (((NbTab *) data)->view);
}

static void
reload (gpointer data)
{
  webkit_web_view_reload (((NbTab *) data)->view);
}

static void
add_favorite (gpointer data)
{
  NbTab *t = data;

  nb_tab_add_favorite (t, webkit_web_view_get_title (t->view), webkit_web_view_get_uri (t->view));
}

static void
share (gpointer data)
{
  NbTab *t = data;

  nb_send_to (t, webkit_web_view_get_uri (t->view));
}

static void
new_tab (gpointer data)
{
  nb_open_tab (NULL, FALSE, NULL, NULL);
}

static void
new_incognito_tab (gpointer data)
{
  nb_open_tab (NULL, TRUE, NULL, NULL);
}

static void
open_favorites (gpointer data)
{
  nb_tab_push_page (data, nb_favorites_page_new (data));
}

static void
open_history (gpointer data)
{
  nb_tab_push_page (data, nb_history_page_new (data));
}

static void
open_downloads (gpointer data)
{
  nb_tab_push_page (data, nb_downloads_page_new (data));
}

static void
add_shortcut (gpointer data)
{
  nb_shortcut_dialog (data);
}

static void
find_in_page (gpointer data)
{
  nb_urlbar_set_finding (data, TRUE);
}

static void
on_desktop (gboolean checked, gpointer data)
{
  /* the page loads again: the menu goes, to show it */
  nb_menu_close (data);
  nb_tab_set_desktop (data, checked);
}

static void
print_page (gpointer data)
{
  nb_tab_print (data);
}

static void
open_desktop_shortcuts (gpointer data)
{
  nb_tab_push_page (data, nb_desktop_shortcuts_page_new (data));
}

static void
open_settings (gpointer data)
{
  nb_tab_push_page (data, nb_settings_page_new (data));
}

static void
on_menu_destroy (GtkWidget *menu, NbTab *t)
{
  t->menu = NULL;
  nb_tab_sync_back (t);
}

void
nb_menu_close (NbTab *t)
{
  if (!t->menu)
    return;
  g_signal_handlers_disconnect_by_data (t->menu, t);
  t->menu = NULL;
  neo_menu_dismiss (t->win);
  nb_tab_sync_back (t);
}

void
nb_menu_open (NbTab *t)
{
  gboolean page = t->view && webkit_web_view_get_uri (t->view);

  if (t->menu)
    return;
  nb_urlbar_stop_editing (t);
  NeoMenu *m = neo_menu_new ();
  neo_menu_append_icon (m, "jelly-back-symbolic", _ ("Go back"),
                        t->view && webkit_web_view_can_go_back (t->view) ? go_back : NULL, t);
  neo_menu_append_icon (m, "jelly-forward-symbolic", _ ("Go forward"),
                        t->view && webkit_web_view_can_go_forward (t->view) ? go_forward : NULL, t);
  neo_menu_append_icon (m, "jelly-refresh-symbolic", _ ("Refresh page"), t->view ? reload : NULL, t);
  neo_menu_append_icon (m, "jelly-heart-plus-symbolic", _ ("Add to favorites"), page ? add_favorite : NULL, t);
  neo_menu_append_icon (m, "jelly-share-symbolic", _ ("Share"), page ? share : NULL, t);
  neo_menu_append (m, _ ("New tab"), new_tab, t);
  neo_menu_append (m, _ ("Incognito tab"), new_incognito_tab, t);
  neo_menu_append (m, _ ("Favorites"), open_favorites, t);
  neo_menu_append (m, _ ("History"), open_history, t);
  neo_menu_append (m, _ ("Downloads"), open_downloads, t);
  neo_menu_append (m, _ ("Add shortcut"), page ? add_shortcut : NULL, t);
  neo_menu_append (m, _ ("Find in page"), find_in_page, t);
  neo_menu_append_check (m, _ ("Desktop site"), t->desktop, on_desktop, t);
  neo_menu_append (m, _ ("Print"), t->view ? print_page : NULL, t);
  neo_menu_append (m, _ ("Desktop shortcuts"), open_desktop_shortcuts, t);
  neo_menu_append (m, _ ("Settings"), open_settings, t);
  t->menu = GTK_WIDGET (m);
  g_signal_connect (m, "destroy", G_CALLBACK (on_menu_destroy), t);
  neo_menu_present (m, t->more, NEO_MENU_END);
  nb_tab_sync_back (t);
}

/* ==== a link's or an image's menu (§5.1) ==== */

typedef struct {
  NbTab *t;
  char  *url;
} Link;

static void
link_free (gpointer data)
{
  Link *l = data;
  g_free (l->url);
  g_free (l);
}

static void
link_new_tab (gpointer data)
{
  Link *l = data;
  nb_open_tab (l->url, l->t->incognito, NULL, NULL);
}

static void
link_share (gpointer data)
{
  Link *l = data;
  nb_send_to (l->t, l->url);
}

static void
link_favorite (gpointer data)
{
  Link *l = data;
  nb_tab_add_favorite (l->t, l->url, l->url);
}

static void
link_download (gpointer data)
{
  Link *l = data;
  nb_tab_ask_download (l->t, l->url, NULL);
}

void
nb_link_menu (NbTab *t, const char *url, gboolean image, double x, double y)
{
  NeoMenu *m = neo_menu_new ();
  Link *l = g_new0 (Link, 1);

  l->t = t;
  l->url = g_strdup (url);
  g_object_set_data_full (G_OBJECT (m), "nb-link", l, link_free);
  neo_menu_set_header (m, url);
  neo_menu_append (m, _ ("Open in new tab"), link_new_tab, l);
  neo_menu_append (m, _ ("Share"), link_share, l);
  neo_menu_append (m, _ ("Add to favorites"), link_favorite, l);
  if (image)
    neo_menu_append (m, _ ("Download"), link_download, l);
  neo_menu_present_at (m, GTK_WIDGET (t->view), x, y);
}

/* ==== Send to (§5.3): the targets this phone has ==== */

typedef struct {
  NbTab     *t;
  char      *url;
  NeoDialog *dialog;
  GAppInfo  *app;         /* NULL: Copy link */
  char      *scheme;
} SendTarget;

static void
target_free (gpointer data)
{
  SendTarget *s = data;
  g_free (s->url);
  g_free (s->scheme);
  g_clear_object (&s->app);
  g_free (s);
}

static void
on_send (GtkWidget *row, gpointer data)
{
  SendTarget *s = data;

  if (!s->app) {
    gdk_clipboard_set_text (gtk_widget_get_clipboard (s->t->win), s->url);
    nb_tab_snackbar (s->t, _ ("Link copied"), NULL, NULL, NULL);
  } else {
    g_autofree char *body = g_uri_escape_string (s->url, NULL, TRUE);
    g_autofree char *uri = g_strdup_printf ("%s:?body=%s", s->scheme, body);
    GList *uris = g_list_append (NULL, uri);
    g_autoptr (GdkAppLaunchContext) ctx = gdk_display_get_app_launch_context (gtk_widget_get_display (s->t->win));
    g_app_info_launch_uris (s->app, uris, G_APP_LAUNCH_CONTEXT (ctx), NULL);
    g_list_free (uris);
  }
  neo_dialog_respond (s->dialog, NEO_RESPONSE_CANCEL);
}

static void
add_target (GtkWidget *list, NeoDialog *dialog, NbTab *t, const char *url, GAppInfo *app, const char *scheme)
{
  SendTarget *s = g_new0 (SendTarget, 1);
  GtkWidget *row = neo_row_new (list, app ? "jelly-share-symbolic" : "jelly-external-symbolic", app ? "green" : "blue",
                                app ? g_app_info_get_name (app) : _ ("Copy link"), NULL);

  s->t = t;
  s->url = g_strdup (url);
  s->dialog = dialog;
  s->app = app ? g_object_ref (app) : NULL;
  s->scheme = g_strdup (scheme);
  if (app && g_app_info_get_icon (app)) {
    GtkWidget *icon = gtk_image_new_from_gicon (g_app_info_get_icon (app));
    gtk_image_set_pixel_size (GTK_IMAGE (icon), 40);
    neo_row_set_leading (row, icon);
  }
  g_object_set_data_full (G_OBJECT (row), "nb-target", s, target_free);
  neo_row_on_activate (row, on_send, s);
}

void
nb_send_to (NbTab *t, const char *url)
{
  NeoDialog *d = neo_dialog_new (_ ("Send to"));
  GtkWidget *list = neo_dialog_add_list (d);
  static const char *const schemes[] = { "sms", "mailto" };

  add_target (list, d, t, url, NULL, NULL);
  for (guint i = 0; i < G_N_ELEMENTS (schemes); i++) {
    g_autofree char *type = g_strdup_printf ("x-scheme-handler/%s", schemes[i]);
    GList *apps = g_app_info_get_all_for_type (type);
    for (GList *l = apps; l; l = l->next)
      if (g_app_info_should_show (l->data))
        add_target (list, d, t, url, l->data, schemes[i]);
    g_list_free_full (apps, g_object_unref);
  }
  neo_dialog_add_button (d, _ ("Cancel"), NEO_RESPONSE_CANCEL);
  neo_dialog_present (d, t->win);
}

/* ==== the add-shortcut dialog (§7.2) ==== */

typedef struct {
  NbTab      *t;
  char       *name;
  char       *url;
  GdkTexture *icon;
} PinRequest;

static void
pin_free (gpointer data)
{
  PinRequest *p = data;
  g_free (p->name);
  g_free (p->url);
  g_clear_object (&p->icon);
  g_free (p);
}

static void
on_pin_response (NeoDialog *d, int response, PinRequest *p)
{
  g_autoptr (GError) error = NULL;

  if (response != NEO_RESPONSE_OK || nb_add_shortcut (p->name, p->url, p->icon, &error))
    return;
  g_message ("neo-browser: shortcut not written: %s", error->message);
  neo_dialog_alert (p->t->win, _ ("Shortcut not added"), error->message);
}

void
nb_shortcut_dialog (NbTab *t)
{
  if (!t->view || !webkit_web_view_get_uri (t->view))
    return;
  PinRequest *p = g_new0 (PinRequest, 1);
  NeoDialog *d = neo_dialog_new (_ ("Add to home screen"));
  const char *title = webkit_web_view_get_title (t->view);
  GdkTexture *favicon = nb_tab_favicon (t);

  p->t = t;
  p->url = g_strdup (webkit_web_view_get_uri (t->view));
  p->name = g_strdup (title && *title ? title : p->url);
  p->icon = favicon ? g_object_ref (favicon) : NULL;

  /* what it will look like there: the icon over the name */
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
  GtkWidget *icon = favicon ? gtk_image_new_from_paintable (GDK_PAINTABLE (favicon))
                            : gtk_image_new_from_icon_name ("de.yesman.Browser");
  gtk_image_set_pixel_size (GTK_IMAGE (icon), 56);
  gtk_box_append (GTK_BOX (box), icon);
  GtkWidget *name = nb_label (p->name, "neo-row-title");
  gtk_widget_set_halign (name, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (box), name);
  neo_dialog_set_content (d, box);
  neo_dialog_add_button (d, _ ("Cancel"), NEO_RESPONSE_CANCEL);
  neo_dialog_add_button (d, _ ("Add"), NEO_RESPONSE_OK);
  g_object_set_data_full (G_OBJECT (d), "nb-pin", p, pin_free);
  g_signal_connect (d, "response", G_CALLBACK (on_pin_response), p);
  neo_dialog_present (d, t->win);
}
