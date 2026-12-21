/* A service's row (owner 2026-12-22: "i servizi si devono poter attivare dallo stesso menu in cui si configurano"):
 * every page that configures a service shows it with its on/off switch, its live state with the reason when it is
 * off or failing, and a one-tap fix. The data is `minerva-config service status|on|off|fix ID` (Minerva's
 * internal/settings/services.go: which unit, the user's or a root one, and the words); the row follows the unit's
 * systemd signals, so the state changes on screen when the service does. One component for every page. */
#pragma once

#include <adwaita.h>

/* called after the row's service changed (a switch, a fix, the unit's own state): the page refreshes what depends
 * on it (a provider page its connection) */
typedef void (*NsServiceChanged) (gboolean running, gpointer data);

/* the row of service `id` (voice, pc-link, health, cloud-tts, provider:<channel>) appended to a group (ns_group);
 * the row keeps itself alive while a command runs; changed may be NULL */
GtkWidget *ns_service_row (GtkWidget *group, const char *id, NsServiceChanged changed, gpointer data);

/* whether the row's service runs now (as the last answer said) */
gboolean ns_service_running (GtkWidget *row);
