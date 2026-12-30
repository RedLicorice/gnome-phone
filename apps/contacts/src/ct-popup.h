/* A menu whose rows answer with their index, on libneo's one menu (neo-menu.h). */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

typedef void (*CtPopupChosen) (int index, gpointer data);

typedef enum {
  CT_POPUP_OVER_END,            /* a ⋮'s menu: over it, their ends together */
  CT_POPUP_BELOW,               /* a field's drop-down: under it and as wide */
} CtPopupPlace;

void ct_popup_show    (GtkWidget *anchor, const char *const *labels, int n_labels, CtPopupPlace place, CtPopupChosen chosen,
                       gpointer data);
/* a long press's: at (x, y) in @widget */
void ct_popup_show_at (GtkWidget *widget, double x, double y, const char *const *labels, int n_labels, CtPopupChosen chosen,
                       gpointer data);
/* a drop-down whose first @n_checks rows have a check that a tap turns, the menu staying open (@toggled gets the row and
 * its new state); a tap on a row after them closes it and chooses that row */
typedef void (*CtPopupToggled) (int index, gboolean checked, gpointer data);
void ct_popup_show_checks (GtkWidget *anchor, const char *const *labels, int n_labels, const gboolean *checked,
                           int n_checks, CtPopupToggled toggled, CtPopupChosen chosen, gpointer data);

G_END_DECLS
