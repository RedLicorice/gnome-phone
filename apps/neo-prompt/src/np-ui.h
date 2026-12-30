/* Neo Prompt's small helpers: a page of cards, a text's scroller, the fixed-width face, a path to show. Its rows, cards,
 * bars and empty pages are libneo's (neo-parts.h). */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define NP_TEXT_MARGIN 22        /* a text's sides, where a page's title starts */

/* a scrolled column of cards (.neo-column); `column` gets it */
GtkWidget  *np_column       (GtkWidget **column);
/* a text view in its scroller */
GtkWidget  *np_text_scroller (GtkWidget *view);
/* the theme's face for data and code, for `view` (a GtkTextTag names a family: np_mono_family) */
void        np_set_mono     (GtkWidget *view, gboolean mono);
char       *np_mono_family  (GtkWidget *mono);
void        np_set_name     (GtkWidget *widget, const char *name);
/* a path with the home directory as ~ (one shared buffer) */
const char *np_short_path   (const char *path);

G_END_DECLS
