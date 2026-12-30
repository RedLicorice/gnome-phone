/* MsgBubble: a message's bubble (spec §2.3, MessageBubbleBackground): its child in a box as wide as the text needs, rounded
 * up to a multiple of 20 dp, and at least 48 dp tall. It is a card of the shared look language (.neo-card). */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define MSG_TYPE_BUBBLE (msg_bubble_get_type ())
G_DECLARE_FINAL_TYPE (MsgBubble, msg_bubble, MSG, BUBBLE, GtkWidget)

GtkWidget *msg_bubble_new (GtkWidget *child);

G_END_DECLS
