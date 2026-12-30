/* cam-dialogs: the two dialogs of the Camera's own (the choices of Settings are in cam-settings.c).
 *
 *   cam_location_dialog     "Add photo and video locations" (§19.2): asked once, when "Save location data" was never
 *                           set and the phone can locate at all
 *   cam_passphrase_dialog   an encrypted key code's passphrase */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* @turn_on: "Turn on"; FALSE for "Later", Back or a tap outside */
typedef void (*CamLocationDone) (gboolean turn_on, gpointer data);
void cam_location_dialog (GtkWidget *parent, CamLocationDone done, gpointer data);

/* A passphrase asked for (an API key code that is encrypted): `message` under the title, a hidden field, Cancel and
 * Import. @passphrase is handed over (wipe it with cam_scrub), or NULL for Cancel, Back or a tap outside. */
typedef void (*CamPassphraseDone) (char *passphrase, gpointer data);
void cam_passphrase_dialog (GtkWidget *parent, const char *message, CamPassphraseDone done, gpointer data);

G_END_DECLS
