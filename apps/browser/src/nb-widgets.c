/* nb-widgets: see nb-widgets.h. */
#include "nb-widgets.h"
#include "store.h"

#include <neo.h>

#define FACE 40     /* a row's badge */

GtkWidget *
nb_icon (const char *icon_name, int size)
{
  GtkWidget *image = gtk_image_new_from_icon_name (icon_name);

  gtk_image_set_pixel_size (GTK_IMAGE (image), size);
  return image;
}

GtkWidget *
nb_label (const char *text, const char *css)
{
  GtkWidget *label = gtk_label_new (text);

  gtk_label_set_xalign (GTK_LABEL (label), 0);
  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
  gtk_label_set_single_line_mode (GTK_LABEL (label), TRUE);
  gtk_widget_add_css_class (label, css);
  return label;
}

/* ==== a site's face ==== */

#define NB_TYPE_FACE (nb_face_get_type ())
G_DECLARE_FINAL_TYPE (NbFace, nb_face, NB, FACE, GtkWidget)

struct _NbFace {
  GtkWidget parent;
  char     *host;
};

G_DEFINE_FINAL_TYPE (NbFace, nb_face, GTK_TYPE_WIDGET)

static void
nb_face_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                 int *minimum_baseline, int *natural_baseline)
{
  *minimum = *natural = FACE;
}

static void
nb_face_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  neo_avatar_append (snapshot, widget, gtk_widget_get_width (widget) / 2.0, gtk_widget_get_height (widget) / 2.0, FACE,
                     NULL, NB_FACE (widget)->host, "jelly-public-symbolic", NULL);
}

static void
nb_face_finalize (GObject *object)
{
  g_free (NB_FACE (object)->host);
  G_OBJECT_CLASS (nb_face_parent_class)->finalize (object);
}

static void
nb_face_class_init (NbFaceClass *klass)
{
  G_OBJECT_CLASS (klass)->finalize = nb_face_finalize;
  GTK_WIDGET_CLASS (klass)->measure = nb_face_measure;
  GTK_WIDGET_CLASS (klass)->snapshot = nb_face_snapshot;
}

static void
nb_face_init (NbFace *self)
{
  gtk_widget_set_valign (GTK_WIDGET (self), GTK_ALIGN_CENTER);
}

GtkWidget *
nb_face_new (const char *url)
{
  NbFace *self = g_object_new (NB_TYPE_FACE, "accessible-role", GTK_ACCESSIBLE_ROLE_PRESENTATION, NULL);

  self->host = nb_host (url);
  return GTK_WIDGET (self);
}

/* ==== a field ==== */

GtkWidget *
nb_field_new (const char *label, const char *text, gboolean password, GtkWidget **entry)
{
  GtkWidget *field = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);

  *entry = gtk_text_new ();
  gtk_widget_add_css_class (*entry, "neo-field");
  gtk_editable_set_text (GTK_EDITABLE (*entry), text ? text : "");
  if (password) {
    gtk_text_set_visibility (GTK_TEXT (*entry), FALSE);
    gtk_text_set_input_purpose (GTK_TEXT (*entry), GTK_INPUT_PURPOSE_PASSWORD);
  }
  gtk_accessible_update_property (GTK_ACCESSIBLE (*entry), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
  gtk_box_append (GTK_BOX (field), nb_label (label, "neo-row-sub"));
  gtk_box_append (GTK_BOX (field), *entry);
  return field;
}
