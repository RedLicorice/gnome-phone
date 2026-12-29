/* Contact pictures: the round avatar every Neo app draws (libneo's neo_avatar_append: the photo, else a badge in the tint
 * of the name with its first letter), and the wide photo of the contact card and the editor. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* the photo of @uid as a texture, decoded off the UI thread (the Dialer's avatar.c cache): NULL while it decodes,
 * and @widget is redrawn when it is ready */
GdkTexture *ct_avatar_photo (GtkWidget *widget, const char *uid, GBytes *bytes);
/* the same, decoded now (QuickContact's header, the editor's banner: one picture) */
GdkTexture *ct_avatar_photo_now (GBytes *bytes);

/* the round avatar of @diameter centred at (cx, cy): @photo, else the badge of @display_name (of @uid without a name) */
void        ct_avatar_snapshot (GtkSnapshot *snapshot, GtkWidget *widget, double cx, double cy, double diameter,
                                const char *uid, const char *display_name, GdkTexture *photo);

/* the contact card's and the editor's photo over @bounds, cropped to fill them */
void        ct_avatar_banner_snapshot (GtkSnapshot *snapshot, const graphene_rect_t *bounds, GdkTexture *photo);

G_END_DECLS
