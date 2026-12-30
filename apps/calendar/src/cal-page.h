/* CalPage: a screen pushed over the views (event info, the editor, settings): a vertical box on the window's ground.
 *
 * Back on a page: its back handler first (the editor's "discard changes?"), else the page goes (cal_window_pop).
 * The shell's back gesture finds the bar's "Back" button by its name and presses it, which does the same. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define CAL_TYPE_PAGE (cal_page_get_type ())
G_DECLARE_FINAL_TYPE (CalPage, cal_page, CAL, PAGE, GtkBox)

/* TRUE when the handler dealt with Back itself */
typedef gboolean (*CalPageBack) (CalPage *page, gpointer data);

GtkWidget *cal_page_new              (GtkWidget *window);
void       cal_page_set_back_handler (CalPage *self, CalPageBack back, gpointer data);
/* Back, as the window's Escape and the bar's arrow do: the handler, else pop */
void       cal_page_back             (CalPage *self);

/* the page's bar with Back, appended to it: for a page that lays its content out itself */
GtkWidget *cal_page_header           (CalPage *self, const char *title);
/* the page's bar and its column of cards under a big title (neo_page_new), appended to it: returns the column, and the
 * page of cards in *@cards when it is asked for */
GtkWidget *cal_page_column           (CalPage *self, const char *title, GtkWidget **cards);
/* a button for a bar, with its name for assistive technology */
GtkWidget *cal_page_action           (const char *icon_name, const char *name);

G_END_DECLS
