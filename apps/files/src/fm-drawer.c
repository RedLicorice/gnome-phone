/* The drawer (fm-drawer.h). */
#include "fm-drawer.h"
#include "fm-dialogs.h"
#include "fm-icon.h"
#include "fm-ui.h"
#include "fm-util.h"

#include <glib/gi18n.h>
#include <math.h>
#include <neo.h>
#include <spongy-gtk.h>

#define DRAWER_W        320     /* as Contacts' */
#define EDGE_W          20      /* DrawerLayout's edge size */
#define TOUCH_SLOP      8
#define SETTLE_BASE_MS  256     /* ViewDragHelper: (fraction + 1) x 256 ms */
#define SETTLE_MAX_MS   600

typedef enum { TAB_LOCATIONS, TAB_BOOKMARKS, TAB_HISTORY, N_TABS } Tab;

struct _FmDrawer {
  FmShell *shell;
  GtkWidget *layer, *scrim, *sheet, *tabs[N_TABS], *pages;
  GtkWidget *locations, *bookmarks, *history;
  NeoAnim *anim;
  double open, drag_from;
  gboolean editing_bookmarks;
  GCancellable *cancellable;    /* the storage and Recycle Bin sizes being asked */
};

/* ---- the layer: the scrim fills the window, the sheet slides by its offset --------------------------------------- */

#define FM_TYPE_DRAWER_LAYER (fm_drawer_layer_get_type ())
G_DECLARE_FINAL_TYPE (FmDrawerLayer, fm_drawer_layer, FM, DRAWER_LAYER, GtkWidget)

struct _FmDrawerLayer {
  GtkWidget parent;
  FmDrawer *drawer;
};

G_DEFINE_FINAL_TYPE (FmDrawerLayer, fm_drawer_layer, GTK_TYPE_WIDGET)

static void
fm_drawer_layer_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                         int *minimum_baseline, int *natural_baseline)
{
  *minimum = *natural = 0;
}

static void
fm_drawer_layer_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  FmDrawer *drawer = FM_DRAWER_LAYER (widget)->drawer;
  int sheet_w = MIN (DRAWER_W, width);

  gtk_widget_allocate (drawer->scrim, width, height, -1, NULL);
  gtk_widget_allocate (drawer->sheet, sheet_w, height, -1,
                       gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT ((float) round (-sheet_w * (1 - drawer->open)),
                                                                            0)));
}

static void
fm_drawer_layer_dispose (GObject *object)
{
  GtkWidget *child;

  while ((child = gtk_widget_get_first_child (GTK_WIDGET (object))))
    gtk_widget_unparent (child);
  G_OBJECT_CLASS (fm_drawer_layer_parent_class)->dispose (object);
}

static void
fm_drawer_layer_class_init (FmDrawerLayerClass *klass)
{
  G_OBJECT_CLASS (klass)->dispose = fm_drawer_layer_dispose;
  GTK_WIDGET_CLASS (klass)->measure = fm_drawer_layer_measure;
  GTK_WIDGET_CLASS (klass)->size_allocate = fm_drawer_layer_size_allocate;
  gtk_widget_class_set_css_name (GTK_WIDGET_CLASS (klass), "fm-drawer");
  /* an open drawer is a dialog to the shell's back gesture, which then sends Escape */
  gtk_widget_class_set_accessible_role (GTK_WIDGET_CLASS (klass), GTK_ACCESSIBLE_ROLE_DIALOG);
}

static void
fm_drawer_layer_init (FmDrawerLayer *self)
{
}

/* ---- opening and closing ------------------------------------------------------------------------------------------ */

static void
place (FmDrawer *drawer)
{
  gtk_widget_set_visible (drawer->layer, drawer->open > 0);
  gtk_widget_set_opacity (drawer->scrim, drawer->open);
  gtk_widget_queue_allocate (drawer->layer);
}

static void
on_anim (NeoAnim *anim, double value, gpointer data)
{
  FmDrawer *drawer = data;

  drawer->open = value;
  place (drawer);
}

void
fm_drawer_open (FmDrawer *drawer, gboolean open)
{
  double to = open ? 1 : 0;
  double distance = fabs (to - drawer->open);

  if (distance <= 0 && !neo_anim_is_running (drawer->anim))
    return;
  if (open)
    {
      neo_menu_dismiss (drawer->layer);
      fm_drawer_refresh (drawer);
      gtk_widget_set_visible (drawer->layer, TRUE);
      gtk_widget_grab_focus (drawer->sheet);
    }
  neo_anim_start (drawer->anim, drawer->open, to, (guint) MIN ((distance + 1) * SETTLE_BASE_MS, SETTLE_MAX_MS), 0,
                  SPONGY_DECELERATE_QUINT);
}

gboolean
fm_drawer_is_open (FmDrawer *drawer)
{
  return drawer->open > 0 && !(neo_anim_is_running (drawer->anim) && neo_anim_get_to (drawer->anim) == 0);
}

static void
on_scrim_pressed (GtkGestureClick *gesture, int n, double x, double y, FmDrawer *drawer)
{
  fm_drawer_open (drawer, FALSE);
}

static void
on_sheet_drag_begin (GtkGestureDrag *gesture, double x, double y, FmDrawer *drawer)
{
  drawer->drag_from = drawer->open;
}

static void
on_sheet_drag_update (GtkGestureDrag *gesture, double dx, double dy, FmDrawer *drawer)
{
  GdkEventSequence *sequence = gtk_gesture_single_get_current_sequence (GTK_GESTURE_SINGLE (gesture));

  if (gtk_gesture_get_sequence_state (GTK_GESTURE (gesture), sequence) != GTK_EVENT_SEQUENCE_CLAIMED
      && (fabs (dx) < TOUCH_SLOP || fabs (dy) > fabs (dx)))
    return;
  gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
  neo_anim_stop (drawer->anim);
  drawer->open = CLAMP (drawer->drag_from + dx / DRAWER_W, 0, 1);
  place (drawer);
}

static void
on_sheet_drag_end (GtkGestureDrag *gesture, double dx, double dy, FmDrawer *drawer)
{
  if (drawer->open > 0 && drawer->open < 1)
    fm_drawer_open (drawer, drawer->open > 0.5);
}

static void
on_edge_drag_begin (GtkGestureDrag *gesture, double x, double y, FmDrawer *drawer)
{
  FmShell *shell = drawer->shell;

  /* not over a dialog or a menu, nor in Settings, nor while selecting or searching (the bar has no ☰ then) */
  if (x > EDGE_W || drawer->open > 0 || shell->page == FM_PAGE_SETTINGS || g_strcmp0 (gtk_stack_get_visible_child_name (GTK_STACK (shell->toolbar)),
                                                   "normal"))
    {
      gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_DENIED);
      return;
    }
}

static void
on_edge_drag_update (GtkGestureDrag *gesture, double dx, double dy, FmDrawer *drawer)
{
  if (dx < TOUCH_SLOP && drawer->open == 0)
    return;
  if (drawer->open == 0)
    fm_drawer_refresh (drawer);
  gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
  drawer->open = CLAMP (dx / DRAWER_W, 0, 1);
  place (drawer);
}

static void
on_edge_drag_end (GtkGestureDrag *gesture, double dx, double dy, FmDrawer *drawer)
{
  if (drawer->open > 0)
    fm_drawer_open (drawer, drawer->open > 0.3);
}

void
fm_drawer_attach_edge (FmDrawer *drawer, GtkWidget *content)
{
  GtkGesture *edge = gtk_gesture_drag_new ();

  gtk_event_controller_set_propagation_phase (GTK_EVENT_CONTROLLER (edge), GTK_PHASE_CAPTURE);
  g_signal_connect (edge, "drag-begin", G_CALLBACK (on_edge_drag_begin), drawer);
  g_signal_connect (edge, "drag-update", G_CALLBACK (on_edge_drag_update), drawer);
  g_signal_connect (edge, "drag-end", G_CALLBACK (on_edge_drag_end), drawer);
  gtk_widget_add_controller (content, GTK_EVENT_CONTROLLER (edge));
}

/* ---- going somewhere ------------------------------------------------------------------------------------------------ */

static void
go (FmDrawer *drawer, GFile *location)
{
  fm_drawer_open (drawer, FALSE);
  fm_shell_open_location (drawer->shell, location);
}

static void
on_location_row (GtkWidget *row, gpointer data)
{
  FmDrawer *drawer = data;
  GFile *location = g_object_get_data (G_OBJECT (row), "fm-file");

  if (location)
    go (drawer, location);
  else
    {
      fm_drawer_open (drawer, FALSE);
      fm_shell_show_page (drawer->shell, FM_PAGE_HOME);
    }
}

/* ---- the rows ---------------------------------------------------------------------------------------------------- */

/* a row that goes to @location (NULL: Home) */
static GtkWidget *
place_row (FmDrawer *drawer, GtkWidget *group, FmGlyph glyph, const char *name, const char *sub, GFile *location)
{
  GtkWidget *row = neo_row_new (group, fm_glyph_icon (glyph), fm_glyph_tint (glyph), name, sub);

  if (location)
    g_object_set_data_full (G_OBJECT (row), "fm-file", g_object_ref (location), g_object_unref);
  neo_row_on_activate (row, on_location_row, drawer);
  return row;
}

/* a value at a row's end (returned) */
static GtkWidget *
add_value (GtkWidget *row)
{
  GtkWidget *value = fm_label (NULL, "neo-row-sub", FALSE);

  neo_row_add_suffix (row, value);
  return value;
}

typedef struct {
  GtkWidget *value, *bar;
} Storage;

static void
on_storage_info (GObject *source, GAsyncResult *result, gpointer data)
{
  GtkWidget *row = data;
  g_autoptr(GFileInfo) info = g_file_query_filesystem_info_finish (G_FILE (source), result, NULL);
  Storage *storage = g_object_get_data (G_OBJECT (row), "fm-storage");

  if (storage && info && g_file_info_has_attribute (info, G_FILE_ATTRIBUTE_FILESYSTEM_SIZE)
      && g_file_info_has_attribute (info, G_FILE_ATTRIBUTE_FILESYSTEM_FREE))
    {
      guint64 size = g_file_info_get_attribute_uint64 (info, G_FILE_ATTRIBUTE_FILESYSTEM_SIZE);
      guint64 free_space = g_file_info_get_attribute_uint64 (info, G_FILE_ATTRIBUTE_FILESYSTEM_FREE);
      double used = size ? (double) (size - MIN (free_space, size)) / size : 0;
      g_autofree char *percent = g_strdup_printf ("%d%%", (int) round (used * 100));

      gtk_label_set_text (GTK_LABEL (storage->value), percent);
      fm_progress_set_fraction (storage->bar, used);
      gtk_widget_set_opacity (storage->bar, 1);
    }
  g_object_unref (row);
}

/* a storage: how full it is at the row's end, and as a line under its name */
static GtkWidget *
storage_row (FmDrawer *drawer, GtkWidget *group, FmGlyph glyph, const char *name, GFile *location)
{
  GtkWidget *row = place_row (drawer, group, glyph, name, NULL, location);
  Storage *storage = g_new0 (Storage, 1);

  storage->value = add_value (row);
  storage->bar = fm_progress_new (4);
  gtk_widget_add_css_class (storage->bar, "fm-storage-bar");
  gtk_widget_set_opacity (storage->bar, 0);
  gtk_box_append (GTK_BOX (gtk_widget_get_parent (neo_row_get_title (row))), storage->bar);
  g_object_set_data_full (G_OBJECT (row), "fm-storage", storage, g_free);
  g_file_query_filesystem_info_async (location, G_FILE_ATTRIBUTE_FILESYSTEM_SIZE ","
                                      G_FILE_ATTRIBUTE_FILESYSTEM_FREE, G_PRIORITY_LOW, drawer->cancellable,
                                      on_storage_info, g_object_ref (row));
  return row;
}

/* the Recycle Bin's size, added up in a worker */
static void
trash_size_thread (GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
  g_autoptr(GFile) trash = g_file_new_for_uri ("trash:///");
  FmCount count = { 0 };

  fm_count_tree (trash, cancellable, &count);
  g_task_return_int (task, (gssize) MIN (count.bytes, G_MAXSSIZE));
}

static void
on_trash_size (GObject *source, GAsyncResult *result, gpointer data)
{
  GtkWidget *value = data;
  g_autoptr(GError) error = NULL;
  gssize bytes = g_task_propagate_int (G_TASK (result), &error);

  if (!error)
    {
      g_autofree char *size = fm_format_size ((guint64) bytes);

      gtk_label_set_text (GTK_LABEL (value), size);
    }
  g_object_unref (value);
}

/* ---- ⋮ on a last-visited row (context_lastvisited) and a medium's Eject ----------------------------------------------- */

typedef struct {
  FmDrawer *drawer;
  char *root_uri;
  gboolean pinned;
} VisitedMenu;

static void
visited_menu_free (gpointer data)
{
  VisitedMenu *menu = data;

  g_free (menu->root_uri);
  g_free (menu);
}

static void
on_visited_pin (gpointer data)
{
  VisitedMenu *menu = data;

  fm_state_pin_visited (menu->drawer->shell->state, menu->root_uri, !menu->pinned);
  fm_drawer_refresh (menu->drawer);
}

static void
on_visited_remove (gpointer data)
{
  VisitedMenu *menu = data;

  fm_state_remove_visited (menu->drawer->shell->state, menu->root_uri);
  fm_drawer_refresh (menu->drawer);
}

static void
on_visited_more (NeoPressable *more, VisitedMenu *visited)
{
  NeoMenu *menu = neo_menu_new ();

  neo_menu_append (menu, visited->pinned ? _("Unpin") : _("Pin"), on_visited_pin, visited);
  neo_menu_append (menu, _("Remove"), on_visited_remove, visited);
  neo_menu_present (menu, GTK_WIDGET (more), NEO_MENU_END);
}

static void
on_ejected (GObject *source, GAsyncResult *result, gpointer data)
{
  FmShell *shell = data;
  g_autoptr(GError) error = NULL;

  if (!g_mount_eject_with_operation_finish (G_MOUNT (source), result, &error)
      && !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_FAILED_HANDLED))
    neo_dialog_alert (shell->window, _("Not done"), error->message);
}

static void
on_unmounted (GObject *source, GAsyncResult *result, gpointer data)
{
  FmShell *shell = data;
  g_autoptr(GError) error = NULL;

  if (!g_mount_unmount_with_operation_finish (G_MOUNT (source), result, &error)
      && !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_FAILED_HANDLED))
    neo_dialog_alert (shell->window, _("Not done"), error->message);
}

static void
on_eject (gpointer data)
{
  GMount *mount = data;
  FmShell *shell = g_object_get_data (G_OBJECT (mount), "fm-shell");
  g_autoptr(GMountOperation) op = g_mount_operation_new ();

  if (g_mount_can_eject (mount))
    g_mount_eject_with_operation (mount, G_MOUNT_UNMOUNT_NONE, op, NULL, on_ejected, shell);
  else
    g_mount_unmount_with_operation (mount, G_MOUNT_UNMOUNT_NONE, op, NULL, on_unmounted, shell);
}

static void
on_media_long_pressed (GtkGestureLongPress *press, double x, double y, FmDrawer *drawer)
{
  GtkWidget *row = gtk_event_controller_get_widget (GTK_EVENT_CONTROLLER (press));
  GMount *mount = g_object_get_data (G_OBJECT (row), "fm-mount");
  NeoMenu *menu;

  if (!g_mount_can_eject (mount) && !g_mount_can_unmount (mount))
    return;
  menu = neo_menu_new ();
  g_object_set_data (G_OBJECT (mount), "fm-shell", drawer->shell);
  neo_menu_append (menu, _("Eject"), on_eject, mount);
  neo_menu_present_at (menu, row, x, y);
}

/* ---- the Locations tab ------------------------------------------------------------------------------------------------- */

static void
clear (GtkWidget *box)
{
  GtkWidget *child;

  while ((child = gtk_widget_get_first_child (box)))
    gtk_box_remove (GTK_BOX (box), child);
}

/* a last-visited location: its folder under its name, a pin if it stays whatever else is visited, and its ⋮ */
static void
visited_row (FmDrawer *drawer, GtkWidget *group, FmVisited *entry)
{
  g_autoptr(GFile) location = g_file_new_for_uri (entry->uri);
  g_autoptr(FmPlace) where = fm_shell_place_for (drawer->shell, location);
  GtkWidget *row = place_row (drawer, group, where->glyph,
                              where->kind == FM_PLACE_REMOTE ? where->name : entry->name, entry->path, location);
  GtkWidget *more = fm_icon_button ("fm-more-vert-symbolic", _("More options"));
  VisitedMenu *menu = g_new0 (VisitedMenu, 1);

  gtk_label_set_ellipsize (GTK_LABEL (neo_row_get_sub (row)), PANGO_ELLIPSIZE_MIDDLE);
  gtk_label_set_lines (GTK_LABEL (neo_row_get_sub (row)), 1);
  if (entry->pinned)
    neo_row_add_suffix (row, gtk_image_new_from_icon_name ("fm-push-pin-symbolic"));
  menu->drawer = drawer;
  menu->root_uri = g_strdup (entry->root_uri);
  menu->pinned = entry->pinned;
  g_object_set_data_full (G_OBJECT (more), "fm-menu", menu, visited_menu_free);
  g_signal_connect (more, "clicked", G_CALLBACK (on_visited_more), menu);
  gtk_widget_add_css_class (more, "fm-row-button");
  neo_row_add_suffix (row, more);
}

static void
build_locations (FmDrawer *drawer)
{
  FmShell *shell = drawer->shell;
  GtkWidget *box = drawer->locations, *group, *row;
  g_autoptr(GFile) home = g_file_new_for_path (g_get_home_dir ());
  g_autoptr(GFile) trash = g_file_new_for_uri ("trash:///");
  GList *mounts = fm_shell_mounts (shell);
  GPtrArray *visited = fm_state_visited (shell->state);
  g_autoptr(GTask) task = NULL;

  clear (box);
  group = neo_group_new (box, NULL);
  place_row (drawer, group, FM_GLYPH_HOME, _("Home"), NULL, NULL);
  storage_row (drawer, group, FM_GLYPH_STORAGE, _("Main storage"), home);
  for (GList *l = mounts; l; l = l->next)
    {
      g_autoptr(GFile) root = NULL;
      g_autofree char *label = NULL;
      FmGlyph glyph;

      if (!fm_mount_is_media (l->data))
        continue;
      root = g_mount_get_root (l->data);
      label = fm_mount_label (l->data, &glyph);
      row = g_file_is_native (root) ? storage_row (drawer, group, glyph, label, root)
                                    : place_row (drawer, group, glyph, label, NULL, root);
      g_object_set_data_full (G_OBJECT (row), "fm-mount", g_object_ref (l->data), g_object_unref);
      fm_on_long_press (row, G_CALLBACK (on_media_long_pressed), drawer);
    }
  g_list_free_full (mounts, g_object_unref);
  if (g_settings_get_boolean (shell->settings, "show-system"))
    {
      g_autoptr(GFile) slash = g_file_new_for_path ("/");

      storage_row (drawer, group, FM_GLYPH_SYSTEM, _("System"), slash);
    }
  row = place_row (drawer, group, FM_GLYPH_TRASH, _("Recycle Bin"), NULL, trash);
  task = g_task_new (NULL, drawer->cancellable, on_trash_size, g_object_ref (add_value (row)));
  g_task_set_priority (task, G_PRIORITY_LOW);
  g_task_run_in_thread (task, trash_size_thread);

  if (!visited->len)
    return;
  group = neo_group_new (box, _("Last visited"));
  for (guint i = 0; i < visited->len; i++)
    visited_row (drawer, group, visited->pdata[i]);
}

/* ---- the Bookmarks tab ------------------------------------------------------------------------------------------- */

static void build_bookmarks (FmDrawer *drawer);

static void
on_bookmark_renamed (const char *text, gpointer data)
{
  FmDrawer *drawer = g_object_get_data (G_OBJECT (data), "fm-drawer");
  guint index = GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (data), "fm-index"));

  if (text)
    {
      fm_state_rename_bookmark (drawer->shell->state, index, text);
      fm_shell_toast (drawer->shell, _("Renamed successfully"));
      build_bookmarks (drawer);
    }
  g_object_unref (data);
}

static const char *
check_bookmark_name (const char *text, gpointer data)
{
  g_autofree char *stripped = g_strstrip (g_strdup (text));

  return *stripped ? NULL : _("File name cannot be empty.");
}

static void
remove_bookmark (FmDrawer *drawer, guint index)
{
  GPtrArray *bookmarks = fm_state_bookmarks (drawer->shell->state);
  g_autofree char *message = NULL;

  if (index >= bookmarks->len)
    return;
  message = g_strdup_printf (_("Bookmark [%s] deleted successfully"), ((FmBookmark *) bookmarks->pdata[index])->name);
  fm_state_remove_bookmark (drawer->shell->state, index);
  fm_shell_toast (drawer->shell, message);
  build_bookmarks (drawer);
}

static void
on_bookmark_rename (gpointer data)
{
  GtkWidget *row = data;
  FmDrawer *drawer = g_object_get_data (G_OBJECT (row), "fm-drawer");
  guint index = GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (row), "fm-index"));
  GPtrArray *bookmarks = fm_state_bookmarks (drawer->shell->state);

  if (index < bookmarks->len)
    fm_text_dialog (drawer->shell->window, _("Rename"), ((FmBookmark *) bookmarks->pdata[index])->name, -1,
                    check_bookmark_name, on_bookmark_renamed, g_object_ref (row));
}

static void
on_bookmark_remove (gpointer data)
{
  remove_bookmark (g_object_get_data (G_OBJECT (data), "fm-drawer"),
                   GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (data), "fm-index")));
}

static void
on_bookmark_long_pressed (GtkGestureLongPress *press, double x, double y, FmDrawer *drawer)
{
  GtkWidget *row = gtk_event_controller_get_widget (GTK_EVENT_CONTROLLER (press));
  NeoMenu *menu = neo_menu_new ();

  neo_menu_append (menu, _("Rename"), on_bookmark_rename, row);
  neo_menu_append (menu, _("Remove"), on_bookmark_remove, row);
  neo_menu_present_at (menu, row, x, y);
}

static void
on_bookmark_remove_button (NeoPressable *button, GtkWidget *row)
{
  on_bookmark_remove (row);
}

static void
on_bookmarks_edit (NeoPressable *button, FmDrawer *drawer)
{
  drawer->editing_bookmarks = !drawer->editing_bookmarks;
  build_bookmarks (drawer);
}

/* a tab's one button, under its rows */
static void
add_button (FmDrawer *drawer, GtkWidget *box, const char *label, GCallback clicked)
{
  GtkWidget *button = neo_button_new (label, FALSE);

  gtk_widget_add_css_class (button, "fm-drawer-button");
  g_signal_connect (button, "clicked", clicked, drawer);
  gtk_box_append (GTK_BOX (box), button);
}

static void
build_bookmarks (FmDrawer *drawer)
{
  GtkWidget *box = drawer->bookmarks, *group;
  GPtrArray *bookmarks = fm_state_bookmarks (drawer->shell->state);

  clear (box);
  if (!bookmarks->len)
    {
      drawer->editing_bookmarks = FALSE;
      gtk_box_append (GTK_BOX (box), neo_empty_new ("fm-star-fill-symbolic", _("No bookmarks"), NULL, NULL, NULL));
      return;
    }
  group = neo_group_new (box, NULL);
  for (guint i = 0; i < bookmarks->len; i++)
    {
      FmBookmark *bookmark = bookmarks->pdata[i];
      g_autoptr(GFile) location = g_file_new_for_uri (bookmark->uri);
      g_autoptr(FmPlace) where = fm_shell_place_for (drawer->shell, location);
      g_autofree char *shown = fm_display_path (location);
      /* a remote's bookmark wears its location's badge */
      GtkWidget *row = place_row (drawer, group, where->kind == FM_PLACE_STORAGE ? fm_glyph_for_folder (location)
                                                                                 : where->glyph,
                                  bookmark->name, shown, location);

      g_object_set_data (G_OBJECT (row), "fm-drawer", drawer);
      g_object_set_data (G_OBJECT (row), "fm-index", GUINT_TO_POINTER (i));
      fm_on_long_press (row, G_CALLBACK (on_bookmark_long_pressed), drawer);
      if (drawer->editing_bookmarks)
        {
          GtkWidget *remove = fm_icon_button ("fm-close-symbolic", _("Remove"));

          gtk_widget_add_css_class (remove, "fm-row-button");
          g_signal_connect (remove, "clicked", G_CALLBACK (on_bookmark_remove_button), row);
          neo_row_add_suffix (row, remove);
        }
    }
  add_button (drawer, box, drawer->editing_bookmarks ? _("Done") : _("Edit"), G_CALLBACK (on_bookmarks_edit));
}

/* ---- the History tab --------------------------------------------------------------------------------------------- */

static void
on_history_clear (NeoPressable *button, FmDrawer *drawer)
{
  fm_state_clear_history (drawer->shell->state);
  fm_drawer_refresh (drawer);
}

static void
build_history (FmDrawer *drawer)
{
  GtkWidget *box = drawer->history, *group;
  GPtrArray *history = fm_state_history (drawer->shell->state);

  clear (box);
  if (!history->len)
    {
      gtk_box_append (GTK_BOX (box), neo_empty_new ("fm-history-symbolic", _("No history"), NULL, NULL, NULL));
      return;
    }
  group = neo_group_new (box, NULL);
  for (guint i = 0; i < history->len; i++)
    {
      FmHistoryEntry *entry = history->pdata[i];
      g_autoptr(GFile) location = g_file_new_for_uri (entry->uri);
      g_autoptr(FmPlace) where = fm_shell_place_for (drawer->shell, location);
      g_autofree char *path = fm_relative_path (where->root, location);

      place_row (drawer, group, where->kind == FM_PLACE_STORAGE ? fm_glyph_for_folder (location) : where->glyph, path,
                 *entry->root_name ? entry->root_name : where->name, location);
    }
  add_button (drawer, box, _("Clear"), G_CALLBACK (on_history_clear));
}

/* ---- the tabs ------------------------------------------------------------------------------------------------------ */

static const char *const tab_pages[N_TABS] = { "locations", "bookmarks", "history" };

static void
on_tab (GtkToggleButton *tab, GParamSpec *pspec, FmDrawer *drawer)
{
  if (gtk_toggle_button_get_active (tab))
    gtk_stack_set_visible_child_name (GTK_STACK (drawer->pages), g_object_get_data (G_OBJECT (tab), "fm-tab"));
}

static GtkWidget *
page (GtkWidget **box)
{
  GtkWidget *scroll = spongy_scroll_view_new ();

  *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (*box, "fm-drawer-page");
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroll), *box);
  gtk_widget_set_vexpand (scroll, TRUE);
  return scroll;
}

static gboolean
on_sheet_key (GtkEventControllerKey *keys, guint keyval, guint keycode, GdkModifierType state, FmDrawer *drawer)
{
  if (keyval != GDK_KEY_Escape && keyval != GDK_KEY_Back)
    return FALSE;
  fm_drawer_open (drawer, FALSE);
  return TRUE;
}

void
fm_drawer_refresh (FmDrawer *drawer)
{
  /* a refresh while sizes are still being asked drops those */
  if (drawer->cancellable)
    g_cancellable_cancel (drawer->cancellable);
  g_clear_object (&drawer->cancellable);
  drawer->cancellable = g_cancellable_new ();
  build_locations (drawer);
  build_bookmarks (drawer);
  build_history (drawer);
}

FmDrawer *
fm_drawer_new (FmShell *shell)
{
  static const char *const icons[] = { "fm-folder-fill-symbolic", "fm-star-fill-symbolic", "fm-history-symbolic" };
  const char *names[] = { _("Locations"), _("Bookmarks"), _("History") };
  FmDrawer *drawer = g_new0 (FmDrawer, 1);
  FmDrawerLayer *layer = g_object_new (FM_TYPE_DRAWER_LAYER, NULL);
  GtkWidget *sheet = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *tabs = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkGesture *press = gtk_gesture_click_new ();
  GtkGesture *drag = gtk_gesture_drag_new ();
  GtkEventController *keys = gtk_event_controller_key_new ();

  drawer->shell = shell;
  drawer->layer = GTK_WIDGET (layer);
  layer->drawer = drawer;
  drawer->anim = neo_anim_new (drawer->layer, on_anim, drawer);

  drawer->scrim = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (drawer->scrim, "fm-drawer-scrim");
  g_signal_connect (press, "pressed", G_CALLBACK (on_scrim_pressed), drawer);
  gtk_widget_add_controller (drawer->scrim, GTK_EVENT_CONTROLLER (press));
  gtk_widget_set_parent (drawer->scrim, drawer->layer);

  drawer->pages = gtk_stack_new ();
  gtk_stack_add_named (GTK_STACK (drawer->pages), page (&drawer->locations), tab_pages[TAB_LOCATIONS]);
  gtk_stack_add_named (GTK_STACK (drawer->pages), page (&drawer->bookmarks), tab_pages[TAB_BOOKMARKS]);
  gtk_stack_add_named (GTK_STACK (drawer->pages), page (&drawer->history), tab_pages[TAB_HISTORY]);
  /* the tabs: three equal chips with a glyph each */
  gtk_box_set_homogeneous (GTK_BOX (tabs), TRUE);
  gtk_widget_add_css_class (tabs, "fm-tabs");
  for (int i = 0; i < N_TABS; i++)
    {
      GtkWidget *image = gtk_image_new_from_icon_name (icons[i]);
      GtkWidget *tab = drawer->tabs[i] = gtk_toggle_button_new ();

      gtk_image_set_pixel_size (GTK_IMAGE (image), 24);
      gtk_button_set_child (GTK_BUTTON (tab), image);
      gtk_widget_add_css_class (tab, "neo-chip");
      gtk_widget_add_css_class (tab, "fm-choice");
      if (i)
        gtk_toggle_button_set_group (GTK_TOGGLE_BUTTON (tab), GTK_TOGGLE_BUTTON (drawer->tabs[0]));
      g_object_set_data (G_OBJECT (tab), "fm-tab", (gpointer) tab_pages[i]);
      g_signal_connect (tab, "notify::active", G_CALLBACK (on_tab), drawer);
      gtk_accessible_update_property (GTK_ACCESSIBLE (tab), GTK_ACCESSIBLE_PROPERTY_LABEL, names[i], -1);
      gtk_box_append (GTK_BOX (tabs), tab);
    }
  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (drawer->tabs[TAB_LOCATIONS]), TRUE);
  gtk_box_append (GTK_BOX (sheet), tabs);
  gtk_widget_set_vexpand (drawer->pages, TRUE);
  gtk_box_append (GTK_BOX (sheet), drawer->pages);
  gtk_widget_add_css_class (sheet, "neo-ground");
  gtk_widget_add_css_class (sheet, "fm-drawer-sheet");
  gtk_widget_set_focusable (sheet, TRUE);
  g_signal_connect (keys, "key-pressed", G_CALLBACK (on_sheet_key), drawer);
  gtk_widget_add_controller (sheet, keys);
  drawer->sheet = sheet;
  gtk_widget_set_parent (sheet, drawer->layer);

  /* a horizontal drag anywhere on it closes it (claimed only past the slop, so rows still take taps and scrolls) */
  gtk_event_controller_set_propagation_phase (GTK_EVENT_CONTROLLER (drag), GTK_PHASE_CAPTURE);
  g_signal_connect (drag, "drag-begin", G_CALLBACK (on_sheet_drag_begin), drawer);
  g_signal_connect (drag, "drag-update", G_CALLBACK (on_sheet_drag_update), drawer);
  g_signal_connect (drag, "drag-end", G_CALLBACK (on_sheet_drag_end), drawer);
  gtk_widget_add_controller (drawer->layer, GTK_EVENT_CONTROLLER (drag));
  gtk_accessible_update_property (GTK_ACCESSIBLE (drawer->layer), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Files"), -1);
  gtk_widget_set_visible (drawer->layer, FALSE);
  return drawer;
}

GtkWidget *
fm_drawer_get_widget (FmDrawer *drawer)
{
  return drawer->layer;
}

void
fm_drawer_free (FmDrawer *drawer)
{
  if (drawer->cancellable)
    g_cancellable_cancel (drawer->cancellable);
  g_clear_object (&drawer->cancellable);
  g_clear_pointer (&drawer->anim, neo_anim_free);
  g_free (drawer);
}
