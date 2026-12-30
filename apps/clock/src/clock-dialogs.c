/* The Clock's dialogs: see clock-dialogs.h. */
#include "clock-dialogs.h"

#include <glib/gi18n.h>
#include <neo.h>

typedef struct
{
  ClockChoiceDone chosen;
  ClockLabelDone labelled;
  GtkWidget *entry;
  gpointer data;
  GDestroyNotify destroy;
} Answer;

static void
answer_free (gpointer data, GClosure *closure)
{
  Answer *answer = data;

  if (answer->destroy)
    answer->destroy (answer->data);
  g_free (answer);
}

static void
on_choice (GtkWidget *row, gpointer dialog)
{
  neo_row_choose (row);
  neo_dialog_respond (dialog, gtk_list_box_row_get_index (GTK_LIST_BOX_ROW (row)));
}

static void
on_chosen (NeoDialog *dialog, int response, Answer *answer)
{
  answer->chosen (response, answer->data);
}

void
clock_list_dialog (GtkWidget *parent, const char *title, const char *const *labels, int n_labels, int selected,
                   ClockChoiceDone done, gpointer data)
{
  NeoDialog *dialog = neo_dialog_new (title);
  GtkWidget *list = neo_dialog_add_list (dialog);
  Answer *answer = g_new0 (Answer, 1);

  answer->chosen = done;
  answer->data = data;
  for (int i = 0; i < n_labels; i++)
    neo_row_on_activate (neo_row_new_choice (list, labels[i], i == selected), on_choice, dialog);
  neo_dialog_add_button (dialog, _("Cancel"), NEO_RESPONSE_CANCEL);
  g_signal_connect_data (dialog, "response", G_CALLBACK (on_chosen), answer, answer_free, 0);
  neo_dialog_present (dialog, parent);
}

static void
on_labelled (NeoDialog *dialog, int response, Answer *answer)
{
  if (response == NEO_RESPONSE_OK)
    answer->labelled (gtk_editable_get_text (GTK_EDITABLE (answer->entry)), answer->data);
}

static void
on_activate (GtkText *entry, NeoDialog *dialog)
{
  /* the keyboard's Done is OK */
  neo_dialog_respond (dialog, NEO_RESPONSE_OK);
}

void
clock_label_dialog (GtkWidget *parent, const char *label, ClockLabelDone done, gpointer data, GDestroyNotify destroy)
{
  NeoDialog *dialog = neo_dialog_new (_("Label"));
  Answer *answer = g_new0 (Answer, 1);
  GtkWidget *entry = gtk_text_new ();

  answer->labelled = done;
  answer->entry = entry;
  answer->data = data;
  answer->destroy = destroy;
  gtk_editable_set_text (GTK_EDITABLE (entry), label ? label : "");
  gtk_text_set_input_hints (GTK_TEXT (entry), GTK_INPUT_HINT_UPPERCASE_SENTENCES);
  gtk_accessible_update_property (GTK_ACCESSIBLE (entry), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Label"), -1);
  gtk_widget_add_css_class (entry, "neo-field");
  g_signal_connect (entry, "activate", G_CALLBACK (on_activate), dialog);
  neo_dialog_set_content (dialog, entry);
  neo_dialog_add_button (dialog, _("Cancel"), NEO_RESPONSE_CANCEL);
  neo_dialog_add_button (dialog, _("OK"), NEO_RESPONSE_OK);
  g_signal_connect_data (dialog, "response", G_CALLBACK (on_labelled), answer, answer_free, 0);
  neo_dialog_present (dialog, parent);
  gtk_widget_grab_focus (entry);
  gtk_editable_select_region (GTK_EDITABLE (entry), 0, -1);
}
