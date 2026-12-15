/* ns-theme: what the Theme setting (de.yesman.GnomePhone.Theme) means outside any window: the look each theme shows,
 * each theme's own wallpaper, and what a theme and its fonts change in the system (Phosh's sheet, the style, the icons,
 * the wallpaper, the system fonts). Neo Settings and the session's neo-look-follow share it; only neo-look-follow
 * writes the system's side (ns_theme_follow), so that it applies at login and live with no app open. No widgets. */
#pragma once

#include <gio/gio.h>

#define THEME_SCHEMA "de.yesman.GnomePhone.Theme"
#define FROM_THEME_KEY "wallpaper-from-theme"
/* a glass theme's own wallpaper, made and installed by Minerva's minerva-phosh-theme: <dir>/<theme>.jpg */
#define THEME_WALLPAPER_DIR "/usr/share/backgrounds/minerva"
/* the Renaissance look's sets are named for its looks: <prefix><look> */
#define LOOK_SET_PREFIX "renaissance-"

typedef struct {
  const char *id;
  gboolean    day;
  gboolean    glass;                       /* a glass look: Vetro, or AMOLED nero (pure black) */
} NsLook;

/* the look a theme shows: a glass theme its own; 'renaissance' the setting's night-look in a dark system style, else
 * its day-look; NULL for the stock theme. The same rule as libneo's neo_theme_look (). */
const NsLook *ns_theme_look (const char *name, gboolean dark);
/* whether org.gnome.desktop.interface color-scheme is prefer-dark */
gboolean      ns_theme_style_dark (void);

/* the folders parallax sets are looked for in, the user's first (a set of the user's wins over the system's) */
char    **ns_parallax_roots (void);
/* the folder of the set `name`, or NULL */
char     *ns_parallax_dir (const char *name);
/* the picture that stands for a set: the set at rest */
char     *ns_parallax_picture (const char *dir);
/* the URI of the set `name`'s picture, or NULL */
char     *ns_parallax_uri (const char *name);

/* the theme's own wallpaper, as URIs (light and dark style), FALSE when the theme names none */
gboolean  ns_wallpaper_of_theme (const char *theme, char **uri, char **dark_uri);
/* whether `uri` is the theme's own wallpaper (an empty one counts: there is none to keep) */
gboolean  ns_wallpaper_is_own_of (const char *theme, const char *uri);
/* GNOME's wallpaper for both styles (`dark_uri` NULL: the same) and the lock screen's */
void      ns_wallpaper_set (const char *uri, const char *dark_uri);

/* Applies the Theme setting to the system now and follows it live: Phosh's sheet (mobi.phosh.shell theme), the dark
 * style and the icons of a glass theme, the Renaissance icons, the wallpaper while it is the theme's own, and the
 * theme's body and mono fonts as the system's (org.gnome.desktop.interface font-name, document-font-name,
 * monospace-font-name), which Phosh, its lock screen, the keyboard and every app follow live. Moves the old font keys
 * first. Call once (neo-look-follow). */
void      ns_theme_follow (void);
