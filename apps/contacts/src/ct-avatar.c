/* Contact pictures (ct-avatar.h). */
#include "ct-avatar.h"

#include "avatar.h"
#include <neo.h>

GdkTexture *
ct_avatar_photo (GtkWidget *widget, const char *uid, GBytes *bytes)
{
  return avatar_photo (widget, uid, bytes);
}

GdkTexture *
ct_avatar_photo_now (GBytes *bytes)
{
  return avatar_texture_from_bytes (bytes);
}

void
ct_avatar_snapshot (GtkSnapshot *snapshot, GtkWidget *widget, double cx, double cy, double diameter,
                    const char *uid, const char *display_name, GdkTexture *photo)
{
  neo_avatar_append (snapshot, widget, cx, cy, diameter, uid, display_name, "ct-person-symbolic", photo);
}

/* centerCrop: the picture scaled to cover @bounds, centred, cut to it */
void
ct_avatar_banner_snapshot (GtkSnapshot *snapshot, const graphene_rect_t *bounds, GdkTexture *texture)
{
  double w = gdk_texture_get_width (texture), h = gdk_texture_get_height (texture);
  double scale = MAX (bounds->size.width / w, bounds->size.height / h);
  double dw = w * scale, dh = h * scale;

  gtk_snapshot_push_clip (snapshot, bounds);
  gtk_snapshot_append_texture (snapshot, texture,
                               &GRAPHENE_RECT_INIT ((float) (bounds->origin.x + (bounds->size.width - dw) / 2),
                                                    (float) (bounds->origin.y + (bounds->size.height - dh) / 2),
                                                    (float) dw, (float) dh));
  gtk_snapshot_pop (snapshot);
}
