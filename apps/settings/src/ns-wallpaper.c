/* The wallpaper row and its picker (see ns-wallpaper.h). Thumbnails are read one after the other in one worker
 * thread (big pictures decoded side by side would want a lot of memory, and the UI thread never decodes), cut to the
 * card's shape and kept in ~/.cache/neo-settings. */
#include "ns-wallpaper.h"
#include "ns-pages.h"
#include "ns-ui.h"

#include <glib/gi18n.h>
#include <json-glib/json-glib.h>
#include <sys/stat.h>

/* three cards in a row inside a 360 px wide phone's group */
#define PICK_W 76
#define PICK_H 152
/* a glass theme's own wallpaper, made and installed by Minerva's minerva-phosh-theme: <dir>/<theme>.jpg */
#define THEME_WALLPAPER_DIR "/usr/share/backgrounds/minerva"
/* the Renaissance look's sets are named for its looks: <prefix><look> */
#define LOOK_SET_PREFIX "renaissance-"
#define THEME_SCHEMA "de.yesman.GnomePhone.Theme"
#define FROM_THEME_KEY "wallpaper-from-theme"

/* ---- thumbnails ---- */

/* A texture shown at the frame's size: a GtkPicture asks its paintable how big it is, and a texture says its pixels
 * (twice the frame's, for a sharp picture), which would make the picture twice as big where there is room. */
#define NS_TYPE_SIZED (ns_sized_get_type ())
G_DECLARE_FINAL_TYPE (NsSized, ns_sized, NS, SIZED, GObject)
struct _NsSized {
  GObject       parent;
  GdkPaintable *inner;
  int           w, h;
};

static void
ns_sized_snapshot (GdkPaintable *p, GdkSnapshot *s, double w, double h)
{
  gdk_paintable_snapshot (NS_SIZED (p)->inner, s, w, h);
}

static int
ns_sized_width (GdkPaintable *p)
{
  return NS_SIZED (p)->w;
}

static int
ns_sized_height (GdkPaintable *p)
{
  return NS_SIZED (p)->h;
}

static void
ns_sized_paintable_init (GdkPaintableInterface *i)
{
  i->snapshot = ns_sized_snapshot;
  i->get_intrinsic_width = ns_sized_width;
  i->get_intrinsic_height = ns_sized_height;
}

G_DEFINE_FINAL_TYPE_WITH_CODE (NsSized, ns_sized, G_TYPE_OBJECT,
                               G_IMPLEMENT_INTERFACE (GDK_TYPE_PAINTABLE, ns_sized_paintable_init))

static void
ns_sized_finalize (GObject *o)
{
  g_clear_object (&NS_SIZED (o)->inner);
  G_OBJECT_CLASS (ns_sized_parent_class)->finalize (o);
}

static void
ns_sized_class_init (NsSizedClass *c)
{
  G_OBJECT_CLASS (c)->finalize = ns_sized_finalize;
}

static void
ns_sized_init (NsSized *s)
{
}

static GdkPaintable *
sized_new (GdkPaintable *inner, int w, int h)
{
  NsSized *s = g_object_new (NS_TYPE_SIZED, NULL);
  s->inner = g_object_ref (inner);
  s->w = w;
  s->h = h;
  return GDK_PAINTABLE (s);
}

typedef struct {
  char      *path;
  int        w, h;          /* the thumbnail's pixels: twice the frame's size */
  GWeakRef   pic;
  GdkTexture *tex;
} Job;

static void
job_free (Job *j)
{
  g_free (j->path);
  g_weak_ref_clear (&j->pic);
  g_clear_object (&j->tex);
  g_free (j);
}

static char *
thumb_cache (const char *path, int w, int h)
{
  struct stat st = { 0 };
  stat (path, &st);
  g_autofree char *key = g_strdup_printf ("%s:%" G_GINT64_FORMAT ":%dx%d", path, (gint64) st.st_mtime, w, h);
  g_autofree char *sum = g_compute_checksum_for_string (G_CHECKSUM_MD5, key, -1);
  g_autofree char *name = g_strconcat ("thumb-", sum, ".png", NULL);
  return g_build_filename (g_get_user_cache_dir (), "neo-settings", name, NULL);
}

/* the picture at path over out, scaled to cover it, centred */
static gboolean
cover (const char *path, GdkPixbuf *out)
{
  int w, h, ow = gdk_pixbuf_get_width (out), oh = gdk_pixbuf_get_height (out);
  if (!gdk_pixbuf_get_file_info (path, &w, &h) || w <= 0 || h <= 0)
    return FALSE;
  double k = MAX ((double) ow / w, (double) oh / h);
  int sw = MAX (ow, (int) (w * k + 0.5)), sh = MAX (oh, (int) (h * k + 0.5));
  g_autoptr (GdkPixbuf) pb = gdk_pixbuf_new_from_file_at_scale (path, sw, sh, FALSE, NULL);
  if (!pb)
    return FALSE;
  gdk_pixbuf_composite (pb, out, 0, 0, ow, oh, -(sw - ow) / 2.0, -(sh - oh) / 2.0, 1, 1, GDK_INTERP_BILINEAR, 255);
  return TRUE;
}

static GdkPixbuf *
blank (int w, int h)
{
  GdkPixbuf *pb = gdk_pixbuf_new (GDK_COLORSPACE_RGB, TRUE, 8, w, h);
  gdk_pixbuf_fill (pb, 0x000000ff);
  return pb;
}

/* a set without a flat picture: its layers in parallax.json order, each covering the card */
static GdkPixbuf *
compose (const char *dir, int w, int h)
{
  g_autofree char *json = g_build_filename (dir, "parallax.json", NULL);
  g_autoptr (JsonParser) p = json_parser_new ();
  if (!json_parser_load_from_file (p, json, NULL) || !JSON_NODE_HOLDS_OBJECT (json_parser_get_root (p)))
    return NULL;
  JsonObject *o = json_node_get_object (json_parser_get_root (p));
  JsonArray *layers = json_object_has_member (o, "layers") ? json_object_get_array_member (o, "layers") : NULL;
  GdkPixbuf *out = blank (w, h);
  for (guint i = 0; layers && i < json_array_get_length (layers); i++) {
    JsonObject *l = json_array_get_object_element (layers, i);
    const char *file = l ? json_object_get_string_member_with_default (l, "file", NULL) : NULL;
    if (file) {
      g_autofree char *path = g_build_filename (dir, file, NULL);
      cover (path, out);
    }
  }
  return out;
}

static GdkPixbuf *
thumb_make (const char *path, int w, int h)
{
  GdkPixbuf *pb = blank (w, h);
  if (g_file_test (path, G_FILE_TEST_IS_DIR)) {
    const char *const flat[] = { "preview.jpg", "wallpaper.jpg" };
    for (guint i = 0; i < G_N_ELEMENTS (flat); i++) {
      g_autofree char *f = g_build_filename (path, flat[i], NULL);
      if (cover (f, pb))
        return pb;
    }
    g_object_unref (pb);
    return compose (path, w, h);
  }
  if (cover (path, pb))
    return pb;
  g_object_unref (pb);
  return NULL;
}

static gboolean
job_show (gpointer data)
{
  Job *j = data;
  g_autoptr (GtkWidget) pic = g_weak_ref_get (&j->pic);
  if (pic && j->tex) {
    g_autoptr (GdkPaintable) p = sized_new (GDK_PAINTABLE (j->tex), j->w / 2, j->h / 2);
    gtk_picture_set_paintable (GTK_PICTURE (pic), p);
  }
  job_free (j);
  return G_SOURCE_REMOVE;
}

static void
job_run (gpointer data, gpointer pool_data)
{
  Job *j = data;
  /* the widget is only touched back in the main thread (job_show): a ref taken here could be its last */
  g_autofree char *cache = thumb_cache (j->path, j->w, j->h);
  g_autoptr (GdkPixbuf) pb = gdk_pixbuf_new_from_file (cache, NULL);
  if (!pb && (pb = thumb_make (j->path, j->w, j->h))) {
    g_autofree char *dir = g_path_get_dirname (cache);
    g_mkdir_with_parents (dir, 0700);
    gdk_pixbuf_save (pb, cache, "png", NULL, NULL);
  }
  if (pb)
    j->tex = ns_texture_for_pixbuf (pb);
  g_idle_add (job_show, j);
}

/* the thumbnail of `path` into `pic`, of the frame's shape (the picture's size request) */
static void
thumb_load (GtkWidget *pic, const char *path)
{
  static GThreadPool *pool;
  if (!pool)
    pool = g_thread_pool_new (job_run, NULL, 1, FALSE, NULL);
  if (!path || !*path)
    return;
  Job *j = g_new0 (Job, 1);
  j->path = g_strdup (path);
  gtk_widget_get_size_request (pic, &j->w, &j->h);
  j->w = MAX (j->w, 16) * 2;
  j->h = MAX (j->h, 16) * 2;
  g_weak_ref_init (&j->pic, pic);
  g_thread_pool_push (pool, j, NULL);
}

GtkWidget *
ns_wallpaper_thumb (const char *path, int w, int h)
{
  /* a picture is as tall as its paintable's shape makes it: an empty one of the card's shape until it is read */
  g_autoptr (GdkPaintable) empty = gdk_paintable_new_empty (w, h);
  GtkWidget *pic = gtk_picture_new_for_paintable (empty);
  gtk_picture_set_content_fit (GTK_PICTURE (pic), GTK_CONTENT_FIT_COVER);
  gtk_widget_set_size_request (pic, w, h);
  gtk_widget_set_overflow (pic, GTK_OVERFLOW_HIDDEN);
  thumb_load (pic, path);
  return pic;
}

/* ---- what the wallpaper is ---- */

static gboolean
is_dark (void)
{
  g_autoptr (GSettings) iface = ns_settings ("org.gnome.desktop.interface");
  return iface && g_settings_get_enum (iface, "color-scheme") == 1;   /* prefer-dark */
}

/* the picture in use, as the launcher finds it: the dark style's under the dark style */
static char *
current_uri (void)
{
  g_autoptr (GSettings) bg = ns_settings ("org.gnome.desktop.background");
  if (!bg)
    return g_strdup ("");
  char *uri = g_settings_get_string (bg, is_dark () ? "picture-uri-dark" : "picture-uri");
  if (!*uri) {
    g_free (uri);
    uri = g_settings_get_string (bg, "picture-uri");
  }
  return uri;
}

/* the parallax set a picture belongs to (its folder, with a parallax.json), or NULL */
static char *
set_of (const char *file)
{
  if (!file)
    return NULL;
  g_autofree char *dir = g_path_get_dirname (file);
  g_autofree char *json = g_build_filename (dir, "parallax.json", NULL);
  return g_file_test (json, G_FILE_TEST_EXISTS) ? g_steal_pointer (&dir) : NULL;
}

gboolean
ns_wallpaper_is_parallax (void)
{
  g_autofree char *uri = current_uri ();
  g_autofree char *file = g_filename_from_uri (uri, NULL, NULL);
  g_autofree char *set = set_of (file);
  return set != NULL;
}

/* the folders parallax sets are looked for in, the user's first (a set of the user's wins over the system's) */
static char **
set_roots (void)
{
  char **roots = g_new0 (char *, 3);
  roots[0] = g_build_filename (g_get_user_data_dir (), "neo-launcher", "parallax", NULL);
  roots[1] = g_strdup ("/usr/share/neo-launcher/parallax");
  return roots;
}

static char *
set_dir (const char *name)
{
  g_auto (GStrv) roots = set_roots ();
  for (guint i = 0; roots[i]; i++) {
    g_autofree char *dir = g_build_filename (roots[i], name, NULL);
    g_autofree char *json = g_build_filename (dir, "parallax.json", NULL);
    if (g_file_test (json, G_FILE_TEST_EXISTS))
      return g_steal_pointer (&dir);
  }
  return NULL;
}

/* the picture that stands for a set: the set at rest */
static char *
set_picture (const char *dir)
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

static char *
set_uri (const char *name)
{
  g_autofree char *dir = set_dir (name);
  g_autofree char *pic = dir ? set_picture (dir) : NULL;
  return pic ? g_filename_to_uri (pic, NULL, NULL) : NULL;
}

/* the Renaissance look a set gives the theme: its parallax.json's "look", else its name after LOOK_SET_PREFIX */
static char *
set_look (const char *dir)
{
  g_autofree char *json = g_build_filename (dir, "parallax.json", NULL);
  g_autoptr (JsonParser) p = json_parser_new ();
  if (json_parser_load_from_file (p, json, NULL) && JSON_NODE_HOLDS_OBJECT (json_parser_get_root (p))) {
    const char *look = json_object_get_string_member_with_default (json_node_get_object (json_parser_get_root (p)),
                                                                   "look", NULL);
    if (look)
      return g_strdup (look);
  }
  g_autofree char *base = g_path_get_basename (dir);
  return g_str_has_prefix (base, LOOK_SET_PREFIX) ? g_strdup (base + strlen (LOOK_SET_PREFIX)) : NULL;
}

/* whether `value` is one of the choices the schema allows for `key` */
static gboolean
key_allows (GSettings *s, const char *key, const char *value)
{
  if (!s || !value || !ns_has_key (s, key))
    return FALSE;
  GSettingsSchema *schema = NULL;
  g_object_get (s, "settings-schema", &schema, NULL);
  g_autoptr (GSettingsSchemaKey) k = g_settings_schema_get_key (schema, key);
  g_settings_schema_unref (schema);
  return g_settings_schema_key_range_check (k, g_variant_new_string (value));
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
    *uri = set_uri (dn);
    *dark_uri = set_uri (nn);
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

static void
from_theme_set (gboolean on)
{
  g_autoptr (GSettings) t = ns_settings (THEME_SCHEMA);
  if (t && ns_has_key (t, FROM_THEME_KEY))
    g_settings_set_boolean (t, FROM_THEME_KEY, on);
}

/* «Del tema» is the wallpaper now: it was picked (or came with a theme) and is still the theme's own */
static gboolean
is_from_theme (void)
{
  g_autoptr (GSettings) t = ns_settings (THEME_SCHEMA);
  if (!t)
    return FALSE;
  if (ns_has_key (t, FROM_THEME_KEY) && !g_settings_get_boolean (t, FROM_THEME_KEY))
    return FALSE;
  g_autofree char *name = g_settings_get_string (t, "name");
  g_autofree char *cur = current_uri ();
  return *cur && ns_wallpaper_is_own_of (name, cur);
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

/* the names of the sets the launcher ships, for the translations (a set of another name shows its own) */
static const char *const set_names[] G_GNUC_UNUSED = { N_ ("Marble"), N_ ("Sea"), N_ ("Forest"), N_ ("Plum"),
                                                       N_ ("Cyber"), N_ ("Solar system") };

/* a set's name as its card shows it: the folder's (without the Renaissance prefix), dashes as spaces, capitalised,
 * translated when it is a name gettext knows */
static char *
set_title (const char *dir)
{
  g_autofree char *base = g_path_get_basename (dir);
  const char *n = g_str_has_prefix (base, LOOK_SET_PREFIX) && base[strlen (LOOK_SET_PREFIX)]
                    ? base + strlen (LOOK_SET_PREFIX) : base;
  g_autofree char *t = g_strdup (n);
  g_strdelimit (t, "-_", ' ');
  if (*t)
    t[0] = g_ascii_toupper (t[0]);
  return g_strdup (_ (t));
}

/* the wallpaper's name and what its thumbnail is of (a picture, or a set's folder) */
static char *
current_name (char **thumb)
{
  g_autofree char *uri = current_uri ();
  g_autofree char *file = g_filename_from_uri (uri, NULL, NULL);
  g_autofree char *set = set_of (file);
  *thumb = g_strdup (set ? set : file);
  if (is_from_theme ())
    return g_strdup (_ ("Theme's own"));
  if (set)
    return set_title (set);
  if (!file)
    return g_strdup (_ ("None"));
  char *base = g_path_get_basename (file);
  char *dot = strrchr (base, '.');
  if (dot && dot != base)
    *dot = 0;
  return base;
}

void
ns_wallpaper_thumb_set (GtkWidget *pic, const char *path)
{
  thumb_load (pic, path);
}

char *
ns_wallpaper_theme_thumb (const char *theme)
{
  g_autofree char *l = NULL, *d = NULL;
  if (!ns_wallpaper_of_theme (theme, &l, &d))
    return NULL;
  char *file = g_filename_from_uri (is_dark () && d ? d : l, NULL, NULL);
  char *set = set_of (file);
  if (!set)
    return file;
  g_free (file);
  return set;
}

/* ---- the picker ---- */

typedef enum { PICK_THEME, PICK_SET, PICK_PICTURE, PICK_FILES } PickKind;

static void
applied (GtkWidget *w)
{
  ns_toast (_ ("Wallpaper applied"));
  gtk_widget_activate_action (w, "navigation.pop", NULL);
}

/* A set: its picture. While the Renaissance theme is on, its palette follows the set: a set of a day look (the
 * Theme's day-look choices) is the light style's wallpaper and look, one of a night look the dark style's, and the
 * style turns to it; the other style keeps its look's own set. Under other themes the keys follow the pick too, ready
 * for the Renaissance theme. */
static void
apply_set (GtkWidget *w, const char *dir)
{
  g_autofree char *pic = set_picture (dir);
  if (!pic) {
    ns_error (w, _ ("This wallpaper cannot be used"), dir);
    return;
  }
  g_autofree char *uri = g_filename_to_uri (pic, NULL, NULL);
  g_autofree char *look = set_look (dir);
  g_autoptr (GSettings) t = ns_settings (THEME_SCHEMA);
  g_autoptr (GSettings) iface = ns_settings ("org.gnome.desktop.interface");
  g_autofree char *theme = t ? g_settings_get_string (t, "name") : NULL;
  gboolean ren = !g_strcmp0 (theme, "renaissance");
  g_autofree char *light = g_strdup (uri), *dark = g_strdup (uri);
  if (key_allows (t, "day-look", look)) {
    g_settings_set_string (t, "day-look", look);
    if (ren) {
      g_autofree char *night = g_settings_get_string (t, "night-look");
      g_autofree char *nn = g_strconcat (LOOK_SET_PREFIX, night, NULL);
      g_autofree char *nu = set_uri (nn);
      if (nu)
        g_set_str (&dark, nu);
      if (iface)
        g_settings_set_string (iface, "color-scheme", "default");
    }
  } else if (key_allows (t, "night-look", look)) {
    g_settings_set_string (t, "night-look", look);
    if (ren) {
      g_autofree char *day = g_settings_get_string (t, "day-look");
      g_autofree char *dn = g_strconcat (LOOK_SET_PREFIX, day, NULL);
      g_autofree char *du = set_uri (dn);
      if (du)
        g_set_str (&light, du);
      if (iface)
        g_settings_set_string (iface, "color-scheme", "prefer-dark");
    }
  }
  from_theme_set (FALSE);
  ns_wallpaper_set (light, dark);
  applied (w);
}

static void
apply_picture (GtkWidget *w, const char *path, const char *dark)
{
  int pw, ph;
  if (!gdk_pixbuf_get_file_info (path, &pw, &ph)) {
    ns_error (w, _ ("This picture cannot be used"), path);
    return;
  }
  g_autofree char *uri = g_filename_to_uri (path, NULL, NULL);
  g_autofree char *duri = dark ? g_filename_to_uri (dark, NULL, NULL) : NULL;
  from_theme_set (FALSE);
  ns_wallpaper_set (uri, duri);
  applied (w);
}

static void
apply_theme_own (GtkWidget *w)
{
  g_autoptr (GSettings) t = ns_settings (THEME_SCHEMA);
  g_autofree char *theme = t ? g_settings_get_string (t, "name") : NULL;
  g_autofree char *l = NULL, *d = NULL;
  if (!ns_wallpaper_of_theme (theme, &l, &d)) {
    ns_error (w, _ ("This theme has no wallpaper"), NULL);
    return;
  }
  ns_wallpaper_set (l, d);
  from_theme_set (TRUE);
  applied (w);
}

static void
file_chosen (GObject *src, GAsyncResult *res, gpointer w)
{
  g_autoptr (GError) err = NULL;
  g_autoptr (GFile) f = gtk_file_dialog_open_finish (GTK_FILE_DIALOG (src), res, &err);
  g_autofree char *path = f ? g_file_get_path (f) : NULL;
  if (path)
    apply_picture (w, path, NULL);
  else if (err && !g_error_matches (err, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
    ns_error (w, _ ("The picture could not be opened"), err->message);
  g_object_unref (w);
}

static void
from_files (GtkWidget *w)
{
  g_autoptr (GtkFileDialog) fd = gtk_file_dialog_new ();
  g_autoptr (GtkFileFilter) ff = gtk_file_filter_new ();
  gtk_file_filter_set_name (ff, _ ("Pictures"));
  gtk_file_filter_add_mime_type (ff, "image/*");
  gtk_file_dialog_set_default_filter (fd, ff);
  const char *pics = g_get_user_special_dir (G_USER_DIRECTORY_PICTURES);
  g_autoptr (GFile) start = g_file_new_for_path (pics ? pics : g_get_home_dir ());
  gtk_file_dialog_set_initial_folder (fd, start);
  gtk_file_dialog_open (fd, GTK_WINDOW (gtk_widget_get_root (w)), NULL, file_chosen, g_object_ref (w));
}

static void
picked (GtkFlowBox *flow, GtkFlowBoxChild *child, gpointer data)
{
  GtkWidget *card = gtk_flow_box_child_get_child (child);
  const char *path = g_object_get_data (G_OBJECT (card), "ns-path");
  switch (GPOINTER_TO_INT (g_object_get_data (G_OBJECT (card), "ns-kind"))) {
  case PICK_THEME:
    apply_theme_own (GTK_WIDGET (flow));
    break;
  case PICK_SET:
    apply_set (GTK_WIDGET (flow), path);
    break;
  case PICK_PICTURE:
    apply_picture (GTK_WIDGET (flow), path, g_object_get_data (G_OBJECT (card), "ns-dark"));
    break;
  case PICK_FILES:
    from_files (GTK_WIDGET (flow));
    break;
  }
}

/* the ring on the wallpaper in use */
static void
mark (GtkWidget *flow)
{
  gboolean own = is_from_theme ();
  g_autofree char *uri = current_uri ();
  g_autofree char *file = g_filename_from_uri (uri, NULL, NULL);
  g_autofree char *set = set_of (file);
  for (GtkWidget *c = gtk_widget_get_first_child (flow); c; c = gtk_widget_get_next_sibling (c)) {
    GtkWidget *card = gtk_flow_box_child_get_child (GTK_FLOW_BOX_CHILD (c));
    const char *path = g_object_get_data (G_OBJECT (card), "ns-path");
    const char *dark = g_object_get_data (G_OBJECT (card), "ns-dark");
    gboolean on = FALSE;
    switch (GPOINTER_TO_INT (g_object_get_data (G_OBJECT (card), "ns-kind"))) {
    case PICK_THEME:
      on = own;
      break;
    case PICK_SET:
      on = !own && !g_strcmp0 (path, set);
      break;
    case PICK_PICTURE:
      on = !own && (!g_strcmp0 (path, file) || (dark && !g_strcmp0 (dark, file)));
      break;
    default:
      break;
    }
    if (on)
      gtk_widget_add_css_class (card, "ns-picked");
    else
      gtk_widget_remove_css_class (card, "ns-picked");
  }
}

static void
changed (GSettings *s, const char *key, GtkWidget *flow)
{
  mark (flow);
}

static GtkWidget *
card_new (GtkWidget *flow, PickKind kind, const char *path, const char *title)
{
  GtkWidget *v = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
  gtk_widget_add_css_class (v, "ns-wall-card");
  g_object_set_data (G_OBJECT (v), "ns-kind", GINT_TO_POINTER (kind));
  g_object_set_data_full (G_OBJECT (v), "ns-path", g_strdup (path), g_free);
  GtkWidget *frame = gtk_overlay_new ();
  gtk_widget_set_overflow (frame, GTK_OVERFLOW_HIDDEN);
  gtk_widget_add_css_class (frame, "ns-wall-frame");
  gtk_overlay_set_child (GTK_OVERLAY (frame), ns_wallpaper_thumb (kind == PICK_FILES ? NULL : path, PICK_W, PICK_H));
  const char *icon = kind == PICK_FILES ? "list-add-symbolic" : kind == PICK_SET ? "view-paged-symbolic" : NULL;
  if (icon) {
    GtkWidget *i = gtk_image_new_from_icon_name (icon);
    if (kind == PICK_FILES) {
      gtk_image_set_pixel_size (GTK_IMAGE (i), 32);
      gtk_widget_set_halign (i, GTK_ALIGN_CENTER);
      gtk_widget_set_valign (i, GTK_ALIGN_CENTER);
    } else {
      /* the parallax badge */
      gtk_widget_set_halign (i, GTK_ALIGN_END);
      gtk_widget_set_valign (i, GTK_ALIGN_START);
      gtk_widget_add_css_class (i, "ns-wall-badge");
      gtk_widget_set_tooltip_text (i, _ ("Parallax"));
    }
    gtk_overlay_add_overlay (GTK_OVERLAY (frame), i);
  }
  gtk_box_append (GTK_BOX (v), frame);
  GtkWidget *l = gtk_label_new (title);
  gtk_widget_add_css_class (l, "ns-sub");
  gtk_label_set_ellipsize (GTK_LABEL (l), PANGO_ELLIPSIZE_END);
  gtk_box_append (GTK_BOX (v), l);
  gtk_flow_box_append (GTK_FLOW_BOX (flow), v);
  return v;
}

static void
add_sets (GtkWidget *flow)
{
  g_autoptr (GHashTable) seen = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  g_auto (GStrv) roots = set_roots ();
  for (guint r = 0; roots[r]; r++) {
    g_autoptr (GDir) d = g_dir_open (roots[r], 0, NULL);
    g_autoptr (GPtrArray) names = g_ptr_array_new_with_free_func (g_free);
    for (const char *n; d && (n = g_dir_read_name (d));)
      g_ptr_array_add (names, g_strdup (n));
    g_ptr_array_sort_values (names, (GCompareFunc) g_strcmp0);
    for (guint i = 0; i < names->len; i++) {
      const char *n = names->pdata[i];
      g_autofree char *dir = g_build_filename (roots[r], n, NULL);
      g_autofree char *json = g_build_filename (dir, "parallax.json", NULL);
      if (!g_file_test (json, G_FILE_TEST_EXISTS) || g_hash_table_contains (seen, n))
        continue;
      g_hash_table_add (seen, g_strdup (n));
      g_autofree char *title = set_title (dir);
      card_new (flow, PICK_SET, dir, title);
    }
  }
}

static gboolean
is_picture (const char *n)
{
  static const char *const ext[] = { ".jpg", ".jpeg", ".png", ".jxl", ".webp", ".svg" };
  for (guint i = 0; i < G_N_ELEMENTS (ext); i++)
    if (g_str_has_suffix (n, ext[i]))
      return TRUE;
  return FALSE;
}

static void
add_pictures (GtkWidget *flow)
{
  g_autofree char *user = g_build_filename (g_get_user_data_dir (), "backgrounds", NULL);
  const char *dirs[] = { user, "/usr/share/backgrounds/gnome", "/usr/share/backgrounds", NULL };
  for (guint d = 0; dirs[d]; d++) {
    g_autoptr (GDir) dir = g_dir_open (dirs[d], 0, NULL);
    g_autoptr (GPtrArray) names = g_ptr_array_new_with_free_func (g_free);
    for (const char *n; dir && (n = g_dir_read_name (dir));)
      if (is_picture (n) && !strstr (n, "-d."))     /* GNOME's dark variants go with their light ones */
        g_ptr_array_add (names, g_strdup (n));
    g_ptr_array_sort_values (names, (GCompareFunc) g_ascii_strcasecmp);
    for (guint i = 0; i < names->len; i++) {
      const char *n = names->pdata[i];
      g_autofree char *path = g_build_filename (dirs[d], n, NULL);
      g_autofree char *title = g_strdup (n);
      char *dot = strrchr (title, '.');
      if (dot)
        *dot = 0;
      GtkWidget *card = card_new (flow, PICK_PICTURE, path, title);
      /* "x-l.jxl" has a "x-d.jxl" for the dark style */
      const char *l = strstr (n, "-l.");
      if (l) {
        g_autofree char *dn = g_strdup (n);
        dn[l - n + 1] = 'd';
        g_autofree char *dark = g_build_filename (dirs[d], dn, NULL);
        if (g_file_test (dark, G_FILE_TEST_EXISTS))
          g_object_set_data_full (G_OBJECT (card), "ns-dark", g_steal_pointer (&dark), g_free);
      }
    }
  }
}

void
ns_page_wallpaper_picker (GtkWidget *row, gpointer data)
{
  GtkWidget *c;
  AdwNavigationPage *page = ns_page_new (_ ("Wallpaper"), &c);
  GtkWidget *g = ns_group (c, NULL);
  GtkWidget *flow = gtk_flow_box_new ();
  gtk_widget_add_css_class (flow, "ns-wall-grid");
  gtk_flow_box_set_selection_mode (GTK_FLOW_BOX (flow), GTK_SELECTION_NONE);
  gtk_flow_box_set_homogeneous (GTK_FLOW_BOX (flow), TRUE);
  gtk_flow_box_set_min_children_per_line (GTK_FLOW_BOX (flow), 3);
  gtk_flow_box_set_max_children_per_line (GTK_FLOW_BOX (flow), 3);
  gtk_flow_box_set_column_spacing (GTK_FLOW_BOX (flow), 10);
  gtk_flow_box_set_row_spacing (GTK_FLOW_BOX (flow), 12);
  gtk_flow_box_set_activate_on_single_click (GTK_FLOW_BOX (flow), TRUE);

  g_autoptr (GSettings) t = ns_settings (THEME_SCHEMA);
  g_autofree char *theme = t ? g_settings_get_string (t, "name") : NULL;
  g_autofree char *own = ns_wallpaper_theme_thumb (theme);
  GtkWidget *theme_card = card_new (flow, PICK_THEME, own, _ ("Theme's own"));
  /* a theme without a wallpaper of its own: its card stays, greyed */
  gtk_widget_set_sensitive (gtk_widget_get_parent (theme_card), own != NULL);
  add_sets (flow);
  add_pictures (flow);
  card_new (flow, PICK_FILES, NULL, _ ("Your pictures"));
  g_signal_connect (flow, "child-activated", G_CALLBACK (picked), NULL);
  ns_row_widget (g, NULL, flow);

  GSettings *bg = ns_page_settings (page, "org.gnome.desktop.background");
  GSettings *iface = ns_page_settings (page, "org.gnome.desktop.interface");
  if (bg)
    g_signal_connect_object (bg, "changed", G_CALLBACK (changed), flow, 0);
  if (iface)
    g_signal_connect_object (iface, "changed::color-scheme", G_CALLBACK (changed), flow, 0);
  mark (flow);
  ns_push (page);
}

/* ---- the row ---- */

static void
row_update (GtkWidget *row)
{
  g_autofree char *thumb = NULL;
  g_autofree char *name = current_name (&thumb);
  ns_row_set_subtitle (row, name);
  GtkWidget *pic = g_object_get_data (G_OBJECT (row), "ns-thumb");
  const char *was = g_object_get_data (G_OBJECT (row), "ns-thumb-path");
  if (g_strcmp0 (was, thumb)) {
    g_object_set_data_full (G_OBJECT (row), "ns-thumb-path", g_strdup (thumb), g_free);
    thumb_load (pic, thumb);
  }
}

static void
row_changed (GSettings *s, const char *key, GtkWidget *row)
{
  row_update (row);
}

GtkWidget *
ns_wallpaper_row (GtkWidget *group)
{
  GtkWidget *row = ns_row (group, NULL, NULL, _ ("Wallpaper"), NULL);
  GtkWidget *pic = ns_wallpaper_thumb (NULL, 40, 72);
  gtk_widget_add_css_class (pic, "ns-wall-mini");
  gtk_widget_set_valign (pic, GTK_ALIGN_CENTER);
  gtk_box_prepend (GTK_BOX (g_object_get_data (G_OBJECT (row), "ns-box")), pic);
  g_object_set_data (G_OBJECT (row), "ns-thumb", pic);
  ns_row_on_activate (row, ns_page_wallpaper_picker, NULL);
  const char *const schemas[] = { "org.gnome.desktop.background", "org.gnome.desktop.interface", THEME_SCHEMA };
  for (guint i = 0; i < G_N_ELEMENTS (schemas); i++) {
    GSettings *s = ns_settings (schemas[i]);
    if (!s)
      continue;
    g_signal_connect_object (s, "changed", G_CALLBACK (row_changed), row, 0);
    g_object_set_data_full (G_OBJECT (row), schemas[i], s, g_object_unref);
  }
  row_update (row);
  return row;
}
