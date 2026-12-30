/* What Messaging's pages add to libneo's pieces (neo-parts.h): the buttons of its bars, the X of select mode, a chip that
 * is one of a choice. */
#pragma once

#include <neo.h>

G_BEGIN_DECLS

/* an icon button at the bar's end; @name is its accessible name. "clicked" gives (button, data) */
GtkWidget *msg_header_add_button (GtkWidget *header, const char *icon, const char *name);
/* select mode's X at the bar's start: "Back" to the shell, whose back gesture presses it; @description says what it does */
GtkWidget *msg_header_add_close  (GtkWidget *header, const char *description);
/* a chip of a row of them, one of which is on: a GtkToggleButton in the group of the chip before it in @row, if any */
GtkWidget *msg_chip_new          (GtkWidget *row, const char *label);

G_END_DECLS
