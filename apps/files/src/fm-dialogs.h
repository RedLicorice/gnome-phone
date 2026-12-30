/* The dialogs, on libneo's NeoDialog. */
#pragma once

#include <gtk/gtk.h>
#include <neo.h>

#include "fm-places.h"

G_BEGIN_DECLS

/* a dialog with this title and a content box to fill */
NeoDialog  *fm_dialog_new         (const char *title, GtkWidget **content);
/* a text field, and a form's line: the label over its field */
GtkWidget  *fm_entry_new          (const char *text);
GtkWidget  *fm_form_row           (const char *label, GtkWidget *field);

/* the name field: Create Folder, Rename, a bookmark's or a remote's name. @check says what is wrong with a text that
 * is not good (a popup tells it on OK, and the dialog stays), or NULL. @select_end: the characters
 * selected from the start (the stem of a file's name), -1 for all. @done gets the text, or NULL when cancelled. */
typedef const char *(*FmTextCheck) (const char *text, gpointer data);
typedef void (*FmTextDone) (const char *text, gpointer data);
void        fm_text_dialog        (GtkWidget *parent, const char *title, const char *text, int select_end,
                                   FmTextCheck check, FmTextDone done, gpointer data);

/* a question; @yes: its button in words */
typedef void (*FmConfirmDone) (gboolean ok, gpointer data);
void        fm_confirm_dialog     (GtkWidget *parent, const char *title, const char *message, const char *yes,
                                   FmConfirmDone done, gpointer data);

/* a list to pick from (Add Remote, Open with): rows of a badge and a label, no buttons; -1 when cancelled */
typedef struct {
  FmGlyph glyph;                /* its badge, unless @icon is set */
  GIcon *icon;                  /* an app's icon (Open with) */
  const char *label;
} FmListRow;
typedef void (*FmChosen) (int index, gpointer data);
void        fm_list_dialog        (GtkWidget *parent, const char *title, const FmListRow *rows, int n_rows,
                                   FmChosen chosen, gpointer data);

/* Properties of the items (FmItem), their size and contents counted in a worker */
void        fm_properties_dialog  (GtkWidget *parent, GPtrArray *items);
/* View: the sort order, Show hidden files, Show thumbnails, written to @settings on OK */
void        fm_view_dialog        (GtkWidget *parent, GSettings *settings);

/* Delete: the question for the items (FmItem), the count line, and "Permanently delete" when they can go to the
 * Recycle Bin (@can_trash), checked unless @use_trash. @done gets whether to go on and whether permanently. */
typedef void (*FmDeleteDone) (gboolean ok, gboolean permanently, gpointer data);
void        fm_delete_dialog      (GtkWidget *parent, GPtrArray *items, gboolean can_trash, gboolean use_trash,
                                   FmDeleteDone done, gpointer data);

G_END_DECLS
