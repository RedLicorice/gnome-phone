/* MsgAvatar: Messaging's avatar, a circle as every Neo app draws it (libneo's neo_avatar_append): the contact's photo, else
 * a badge in the tint of the name with its first letter, else the person glyph; a group's is up to four of them in one box.
 * Checked, it is a disc that is on, with a check: a selected conversation. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define MSG_TYPE_AVATAR (msg_avatar_get_type ())
G_DECLARE_FINAL_TYPE (MsgAvatar, msg_avatar, MSG, AVATAR, GtkWidget)

#define MSG_AVATAR_ROW 40       /* in a row, as a badge (neo-look.css), and beside a message */

GtkWidget *msg_avatar_new (int size);

/* one person: @name for the letter and the tint (NULL or not a letter: the glyph), @identifier for the tint without a name,
 * @photo or NULL */
void msg_avatar_set_person (MsgAvatar *self, const char *name, const char *identifier, GBytes *photo);
/* who a conversation is with (MsgPerson): the one person, or the first four of a group */
void msg_avatar_set_people (MsgAvatar *self, const GPtrArray *people);
void msg_avatar_set_checked (MsgAvatar *self, gboolean checked);

G_END_DECLS
