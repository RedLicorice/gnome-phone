/* ClockTab: what a tab of the Clock's window puts over the foot of its page.
 *
 * The buttons belong to the window and are in the same place on every tab: the main button at the bottom end corner and
 * up to two more, in words, at the start of its row. Each tab says what they are and is told when one is pressed. When
 * that changes, the tab asks the window to show it: at once, or with the main button shrinking to nothing and growing
 * back with its new icon. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

typedef enum {
  CLOCK_FAB,
  CLOCK_LEFT,
  CLOCK_RIGHT,
  CLOCK_N_BUTTONS,
} ClockButtonPosition;

/* one button: what it does (a side button's words, and what a screen reader says), and the main button's icon; a NULL
 * description hides it */
typedef struct {
  const char *icon;
  const char *description;
} ClockButton;

/* how they change: the main button at once or shrinking and growing back, the side ones at once, or all of them going
 * (a change of view starts) and coming back (it ended) */
typedef enum {
  CLOCK_FAB_IMMEDIATE = 1 << 0,
  CLOCK_FAB_SHRINK_AND_EXPAND = 1 << 1,
  CLOCK_BUTTONS_IMMEDIATE = 1 << 2,
  CLOCK_ALL_SHRINK = 1 << 3,
  CLOCK_ALL_EXPAND = 1 << 4,
} ClockUpdate;

#define CLOCK_ALL_IMMEDIATE (CLOCK_FAB_IMMEDIATE | CLOCK_BUTTONS_IMMEDIATE)

#define CLOCK_TYPE_TAB (clock_tab_get_type ())
G_DECLARE_INTERFACE (ClockTab, clock_tab, CLOCK, TAB, GtkWidget)

struct _ClockTabInterface
{
  GTypeInterface parent;

  /* the buttons as the tab wants them now: buttons[CLOCK_FAB], [CLOCK_LEFT], [CLOCK_RIGHT] (all hidden unless set) */
  void (*get_buttons) (ClockTab *self, ClockButton *buttons);
  void (*clicked)     (ClockTab *self, ClockButtonPosition button);
  /* whether the tab counts as having a FAB when the tabs change (getFabTargetVisibility); without this, whether
   * get_buttons gives it one */
  gboolean (*has_fab) (ClockTab *self);
  /* a key the window got, offered to the tab on screen first (onKeyDown); TRUE when the tab used it */
  gboolean (*key_pressed) (ClockTab *self, guint keyval);
};

void     clock_tab_get_buttons (ClockTab *self, ClockButton *buttons);
void     clock_tab_clicked (ClockTab *self, ClockButtonPosition button);
gboolean clock_tab_has_fab (ClockTab *self);
gboolean clock_tab_key_pressed (ClockTab *self, guint keyval);

/* the tab's buttons changed: emits "update-buttons" (a ClockUpdate) for the window, which shows them if the tab is
 * the one on screen */
void clock_tab_update_buttons (ClockTab *self, ClockUpdate how);

G_END_DECLS
