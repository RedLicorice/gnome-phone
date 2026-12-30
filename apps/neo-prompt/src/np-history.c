/* Neo Prompt's history: see np-history.h. */
#include "np-history.h"
#include "np-diff.h"
#include "np-ui.h"

#include <glib/gi18n.h>
#include <neo.h>
#include <string.h>

struct _NpHistory {
  NpStore   *store;
  GtkWindow *window;
  GtkWidget *snackbar;
  GtkWidget *stack, *list, *diff_header, *diff_view, *restore_btn;
  GtkTextTag *t_add, *t_del, *t_same;
  NpDoc     *doc;              /* borrowed: the editor's */
  char      *shown;            /* the snapshot the diff shows */
  char *(*current_cb) (gpointer);
  gpointer  current_data;
  void    (*restore_cb) (gpointer, const char *text);
  gpointer  restore_data;
  void    (*changed_cb) (gpointer);
  gpointer  changed_data;
};

static void show_diff (NpHistory *self, const char *name);

gboolean
np_history_diff_open (NpHistory *self)
{
  return g_strcmp0 (gtk_stack_get_visible_child_name (GTK_STACK (self->stack)), "diff") == 0;
}

static void
show_page (NpHistory *self, const char *page)
{
  gtk_stack_set_visible_child_name (GTK_STACK (self->stack), page);
  if (self->changed_cb)
    self->changed_cb (self->changed_data);
}

gboolean
np_history_back (NpHistory *self)
{
  if (!np_history_diff_open (self))
    return FALSE;
  show_page (self, "list");
  g_clear_pointer (&self->shown, g_free);
  return TRUE;
}

static void
back_clicked (GtkWidget *button, gpointer data)
{
  np_history_back (data);
}

static void
restore_clicked (GtkWidget *button, gpointer data)
{
  NpHistory *self = data;
  g_autofree char *text = self->shown ? np_history_read (self->store, self->doc, self->shown) : NULL;

  if (!text || !self->restore_cb)
    return;
  self->restore_cb (self->restore_data, text);
  if (self->snackbar)
    neo_snackbar_show (NEO_SNACKBAR (self->snackbar), np_ui (self->store, "history.restored"), NULL, NULL, NULL,
                       NEO_SNACKBAR_SHORT);
  show_page (self, "list");
}

static void
row_activated (GtkWidget *row, gpointer data)
{
  show_diff (data, g_object_get_data (G_OBJECT (row), "np-snapshot"));
}

static char *
stamp_of (const char *name)
{
  /* 20261116T103000-<hash>.md */
  g_autofree char *copy = g_strndup (name, 15);
  GDateTime *when = NULL;
  char *out = NULL;

  if (strlen (copy) < 15)
    return g_strdup (name);
  {
    int y = 0, mo = 0, d = 0, h = 0, mi = 0, s = 0;

    if (sscanf (copy, "%4d%2d%2dT%2d%2d%2d", &y, &mo, &d, &h, &mi, &s) != 6)
      return g_strdup (copy);
    when = g_date_time_new_local (y, mo, d, h, mi, s);
    out = when ? g_date_time_format (when, "%d/%m %H:%M") : g_strdup (copy);
    if (when)
      g_date_time_unref (when);
  }
  return out;
}

static void
show_diff (NpHistory *self, const char *name)
{
  g_autofree char *old = np_history_read (self->store, self->doc, name);
  g_autofree char *now = self->current_cb ? self->current_cb (self->current_data) : NULL;
  g_autofree char *stamp = stamp_of (name);
  g_autoptr(GPtrArray) lines = old ? np_diff_lines (old, now ? now : "") : NULL;
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (self->diff_view));
  GtkTextIter end;
  GdkRGBA add, del, same;

  g_free (self->shown);
  self->shown = g_strdup (name);
  gtk_label_set_text (GTK_LABEL (neo_header_get_title (self->diff_header)), stamp);
  gtk_text_buffer_set_text (buffer, "", 0);
  gtk_widget_set_sensitive (self->restore_btn, lines != NULL);
  if (!lines)
    {
      gtk_text_buffer_get_end_iter (buffer, &end);
      gtk_text_buffer_insert (buffer, &end, _ ("Too different to compare."), -1);
      show_page (self, "diff");
      return;
    }
  add = neo_color (NEO_PRIMARY);
  del = neo_color (NEO_ERROR);
  same = neo_color (NEO_ON_SURFACE_VARIANT);
  g_object_set (self->t_add, "foreground-rgba", &add, NULL);
  g_object_set (self->t_del, "foreground-rgba", &del, NULL);
  g_object_set (self->t_same, "foreground-rgba", &same, NULL);
  gtk_text_buffer_get_end_iter (buffer, &end);
  for (guint i = 0; i < lines->len; i++)
    {
      NpDiffLine *line = g_ptr_array_index (lines, i);
      const char *mark = line->kind == NP_DIFF_ADD ? "+ " : line->kind == NP_DIFF_DEL ? "- " : "  ";
      g_autofree char *text = g_strdup_printf ("%s%s\n", mark, line->text);

      gtk_text_buffer_insert_with_tags (buffer, &end, text, -1,
                                        line->kind == NP_DIFF_ADD ? self->t_add
                                        : line->kind == NP_DIFF_DEL ? self->t_del : self->t_same, NULL);
    }
  show_page (self, "diff");
}

void
np_history_refresh (NpHistory *self)
{
  g_autoptr(GPtrArray) names = NULL;
  GtkWidget *group = NULL;

  while (gtk_widget_get_first_child (self->list))
    gtk_box_remove (GTK_BOX (self->list), gtk_widget_get_first_child (self->list));
  if (!self->doc)
    {
      gtk_box_append (GTK_BOX (self->list), neo_empty_new (np_ui (self->store, "icons.history"),
                                                           np_ui (self->store, "files.choose"), NULL, NULL, NULL));
      return;
    }
  names = np_history_list (self->store, self->doc);
  if (!names->len)
    {
      gtk_box_append (GTK_BOX (self->list), neo_empty_new (np_ui (self->store, "icons.history"),
                                                           np_ui (self->store, "history.empty_sub"), NULL, NULL, NULL));
      return;
    }
  group = neo_group_new (self->list, self->doc->title);
  for (guint i = 0; i < names->len; i++)
    {
      const char *name = g_ptr_array_index (names, i);
      g_autofree char *text = np_history_read (self->store, self->doc, name);
      g_autofree char *when = stamp_of (name);
      g_autofree char *sub = NULL;
      GtkWidget *row = NULL;

      if (text)
        {
          g_auto(GStrv) split = g_strsplit (text, "\n", -1);
          int lines = (int) g_strv_length (split);
          int chars = (int) g_utf8_strlen (text, -1);
          g_autofree char *lines_text = g_strdup_printf (ngettext ("%d line", "%d lines", lines), lines);
          g_autofree char *chars_text = g_strdup_printf (ngettext ("%d character", "%d characters", chars), chars);

          sub = g_strdup_printf ("%s · %s", lines_text, chars_text);
        }
      else
        sub = g_strdup ("?");
      row = neo_row_new (group, np_ui (self->store, "icons.history"), "blue", when, sub);
      g_object_set_data_full (G_OBJECT (row), "np-snapshot", g_strdup (name), g_free);
      neo_row_on_activate (row, row_activated, self);
    }
}

void
np_history_set_doc (NpHistory *self, NpDoc *doc)
{
  self->doc = doc;
  np_history_refresh (self);
}

NpHistory *
np_history_new (NpStore *store, GtkWindow *window, GtkWidget *snackbar)
{
  NpHistory *self = g_new0 (NpHistory, 1);
  GtkWidget *diff_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkTextBuffer *buffer = NULL;

  self->store = store;
  self->window = window;
  self->snackbar = snackbar;
  self->stack = gtk_stack_new ();
  gtk_stack_add_named (GTK_STACK (self->stack), np_column (&self->list), "list");

  self->diff_header = neo_header_new ("", FALSE);
  neo_header_add_back (self->diff_header, G_CALLBACK (back_clicked), self);
  self->restore_btn = neo_text_button_new (np_ui (store, "history.restore"));
  g_signal_connect (self->restore_btn, "clicked", G_CALLBACK (restore_clicked), self);
  gtk_box_append (GTK_BOX (self->diff_header), self->restore_btn);
  self->diff_view = gtk_text_view_new ();
  np_set_mono (self->diff_view, TRUE);
  gtk_widget_add_css_class (self->diff_view, "np-editor");
  gtk_text_view_set_editable (GTK_TEXT_VIEW (self->diff_view), FALSE);
  gtk_text_view_set_cursor_visible (GTK_TEXT_VIEW (self->diff_view), FALSE);
  gtk_text_view_set_wrap_mode (GTK_TEXT_VIEW (self->diff_view), GTK_WRAP_WORD_CHAR);
  gtk_text_view_set_left_margin (GTK_TEXT_VIEW (self->diff_view), NP_TEXT_MARGIN);
  gtk_text_view_set_right_margin (GTK_TEXT_VIEW (self->diff_view), NP_TEXT_MARGIN);
  gtk_text_view_set_bottom_margin (GTK_TEXT_VIEW (self->diff_view), 32);
  buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (self->diff_view));
  self->t_add = gtk_text_buffer_create_tag (buffer, "np-diff-add", NULL);
  self->t_del = gtk_text_buffer_create_tag (buffer, "np-diff-del", NULL);
  self->t_same = gtk_text_buffer_create_tag (buffer, "np-diff-same", NULL);
  gtk_box_append (GTK_BOX (diff_box), self->diff_header);
  gtk_box_append (GTK_BOX (diff_box), np_text_scroller (self->diff_view));
  gtk_stack_add_named (GTK_STACK (self->stack), diff_box, "diff");
  np_history_refresh (self);
  return self;
}

GtkWidget *
np_history_root (NpHistory *self)
{
  return self->stack;
}

void
np_history_set_current_cb (NpHistory *self, char *(*cb) (gpointer), gpointer data)
{
  self->current_cb = cb;
  self->current_data = data;
}

void
np_history_set_restore_cb (NpHistory *self, void (*cb) (gpointer, const char *text), gpointer data)
{
  self->restore_cb = cb;
  self->restore_data = data;
}

void
np_history_set_changed_cb (NpHistory *self, void (*cb) (gpointer), gpointer data)
{
  self->changed_cb = cb;
  self->changed_data = data;
}
