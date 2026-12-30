/* The reminder rows (cal-reminders.h). */
#include "cal-reminders.h"
#include "cal-format.h"
#include "cal-prefs.h"

#include <glib/gi18n.h>
#include <neo.h>

/* V/arrays.xml reminder_minutes_values */
static const int minute_values[] = { 0, 1, 5, 10, 15, 20, 25, 30, 45, 60, 120, 180, 360, 540, 720, 1440, 2880, 10080,
                                     20160, 40320 };

struct _CalReminders {
  GtkWidget parent;
  GSettings *settings;
  GtkWidget *box, *group;
  GtkWidget *add;               /* the "Add reminder" row, always the last */
};

G_DEFINE_FINAL_TYPE (CalReminders, cal_reminders, GTK_TYPE_WIDGET)

/* the values a row offers: the standard ones, and its own if it is not one of them (addMinutesToList) */
static GArray *
values_for (int minutes)
{
  GArray *values = g_array_new (FALSE, FALSE, sizeof (int));
  gboolean added = FALSE;

  for (guint i = 0; i < G_N_ELEMENTS (minute_values); i++)
    {
      if (!added && minutes < minute_values[i])
        {
          g_array_append_val (values, minutes);
          added = TRUE;
        }
      if (minutes == minute_values[i])
        added = TRUE;
      g_array_append_val (values, minute_values[i]);
    }
  if (!added)
    g_array_append_val (values, minutes);
  return values;
}

/* the reminders' rows, before the "Add reminder" one */
static guint
count (CalReminders *self)
{
  return (guint) gtk_list_box_row_get_index (GTK_LIST_BOX_ROW (self->add));
}

static void
on_remove (NeoPressable *button, CalReminders *self)
{
  gtk_list_box_remove (GTK_LIST_BOX (self->group), g_object_get_data (G_OBJECT (button), "cal-row"));
  gtk_widget_set_visible (self->add, TRUE);
}

static void
add_row (CalReminders *self, int minutes, CalMethod method)
{
  GtkWidget *remove = neo_icon_button_new ("window-close-symbolic"), *row;
  g_autoptr(GArray) values = values_for (minutes);
  g_autoptr(GPtrArray) labels = g_ptr_array_new_with_free_func (g_free);
  int selected = 0;
  CalPick *pick;

  for (guint i = 0; i < values->len; i++)
    {
      g_ptr_array_add (labels, cal_format_reminder_minutes (g_array_index (values, int, i)));
      if (g_array_index (values, int, i) == minutes)
        selected = (int) i;
    }
  pick = cal_pick_new (self->group, "cal-notifications-symbolic", "orange", _("Reminder time"),
                       (const char *const *) labels->pdata, (int) labels->len, selected);
  row = cal_pick_get_row (pick);
  /* above "Add reminder" */
  g_object_ref (row);
  gtk_list_box_remove (GTK_LIST_BOX (self->group), row);
  gtk_list_box_insert (GTK_LIST_BOX (self->group), row, (int) count (self));
  g_object_unref (row);
  g_object_set_data_full (G_OBJECT (row), "cal-values", g_array_ref (values), (GDestroyNotify) g_array_unref);
  g_object_set_data (G_OBJECT (row), "cal-pick-of", pick);
  g_object_set_data (G_OBJECT (row), "cal-method", GINT_TO_POINTER (method));
  gtk_accessible_update_property (GTK_ACCESSIBLE (remove), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Remove reminder"), -1);
  g_object_set_data (G_OBJECT (remove), "cal-row", row);
  g_signal_connect (remove, "clicked", G_CALLBACK (on_remove), self);
  neo_row_add_suffix (row, remove);
  gtk_widget_set_visible (self->add, count (self) < CAL_MAX_REMINDERS);
}

static void
on_add (GtkWidget *row, gpointer data)
{
  CalReminders *self = data;
  int minutes = g_settings_get_int (self->settings, "default-reminder");

  add_row (self, minutes >= 0 ? minutes : 10, CAL_METHOD_NOTIFICATION);
}

static void
cal_reminders_dispose (GObject *object)
{
  CalReminders *self = CAL_REMINDERS (object);

  g_clear_pointer (&self->box, gtk_widget_unparent);
  g_clear_object (&self->settings);
  G_OBJECT_CLASS (cal_reminders_parent_class)->dispose (object);
}

static void
cal_reminders_class_init (CalRemindersClass *klass)
{
  G_OBJECT_CLASS (klass)->dispose = cal_reminders_dispose;
  gtk_widget_class_set_layout_manager_type (GTK_WIDGET_CLASS (klass), GTK_TYPE_BIN_LAYOUT);
}

static void
cal_reminders_init (CalReminders *self)
{
  self->box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  self->group = neo_group_new (self->box, _("Reminders"));
  self->add = neo_row_new (self->group, "cal-add-symbolic", "green", _("Add reminder"), NULL);
  neo_row_on_activate (self->add, on_add, self);
  gtk_widget_set_parent (self->box, GTK_WIDGET (self));
}

GtkWidget *
cal_reminders_new (GSettings *settings)
{
  CalReminders *self = g_object_new (CAL_TYPE_REMINDERS, NULL);

  self->settings = g_object_ref (settings);
  return GTK_WIDGET (self);
}

void
cal_reminders_set (CalReminders *self, GArray *reminders)
{
  while (count (self))
    gtk_list_box_remove (GTK_LIST_BOX (self->group), gtk_widget_get_first_child (self->group));
  gtk_widget_set_visible (self->add, TRUE);
  for (guint i = 0; reminders && i < reminders->len && i < CAL_MAX_REMINDERS; i++)
    {
      CalReminder *reminder = &g_array_index (reminders, CalReminder, i);

      add_row (self, reminder->minutes, reminder->method);
    }
}

GArray *
cal_reminders_get (CalReminders *self)
{
  GArray *reminders = g_array_new (FALSE, FALSE, sizeof (CalReminder));

  for (int i = 0; i < (int) count (self); i++)
    {
      GObject *row = G_OBJECT (gtk_list_box_get_row_at_index (GTK_LIST_BOX (self->group), i));
      GArray *values = g_object_get_data (row, "cal-values");
      CalReminder reminder = { g_array_index (values, int, cal_pick_get_selected (g_object_get_data (row, "cal-pick-of"))),
                               GPOINTER_TO_INT (g_object_get_data (row, "cal-method")) };

      g_array_append_val (reminders, reminder);
    }
  return reminders;
}
