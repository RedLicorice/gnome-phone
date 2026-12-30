/* The rows the calendar's pages share, over libneo's (neo-parts.h):
 *
 *   cal_dot_new        a calendar's or an event's own colour, where a row has its badge
 *   cal_pref_switch    a switch bound to a GSettings boolean
 *   CalPick            one of a few: the row's line is the one chosen, a tap asks for another in a dialog
 *   CalListPref        a CalPick over a GSettings key */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* the colour @rgb (0xRRGGBB) as a disc, or as a ring when @shown is off (a calendar whose events are hidden) */
GtkWidget *cal_dot_new     (guint32 rgb, gboolean shown);
void       cal_dot_set     (GtkWidget *dot, guint32 rgb, gboolean shown);

/* a page (cal-page.h) titled @title: its cards go into *@list */
GtkWidget *cal_pref_page   (GtkWidget *window, const char *title, GtkWidget **list);

/* a switch bound to @key; returns the row */
GtkWidget *cal_pref_switch (GtkWidget *group, GSettings *settings, const char *key, const char *title, const char *sub);

typedef struct _CalPick CalPick;
typedef void (*CalPickChanged) (CalPick *pick, gpointer data);

/* the row owns it; @icon and @tint as neo_row_new's */
CalPick   *cal_pick_new          (GtkWidget *group, const char *icon, const char *tint, const char *title,
                                  const char *const *labels, int n_labels, int selected);
GtkWidget *cal_pick_get_row      (CalPick *pick);
int        cal_pick_get_selected (CalPick *pick);
/* after the user chose another */
void       cal_pick_set_changed  (CalPick *pick, CalPickChanged changed, gpointer data);

typedef struct _CalListPref CalListPref;

/* over a string key (@is_string) or an integer one (the values as decimal strings) */
CalListPref *cal_list_pref_new    (GSettings *settings, const char *key, const char *title, gboolean is_string);
/* takes @label and @value */
void         cal_list_pref_add    (CalListPref *list, char *label, char *value);
/* the row; it owns @list */
GtkWidget   *cal_list_pref_widget (CalListPref *list, GtkWidget *group);

/* "10 minutes"; "None" below 0 */
char      *cal_pref_minutes_label (int minutes);
/* a CalListPref of minutes (cal_pref_minutes_label) */
GtkWidget *cal_pref_minutes       (GtkWidget *group, GSettings *settings, const char *key, const char *title,
                                   const int *values, int n_values);

G_END_DECLS
