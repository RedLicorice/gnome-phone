/* MsgAvatar: Messaging's avatar, a circle as every Neo app draws it (libneo's neo_avatar_append): the contact's photo, else
 * a badge in the tint of the name with its first letter, else the person glyph; a group's is up to four of them in one box.
 * Checked, it is the main action's disc with a check: a selected conversation or picked contact. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define MSG_TYPE_AVATAR (msg_avatar_get_type ())
G_DECLARE_FINAL_TYPE (MsgAvatar, msg_avatar, MSG, AVATAR, GtkWidget)

GtkWidget *msg_avatar_new (int size);

/* one person: @name for the letter and the tint (NULL or not a letter: the glyph), @identifier for the tint without a name,
 * @photo or NULL */
void msg_avatar_set_person (MsgAvatar *self, const char *name, const char *identifier, GBytes *photo);
/* a group: the first four of @names, @identifiers, @photos (NULL-terminated, the same length; @photos may be NULL) */
void msg_avatar_set_group (MsgAvatar *self, const char * const *names, const char * const *identifiers,
                           GBytes * const *photos);
void msg_avatar_set_checked (MsgAvatar *self, gboolean checked);

/* the avatar's tint: a contact's incoming bubbles have it (msg-bubble.c maps it to the look) */
GdkRGBA msg_avatar_color (const char *name);

G_END_DECLS
