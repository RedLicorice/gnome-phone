/* CalReminders: an event's reminders as a card of rows to change, the editor's and the event info's: per reminder how
 * long before it is ("10 minutes" … "4 weeks", a tap picks another) and a button that removes it; "Add reminder" at the
 * end adds one, until there are as many as the calendar takes.
 *
 * A reminder's method (Notification, Email, SMS, Alarm) is not shown: the phone's reminder service
 * (neo-calendar-reminders) notifies for every reminder and sends no e-mail or SMS, so offering those would claim what
 * nothing does. A reminder read from the calendar keeps the method it has. */
#pragma once

#include "cal-model.h"

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define CAL_MAX_REMINDERS 5             /* Calendars.MAX_REMINDERS of a local account */

#define CAL_TYPE_REMINDERS (cal_reminders_get_type ())
G_DECLARE_FINAL_TYPE (CalReminders, cal_reminders, CAL, REMINDERS, GtkWidget)

/* @settings: its default-reminder is the time of an added one (10 minutes for "None") */
GtkWidget *cal_reminders_new   (GSettings *settings);
void       cal_reminders_set   (CalReminders *self, GArray *reminders);
/* a new GArray of CalReminder, in the rows' order */
GArray    *cal_reminders_get   (CalReminders *self);

G_END_DECLS
