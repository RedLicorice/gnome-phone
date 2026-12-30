/* FmIcon (fm-icon.h). */
#include "fm-icon.h"

#include <neo.h>

struct _FmIcon {
  GtkWidget parent;
  FmGlyph glyph;
  int size;
  GdkTexture *texture;
  gboolean dimmed;
};

G_DEFINE_FINAL_TYPE (FmIcon, fm_icon, GTK_TYPE_WIDGET)

static const struct {
  const char *icon, *tint;
} glyphs[FM_N_GLYPHS] = {
  [FM_GLYPH_FOLDER] = { "fm-folder-fill-symbolic", "yellow" },
  [FM_GLYPH_HOME] = { "go-home-symbolic", "blue" },
  [FM_GLYPH_STORAGE] = { "fm-hard-drive-symbolic", "blue" },
  [FM_GLYPH_SD] = { "fm-sd-card-symbolic", "orange" },
  [FM_GLYPH_USB] = { "fm-usb-symbolic", "orange" },
  [FM_GLYPH_SYSTEM] = { "fm-settings-symbolic", "grey" },
  [FM_GLYPH_TRASH] = { "fm-delete-symbolic", "red" },
  [FM_GLYPH_RECENT] = { "fm-history-symbolic", "green" },
  [FM_GLYPH_NETWORK] = { "fm-lan-symbolic", "purple" },
  [FM_GLYPH_REMOTE] = { "fm-web-symbolic", "blue" },
  [FM_GLYPH_REMOTE_SMB] = { "fm-lan-symbolic", "purple" },
  [FM_GLYPH_REMOTE_FTP] = { "fm-lan-symbolic", "orange" },
  [FM_GLYPH_REMOTE_FTPS] = { "fm-lan-symbolic", "orange" },
  [FM_GLYPH_REMOTE_SFTP] = { "fm-lan-symbolic", "green" },
  [FM_GLYPH_REMOTE_DAV] = { "fm-web-symbolic", "blue" },
  [FM_GLYPH_SERVER] = { "fm-desktop-windows-symbolic", "purple" },
  [FM_GLYPH_DOWNLOADS] = { "fm-download-symbolic", "green" },
  [FM_GLYPH_PICTURES] = { "fm-image-symbolic", "pink" },
  [FM_GLYPH_MUSIC] = { "fm-music-note-symbolic", "purple" },
  [FM_GLYPH_VIDEOS] = { "fm-movie-symbolic", "red" },
  [FM_GLYPH_DOCUMENTS] = { "fm-description-symbolic", "blue" },
  [FM_GLYPH_FILE] = { "fm-draft-symbolic", "grey" },
  [FM_GLYPH_IMAGE] = { "fm-image-symbolic", "pink" },
  [FM_GLYPH_AUDIO] = { "fm-music-note-symbolic", "purple" },
  [FM_GLYPH_VIDEO] = { "fm-movie-symbolic", "red" },
  [FM_GLYPH_TEXT] = { "fm-article-symbolic", "blue" },
  [FM_GLYPH_PDF] = { "fm-picture-as-pdf-symbolic", "red" },
  [FM_GLYPH_ARCHIVE] = { "fm-folder-zip-symbolic", "orange" },
  [FM_GLYPH_CODE] = { "fm-code-symbolic", "green" },
  [FM_GLYPH_WEB] = { "fm-web-symbolic", "blue" },
  [FM_GLYPH_PACKAGE] = { "fm-folder-zip-symbolic", "lime" },
};

const char *
fm_glyph_icon (FmGlyph glyph)
{
  return glyphs[(guint) glyph < FM_N_GLYPHS ? glyph : FM_GLYPH_FOLDER].icon;
}

const char *
fm_glyph_tint (FmGlyph glyph)
{
  return glyphs[(guint) glyph < FM_N_GLYPHS ? glyph : FM_GLYPH_FOLDER].tint;
}

static void
fm_icon_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                 int *minimum_baseline, int *natural_baseline)
{
  *minimum = *natural = FM_ICON (widget)->size;
}

static void
fm_icon_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  FmIcon *self = FM_ICON (widget);
  float size = self->size;
  float x = (gtk_widget_get_width (widget) - size) / 2, y = (gtk_widget_get_height (widget) - size) / 2;
  graphene_rect_t box = GRAPHENE_RECT_INIT (x, y, size, size);
  GskRoundedRect shape;

  if (self->dimmed)
    gtk_snapshot_push_opacity (snapshot, 0.5);
  if (self->texture)
    {
      /* a thumbnail fills the square, cropped to it: a picture says more with its corners than as a disc */
      double tw = gdk_texture_get_width (self->texture), th = gdk_texture_get_height (self->texture);
      double scale = MAX (size / tw, size / th);

      gsk_rounded_rect_init_from_rect (&shape, &box, size / 4);
      gtk_snapshot_push_rounded_clip (snapshot, &shape);
      gtk_snapshot_append_scaled_texture (snapshot, self->texture, GSK_SCALING_FILTER_TRILINEAR,
                                          &GRAPHENE_RECT_INIT ((float) (x + (size - tw * scale) / 2),
                                                               (float) (y + (size - th * scale) / 2),
                                                               (float) (tw * scale), (float) (th * scale)));
      gtk_snapshot_pop (snapshot);
    }
  else
    {
      GdkRGBA color = neo_tint_color (fm_glyph_tint (self->glyph)), ink;

      gsk_rounded_rect_init_from_rect (&shape, &box, size / 2);
      ink = neo_badge_append (snapshot, &shape, &color);
      neo_snapshot_icon (snapshot, widget, fm_glyph_icon (self->glyph), x + size / 4, y + size / 4, size / 2, &ink);
    }
  if (self->dimmed)
    gtk_snapshot_pop (snapshot);
}

/* another look: the style of every widget changes with it */
static void
fm_icon_css_changed (GtkWidget *widget, GtkCssStyleChange *change)
{
  GTK_WIDGET_CLASS (fm_icon_parent_class)->css_changed (widget, change);
  gtk_widget_queue_draw (widget);
}

static void
fm_icon_dispose (GObject *object)
{
  g_clear_object (&FM_ICON (object)->texture);
  G_OBJECT_CLASS (fm_icon_parent_class)->dispose (object);
}

static void
fm_icon_class_init (FmIconClass *klass)
{
  G_OBJECT_CLASS (klass)->dispose = fm_icon_dispose;
  GTK_WIDGET_CLASS (klass)->measure = fm_icon_measure;
  GTK_WIDGET_CLASS (klass)->snapshot = fm_icon_snapshot;
  GTK_WIDGET_CLASS (klass)->css_changed = fm_icon_css_changed;
  gtk_widget_class_set_css_name (GTK_WIDGET_CLASS (klass), "fm-icon");
}

static void
fm_icon_init (FmIcon *self)
{
  gtk_widget_set_can_target (GTK_WIDGET (self), FALSE);
}

GtkWidget *
fm_icon_new (FmGlyph glyph, int size)
{
  FmIcon *self = g_object_new (FM_TYPE_ICON, NULL);

  self->glyph = glyph;
  self->size = size;
  return GTK_WIDGET (self);
}

void
fm_icon_set_glyph (FmIcon *self, FmGlyph glyph)
{
  if (self->glyph == glyph)
    return;
  self->glyph = glyph;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
fm_icon_set_texture (FmIcon *self, GdkTexture *texture)
{
  if (self->texture == texture)
    return;
  g_set_object (&self->texture, texture);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
fm_icon_set_dimmed (FmIcon *self, gboolean dimmed)
{
  if (self->dimmed == !!dimmed)
    return;
  self->dimmed = !!dimmed;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}
