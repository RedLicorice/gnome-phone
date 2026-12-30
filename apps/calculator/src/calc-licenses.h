/* calc-licenses: the page "Open source licenses", from ExactCalculator's assets/licenses.html (its one heading, the
 * files it is about and the notice). `back` (button, data) is its Back button's. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

GtkWidget *calc_licenses_new (GCallback back, gpointer data);

G_END_DECLS
