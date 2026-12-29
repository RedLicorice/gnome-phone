/* The avatar: see avatar.h. */
#include "avatar.h"

#include <neo.h>

void
avatar_snapshot (GtkSnapshot *snapshot, GtkWidget *widget, double cx, double cy, double diameter,
                 const char *identifier, const char *letter_from, GdkTexture *photo)
{
  neo_avatar_append (snapshot, widget, cx, cy, diameter, identifier, letter_from, "dialer-person-symbolic", photo);
}

GdkTexture *
avatar_texture_from_bytes (GBytes *bytes)
{
  if (!bytes)
    return NULL;
  return gdk_texture_new_from_bytes (bytes, NULL);
}

/* --- photos for lists, decoded off the UI thread */

typedef struct
{
  GBytes *bytes;                /* what the texture was made from */
  GdkTexture *texture;          /* NULL while it decodes, or if it is not an image */
  gboolean pending;
  GPtrArray *waiting;           /* GWeakRef: the widgets to redraw once it is ready */
} Photo;

static GHashTable *photos;      /* key -> Photo */

static void
photo_free (Photo *photo)
{
  g_bytes_unref (photo->bytes);
  g_clear_object (&photo->texture);
  g_ptr_array_unref (photo->waiting);
  g_free (photo);
}

static void
weak_ref_free (gpointer data)
{
  g_weak_ref_clear (data);
  g_free (data);
}

/* gdk_texture_new_from_bytes is thread-safe for this very use */
static void
decode (GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
  GdkTexture *texture = gdk_texture_new_from_bytes (data, NULL);

  g_task_return_pointer (task, texture, texture ? g_object_unref : NULL);
}

static void
on_decoded (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autofree char *key = data;
  Photo *photo = g_hash_table_lookup (photos, key);
  GBytes *bytes = g_task_get_task_data (G_TASK (result));
  GdkTexture *texture = g_task_propagate_pointer (G_TASK (result), NULL);

  /* the contact's picture changed meanwhile: this one is stale, the newer decode will come */
  if (!photo || photo->bytes != bytes)
    {
      g_clear_object (&texture);
      return;
    }
  photo->texture = texture;
  photo->pending = FALSE;
  for (guint i = 0; i < photo->waiting->len; i++)
    {
      g_autoptr(GtkWidget) widget = g_weak_ref_get (photo->waiting->pdata[i]);

      if (widget)
        gtk_widget_queue_draw (widget);
    }
  g_ptr_array_set_size (photo->waiting, 0);
}

GdkTexture *
avatar_photo (GtkWidget *widget, const char *key, GBytes *bytes)
{
  Photo *photo;
  GWeakRef *ref;

  if (!bytes || !key)
    return NULL;
  if (!photos)
    photos = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, (GDestroyNotify) photo_free);
  photo = g_hash_table_lookup (photos, key);
  if (photo && photo->bytes != bytes && !g_bytes_equal (photo->bytes, bytes))
    {
      g_hash_table_remove (photos, key);
      photo = NULL;
    }
  if (!photo)
    {
      GTask *task = g_task_new (NULL, NULL, on_decoded, g_strdup (key));

      photo = g_new0 (Photo, 1);
      photo->bytes = g_bytes_ref (bytes);
      photo->pending = TRUE;
      photo->waiting = g_ptr_array_new_with_free_func (weak_ref_free);
      g_hash_table_insert (photos, g_strdup (key), photo);
      g_task_set_task_data (task, g_bytes_ref (bytes), (GDestroyNotify) g_bytes_unref);
      g_task_run_in_thread (task, decode);
      g_object_unref (task);
    }
  if (photo->pending)
    {
      /* a row drawn twice before the photo is ready waits once */
      for (guint i = 0; i < photo->waiting->len; i++)
        {
          g_autoptr(GtkWidget) waiting = g_weak_ref_get (photo->waiting->pdata[i]);

          if (waiting == widget)
            return NULL;
        }
      ref = g_new0 (GWeakRef, 1);
      g_weak_ref_init (ref, widget);
      g_ptr_array_add (photo->waiting, ref);
    }
  return photo->texture;
}

/* --- the widget */

struct _DialerAvatar
{
  GtkWidget parent;
  double diameter;
  char *identifier, *letter_from;
  GdkTexture *photo;
};

G_DEFINE_FINAL_TYPE (DialerAvatar, dialer_avatar, GTK_TYPE_WIDGET)

static void
dialer_avatar_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                       int *minimum_baseline, int *natural_baseline)
{
  *minimum = *natural = (int) DIALER_AVATAR (widget)->diameter;
}

static void
dialer_avatar_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  DialerAvatar *self = DIALER_AVATAR (widget);

  avatar_snapshot (snapshot, widget, gtk_widget_get_width (widget) / 2.0, gtk_widget_get_height (widget) / 2.0,
                   self->diameter, self->identifier, self->letter_from, self->photo);
}

static void
dialer_avatar_finalize (GObject *object)
{
  DialerAvatar *self = DIALER_AVATAR (object);

  g_free (self->identifier);
  g_free (self->letter_from);
  g_clear_object (&self->photo);
  G_OBJECT_CLASS (dialer_avatar_parent_class)->finalize (object);
}

static void
dialer_avatar_class_init (DialerAvatarClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->finalize = dialer_avatar_finalize;
  widget_class->measure = dialer_avatar_measure;
  widget_class->snapshot = dialer_avatar_snapshot;
  gtk_widget_class_set_css_name (widget_class, "avatar");
}

static void
dialer_avatar_init (DialerAvatar *self)
{
}

GtkWidget *
dialer_avatar_new (double diameter)
{
  DialerAvatar *self = g_object_new (DIALER_TYPE_AVATAR, NULL);

  self->diameter = diameter;
  return GTK_WIDGET (self);
}

void
dialer_avatar_set (DialerAvatar *self, const char *identifier, const char *letter_from, GBytes *photo)
{
  g_free (self->identifier);
  self->identifier = g_strdup (identifier);
  g_free (self->letter_from);
  self->letter_from = g_strdup (letter_from);
  g_clear_object (&self->photo);
  self->photo = avatar_texture_from_bytes (photo);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}
