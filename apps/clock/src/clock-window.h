/* The Clock's window (DeskClock's DeskClock activity, L/desk_clock.xml; spec/clock.md §1).
 *
 * Top to bottom: the bar with the tab's name and Settings; the tab's page, with its buttons over the foot of it (the
 * main button and up to two in words, each tab's own: clock-tab.h) and the messages under them; the bottom bar with the
 * four tabs. Tabs change at once, with no animation. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

GtkWidget *clock_window_new        (GtkApplication *app, GSettings *settings);
/* the Alarm tab, at that alarm (the alarm service's "show-alarm") */
void       clock_window_show_alarm (GtkWidget *window, guint alarm_id);
/* the Timer tab, at that timer, and the Stopwatch tab (a tap on their notifications: "show-timer",
 * "show-stopwatch") */
void       clock_window_show_timer (GtkWidget *window, guint timer_id);
void       clock_window_show_stopwatch (GtkWidget *window);

G_END_DECLS
