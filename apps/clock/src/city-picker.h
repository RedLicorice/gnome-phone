/* CityPicker: the page the Clock tab's "+" opens to choose its cities.
 *
 * Every city, each with its section's letter, the time there now and a mark. The ones chosen when the page opened come
 * first, in a card of their own, by name; the rest follow by name or by time (the ⋮ menu switches, and remembers). A tap
 * on a row checks or unchecks it; the choice is saved as the page goes. The search keeps only the cities not chosen yet
 * whose names start with what is typed.
 *
 * Signals: "closed" (): Up was pressed; "show-settings" (): the menu's Settings. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define CLOCK_TYPE_CITY_PICKER (city_picker_get_type ())
G_DECLARE_FINAL_TYPE (CityPicker, city_picker, CLOCK, CITY_PICKER, GtkWidget)

GtkWidget *city_picker_new (GSettings *settings);

G_END_DECLS
