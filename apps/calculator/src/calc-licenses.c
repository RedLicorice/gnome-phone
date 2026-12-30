/* calc-licenses: see calc-licenses.h */
#include "calc-licenses.h"

#include <glib/gi18n.h>
#include <string.h>
#include <neo.h>

#define PAGE "/de/yesman/Calculator/licenses.html"

/* the text between `open` and the next `close` from *pos on, stripped, or NULL; moves *pos past it */
static char *
element_text (const char **pos, const char *open, const char *close)
{
  const char *start = strstr (*pos, open), *end;

  if (!start)
    return NULL;
  start += strlen (open);
  end = strstr (start, close);
  if (!end)
    return NULL;
  *pos = end + strlen (close);
  return g_strstrip (g_strndup (start, end - start));
}

GtkWidget *
calc_licenses_new (GCallback back, gpointer data)
{
  GtkWidget *content, *page = neo_page_new (_("Open source licenses"), back, data, &content);
  g_autoptr (GBytes) bytes = g_resources_lookup_data (PAGE, 0, NULL);
  g_autofree char *html = g_strndup (g_bytes_get_data (bytes, NULL), g_bytes_get_size (bytes));
  const char *pos = html;
  g_autofree char *heading = element_text (&pos, "<h3>", "</h3>");
  GtkWidget *files = neo_group_new (content, heading), *card, *notice;
  g_autofree char *text = NULL;
  char *file;

  /* plain text in each (no entities) */
  while ((file = element_text (&pos, "<li>", "</li>"))) {
    neo_row_new (files, NULL, NULL, file, NULL);
    g_free (file);
  }
  text = element_text (&pos, "<pre>", "</pre>");
  notice = gtk_label_new (text);
  gtk_label_set_xalign (GTK_LABEL (notice), 0);
  gtk_label_set_wrap (GTK_LABEL (notice), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (notice), PANGO_WRAP_WORD_CHAR);
  gtk_widget_add_css_class (notice, "neo-row-sub");
  card = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (card, "neo-card");
  gtk_widget_add_css_class (card, "neo-group");
  gtk_widget_add_css_class (card, "neo-row");
  gtk_box_append (GTK_BOX (card), notice);
  gtk_box_append (GTK_BOX (content), card);
  return page;
}
