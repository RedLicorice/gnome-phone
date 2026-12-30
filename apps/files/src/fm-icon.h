/* FmIcon: a place's or a file's round badge in a list that is drawn (the file list and grid): a glyph in its tint, as a
 * row's badge (neo_badge_new) has it, or an image's thumbnail in its place. */
#pragma once

#include <gtk/gtk.h>

#include "fm-places.h"

G_BEGIN_DECLS

#define FM_TYPE_ICON (fm_icon_get_type ())
G_DECLARE_FINAL_TYPE (FmIcon, fm_icon, FM, ICON, GtkWidget)

GtkWidget  *fm_icon_new         (FmGlyph glyph, int size);
void        fm_icon_set_glyph   (FmIcon *self, FmGlyph glyph);
void        fm_icon_set_texture (FmIcon *self, GdkTexture *texture);
/* a dimmed icon (a hidden file's) */
void        fm_icon_set_dimmed  (FmIcon *self, gboolean dimmed);

/* a glyph's icon and tint, for neo_row_new */
const char *fm_glyph_icon       (FmGlyph glyph);
const char *fm_glyph_tint       (FmGlyph glyph);

G_END_DECLS
