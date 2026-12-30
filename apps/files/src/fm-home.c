/* Home (fm-home.h). */
#include "fm-home.h"
#include "fm-icon.h"
#include "fm-util.h"

#include <glib/gi18n.h>
#include <neo.h>
#include <spongy-gtk.h>

struct _FmHome {
  FmShell *shell;
  GtkWidget *scroll, *column;
  GCancellable *cancellable;
};

static void
on_place (GtkWidget *row, gpointer data)
{
  FmHome *home = data;
  GFile *location = g_object_get_data (G_OBJECT (row), "fm-file");

  if (location)
    fm_shell_open_location (home->shell, location);
  else
    fm_shell_show_page (home->shell, FM_PAGE_REMOTE);
}

static void
on_free_space (GObject *source, GAsyncResult *result, gpointer data)
{
  GtkWidget *row = data;
  g_autoptr(GFileInfo) fs = g_file_query_filesystem_info_finish (G_FILE (source), result, NULL);

  if (fs && g_file_info_has_attribute (fs, G_FILE_ATTRIBUTE_FILESYSTEM_FREE))
    {
      g_autofree char *size = fm_format_size (g_file_info_get_attribute_uint64 (fs, G_FILE_ATTRIBUTE_FILESYSTEM_FREE));
      g_autofree char *text = g_strdup_printf (_("%s free"), size);

      neo_row_set_sub (row, text);
    }
  g_object_unref (row);
}

/* the count of a folder's items, or the Recycle Bin's size, in a worker */
typedef struct {
  GFile *file;
  gboolean size;
} Measure;

static void
measure_free (gpointer data)
{
  Measure *measure = data;

  g_object_unref (measure->file);
  g_free (measure);
}

static void
measure_thread (GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
  Measure *measure = data;

  if (measure->size)
    {
      FmCount count = { 0 };

      fm_count_tree (measure->file, cancellable, &count);
      g_task_return_pointer (task, fm_format_size (count.bytes), g_free);
    }
  else
    {
      g_autoptr(GFileEnumerator) children = g_file_enumerate_children (measure->file, "standard::name,standard::is-hidden",
                                                                       G_FILE_QUERY_INFO_NONE, cancellable, NULL);
      GFileInfo *info;
      int n = 0;

      while (children && g_file_enumerator_iterate (children, &info, NULL, cancellable, NULL) && info)
        if (!fm_info_is_hidden (info))
          n++;
      g_task_return_pointer (task, children ? fm_format_items (n) : NULL, g_free);
    }
}

static void
on_measured (GObject *source, GAsyncResult *result, gpointer data)
{
  GtkWidget *row = data;
  g_autofree char *text = g_task_propagate_pointer (G_TASK (result), NULL);

  neo_row_set_sub (row, text);  /* not known: no line */
  g_object_unref (row);
}

static void
measure (FmHome *home, GtkWidget *row, GFile *file, gboolean size)
{
  Measure *job = g_new0 (Measure, 1);
  g_autoptr(GTask) task = g_task_new (NULL, home->cancellable, on_measured, g_object_ref (row));

  job->file = g_object_ref (file);
  job->size = size;
  g_task_set_task_data (task, job, measure_free);
  g_task_set_priority (task, G_PRIORITY_LOW);
  g_task_run_in_thread (task, measure_thread);
}

/* a place's row; the line under its name comes later (the free space, a count), its room kept */
static GtkWidget *
place_row (FmHome *home, GtkWidget *group, FmGlyph glyph, const char *name, GFile *location)
{
  GtkWidget *row = neo_row_new (group, fm_glyph_icon (glyph), fm_glyph_tint (glyph), name, " ");

  if (location)
    g_object_set_data_full (G_OBJECT (row), "fm-file", g_object_ref (location), g_object_unref);
  neo_row_on_activate (row, on_place, home);
  return row;
}

static void
storage_row (FmHome *home, GtkWidget *group, FmGlyph glyph, const char *name, GFile *location)
{
  g_file_query_filesystem_info_async (location, G_FILE_ATTRIBUTE_FILESYSTEM_FREE, G_PRIORITY_LOW, home->cancellable,
                                      on_free_space, g_object_ref (place_row (home, group, glyph, name, location)));
}

void
fm_home_refresh (FmHome *home)
{
  static const struct {
    GUserDirectory dir;
    const char *name;
    FmGlyph glyph;
  } folders[] = {
    { G_USER_DIRECTORY_DOWNLOAD, N_("Downloads"), FM_GLYPH_DOWNLOADS },
    { G_USER_DIRECTORY_PICTURES, N_("Pictures"), FM_GLYPH_PICTURES },
    { G_USER_DIRECTORY_MUSIC, N_("Music"), FM_GLYPH_MUSIC },
    { G_USER_DIRECTORY_VIDEOS, N_("Videos"), FM_GLYPH_VIDEOS },
    { G_USER_DIRECTORY_DOCUMENTS, N_("Documents"), FM_GLYPH_DOCUMENTS },
  };
  g_autoptr(GFile) home_dir = g_file_new_for_path (g_get_home_dir ());
  g_autoptr(GFile) recent = g_file_new_for_uri ("recent:///");
  g_autoptr(GFile) trash = g_file_new_for_uri ("trash:///");
  g_autoptr(GFile) network = g_file_new_for_uri ("network:///");
  GList *mounts = fm_shell_mounts (home->shell);
  GtkWidget *child, *group = NULL;

  if (home->cancellable)
    g_cancellable_cancel (home->cancellable);
  g_clear_object (&home->cancellable);
  home->cancellable = g_cancellable_new ();
  while ((child = gtk_widget_get_first_child (home->column)))
    gtk_box_remove (GTK_BOX (home->column), child);

  group = neo_group_new (home->column, NULL);
  storage_row (home, group, FM_GLYPH_STORAGE, _("Main storage"), home_dir);
  for (GList *l = mounts; l; l = l->next)
    {
      g_autoptr(GFile) root = NULL;
      g_autofree char *label = NULL;
      FmGlyph glyph;

      if (!fm_mount_is_media (l->data))
        continue;
      root = g_mount_get_root (l->data);
      label = fm_mount_label (l->data, &glyph);
      storage_row (home, group, glyph, label, root);
    }
  g_list_free_full (mounts, g_object_unref);
  /* the XDG folders that exist (and are not $HOME itself, as an unset one is) */
  group = NULL;
  for (guint i = 0; i < G_N_ELEMENTS (folders); i++)
    {
      const char *path = g_get_user_special_dir (folders[i].dir);
      g_autoptr(GFile) folder = NULL;

      if (!path || g_str_equal (path, g_get_home_dir ()) || !g_file_test (path, G_FILE_TEST_IS_DIR))
        continue;
      if (!group)
        group = neo_group_new (home->column, NULL);
      folder = g_file_new_for_path (path);
      measure (home, place_row (home, group, folders[i].glyph, _(folders[i].name), folder), folder, FALSE);
    }
  group = neo_group_new (home->column, NULL);
  measure (home, place_row (home, group, FM_GLYPH_RECENT, _("Recent files"), recent), recent, FALSE);
  measure (home, place_row (home, group, FM_GLYPH_TRASH, _("Recycle Bin"), trash), trash, TRUE);
  group = neo_group_new (home->column, NULL);
  {
    g_autofree char *count = home->shell->remotes->len ? fm_format_items ((int) home->shell->remotes->len) : NULL;

    neo_row_set_sub (place_row (home, group, FM_GLYPH_REMOTE, _("Remote"), NULL), count);
  }
  neo_row_set_sub (place_row (home, group, FM_GLYPH_NETWORK, _("Local network"), network), NULL);
}

FmHome *
fm_home_new (FmShell *shell)
{
  FmHome *home = g_new0 (FmHome, 1);

  home->shell = shell;
  home->column = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (home->column, "neo-column");
  home->scroll = spongy_scroll_view_new ();
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (home->scroll), home->column);
  return home;
}

GtkWidget *
fm_home_get_widget (FmHome *home)
{
  return home->scroll;
}

void
fm_home_free (FmHome *home)
{
  if (home->cancellable)
    g_cancellable_cancel (home->cancellable);
  g_clear_object (&home->cancellable);
  g_free (home);
}
