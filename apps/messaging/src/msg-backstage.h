/* MsgBackstage: «Behind the scenes», the turns of her model that are not the owner's conversation (events, wake-ups,
 * PC agents, groups, her memory passes, reflections), live, from the chat bridge (org.minerva.Chat1 Backstage,
 * BackstageTurn and the Backstage signal; Minerva's messaging/internal/chatbridge/backstage.go). One page lists them,
 * newest first; a tap opens one turn whole: its request, answer, tools with their results, and model calls. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define MSG_TYPE_BACKSTAGE (msg_backstage_get_type ())
G_DECLARE_FINAL_TYPE (MsgBackstage, msg_backstage, MSG, BACKSTAGE, GtkWidget)

/* the list of @destination's assistant (agent:<name>) */
GtkWidget *msg_backstage_new (const char *destination);
/* one turn of it */
GtkWidget *msg_backstage_new_turn (const char *destination, const char *turn);

/* Signals: "closed" (), "open-turn" (const char *turn) */

G_END_DECLS
