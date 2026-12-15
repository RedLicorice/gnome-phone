/* ns-look: the Renaissance look of Neo Settings in its four variants. See ns-look.h. */
#include "ns-look.h"
#include "ns-ui.h"
#include "ns-theme.h"
#include <neo.h>

#define RES "/de/yesman/NeoSettings/"

typedef NsLook Look;

static const Look   *look;                 /* in force, NULL in the stock look */
static GSettings    *theme, *iface;
static GtkCssProvider *css;
static GtkWidget    *window;
static GHashTable   *tracked;              /* the GtkImages that follow the look: image -> NULL */
static GHashTable   *textures;             /* glyph path -> GdkTexture (NULL when unreadable) */
static char         *pack_dir[2];          /* the glyph packs' icons dirs: [day], [night]; "" when not found */

/* the look the Theme setting shows now (ns-theme.c) */
static const Look *
look_wanted (void)
{
  g_autofree char *name = theme ? g_settings_get_string (theme, "name") : NULL;
  return ns_theme_look (name, ns_theme_style_dark ());
}

const char *
ns_look_of_theme (const char *name)
{
  const Look *l = ns_theme_look (name, ns_theme_style_dark ());
  return l ? l->id : NULL;
}

gboolean
ns_look_theme_is_glass (const char *name)
{
  const Look *l = ns_theme_look (name, FALSE);
  return l && l->glass;
}

char *
ns_look_token (const char *look_id, const char *token)
{
  g_autofree char *path = g_strconcat (RES "looks/ns-look-", look_id, ".css", NULL);
  g_autoptr (GBytes) b = g_resources_lookup_data (path, 0, NULL);
  if (!b)
    return NULL;
  g_autofree char *text = g_strndup (g_bytes_get_data (b, NULL), g_bytes_get_size (b));
  g_autofree char *want = g_strconcat ("@define-color ", token, " ", NULL);
  const char *at = strstr (text, want);
  if (!at)
    return NULL;
  at += strlen (want);
  const char *end = strchr (at, ';');
  return end ? g_strndup (at, end - at) : NULL;
}

const char *
ns_look (void)
{
  return look ? look->id : NULL;
}

gboolean
ns_look_is_day (void)
{
  return look && look->day;
}

/* the stylesheet: the tokens of the look in force (the stock look names plum's: the Renaissance rules never match
 * there, but every name they use must exist), then style.css. Colour names are per sheet, so they are one string. */
static void
load_css (void)
{
  g_autofree char *tokens = g_strconcat (RES "looks/ns-look-", look ? look->id : "plum", ".css", NULL);
  GString *sheet = g_string_new (NULL);
  const char *const parts[] = { tokens, RES "style.css" };

  for (guint i = 0; i < G_N_ELEMENTS (parts); i++) {
    GBytes *b = g_resources_lookup_data (parts[i], 0, NULL);
    if (b) {
      g_string_append_len (sheet, g_bytes_get_data (b, NULL), g_bytes_get_size (b));
      g_string_append_c (sheet, '\n');
      g_bytes_unref (b);
    }
  }
  /* the theme's fonts: display for the titles, mono for the data; the body is the system's font (ns_theme_follow) */
  g_autofree char *name = theme ? g_settings_get_string (theme, "name") : NULL;
  g_autofree char *display = theme ? neo_theme_font (theme, name, "display") : NULL;
  g_autofree char *mono = theme ? neo_theme_font (theme, name, "mono") : NULL;
  if (display && *display) {
    g_autofree char *fams = neo_font_css_families (display, look && !look->glass ? "serif" : "sans-serif");
    g_string_append_printf (sheet, "window.ns-window .ns-big, window.ns-window .ns-huge, window.ns-window .ns-head, "
                                   "window.ns-window .ns-big-title, window.ns-window dialog .heading, "
                                   "window.ns-window dialog .title-2, window.ns-window dialog .title-4 "
                                   "{ font-family: %s; }\n", fams);
  }
  if (mono && *mono) {
    g_autofree char *fams = neo_font_css_families (mono, "monospace");
    g_string_append_printf (sheet, "window.ns-ren .ns-group-title, .ns-editor { font-family: %s; }\n", fams);
  }
  gtk_css_provider_load_from_string (css, sheet->str);
  g_string_free (sheet, TRUE);
}

static void
mark_window (void)
{
  static const char *const classes[] = { "ns-ren", "ns-glass", "ns-look-day", "ns-look-night", "ns-look-marble",
                                         "ns-look-sea", "ns-look-forest", "ns-look-plum", "ns-look-glass",
                                         "ns-look-amoled" };
  for (guint i = 0; i < G_N_ELEMENTS (classes); i++)
    gtk_widget_remove_css_class (window, classes[i]);
  if (!look)
    return;
  g_autofree char *id = g_strconcat ("ns-look-", look->id, NULL);
  gtk_widget_add_css_class (window, look->glass ? "ns-glass" : "ns-ren");
  gtk_widget_add_css_class (window, look->day ? "ns-look-day" : "ns-look-night");
  gtk_widget_add_css_class (window, id);
}

/* ---- the glyph packs ---- */

/* neo-launcher/iconpacks/<pack>/icons in the user's data dir, then in each system data dir, as the launcher looks for
 * its packs (icons.c); "" when no data dir has it */
static const char *
pack_icons_dir (gboolean day)
{
  char **slot = &pack_dir[day ? 0 : 1];

  if (*slot)
    return *slot;
  const char *pack = day ? "renaissance-glyph-day" : "renaissance-glyph-night";
  g_autoptr (GStrvBuilder) dirs = g_strv_builder_new ();
  g_strv_builder_take (dirs, g_build_filename (g_get_user_data_dir (), "neo-launcher", "iconpacks", NULL));
  for (const char *const *d = g_get_system_data_dirs (); *d; d++)
    g_strv_builder_take (dirs, g_build_filename (*d, "neo-launcher", "iconpacks", NULL));
  g_auto (GStrv) all = g_strv_builder_end (dirs);
  *slot = g_strdup ("");
  for (int i = 0; all[i]; i++) {
    g_autofree char *dir = g_build_filename (all[i], pack, "icons", NULL);
    if (g_file_test (dir, G_FILE_TEST_IS_DIR)) {
      g_free (*slot);
      *slot = g_steal_pointer (&dir);
      break;
    }
  }
  return *slot;
}

/* the look's bare glyph for an icon name, or NULL (stock look, no pack installed, or no file of that name) */
static GdkTexture *
glyph_for (const char *icon_name)
{
  if (!look || look->glass || !icon_name)   /* the glass looks keep the icon theme's icons, in glass discs */
    return NULL;
  const char *dir = pack_icons_dir (look->day);
  if (!*dir)
    return NULL;
  g_autofree char *file = g_strconcat (icon_name, ".png", NULL);
  g_autofree char *path = g_build_filename (dir, file, NULL);
  if (!textures)
    textures = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_object_unref);
  GdkTexture *t = g_hash_table_lookup (textures, path);
  if (!t && g_file_test (path, G_FILE_TEST_IS_REGULAR)) {
    t = gdk_texture_new_from_filename (path, NULL);
    if (t)
      g_hash_table_insert (textures, g_strdup (path), t);
  }
  return t;
}

static void
apply_icon (GtkImage *image)
{
  const char *name = g_object_get_data (G_OBJECT (image), "ns-look-icon");
  GdkTexture *glyph = glyph_for (name);

  if (glyph) {
    gtk_image_set_from_paintable (image, GDK_PAINTABLE (glyph));
    gtk_image_set_pixel_size (image, 32);
    gtk_widget_add_css_class (GTK_WIDGET (image), "ns-glyph");
  } else {
    gtk_image_set_from_icon_name (image, name);
    gtk_image_set_pixel_size (image, 20);
    gtk_widget_remove_css_class (GTK_WIDGET (image), "ns-glyph");
  }
}

static void
untrack (gpointer data, GObject *image)
{
  g_hash_table_remove (tracked, image);
}

void
ns_look_set_icon (GtkImage *image, const char *icon_name)
{
  if (!tracked)
    tracked = g_hash_table_new (g_direct_hash, g_direct_equal);
  if (!g_hash_table_contains (tracked, image)) {
    g_hash_table_add (tracked, image);
    g_object_weak_ref (G_OBJECT (image), untrack, NULL);
  }
  g_object_set_data_full (G_OBJECT (image), "ns-look-icon", g_strdup (icon_name), g_free);
  apply_icon (image);
}

/* ---- following the settings ---- */

static void
look_changed (GSettings *settings, const char *key, gpointer data)
{
  const Look *want = look_wanted ();
  if (want == look)
    return;
  look = want;
  load_css ();
  mark_window ();
  if (tracked) {
    GHashTableIter it;
    gpointer image;
    g_hash_table_iter_init (&it, tracked);
    while (g_hash_table_iter_next (&it, &image, NULL))
      apply_icon (image);
  }
}

/* the theme's fonts in this window's sheet (the system's side is neo-look-follow's, ns_theme_follow) */
static void
fonts_changed (GSettings *settings, const char *key, gpointer data)
{
  load_css ();
}

/* the window's ns-dark class follows the system style (style.css's dark rules) */
static void
dark_changed (AdwStyleManager *sm, GParamSpec *ps, GtkWidget *win)
{
  if (adw_style_manager_get_dark (sm))
    gtk_widget_add_css_class (win, "ns-dark");
  else
    gtk_widget_remove_css_class (win, "ns-dark");
}

void
ns_look_init (GtkWidget *win)
{
  window = win;
  AdwStyleManager *sm = adw_style_manager_get_default ();
  g_signal_connect_object (sm, "notify::dark", G_CALLBACK (dark_changed), win, 0);
  dark_changed (sm, NULL, win);
  theme = ns_settings ("de.yesman.GnomePhone.Theme");
  iface = ns_settings ("org.gnome.desktop.interface");
  if (iface && !ns_has_key (iface, "color-scheme"))
    g_clear_object (&iface);
  look = look_wanted ();
  css = gtk_css_provider_new ();
  load_css ();
  gtk_style_context_add_provider_for_display (gdk_display_get_default (), GTK_STYLE_PROVIDER (css),
                                              GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  mark_window ();
  if (theme) {
    g_signal_connect (theme, "changed::name", G_CALLBACK (look_changed), NULL);
    g_signal_connect (theme, "changed::day-look", G_CALLBACK (look_changed), NULL);
    g_signal_connect (theme, "changed::night-look", G_CALLBACK (look_changed), NULL);
    g_signal_connect (theme, "changed::name", G_CALLBACK (fonts_changed), NULL);
    if (ns_has_key (theme, "fonts"))
      g_signal_connect (theme, "changed::fonts", G_CALLBACK (fonts_changed), NULL);
  }
  if (iface) {
    g_signal_connect (iface, "changed::color-scheme", G_CALLBACK (look_changed), NULL);
  }
}
