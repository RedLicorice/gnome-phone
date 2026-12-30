/* The time of an event: libneo's NeoTimePicker in a dialog, as every app asks for a time, with a button that swaps the
 * dial for two fields to type the hour and the minute in. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

typedef void (*CalTimeChosen) (int hour, int minute, gpointer data);

void cal_time_picker_show (GtkWidget *parent, int hour, int minute, CalTimeChosen chosen, gpointer data);

G_END_DECLS
