/* Time zones: the page that picks one, and the names it shows, from ICU: for the editor and "Home time zone". */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* the zone chosen, an IANA id ("Europe/Berlin"); not called when the picker is dismissed */
typedef void (*CalTzChosen) (const char *tzid, gpointer data);

/* the text for @tzid at the time @at (Unix seconds; 0 now): the
 * zone's name, two spaces, its offset ("GMT+1", "GMT+5:30") and " ☀" for a zone with daylight saving time:
 * "Central European Standard Time  GMT+1 ☀". An id ICU does not know comes back as it is. */
char *cal_tz_label       (const char *tzid, gint64 at);
/* the page over @parent's: a search field and the zones; @current first in the list, then the zones chosen
 * last. @at is the time the names are for (the event's start; 0 now). */
void  cal_tz_picker_show  (GtkWidget *parent, const char *current, gint64 at, CalTzChosen chosen, gpointer data);

G_END_DECLS
