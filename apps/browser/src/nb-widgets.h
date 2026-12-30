/* nb-widgets: the few parts of the Browser's screens that are not libneo's. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* the responses beside NeoDialog's Cancel and OK: Reset, Delete, Deny for now; Block */
enum {
  NB_RESPONSE_NEUTRAL = 2,
  NB_RESPONSE_OTHER = 3,
};

/* A symbolic icon from the app's resources at `size` dp */
GtkWidget *nb_icon        (const char *icon_name, int size);
/* One line of text in the style `css`, ended by an ellipsis */
GtkWidget *nb_label       (const char *text, const char *css);
/* The face of the site `url` is on, 40 px: its host's first letter in the host's tint, the same in every list */
GtkWidget *nb_face_new    (const char *url);
/* A field under its label, for a dialog; `entry` gets its GtkText */
GtkWidget *nb_field_new   (const char *label, const char *text, gboolean password, GtkWidget **entry);

G_END_DECLS
