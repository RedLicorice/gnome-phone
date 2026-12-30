/* The calendar's small dialogs, on libneo's NeoDialog (an AlertDialog inside the window). */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* @index the choice, or −1 when cancelled (Cancel, Back, a tap outside) */
typedef void (*CalChoiceDone) (int index, gpointer data);

/* a title over a list, a tap on a row answers ("which events?") */
void cal_choice_dialog (GtkWidget *parent, const char *title, const char *const *labels, int n_labels,
                        CalChoiceDone done, gpointer data);
/* the same with Cancel and OK, which can be tapped once a row is chosen (deleting a repeating event) */
void cal_radio_dialog  (GtkWidget *parent, const char *title, const char *const *labels, int n_labels,
                        CalChoiceDone done, gpointer data);
/* one of a few, @selected (−1 none) checked: a tap on a row answers, or Cancel */
void cal_list_dialog   (GtkWidget *parent, const char *title, const char *const *labels, int n_labels, int selected,
                        CalChoiceDone done, gpointer data);
/* a question with Cancel and @ok; @done gets 0 for @ok, −1 else */
void cal_confirm_dialog (GtkWidget *parent, const char *question, const char *ok, CalChoiceDone done, gpointer data);

/* a title over a text field holding @text, Cancel and OK; @done gets the text on OK, NULL on cancel */
typedef void (*CalTextDone) (const char *text, gpointer data);
void cal_text_dialog (GtkWidget *parent, const char *title, const char *text, CalTextDone done, gpointer data);

G_END_DECLS
