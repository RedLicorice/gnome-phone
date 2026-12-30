/* The calendar's small dialogs (cal-dialogs.h). */
#include "cal-dialogs.h"

#include <glib/gi18n.h>
#include <neo.h>

typedef struct {
  CalChoiceDone done;
  gpointer data;
  int chosen;
  GtkWidget *ok;
} Choice;

static void
closure_free (gpointer data, GClosure *closure)
{
  g_free (data);
}

/* a row answers with its place in the list, past the standard responses */
#define ROW_RESPONSE 100

static void
on_response (NeoDialog *dialog, int response, Choice *choice)
{
  if (response == NEO_RESPONSE_CANCEL)
    choice->done (-1, choice->data);
  else if (response == NEO_RESPONSE_OK)
    choice->done (choice->chosen, choice->data);
  else
    choice->done (response - ROW_RESPONSE, choice->data);
}

static Choice *
choice_new (NeoDialog *dialog, CalChoiceDone done, gpointer data)
{
  Choice *choice = g_new0 (Choice, 1);

  choice->done = done;
  choice->data = data;
  g_signal_connect_data (dialog, "response", G_CALLBACK (on_response), choice, closure_free, 0);
  return choice;
}

static void
on_item (GtkWidget *row, gpointer dialog)
{
  neo_dialog_respond (dialog, ROW_RESPONSE + gtk_list_box_row_get_index (GTK_LIST_BOX_ROW (row)));
}

void
cal_choice_dialog (GtkWidget *parent, const char *title, const char *const *labels, int n_labels,
                   CalChoiceDone done, gpointer data)
{
  NeoDialog *dialog = neo_dialog_new (title);
  GtkWidget *list = neo_dialog_add_list (dialog);

  for (int i = 0; i < n_labels; i++)
    neo_row_on_activate (neo_row_new (list, NULL, NULL, labels[i], NULL), on_item, dialog);
  neo_dialog_add_button (dialog, _("Cancel"), NEO_RESPONSE_CANCEL);
  choice_new (dialog, done, data);
  neo_dialog_present (dialog, parent);
}

static void
on_radio (GtkWidget *row, gpointer data)
{
  Choice *choice = data;

  neo_row_choose (row);
  choice->chosen = gtk_list_box_row_get_index (GTK_LIST_BOX_ROW (row));
  gtk_widget_set_sensitive (choice->ok, TRUE);
}

void
cal_radio_dialog (GtkWidget *parent, const char *title, const char *const *labels, int n_labels,
                  CalChoiceDone done, gpointer data)
{
  NeoDialog *dialog = neo_dialog_new (title);
  GtkWidget *list = neo_dialog_add_list (dialog);
  Choice *choice = choice_new (dialog, done, data);

  for (int i = 0; i < n_labels; i++)
    neo_row_on_activate (neo_row_new_choice (list, labels[i], FALSE), on_radio, choice);
  neo_dialog_add_button (dialog, _("Cancel"), NEO_RESPONSE_CANCEL);
  choice->ok = neo_dialog_add_button (dialog, _("OK"), NEO_RESPONSE_OK);
  gtk_widget_set_sensitive (choice->ok, FALSE);
  neo_dialog_present (dialog, parent);
}

static void
on_choice (GtkWidget *row, gpointer dialog)
{
  neo_row_choose (row);
  on_item (row, dialog);
}

void
cal_list_dialog (GtkWidget *parent, const char *title, const char *const *labels, int n_labels, int selected,
                 CalChoiceDone done, gpointer data)
{
  NeoDialog *dialog = neo_dialog_new (title);
  GtkWidget *list = neo_dialog_add_list (dialog);

  for (int i = 0; i < n_labels; i++)
    neo_row_on_activate (neo_row_new_choice (list, labels[i], i == selected), on_choice, dialog);
  neo_dialog_add_button (dialog, _("Cancel"), NEO_RESPONSE_CANCEL);
  choice_new (dialog, done, data);
  neo_dialog_present (dialog, parent);
}

void
cal_confirm_dialog (GtkWidget *parent, const char *question, const char *ok, CalChoiceDone done, gpointer data)
{
  NeoDialog *dialog = neo_dialog_new (question);

  neo_dialog_add_button (dialog, _("Cancel"), NEO_RESPONSE_CANCEL);
  neo_dialog_add_button (dialog, ok, NEO_RESPONSE_OK);
  choice_new (dialog, done, data);
  neo_dialog_present (dialog, parent);
}

typedef struct {
  CalTextDone done;
  gpointer data;
  GtkWidget *entry;
} TextAsk;

static void
on_text_response (NeoDialog *dialog, int response, TextAsk *ask)
{
  ask->done (response == NEO_RESPONSE_OK ? gtk_editable_get_text (GTK_EDITABLE (ask->entry)) : NULL, ask->data);
}

static void
on_text_activate (GtkText *entry, NeoDialog *dialog)
{
  neo_dialog_respond (dialog, NEO_RESPONSE_OK);
}

void
cal_text_dialog (GtkWidget *parent, const char *title, const char *text, CalTextDone done, gpointer data)
{
  NeoDialog *dialog = neo_dialog_new (title);
  TextAsk *ask = g_new0 (TextAsk, 1);

  ask->done = done;
  ask->data = data;
  ask->entry = gtk_text_new ();
  gtk_editable_set_text (GTK_EDITABLE (ask->entry), text ? text : "");
  gtk_widget_add_css_class (ask->entry, "neo-field");
  gtk_accessible_update_property (GTK_ACCESSIBLE (ask->entry), GTK_ACCESSIBLE_PROPERTY_LABEL, title, -1);
  g_signal_connect (ask->entry, "activate", G_CALLBACK (on_text_activate), dialog);
  neo_dialog_set_content (dialog, ask->entry);
  neo_dialog_add_button (dialog, _("Cancel"), NEO_RESPONSE_CANCEL);
  neo_dialog_add_button (dialog, _("OK"), NEO_RESPONSE_OK);
  g_signal_connect_data (dialog, "response", G_CALLBACK (on_text_response), ask, closure_free, 0);
  neo_dialog_present (dialog, parent);
  gtk_widget_grab_focus (ask->entry);
}
