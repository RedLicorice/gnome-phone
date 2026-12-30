/* CtPage: one of the Contacts screens, an activity of Android's (the list, QuickContact, the editor, Settings…),
 * pushed onto the window's pages (ct-window.h).
 *
 * Back on a page asks its back handler first (the editor's "Discard changes?", the list leaving search), and the
 * page goes if the handler did not deal with it. The shell's back gesture finds a toolbar button named "Back" and
 * presses it, which does the same; a page without one (QuickContact) has the dialog role, and the gesture sends
 * Escape to it, which comes here too.
 *
 * Signals: "resized" (int width, int height), when the page gets a new size, before its children are placed. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define CT_TYPE_PAGE (ct_page_get_type ())
G_DECLARE_FINAL_TYPE (CtPage, ct_page, CT, PAGE, GtkBox)

/* TRUE when the handler dealt with Back itself */
typedef gboolean (*CtPageBack) (CtPage *page, gpointer data);

GtkWidget *ct_page_new               (GtkWidget *window);
GtkWidget *ct_page_get_window        (CtPage *self);
void       ct_page_set_back_handler  (CtPage *self, CtPageBack back, gpointer data);
/* Back, as Escape and the toolbar's arrow do: the handler, else the page goes */
void       ct_page_back              (CtPage *self);

/* A page drawn over the one under it instead of in its place (QuickContact, Theme.QuickContact's translucent
 * window with windowAnimationStyle @null): no slide when it comes or goes; it animates itself */
void       ct_page_set_translucent   (CtPage *self, gboolean translucent);
gboolean   ct_page_get_translucent   (CtPage *self);

/* Fills @self with a page of cards (neo_page_new): Back, the title big over the first card. Returns the column for the
 * groups; @header gets its bar, for more buttons (or NULL) */
GtkWidget *ct_page_column            (CtPage *self, const char *title, GtkWidget **header);
/* The bar of a page (neo_header_new) with Back, or ✕ (@close) for one that is saved or given up; buttons are appended to
 * it, its title is neo_header_get_title's */
GtkWidget *ct_page_toolbar           (CtPage *self, const char *title, gboolean close);

G_END_DECLS
