/* The wallpaper of Aspetto (ns_page_wallpaper): one row with the current wallpaper's thumbnail and name, and the
 * page it opens, a single grid of everything there is: «Del tema» (the theme's own wallpaper), the parallax sets (every
 * directory with a parallax.json in ~/.local/share/neo-launcher/parallax and /usr/share/neo-launcher/parallax), the
 * still pictures (~/.local/share/backgrounds, /usr/share/backgrounds/gnome, /usr/share/backgrounds) and «+» for one of
 * the owner's own. A pick applies it (GNOME's background, both styles, and the lock screen's), says so in a toast and
 * goes back. A parallax set is its folder's wallpaper.jpg: the launcher plays the folder as the set. */
#pragma once

#include <gtk/gtk.h>

/* the picker page (`--page wallpapers`) */
void       ns_page_wallpaper_picker (GtkWidget *row, gpointer data);
/* the Wallpaper row in `group`, following the settings live */
GtkWidget *ns_wallpaper_row (GtkWidget *group);
/* the theme's own wallpaper, as URIs (light and dark style), FALSE when the theme names none */
gboolean   ns_wallpaper_of_theme (const char *theme, char **uri, char **dark_uri);
/* whether `uri` is the theme's own wallpaper (an empty one counts: there is none to keep) */
gboolean   ns_wallpaper_is_own_of (const char *theme, const char *uri);
/* GNOME's wallpaper for both styles (`dark_uri` NULL: the same) and the lock screen's */
void       ns_wallpaper_set (const char *uri, const char *dark_uri);
/* whether the wallpaper in use is a parallax set */
gboolean   ns_wallpaper_is_parallax (void);
/* a picture of `path` (a picture, or a parallax set's folder) cut to w × h, read in the background */
GtkWidget *ns_wallpaper_thumb (const char *path, int w, int h);
/* the same picture showing another path */
void       ns_wallpaper_thumb_set (GtkWidget *pic, const char *path);
/* what a theme's own wallpaper's thumbnail is of, in the style in use (a picture or a set's folder), or NULL */
char      *ns_wallpaper_theme_thumb (const char *theme);
