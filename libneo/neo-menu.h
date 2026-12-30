/* NeoMenu: a menu over the window, the one every Neo app opens: a page's ⋮, a drop-down under a field, a long press's.
 *
 * A card (.neo-menu) of 48 px text rows (.neo-menu-item), at least 196 px wide and never wider or taller than the window,
 * where it scrolls. It overlaps its anchor (its top on the anchor's top, its end on the anchor's end or its start on the
 * anchor's start), or drops below it. A tap on a row closes the menu and runs the row's action; a tap outside, Back or
 * Escape just closes it. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define NEO_TYPE_MENU (neo_menu_get_type ())
G_DECLARE_FINAL_TYPE (NeoMenu, neo_menu, NEO, MENU, GtkWidget)

typedef void (*NeoMenuAction) (gpointer data);
typedef void (*NeoMenuToggled) (gboolean checked, gpointer data);

typedef enum {
  NEO_MENU_START,              /* over the anchor, its start on the anchor's */
  NEO_MENU_END,                /* over the anchor, its end on the anchor's (a ⋮ button) */
  NEO_MENU_BELOW,              /* a drop-down: under the anchor, its start on the anchor's; above it without room */
} NeoMenuPlace;

NeoMenu   *neo_menu_new          (void);
/* a line over the rows: what the menu is about (a number) */
void       neo_menu_set_header   (NeoMenu *self, const char *header);
/* `action` NULL: a disabled row, greyed */
GtkWidget *neo_menu_append       (NeoMenu *self, const char *label, NeoMenuAction action, gpointer data);
/* an icon button in the line of them over the rows (a page's Back, Reload, Share), in the order they are added; `name` is
 * what it does, for assistive technology; `action` NULL: greyed */
GtkWidget *neo_menu_append_icon  (NeoMenu *self, const char *icon, const char *name, NeoMenuAction action, gpointer data);
/* a row with a check at its end, which a tap turns while the menu stays open */
void       neo_menu_append_check (NeoMenu *self, const char *label, gboolean checked, NeoMenuToggled toggled, gpointer data);
/* a drop-down is at least as wide as its field: the anchor's width as the least one */
void       neo_menu_set_match_anchor (NeoMenu *self, gboolean match);
/* shows it over `anchor`'s window (one with neo_overlay_new's overlay); it destroys itself once closed. One menu at a
 * time: a window's open menu closes */
void       neo_menu_present      (NeoMenu *self, GtkWidget *anchor, NeoMenuPlace place);
/* shows it at (x, y) in `widget`, kept inside the window: a long press's */
void       neo_menu_present_at   (NeoMenu *self, GtkWidget *widget, double x, double y);
/* closes the menu of `widget`'s window if one is open; TRUE when it did (a window's own Back does this first) */
gboolean   neo_menu_dismiss      (GtkWidget *widget);

G_END_DECLS
