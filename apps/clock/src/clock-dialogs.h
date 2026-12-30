/* The Clock's dialogs, over the window @parent is in. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* A Settings row's choices: the row's title, the current choice checked, and Cancel. A choice answers at once; there is
 * no OK. @chosen: the index picked, or -1 for Cancel (or Back, or a tap outside) */
typedef void (*ClockChoiceDone) (int chosen, gpointer data);

void clock_list_dialog (GtkWidget *parent, const char *title, const char *const *labels, int n_labels, int selected,
                        ClockChoiceDone done, gpointer data);

/* An alarm's or a timer's label, one line of text that starts selected. @done runs on OK only; @destroy (or NULL) frees
 * @data once the dialog is gone. */
typedef void (*ClockLabelDone) (const char *label, gpointer data);

void clock_label_dialog (GtkWidget *parent, const char *label, ClockLabelDone done, gpointer data,
                         GDestroyNotify destroy);

G_END_DECLS
