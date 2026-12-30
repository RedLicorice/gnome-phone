/* neo-style: the colours, the font and the stylesheet every libneo app shares.
 *
 * Call neo_init () once, from the application's startup, before building a window. Give each window the "neo"
 * CSS class (neo_window_new does). Widgets that draw themselves take their colours from neo_color (); everything
 * styled with CSS uses the same palette under the names @neo_primary, @neo_on_surface, and so on. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* The Material 3 colour roles; the values are the look's in force. */
typedef enum {
  NEO_PRIMARY,
  NEO_ON_PRIMARY,
  NEO_PRIMARY_CONTAINER,
  NEO_ON_PRIMARY_CONTAINER,
  NEO_INVERSE_PRIMARY,
  NEO_SECONDARY,
  NEO_ON_SECONDARY,
  NEO_SECONDARY_CONTAINER,
  NEO_ON_SECONDARY_CONTAINER,
  NEO_TERTIARY,
  NEO_ON_TERTIARY,
  NEO_TERTIARY_CONTAINER,
  NEO_ON_TERTIARY_CONTAINER,
  NEO_ERROR,
  NEO_ERROR_CONTAINER,
  NEO_SURFACE,
  NEO_SURFACE_CONTAINER_LOWEST,
  NEO_SURFACE_CONTAINER_LOW,
  NEO_SURFACE_CONTAINER,
  NEO_SURFACE_CONTAINER_HIGH,
  NEO_SURFACE_CONTAINER_HIGHEST,
  NEO_SURFACE_BRIGHT,
  NEO_ON_SURFACE,
  NEO_ON_SURFACE_VARIANT,
  NEO_OUTLINE,
  NEO_OUTLINE_VARIANT,
  NEO_INVERSE_SURFACE,
  NEO_WHITE,
  NEO_N_COLORS
} NeoColor;

/* Loads the stylesheet (with the palette) for the whole display. Safe to call more than once. */
void    neo_init        (void);

/* Whether the optional Renaissance theme (setting de.yesman.GnomePhone.Theme name) is in force. It follows the setting
 * live: the CSS reloads, drawn widgets recolour on their next draw. */
gboolean neo_theme_is_renaissance (void);
/* The accent as a fill, white on it (@neo_accent): the main button of the stock look. As text it is NEO_PRIMARY. */
GdkRGBA neo_accent_fill (void);
/* Whether the stock look (any other name: 'default') is in force: Neo Settings' own colours, light or dark with the
 * system style. */
gboolean neo_theme_is_stock (void);
/* Whether a glass look (name 'glass', the default: the cockpit's «Vetro»; or 'amoled', «AMOLED nero») is in force;
 * it follows the setting live. */
gboolean neo_theme_is_glass (void);
/* The glass look's gold glass (the owner's recipe, 2026-12-13) in `rect`, `t` from 0 (off: a faint glass, white 5 % with a
 * 9 % stroke, AMOLED 15 %) to 1 (on: a 170° gold gradient, a gold stroke, a white top highlight and a faint gold glow, inside and
 * out); in between the two blend. For what libneo draws itself: switches, the main button. */
void neo_glass_append (GtkSnapshot *snapshot, const GskRoundedRect *rect, float t);
/* The look in force: "glass" or "amoled" (whatever the system style); a Renaissance look, "marble" or "sea" (day),
 * "forest" or "plum" (night); or the stock look, "stock-day" or "stock-night". Never NULL. Day and night follow
 * org.gnome.desktop.interface color-scheme (which Renaissance look each is: the Theme setting's day-look and
 * night-look), live, like the colours (tools/theme/palette.json via the generated neo-looks.h; neo-looks-stock.h).
 * Every neo window carries the classes neo-look-day or neo-look-night, neo-look-<id>, and its family's: neo-stock,
 * neo-glass or neo-ren. */
const char *neo_theme_look (void);
/* Called when the look changes (the theme setting, the system style, a font): for the widgets that draw with colours
 * of their own instead of CSS, which work their colours out again and redraw. A handler lives as long as the app. */
void    neo_on_look_changed (void (*cb) (gpointer), gpointer data);
/* Whether the look in force is a light one (marble, sea, stock-day). */
gboolean neo_theme_is_day (void);
/* A colour an app draws of its own, in the look, as gen_app_overrides.py maps the apps' CSS. A fill: a dark one shows the window's look (transparent), a lighter one is the look's pane, teal is gold
 * glass, other hues tinted glass. See neo-pressable fills. */
GdkRGBA  neo_theme_map_rgba (const GdkRGBA *color);
/* the same for text and glyphs: the look's ink, silver for a mid grey, teal the gold accent */
GdkRGBA  neo_theme_map_ink  (const GdkRGBA *color);
/* the same for lines (a grid, a separator): the look's stroke */
GdkRGBA  neo_theme_map_line (const GdkRGBA *color);

/* Each theme's fonts (owner 2026-12-14; setting de.yesman.GnomePhone.Theme fonts): per theme (a value of the setting
 * name) a chain per role, "display", "body" or "mono"; "" is the stock face. libneo's sheet uses the theme in force's,
 * in every look. `theme` is a GSettings of that schema. */
/* the chain in force: the owner's, else the theme's own */
char    *neo_theme_font         (GSettings *theme, const char *theme_name, const char *role);
/* the theme's own chain (the setting's default) */
char    *neo_theme_font_default (GSettings *theme, const char *theme_name, const char *role);
/* sets the owner's chain; the theme's own (or NULL) drops the role back to it */
void     neo_theme_font_set     (GSettings *theme, const char *theme_name, const char *role, const char *chain);
/* whether the owner changed any of the theme's fonts */
gboolean neo_theme_fonts_custom (GSettings *theme, const char *theme_name);
/* the theme's own fonts again */
void     neo_theme_fonts_reset  (GSettings *theme, const char *theme_name);
/* moves the one Renaissance set of before (keys font-display, font-body, font-mono) into fonts; neo_init does it */
void     neo_theme_fonts_migrate (GSettings *theme);
/* the first family of `chain` that is installed, or NULL */
char    *neo_font_first_installed (const char *chain);
/* `chain` as a CSS font-family list (quoted families), then `fallback` */
char    *neo_font_css_families  (const char *chain, const char *fallback);

GdkRGBA neo_color       (NeoColor color);
GdkRGBA neo_color_alpha (NeoColor color, float alpha);
/* a + (b - a) * t, per channel: the colour blends Android's animators do (ArgbEvaluator, blendARGB) */
GdkRGBA neo_rgba_mix    (const GdkRGBA *a, const GdkRGBA *b, float t);

/* A window with the "neo" class, its content on a root overlay that dialogs and snackbars can cover
 * (neo_window_get_overlay). With NEO_SHOT=file.png set, it renders itself to that file once it shows and on each
 * SIGUSR1: a picture of the UI for testing, made offscreen, so it works behind the lock screen too. */
GtkWidget  *neo_window_new         (GtkApplication *app);
/* The theme look's language (neo-look.css, with the look's colours and fonts) as one stylesheet, for a window libneo does
 * not style (Neo Settings: its AdwApplicationWindow). Free it. */
char       *neo_look_css           (void);
/* the look's window classes (neo-stock, neo-glass or neo-ren, neo-look-<id>, neo-look-day|night) on such a window, again after a
 * theme change */
void        neo_window_mark_look   (GtkWidget *window);
void        neo_window_set_content (GtkWindow *window, GtkWidget *content);
/* the same overlay for a window that is no neo_window_new (an AdwApplicationWindow, which takes its content its own
 * way): `content` inside it, returned for the caller to set as the window's content */
GtkWidget  *neo_overlay_new        (GtkWindow *window, GtkWidget *content);
/* the root overlay of the window `widget` is in, or NULL */
GtkOverlay *neo_window_get_overlay (GtkWidget *widget);

/* What floats over a window (a menu, a dialog) takes the focus and gives it back: `focus`, a weak pointer of its own, keeps
 * what has it now; restore hands it back if it is still in `over`. Else GTK gives it to the window's first field, and the
 * keyboard comes up. */
void    neo_focus_save    (GtkWidget *widget, GtkWidget **focus);
void    neo_focus_restore (GtkWidget *over, GtkWidget **focus);

/* Device pixels per dp for `widget`: its scale factor on the phone, or NEO_SHOT_SCALE on a test display at scale 1,
 * so that what Android does in whole pixels (sizes, guidelines, centring) comes out the same in the test's picture */
int     neo_device_scale (GtkWidget *widget);

/* Android's includeFontPadding (on by default in every TextView): the line is as tall as the font's bounding box
 * (Roboto's yMax 2163 and yMin -555 of 2048 units) rather than its ascent and descent (1900, -500), so a text view
 * stands 0.128 of the text size taller above the text and 0.027 below it than a GtkLabel does. This adds those
 * margins to a label whose text is `size` px, for layouts measured against Android, and pins the text right under
 * the top one (yalign 0), where Android draws it. Centre such a label in its row with valign, as Android centres
 * the text view, not with yalign: GtkLabel rounds a centred line down to the whole pixel above, up to 1 dp too high. */
void    neo_label_set_font_padding (GtkWidget *label, double size);

/* A symbolic icon from the icon theme, drawn at `size` dp in `color` (an Android icon with its tint) */
void    neo_snapshot_icon (GtkSnapshot *snapshot, GtkWidget *widget, const char *icon_name, double x, double y,
                           double size, const GdkRGBA *color);


/* Text drawn in C: `layout` (gtk_widget_create_pango_layout) in the theme's own body face, at `size` px and `weight`.
 * Never name a family: the owner picks each theme's fonts. */
void     neo_layout_set_font (PangoLayout *layout, double size, int weight);
/* `size` px at the owner's font size (Settings › Display): what is read as text passes it to neo_layout_set_font; what
 * has to fit a shape (a letter in a disc, a dialpad's digit) does not. */
double   neo_text_size       (PangoLayout *layout, double size);

/* A row's round badge (neo-look.css's .neo-badge) drawn in C, an avatar's say: its disc in `disc` for the tint `color`,
 * and the colour its glyph or letter takes on it (white on the coloured disc of the stock look, the tint on the quiet
 * disc of the others) */
GdkRGBA  neo_badge_append (GtkSnapshot *snapshot, const GskRoundedRect *disc, const GdkRGBA *color);
/* A round toggle or key drawn in C (Mute in a call): a quiet disc when off, what the look shows for "on" when on; returns
 * the colour its glyph takes on it */
GdkRGBA  neo_toggle_append (GtkSnapshot *snapshot, const GskRoundedRect *shape, gboolean on);
/* the look's ink for a colour an app gives a row's glyph or letter (neo-look.css's .neo-tint-*: blue to the accent, teal
 * to gold, green to the ok green, orange to the tertiary, red to the error, grey to silver) */
GdkRGBA  neo_theme_tint   (const GdkRGBA *color);
/* the tint a person or a thing without one of its own takes ("blue", "green" ...; "grey" without a key): the same key has
 * the same tint in every app. Pass a contact's name, so that a face is the same colour in Phone, Contacts, Messaging. */
const char *neo_tint_name  (const char *key);
/* a tint by its name, for neo_badge_append */
GdkRGBA     neo_tint_color (const char *name);

/* A card of the shared look language (neo-look.css's .neo-card) in `card`, for a list that draws its own rows.
 * neo_card_radius: its corners; NEO_CARD_MARGIN: its distance from the window's sides */
#define  NEO_CARD_MARGIN 14
void     neo_card_append  (GtkSnapshot *snapshot, const GskRoundedRect *card);
float    neo_card_radius  (void);
/* one row's slice of such a card, `rect` being the row: `first` and `last` round its top and its foot, `line_start` > 0
 * draws the inset line over every other row, that far in (78 beside a badge, 20 without). What is drawn next is clipped to
 * the slice: gtk_snapshot_pop ends it. */
void     neo_card_push_slice (GtkSnapshot *snapshot, const graphene_rect_t *rect, gboolean first, gboolean last,
                              float line_start);

G_END_DECLS
