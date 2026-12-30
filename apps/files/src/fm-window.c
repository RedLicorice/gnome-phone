/* The window (fm-window.h). */
#include "fm-window.h"
#include "fm-browser.h"
#include "fm-dialogs.h"
#include "fm-drawer.h"
#include "fm-home.h"
#include "fm-icon.h"
#include "fm-jobs.h"
#include "fm-remote-page.h"
#include "fm-settings.h"
#include "fm-share.h"
#include "fm-ui.h"
#include "fm-util.h"

#include <glib/gi18n.h>
#include <neo.h>

#define BACK_MAX        100
#define TOAST_FADE_MS   250
#define TOAST_SHORT_MS  2000    /* Toast.LENGTH_SHORT */

typedef struct {
  FmPageKind page;
  GFile *location;              /* the browser's */
} BackEntry;

/* the window's own part of the shell */
typedef struct {
  FmShell pub;
  /* the toolbar's buttons that come and go */
  GtkWidget *search, *view, *empty, *edit, *add, *overflow;
  char *bottom_mode;            /* what the bottom bar holds now: rebuilt only when it changes */
  GtkWidget *toast, *toast_label;
  NeoAnim *toast_anim;
  guint toast_timeout;
  GtkWidget *back_marker;
  FmSnackAction snack_cb;
  gpointer snack_data;
  GDestroyNotify snack_destroy;
  gulong search_changed;
} Shell;

#define SHELL(s) ((Shell *) (s))

FmShell *
fm_shell_get (GtkWidget *widget)
{
  GtkRoot *root = gtk_widget_get_root (widget);

  return root ? g_object_get_data (G_OBJECT (root), "fm-shell") : NULL;
}

static void
back_entry_free (gpointer data)
{
  BackEntry *entry = data;

  g_clear_object (&entry->location);
  g_free (entry);
}

/* ---- the places ---------------------------------------------------------------------------------------------------- */

GList *
fm_shell_mounts (FmShell *shell)
{
  GList *mounts = g_volume_monitor_get_mounts (shell->monitor), *visible = NULL;

  for (GList *l = mounts; l; l = l->next)
    if (!g_mount_is_shadowed (l->data))
      visible = g_list_prepend (visible, g_object_ref (l->data));
  g_list_free_full (mounts, g_object_unref);
  return g_list_reverse (visible);
}

FmPlace *
fm_shell_place_for (FmShell *shell, GFile *file)
{
  GList *mounts = fm_shell_mounts (shell);
  FmPlace *place = fm_place_find (file, shell->remotes, mounts);

  g_list_free_full (mounts, g_object_unref);
  return place;
}

FmRemote *
fm_shell_find_remote (FmShell *shell, const char *id)
{
  for (guint i = 0; id && i < shell->remotes->len; i++)
    {
      FmRemote *remote = shell->remotes->pdata[i];

      if (!g_strcmp0 (remote->id, id))
        return remote;
    }
  return NULL;
}

void
fm_shell_remotes_changed (FmShell *shell)
{
  g_autoptr(GError) error = NULL;

  if (!fm_remotes_save (shell->remotes, shell->remotes_path, &error))
    g_warning ("Could not save the remotes to %s: %s", shell->remotes_path, error->message);
  fm_remote_page_refresh (shell->remote_page);
  fm_home_refresh (shell->home);
  fm_drawer_refresh (shell->drawer);
  fm_shell_update_bars (shell);
}

/* ---- the toast and the snackbar ------------------------------------------------------------------------------------ */

static void
on_toast_anim (NeoAnim *anim, double value, gpointer data)
{
  Shell *s = data;

  gtk_widget_set_opacity (s->toast, value);
  gtk_widget_set_visible (s->toast, value > 0);
}

static gboolean
on_toast_timeout (gpointer data)
{
  Shell *s = data;

  s->toast_timeout = 0;
  neo_anim_start (s->toast_anim, neo_anim_get_value (s->toast_anim), 0, TOAST_FADE_MS, 0, SPONGY_LINEAR);
  return G_SOURCE_REMOVE;
}

void
fm_shell_toast (FmShell *shell, const char *text)
{
  Shell *s = SHELL (shell);

  gtk_label_set_label (GTK_LABEL (s->toast_label), text);
  g_clear_handle_id (&s->toast_timeout, g_source_remove);
  neo_anim_start (s->toast_anim, neo_anim_get_value (s->toast_anim), 1, TOAST_FADE_MS, 0, SPONGY_LINEAR);
  s->toast_timeout = g_timeout_add (TOAST_FADE_MS + TOAST_SHORT_MS, on_toast_timeout, s);
}

static GtkWidget *
toast_new (Shell *s)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);

  s->toast_label = gtk_label_new (NULL);
  gtk_label_set_wrap (GTK_LABEL (s->toast_label), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (s->toast_label), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_lines (GTK_LABEL (s->toast_label), 2);
  gtk_label_set_ellipsize (GTK_LABEL (s->toast_label), PANGO_ELLIPSIZE_END);
  gtk_label_set_max_width_chars (GTK_LABEL (s->toast_label), 30);
  gtk_label_set_xalign (GTK_LABEL (s->toast_label), 0);
  gtk_box_append (GTK_BOX (box), s->toast_label);
  gtk_widget_add_css_class (box, "neo-toast");
  gtk_widget_add_css_class (box, "fm-toast");
  gtk_widget_set_halign (box, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (box, GTK_ALIGN_END);
  gtk_widget_set_can_target (box, FALSE);
  gtk_widget_set_visible (box, FALSE);
  gtk_accessible_update_property (GTK_ACCESSIBLE (box), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Message"), -1);
  s->toast = box;
  s->toast_anim = neo_anim_new (box, on_toast_anim, s);
  return box;
}

static void
snack_clear (Shell *s)
{
  if (s->snack_destroy && s->snack_data)
    s->snack_destroy (s->snack_data);
  s->snack_cb = NULL;
  s->snack_data = NULL;
  s->snack_destroy = NULL;
}

static void
on_snack_action (gpointer data)
{
  Shell *s = data;
  FmSnackAction cb = s->snack_cb;

  s->snack_cb = NULL;
  if (cb)
    cb (&s->pub, s->snack_data);
}

void
fm_shell_snackbar (FmShell *shell, const char *text, const char *action, FmSnackAction action_cb, gpointer data,
                   GDestroyNotify destroy)
{
  Shell *s = SHELL (shell);

  snack_clear (s);
  s->snack_cb = action_cb;
  s->snack_data = data;
  s->snack_destroy = destroy;
  neo_snackbar_show (NEO_SNACKBAR (shell->snackbar), text, action_cb ? action : NULL,
                     action_cb ? on_snack_action : NULL, s, NEO_SNACKBAR_LONG);
}

void
fm_shell_job_progress (FmShell *shell, double fraction)
{
  gtk_widget_set_visible (shell->job_line, fraction >= 0);
  if (fraction >= 0)
    fm_progress_set_fraction (shell->job_line, fraction);
}

/* ---- going places -------------------------------------------------------------------------------------------------- */

static const char *
page_name (FmPageKind page)
{
  switch (page)
    {
    case FM_PAGE_REMOTE:
      return "remote";
    case FM_PAGE_BROWSER:
      return "browser";
    case FM_PAGE_SETTINGS:
      return "settings";
    case FM_PAGE_HOME:
    default:
      return "home";
    }
}

/* search off without listing again (the next listing replaces it) */
static void
leave_search (FmShell *shell)
{
  Shell *s = SHELL (shell);

  if (!fm_browser_is_searching (shell->browser))
    return;
  fm_browser_search_end (shell->browser);
  g_signal_handler_block (shell->search_entry, s->search_changed);
  gtk_editable_set_text (GTK_EDITABLE (shell->search_entry), "");
  g_signal_handler_unblock (shell->search_entry, s->search_changed);
}

static void
push_back (FmShell *shell)
{
  BackEntry *entry = g_new0 (BackEntry, 1);
  GFile *location = fm_browser_get_location (shell->browser);

  entry->page = shell->page;
  if (shell->page == FM_PAGE_BROWSER && location)
    entry->location = g_object_ref (location);
  else if (shell->page == FM_PAGE_BROWSER)
    entry->page = FM_PAGE_HOME;
  g_ptr_array_add (shell->back, entry);
  if (shell->back->len > BACK_MAX)
    g_ptr_array_remove_index (shell->back, 0);
}

static void
set_page (FmShell *shell, FmPageKind page)
{
  if (page != FM_PAGE_BROWSER)
    {
      FmList *list = fm_browser_get_list (shell->browser);

      leave_search (shell);
      if (fm_list_get_selecting (list))
        fm_list_set_selecting (list, FALSE);
    }
  if (shell->page == FM_PAGE_REMOTE && page != FM_PAGE_REMOTE && fm_remote_page_is_editing (shell->remote_page))
    fm_remote_page_toggle_edit (shell->remote_page);
  shell->page = page;
  gtk_stack_set_visible_child_name (GTK_STACK (shell->pages), page_name (page));
  fm_shell_update_bars (shell);
}

static void
browse (FmShell *shell, GFile *location)
{
  leave_search (shell);
  fm_browser_load (shell->browser, location);
  set_page (shell, FM_PAGE_BROWSER);
}

void
fm_shell_open_location (FmShell *shell, GFile *location)
{
  GFile *current = fm_browser_get_location (shell->browser);

  if (fm_drawer_is_open (shell->drawer))
    fm_drawer_open (shell->drawer, FALSE);
  if (shell->page == FM_PAGE_BROWSER && current && g_file_equal (current, location)
      && !fm_browser_is_searching (shell->browser))
    {
      fm_browser_reload (shell->browser, NULL);
      return;
    }
  push_back (shell);
  browse (shell, location);
}

void
fm_shell_show_page (FmShell *shell, FmPageKind page)
{
  if (fm_drawer_is_open (shell->drawer))
    fm_drawer_open (shell->drawer, FALSE);
  if (page == shell->page)
    return;
  push_back (shell);
  if (page == FM_PAGE_HOME)
    fm_home_refresh (shell->home);
  else if (page == FM_PAGE_REMOTE)
    fm_remote_page_refresh (shell->remote_page);
  set_page (shell, page);
}

/* ---- opening a file ------------------------------------------------------------------------------------------------ */

static void
launch_failed (GtkWidget *window, const GError *error)
{
  FmShell *shell = g_object_get_data (G_OBJECT (window), "fm-shell");

  if (!shell)
    return;
  g_warning ("Could not open the file: %s", error->message);
  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED)
      || g_error_matches (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND)
      || g_error_matches (error, G_IO_ERROR, G_IO_ERROR_FAILED))
    neo_dialog_alert (shell->window, _("No apps are installed to open this type of file"), NULL);
  else
    neo_dialog_alert (shell->window, _("Could not open the file"), error->message);
}

static void
on_launched (GObject *source, GAsyncResult *result, gpointer data)
{
  GtkWidget *window = data;
  g_autoptr(GError) error = NULL;

  if (!g_app_info_launch_default_for_uri_finish (result, &error))
    launch_failed (window, error);
  g_object_unref (window);
}

static gboolean
launch_files (GtkWidget *window, GAppInfo *app, GList *files)
{
  g_autoptr(GAppLaunchContext) context = G_APP_LAUNCH_CONTEXT (gdk_display_get_app_launch_context (
    gtk_widget_get_display (window)));
  g_autoptr(GError) error = NULL;

  if (g_app_info_launch (app, files, context, &error))
    return TRUE;
  launch_failed (window, error);
  return FALSE;
}

static void
on_default_handler (GObject *source, GAsyncResult *result, gpointer data)
{
  GtkWidget *window = data;
  g_autoptr(GError) error = NULL;
  g_autoptr(GAppInfo) app = g_file_query_default_handler_finish (G_FILE (source), result, &error);

  if (!app)
    launch_failed (window, error);
  else
    {
      GList files = { source, NULL, NULL };

      launch_files (window, app, &files);
    }
  g_object_unref (window);
}

/* a local file by its URI, which goes through the OpenURI portal when the app is sandboxed; a server's file by the
 * app for its type, which gets the URI or GVfs's FUSE path for it */
static void
open_file (FmShell *shell, GFile *file)
{
  if (g_file_is_native (file))
    {
      g_autofree char *uri = g_file_get_uri (file);
      g_autoptr(GAppLaunchContext) context = G_APP_LAUNCH_CONTEXT (gdk_display_get_app_launch_context (
        gtk_widget_get_display (shell->window)));

      g_app_info_launch_default_for_uri_async (uri, context, NULL, on_launched, g_object_ref (shell->window));
    }
  else
    g_file_query_default_handler_async (file, G_PRIORITY_DEFAULT, NULL, on_default_handler,
                                        g_object_ref (shell->window));
}

void
fm_shell_open_item_location (FmShell *shell, GFile *location, gboolean is_folder)
{
  if (is_folder)
    fm_shell_open_location (shell, location);
  else
    open_file (shell, location);
}

/* ---- the selection's actions --------------------------------------------------------------------------------------- */

static GPtrArray *
selected_items (FmShell *shell)
{
  return fm_list_get_selected (fm_browser_get_list (shell->browser));
}

/* where the selected rows really are (a recent file's target, not its recent:// entry) */
static GPtrArray *
locations_of (GPtrArray *items)
{
  GPtrArray *files = g_ptr_array_new_with_free_func (g_object_unref);

  for (guint i = 0; i < items->len; i++)
    g_ptr_array_add (files, fm_item_get_location (items->pdata[i]));
  return files;
}

static void
end_selection (FmShell *shell)
{
  fm_list_set_selecting (fm_browser_get_list (shell->browser), FALSE);
  fm_shell_update_bars (shell);
}

void
fm_shell_set_clip (FmShell *shell, GPtrArray *files, gboolean cut)
{
  g_clear_pointer (&shell->clip, g_ptr_array_unref);
  shell->clip = files ? g_ptr_array_ref (files) : NULL;
  shell->clip_cut = cut;
  fm_shell_update_bars (shell);
}

static void
take (FmShell *shell, gboolean cut)
{
  g_autoptr(GPtrArray) items = selected_items (shell);
  g_autoptr(GPtrArray) files = locations_of (items);

  end_selection (shell);
  if (files->len)
    fm_shell_set_clip (shell, files, cut);
}

/* Delete: the question (unless recycling without one), then the job */
typedef struct {
  FmShell *shell;
  GPtrArray *files;
} DeleteRequest;

static void
on_delete_answer (gboolean ok, gboolean permanently, gpointer data)
{
  DeleteRequest *request = data;

  if (ok)
    {
      fm_jobs_delete (request->shell, request->files, !permanently);
      end_selection (request->shell);
    }
  g_ptr_array_unref (request->files);
  g_free (request);
}

static void
delete_selected (FmShell *shell)
{
  g_autoptr(GPtrArray) items = selected_items (shell);
  gboolean in_trash = fm_browser_is_trash (shell->browser);
  gboolean can_trash = !in_trash && items->len > 0;
  gboolean use_trash = g_settings_get_boolean (shell->settings, "use-recycle-bin");
  DeleteRequest *request;

  if (!items->len)
    return;
  for (guint i = 0; i < items->len && can_trash; i++)
    {
      FmItem *item = items->pdata[i];

      can_trash = item->can_trash;
    }
  request = g_new0 (DeleteRequest, 1);
  request->shell = shell;
  /* in the Recycle Bin the entries themselves go; elsewhere the files */
  if (in_trash)
    {
      request->files = g_ptr_array_new_with_free_func (g_object_unref);
      for (guint i = 0; i < items->len; i++)
        g_ptr_array_add (request->files, g_object_ref (((FmItem *) items->pdata[i])->file));
    }
  else
    request->files = locations_of (items);
  if (can_trash && use_trash && !g_settings_get_boolean (shell->settings, "recycle-confirmation"))
    on_delete_answer (TRUE, FALSE, request);
  else
    fm_delete_dialog (shell->window, items, can_trash, use_trash, on_delete_answer, request);
}

static void
restore_selected (FmShell *shell)
{
  g_autoptr(GPtrArray) items = selected_items (shell);

  if (!items->len)
    return;
  fm_jobs_restore (shell, items);
  end_selection (shell);
}

/* Rename */
typedef struct {
  FmShell *shell;
  FmItem *item;
  GFile *file;
} RenameRequest;

static void
rename_request_free (RenameRequest *request)
{
  g_object_unref (request->item);
  g_object_unref (request->file);
  g_free (request);
}

static const char *
check_rename (const char *text, gpointer data)
{
  RenameRequest *request = data;
  FmNameCheck check = fm_check_name (text);
  const char *original = request->item->edit_name ? request->item->edit_name : request->item->name;

  if (check != FM_NAME_OK)
    return fm_name_check_message (check);
  if (g_strcmp0 (text, original) && fm_browser_has_name (request->shell->browser, text))
    return _("File or folder already exists");
  return NULL;
}

static void
on_renamed (GObject *source, GAsyncResult *result, gpointer data)
{
  GtkWidget *window = data;
  FmShell *shell = g_object_get_data (G_OBJECT (window), "fm-shell");
  g_autoptr(GError) error = NULL;
  g_autoptr(GFile) renamed = g_file_set_display_name_finish (G_FILE (source), result, &error);

  if (shell && renamed)
    {
      g_autofree char *name = g_file_get_basename (renamed);

      fm_shell_toast (shell, _("Renamed successfully"));
      if (shell->page == FM_PAGE_BROWSER)
        fm_browser_reload (shell->browser, name);
    }
  else if (shell)
    {
      neo_dialog_alert (shell->window, _("Failed to rename"), error->message);
    }
  g_object_unref (window);
}

static void
on_rename_done (const char *text, gpointer data)
{
  RenameRequest *request = data;
  const char *original = request->item->edit_name ? request->item->edit_name : request->item->name;

  if (text && g_strcmp0 (text, original))
    {
      g_file_set_display_name_async (request->file, text, G_PRIORITY_DEFAULT, NULL, on_renamed,
                                     g_object_ref (request->shell->window));
      end_selection (request->shell);
    }
  rename_request_free (request);
}

static void
rename_selected (FmShell *shell)
{
  g_autoptr(GPtrArray) items = selected_items (shell);
  RenameRequest *request;
  const char *name;
  int end = -1;

  if (items->len != 1)
    return;
  request = g_new0 (RenameRequest, 1);
  request->shell = shell;
  request->item = g_object_ref (items->pdata[0]);
  request->file = fm_item_get_location (request->item);
  name = request->item->edit_name ? request->item->edit_name : request->item->name;
  fm_stem_range (name, fm_item_is_folder (request->item), &end);
  fm_text_dialog (shell->window, _("Rename"), name, end, check_rename, on_rename_done, request);
}

/* Open with: the apps for the file's type */
typedef struct {
  GtkWidget *window;
  GList *apps;
  GFile *file;
} OpenWith;

static void
on_open_with (int index, gpointer data)
{
  OpenWith *open_with = data;
  GAppInfo *app = index >= 0 ? g_list_nth_data (open_with->apps, index) : NULL;

  if (app)
    {
      GList files = { open_with->file, NULL, NULL };

      launch_files (open_with->window, app, &files);
    }
  g_list_free_full (open_with->apps, g_object_unref);
  g_object_unref (open_with->file);
  g_object_unref (open_with->window);
  g_free (open_with);
}

static void
open_with (FmShell *shell, FmItem *item)
{
  OpenWith *request;
  g_autofree FmListRow *rows = NULL;
  guint n;

  if (!item->content_type)
    {
      neo_dialog_alert (shell->window, _("No apps are installed to open this type of file"), NULL);
      return;
    }
  request = g_new0 (OpenWith, 1);
  request->window = g_object_ref (shell->window);
  request->file = fm_item_get_location (item);
  request->apps = g_app_info_get_all_for_type (item->content_type);
  n = g_list_length (request->apps);
  if (!n)
    {
      neo_dialog_alert (shell->window, _("No apps are installed to open this type of file"), NULL);
      on_open_with (-1, request);
      return;
    }
  rows = g_new0 (FmListRow, n);
  for (guint i = 0; i < n; i++)
    {
      GAppInfo *app = g_list_nth_data (request->apps, i);

      rows[i].glyph = FM_GLYPH_FILE;
      rows[i].icon = g_app_info_get_icon (app);
      rows[i].label = g_app_info_get_display_name (app);
    }
  fm_list_dialog (shell->window, _("Open with"), rows, (int) n, on_open_with, request);
}

static void
add_bookmark (FmShell *shell, FmItem *item)
{
  g_autoptr(GFile) location = fm_item_get_location (item);
  g_autofree char *uri = g_file_get_uri (location);

  if (fm_state_add_bookmark (shell->state, uri, item->name))
    {
      fm_shell_toast (shell, _("Bookmark created successfully"));
      fm_drawer_refresh (shell->drawer);
    }
  else
    fm_shell_toast (shell, _("This folder is already bookmarked"));
}

/* More: Share, Add Bookmark (a folder), Open with (a file), Properties. The menu's scrim keeps the selection as it is
 * while it shows, so the choice finds it again. */
static void
on_more_share (gpointer data)
{
  FmShell *shell = data;
  g_autoptr(GPtrArray) items = selected_items (shell);
  g_autoptr(GPtrArray) files = locations_of (items);

  fm_share_files (shell->window, files);
  end_selection (shell);
}

static void
on_more_bookmark (gpointer data)
{
  FmShell *shell = data;
  g_autoptr(GPtrArray) items = selected_items (shell);

  if (items->len)
    add_bookmark (shell, items->pdata[0]);
  end_selection (shell);
}

static void
on_more_open_with (gpointer data)
{
  FmShell *shell = data;
  g_autoptr(GPtrArray) items = selected_items (shell);

  if (items->len)
    open_with (shell, items->pdata[0]);
  end_selection (shell);
}

static void
on_more_properties (gpointer data)
{
  FmShell *shell = data;
  g_autoptr(GPtrArray) items = selected_items (shell);

  if (items->len)
    fm_properties_dialog (shell->window, items);
}

static void
show_more (FmShell *shell, GtkWidget *anchor)
{
  g_autoptr(GPtrArray) items = selected_items (shell);
  g_autoptr(GPtrArray) files = locations_of (items);
  NeoMenu *menu;

  if (!items->len)
    return;
  menu = neo_menu_new ();
  if (fm_share_possible (files))
    neo_menu_append (menu, _("Share"), on_more_share, shell);
  if (items->len == 1 && fm_item_is_folder (items->pdata[0]))
    neo_menu_append (menu, _("Add bookmark"), on_more_bookmark, shell);
  else if (items->len == 1)
    neo_menu_append (menu, _("Open with"), on_more_open_with, shell);
  neo_menu_append (menu, _("Properties"), on_more_properties, shell);
  /* a drop-down with no room under the bar opens above it */
  neo_menu_present (menu, anchor, NEO_MENU_BELOW);
}

/* ---- the toolbar's actions ----------------------------------------------------------------------------------------- */

static void
on_nav (NeoPressable *button, FmShell *shell)
{
  fm_drawer_open (shell->drawer, TRUE);
}

static void
on_back_button (NeoPressable *button, FmShell *shell)
{
  fm_shell_back (shell);
}

static void
on_search (NeoPressable *button, FmShell *shell)
{
  fm_browser_search_begin (shell->browser);
  fm_shell_update_bars (shell);
  gtk_widget_grab_focus (shell->search_entry);
}

static void
on_search_changed (GtkEditable *entry, FmShell *shell)
{
  fm_browser_search_filter (shell->browser, gtk_editable_get_text (entry));
}

static void
on_search_activate (GtkText *entry, FmShell *shell)
{
  fm_browser_search_run (shell->browser, gtk_editable_get_text (GTK_EDITABLE (entry)));
}

static void
on_view (NeoPressable *button, FmShell *shell)
{
  fm_view_dialog (shell->window, shell->settings);
}

static void
on_empty_answer (gboolean ok, gpointer data)
{
  if (ok)
    fm_jobs_empty_trash (data);
}

static void
on_empty (NeoPressable *button, FmShell *shell)
{
  fm_confirm_dialog (shell->window, _("Empty Recycle Bin"), _("Are you sure you want to empty the Recycle Bin?"),
                     _("Delete"), on_empty_answer, shell);
}

static void
on_edit (NeoPressable *button, FmShell *shell)
{
  fm_remote_page_toggle_edit (shell->remote_page);
}

static void
on_add (NeoPressable *button, FmShell *shell)
{
  fm_remote_page_add (shell->remote_page);
}

/* New folder: Create Folder, then the folder scrolled to */
static const char *
check_new_folder (const char *text, gpointer data)
{
  FmShell *shell = data;
  FmNameCheck check = fm_check_name (text);

  if (check == FM_NAME_EMPTY)
    return _("Folder name cannot be empty.");
  if (check != FM_NAME_OK)
    return fm_name_check_message (check);
  if (fm_browser_has_name (shell->browser, text))
    return _("File or folder already exists");
  return NULL;
}

static void
on_folder_made (GObject *source, GAsyncResult *result, gpointer data)
{
  GtkWidget *window = data;
  FmShell *shell = g_object_get_data (G_OBJECT (window), "fm-shell");
  g_autoptr(GError) error = NULL;

  if (g_file_make_directory_finish (G_FILE (source), result, &error))
    {
      g_autofree char *name = g_file_get_basename (G_FILE (source));

      if (shell && shell->page == FM_PAGE_BROWSER)
        fm_browser_reload (shell->browser, name);
    }
  else if (shell)
    {
      neo_dialog_alert (shell->window, _("Failed to create a folder"), error->message);
    }
  g_object_unref (window);
}

static void
on_new_folder_done (const char *text, gpointer data)
{
  FmShell *shell = data;
  GFile *location = fm_browser_get_location (shell->browser);
  g_autoptr(GFile) folder = NULL;

  if (!text || !location)
    return;
  folder = g_file_get_child_for_display_name (location, text, NULL);
  if (!folder)
    folder = g_file_get_child (location, text);
  g_file_make_directory_async (folder, G_PRIORITY_DEFAULT, NULL, on_folder_made, g_object_ref (shell->window));
}

static void
new_folder (FmShell *shell)
{
  if (shell->page != FM_PAGE_BROWSER || fm_browser_is_virtual (shell->browser))
    return;
  fm_text_dialog (shell->window, _("New folder"), _("New folder"), -1, check_new_folder, on_new_folder_done,
                  shell);
}

static void
on_menu_new_folder (gpointer shell)
{
  new_folder (shell);
}

static void
on_menu_refresh (gpointer shell)
{
  fm_shell_reload (shell);
}

static void
on_menu_settings (gpointer shell)
{
  fm_shell_show_page (shell, FM_PAGE_SETTINGS);
}

/* the overflow: Home has Refresh and Settings; a folder New folder and Refresh; the Recycle Bin Refresh */
static void
on_overflow (NeoPressable *button, FmShell *shell)
{
  NeoMenu *menu = neo_menu_new ();

  if (shell->page == FM_PAGE_BROWSER && !fm_browser_is_virtual (shell->browser))
    neo_menu_append (menu, _("New folder"), on_menu_new_folder, shell);
  neo_menu_append (menu, _("Refresh"), on_menu_refresh, shell);
  if (shell->page == FM_PAGE_HOME)
    neo_menu_append (menu, _("Settings"), on_menu_settings, shell);
  neo_menu_present (menu, GTK_WIDGET (button), NEO_MENU_END);
}

static void
on_select_close (NeoPressable *button, FmShell *shell)
{
  end_selection (shell);
}

static void
on_select_all (NeoPressable *button, FmShell *shell)
{
  fm_list_select_all (fm_browser_get_list (shell->browser));
  fm_shell_update_bars (shell);
}

static void
on_select_range (NeoPressable *button, FmShell *shell)
{
  fm_list_select_range (fm_browser_get_list (shell->browser));
  fm_shell_update_bars (shell);
}

/* ---- the bottom bar ------------------------------------------------------------------------------------------------ */

typedef enum {
  BOTTOM_COPY,
  BOTTOM_CUT,
  BOTTOM_DELETE,
  BOTTOM_RENAME,
  BOTTOM_MORE,
  BOTTOM_RESTORE,
  BOTTOM_CANCEL,
  BOTTOM_NEW_FOLDER,
  BOTTOM_PASTE,
} BottomItem;

static void
on_bottom_item (NeoPressable *button, FmShell *shell)
{
  BottomItem item = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (button), "fm-item"));

  switch (item)
    {
    case BOTTOM_COPY:
      take (shell, FALSE);
      break;
    case BOTTOM_CUT:
      take (shell, TRUE);
      break;
    case BOTTOM_DELETE:
      delete_selected (shell);
      break;
    case BOTTOM_RENAME:
      rename_selected (shell);
      break;
    case BOTTOM_MORE:
      show_more (shell, GTK_WIDGET (button));
      break;
    case BOTTOM_RESTORE:
      restore_selected (shell);
      break;
    case BOTTOM_CANCEL:
      fm_shell_set_clip (shell, NULL, FALSE);
      break;
    case BOTTOM_NEW_FOLDER:
      new_folder (shell);
      break;
    case BOTTOM_PASTE:
      {
        GFile *dest = fm_browser_get_location (shell->browser);
        g_autoptr(GPtrArray) clip = shell->clip ? g_ptr_array_ref (shell->clip) : NULL;

        if (!clip || !dest || shell->page != FM_PAGE_BROWSER || fm_browser_is_virtual (shell->browser))
          break;
        fm_jobs_copy (shell, clip, dest, shell->clip_cut);
        fm_shell_set_clip (shell, NULL, FALSE);
        break;
      }
    }
}

/* an action of the bar: its glyph over its name, where the bottom bar of an app has a place */
static void
bottom_item (FmShell *shell, BottomItem item, const char *icon, const char *label, gboolean sensitive)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
  GtkWidget *image = gtk_image_new_from_icon_name (icon);
  GtkWidget *text = fm_label (label, "neo-nav-label", FALSE);
  GtkWidget *button;

  gtk_image_set_pixel_size (GTK_IMAGE (image), 24);
  gtk_label_set_xalign (GTK_LABEL (text), 0.5f);
  gtk_box_append (GTK_BOX (box), image);
  gtk_box_append (GTK_BOX (box), text);
  gtk_widget_set_valign (box, GTK_ALIGN_CENTER);
  button = neo_pressable_new (box);
  gtk_widget_add_css_class (button, "fm-action");
  gtk_widget_set_hexpand (button, TRUE);
  neo_pressable_set_ripple (NEO_PRESSABLE (button), NEO_RIPPLE_CIRCLE, 36);
  gtk_widget_set_sensitive (button, sensitive);
  g_object_set_data (G_OBJECT (button), "fm-item", GINT_TO_POINTER (item));
  g_signal_connect (button, "clicked", G_CALLBACK (on_bottom_item), shell);
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
  gtk_box_append (GTK_BOX (shell->bottom), button);
}

static void
update_bottom (FmShell *shell, gboolean selecting, guint selected)
{
  Shell *s = SHELL (shell);
  gboolean trash = fm_browser_is_trash (shell->browser);
  gboolean can_paste = shell->page == FM_PAGE_BROWSER && !fm_browser_is_virtual (shell->browser)
                       && fm_browser_get_location (shell->browser);
  g_autofree char *mode = NULL;
  GtkWidget *child;

  if (selecting)
    mode = g_strdup_printf ("select:%d:%d", trash, selected == 1);
  else if (shell->clip)
    mode = g_strdup_printf ("paste:%d", can_paste);
  gtk_widget_set_visible (shell->bottom, mode != NULL);
  if (!g_strcmp0 (mode, s->bottom_mode))
    return;
  g_free (s->bottom_mode);
  s->bottom_mode = g_strdup (mode);
  while ((child = gtk_widget_get_first_child (shell->bottom)))
    gtk_box_remove (GTK_BOX (shell->bottom), child);
  if (!mode)
    return;
  if (selecting && trash)
    {
      bottom_item (shell, BOTTOM_RESTORE, "fm-restore-from-trash-symbolic", _("Restore"), TRUE);
      bottom_item (shell, BOTTOM_DELETE, "fm-delete-symbolic", _("Delete"), TRUE);
    }
  else if (selecting)
    {
      bottom_item (shell, BOTTOM_COPY, "fm-content-copy-symbolic", _("Copy"), TRUE);
      bottom_item (shell, BOTTOM_CUT, "fm-content-cut-symbolic", _("Cut"), TRUE);
      bottom_item (shell, BOTTOM_DELETE, "fm-delete-symbolic", _("Delete"), TRUE);
      if (selected == 1)
        bottom_item (shell, BOTTOM_RENAME, "fm-drive-file-rename-outline-symbolic", _("Rename"), TRUE);
      bottom_item (shell, BOTTOM_MORE, "fm-more-vert-symbolic", _("More"), TRUE);
    }
  else
    {
      bottom_item (shell, BOTTOM_CANCEL, "fm-close-symbolic", _("Cancel"), TRUE);
      bottom_item (shell, BOTTOM_NEW_FOLDER, "fm-create-new-folder-symbolic", _("New folder"), can_paste);
      bottom_item (shell, BOTTOM_PASTE, "fm-content-paste-symbolic", _("Paste"), can_paste);
    }
}

/* ---- the bars ------------------------------------------------------------------------------------------------------ */

static gboolean
has_back (FmShell *shell)
{
  FmList *list = fm_browser_get_list (shell->browser);

  return fm_drawer_is_open (shell->drawer) || shell->back->len > 0
         || (shell->page == FM_PAGE_BROWSER && (fm_list_get_selecting (list)
                                                || fm_browser_is_searching (shell->browser)))
         || (shell->page == FM_PAGE_REMOTE && fm_remote_page_is_editing (shell->remote_page));
}

static const char *
page_title (FmShell *shell)
{
  FmPlace *place;

  switch (shell->page)
    {
    case FM_PAGE_REMOTE:
      return _("Remote");
    case FM_PAGE_SETTINGS:
      return _("Settings");
    case FM_PAGE_BROWSER:
      place = fm_browser_get_place (shell->browser);
      return place ? place->name : "";
    case FM_PAGE_HOME:
    default:
      return _("Files");
    }
}

void
fm_shell_update_bars (FmShell *shell)
{
  Shell *s = SHELL (shell);
  FmList *list = fm_browser_get_list (shell->browser);
  gboolean browsing = shell->page == FM_PAGE_BROWSER;
  gboolean selecting = browsing && fm_list_get_selecting (list);
  gboolean searching = browsing && fm_browser_is_searching (shell->browser);
  gboolean trash = browsing && fm_browser_is_trash (shell->browser);
  FmPlace *place = fm_browser_get_place (shell->browser);
  gboolean network = browsing && place && place->kind == FM_PLACE_NETWORK;
  guint selected = selecting ? fm_list_count_selected (list) : 0;
  const char *mode = selecting ? "select" : searching ? "search" : "normal";

  gtk_stack_set_visible_child_name (GTK_STACK (shell->toolbar), mode);
  /* Settings has a bar of its own (neo_page_new) */
  gtk_widget_set_visible (shell->toolbar, shell->page != FM_PAGE_SETTINGS);
  if (selecting)
    {
      g_autofree char *title = g_strdup_printf (ngettext ("%d selected", "%d selected", selected), selected);

      gtk_label_set_text (GTK_LABEL (shell->select_title), title);
    }
  gtk_label_set_text (GTK_LABEL (shell->title), page_title (shell));
  /* the app's name is the main page's big title */
  gtk_widget_remove_css_class (shell->title, shell->page == FM_PAGE_HOME ? "neo-head" : "neo-large-title");
  gtk_widget_add_css_class (shell->title, shell->page == FM_PAGE_HOME ? "neo-large-title" : "neo-head");
  gtk_window_set_title (GTK_WINDOW (shell->window), shell->page == FM_PAGE_HOME ? _("Files") : page_title (shell));

  gtk_widget_set_visible (s->search, browsing && !trash && !network);
  gtk_widget_set_visible (s->view, browsing && !trash);
  /* the View button shows how the folder is shown: rows or tiles */
  gtk_image_set_from_icon_name (GTK_IMAGE (neo_pressable_get_child (NEO_PRESSABLE (s->view))),
                                fm_list_get_grid (list) ? "view-grid-symbolic" : "view-list-symbolic");
  gtk_widget_set_visible (s->empty, trash);
  gtk_widget_set_visible (s->edit, shell->page == FM_PAGE_REMOTE && shell->remotes->len > 0);
  gtk_image_set_from_icon_name (GTK_IMAGE (neo_pressable_get_child (NEO_PRESSABLE (s->edit))),
                                fm_remote_page_is_editing (shell->remote_page) ? "fm-check-symbolic"
                                                                               : "fm-edit-symbolic");
  gtk_widget_set_visible (s->add, shell->page == FM_PAGE_REMOTE);
  gtk_widget_set_visible (s->overflow, shell->page == FM_PAGE_HOME || browsing);

  update_bottom (shell, selecting, selected);
  gtk_widget_set_visible (s->back_marker, has_back (shell));
}

/* ---- Back ---------------------------------------------------------------------------------------------------------- */

gboolean
fm_shell_back (FmShell *shell)
{
  FmList *list = fm_browser_get_list (shell->browser);
  BackEntry *entry;

  if (fm_drawer_is_open (shell->drawer))
    {
      fm_drawer_open (shell->drawer, FALSE);
      fm_shell_update_bars (shell);
      return TRUE;
    }
  if (shell->page == FM_PAGE_BROWSER && fm_list_get_selecting (list))
    {
      end_selection (shell);
      return TRUE;
    }
  if (shell->page == FM_PAGE_BROWSER && fm_browser_is_searching (shell->browser))
    {
      Shell *s = SHELL (shell);

      fm_browser_search_end (shell->browser);
      g_signal_handler_block (shell->search_entry, s->search_changed);
      gtk_editable_set_text (GTK_EDITABLE (shell->search_entry), "");
      g_signal_handler_unblock (shell->search_entry, s->search_changed);
      fm_shell_update_bars (shell);
      return TRUE;
    }
  if (shell->page == FM_PAGE_REMOTE && fm_remote_page_is_editing (shell->remote_page))
    {
      fm_remote_page_toggle_edit (shell->remote_page);
      return TRUE;
    }
  if (!shell->back->len)
    return FALSE;
  entry = g_ptr_array_steal_index (shell->back, shell->back->len - 1);
  if (entry->page == FM_PAGE_BROWSER && entry->location)
    browse (shell, entry->location);
  else
    {
      if (entry->page == FM_PAGE_HOME)
        fm_home_refresh (shell->home);
      else if (entry->page == FM_PAGE_REMOTE)
        fm_remote_page_refresh (shell->remote_page);
      set_page (shell, entry->page);
    }
  back_entry_free (entry);
  return TRUE;
}

static gboolean
on_escape (GtkWidget *widget, GVariant *args, gpointer data)
{
  FmShell *shell = data;

  if (neo_menu_dismiss (shell->window))
    return TRUE;
  if (!fm_shell_back (shell))
    gtk_window_close (GTK_WINDOW (shell->window));
  return TRUE;
}

/* ---- the rest ------------------------------------------------------------------------------------------------------ */

void
fm_shell_reload (FmShell *shell)
{
  if (shell->page == FM_PAGE_BROWSER)
    fm_browser_reload (shell->browser, NULL);
  else if (shell->page == FM_PAGE_HOME)
    fm_home_refresh (shell->home);
  if (fm_drawer_is_open (shell->drawer))
    fm_drawer_refresh (shell->drawer);
  fm_shell_update_bars (shell);
}

static void
on_mounts_changed (GVolumeMonitor *monitor, GMount *mount, FmShell *shell)
{
  if (shell->page == FM_PAGE_HOME)
    fm_home_refresh (shell->home);
  if (fm_drawer_is_open (shell->drawer))
    fm_drawer_refresh (shell->drawer);
}

static void
on_mount_removed (GVolumeMonitor *monitor, GMount *mount, FmShell *shell)
{
  g_autoptr(GFile) root = g_mount_get_root (mount);
  GFile *location = fm_browser_get_location (shell->browser);

  /* a medium taken out under the folder that shows: Home */
  if (shell->page == FM_PAGE_BROWSER && location && fm_file_is_under (location, root) && g_file_is_native (root))
    fm_shell_show_page (shell, FM_PAGE_HOME);
  on_mounts_changed (monitor, mount, shell);
}

static void
on_settings_changed (GSettings *settings, const char *key, FmShell *shell)
{
  if (!g_strcmp0 (key, "show-hidden") || !g_strcmp0 (key, "sort-order") || !g_strcmp0 (key, "show-thumbnails")
      || !g_strcmp0 (key, "view-type"))
    fm_browser_settings_changed (shell->browser);
  if (!g_strcmp0 (key, "view-type"))
    fm_shell_update_bars (shell);
  else if (!g_strcmp0 (key, "show-system"))
    fm_drawer_refresh (shell->drawer);
}

static void
on_list_changed (FmList *list, FmShell *shell)
{
  fm_shell_update_bars (shell);
}

static void
shell_free (gpointer data)
{
  Shell *s = data;
  FmShell *shell = &s->pub;

  snack_clear (s);
  g_clear_handle_id (&s->toast_timeout, g_source_remove);
  g_clear_pointer (&s->toast_anim, neo_anim_free);
  g_signal_handlers_disconnect_by_data (shell->monitor, shell);
  g_signal_handlers_disconnect_by_data (shell->settings, shell);
  fm_browser_free (shell->browser);
  fm_home_free (shell->home);
  fm_remote_page_free (shell->remote_page);
  fm_drawer_free (shell->drawer);
  g_clear_object (&shell->monitor);
  g_clear_object (&shell->settings);
  fm_state_free (shell->state);
  g_ptr_array_unref (shell->remotes);
  g_free (shell->remotes_path);
  g_clear_pointer (&shell->clip, g_ptr_array_unref);
  g_ptr_array_unref (shell->back);
  g_free (s->bottom_mode);
  g_free (s);
}

/* a button at the end of @header */
static GtkWidget *
header_button (GtkWidget *header, const char *icon, const char *name, GCallback clicked, FmShell *shell)
{
  GtkWidget *button = fm_icon_button (icon, name);

  g_signal_connect (button, "clicked", clicked, shell);
  gtk_box_append (GTK_BOX (header), button);
  return button;
}

static GtkWidget *
toolbar_new (Shell *s)
{
  FmShell *shell = &s->pub;
  GtkWidget *stack = gtk_stack_new ();
  GtkWidget *normal = neo_header_new (_("Files"), TRUE), *select = neo_header_new (NULL, FALSE), *search, *button;

  /* normal: ☰, the title, the page's buttons */
  button = fm_icon_button ("fm-menu-symbolic", _("Navigation menu"));
  g_signal_connect (button, "clicked", G_CALLBACK (on_nav), shell);
  gtk_box_prepend (GTK_BOX (normal), button);
  shell->title = neo_header_get_title (normal);
  s->search = header_button (normal, "fm-search-symbolic", _("Search"), G_CALLBACK (on_search), shell);
  s->view = header_button (normal, "view-list-symbolic", _("View"), G_CALLBACK (on_view), shell);
  s->empty = header_button (normal, "fm-delete-symbolic", _("Empty Recycle Bin"), G_CALLBACK (on_empty), shell);
  s->edit = header_button (normal, "fm-edit-symbolic", _("Edit"), G_CALLBACK (on_edit), shell);
  s->add = header_button (normal, "fm-add-symbolic", _("New location"), G_CALLBACK (on_add), shell);
  s->overflow = header_button (normal, "fm-more-vert-symbolic", _("More options"), G_CALLBACK (on_overflow), shell);
  gtk_stack_add_named (GTK_STACK (stack), normal, "normal");

  search = neo_search_new (_("Search"), G_CALLBACK (on_back_button), shell, &shell->search_entry);
  s->search_changed = g_signal_connect (shell->search_entry, "changed", G_CALLBACK (on_search_changed), shell);
  g_signal_connect (shell->search_entry, "activate", G_CALLBACK (on_search_activate), shell);
  gtk_stack_add_named (GTK_STACK (stack), search, "search");

  /* selection: ✕, "N selected", Select All, Select a range */
  button = fm_icon_button ("fm-close-symbolic", _("Done"));
  g_signal_connect (button, "clicked", G_CALLBACK (on_select_close), shell);
  gtk_box_prepend (GTK_BOX (select), button);
  shell->select_title = neo_header_get_title (select);
  header_button (select, "fm-select-all-symbolic", _("Select All"), G_CALLBACK (on_select_all), shell);
  header_button (select, "fm-arrow-range-symbolic", _("Select a range"), G_CALLBACK (on_select_range), shell);
  gtk_stack_add_named (GTK_STACK (stack), select, "select");
  return stack;
}

GtkWidget *
fm_window_new (GtkApplication *app, GSettings *settings)
{
  Shell *s = g_new0 (Shell, 1);
  FmShell *shell = &s->pub;
  GtkWidget *window = neo_window_new (app);
  GtkWidget *main = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *content = gtk_overlay_new ();
  GtkEventController *shortcuts = gtk_shortcut_controller_new ();
  g_autofree char *config_dir = g_build_filename (g_get_user_config_dir (), "neo-files", NULL);
  g_autofree char *state_dir = g_build_filename (g_get_user_state_dir (), "neo-files", NULL);
  GtkOverlay *overlay;

  shell->window = window;
  shell->settings = g_object_ref (settings);
  shell->remotes_path = g_build_filename (config_dir, "remotes.ini", NULL);
  shell->remotes = fm_remotes_load (shell->remotes_path);
  shell->state = fm_state_new (config_dir, state_dir);
  shell->monitor = g_volume_monitor_get ();
  shell->back = g_ptr_array_new_with_free_func (back_entry_free);
  g_object_set_data_full (G_OBJECT (window), "fm-shell", shell, shell_free);
  gtk_window_set_title (GTK_WINDOW (window), _("Files"));

  shell->toolbar = toolbar_new (s);
  gtk_box_append (GTK_BOX (main), shell->toolbar);

  shell->browser = fm_browser_new (shell);
  shell->home = fm_home_new (shell);
  shell->remote_page = fm_remote_page_new (shell);
  shell->settings_page = fm_settings_page_new (shell);
  shell->pages = gtk_stack_new ();
  gtk_stack_set_transition_type (GTK_STACK (shell->pages), GTK_STACK_TRANSITION_TYPE_NONE);
  gtk_stack_add_named (GTK_STACK (shell->pages), fm_home_get_widget (shell->home), "home");
  gtk_stack_add_named (GTK_STACK (shell->pages), fm_remote_page_get_widget (shell->remote_page), "remote");
  gtk_stack_add_named (GTK_STACK (shell->pages), fm_browser_get_widget (shell->browser), "browser");
  gtk_stack_add_named (GTK_STACK (shell->pages), shell->settings_page, "settings");
  gtk_overlay_set_child (GTK_OVERLAY (content), shell->pages);
  /* a hidden job's 2 dp line, at the bottom of the content */
  shell->job_line = fm_progress_new (2);
  gtk_widget_set_valign (shell->job_line, GTK_ALIGN_END);
  gtk_widget_set_visible (shell->job_line, FALSE);
  gtk_widget_set_can_target (shell->job_line, FALSE);
  gtk_overlay_add_overlay (GTK_OVERLAY (content), shell->job_line);
  gtk_widget_set_vexpand (content, TRUE);
  gtk_box_append (GTK_BOX (main), content);

  /* the selection or paste bar: the items in equal columns */
  shell->bottom = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_box_set_homogeneous (GTK_BOX (shell->bottom), TRUE);
  gtk_widget_add_css_class (shell->bottom, "fm-actions");
  gtk_widget_set_visible (shell->bottom, FALSE);
  gtk_box_append (GTK_BOX (main), shell->bottom);
  neo_window_set_content (GTK_WINDOW (window), main);

  overlay = GTK_OVERLAY (g_object_get_data (G_OBJECT (window), "neo-overlay"));
  /* the marker the shell's back gesture sees while Back has something to leave */
  s->back_marker = g_object_new (GTK_TYPE_BOX, "accessible-role", GTK_ACCESSIBLE_ROLE_DIALOG, NULL);
  gtk_accessible_update_property (GTK_ACCESSIBLE (s->back_marker), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Files"), -1);
  gtk_widget_set_can_target (s->back_marker, FALSE);
  gtk_widget_set_visible (s->back_marker, FALSE);
  gtk_overlay_add_overlay (overlay, s->back_marker);
  shell->snackbar = neo_snackbar_new ();
  gtk_overlay_add_overlay (overlay, shell->snackbar);
  gtk_overlay_add_overlay (overlay, toast_new (s));
  shell->drawer = fm_drawer_new (shell);
  gtk_overlay_add_overlay (overlay, fm_drawer_get_widget (shell->drawer));
  fm_drawer_attach_edge (shell->drawer, main);

  g_signal_connect (fm_browser_get_list (shell->browser), "selection-changed", G_CALLBACK (on_list_changed), shell);
  g_signal_connect (shell->monitor, "mount-added", G_CALLBACK (on_mounts_changed), shell);
  g_signal_connect (shell->monitor, "mount-changed", G_CALLBACK (on_mounts_changed), shell);
  g_signal_connect (shell->monitor, "mount-removed", G_CALLBACK (on_mount_removed), shell);
  g_signal_connect (shell->settings, "changed", G_CALLBACK (on_settings_changed), shell);

  gtk_shortcut_controller_add_shortcut (GTK_SHORTCUT_CONTROLLER (shortcuts),
                                        gtk_shortcut_new (gtk_alternative_trigger_new (
                                                            gtk_keyval_trigger_new (GDK_KEY_Escape, 0),
                                                            gtk_keyval_trigger_new (GDK_KEY_Back, 0)),
                                                          gtk_callback_action_new (on_escape, shell, NULL)));
  gtk_widget_add_controller (window, shortcuts);

  fm_home_refresh (shell->home);
  shell->page = FM_PAGE_HOME;
  gtk_stack_set_visible_child_name (GTK_STACK (shell->pages), "home");
  fm_shell_update_bars (shell);
  return window;
}
