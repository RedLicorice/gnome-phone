/* Shared pieces of the Contacts screens (ct-ui.h). */
#include "ct-ui.h"
#include "ct-mnv-core.h"

#include <glib/gi18n.h>
#include <neo.h>

GtkWidget *
ct_icon_button (const char *icon_name, const char *name)
{
  GtkWidget *button = neo_icon_button_new (icon_name);

  gtk_widget_set_valign (button, GTK_ALIGN_CENTER);
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
  return button;
}

GtkWidget *
ct_label (const char *text, const char *css_class)
{
  GtkWidget *label = gtk_label_new (text);

  gtk_widget_add_css_class (label, css_class);
  gtk_label_set_xalign (GTK_LABEL (label), 0);
  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
  return label;
}

/* Calls, texts, mail and maps leave the app as URIs to whatever handles their scheme (x-scheme-handler/tel and
 * the rest, as GNOME Contacts does): on this phone the Dialer and Messaging take tel: and sms: through their
 * GApplication "open", on another Mobian phone GNOME Calls and Chatty do. The app never talks to a modem itself. */
gboolean
ct_can_open_scheme (const char *scheme)
{
  g_autoptr(GAppInfo) app = g_app_info_get_default_for_uri_scheme (scheme);

  return app != NULL;
}

gboolean
ct_open_uri (GtkWidget *widget, const char *uri)
{
  g_autoptr(GError) error = NULL;
  g_autoptr(GdkAppLaunchContext) context = gdk_display_get_app_launch_context (gtk_widget_get_display (widget));

  if (!g_app_info_launch_default_for_uri (uri, G_APP_LAUNCH_CONTEXT (context), &error))
    {
      g_message ("contacts: nothing opens %s: %s", uri, error->message);
      return FALSE;
    }
  return TRUE;
}

void
ct_copy_text (GtkWidget *widget, const char *text)
{
  gdk_clipboard_set_text (gtk_widget_get_clipboard (widget), text);
}

CtNameOrder
ct_display_order (GSettings *settings)
{
  g_autofree char *order = g_settings_get_string (settings, "display-order");

  return g_str_equal (order, "last-name-first") ? CT_ORDER_ALTERNATIVE : CT_ORDER_PRIMARY;
}

CtNameOrder
ct_sort_order (GSettings *settings)
{
  g_autofree char *order = g_settings_get_string (settings, "sort-order");

  return g_str_equal (order, "last-name") ? CT_ORDER_ALTERNATIVE : CT_ORDER_PRIMARY;
}

gboolean
ct_book_shown (GSettings *settings, const char *book_uid)
{
  g_autofree char *filter = g_settings_get_string (settings, "contacts-to-display");
  g_auto(GStrv) hidden = NULL;

  if (!g_str_equal (filter, "custom"))
    return TRUE;
  hidden = g_settings_get_strv (settings, "hidden-books");
  return !g_strv_contains ((const char *const *) hidden, book_uid);
}

GPtrArray *
ct_shown_entries (CtStore *store, GSettings *settings)
{
  GPtrArray *entries = ct_store_dup_entries (store);

  for (guint i = entries->len; i > 0; i--)
    if (!ct_book_shown (settings, ((CtEntry *) entries->pdata[i - 1])->book_uid))
      g_ptr_array_remove_index_fast (entries, i - 1);
  return entries;
}

char *
ct_contacts_count (guint count, const char *account)
{
  /* contacts_count / contacts_count_with_account (§5.1.2) */
  if (account)
    return g_strdup_printf (g_dngettext (NULL, "%u contact · %s", "%u contacts · %s", count), count, account);
  return g_strdup_printf (g_dngettext (NULL, "%u contact", "%u contacts", count), count);
}

/* ---- the busy line ---- */

typedef struct {
  GtkWidget *spinner, *label;
  char *what, *slow;            /* "{s}" in @slow is the seconds so far */
  guint slow_s, timer;
  gint64 started;
} Busy;

static void
busy_free (gpointer data)
{
  Busy *busy = data;

  g_clear_handle_id (&busy->timer, g_source_remove);
  g_free (busy->what);
  g_free (busy->slow);
  g_free (busy);
}

static void
busy_draw (Busy *busy)
{
  guint seconds = (guint) ((g_get_monotonic_time () - busy->started) / G_USEC_PER_SEC);

  if (busy->slow && *busy->slow && seconds >= busy->slow_s)
    {
      g_autofree char *count = g_strdup_printf ("%u", seconds);
      g_autofree char *slow = NULL;
      const char *const pairs[] = { "s", count, NULL };

      slow = ct_mnv_format (busy->slow, pairs);
      gtk_label_set_text (GTK_LABEL (busy->label), slow);
    }
  else
    gtk_label_set_text (GTK_LABEL (busy->label), busy->what);
}

static gboolean
busy_tick (gpointer data)
{
  busy_draw (data);
  return G_SOURCE_CONTINUE;
}

GtkWidget *
ct_busy_new (void)
{
  Busy *busy = g_new0 (Busy, 1);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);

  busy->spinner = gtk_spinner_new ();
  busy->label = ct_label ("", "neo-row-sub");
  gtk_label_set_ellipsize (GTK_LABEL (busy->label), PANGO_ELLIPSIZE_NONE);
  gtk_label_set_wrap (GTK_LABEL (busy->label), TRUE);
  gtk_widget_set_hexpand (busy->label, TRUE);
  gtk_box_append (GTK_BOX (box), busy->spinner);
  gtk_box_append (GTK_BOX (box), busy->label);
  gtk_widget_add_css_class (box, "ct-busy");
  gtk_widget_set_visible (box, FALSE);
  g_object_set_data_full (G_OBJECT (box), "ct-busy", busy, busy_free);
  return box;
}

void
ct_busy_start (GtkWidget *box, const char *what, const char *slow, guint slow_s)
{
  Busy *busy = g_object_get_data (G_OBJECT (box), "ct-busy");
  gboolean same = busy->timer && !g_strcmp0 (busy->what, what);

  g_free (busy->what);
  g_free (busy->slow);
  busy->what = g_strdup (what ? what : "");
  busy->slow = g_strdup (slow);
  busy->slow_s = slow_s;
  if (!same)
    busy->started = g_get_monotonic_time ();      /* asked again with the same line: the clock keeps running */
  if (!busy->timer)
    busy->timer = g_timeout_add_seconds (1, busy_tick, busy);
  gtk_spinner_start (GTK_SPINNER (busy->spinner));
  gtk_widget_set_visible (box, TRUE);
  busy_draw (busy);
}

void
ct_busy_stop (GtkWidget *box)
{
  Busy *busy = g_object_get_data (G_OBJECT (box), "ct-busy");

  g_clear_handle_id (&busy->timer, g_source_remove);
  gtk_spinner_stop (GTK_SPINNER (busy->spinner));
  gtk_widget_set_visible (box, FALSE);
}

gboolean
ct_busy_active (GtkWidget *box)
{
  Busy *busy = g_object_get_data (G_OBJECT (box), "ct-busy");

  return busy->timer != 0;
}
