/* ns-look: the looks of Neo Settings: the glass looks, glass (the default) and amoled
 * (the window carries ns-glass and ns-look-<id>), and the Renaissance look in its four variants (Marble, Sea
 * by day; Forest, Plum by night).
 *
 * The look in force is the one libneo works out: a glass look while the Theme setting name (de.yesman.GnomePhone.Theme) is
 * 'glass' or 'amoled'; none while it is 'default'; for 'renaissance' the night-look when org.gnome.desktop.interface color-scheme is prefer-dark, the
 * day-look when it is not. It follows all of them live: the window carries ns-ren (any look), ns-look-day or
 * ns-look-night, and ns-look-<id>; the tokens style.css names (@ns_gold, @ns_card_a ..., generated from
 * tools/theme/palette.json into looks/ns-look-<id>.css by tools/theme/gen_looks.py) are swapped by reloading the one
 * stylesheet with the look's sheet in front of it; and the rows' icons switch between the icon theme's and the look's
 * bare-glyph pack. */
#pragma once

#include <gtk/gtk.h>

/* Loads style.css (with the tokens) for the display and puts the look's classes and the dark class (ns-dark, the system
 * style) on `win`; they follow the settings.
 * Call once, from the window's creation. */
void        ns_look_init (GtkWidget *win);
/* "glass", "amoled", "marble", "sea", "forest" or "plum", NULL in the stock look */
const char *ns_look (void);
gboolean    ns_look_is_day (void);
/* the look a theme (a Theme setting name) shows now, as ns_look () names it; NULL for the stock theme */
const char *ns_look_of_theme (const char *name);
/* whether the theme is a glass one (always dark, gold accent) */
gboolean    ns_look_theme_is_glass (const char *name);
/* a colour token (@define-color name) of a look's sheet, e.g. ns_gold, or NULL */
char       *ns_look_token (const char *look_id, const char *token);
/* Makes `image` show the icon `icon_name`: from the icon theme, or, while a Renaissance look is in force and its glyph
 * pack (neo-launcher/iconpacks/renaissance-glyph-day or -night, found through the data dirs like the launcher does)
 * has <icon_name>.png, that bare glyph. The image keeps following the look until it is destroyed. */
void        ns_look_set_icon (GtkImage *image, const char *icon_name);
