/* Neo Prompt's small helpers: see np-ui.h. */
#include "np-ui.h"

#include <neo.h>
#include <spongy-gtk.h>
#include <string.h>

GtkWidget *
np_column (GtkWidget **column)
{
  GtkWidget *scroller = spongy_scroll_view_new ();

  *column = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (*column, "neo-column");
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroller), *column);
  gtk_widget_set_vexpand (scroller, TRUE);
  return scroller;
}

GtkWidget *
np_text_scroller (GtkWidget *view)
{
  GtkWidget *scroller = gtk_scrolled_window_new ();

  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroller), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scroller), view);
  gtk_widget_set_vexpand (scroller, TRUE);
  return scroller;
}

void
np_set_mono (GtkWidget *view, gboolean mono)
{
  gtk_text_view_set_monospace (GTK_TEXT_VIEW (view), mono);
  if (mono)
    gtk_widget_add_css_class (view, "neo-tabular");
  else
    gtk_widget_remove_css_class (view, "neo-tabular");
}

/* `mono`: any widget of the window with .neo-tabular */
char *
np_mono_family (GtkWidget *mono)
{
  PangoContext *context = gtk_widget_get_pango_context (mono);

  return g_strdup (pango_font_description_get_family (pango_context_get_font_description (context)));
}

void
np_set_name (GtkWidget *widget, const char *name)
{
  gtk_accessible_update_property (GTK_ACCESSIBLE (widget), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
}

const char *
np_short_path (const char *path)
{
  const char *home = g_get_home_dir ();
  static char buffer[512];

  if (!path)
    return "";
  if (home && g_str_has_prefix (path, home))
    {
      g_snprintf (buffer, sizeof buffer, "~%s", path + strlen (home));
      return buffer;
    }
  return path;
}
