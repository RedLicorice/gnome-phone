/* The time picker (cal-time-picker.h). */
#include "cal-time-picker.h"
#include "cal-format.h"
#include "cal-page.h"

#include <glib/gi18n.h>
#include <neo.h>
#include <stdlib.h>

typedef struct {
  NeoDialog *dialog;
  GtkWidget *box, *dial;        /* the dialog's content; the NeoTimePicker, or NULL while one types */
  GtkWidget *typed, *hour, *minute, *period, *mode;
  gboolean h24, pm;
  CalTimeChosen chosen;
  gpointer data;
} Picker;

static void
picker_free (gpointer data, GClosure *closure)
{
  g_free (data);
}

/* what is typed: an empty field is 0, more than there is the most there is */
static void
typed_time (Picker *picker, int *hour, int *minute)
{
  *hour = CLAMP (atoi (gtk_editable_get_text (GTK_EDITABLE (picker->hour))), 0, picker->h24 ? 23 : 12);
  *minute = CLAMP (atoi (gtk_editable_get_text (GTK_EDITABLE (picker->minute))), 0, 59);
  if (!picker->h24)
    *hour = *hour % 12 + (picker->pm ? 12 : 0);
}

static void
current_time (Picker *picker, int *hour, int *minute)
{
  if (picker->dial)
    neo_time_picker_get_time (NEO_TIME_PICKER (picker->dial), hour, minute);
  else
    typed_time (picker, hour, minute);
}

static void
on_response (NeoDialog *dialog, int response, Picker *picker)
{
  int hour, minute;

  if (response != NEO_RESPONSE_OK)
    return;
  current_time (picker, &hour, &minute);
  picker->chosen (hour, minute, picker->data);
}

static void
show_period (Picker *picker)
{
  gtk_label_set_label (GTK_LABEL (neo_pressable_get_child (NEO_PRESSABLE (picker->period))),
                       picker->pm ? _("PM") : _("AM"));
}

static void
on_period (NeoPressable *button, Picker *picker)
{
  picker->pm = !picker->pm;
  show_period (picker);
}

static void
type_in (GtkWidget *field)
{
  gtk_widget_grab_focus (field);
  gtk_editable_select_region (GTK_EDITABLE (field), 0, -1);
}

/* two digits of the hour go on to the minute */
static void
on_hour_changed (GtkEditable *field, Picker *picker)
{
  if (gtk_widget_get_mapped (GTK_WIDGET (field)) && g_utf8_strlen (gtk_editable_get_text (field), -1) == 2)
    type_in (picker->minute);
}

static void
on_hour_done (GtkText *field, Picker *picker)
{
  type_in (picker->minute);
}

static void
on_minute_done (GtkText *field, Picker *picker)
{
  neo_dialog_respond (picker->dialog, NEO_RESPONSE_OK);
}

static void
set_mode_button (Picker *picker)
{
  gtk_image_set_from_icon_name (GTK_IMAGE (neo_pressable_get_child (NEO_PRESSABLE (picker->mode))),
                                picker->dial ? "cal-keyboard-symbolic" : "cal-schedule-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (picker->mode), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  picker->dial ? _("Switch to text input mode for the time input.")
                                               : _("Switch to clock mode for the time input."), -1);
}

static void
add_dial (Picker *picker, int hour, int minute)
{
  picker->dial = neo_time_picker_new (hour, minute, picker->h24);
  gtk_box_prepend (GTK_BOX (picker->box), picker->dial);
}

static void
on_mode (NeoPressable *button, Picker *picker)
{
  int hour, minute;

  current_time (picker, &hour, &minute);
  if (picker->dial)
    {
      g_autofree char *h = g_strdup_printf ("%d", picker->h24 ? hour : hour % 12 ? hour % 12 : 12);
      g_autofree char *m = g_strdup_printf ("%02d", minute);

      gtk_box_remove (GTK_BOX (picker->box), picker->dial);
      picker->dial = NULL;
      picker->pm = hour >= 12;
      show_period (picker);
      gtk_editable_set_text (GTK_EDITABLE (picker->hour), h);
      gtk_editable_set_text (GTK_EDITABLE (picker->minute), m);
      gtk_widget_set_visible (picker->typed, TRUE);
      type_in (picker->hour);
    }
  else
    {
      gtk_widget_set_visible (picker->typed, FALSE);
      add_dial (picker, hour, minute);
    }
  set_mode_button (picker);
}

static GtkWidget *
number_field (const char *name)
{
  GtkWidget *field = gtk_text_new ();

  gtk_text_set_max_length (GTK_TEXT (field), 2);
  gtk_text_set_input_purpose (GTK_TEXT (field), GTK_INPUT_PURPOSE_DIGITS);
  gtk_editable_set_alignment (GTK_EDITABLE (field), 0.5);
  gtk_editable_set_width_chars (GTK_EDITABLE (field), 2);
  gtk_editable_set_max_width_chars (GTK_EDITABLE (field), 2);
  gtk_widget_set_hexpand (field, TRUE);
  gtk_widget_add_css_class (field, "neo-field");
  gtk_accessible_update_property (GTK_ACCESSIBLE (field), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
  return field;
}

void
cal_time_picker_show (GtkWidget *parent, int hour, int minute, CalTimeChosen chosen, gpointer data)
{
  Picker *picker = g_new0 (Picker, 1);

  picker->dialog = neo_dialog_new (NULL);
  picker->h24 = cal_format_uses_24h ();
  picker->chosen = chosen;
  picker->data = data;
  picker->box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);

  picker->typed = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  picker->hour = number_field (_("Hour"));
  picker->minute = number_field (_("Minute"));
  g_signal_connect (picker->hour, "changed", G_CALLBACK (on_hour_changed), picker);
  g_signal_connect (picker->hour, "activate", G_CALLBACK (on_hour_done), picker);
  g_signal_connect (picker->minute, "activate", G_CALLBACK (on_minute_done), picker);
  picker->period = neo_button_new (_("AM"), FALSE);
  gtk_accessible_update_property (GTK_ACCESSIBLE (picker->period), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION,
                                  _("Select AM or PM"), -1);
  g_signal_connect (picker->period, "clicked", G_CALLBACK (on_period), picker);
  gtk_widget_set_visible (picker->period, !picker->h24);
  gtk_box_append (GTK_BOX (picker->typed), picker->hour);
  gtk_box_append (GTK_BOX (picker->typed), gtk_label_new (":"));
  gtk_box_append (GTK_BOX (picker->typed), picker->minute);
  gtk_box_append (GTK_BOX (picker->typed), picker->period);
  gtk_widget_add_css_class (picker->typed, "cal-time-typed");
  gtk_widget_set_visible (picker->typed, FALSE);
  gtk_box_append (GTK_BOX (picker->box), picker->typed);

  picker->mode = neo_icon_button_new ("cal-keyboard-symbolic");
  gtk_widget_set_halign (picker->mode, GTK_ALIGN_START);
  gtk_widget_add_css_class (picker->mode, "cal-mode-button");
  g_signal_connect (picker->mode, "clicked", G_CALLBACK (on_mode), picker);
  gtk_box_append (GTK_BOX (picker->box), picker->mode);
  add_dial (picker, hour, minute);
  set_mode_button (picker);

  neo_dialog_set_flush (picker->dialog, TRUE);
  neo_dialog_set_content (picker->dialog, picker->box);
  neo_dialog_add_button (picker->dialog, _("Cancel"), NEO_RESPONSE_CANCEL);
  neo_dialog_add_button (picker->dialog, _("OK"), NEO_RESPONSE_OK);
  g_signal_connect_data (picker->dialog, "response", G_CALLBACK (on_response), picker, picker_free, 0);
  neo_dialog_present (picker->dialog, parent);
}
