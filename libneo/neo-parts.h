/* neo-parts: the pieces of a page in the Neo look language, built once for every app (the rules: Minerva's
 * docs/theme.md; the style: neo-look.css). Neo Settings builds its pages with the same ones.
 *
 *   GtkWidget *content, *page = neo_page_new (_("Settings"), G_CALLBACK (on_back), self, &content);
 *   GtkWidget *group = neo_group_new (content, _("Sounds"));
 *   GtkWidget *row = neo_row_new (group, "bell-symbolic", "orange", _("Ringtone"), "Oxygen");
 *   neo_row_on_activate (row, on_ringtone, self);
 *
 * Every text may be long (Italian, large text): titles and rows wrap or end in an ellipsis, nothing widens the page. */
#pragma once

#include "neo-dialog.h"

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* ---- the bar ---- */

/* A page's bar, 56 px: `title` in it, big for an app's main page (`main_page`), the size of a bar's title else. It is a
 * GtkBox (.neo-header): append the buttons (neo_icon_button_new) to put them at its end, prepend one for its start.
 * neo_header_get_title: the label. */
GtkWidget *neo_header_new       (const char *title, gboolean main_page);
GtkWidget *neo_header_get_title (GtkWidget *header);
/* prepends the Back button: `clicked` (button, data). Its name is what the shell's back gesture presses. */
GtkWidget *neo_header_add_back  (GtkWidget *header, GCallback clicked, gpointer data);

/* ---- a page of cards ---- */

/* A page laid over another (opaque): the bar with Back, and a scrolled column whose title is big over its first card and
 * fades into the bar's as the page scrolls. `content` gets the column (a vertical GtkBox). neo_page_get_header: its bar,
 * for more buttons. */
GtkWidget *neo_page_new         (const char *title, GCallback back, gpointer data, GtkWidget **content);
GtkWidget *neo_page_get_header  (GtkWidget *page);
void       neo_page_set_title   (GtkWidget *page, const char *title);
/* The scroll view of such a page alone, for a window with a bar of its own (Neo Settings): `child` under the big title;
 * `small`, the bar's label, fades in once the big one is under the bar. neo_title_scroller_set_title changes both. */
GtkWidget *neo_title_scroller_new       (const char *title, GtkWidget *small, GtkWidget *child);
void       neo_title_scroller_set_title (GtkWidget *scroller, const char *title);

/* ---- cards of rows ---- */

typedef void (*NeoRowActivate) (GtkWidget *row, gpointer data);

/* a card of rows (a GtkListBox: a list to assistive technology) appended to `content` (or to nothing, NULL), under a
 * heading when `title` is given; inset lines between the rows. neo_group_get_title: the heading, or NULL */
GtkWidget *neo_group_new        (GtkWidget *content, const char *title);
GtkWidget *neo_group_get_title  (GtkWidget *group);
/* A row: a round badge with `icon` in the tint `color` ("blue", "green", "orange", "red", "yellow", "purple", "grey" ...;
 * NULL icon: no badge), the title and the line under it (NULL: none). It takes no taps until neo_row_on_activate. */
GtkWidget *neo_row_new          (GtkWidget *group, const char *icon, const char *color, const char *title, const char *sub);
void       neo_row_on_activate  (GtkWidget *row, NeoRowActivate activate, gpointer data);
/* something at the row's end: a value, a switch, a 48 px button */
void       neo_row_add_suffix   (GtkWidget *row, GtkWidget *suffix);
void       neo_row_set_sub      (GtkWidget *row, const char *sub);
/* its parts: the box they are all in, the badge (or NULL), the two labels */
GtkWidget *neo_row_get_box      (GtkWidget *row);
GtkWidget *neo_row_get_badge    (GtkWidget *row);
GtkWidget *neo_row_get_title    (GtkWidget *row);
GtkWidget *neo_row_get_sub      (GtkWidget *row);
/* a row with a NeoSwitch-like GtkSwitch at its end, which a tap anywhere on the row turns; returns the switch */
GtkWidget *neo_row_new_switch   (GtkWidget *group, const char *title, const char *sub, gboolean active, GtkWidget **row);

/* a widget of the row's own (a face, 40 px) where the badge goes; the line over the row starts past it */
void       neo_row_set_leading  (GtkWidget *row, GtkWidget *leading);
/* one of a closed set: a check in the accent at the end of the one chosen. neo_row_choose moves it to `row` */
GtkWidget *neo_row_new_choice   (GtkWidget *group, const char *title, gboolean checked);
void       neo_row_choose       (GtkWidget *row);
/* A row of the week's days, round toggles with their letters (an alarm's days, a weekly event's). neo_days_set: from the
 * weekday `first` on, `days` those that are on (bit 0 Monday … bit 6 Sunday, as `first`). `changed` is called with the
 * new ones after a tap. */
typedef void (*NeoDaysChanged) (GtkWidget *row, guint days, gpointer data);
GtkWidget *neo_days_new         (GtkWidget *group, NeoDaysChanged changed, gpointer data);
void       neo_days_set         (GtkWidget *row, int first, guint days);
/* a round badge alone: a 20 px glyph in a 40 px disc */
GtkWidget *neo_badge_new        (const char *icon, const char *color);
/* a heading over something that is no group */
GtkWidget *neo_group_title_new  (const char *title);

/* a list of rows as a dialog's content, edge to edge in its card; it scrolls once it is taller than the window has room for.
 * Rows are appended to it as to a group. */
GtkWidget *neo_dialog_add_list  (NeoDialog *dialog);

/* ---- buttons ---- */

/* A pill button in words, sentence case; `main_action`: the page's one main action (the accent) */
GtkWidget *neo_button_new       (const char *label, gboolean main_action);
/* A page's main button, floating over its bottom end corner, the same in every app: 56 px, 16 px in; `name` for
 * assistive technology. Put it in a GtkOverlay over the page. Under a list it needs NEO_MAIN_BUTTON_SPACE at its end. */
#define    NEO_MAIN_BUTTON_SPACE 88
GtkWidget *neo_main_button_new  (const char *icon, const char *name);

/* ---- a search ---- */

/* The search over a page's bar: a pill of a field with Back at its start and, while it holds something, a ✕ that empties
 * it. `entry` gets its GtkText (`hint` is its placeholder and its name): connect to "changed". Put it in place of the
 * page's bar while one searches. */
GtkWidget *neo_search_new       (const char *hint, GCallback back, gpointer data, GtkWidget **entry);

/* ---- an empty page ---- */

/* `text` (a short sentence) under a big quiet badge, in the middle of the page, with a button when `action` is given */
GtkWidget *neo_empty_new        (const char *icon, const char *text, const char *action, GCallback clicked, gpointer data);

/* ---- a person's or a thing's face ---- */

/* The avatar every app draws: `photo` cropped to the disc, else a badge in the tint of `name` (or of `key`, a number say,
 * without one) with its first letter, or the person glyph `icon` when it starts with none. */
void       neo_avatar_append    (GtkSnapshot *snapshot, GtkWidget *widget, double cx, double cy, double diameter,
                                 const char *key, const char *name, const char *icon, GdkTexture *photo);

/* A long list's fast scroller, in the margin of its card at the end of `widget`: the thumb at `top`, and while it is `held`
 * the bubble with the section it is at (`section`, laid out by neo_layout_set_font at 44 px; NULL: none) */
#define    NEO_FAST_SCROLLER_THUMB 32
void       neo_fast_scroller_append (GtkSnapshot *snapshot, GtkWidget *widget, double top, gboolean held, PangoLayout *section);
/* A mark of selection a list draws at the end of its rows, 24 px: a quiet disc, or what the look shows for "on" with a
 * check in it */
void       neo_check_append     (GtkSnapshot *snapshot, GtkWidget *widget, double cx, double cy, gboolean checked);

G_END_DECLS
