/* Neo Settings' building blocks, One UI style: pages with a large title, groups as rounded cards, rows with a
 * coloured round icon, a title and a "this • that" subtitle. */
#pragma once

#include <adwaita.h>

typedef void (*NsActivate) (GtkWidget *row, gpointer data);

/* the app's navigation, the page pane's (main.c: beside the menu, or over it): pages are pushed onto it */
void       ns_ui_init (AdwNavigationView *nav);
void       ns_push (AdwNavigationPage *page);
/* runs `cb` (a menu entry's page) with the page it pushes made the first of the navigation, the pages there before
 * gone; TRUE when it pushed one */
gboolean   ns_open_root (NsActivate cb, GtkWidget *row, gpointer data);

/* a sub page: back arrow and the title in the bar, `content` is the column to add groups to */
AdwNavigationPage *ns_page_new (const char *title, GtkWidget **content);

/* a page that is one long list (a GtkListBox of .ns-li rows, or a GtkListView): the list scrolls */
AdwNavigationPage *ns_page_new_list (const char *title, GtkWidget *list);
/* the title again once the data arrives: the big one on the page and the bar's */
void       ns_page_set_title (AdwNavigationPage *page, const char *title);

/* `child` scrolled the way the launcher's app drawer and the shade scroll (libspongy: Android's fling and stretch at
 * the ends), or in a GtkScrolledWindow where libspongy is not installed */
GtkWidget *ns_scroller_new (GtkWidget *child);

/* a card of rows, inset lines between them; `title` (or NULL) goes above it, small and dim */
GtkWidget *ns_group (GtkWidget *content, const char *title);
/* `icon` NULL: no icon; `color` one of blue, violet, purple, green, lime, orange, red, pink, yellow, grey */
GtkWidget *ns_row (GtkWidget *group, const char *icon, const char *color, const char *title, const char *subtitle);
void       ns_row_on_activate (GtkWidget *row, NsActivate cb, gpointer data);
void       ns_row_suffix (GtkWidget *row, GtkWidget *suffix);
void       ns_row_set_subtitle (GtkWidget *row, const char *subtitle);
const char *ns_row_get_subtitle (GtkWidget *row);
GtkWidget *ns_row_switch (GtkWidget *group, const char *title, const char *subtitle, GSettings *s, const char *key);
/* a row of its own widget (a slider, a grid) under an optional title */
GtkWidget *ns_row_widget (GtkWidget *group, const char *title, GtkWidget *child);
/* an integer key as a −/+ stepper */
GtkWidget *ns_row_spin (GtkWidget *group, const char *title, GSettings *s, const char *key, int lo, int hi);
/* a string key from a fixed list: a row that shows the choice and opens a picker page; the labels are shown through
 * gettext, so a static table holds N_() texts (a label that is no msgid, such as a theme's own name, shows as it is) */
GtkWidget *ns_row_choice (GtkWidget *group, const char *title, GSettings *s, const char *key,
                          const char *const *values, const char *const *labels);

/* the same for a font family (or a chain) that get returns and set stores (data is theirs); values and labels
 * (transfer full) belong to the row then. The row and every entry
 * of the picker show a sample in that font */
typedef char *(*NsChoiceGet) (gpointer data);
typedef void  (*NsChoiceSet) (const char *value, gpointer data);
GtkWidget *ns_row_choice_font (GtkWidget *group, const char *title, NsChoiceGet get, NsChoiceSet set, gpointer data,
                               char **values, char **labels);
/* shows a choice row's value again (it changed elsewhere) */
void       ns_row_choice_refresh (GtkWidget *row);

/* a switch row with an icon, for a switch the caller drives (ns_switch_quiet sets it without its handler acting) */
GtkWidget *ns_row_toggle (GtkWidget *group, const char *icon, const char *color, const char *title,
                          const char *subtitle);
void       ns_switch_quiet (GtkWidget *sw, gboolean on);
gboolean   ns_switch_syncing (GtkWidget *sw);
/* the row's switch (of ns_row_switch, ns_row_toggle) */
GtkWidget *ns_row_get_switch (GtkWidget *row);
/* one flag of a flags key (or one member of a string list) as a switch */
GtkWidget *ns_row_flag (GtkWidget *group, const char *title, const char *subtitle, GSettings *s, const char *key,
                        const char *flag);
/* a row with an app's own icon in place of the round one */
GtkWidget *ns_row_app (GtkWidget *group, GAppInfo *app, const char *subtitle);
/* a value: the title with the value under it, not tappable */
GtkWidget *ns_row_info (GtkWidget *group, const char *title, const char *value);
/* an action in a card: the title alone, in the accent colour (red when `destructive`) */
GtkWidget *ns_row_button (GtkWidget *group, const char *title, gboolean destructive, NsActivate cb, gpointer data);
/* a slider from `lo` to `hi` with an icon in front; the GtkScale is returned in `scale` */
GtkWidget *ns_row_scale (GtkWidget *group, const char *title, const char *icon, double lo, double hi, double step,
                         GtkWidget **scale);
/* a choice by position: a row that shows labels[selected] and opens a picker page (the labels are copied, and
 * shown through gettext like ns_row_choice's); `picked` gets the position */
typedef void (*NsPicked) (GtkWidget *row, guint index, gpointer data);
GtkWidget *ns_row_pick (GtkWidget *group, const char *title, const char *const *labels, guint selected,
                        NsPicked picked, gpointer data);
void       ns_row_pick_select (GtkWidget *row, guint selected);
guint      ns_row_pick_selected (GtkWidget *row);
/* cards at the top of the picker page, above the choices: `header` adds them to the page's column at each opening */
typedef void (*NsPickHeader) (GtkWidget *content, gpointer data);
void       ns_row_pick_set_header (GtkWidget *row, NsPickHeader header, gpointer data);
/* the choices that cannot be picked: reasons[i] (one per label) non-empty greys choice i out with the reason under
 * it; NULL or "" leaves it pickable (the reasons are copied) */
void       ns_row_pick_set_reasons (GtkWidget *row, const char *const *reasons);
/* a string or integer key, typed in a dialog */
GtkWidget *ns_row_entry (GtkWidget *group, const char *title, GSettings *s, const char *key);

typedef void (*NsEntered) (const char *text, gpointer data);
/* a form field the caller keeps: the row's own text field, typed into at once (hidden, with an eye, when `secret`;
 * "Not set" when empty); `changed` (or NULL) gets the value kept on Enter or when the field is left */
GtkWidget  *ns_row_value (GtkWidget *group, const char *title, const char *value, gboolean secret,
                          NsEntered changed, gpointer data);
const char *ns_row_value_get (GtkWidget *row);
void        ns_row_value_set (GtkWidget *row, const char *value);
/* what the on-screen keyboard shows for the field: GTK_INPUT_PURPOSE_PIN, the number pad */
void        ns_row_value_set_purpose (GtkWidget *row, GtkInputPurpose purpose);

/* a dim line of text below the cards so far */
GtkWidget *ns_note (GtkWidget *content, const char *text);
/* removes a card's rows (a list that is rebuilt); shows or hides a card with its title */
void       ns_group_clear (GtkWidget *group);
void       ns_group_set_visible (GtkWidget *group, gboolean visible);

/* Feedback for anything that is not instant and runs in the background. One card, hidden until ns_busy_start: a
 * spinner and one line saying what is being done; after `slow_s` seconds the card also says "still going" with the
 * seconds and offers the Cancel and Retry rows that were given. Every text is the caller's (data). Starting it again
 * while it runs keeps the clock, so a page may call it on every poll. */
typedef struct _NsBusy NsBusy;
typedef void (*NsBusyFn) (gpointer data);
typedef struct {
  const char *what;           /* "Asking the channel for a code…" */
  const char *slow;           /* printf format with one %u, the seconds: "Still going… %u s" */
  const char *cancel;         /* label of the Cancel row, or NULL for none */
  const char *retry;          /* label of the Retry row, or NULL for none */
  guint       slow_s;         /* seconds before the "still going" line and the rows appear */
  NsBusyFn    on_cancel;
  NsBusyFn    on_retry;
  gpointer    data;
} NsBusyText;
/* the card is added to `content` (it lives and dies with it) */
NsBusy    *ns_busy_new (GtkWidget *content);
void       ns_busy_start (NsBusy *b, const NsBusyText *t);
/* the clock starts over and the rows go away: the action was asked again */
void       ns_busy_restart (NsBusy *b);
void       ns_busy_stop (NsBusy *b);
gboolean   ns_busy_active (NsBusy *b);

/* dialogs over `parent`'s window. ns_ask: a line of text, `done` gets it, or NULL when cancelled */
void       ns_ask (GtkWidget *parent, const char *heading, const char *body, const char *initial, gboolean secret,
                   const char *ok, NsEntered done, gpointer data);
typedef void (*NsAnswered) (gboolean yes, gpointer data);
AdwDialog *ns_confirm (GtkWidget *parent, const char *heading, const char *body, const char *yes,
                       gboolean destructive, NsAnswered done, gpointer data);

/* how the app tells what happened: never a label inside the page. ns_error: a popup over `parent`'s window (body may
 * be NULL); ns_toast: a short message over the window that goes by itself (a success, "saved") */
void       ns_error (GtkWidget *parent, const char *heading, const char *body);
void       ns_toast (const char *text);
/* an action that failed: ns_error with `err` as the body, or only a toast when `err` says the owner refused it
 * (did not approve, refused, cancelled): he said no himself */
void       ns_fail (GtkWidget *parent, const char *heading, const char *err);
/* the window's toast overlay (main.c sets it once) */
void       ns_ui_set_toasts (AdwToastOverlay *overlay);

/* a page whose lists follow a service: ns_later (page) fills it again 250 ms after the last call */
typedef void (*NsFill) (AdwNavigationPage *page);
void       ns_later_init (AdwNavigationPage *page, NsFill fill);
void       ns_later (AdwNavigationPage *page);

void       ns_spawn (const char *const *argv);
/* a settings schema if it is installed, else NULL */
GSettings *ns_settings (const char *schema);
/* a slider a finger scrolling the page cannot change: only a deliberate sideways drag moves it (slider-slop-px) */
void       ns_scale_guard (GtkWidget *scale);
gboolean   ns_settings_exists (const char *schema);
/* the same, owned by the page (freed with it) */
GSettings *ns_page_settings (AdwNavigationPage *page, const char *schema);
/* whether the installed schema has `key` (an older one may not) */
gboolean   ns_has_key (GSettings *s, const char *key);
/* where the kernel lists the panel's DSI devices */
#define NS_DSI_DEVICES "/sys/bus/mipi-dsi/devices"
/* whether the panel is an OLED (it has the low power mode `lpm`) rather than an LCD */
gboolean   ns_panel_is_oled (void);
/* an app id as GSettings paths take it (GNOME Settings', feedbackd's and phoc's way): no .desktop, lower case,
 * anything but letters, digits and '-' made '-' */
char      *ns_munge_app_id (const char *id);
/* a texture of a pixbuf (gdk_texture_new_for_pixbuf is deprecated); any thread */
GdkTexture *ns_texture_for_pixbuf (GdkPixbuf *pb);
/* a QR code of `text`, dark on light whatever the theme (libqrencode, opened at run time; ns-ssh.c), or NULL when
 * libqrencode is not installed or the text does not fit; the caller sizes it */
GtkWidget *ns_qr_new (const char *text);
/* the first line a program prints, or NULL */
char      *ns_run_line (const char *const *argv);
