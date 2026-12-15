/* ns-theme: see ns-theme.h */
#include "ns-theme.h"
#include "ns-gsettings.h"

#include <neo.h>

static const NsLook looks[] = { { "marble", TRUE }, { "sea", TRUE }, { "forest", FALSE }, { "plum", FALSE },
                                { "glass", FALSE, TRUE }, { "amoled", FALSE, TRUE } };

static GSettings *
theme_settings (void)
{
  static GSettings *theme;
  static gboolean looked;
  if (!looked) {
    theme = ns_settings (THEME_SCHEMA);
    looked = TRUE;
  }
  return theme;
}

static GSettings *
iface_settings (void)
{
  static GSettings *iface;
  static gboolean looked;
  if (!looked) {
    iface = ns_settings ("org.gnome.desktop.interface");
    if (iface && !ns_has_key (iface, "color-scheme"))
      g_clear_object (&iface);
    looked = TRUE;
  }
  return iface;
}

gboolean
ns_theme_style_dark (void)
{
  GSettings *iface = iface_settings ();
  return iface && g_settings_get_enum (iface, "color-scheme") == 1;   /* prefer-dark */
}

const NsLook *
ns_theme_look (const char *name, gboolean dark)
{
  for (guint i = 0; i < G_N_ELEMENTS (looks); i++)
    if (looks[i].glass && g_strcmp0 (name, looks[i].id) == 0)
      return &looks[i];
  if (g_strcmp0 (name, "renaissance") != 0)
    return NULL;
  GSettings *theme = theme_settings ();
  const char *key = dark ? "night-look" : "day-look";
  g_autofree char *id = theme && ns_has_key (theme, key) ? g_settings_get_string (theme, key) : NULL;
  for (guint i = 0; id && i < G_N_ELEMENTS (looks); i++)
    if (!g_strcmp0 (looks[i].id, id) && looks[i].day == !dark)
      return &looks[i];
  return dark ? &looks[3] : &looks[0];     /* the v3 look at night, marble by day */
}

/* ---- each theme's own wallpaper ---- */

char **
ns_parallax_roots (void)
{
  char **roots = g_new0 (char *, 3);
  roots[0] = g_build_filename (g_get_user_data_dir (), "neo-launcher", "parallax", NULL);
  roots[1] = g_strdup ("/usr/share/neo-launcher/parallax");
  return roots;
}

char *
ns_parallax_dir (const char *name)
{
  g_auto (GStrv) roots = ns_parallax_roots ();
  for (guint i = 0; roots[i]; i++) {
    g_autofree char *dir = g_build_filename (roots[i], name, NULL);
    g_autofree char *json = g_build_filename (dir, "parallax.json", NULL);
    if (g_file_test (json, G_FILE_TEST_EXISTS))
      return g_steal_pointer (&dir);
  }
  return NULL;
}

char *
ns_parallax_picture (const char *dir)
{
  const char *const flat[] = { "wallpaper.jpg", "preview.jpg" };
  for (guint i = 0; i < G_N_ELEMENTS (flat); i++) {
    char *f = g_build_filename (dir, flat[i], NULL);
    if (g_file_test (f, G_FILE_TEST_EXISTS))
      return f;
    g_free (f);
  }
  return NULL;
}

char *
ns_parallax_uri (const char *name)
{
  g_autofree char *dir = ns_parallax_dir (name);
  g_autofree char *pic = dir ? ns_parallax_picture (dir) : NULL;
  return pic ? g_filename_to_uri (pic, NULL, NULL) : NULL;
}

gboolean
ns_wallpaper_of_theme (const char *theme, char **uri, char **dark_uri)
{
  *uri = *dark_uri = NULL;
  if (!theme)
    return FALSE;
  g_autoptr (GSettings) t = ns_settings (THEME_SCHEMA);
  if (!g_strcmp0 (theme, "renaissance") && t && ns_has_key (t, "day-look") && ns_has_key (t, "night-look")) {
    g_autofree char *day = g_settings_get_string (t, "day-look"), *night = g_settings_get_string (t, "night-look");
    g_autofree char *dn = g_strconcat (LOOK_SET_PREFIX, day, NULL), *nn = g_strconcat (LOOK_SET_PREFIX, night, NULL);
    *uri = ns_parallax_uri (dn);
    *dark_uri = ns_parallax_uri (nn);
    if (!*uri || !*dark_uri) {
      g_clear_pointer (uri, g_free);
      g_clear_pointer (dark_uri, g_free);
    }
    return *uri != NULL;
  }
  g_autofree char *file = g_strconcat (theme, ".jpg", NULL);
  g_autofree char *path = g_build_filename (THEME_WALLPAPER_DIR, file, NULL);
  if (g_file_test (path, G_FILE_TEST_IS_REGULAR)) {
    *uri = g_filename_to_uri (path, NULL, NULL);
    *dark_uri = g_strdup (*uri);
    return TRUE;
  }
  /* the stock look: the background's own defaults */
  g_autoptr (GSettings) bg = ns_settings ("org.gnome.desktop.background");
  if (!bg || g_strcmp0 (theme, "default"))
    return FALSE;
  g_autoptr (GVariant) l = g_settings_get_default_value (bg, "picture-uri");
  g_autoptr (GVariant) d = g_settings_get_default_value (bg, "picture-uri-dark");
  *uri = g_variant_dup_string (l, NULL);
  *dark_uri = g_variant_dup_string (d, NULL);
  return TRUE;
}

gboolean
ns_wallpaper_is_own_of (const char *theme, const char *uri)
{
  g_autofree char *l = NULL, *d = NULL;
  if (!uri || !*uri)
    return TRUE;
  return ns_wallpaper_of_theme (theme, &l, &d) && (!g_strcmp0 (uri, l) || !g_strcmp0 (uri, d));
}


void
ns_wallpaper_set (const char *uri, const char *dark_uri)
{
  g_autoptr (GSettings) bg = ns_settings ("org.gnome.desktop.background");
  if (!bg || !uri)
    return;
  g_settings_set_string (bg, "picture-uri", uri);
  g_settings_set_string (bg, "picture-uri-dark", dark_uri ? dark_uri : uri);
  g_autoptr (GSettings) lock = ns_settings ("org.gnome.desktop.screensaver");
  if (lock && ns_has_key (lock, "picture-uri"))
    g_settings_set_string (lock, "picture-uri", uri);
  /* Neo's own key is read only when there is no picture at all: a picture set here must not be hidden by it */
  g_autoptr (GSettings) neo = ns_settings ("de.yesman.neo");
  if (neo && ns_has_key (neo, "wallpaper-parallax"))
    g_settings_set_string (neo, "wallpaper-parallax", "");
}


/* ---- the system's side ---- */

/* sets a string (or enum) key only when it differs: a write of the same value would still say changed */
static void
set_string (GSettings *s, const char *key, const char *value)
{
  g_autofree char *now = g_settings_get_string (s, key);
  if (g_strcmp0 (now, value))
    g_settings_set_string (s, key, value);
}

static char *shown_theme;                  /* the Theme setting's name before its last change */

/* What a theme changes outside the apps: Phosh's sheet (mobi.phosh.shell theme: the minerva-<look> sheets of Minerva's
 * minerva-phosh-theme, Phosh's own for the stock look), always, and with a glass theme the dark style (it is always dark);
 * on a change of theme or style also the glass theme's round icons, with the Renaissance one its icons; and on a change of theme
 * the wallpaper, when it is the theme's own («Del tema»): the new theme's own then. A wallpaper or icons the owner
 * picked stay until the theme changes. */
static void
apply_outside (GSettings *settings, const char *key, gpointer data)
{
  GSettings *theme = theme_settings (), *iface = iface_settings ();
  g_autofree char *name = theme ? g_settings_get_string (theme, "name") : NULL;
  const NsLook *want = ns_theme_look (name, ns_theme_style_dark ());
  g_autoptr (GSettings) shell = ns_settings ("mobi.phosh.shell");
  if (shell && ns_has_key (shell, "theme")) {
    g_autofree char *sheet = want ? g_strconcat ("minerva-", want->id, NULL) : g_strdup ("");
    set_string (shell, "theme", sheet);
  }
  if (iface && want && want->glass)        /* a glass theme is always dark, at login too */
    set_string (iface, "color-scheme", "prefer-dark");
  if (!key)                                /* at login: only what follows from the settings as they are */
    return;
  if (g_strcmp0 (key, "name") == 0) {
    g_autoptr (GSettings) bg = ns_settings ("org.gnome.desktop.background");
    g_autofree char *uri = bg ? g_settings_get_string (bg, "picture-uri") : NULL;
    gboolean own = !ns_has_key (theme, FROM_THEME_KEY) || g_settings_get_boolean (theme, FROM_THEME_KEY);
    /* the theme's own, of the theme before: it follows the theme; anything else the owner chose stays */
    gboolean follow = own && ns_wallpaper_is_own_of (shown_theme, uri);
    g_free (shown_theme);
    shown_theme = g_strdup (name);
    if (follow) {
      g_autofree char *l = NULL, *d = NULL;
      if (ns_wallpaper_of_theme (name, &l, &d))
        ns_wallpaper_set (l, d);
    }
  }
  if (!iface)
    return;
  if (want && want->glass)
    set_string (iface, "icon-theme", "neo-round");
  else if (want)
    set_string (iface, "icon-theme", want->day ? "neo-renaissance-day" : "neo-renaissance-night");
}

/* `key` (a Pango font name, "Family 11") with the family `family` and its size kept; reset when family is NULL */
static void
set_system_font (GSettings *iface, const char *key, const char *family)
{
  if (!ns_has_key (iface, key))
    return;
  if (!family) {
    g_autoptr (GVariant) own = g_settings_get_user_value (iface, key);
    if (own)
      g_settings_reset (iface, key);
    return;
  }
  g_autofree char *now = g_settings_get_string (iface, key);
  PangoFontDescription *desc = pango_font_description_from_string (now);
  pango_font_description_set_family (desc, family);
  if (!pango_font_description_get_size (desc))
    pango_font_description_set_size (desc, 11 * PANGO_SCALE);
  g_autofree char *want = pango_font_description_to_string (desc);
  pango_font_description_free (desc);
  if (g_strcmp0 (now, want))
    g_settings_set_string (iface, key, want);
}

/* The theme's body and mono fonts are the system's: Phosh (its lock screen and notifications too), the keyboard and
 * every GTK app read these live. The first installed family of the chain; the stock font when the theme has none, or
 * none of it is installed. */
static void
follow_fonts (GSettings *settings, const char *key, gpointer data)
{
  GSettings *theme = theme_settings ();
  g_autoptr (GSettings) iface = ns_settings ("org.gnome.desktop.interface");
  if (!theme || !iface)
    return;
  g_autofree char *name = g_settings_get_string (theme, "name");
  g_autofree char *body = neo_theme_font (theme, name, "body");
  g_autofree char *mono = neo_theme_font (theme, name, "mono");
  g_autofree char *body_family = neo_font_first_installed (body);
  g_autofree char *mono_family = neo_font_first_installed (mono);
  set_system_font (iface, "font-name", body_family);
  set_system_font (iface, "document-font-name", body_family);
  set_system_font (iface, "monospace-font-name", mono_family);
}

void
ns_theme_follow (void)
{
  GSettings *theme = theme_settings (), *iface = iface_settings ();
  if (!theme)
    return;
  neo_theme_fonts_migrate (theme);
  shown_theme = g_settings_get_string (theme, "name");
  g_signal_connect (theme, "changed::name", G_CALLBACK (apply_outside), NULL);
  g_signal_connect (theme, "changed::day-look", G_CALLBACK (apply_outside), NULL);
  g_signal_connect (theme, "changed::night-look", G_CALLBACK (apply_outside), NULL);
  g_signal_connect (theme, "changed::name", G_CALLBACK (follow_fonts), NULL);
  if (ns_has_key (theme, "fonts"))
    g_signal_connect (theme, "changed::fonts", G_CALLBACK (follow_fonts), NULL);
  if (iface)
    g_signal_connect (iface, "changed::color-scheme", G_CALLBACK (apply_outside), NULL);
  apply_outside (NULL, NULL, NULL);
  follow_fonts (NULL, NULL, NULL);
}
