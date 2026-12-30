/* A contact's round picture, as every Neo app draws it (libneo's neo_avatar_append): the photo cut to a circle, or a badge
 * in the tint of the contact's name with its first letter. Someone who is no contact gets the person glyph, in a tint chosen
 * from the number. Here also: the photos, decoded off the UI thread for the lists. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* Draws the avatar centred at (cx, cy). @letter_from: the contact's name, whose first letter shows and which picks the
 * tint; NULL for the person glyph, the tint then from @identifier (the number shown; "" or NULL is grey). @photo, if not
 * NULL, is drawn instead. */
void avatar_snapshot (GtkSnapshot *snapshot, GtkWidget *widget, double cx, double cy, double diameter,
                      const char *identifier, const char *letter_from, GdkTexture *photo);

/* the photo bytes of a contact (contacts.h) as a texture, or NULL when they are not an image */
GdkTexture *avatar_texture_from_bytes (GBytes *bytes);

/* The same for a list: the texture if it has been decoded, else NULL while a worker thread decodes it; @widget is
 * redrawn when it is ready. A long list of contacts must not decode its photos on the UI thread as it scrolls.
 * @key is the contact's uid: a new picture for it (other bytes) is decoded again. */
GdkTexture *avatar_photo (GtkWidget *widget, const char *key, GBytes *bytes);

/* the same as a widget of its own, for lists */
#define DIALER_TYPE_AVATAR (dialer_avatar_get_type ())
G_DECLARE_FINAL_TYPE (DialerAvatar, dialer_avatar, DIALER, AVATAR, GtkWidget)

GtkWidget *dialer_avatar_new (double diameter);
void       dialer_avatar_set (DialerAvatar *self, const char *identifier, const char *letter_from, GBytes *photo);

G_END_DECLS
