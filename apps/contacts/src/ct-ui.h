/* Small pieces every Contacts screen uses, over libneo's (neo-parts.h): a named icon button, a label, the counts, and
 * handing a tel:, sms:, mailto: or web address to the app that takes it. */
#pragma once

#include "ct-constants.h"
#include "ct-store.h"
#include "text.h"

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* A bar's or a row's icon button (neo_icon_button_new) with its @name for assistive technology. "Back" is the name the
 * shell's back gesture presses (extension/a11y.js). */
GtkWidget *ct_icon_button (const char *icon_name, const char *name);

/* a GtkLabel in a CSS text style, from its start, ending in an ellipsis */
GtkWidget *ct_label       (const char *text, const char *css_class);

/* whether an app takes @scheme ("tel", "sms", "mailto", "geo", "sip"); an action nothing could take is not shown */
gboolean   ct_can_open_scheme (const char *scheme);
/* hands @uri to its app; FALSE (and a toast from the caller) when none takes it */
gboolean   ct_open_uri (GtkWidget *widget, const char *uri);

/* text into the clipboard (QuickContact's long press: "Copy to clipboard") */
void       ct_copy_text (GtkWidget *widget, const char *text);

/* Settings' choices (§10.6): "Name format" is the order names show in, "Sort by" the order the list is in */
CtNameOrder ct_display_order (GSettings *settings);
CtNameOrder ct_sort_order    (GSettings *settings);
/* "Contacts to display": whether the contacts of @book_uid are in the list (all, or the books Customize kept) */
gboolean    ct_book_shown    (GSettings *settings, const char *book_uid);
/* the contacts the list is for: those "Contacts to display" keeps (CtEntry, owned) */
GPtrArray  *ct_shown_entries (CtStore *store, GSettings *settings);
/* ICU's {count, plural, =1 {# contact} other {# contacts}} for the two forms the app has */
char       *ct_contacts_count (guint count, const char *account);

/* The busy line of anything that is not instant (enrolling a voice, merging, creating a notebook): a spinner and
 * what is being done, hidden until ct_busy_start. After @slow_s seconds the line becomes @slow ("{s}" is the seconds so
 * far), so a long wait says it is still going. Starting it again with the same @what keeps the clock. The texts are
 * the caller's (data). */
GtkWidget *ct_busy_new    (void);
void       ct_busy_start  (GtkWidget *busy, const char *what, const char *slow, guint slow_s);
void       ct_busy_stop   (GtkWidget *busy);
gboolean   ct_busy_active (GtkWidget *busy);

G_END_DECLS
