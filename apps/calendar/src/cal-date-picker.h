/* The date dialog, for "Go to…", the editor's dates and the end of a repeating event. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

typedef void (*CalDateChosen) (int day, gpointer data);

/* @day and the result are day numbers (cal_day_number); @week_start 0 Sunday … 6 Saturday; @chosen runs on OK */
void cal_date_picker_show (GtkWidget *parent, const char *title, int day, int week_start, CalDateChosen chosen,
                           gpointer data);

G_END_DECLS
