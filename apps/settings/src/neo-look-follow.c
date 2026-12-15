/* neo-look-follow: the session's side of the Theme setting (de.yesman.GnomePhone.Theme). From login, with no app open,
 * it applies the theme and its fonts to the system and follows them live: Phosh's sheet, the style, the icons, the
 * wallpaper and the system fonts (ns_theme_follow, ns-theme.h). A systemd user service of the graphical session. */
#include "ns-theme.h"

#include <glib-unix.h>

static gboolean
quit (gpointer loop)
{
  g_main_loop_quit (loop);
  return G_SOURCE_REMOVE;
}

int
main (void)
{
  g_autoptr (GMainLoop) loop = g_main_loop_new (NULL, FALSE);
  g_unix_signal_add (SIGTERM, quit, loop);
  g_unix_signal_add (SIGINT, quit, loop);
  ns_theme_follow ();
  g_main_loop_run (loop);
  return 0;
}
