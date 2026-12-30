/* The dialogs (fm-dialogs.h). */
#include "fm-dialogs.h"
#include "fm-icon.h"
#include "fm-item.h"
#include "fm-ui.h"
#include "fm-util.h"

#include <glib/gi18n.h>

NeoDialog *
fm_dialog_new (const char *title, GtkWidget **content)
{
  NeoDialog *dialog = neo_dialog_new (title);

  *content = gtk_box_new (GTK_ORIENTATION_VERTICAL, 14);
  neo_dialog_set_content (dialog, *content);
  return dialog;
}

GtkWidget *
fm_entry_new (const char *text)
{
  GtkWidget *entry = gtk_entry_new ();

  gtk_widget_add_css_class (entry, "neo-field");
  if (text)
    gtk_editable_set_text (GTK_EDITABLE (entry), text);
  gtk_widget_set_hexpand (entry, TRUE);
  return entry;
}

GtkWidget *
fm_form_row (const char *label, GtkWidget *field)
{
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);

  gtk_box_append (GTK_BOX (row), fm_label (label, "neo-row-sub", FALSE));
  gtk_box_append (GTK_BOX (row), field);
  return row;
}

/* ---- the name field --------------------------------------------------------------------------------------------- */

typedef struct {
  GtkWidget *entry;
  FmTextCheck check;
  FmTextDone done;
  gpointer data;
  int select_end;
} TextDialog;

static const char *
text_problem (TextDialog *text)
{
  return text->check ? text->check (gtk_editable_get_text (GTK_EDITABLE (text->entry)), text->data) : NULL;
}

/* a bad name is in the alarm colour; why it is bad is told when OK is pressed */
static void
text_changed (GtkEditable *entry, TextDialog *text)
{
  if (text_problem (text))
    gtk_widget_add_css_class (text->entry, "neo-danger");
  else
    gtk_widget_remove_css_class (text->entry, "neo-danger");
}

/* OK takes only a good name; for a bad one a popup says why and the dialog stays */
static gboolean
accept_text (NeoDialog *dialog, int response, gpointer data)
{
  TextDialog *text = data;
  const char *problem = response == NEO_RESPONSE_OK ? text_problem (text) : NULL;

  if (problem)
    neo_dialog_alert (text->entry, problem, NULL);
  return !problem;
}

static void
on_text_response (NeoDialog *dialog, int response, TextDialog *text)
{
  g_autofree char *value = g_strdup (gtk_editable_get_text (GTK_EDITABLE (text->entry)));

  text->done (response == NEO_RESPONSE_OK ? value : NULL, text->data);
}

static void
on_text_activate (GtkEntry *entry, NeoDialog *dialog)
{
  if (accept_text (dialog, NEO_RESPONSE_OK, g_object_get_data (G_OBJECT (dialog), "fm-text")))
    neo_dialog_respond (dialog, NEO_RESPONSE_OK);
}

static gboolean
select_stem (gpointer data)
{
  TextDialog *text = data;

  gtk_widget_grab_focus (text->entry);
  gtk_editable_select_region (GTK_EDITABLE (text->entry), 0, text->select_end);
  return G_SOURCE_REMOVE;
}

void
fm_text_dialog (GtkWidget *parent, const char *title, const char *value, int select_end, FmTextCheck check,
                FmTextDone done, gpointer data)
{
  NeoDialog *dialog = neo_dialog_new (title);
  TextDialog *text = g_new0 (TextDialog, 1);

  text->check = check;
  text->done = done;
  text->data = data;
  text->select_end = select_end;
  text->entry = fm_entry_new (value);
  neo_dialog_set_content (dialog, text->entry);
  neo_dialog_add_button (dialog, _("Cancel"), NEO_RESPONSE_CANCEL);
  neo_dialog_add_button (dialog, _("OK"), NEO_RESPONSE_OK);
  neo_dialog_set_accept (dialog, accept_text, text);
  g_object_set_data_full (G_OBJECT (dialog), "fm-text", text, g_free);
  g_signal_connect (text->entry, "changed", G_CALLBACK (text_changed), text);
  g_signal_connect (text->entry, "activate", G_CALLBACK (on_text_activate), dialog);
  g_signal_connect (dialog, "response", G_CALLBACK (on_text_response), text);
  text_changed (GTK_EDITABLE (text->entry), text);
  neo_dialog_present (dialog, parent);
  /* after the dialog's own focus, which selects all */
  g_idle_add_full (G_PRIORITY_DEFAULT_IDLE, select_stem, text, NULL);
}

/* ---- a question ------------------------------------------------------------------------------------------------ */

typedef struct {
  FmConfirmDone done;
  gpointer data;
} Confirm;

static void
on_confirm_response (NeoDialog *dialog, int response, Confirm *confirm)
{
  confirm->done (response == NEO_RESPONSE_OK, confirm->data);
}

void
fm_confirm_dialog (GtkWidget *parent, const char *title, const char *message, const char *yes, FmConfirmDone done,
                   gpointer data)
{
  NeoDialog *dialog = neo_dialog_new (title);
  Confirm *confirm = g_new0 (Confirm, 1);

  confirm->done = done;
  confirm->data = data;
  neo_dialog_set_message (dialog, message);
  neo_dialog_add_button (dialog, _("Cancel"), NEO_RESPONSE_CANCEL);
  neo_dialog_add_button (dialog, yes, NEO_RESPONSE_OK);
  g_object_set_data_full (G_OBJECT (dialog), "fm-confirm", confirm, g_free);
  g_signal_connect (dialog, "response", G_CALLBACK (on_confirm_response), confirm);
  neo_dialog_present (dialog, parent);
}

/* ---- a list to pick from ---------------------------------------------------------------------------------------- */

typedef struct {
  FmChosen chosen;
  gpointer data;
  int index;
} ListDialog;

static void
on_list_row (GtkWidget *row, gpointer dialog)
{
  ListDialog *list = g_object_get_data (G_OBJECT (dialog), "fm-list");

  list->index = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (row), "fm-index"));
  neo_dialog_respond (dialog, NEO_RESPONSE_OK);
}

static void
on_list_response (NeoDialog *dialog, int response, ListDialog *list)
{
  list->chosen (response == NEO_RESPONSE_OK ? list->index : -1, list->data);
}

void
fm_list_dialog (GtkWidget *parent, const char *title, const FmListRow *rows, int n_rows, FmChosen chosen,
                gpointer data)
{
  NeoDialog *dialog = neo_dialog_new (title);
  GtkWidget *group = neo_dialog_add_list (dialog);
  ListDialog *list = g_new0 (ListDialog, 1);

  list->chosen = chosen;
  list->data = data;
  list->index = -1;
  for (int i = 0; i < n_rows; i++)
    {
      GtkWidget *row = neo_row_new (group, fm_glyph_icon (rows[i].glyph), fm_glyph_tint (rows[i].glyph), rows[i].label,
                                    NULL);

      if (rows[i].icon)
        {
          GtkWidget *icon = gtk_image_new_from_gicon (rows[i].icon);

          gtk_image_set_pixel_size (GTK_IMAGE (icon), 40);
          neo_row_set_leading (row, icon);
        }
      g_object_set_data (G_OBJECT (row), "fm-index", GINT_TO_POINTER (i));
      neo_row_on_activate (row, on_list_row, dialog);
    }
  g_object_set_data_full (G_OBJECT (dialog), "fm-list", list, g_free);
  g_signal_connect (dialog, "response", G_CALLBACK (on_list_response), list);
  neo_dialog_present (dialog, parent);
}

/* ---- counting in a worker (Properties, Delete) ------------------------------------------------------------------- */

typedef void (*Counted) (const FmCount *count, gpointer data);

typedef struct {
  GPtrArray *files;             /* GFile */
  FmCount count;
} CountJob;

static void
count_job_free (gpointer data)
{
  CountJob *job = data;

  g_ptr_array_unref (job->files);
  g_free (job);
}

static void
count_thread (GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
  CountJob *job = data;

  for (guint i = 0; i < job->files->len && !g_cancellable_is_cancelled (cancellable); i++)
    fm_count_tree (job->files->pdata[i], cancellable, &job->count);
  g_task_return_boolean (task, !g_cancellable_is_cancelled (cancellable));
}

typedef struct {
  Counted counted;
  gpointer data;
} CountReply;

static void
on_counted (GObject *source, GAsyncResult *result, gpointer data)
{
  CountReply *reply = data;
  CountJob *job = g_task_get_task_data (G_TASK (result));

  if (g_task_propagate_boolean (G_TASK (result), NULL))
    reply->counted (&job->count, reply->data);
  g_free (reply);
}

static void
cancel_and_unref (gpointer cancellable)
{
  g_cancellable_cancel (cancellable);
  g_object_unref (cancellable);
}

/* counts @items; the count is dropped when @owner (the dialog) goes first */
static void
count_items (GPtrArray *items, GtkWidget *owner, Counted counted, gpointer data)
{
  GCancellable *cancellable = g_cancellable_new ();
  CountJob *job = g_new0 (CountJob, 1);
  CountReply *reply = g_new0 (CountReply, 1);
  g_autoptr(GTask) task = NULL;

  job->files = g_ptr_array_new_with_free_func (g_object_unref);
  for (guint i = 0; i < items->len; i++)
    g_ptr_array_add (job->files, g_object_ref (((FmItem *) items->pdata[i])->file));
  reply->counted = counted;
  reply->data = data;
  task = g_task_new (NULL, cancellable, on_counted, reply);
  g_task_set_task_data (task, job, count_job_free);
  g_task_run_in_thread (task, count_thread);
  /* the dialog cancels its count when it goes */
  g_object_set_data_full (G_OBJECT (owner), "fm-count", cancellable, cancel_and_unref);
}

/* ---- Properties --------------------------------------------------------------------------------------------------- */

/* what it is, and its value under it (returned) */
static GtkWidget *
property_row (GtkWidget *list, const char *label, const char *value)
{
  return neo_row_get_sub (neo_row_new (list, NULL, NULL, label, value));
}

typedef struct {
  GtkWidget *size, *contents;
} Properties;

static void
on_properties_counted (const FmCount *count, gpointer data)
{
  Properties *properties = data;
  g_autofree char *size = fm_format_size (count->bytes);
  g_autofree char *contents = NULL;

  if (properties->size)
    gtk_label_set_text (GTK_LABEL (properties->size), size);
  if (properties->contents)
    {
      /* the folders asked about are not their own contents */
      guint top = GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (properties->contents), "fm-top"));

      contents = g_strdup_printf (_("Folder : %u, File : %u"), count->folders > top ? count->folders - top : 0,
                                  count->files);
      gtk_label_set_text (GTK_LABEL (properties->contents), contents);
    }
}

void
fm_properties_dialog (GtkWidget *parent, GPtrArray *items)
{
  NeoDialog *dialog = neo_dialog_new (_("Properties"));
  GtkWidget *content = neo_dialog_add_list (dialog);
  Properties *properties = g_new0 (Properties, 1);
  FmItem *first = items->pdata[0];
  guint folders = 0;
  gboolean any_folder = FALSE;

  for (guint i = 0; i < items->len; i++)
    if (fm_item_is_folder (items->pdata[i]))
      {
        folders++;
        any_folder = TRUE;
      }
  if (items->len == 1)
    {
      g_autofree char *type = NULL;
      g_autofree char *modified = first->mtime ? fm_format_date_time (first->mtime) : NULL;
      g_autofree char *path = fm_display_path (first->file);

      if (fm_item_is_folder (first))
        type = g_strdup (_("Folder"));
      else if (first->content_type)
        type = g_content_type_get_description (first->content_type);
      property_row (content, _("Name"), first->name);
      property_row (content, _("Type"), type ? type : "-");
      if (any_folder)
        {
          properties->size = property_row (content, _("Size"), _("Calculating…"));
          properties->contents = property_row (content, _("Contents"), _("Calculating…"));
        }
      else
        {
          g_autofree char *size = fm_format_size (first->size);

          property_row (content, _("Size"), size);
        }
      if (modified)
        property_row (content, _("Modified"), modified);
      gtk_label_set_selectable (GTK_LABEL (property_row (content, _("Path"), path)), TRUE);
      if (first->mode)
        {
          g_autofree char *permissions = fm_format_permissions (first->mode);

          property_row (content, _("Permissions"), permissions);
        }
      property_row (content, _("Hidden"), first->hidden ? _("Yes") : _("No"));
    }
  else
    {
      g_autoptr(GFile) parent_dir = g_file_get_parent (first->file);
      g_autofree char *path = parent_dir ? fm_display_path (parent_dir) : NULL;

      properties->size = property_row (content, _("Size"), _("Calculating…"));
      properties->contents = property_row (content, _("Contents"), _("Calculating…"));
      if (path)
        gtk_label_set_selectable (GTK_LABEL (property_row (content, _("Path"), path)), TRUE);
    }
  if (properties->contents)
    g_object_set_data (G_OBJECT (properties->contents), "fm-top", GUINT_TO_POINTER (folders));
  neo_dialog_add_button (dialog, _("OK"), NEO_RESPONSE_OK);
  g_object_set_data_full (G_OBJECT (dialog), "fm-properties", properties, g_free);
  if (properties->size)
    count_items (items, GTK_WIDGET (dialog), on_properties_counted, properties);
  neo_dialog_present (dialog, parent);
}

/* ---- View ------------------------------------------------------------------------------------------------------- */

typedef struct {
  GSettings *settings;
  GtkWidget *type, *sort;       /* the choices: List, Grid; the orders from FM_SORT_NAME_UP on */
  GtkWidget *hidden, *thumbnails;
} View;

static void
view_free (gpointer data)
{
  View *view = data;

  g_object_unref (view->settings);
  g_free (view);
}

static void
on_view_response (NeoDialog *dialog, int response, View *view)
{
  if (response != NEO_RESPONSE_OK)
    return;
  g_settings_set_string (view->settings, "view-type", fm_choice_get (view->type) == 1 ? "grid" : "list");
  g_settings_set_string (view->settings, "sort-order",
                         fm_sort_to_string (FM_SORT_NAME_UP + fm_choice_get (view->sort)));
  g_settings_set_boolean (view->settings, "show-hidden", gtk_switch_get_active (GTK_SWITCH (view->hidden)));
  g_settings_set_boolean (view->settings, "show-thumbnails", gtk_switch_get_active (GTK_SWITCH (view->thumbnails)));
}

void
fm_view_dialog (GtkWidget *parent, GSettings *settings)
{
  const char *types[] = { _("List"), _("Grid") };
  const char *orders[] = { _("Name ▲"), _("Name ▼"), _("Size ▲"), _("Size ▼"), _("Date ▲"), _("Date ▼"), _("Type ▲"),
                           _("Type ▼") };
  GtkWidget *content;
  NeoDialog *dialog = fm_dialog_new (_("View"), &content);
  View *view = g_new0 (View, 1);
  g_autofree char *current = g_settings_get_string (settings, "sort-order");
  g_autofree char *type = g_settings_get_string (settings, "view-type");

  view->settings = g_object_ref (settings);
  view->type = fm_choice_new (types, G_N_ELEMENTS (types), 2, !g_strcmp0 (type, "grid"));
  view->sort = fm_choice_new (orders, G_N_ELEMENTS (orders), 2, (int) fm_sort_from_string (current) - FM_SORT_NAME_UP);
  gtk_box_append (GTK_BOX (content), view->type);
  gtk_box_append (GTK_BOX (content), fm_form_row (_("Sort by"), view->sort));
  gtk_box_append (GTK_BOX (content), fm_switch_row (_("Show hidden files"),
                                                    g_settings_get_boolean (settings, "show-hidden"), &view->hidden));
  gtk_box_append (GTK_BOX (content), fm_switch_row (_("Show thumbnails"),
                                                    g_settings_get_boolean (settings, "show-thumbnails"),
                                                    &view->thumbnails));
  neo_dialog_add_button (dialog, _("Cancel"), NEO_RESPONSE_CANCEL);
  neo_dialog_add_button (dialog, _("OK"), NEO_RESPONSE_OK);
  g_object_set_data_full (G_OBJECT (dialog), "fm-view", view, view_free);
  g_signal_connect (dialog, "response", G_CALLBACK (on_view_response), view);
  neo_dialog_present (dialog, parent);
}

/* ---- Delete ----------------------------------------------------------------------------------------------------- */

typedef struct {
  GPtrArray *items;
  GtkWidget *message, *count;
  GtkWidget *permanent;         /* the switch, or NULL: there is no Recycle Bin for them */
  FmDeleteDone done;
  gpointer data;
} Delete;

static void
delete_free (gpointer data)
{
  Delete *del = data;

  g_ptr_array_unref (del->items);
  g_free (del);
}

static void
delete_message (Delete *del)
{
  gboolean permanently = !del->permanent || gtk_switch_get_active (GTK_SWITCH (del->permanent));
  g_autofree char *text = NULL;

  if (del->items->len == 1)
    text = g_strdup_printf (permanently ? _("Are you sure you want to delete '%s'?")
                                        : _("Move '%s' to the Recycle Bin?"),
                            ((FmItem *) del->items->pdata[0])->name);
  else if (permanently)
    text = g_strdup_printf (ngettext ("Are you sure you want to delete %d item?",
                                      "Are you sure you want to delete %d items?", del->items->len),
                            del->items->len);
  else
    text = g_strdup_printf (ngettext ("Move %d item to the Recycle Bin?",
                                      "Move %d items to the Recycle Bin?", del->items->len),
                            del->items->len);
  gtk_label_set_text (GTK_LABEL (del->message), text);
}

static void
on_permanent_toggled (GtkSwitch *permanent, GParamSpec *pspec, Delete *del)
{
  delete_message (del);
}

static void
on_delete_counted (const FmCount *count, gpointer data)
{
  Delete *del = data;
  g_autofree char *size = fm_format_size (count->bytes);
  g_autofree char *text = g_strdup_printf (_("Folder : %u, File : %u, Size : %s"), count->folders, count->files, size);

  gtk_label_set_text (GTK_LABEL (del->count), text);
  gtk_widget_set_visible (del->count, TRUE);
}

static void
on_delete_response (NeoDialog *dialog, int response, Delete *del)
{
  gboolean permanently = !del->permanent || gtk_switch_get_active (GTK_SWITCH (del->permanent));

  del->done (response == NEO_RESPONSE_OK, permanently, del->data);
}

void
fm_delete_dialog (GtkWidget *parent, GPtrArray *items, gboolean can_trash, gboolean use_trash, FmDeleteDone done,
                  gpointer data)
{
  GtkWidget *content;
  NeoDialog *dialog = fm_dialog_new (_("Delete"), &content);
  Delete *del = g_new0 (Delete, 1);

  del->items = g_ptr_array_ref (items);
  del->done = done;
  del->data = data;
  del->message = fm_label (NULL, "neo-dialog-message", TRUE);
  del->count = fm_label (NULL, "neo-row-sub", TRUE);
  gtk_widget_set_visible (del->count, FALSE);
  gtk_box_append (GTK_BOX (content), del->message);
  gtk_box_append (GTK_BOX (content), del->count);
  if (can_trash)
    {
      gtk_box_append (GTK_BOX (content), fm_switch_row (_("Permanently delete"), !use_trash, &del->permanent));
      g_signal_connect (del->permanent, "notify::active", G_CALLBACK (on_permanent_toggled), del);
    }
  delete_message (del);
  neo_dialog_add_button (dialog, _("Cancel"), NEO_RESPONSE_CANCEL);
  neo_dialog_add_button (dialog, _("Delete"), NEO_RESPONSE_OK);
  g_object_set_data_full (G_OBJECT (dialog), "fm-delete", del, delete_free);
  g_signal_connect (dialog, "response", G_CALLBACK (on_delete_response), del);
  count_items (items, GTK_WIDGET (dialog), on_delete_counted, del);
  neo_dialog_present (dialog, parent);
}
