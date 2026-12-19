/* Neo Settings' own pages (see ns-pages.h): the hubs and the small pages. The bigger ones have files of their own
 * (ns-net.c, ns-bt.c, ns-sound.c, ns-apps.c, ns-shell.c, ns-privacy.c, ns-system.c). Nothing here blocks: D-Bus
 * answers fill the page when they come. */
#include "ns-pages.h"
#include "ns-look.h"
#include "ns-wallpaper.h"
#include "ns-ui.h"
#include <glib/gi18n.h>

#include <fcntl.h>
#include <json-glib/json-glib.h>
#include <math.h>
#include <neo.h>
#include <pango/pangocairo.h>
#include <sys/utsname.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

static GtkWidget *
page_row (GtkWidget *g, const char *icon, const char *color, const char *title, const char *sub, NsActivate page)
{
  GtkWidget *r = ns_row (g, icon, color, title, sub);
  ns_row_on_activate (r, page, NULL);
  return r;
}

static void
toggle (GtkWidget *row, gpointer sw)
{
  gtk_switch_set_active (sw, !gtk_switch_get_active (sw));
}

/* ---- Connections ---- */

/* Flight mode is gnome-settings-daemon's rfkill switch */
static void
airplane_set (GtkSwitch *sw, GParamSpec *ps, gpointer data)
{
  if (g_object_get_data (G_OBJECT (sw), "ns-syncing"))
    return;
  g_autoptr (GDBusConnection) bus = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, NULL);
  if (bus)
    g_dbus_connection_call (bus, "org.gnome.SettingsDaemon.Rfkill", "/org/gnome/SettingsDaemon/Rfkill",
                            "org.freedesktop.DBus.Properties", "Set",
                            g_variant_new ("(ssv)", "org.gnome.SettingsDaemon.Rfkill", "AirplaneMode",
                                           g_variant_new_boolean (gtk_switch_get_active (sw))),
                            NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
}

static void
airplane_got (GObject *src, GAsyncResult *res, gpointer row)
{
  g_autoptr (GVariant) v = g_dbus_connection_call_finish (G_DBUS_CONNECTION (src), res, NULL);
  g_autoptr (GVariant) on = NULL;
  if (v) {
    g_variant_get (v, "(v)", &on);
    GtkWidget *sw = ns_row_get_switch (row);
    g_object_set_data (G_OBJECT (sw), "ns-syncing", GINT_TO_POINTER (1));
    gtk_switch_set_active (GTK_SWITCH (sw), g_variant_get_boolean (on));
    g_object_set_data (G_OBJECT (sw), "ns-syncing", NULL);
    gtk_widget_set_visible (row, TRUE);
  }
  g_object_unref (row);
}

void
ns_page_connections (GtkWidget *row, gpointer data)
{
  GtkWidget *c;
  AdwNavigationPage *page = ns_page_new (_ ("Connections"), &c);
  GtkWidget *g = ns_group (c, NULL);
  page_row (g, "network-wireless-symbolic", "blue", _ ("Wi-Fi"), _ ("Networks • Saved networks"), ns_page_wifi);
  page_row (g, "bluetooth-symbolic", "blue", _ ("Bluetooth"), _ ("Pair • Connected devices"), ns_page_bluetooth);
  GtkWidget *air = ns_row (g, "airplane-mode-symbolic", "orange", _ ("Flight mode"),
                           _ ("Turn off calls, messages and mobile data"));
  GtkWidget *sw = gtk_switch_new ();
  ns_row_suffix (air, sw);
  ns_row_on_activate (air, toggle, sw);
  g_signal_connect (sw, "notify::active", G_CALLBACK (airplane_set), NULL);
  gtk_widget_set_visible (air, FALSE);
  g_autoptr (GDBusConnection) bus = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, NULL);
  if (bus)
    g_dbus_connection_call (bus, "org.gnome.SettingsDaemon.Rfkill", "/org/gnome/SettingsDaemon/Rfkill",
                            "org.freedesktop.DBus.Properties", "Get",
                            g_variant_new ("(ss)", "org.gnome.SettingsDaemon.Rfkill", "AirplaneMode"),
                            G_VARIANT_TYPE ("(v)"), G_DBUS_CALL_FLAGS_NONE, 3000, NULL, airplane_got,
                            g_object_ref (air));
  g = ns_group (c, NULL);
  page_row (g, "network-cellular-symbolic", "green", _ ("Mobile network"), _ ("Mobile data • Access points • SIM"),
            ns_page_mobile);
  page_row (g, "network-wireless-hotspot-symbolic", "green", _ ("Mobile hotspot"), _ ("Share the mobile data"),
            ns_page_hotspot);
  page_row (g, "network-wired-symbolic", "violet", _ ("Network and VPN"), _ ("VPN • USB • Proxy"), ns_page_network);
  ns_minerva_embed (page, c, "connections");   /* Smart network: how Minerva picks Wi-Fi or mobile data */
  g = ns_group (c, NULL);
  page_row (g, "emblem-shared-symbolic", "orange", _ ("Sharing"), _ ("Phone name • Visibility"), ns_page_sharing);
  /* printing needs CUPS, which a phone rarely has: GNOME Settings' page, only when it is there */
  g_autofree char *cups = g_find_program_in_path ("lpstat");
  if (cups)
    page_row (g, "printer-symbolic", "grey", _ ("Printers"), NULL, ns_page_printers);
  ns_push (page);
}

/* ---- Display ---- */

/* Night light is a gamma table the compositor gives the display: a CRTC with a GAMMA_LUT (or a legacy gamma ramp)
 * can take one. None that can (the S10e's DECON): no row. No card to ask: assume it can. */
static gboolean
display_has_gamma (void)
{
  static int known = -1;
  if (known >= 0)
    return known;
  gboolean asked = FALSE, gamma = FALSE;
  for (int i = 0; i < 8 && !gamma; i++) {
    g_autofree char *path = g_strdup_printf ("/dev/dri/card%d", i);
    int fd = open (path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
      continue;
    drmModeRes *res = drmModeGetResources (fd);
    for (int c = 0; res && c < res->count_crtcs && !gamma; c++) {
      asked = TRUE;
      drmModeCrtc *crtc = drmModeGetCrtc (fd, res->crtcs[c]);
      gamma = crtc && crtc->gamma_size > 0;
      drmModeFreeCrtc (crtc);
      drmModeObjectProperties *props = drmModeObjectGetProperties (fd, res->crtcs[c], DRM_MODE_OBJECT_CRTC);
      for (guint p = 0; props && p < props->count_props && !gamma; p++) {
        drmModePropertyRes *pr = drmModeGetProperty (fd, props->props[p]);
        gamma = pr && !g_strcmp0 (pr->name, "GAMMA_LUT");
        drmModeFreeProperty (pr);
      }
      drmModeFreeObjectProperties (props);
    }
    drmModeFreeResources (res);
    close (fd);
  }
  known = gamma || !asked;
  return known;
}

/* ---- Night light: gnome-settings-daemon's, on a page of its own ----
 *
 * gsd-color owns night light, through its keys (org.gnome.settings-daemon.plugins.color):
 *   night-light-enabled        on or off: "Use night light"
 *   night-light-temperature    how warm, in kelvin (lower is warmer): "Intensity"
 *   night-light-schedule-*     when it shows: from sunset to sunrise (-automatic, the times from where the phone
 *                              is), or from one hour to another (-from, -to: hours, 20.5 is 20:30)
 * It turns the temperature into a gamma table and mutter gives that to the display (the CRTC's GAMMA_LUT, see
 * display_has_gamma): a change shows within a second, faded in. Nothing here talks to the display.
 *
 * gsd has no "on until I turn it off": whenever it is on it follows the schedule. But it counts a schedule whose
 * start is its end as the whole day, and that is what "None" is here: on whenever Use night light is.
 *
 * gsd-color's own D-Bus object (org.gnome.SettingsDaemon.Color) says whether night light shows right now
 * (NightLightActive) and when the sun sets and rises where the phone is (Sunset, Sunrise: hours, 0 while it does
 * not know), and can show night light for a few seconds while the schedule says no (NightLightPreview): the
 * Intensity slider asks for that, so that moving it at noon shows what it does, as GNOME Settings' slider does. */

#define NIGHT_WARMEST 1700      /* the slider's ends, in kelvin: GNOME Settings' range */
#define NIGHT_COOLEST 4700

enum { NIGHT_NONE, NIGHT_CUSTOM, NIGHT_SUN };
static const char *const night_schedules[] = { N_ ("None"), N_ ("Turns on at custom time"), N_ ("Turns on from sunset to sunrise"),
                                               NULL };

typedef struct {
  GSettings  *color, *iface;
  GDBusProxy *gsd;              /* gsd-color's object, or NULL while there is none */
  GtkWidget  *use, *schedule, *start, *end, *intensity, *scale;
  gboolean    syncing;          /* the slider is being moved to the key, not by a finger */
  gint64      previewed;        /* when a preview was last asked for */
} Night;

static void
night_free (Night *n)
{
  g_signal_handlers_disconnect_by_data (n->color, n);
  g_object_unref (n->color);
  g_clear_object (&n->iface);
  if (n->gsd)
    g_signal_handlers_disconnect_by_data (n->gsd, n);
  g_clear_object (&n->gsd);
  g_free (n);
}

static guint
night_mode (GSettings *color)
{
  if (g_settings_get_boolean (color, "night-light-schedule-automatic"))
    return NIGHT_SUN;
  return g_settings_get_double (color, "night-light-schedule-from")
         == g_settings_get_double (color, "night-light-schedule-to") ? NIGHT_NONE : NIGHT_CUSTOM;
}

/* an hour of the day as gsd keeps it (20.5), the way the clock shows times: "20:30" or "8:30 PM" */
static char *
night_time (GSettings *iface, double hours)
{
  int minutes = ((int) lround (hours * 60) % (24 * 60) + 24 * 60) % (24 * 60);
  g_autoptr (GDateTime) t = g_date_time_new_utc (2000, 1, 1, minutes / 60, minutes % 60, 0);
  g_autofree char *format = iface ? g_settings_get_string (iface, "clock-format") : NULL;
  return g_date_time_format (t, !g_strcmp0 (format, "12h") ? "%-I:%M %p" : "%H:%M");
}

/* gsd's sunset or sunrise, or 0 when it does not know (no object, no location yet) */
static double
night_sun (Night *n, const char *which)
{
  g_autoptr (GVariant) v = n && n->gsd ? g_dbus_proxy_get_cached_property (n->gsd, which) : NULL;
  return v && g_variant_is_of_type (v, G_VARIANT_TYPE_DOUBLE) ? g_variant_get_double (v) : 0;
}

/* what the switch does, in a line, for the Display row and the page's switch */
static char *
night_summary (GSettings *color, GSettings *iface)
{
  if (!g_settings_get_boolean (color, "night-light-enabled"))
    return g_strdup (_ ("Off"));
  switch (night_mode (color)) {
  case NIGHT_SUN:
    return g_strdup (_ ("On from sunset to sunrise"));
  case NIGHT_CUSTOM: {
    g_autofree char *from = night_time (iface, g_settings_get_double (color, "night-light-schedule-from"));
    g_autofree char *to = night_time (iface, g_settings_get_double (color, "night-light-schedule-to"));
    return g_strdup_printf (_ ("On from %s to %s"), from, to);
  }
  default:
    return g_strdup (_ ("On"));
  }
}

/* a time row of the custom schedule: its picker's choice (on the half hour), or the time itself when gsd's is
 * between two (set elsewhere) */
static void
night_time_show (Night *n, GtkWidget *row, const char *key)
{
  double h = g_settings_get_double (n->color, key);
  gboolean half = fabs (h * 2 - round (h * 2)) < 1e-6 && h >= 0 && h < 24;
  ns_row_pick_select (row, half ? (guint) lround (h * 2) : G_MAXUINT);
  if (!half) {
    g_autofree char *t = night_time (n->iface, h);
    ns_row_set_subtitle (row, t);
  }
}

/* the page from the keys and from gsd: called whenever either changes */
static void
night_show (Night *n)
{
  g_autofree char *summary = night_summary (n->color, n->iface);
  ns_row_set_subtitle (n->use, summary);

  guint mode = night_mode (n->color);
  ns_row_pick_select (n->schedule, mode);
  double sunset = night_sun (n, "Sunset"), sunrise = night_sun (n, "Sunrise");
  if (mode == NIGHT_SUN && sunset > 0 && sunrise > 0) {
    g_autofree char *set = night_time (n->iface, sunset), *rise = night_time (n->iface, sunrise);
    g_autofree char *line = g_strdup_printf (_ ("From sunset (%s) to sunrise (%s)"), set, rise);
    ns_row_set_subtitle (n->schedule, line);
  } else if (mode == NIGHT_SUN && n->gsd) {
    /* gsd falls back to the custom times while it does not know where the phone is */
    g_autofree char *from = night_time (n->iface, g_settings_get_double (n->color, "night-light-schedule-from"));
    g_autofree char *to = night_time (n->iface, g_settings_get_double (n->color, "night-light-schedule-to"));
    g_autofree char *line = g_strdup_printf (_ ("Location unknown: %s to %s"), from, to);
    ns_row_set_subtitle (n->schedule, line);
  }

  gtk_widget_set_visible (n->start, mode == NIGHT_CUSTOM);
  gtk_widget_set_visible (n->end, mode == NIGHT_CUSTOM);
  night_time_show (n, n->start, "night-light-schedule-from");
  night_time_show (n, n->end, "night-light-schedule-to");
  gtk_list_box_invalidate_headers (GTK_LIST_BOX (gtk_widget_get_parent (n->start)));

  /* the slider: right is warmer, as Android's Intensity; greyed out while night light is off, as Android's */
  double k = g_settings_get_uint (n->color, "night-light-temperature");
  n->syncing = TRUE;
  gtk_range_set_value (GTK_RANGE (n->scale),
                       CLAMP (100.0 * (NIGHT_COOLEST - k) / (NIGHT_COOLEST - NIGHT_WARMEST), 0, 100));
  n->syncing = FALSE;
  gtk_widget_set_sensitive (n->intensity, g_settings_get_boolean (n->color, "night-light-enabled"));
}

static void
night_changed (GSettings *s, const char *key, Night *n)
{
  night_show (n);
}

static void
night_gsd_changed (GDBusProxy *gsd, GVariant *changed, GStrv invalidated, Night *n)
{
  night_show (n);
}

static void
night_gsd_got (GObject *src, GAsyncResult *res, gpointer page)
{
  Night *n = g_object_get_data (page, "ns-night");
  GDBusProxy *gsd = g_dbus_proxy_new_for_bus_finish (res, NULL);
  /* a proxy is made for a name nobody has: only one with an owner is gsd */
  g_autofree char *owner = gsd ? g_dbus_proxy_get_name_owner (gsd) : NULL;
  if (owner) {
    n->gsd = g_steal_pointer (&gsd);
    g_signal_connect (n->gsd, "g-properties-changed", G_CALLBACK (night_gsd_changed), n);
    night_show (n);
  }
  g_clear_object (&gsd);
  g_object_unref (page);
}

static void
night_schedule_picked (GtkWidget *row, guint i, gpointer data)
{
  /* The keys change together, so that gsd sees one change and not a schedule on the way that would turn the tint
   * off and on again. A settings object of its own in "delay" mode holds them until apply: the page's own stays
   * immediate, as the slider needs it. */
  g_autoptr (GSettings) s = ns_settings ("org.gnome.settings-daemon.plugins.color");
  if (!s)
    return;
  g_settings_delay (s);
  /* gsd falls back to the custom times when it cannot tell sunset (no location): those are 20:00 to 06:00 again
   * rather than None's whole day, as they are for Custom */
  if (i != NIGHT_NONE && night_mode (s) == NIGHT_NONE) {
    g_settings_reset (s, "night-light-schedule-from");
    g_settings_reset (s, "night-light-schedule-to");
  }
  if (i == NIGHT_NONE)
    g_settings_set_double (s, "night-light-schedule-to", g_settings_get_double (s, "night-light-schedule-from"));
  g_settings_set_boolean (s, "night-light-schedule-automatic", i == NIGHT_SUN);
  g_settings_apply (s);
}

/* a start equal to the end is the whole day: None, which the Schedule row then says */
static void
night_start_picked (GtkWidget *row, guint i, gpointer n)
{
  g_settings_set_double (((Night *) n)->color, "night-light-schedule-from", i / 2.0);
}

static void
night_end_picked (GtkWidget *row, guint i, gpointer n)
{
  g_settings_set_double (((Night *) n)->color, "night-light-schedule-to", i / 2.0);
}

/* The key is written as the slider moves, and gsd fades the screen to it. While the schedule keeps night light
 * off, gsd shows it for five seconds from each move instead, asked at most every two. */
static void
night_moved (GtkRange *r, Night *n)
{
  if (n->syncing)
    return;
  double k = NIGHT_COOLEST - gtk_range_get_value (r) / 100.0 * (NIGHT_COOLEST - NIGHT_WARMEST);
  g_settings_set_uint (n->color, "night-light-temperature", (guint32) lround (k));
  if (!n->gsd || !g_settings_get_boolean (n->color, "night-light-enabled"))
    return;
  g_autoptr (GVariant) active = g_dbus_proxy_get_cached_property (n->gsd, "NightLightActive");
  gint64 now = g_get_monotonic_time ();
  if ((active && g_variant_get_boolean (active)) || now - n->previewed < 2 * G_USEC_PER_SEC)
    return;
  n->previewed = now;
  g_dbus_proxy_call (n->gsd, "NightLightPreview", g_variant_new ("(u)", 5), G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL,
                     NULL);
}

void
ns_page_night_light (GtkWidget *row, gpointer data)
{
  GtkWidget *c;
  AdwNavigationPage *page = ns_page_new (_ ("Night light"), &c);
  GSettings *color = ns_page_settings (page, "org.gnome.settings-daemon.plugins.color");
  if (!color || !display_has_gamma ()) {
    ns_note (c, color ? _ ("This screen cannot change its colours.")
                     : _ ("Night light needs GNOME's settings daemon, which is not installed."));
    ns_push (page);
    return;
  }
  Night *n = g_new0 (Night, 1);
  n->color = g_object_ref (color);
  n->iface = ns_settings ("org.gnome.desktop.interface");
  g_object_set_data_full (G_OBJECT (page), "ns-night", n, (GDestroyNotify) night_free);

  GtkWidget *g = ns_group (c, NULL);
  n->use = ns_row_switch (g, _ ("Use night light"), NULL, color, "night-light-enabled");

  g = ns_group (c, NULL);
  n->schedule = ns_row_pick (g, _ ("Schedule"), night_schedules, night_mode (color), night_schedule_picked, NULL);
  g_autoptr (GPtrArray) times = g_ptr_array_new_with_free_func (g_free);
  for (int i = 0; i < 48; i++)
    g_ptr_array_add (times, night_time (n->iface, i / 2.0));
  g_ptr_array_add (times, NULL);
  n->start = ns_row_pick (g, _ ("Start time"), (const char *const *) times->pdata, 0, night_start_picked, n);
  n->end = ns_row_pick (g, _ ("End time"), (const char *const *) times->pdata, 0, night_end_picked, n);

  g = ns_group (c, NULL);
  n->intensity = ns_row_scale (g, _ ("Intensity"), NULL, 0, 100, 1, &n->scale);
  g_signal_connect (n->scale, "value-changed", G_CALLBACK (night_moved), n);

  /* the page follows the keys, whoever changes them (the shell's quick setting, GNOME Settings) */
  g_signal_connect (color, "changed", G_CALLBACK (night_changed), n);
  night_show (n);
  g_dbus_proxy_new_for_bus (G_BUS_TYPE_SESSION, G_DBUS_PROXY_FLAGS_NONE, NULL, "org.gnome.SettingsDaemon.Color",
                            "/org/gnome/SettingsDaemon/Color", "org.gnome.SettingsDaemon.Color", NULL,
                            night_gsd_got, g_object_ref (page));
  ns_push (page);
}

/* Display's row: the switch, and a tap opens the page; the line under it says what the switch does */
static void
night_row_changed (GSettings *color, const char *key, GtkWidget *row)
{
  g_autofree char *summary = night_summary (color, g_object_get_data (G_OBJECT (row), "ns-iface"));
  ns_row_set_subtitle (row, summary);
}

static void
night_row (GtkWidget *g, GSettings *color, GSettings *iface)
{
  GtkWidget *r = ns_row (g, NULL, NULL, _ ("Night light"), NULL);
  GtkWidget *sw = gtk_switch_new ();
  g_settings_bind (color, "night-light-enabled", sw, "active", G_SETTINGS_BIND_DEFAULT);
  ns_row_suffix (r, sw);
  ns_row_on_activate (r, ns_page_night_light, NULL);
  g_object_set_data (G_OBJECT (r), "ns-iface", iface);
  g_signal_connect_object (color, "changed", G_CALLBACK (night_row_changed), r, 0);
  night_row_changed (color, NULL, r);
}

/* ---- Brightness: the backlight as the compositor has it ----
 *
 * Mutter owns the backlight: its DisplayConfig lists it (the Backlight property: a serial, then each panel's
 * connector, min, max and value) and sets it (SetBacklight), and the shell's brightness slider goes through the
 * same object. Writing /sys behind mutter's back would leave the shell's slider and its saved level behind.
 *
 * The slider stands where the shell's does: gnome-phone's brightness.js maps its slider to the backlight on the
 * power GAMMA (1.9), so that the levels comfortable indoors are not all in the first fifth. The two must agree, or
 * one slider would jump when the other moves. Adaptive brightness (brightness.js too) keeps a level set here as
 * its offset from the light's level, as Android does. */

#define BRIGHTNESS_GAMMA 1.9

typedef struct {
  GDBusProxy *config;           /* org.gnome.Mutter.DisplayConfig */
  GtkWidget  *row, *scale;
  guint       serial;           /* the Backlight property's, which SetBacklight must name */
  char       *connector;
  int         min, max;
  gboolean    syncing;          /* the slider is being moved to the backlight, not by a finger */
} Brightness;

static void
brightness_free (Brightness *b)
{
  if (b->config)
    g_signal_handlers_disconnect_by_data (b->config, b);
  g_clear_object (&b->config);
  g_free (b->connector);
  g_free (b);
}

/* the first panel mutter lists that is on: its connector, range and level, the slider moved to it */
static void
brightness_read (Brightness *b)
{
  /* the page went while mutter was being asked: nothing to show it in */
  if (!gtk_widget_get_parent (b->row))
    return;
  g_autoptr (GVariant) v = g_dbus_proxy_get_cached_property (b->config, "Backlight");
  gboolean found = FALSE;
  int value = 0;
  if (v && g_variant_is_of_type (v, G_VARIANT_TYPE ("(uaa{sv})"))) {
    g_autoptr (GVariant) monitors = NULL;
    g_variant_get (v, "(u@aa{sv})", &b->serial, &monitors);
    for (gsize i = 0; i < g_variant_n_children (monitors) && !found; i++) {
      g_autoptr (GVariant) m = g_variant_get_child_value (monitors, i);
      const char *connector;
      gboolean active = TRUE;
      g_variant_lookup (m, "active", "b", &active);
      if (!active || !g_variant_lookup (m, "connector", "&s", &connector) || !g_variant_lookup (m, "min", "i", &b->min)
          || !g_variant_lookup (m, "max", "i", &b->max) || !g_variant_lookup (m, "value", "i", &value)
          || b->max <= b->min)
        continue;
      g_free (b->connector);
      b->connector = g_strdup (connector);
      found = TRUE;
    }
  }
  gtk_widget_set_visible (b->row, found);
  if (found)
    ns_group_set_visible (gtk_widget_get_parent (b->row), TRUE);
  gtk_list_box_invalidate_headers (GTK_LIST_BOX (gtk_widget_get_parent (b->row)));
  /* not while a finger is on it */
  if (!found || gtk_widget_get_state_flags (b->scale) & GTK_STATE_FLAG_ACTIVE)
    return;
  double level = CLAMP ((double) (value - b->min) / (b->max - b->min), 0, 1);
  b->syncing = TRUE;
  gtk_range_set_value (GTK_RANGE (b->scale), 100 * pow (level, 1 / BRIGHTNESS_GAMMA));
  b->syncing = FALSE;
}

static void
brightness_moved (GtkRange *r, Brightness *b)
{
  if (b->syncing || !b->connector)
    return;
  double level = pow (gtk_range_get_value (r) / 100, BRIGHTNESS_GAMMA);
  int value = (int) lround (b->min + (b->max - b->min) * level);
  /* a backlight whose range starts at 0 would go dark at the slider's start: the darkest step is 1 */
  value = MAX (value, MAX (b->min, 1));
  g_dbus_proxy_call (b->config, "SetBacklight", g_variant_new ("(usi)", b->serial, b->connector, value),
                     G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
}

static void
brightness_changed (GDBusProxy *config, GVariant *changed, GStrv invalidated, Brightness *b)
{
  if (g_variant_lookup_value (changed, "Backlight", NULL))
    brightness_read (b);
}

static void
brightness_proxy (GObject *src, GAsyncResult *res, gpointer row)
{
  Brightness *b = g_object_get_data (row, "ns-brightness");
  b->config = g_dbus_proxy_new_for_bus_finish (res, NULL);
  if (b->config) {
    g_signal_connect (b->config, "g-properties-changed", G_CALLBACK (brightness_changed), b);
    brightness_read (b);
  }
  g_object_unref (row);
}

/* the slider's row, hidden until mutter lists a backlight */
static void
brightness_row (GtkWidget *g)
{
  Brightness *b = g_new0 (Brightness, 1);
  b->row = ns_row_scale (g, _ ("Brightness"), "display-brightness-symbolic", 0, 100, 1, &b->scale);
  gtk_widget_set_visible (b->row, FALSE);
  g_object_set_data_full (G_OBJECT (b->row), "ns-brightness", b, (GDestroyNotify) brightness_free);
  g_signal_connect (b->scale, "value-changed", G_CALLBACK (brightness_moved), b);
  g_dbus_proxy_new_for_bus (G_BUS_TYPE_SESSION, G_DBUS_PROXY_FLAGS_DO_NOT_CONNECT_SIGNALS, NULL,
                            "org.gnome.Mutter.DisplayConfig", "/org/gnome/Mutter/DisplayConfig",
                            "org.gnome.Mutter.DisplayConfig", NULL, brightness_proxy, g_object_ref (b->row));
}

/* Adaptive brightness is gnome-settings-daemon's ambient-enabled key, which brightness.js reads; it needs a light
 * sensor, which iio-sensor-proxy has or not (HasAmbientLight): the row shows only with one */
static void
light_got (GObject *src, GAsyncResult *res, gpointer row)
{
  g_autoptr (GVariant) v = g_dbus_connection_call_finish (G_DBUS_CONNECTION (src), res, NULL);
  g_autoptr (GVariant) has = NULL;
  if (v)
    g_variant_get (v, "(v)", &has);
  if (has && g_variant_is_of_type (has, G_VARIANT_TYPE_BOOLEAN) && g_variant_get_boolean (has)
      && gtk_widget_get_parent (row)) {
    gtk_widget_set_visible (row, TRUE);
    ns_group_set_visible (gtk_widget_get_parent (row), TRUE);
    gtk_list_box_invalidate_headers (GTK_LIST_BOX (gtk_widget_get_parent (row)));
  }
  g_object_unref (row);
}

static void
adaptive_row (GtkWidget *g, GSettings *power)
{
  if (!ns_has_key (power, "ambient-enabled"))
    return;
  GtkWidget *r = ns_row_switch (g, _ ("Adaptive brightness"), _ ("Follows the light around you"), power, "ambient-enabled");
  gtk_widget_set_visible (r, FALSE);
  g_autoptr (GDBusConnection) bus = g_bus_get_sync (G_BUS_TYPE_SYSTEM, NULL, NULL);
  if (bus)
    g_dbus_connection_call (bus, "net.hadess.SensorProxy", "/net/hadess/SensorProxy",
                            "org.freedesktop.DBus.Properties", "Get",
                            g_variant_new ("(ss)", "net.hadess.SensorProxy", "HasAmbientLight"),
                            G_VARIANT_TYPE ("(v)"), G_DBUS_CALL_FLAGS_NONE, 3000, NULL, light_got, g_object_ref (r));
}

static gboolean
dark_get (GValue *value, GVariant *v, gpointer data)
{
  g_value_set_boolean (value, !g_strcmp0 (g_variant_get_string (v, NULL), "prefer-dark"));
  return TRUE;
}

static GVariant *
dark_set (const GValue *value, const GVariantType *type, gpointer data)
{
  return g_variant_new_string (g_value_get_boolean (value) ? "prefer-dark" : "default");
}

static GtkWidget *
dark_row (GtkWidget *g, GSettings *iface)
{
  GtkWidget *r = ns_row_switch (g, _ ("Dark mode"), _ ("Dark backgrounds for apps and the system"), NULL, NULL);
  g_settings_bind_with_mapping (iface, "color-scheme", ns_row_get_switch (r), "active", G_SETTINGS_BIND_DEFAULT,
                                dark_get, dark_set, NULL, NULL);
  return r;
}

static const double text_scales[] = { 0.9, 1.0, 1.15, 1.3 };
static const char *const text_labels[] = { N_ ("Small"), N_ ("Default"), N_ ("Large"), N_ ("Larger"), NULL };
static const guint timeouts[] = { 30, 60, 120, 300, 600, 0 };
static const char *const timeout_labels[] = { N_ ("30 seconds"), N_ ("1 minute"), N_ ("2 minutes"), N_ ("5 minutes"), N_ ("10 minutes"),
                                              N_ ("Never"), NULL };

static void
text_picked (GtkWidget *row, guint i, gpointer iface)
{
  g_settings_set_double (iface, "text-scaling-factor", text_scales[i]);
}

static void
timeout_picked (GtkWidget *row, guint i, gpointer session)
{
  g_settings_set_uint (session, "idle-delay", timeouts[i]);
}

/* The same picker on Display and on Appearance › Text and icons: one setting, two doors. */
static void
font_size_row (GtkWidget *g, GSettings *iface)
{
  double f = g_settings_get_double (iface, "text-scaling-factor");
  guint ti = 1;
  for (guint i = 0; i < G_N_ELEMENTS (text_scales); i++)
    if (ABS (text_scales[i] - f) < 0.01)
      ti = i;
  ns_row_pick (g, _ ("Font size"), text_labels, ti, text_picked, iface);
}

static int
name_cmp (gconstpointer a, gconstpointer b)
{
  return g_ascii_strcasecmp (a, b);
}

/* the fonts page's Theme setting, one for the app: a font row's picker may outlive the page */
static GSettings *
fonts_theme (void)
{
  static GSettings *s;
  if (!s)
    s = ns_settings ("de.yesman.GnomePhone.Theme");
  return s;
}

static char *
font_get (gpointer role)
{
  g_autofree char *name = g_settings_get_string (fonts_theme (), "name");
  return neo_theme_font (fonts_theme (), name, role);
}

static void
font_set (const char *chain, gpointer role)
{
  g_autofree char *name = g_settings_get_string (fonts_theme (), "name");
  g_autofree char *now = neo_theme_font (fonts_theme (), name, role);
  if (!g_strcmp0 (now, chain))
    return;
  neo_theme_font_set (fonts_theme (), name, role, chain);
  ns_toast (_ ("Font applied"));
}

/* A font role of the theme in force: "Theme default" (its own chain), every installed family, and the chain in force
 * when it is neither (set by hand). Only that theme's font changes: each theme keeps its own (setting fonts). */
static GtkWidget *
font_row (GtkWidget *g, const char *title, const char *role)
{
  g_autofree char *name = g_settings_get_string (fonts_theme (), "name");
  g_autofree char *def = neo_theme_font_default (fonts_theme (), name, role);
  g_autofree char *current = neo_theme_font (fonts_theme (), name, role);

  PangoFontFamily **fams;
  int n;
  pango_font_map_list_families (pango_cairo_font_map_get_default (), &fams, &n);
  g_autoptr (GPtrArray) names = g_ptr_array_new ();
  for (int i = 0; i < n; i++)
    g_ptr_array_add (names, (gpointer) pango_font_family_get_name (fams[i]));
  g_ptr_array_sort_values (names, name_cmp);

  g_autoptr (GStrvBuilder) values = g_strv_builder_new (), labels = g_strv_builder_new ();
  g_strv_builder_add (values, def);
  g_strv_builder_add (labels, *def ? N_ ("Theme default") : N_ ("Stock face"));
  gboolean found = !g_strcmp0 (current, def);
  for (guint i = 0; i < names->len; i++) {
    const char *fam = names->pdata[i];
    if (!*fam || !g_strcmp0 (fam, "Sans") || !g_strcmp0 (fam, "Serif") || !g_strcmp0 (fam, def))
      continue;
    g_strv_builder_add (values, fam);
    g_strv_builder_add (labels, fam);
    found |= !g_strcmp0 (current, fam);
  }
  if (!found) {
    g_strv_builder_add (values, current);
    g_strv_builder_add (labels, *current ? current : N_ ("Stock face"));
  }
  g_free (fams);
  return ns_row_choice_font (g, title, font_get, font_set, (gpointer) role, g_strv_builder_end (values),
                             g_strv_builder_end (labels));
}

void
ns_page_display (GtkWidget *row, gpointer data)
{
  GtkWidget *c;
  AdwNavigationPage *page = ns_page_new (_ ("Display"), &c);
  GSettings *iface = ns_page_settings (page, "org.gnome.desktop.interface");

  /* the theme, the fonts and Dark mode live on Appearance (ns_page_wallpaper); Display keeps the screen */
  GtkWidget *g;
  GSettings *color = ns_page_settings (page, "org.gnome.settings-daemon.plugins.color");
  if (color && display_has_gamma ()) {
    g = ns_group (c, NULL);
    night_row (g, color, iface);
  }

  /* both rows wait for an answer (mutter's, the sensor's): the card shows with the first that has something */
  g = ns_group (c, NULL);
  ns_group_set_visible (g, FALSE);
  brightness_row (g);
  adaptive_row (g, ns_page_settings (page, "org.gnome.settings-daemon.plugins.power"));

  g = ns_group (c, NULL);
  font_size_row (g, iface);
  ns_page_scale_row (g);

  /* the screen's sleep behaviour, one group: when it goes off, how it turns, and the power rows Battery used to
   * carry (ns_power_rows, ns-system.c) */
  GSettings *session = ns_page_settings (page, "org.gnome.desktop.session");
  guint idle = g_settings_get_uint (session, "idle-delay"), sel = 1;
  for (guint i = 0; i < G_N_ELEMENTS (timeouts); i++)
    if (timeouts[i] == idle)
      sel = i;
  g = ns_group (c, _ ("Screen"));
  ns_row_pick (g, _ ("Screen timeout"), timeout_labels, sel, timeout_picked, session);
  GSettings *touch = ns_page_settings (page, "org.gnome.settings-daemon.peripherals.touchscreen");
  if (touch) {
    GtkWidget *r = ns_row_switch (g, _ ("Auto rotate"), _ ("Turn the screen with the phone"), NULL, NULL);
    g_settings_bind (touch, "orientation-lock", ns_row_get_switch (r), "active", G_SETTINGS_BIND_INVERT_BOOLEAN);
  }
  GSettings *neo = ns_page_settings (page, "de.yesman.neo");
  if (neo && ns_has_key (neo, "aod"))
    ns_row_switch (g, _ ("Always On Display"), NULL, neo, "aod");
  ns_power_rows (c, g);
  if (neo) {
    g = ns_group (c, NULL);
    ns_row_switch (g, _ ("Double tap to wake"), _ ("Wake the screen with a double tap"), neo, "double-tap-wake");
  }
  ns_minerva_embed (page, c, "display");   /* the dock that keeps the screen on, the states that hold it on */
  ns_push (page);
}

/* ---- Battery ---- */

static char *
duration (gint64 s)
{
  if (s <= 0)
    return NULL;
  return s >= 3600 ? g_strdup_printf (_ ("%d h %d min"), (int) (s / 3600), (int) (s % 3600 / 60))
                   : g_strdup_printf (_ ("%d min"), (int) (s / 60));
}

typedef struct {
  GtkWidget *big, *bar, *state;
} Charge;

static void
charge_got (GObject *src, GAsyncResult *res, gpointer page)
{
  Charge *ch = g_object_get_data (page, "charge");
  g_autoptr (GVariant) v = g_dbus_connection_call_finish (G_DBUS_CONNECTION (src), res, NULL);
  g_autoptr (GVariant) props = NULL;
  if (v)
    g_variant_get (v, "(@a{sv})", &props);
  double p = 0;
  guint32 st = 0;
  gint64 empty = 0, full = 0;
  if (props) {
    g_variant_lookup (props, "Percentage", "d", &p);
    g_variant_lookup (props, "State", "u", &st);
    g_variant_lookup (props, "TimeToEmpty", "x", &empty);
    g_variant_lookup (props, "TimeToFull", "x", &full);
  }
  g_autofree char *big = g_strdup_printf ("%.0f%%", p);
  gtk_label_set_text (GTK_LABEL (ch->big), big);
  gtk_level_bar_set_value (GTK_LEVEL_BAR (ch->bar), p);
  g_autofree char *left = duration (empty);
  g_autofree char *tofull = duration (full);
  g_autofree char *say = st == 1 ? (tofull ? g_strdup_printf (_ ("Charging • full in %s"), tofull) : g_strdup (_ ("Charging")))
                       : st == 4 ? g_strdup (_ ("Fully charged"))
                       : left ? g_strdup_printf (_ ("About %s left"), left) : g_strdup (_ ("On battery"));
  gtk_label_set_text (GTK_LABEL (ch->state), props ? say : _ ("No battery information"));
  g_object_unref (page);
}

/* ---- Battery information: the battery's own figures, as the kernel has them ----
 *
 * The kernel's power supply class lists every supply in /sys/class/power_supply, each with a "type" file: the
 * phone's battery is the one of type Battery that is not a device's own (a mouse's, a headset's: "scope" Device).
 * Its files hold plain numbers in fixed units: temp in tenths of a °C, voltage_now in µV, charge_full_design and
 * charge_full in µAh (or energy_full_design and energy_full, in µWh, for a gauge that counts energy). A row whose
 * file the battery does not have is left out: drivers differ in what they report.
 *
 * Health is the battery's own when it has the file. Some fuel gauges do not; then the charger may know: Qualcomm's
 * SMB charger (qcom-smbx-charger, the Poco's) reports the battery's over-voltage and temperature zones as its
 * health, so its Good/Cool/Overheat is the battery's. Another charger's health may be its own input's, so only a
 * driver known to report the battery's is asked.
 *
 * The page reads them again every two seconds while it is open (the temperature and the voltage move), in a
 * thread: a fuel gauge answers over a bus (SPMI, I2C), which can take a while. UPower has some of these, not the
 * design capacity in mAh or the health. */

#define POWER_SUPPLY "/sys/class/power_supply"

/* chargers whose "health" is the battery's (see above) */
static const char *const battery_health_chargers[] = { "qcom-smbx-charger", NULL };

enum { BAT_TECHNOLOGY, BAT_HEALTH, BAT_TEMPERATURE, BAT_VOLTAGE, BAT_DESIGN, BAT_MAXIMUM, BAT_ROWS };
static const char *const battery_titles[BAT_ROWS] = { N_ ("Technology"), N_ ("Health"), N_ ("Temperature"), N_ ("Voltage"),
                                                      N_ ("Design capacity"), N_ ("Maximum capacity") };

static char *
supply_read (const char *dir, const char *file)
{
  g_autofree char *path = g_build_filename (dir, file, NULL);
  char *text = NULL;
  if (!g_file_get_contents (path, &text, NULL, NULL))
    return NULL;
  g_strstrip (text);
  if (!*text || !g_strcmp0 (text, "Unknown")) {
    g_free (text);
    return NULL;
  }
  return text;
}

/* a number file, or FALSE without one */
static gboolean
supply_number (const char *dir, const char *file, gint64 *out)
{
  g_autofree char *text = supply_read (dir, file);
  char *end;
  if (!text)
    return FALSE;
  *out = g_ascii_strtoll (text, &end, 10);
  return end != text;
}

/* the health of a charger whose driver reports the battery's */
static char *
charger_health (void)
{
  g_autoptr (GDir) d = g_dir_open (POWER_SUPPLY, 0, NULL);
  for (const char *name; d && (name = g_dir_read_name (d));) {
    g_autofree char *dir = g_build_filename (POWER_SUPPLY, name, NULL);
    g_autofree char *link = g_build_filename (dir, "device", "driver", NULL);
    g_autofree char *target = g_file_read_link (link, NULL);
    g_autofree char *driver = target ? g_path_get_basename (target) : NULL;
    if (driver && g_strv_contains (battery_health_chargers, driver))
      return supply_read (dir, "health");
  }
  return NULL;
}

/* the six values, NULL where the battery has none; a thread's work */
static void
battery_read (GTask *task, gpointer src, gpointer data, GCancellable *cancel)
{
  char **v = g_new0 (char *, BAT_ROWS + 1);
  g_autofree char *dir = NULL;
  g_autoptr (GDir) d = g_dir_open (POWER_SUPPLY, 0, NULL);
  for (const char *name; d && !dir && (name = g_dir_read_name (d));) {
    g_autofree char *path = g_build_filename (POWER_SUPPLY, name, NULL);
    g_autofree char *type = supply_read (path, "type");
    g_autofree char *scope = supply_read (path, "scope");
    if (!g_strcmp0 (type, "Battery") && g_strcmp0 (scope, "Device"))
      dir = g_steal_pointer (&path);
  }
  if (!dir) {
    g_task_return_pointer (task, v, (GDestroyNotify) g_strfreev);
    return;
  }

  v[BAT_TECHNOLOGY] = supply_read (dir, "technology");
  v[BAT_HEALTH] = supply_read (dir, "health");
  if (!v[BAT_HEALTH])
    v[BAT_HEALTH] = charger_health ();
  gint64 n, design, full;
  if (supply_number (dir, "temp", &n))
    v[BAT_TEMPERATURE] = g_strdup_printf ("%.1f°C", n / 10.0);
  if (supply_number (dir, "voltage_now", &n))
    v[BAT_VOLTAGE] = g_strdup_printf ("%.3f V", n / 1e6);
  /* in charge (µAh, shown as mAh, as the box says) or, for a gauge that counts energy, in µWh */
  const char *unit = "mAh";
  gboolean got_design = supply_number (dir, "charge_full_design", &design);
  gboolean got_full = supply_number (dir, "charge_full", &full);
  if (!got_design && !got_full) {
    unit = "Wh";
    got_design = supply_number (dir, "energy_full_design", &design);
    got_full = supply_number (dir, "energy_full", &full);
  }
  gboolean mah = !g_strcmp0 (unit, "mAh");
  if (got_design && design > 0)
    v[BAT_DESIGN] = mah ? g_strdup_printf ("%" G_GINT64_FORMAT " mAh", design / 1000)
                        : g_strdup_printf ("%.1f Wh", design / 1e6);
  if (got_full && full > 0) {
    g_autofree char *amount = mah ? g_strdup_printf ("%" G_GINT64_FORMAT " mAh", full / 1000)
                                  : g_strdup_printf ("%.1f Wh", full / 1e6);
    /* what it holds now, of what it held new */
    v[BAT_MAXIMUM] = got_design && design > 0
                     ? g_strdup_printf ("%s (%d%%)", amount, (int) lround (100.0 * full / design))
                     : g_steal_pointer (&amount);
  }
  g_task_return_pointer (task, v, (GDestroyNotify) g_strfreev);
}

typedef struct {
  GtkWidget *none, *rows[BAT_ROWS];
  guint      timer;
  gboolean   reading;
} BatInfo;

static void
bat_info_free (BatInfo *b)
{
  g_clear_handle_id (&b->timer, g_source_remove);
  g_free (b);
}

/* The task and the timer hold the card (the list), on which the state is: the page may go while the battery is
 * being read, and then the card has no parent and nothing is shown */
static void
bat_info_got (GObject *src, GAsyncResult *res, gpointer group)
{
  BatInfo *b = g_object_get_data (group, "ns-batinfo");
  g_auto (GStrv) v = g_task_propagate_pointer (G_TASK (res), NULL);
  b->reading = FALSE;
  if (v && gtk_widget_get_parent (group)) {
    gboolean any = FALSE;
    for (int i = 0; i < BAT_ROWS; i++) {
      gtk_widget_set_visible (b->rows[i], v[i] != NULL);
      if (v[i])
        ns_row_set_subtitle (b->rows[i], v[i]);
      any |= v[i] != NULL;
    }
    ns_group_set_visible (group, any);
    gtk_list_box_invalidate_headers (GTK_LIST_BOX (group));
    gtk_widget_set_visible (b->none, !any);
  }
  g_object_unref (group);
}

static gboolean
bat_info_tick (gpointer group)
{
  BatInfo *b = g_object_get_data (group, "ns-batinfo");
  if (!gtk_widget_get_parent (group)) {
    b->timer = 0;
    return G_SOURCE_REMOVE;
  }
  if (!b->reading) {
    b->reading = TRUE;
    g_autoptr (GTask) t = g_task_new (NULL, NULL, bat_info_got, g_object_ref (group));
    g_task_run_in_thread (t, battery_read);
  }
  return G_SOURCE_CONTINUE;
}

void
ns_page_battery_info (GtkWidget *row, gpointer data)
{
  GtkWidget *c;
  AdwNavigationPage *page = ns_page_new (_ ("Battery information"), &c);
  BatInfo *b = g_new0 (BatInfo, 1);
  GtkWidget *g = ns_group (c, NULL);
  g_object_set_data_full (G_OBJECT (g), "ns-batinfo", b, (GDestroyNotify) bat_info_free);
  for (int i = 0; i < BAT_ROWS; i++) {
    b->rows[i] = ns_row_info (g, _ (battery_titles[i]), NULL);
    gtk_widget_set_visible (b->rows[i], FALSE);
  }
  ns_group_set_visible (g, FALSE);
  b->none = ns_note (c, _ ("This phone's battery reports none of these."));
  gtk_widget_set_visible (b->none, FALSE);
  /* shown once read: the first reading comes before the page has slid in */
  ns_push (page);
  bat_info_tick (g);
  /* the timer holds no reference: the card's going removes it (bat_info_free) */
  b->timer = g_timeout_add_seconds (2, bat_info_tick, g);
}

void
ns_page_battery (GtkWidget *row, gpointer data)
{
  GtkWidget *c;
  AdwNavigationPage *page = ns_page_new (_ ("Battery"), &c);
  Charge *ch = g_new0 (Charge, 1);
  g_object_set_data_full (G_OBJECT (page), "charge", ch, g_free);

  GtkWidget *g = ns_group (c, NULL);
  GtkWidget *v = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  ch->big = gtk_label_new ("–");
  gtk_label_set_xalign (GTK_LABEL (ch->big), 0);
  gtk_widget_add_css_class (ch->big, "ns-huge");
  gtk_box_append (GTK_BOX (v), ch->big);
  ch->bar = gtk_level_bar_new_for_interval (0, 100);
  gtk_box_append (GTK_BOX (v), ch->bar);
  ch->state = gtk_label_new ("");
  gtk_label_set_xalign (GTK_LABEL (ch->state), 0);
  gtk_widget_add_css_class (ch->state, "neo-row-sub");
  gtk_box_append (GTK_BOX (v), ch->state);
  ns_row_widget (g, NULL, v);
  ns_charge_limit_add (page, c);
  g_autoptr (GDBusConnection) bus = g_bus_get_sync (G_BUS_TYPE_SYSTEM, NULL, NULL);
  if (bus)
    g_dbus_connection_call (bus, "org.freedesktop.UPower", "/org/freedesktop/UPower/devices/DisplayDevice",
                            "org.freedesktop.DBus.Properties", "GetAll",
                            g_variant_new ("(s)", "org.freedesktop.UPower.Device"), G_VARIANT_TYPE ("(a{sv})"),
                            G_DBUS_CALL_FLAGS_NONE, 3000, NULL, charge_got, g_object_ref (page));

  /* No "Show battery percentage" (org.gnome.desktop.interface show-battery-percentage): the status bar draws
   * Android 16's battery (statusbar.js paintBattery), which has no number in it yet. It needs the level drawn into
   * the battery's body, as Android's BatteryWithPercent does, when the key is on. */
  g = ns_group (c, NULL);
  page_row (g, NULL, NULL, _ ("Battery information"), _ ("Health • Temperature • Capacity"), ns_page_battery_info);
  ns_push (page);
}

/* ---- Appearance (Aspetto) ---- */

static const char *const accents[][2] = {
  { "blue", "#3584e4" }, { "teal", "#2190a4" }, { "green", "#3a944a" }, { "yellow", "#c88800" },
  { "orange", "#ed5b00" }, { "red", "#e62d42" }, { "pink", "#d56199" }, { "purple", "#9141ac" },
  { "slate", "#6f8396" },
};
/* the accents' names, in the order of `accents`: the tooltip of each dot */
static const char *const accent_names[] = { N_ ("Blue"), N_ ("Teal"), N_ ("Green"), N_ ("Yellow"), N_ ("Orange"),
                                            N_ ("Red"), N_ ("Pink"), N_ ("Purple"), N_ ("Slate") };

static const char *const shape_values[] = { "system", "circle", "squircle", "rounded", "square", "teardrop",
                                            "cupertino", "cylinder", "egg", "octagon", "hexagon", "diamond", NULL };
static const char *const shape_labels[] = { N_ ("Pack / system"), N_ ("Circle"), N_ ("Squircle"), N_ ("Rounded square"), N_ ("Square"),
                                            N_ ("Teardrop"), N_ ("Cupertino"), N_ ("Cylinder"), N_ ("Egg"), N_ ("Octagon"), N_ ("Hexagon"),
                                            N_ ("Diamond"), NULL };

/* the themes' names and their order on the page; a theme the schema lists and this does not comes last, by its id */
static const char *const theme_order[][2] = {
  { "glass", N_ ("Glass") }, { "amoled", N_ ("AMOLED black") }, { "renaissance", N_ ("Renaissance") },
  { "default", N_ ("Stock") },
};

static void
accent_toggled (GtkToggleButton *b, GSettings *iface)
{
  if (gtk_toggle_button_get_active (b))
    g_settings_set_enum (iface, "accent-color", GPOINTER_TO_INT (g_object_get_data (G_OBJECT (b), "neo-accent")));
}

static GtkWidget *
accent_picker (GSettings *iface)
{
  GtkWidget *flow = gtk_flow_box_new ();
  gtk_flow_box_set_selection_mode (GTK_FLOW_BOX (flow), GTK_SELECTION_NONE);
  gtk_flow_box_set_min_children_per_line (GTK_FLOW_BOX (flow), 5);
  gtk_flow_box_set_max_children_per_line (GTK_FLOW_BOX (flow), 9);
  int cur = g_settings_get_enum (iface, "accent-color");
  GtkWidget *first = NULL;
  for (guint i = 0; i < G_N_ELEMENTS (accents); i++) {
    GtkWidget *b = gtk_toggle_button_new ();
    gtk_widget_set_tooltip_text (b, _ (accent_names[i]));
    g_autofree char *cls = g_strconcat ("ns-accent-", accents[i][0], NULL);
    gtk_widget_add_css_class (b, "ns-accent-dot");
    gtk_widget_add_css_class (b, cls);
    gtk_widget_set_halign (b, GTK_ALIGN_CENTER);
    if (first)
      gtk_toggle_button_set_group (GTK_TOGGLE_BUTTON (b), GTK_TOGGLE_BUTTON (first));
    else
      first = b;
    gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (b), (int) i == cur);
    g_object_set_data (G_OBJECT (b), "neo-accent", GINT_TO_POINTER (i));
    g_signal_connect (b, "toggled", G_CALLBACK (accent_toggled), iface);
    gtk_flow_box_append (GTK_FLOW_BOX (flow), b);
  }
  return flow;
}

static void icon_theme_row (GtkWidget *group, AdwNavigationPage *page, GSettings *iface);

typedef struct {
  GSettings      *theme, *iface, *bg;
  GtkWidget      *themes, *dark, *accent, *accent_pick;
  GtkCssProvider *css;
} Aspect;

static void
aspect_free (Aspect *a)
{
  gtk_style_context_remove_provider_for_display (gdk_display_get_default (), GTK_STYLE_PROVIDER (a->css));
  g_object_unref (a->css);
  g_free (a);
}

/* the cards' previews: each theme's surfaces in its own colours (its look's tokens; the stock theme's are
 * style.css's), over its own wallpaper */
static void
previews_css (Aspect *a)
{
  GString *css = g_string_new (NULL);
  for (GtkWidget *c = gtk_widget_get_first_child (a->themes); c; c = gtk_widget_get_next_sibling (c)) {
    GtkWidget *card = gtk_flow_box_child_get_child (GTK_FLOW_BOX_CHILD (c));
    const char *id = g_object_get_data (G_OBJECT (card), "ns-theme");
    const char *look = ns_look_of_theme (id);
    if (!look)
      continue;
    g_autofree char *fill = ns_look_token (look, "ns_card_a"), *gold = ns_look_token (look, "ns_gold");
    g_autofree char *text = ns_look_token (look, "ns_parchment"), *stroke = ns_look_token (look, "ns_glass_stroke");
    if (!fill || !gold || !text)
      continue;
    g_string_append_printf (css,
                            ".ns-theme-%s .ns-mini { background-color: %s; border: 1px solid %s; }\n"
                            ".ns-theme-%s .ns-mini-line { background-color: alpha(%s, 0.75); }\n"
                            ".ns-theme-%s .ns-mini-pill { background-image: linear-gradient(170deg, alpha(%s, 0.55), "
                            "alpha(%s, 0.26)); border: 1px solid alpha(%s, 0.65); }\n",
                            id, fill, stroke ? stroke : "alpha(white, 0.10)", id, text, id, gold, gold, gold);
  }
  gtk_css_provider_load_from_string (a->css, css->str);
  g_string_free (css, TRUE);
}

static void
themes_show (Aspect *a)
{
  g_autofree char *name = g_settings_get_string (a->theme, "name");
  for (GtkWidget *c = gtk_widget_get_first_child (a->themes); c; c = gtk_widget_get_next_sibling (c)) {
    GtkWidget *card = gtk_flow_box_child_get_child (GTK_FLOW_BOX_CHILD (c));
    const char *id = g_object_get_data (G_OBJECT (card), "ns-theme");
    if (!g_strcmp0 (id, name))
      gtk_widget_add_css_class (card, "ns-picked");
    else
      gtk_widget_remove_css_class (card, "ns-picked");
    g_autofree char *thumb = ns_wallpaper_theme_thumb (id);
    ns_wallpaper_thumb_set (g_object_get_data (G_OBJECT (card), "ns-pic"), thumb);
  }
  previews_css (a);

  /* Colours: a glass theme fixes them (always dark, gold), greyed with the reason */
  gboolean fixed = ns_look_theme_is_glass (name);
  GtkWidget *sw = ns_row_get_switch (a->dark);
  g_settings_unbind (sw, "active");
  if (fixed)
    ns_switch_quiet (sw, TRUE);          /* the theme is dark, whatever the setting says */
  else
    g_settings_bind_with_mapping (a->iface, "color-scheme", sw, "active", G_SETTINGS_BIND_DEFAULT, dark_get, dark_set,
                                  NULL, NULL);
  gtk_widget_set_sensitive (a->dark, !fixed);
  ns_row_set_subtitle (a->dark, fixed ? _ ("Always dark with this theme") : _ ("Dark backgrounds for apps and the system"));
  gtk_widget_set_sensitive (a->accent, !fixed);
  gtk_widget_set_sensitive (a->accent_pick, !fixed);
  ns_row_set_subtitle (a->accent, fixed ? _ ("Gold with this theme") : NULL);
}

static void
aspect_changed (GSettings *s, const char *key, AdwNavigationPage *page)
{
  Aspect *a = g_object_get_data (G_OBJECT (page), "ns-aspect");
  themes_show (a);
}

static void
theme_picked (GtkFlowBox *flow, GtkFlowBoxChild *child, Aspect *a)
{
  const char *id = g_object_get_data (G_OBJECT (gtk_flow_box_child_get_child (child)), "ns-theme");
  g_autofree char *now = g_settings_get_string (a->theme, "name");
  if (!g_strcmp0 (id, now))
    return;
  g_settings_set_string (a->theme, "name", id);
  ns_toast (_ ("Theme applied"));
}

static int
theme_rank (const char *id)
{
  for (guint i = 0; i < G_N_ELEMENTS (theme_order); i++)
    if (!g_strcmp0 (theme_order[i][0], id))
      return i;
  return G_N_ELEMENTS (theme_order);
}

static int
theme_cmp (gconstpointer x, gconstpointer y)
{
  const char *a = *(const char **) x, *b = *(const char **) y;
  int d = theme_rank (a) - theme_rank (b);
  return d ? d : g_strcmp0 (a, b);
}

/* the name a theme shows on the page (theme_order), or its id */
static char *
theme_title (const char *id)
{
  int rank = theme_rank (id);
  if (rank < (int) G_N_ELEMENTS (theme_order))
    return g_strdup (_ (theme_order[rank][1]));
  char *own = g_strdup (id);
  own[0] = g_ascii_toupper (own[0]);
  return own;
}

static GtkWidget *
theme_card (const char *id)
{
  GtkWidget *v = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
  gtk_widget_add_css_class (v, "ns-theme-card");
  g_autofree char *cls = g_strconcat ("ns-theme-", id, NULL);
  gtk_widget_add_css_class (v, cls);
  g_object_set_data_full (G_OBJECT (v), "ns-theme", g_strdup (id), g_free);
  GtkWidget *frame = gtk_overlay_new ();
  gtk_widget_set_overflow (frame, GTK_OVERFLOW_HIDDEN);
  gtk_widget_add_css_class (frame, "ns-theme-frame");
  GtkWidget *pic = ns_wallpaper_thumb (NULL, 128, 96);   /* two a line in a 360 px window, with the card around them */
  g_object_set_data (G_OBJECT (v), "ns-pic", pic);
  gtk_overlay_set_child (GTK_OVERLAY (frame), pic);
  /* the preview: a card of the theme with a line of text and a switch that is on */
  GtkWidget *mini = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_add_css_class (mini, "ns-mini");
  gtk_widget_set_valign (mini, GTK_ALIGN_END);
  GtkWidget *line = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (line, "ns-mini-line");
  gtk_widget_set_hexpand (line, TRUE);
  gtk_widget_set_valign (line, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (mini), line);
  GtkWidget *pill = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_add_css_class (pill, "ns-mini-pill");
  gtk_widget_set_valign (pill, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (mini), pill);
  gtk_overlay_add_overlay (GTK_OVERLAY (frame), mini);
  gtk_box_append (GTK_BOX (v), frame);
  g_autofree char *title = theme_title (id);
  GtkWidget *l = gtk_label_new (title);
  gtk_widget_add_css_class (l, "neo-row-title");
  gtk_label_set_ellipsize (GTK_LABEL (l), PANGO_ELLIPSIZE_END);
  gtk_box_append (GTK_BOX (v), l);
  return v;
}

/* Theme: a card per theme the schema lists, a live preview each; a tap applies it at once (ns-look.c follows the
 * setting: Phosh's sheet, libneo, the wallpaper when it is the theme's own, the icons) */
static GtkWidget *
theme_grid (Aspect *a)
{
  GtkWidget *flow = gtk_flow_box_new ();
  gtk_widget_add_css_class (flow, "ns-theme-grid");
  gtk_flow_box_set_selection_mode (GTK_FLOW_BOX (flow), GTK_SELECTION_NONE);
  gtk_flow_box_set_homogeneous (GTK_FLOW_BOX (flow), TRUE);
  gtk_flow_box_set_min_children_per_line (GTK_FLOW_BOX (flow), 2);
  gtk_flow_box_set_max_children_per_line (GTK_FLOW_BOX (flow), 2);
  gtk_flow_box_set_column_spacing (GTK_FLOW_BOX (flow), 12);
  gtk_flow_box_set_row_spacing (GTK_FLOW_BOX (flow), 12);
  gtk_flow_box_set_activate_on_single_click (GTK_FLOW_BOX (flow), TRUE);
  GSettingsSchema *schema = NULL;
  g_object_get (a->theme, "settings-schema", &schema, NULL);
  g_autoptr (GSettingsSchemaKey) k = g_settings_schema_get_key (schema, "name");
  g_settings_schema_unref (schema);
  g_autoptr (GVariant) range = g_settings_schema_key_get_range (k);
  g_autoptr (GVariant) values = NULL;
  g_variant_get (range, "(&sv)", NULL, &values);
  gsize n = 0;
  g_autofree const char **ids = g_variant_get_strv (values, &n);
  qsort (ids, n, sizeof *ids, theme_cmp);
  for (gsize i = 0; i < n; i++)
    gtk_flow_box_append (GTK_FLOW_BOX (flow), theme_card (ids[i]));
  g_signal_connect (flow, "child-activated", G_CALLBACK (theme_picked), a);
  return flow;
}

static void fonts_fill (GtkWidget *group);

static void
fonts_reset (GtkWidget *row, gpointer data)
{
  g_autofree char *name = g_settings_get_string (fonts_theme (), "name");
  neo_theme_fonts_reset (fonts_theme (), name);
  ns_toast (_ ("Theme fonts restored"));
}

static gboolean
fonts_refill (gpointer group)
{
  g_object_set_data (G_OBJECT (group), "ns-fonts-idle", NULL);
  fonts_fill (group);
  return G_SOURCE_REMOVE;
}

/* the theme or its fonts changed (here or elsewhere): the rows again, after the handler that changed them */
static void
fonts_changed (GSettings *s, const char *key, GtkWidget *group)
{
  if (g_object_get_data (G_OBJECT (group), "ns-fonts-idle"))
    return;
  guint id = g_idle_add_full (G_PRIORITY_DEFAULT, fonts_refill, g_object_ref (group), g_object_unref);
  g_object_set_data (G_OBJECT (group), "ns-fonts-idle", GUINT_TO_POINTER (id));
}

/* the theme in force's three fonts, then «Ripristina» (greyed while they are the theme's own) */
static void
fonts_fill (GtkWidget *group)
{
  static const char *const roles[][2] = { { N_ ("Display font"), "display" }, { N_ ("Body font"), "body" },
                                          { N_ ("Mono font"), "mono" } };
  ns_group_clear (group);
  g_autofree char *name = g_settings_get_string (fonts_theme (), "name");
  for (guint i = 0; i < G_N_ELEMENTS (roles); i++)
    font_row (group, _ (roles[i][0]), roles[i][1]);
  g_autofree char *title = theme_title (name);
  g_autofree char *label = g_strdup_printf (_ ("Restore %s fonts"), title);
  GtkWidget *reset = ns_row_button (group, label, FALSE, fonts_reset, NULL);
  gtk_widget_set_sensitive (reset, neo_theme_fonts_custom (fonts_theme (), name));
}

/* Text and icons: the theme in force's three fonts (each theme keeps its own) and their reset, the size, the icon
 * theme and the home screen's icon shape */
void
ns_page_text_icons (GtkWidget *row, gpointer data)
{
  GtkWidget *c;
  AdwNavigationPage *page = ns_page_new (_ ("Text and icons"), &c);
  GSettings *iface = ns_page_settings (page, "org.gnome.desktop.interface");
  GSettings *look = ns_page_settings (page, "de.yesman.GnomePhone.Theme");
  if (look && ns_has_key (look, "fonts")) {
    GtkWidget *fonts = ns_group (c, _ ("Theme fonts"));
    fonts_fill (fonts);
    g_signal_connect_object (look, "changed::name", G_CALLBACK (fonts_changed), fonts, 0);
    g_signal_connect_object (look, "changed::fonts", G_CALLBACK (fonts_changed), fonts, 0);
  }
  GtkWidget *g = ns_group (c, _ ("Size"));
  font_size_row (g, iface);
  g = ns_group (c, _ ("Icons"));
  icon_theme_row (g, page, iface);
  GSettings *neo = ns_page_settings (page, "de.yesman.neo");
  if (neo)
    ns_row_choice (g, _ ("Icon shape"), neo, "icon-shape", shape_values, shape_labels);
  ns_push (page);
}

/* Appearance: Theme (cards), Wallpaper (one row, its picker a page of its own), Colours
 * (dark mode and the accent, greyed where the theme fixes them) and a row to Text and icons */
void
ns_page_wallpaper (GtkWidget *row, gpointer data)
{
  GtkWidget *c;
  AdwNavigationPage *page = ns_page_new (_ ("Appearance"), &c);
  Aspect *a = g_new0 (Aspect, 1);
  a->css = gtk_css_provider_new ();
  gtk_style_context_add_provider_for_display (gdk_display_get_default (), GTK_STYLE_PROVIDER (a->css),
                                              GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  g_object_set_data_full (G_OBJECT (page), "ns-aspect", a, (GDestroyNotify) aspect_free);
  a->bg = ns_page_settings (page, "org.gnome.desktop.background");
  a->iface = ns_page_settings (page, "org.gnome.desktop.interface");
  a->theme = ns_page_settings (page, "de.yesman.GnomePhone.Theme");

  GtkWidget *g;
  if (a->theme) {
    g = ns_group (c, _ ("Theme"));
    a->themes = theme_grid (a);
    ns_row_widget (g, NULL, a->themes);
  }

  g = ns_group (c, _ ("Wallpaper"));
  ns_wallpaper_row (g);

  g = ns_group (c, _ ("Colours"));
  a->dark = dark_row (g, a->iface);
  a->accent = ns_row (g, NULL, NULL, _ ("Accent colour"), NULL);
  a->accent_pick = ns_row_widget (g, NULL, accent_picker (a->iface));

  g = ns_group (c, NULL);
  page_row (g, "preferences-desktop-font-symbolic", "orange", _ ("Text and icons"), _ ("Fonts • Size • Icons"),
            ns_page_text_icons);

  const char *const keys[] = { "changed::name", "changed::day-look", "changed::night-look" };
  for (guint i = 0; a->theme && i < G_N_ELEMENTS (keys); i++)
    g_signal_connect_object (a->theme, keys[i], G_CALLBACK (aspect_changed), page, 0);
  g_signal_connect_object (a->iface, "changed::color-scheme", G_CALLBACK (aspect_changed), page, 0);
  if (a->bg)
    g_signal_connect_object (a->bg, "changed", G_CALLBACK (aspect_changed), page, 0);
  if (a->themes)
    themes_show (a);
  else {
    /* no theme schema: the colours are the owner's */
    ns_row_set_subtitle (a->dark, _ ("Dark backgrounds for apps and the system"));
  }
  ns_push (page);
}

/* ---- Home screen (Neo) ---- */



typedef struct {
  char *id, *title;
} PackName;

static void
pack_name_free (PackName *p)
{
  g_free (p->id);
  g_free (p->title);
  g_free (p);
}

static int
pack_name_cmp (gconstpointer a, gconstpointer b)
{
  return g_utf8_collate ((*(PackName **) a)->title, (*(PackName **) b)->title);
}

/* the icon packs installed, as neo-launcher finds them (icons.c icons_list_packs): neo-launcher/iconpacks in the
 * user's data dir, then in each system data dir, the first of a name winning; a pack is a folder with a
 * gnome-map.json, named by its pack.json's "title" */
static GPtrArray *
icon_packs (void)
{
  GPtrArray *packs = g_ptr_array_new_with_free_func ((GDestroyNotify) pack_name_free);
  g_autoptr (GHashTable) seen = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  g_autoptr (GStrvBuilder) db = g_strv_builder_new ();
  g_strv_builder_take (db, g_build_filename (g_get_user_data_dir (), "neo-launcher", "iconpacks", NULL));
  for (const char *const *s = g_get_system_data_dirs (); *s; s++)
    g_strv_builder_take (db, g_build_filename (*s, "neo-launcher", "iconpacks", NULL));
  g_auto (GStrv) dirs = g_strv_builder_end (db);

  for (guint i = 0; dirs[i]; i++) {
    g_autoptr (GDir) d = g_dir_open (dirs[i], 0, NULL);
    for (const char *n; d && (n = g_dir_read_name (d));) {
      g_autofree char *map = g_build_filename (dirs[i], n, "gnome-map.json", NULL);
      if (g_hash_table_contains (seen, n) || !g_file_test (map, G_FILE_TEST_EXISTS))
        continue;
      g_hash_table_add (seen, g_strdup (n));
      g_autofree char *meta = g_build_filename (dirs[i], n, "pack.json", NULL);
      g_autoptr (JsonParser) parser = json_parser_new ();
      JsonNode *root = json_parser_load_from_file (parser, meta, NULL) ? json_parser_get_root (parser) : NULL;
      JsonObject *o = root && JSON_NODE_HOLDS_OBJECT (root) ? json_node_get_object (root) : NULL;
      const char *title = o ? json_object_get_string_member_with_default (o, "title", NULL) : NULL;
      PackName *p = g_new0 (PackName, 1);
      p->id = g_strdup (n);
      p->title = g_strdup (title && *title ? title : n);
      g_ptr_array_add (packs, p);
    }
  }
  g_ptr_array_sort (packs, pack_name_cmp);
  return packs;
}

/* the icon themes installed (freedesktop: icons/<theme>/index.theme in the user's data dir, ~/.icons, then each system
 * data dir, the first of a name winning), as org.gnome.desktop.interface icon-theme names them: a theme with icon
 * directories (not a cursor theme), not Hidden, or the setting's own default (Adwaita marks itself Hidden); named by
 * its index.theme's Name */
static GPtrArray *
icon_themes (GSettings *iface)
{
  GPtrArray *themes = g_ptr_array_new_with_free_func ((GDestroyNotify) pack_name_free);
  g_autoptr (GHashTable) seen = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  g_autoptr (GVariant) def = g_settings_get_default_value (iface, "icon-theme");
  const char *fallback = def ? g_variant_get_string (def, NULL) : NULL;
  g_autoptr (GStrvBuilder) db = g_strv_builder_new ();
  g_strv_builder_take (db, g_build_filename (g_get_user_data_dir (), "icons", NULL));
  g_strv_builder_take (db, g_build_filename (g_get_home_dir (), ".icons", NULL));
  for (const char *const *s = g_get_system_data_dirs (); *s; s++)
    g_strv_builder_take (db, g_build_filename (*s, "icons", NULL));
  g_auto (GStrv) dirs = g_strv_builder_end (db);

  for (guint i = 0; dirs[i]; i++) {
    g_autoptr (GDir) d = g_dir_open (dirs[i], 0, NULL);
    for (const char *n; d && (n = g_dir_read_name (d));) {
      g_autofree char *index = g_build_filename (dirs[i], n, "index.theme", NULL);
      g_autoptr (GKeyFile) kf = g_key_file_new ();
      if (g_hash_table_contains (seen, n) || !g_key_file_load_from_file (kf, index, G_KEY_FILE_NONE, NULL))
        continue;
      g_hash_table_add (seen, g_strdup (n));
      g_autofree char *icon_dirs = g_key_file_get_string (kf, "Icon Theme", "Directories", NULL);
      gboolean hidden = g_key_file_get_boolean (kf, "Icon Theme", "Hidden", NULL);
      if (!icon_dirs || !*icon_dirs || (hidden && g_strcmp0 (n, fallback) != 0))
        continue;
      g_autofree char *title = g_key_file_get_locale_string (kf, "Icon Theme", "Name", NULL, NULL);
      PackName *p = g_new0 (PackName, 1);
      p->id = g_strdup (n);
      p->title = g_strdup (title && *title ? title : n);
      g_ptr_array_add (themes, p);
    }
  }
  g_ptr_array_sort (themes, pack_name_cmp);
  return themes;
}

/* the Icon theme row: every installed theme (icon_themes); the shell's app grid and the apps follow the setting live */
static void
icon_theme_row (GtkWidget *group, AdwNavigationPage *page, GSettings *iface)
{
  g_autoptr (GPtrArray) themes = icon_themes (iface);
  GStrvBuilder *vb = g_strv_builder_new (), *lb = g_strv_builder_new ();
  for (guint i = 0; i < themes->len; i++) {
    PackName *p = themes->pdata[i];
    g_strv_builder_add (vb, p->id);
    g_strv_builder_add (lb, p->title);
  }
  char **values = g_strv_builder_end (vb), **labels = g_strv_builder_end (lb);
  g_strv_builder_unref (vb);
  g_strv_builder_unref (lb);
  g_object_set_data_full (G_OBJECT (page), "icon-themes", values, (GDestroyNotify) g_strfreev);
  g_object_set_data_full (G_OBJECT (page), "icon-theme-labels", labels, (GDestroyNotify) g_strfreev);
  ns_row_choice (group, _ ("Icon theme"), iface, "icon-theme", (const char *const *) values, (const char *const *) labels);
}

/* ---- Home screen: the layout ---- */

/* the grids One UI offers (columns × rows); Launcher3's 5 × 5 is the default. On a 360 dp phone these are what fit
 * the launcher's 56 dp icons with their labels: 6 columns would leave a 57 dp cell, 7 rows an 83 dp one under the
 * 85 dp an icon and its label take. */
static const int grid_sizes[][2] = { { 4, 5 }, { 4, 6 }, { 5, 5 }, { 5, 6 } };
static const char *const grid_labels[] = { "4 × 5", "4 × 6", "5 × 5", "5 × 6", NULL };
static const int drawer_sizes[] = { 4, 5 };
static const char *const drawer_labels[] = { N_ ("4 columns"), N_ ("5 columns"), NULL };
/* the icons' size, of Launcher3's 56 dp: 110 % is the most a 5-column cell holds (the press grows it by 10 %) */
static const double icon_scales[] = { 0.8, 0.9, 1.0, 1.1 };
static const char *const icon_labels[] = { "80%", "90%", "100%", "110%", NULL };

typedef struct {
  GSettings *neo;
  GtkWidget *grid, *drawer, *icons, *drawer_icons;
} Layout;

static void
layout_free (Layout *l)
{
  g_signal_handlers_disconnect_by_data (l->neo, l);
  g_object_unref (l->neo);
  g_free (l);
}

/* a pick row's choice, or `other` (a value set elsewhere, not one of the choices) as its subtitle */
static void
pick_show (GtkWidget *row, guint i, guint n, const char *other)
{
  ns_row_pick_select (row, i);
  if (i >= n)
    ns_row_set_subtitle (row, other);
}

static guint
scale_index (double v)
{
  for (guint i = 0; i < G_N_ELEMENTS (icon_scales); i++)
    if (fabs (icon_scales[i] - v) < 0.005)
      return i;
  return G_N_ELEMENTS (icon_scales);
}

static void
layout_show (Layout *l)
{
  int cols = g_settings_get_int (l->neo, "desktop-grid-columns"), rows = g_settings_get_int (l->neo, "desktop-grid-rows");
  guint i = 0;
  while (i < G_N_ELEMENTS (grid_sizes) && (grid_sizes[i][0] != cols || grid_sizes[i][1] != rows))
    i++;
  g_autofree char *grid = g_strdup_printf ("%d × %d", cols, rows);
  pick_show (l->grid, i, G_N_ELEMENTS (grid_sizes), grid);

  int dcols = g_settings_get_int (l->neo, "drawer-grid-columns");
  for (i = 0; i < G_N_ELEMENTS (drawer_sizes) && drawer_sizes[i] != dcols; i++)
    ;
  g_autofree char *drawer = g_strdup_printf (ngettext ("%d column", "%d columns", dcols), dcols);
  pick_show (l->drawer, i, G_N_ELEMENTS (drawer_sizes), drawer);

  GtkWidget *sizes[] = { l->icons, l->drawer_icons };
  const char *keys[] = { "desktop-icon-scale", "drawer-icon-scale" };
  for (guint k = 0; k < G_N_ELEMENTS (keys); k++) {
    if (!sizes[k])
      continue;
    double v = g_settings_get_double (l->neo, keys[k]);
    g_autofree char *pct = g_strdup_printf ("%.0f%%", v * 100);
    pick_show (sizes[k], scale_index (v), G_N_ELEMENTS (icon_scales), pct);
  }
}

static void
grid_picked (GtkWidget *row, guint i, gpointer data)
{
  /* columns and rows in one change, so that the launcher lays its pages out once (a separate object: delay-apply
   * mode stays on the object it is set on) */
  g_autoptr (GSettings) s = g_settings_new ("de.yesman.neo");
  g_settings_delay (s);
  g_settings_set_int (s, "desktop-grid-columns", grid_sizes[i][0]);
  g_settings_set_int (s, "desktop-grid-rows", grid_sizes[i][1]);
  g_settings_apply (s);
}

static void
drawer_picked (GtkWidget *row, guint i, gpointer data)
{
  Layout *l = data;
  g_settings_set_int (l->neo, "drawer-grid-columns", drawer_sizes[i]);
}

static void
icons_picked (GtkWidget *row, guint i, gpointer data)
{
  Layout *l = data;
  g_settings_set_double (l->neo, row == l->icons ? "desktop-icon-scale" : "drawer-icon-scale", icon_scales[i]);
}

/* the Layout card: the home screen's grid, icon size and app names, the drawer's grid, icon size and search pill */
static void
layout_group (AdwNavigationPage *page, GtkWidget *c, GSettings *neo)
{
  Layout *l = g_new0 (Layout, 1);
  l->neo = g_object_ref (neo);
  g_object_set_data_full (G_OBJECT (page), "ns-layout", l, (GDestroyNotify) layout_free);
  gboolean sizes = ns_has_key (neo, "desktop-icon-scale") && ns_has_key (neo, "drawer-icon-scale");

  GtkWidget *g = ns_group (c, _ ("Layout"));
  l->grid = ns_row_pick (g, _ ("Home screen grid"), grid_labels, 0, grid_picked, l);
  if (sizes)
    l->icons = ns_row_pick (g, _ ("Home screen icon size"), icon_labels, 0, icons_picked, l);
  GtkWidget *names = ns_row_switch (g, _ ("App names"), _ ("Under the home screen's icons"), NULL, NULL);
  g_settings_bind (neo, "desktop-hide-app-labels", ns_row_get_switch (names), "active",
                   G_SETTINGS_BIND_DEFAULT | G_SETTINGS_BIND_INVERT_BOOLEAN);
  l->drawer = ns_row_pick (g, _ ("App drawer grid"), drawer_labels, 0, drawer_picked, l);
  if (sizes)
    l->drawer_icons = ns_row_pick (g, _ ("App drawer icon size"), icon_labels, 0, icons_picked, l);
  ns_row_switch (g, _ ("Search bar in the app drawer"), NULL, neo, "search-drawer-enabled");

  static const char *const keys[] = { "changed::desktop-grid-columns", "changed::desktop-grid-rows",
                                      "changed::drawer-grid-columns", "changed::desktop-icon-scale",
                                      "changed::drawer-icon-scale" };
  for (guint i = 0; i < G_N_ELEMENTS (keys); i++)
    g_signal_connect_swapped (neo, keys[i], G_CALLBACK (layout_show), l);
  layout_show (l);
}

/* Running apps (Phosh, mobi.phosh.shell max-unpinned-apps): at most that many apps that are not pinned run; the
 * least recently used closes when one more starts. A card of the overview pulled down pins its app. The row's bounds
 * are the key's own range in the schema. */
static void
running_apps_group (AdwNavigationPage *page, GtkWidget *c)
{
  GSettings *shell = ns_page_settings (page, "mobi.phosh.shell");
  if (!shell || !ns_has_key (shell, "max-unpinned-apps"))
    return;
  GSettingsSchema *schema = NULL;
  g_object_get (shell, "settings-schema", &schema, NULL);
  g_autoptr (GSettingsSchemaKey) key = g_settings_schema_get_key (schema, "max-unpinned-apps");
  g_settings_schema_unref (schema);
  g_autoptr (GVariant) range = g_settings_schema_key_get_range (key);
  const char *type = NULL;
  g_autoptr (GVariant) bounds = NULL;
  g_variant_get (range, "(&sv)", &type, &bounds);
  int lo = 0, hi = 0;
  if (g_strcmp0 (type, "range") == 0)
    g_variant_get (bounds, "(ii)", &lo, &hi);
  GtkWidget *g = ns_group (c, _ ("Running apps"));
  ns_row_spin (g, _ ("Running apps not pinned"), shell, "max-unpinned-apps", lo, hi);
}

/* The home screen is neo-launcher. It follows de.yesman.neo live: the layout keys (main.c layout_read: the grid,
 * the icons' sizes, app names, the drawer's columns and search pill) lay it out again, a smaller grid moving the icons
 * it has no cell for to the next free one (model.c model_set_grid), and the icon keys (icons.c) draw its icons again
 * (tiles.c tiles_reload_icons).
 *
 * Not on this page, and why: the dock's icons (dock-num-icons: the dock keeps Launcher3's 5 cells whatever the grid),
 * the clock widget (home-widgets: always on the first page) and "Home gesture opens" (launcher: gnome-phone's home
 * gesture always shows Neo); the launcher reads none of them. */
void
ns_page_home (GtkWidget *row, gpointer data)
{
  GSettings *neo = ns_settings ("de.yesman.neo");
  if (!neo)
    return;
  GtkWidget *c;
  AdwNavigationPage *page = ns_page_new (_ ("Home screen"), &c);
  g_object_set_data_full (G_OBJECT (page), "neo", neo, g_object_unref);

  /* icon packs: what is installed */
  GStrvBuilder *vb = g_strv_builder_new (), *lb = g_strv_builder_new ();
  g_strv_builder_add (vb, "");
  g_strv_builder_add (lb, N_ ("None (theme icons)"));
  g_autoptr (GPtrArray) packs = icon_packs ();
  for (guint i = 0; i < packs->len; i++) {
    PackName *p = packs->pdata[i];
    g_strv_builder_add (vb, p->id);
    g_strv_builder_add (lb, p->title);
  }
  char **values = g_strv_builder_end (vb), **labels = g_strv_builder_end (lb);
  g_strv_builder_unref (vb);
  g_strv_builder_unref (lb);
  g_object_set_data_full (G_OBJECT (page), "packs", values, (GDestroyNotify) g_strfreev);
  g_object_set_data_full (G_OBJECT (page), "pack-labels", labels, (GDestroyNotify) g_strfreev);
  layout_group (page, c, neo);
  running_apps_group (page, c);
  GtkWidget *g = ns_group (c, _ ("Icons"));
  ns_row_choice (g, _ ("Icon pack"), neo, "icon-pack", (const char *const *) values, (const char *const *) labels);
  ns_row_choice (g, _ ("Icon shape"), neo, "icon-shape", shape_values, shape_labels);
  ns_row_switch (g, _ ("Wrap unthemed icons"), _ ("Icons the pack does not cover get its background"), neo,
                 "icon-wrap-unthemed");
  if (ns_has_key (neo, "icon-shape-legacy"))
    ns_row_switch (g, _ ("Shape legacy icons"), _ ("Icons without pack art on a shaped background"), neo,
                   "icon-shape-legacy");

  g = ns_group (c, NULL);
  page_row (g, "preferences-desktop-wallpaper-symbolic", "pink", _ ("Appearance"), _ ("Theme • Wallpaper"),
            ns_page_wallpaper);
  ns_push (page);
}

/* ---- General management ---- */

void
ns_page_general (GtkWidget *row, gpointer data)
{
  GtkWidget *c;
  AdwNavigationPage *page = ns_page_new (_ ("General management"), &c);
  GtkWidget *g = ns_group (c, NULL);
  page_row (g, "preferences-desktop-locale-symbolic", "violet", _ ("Language and region"), _ ("Language • Formats"),
            ns_page_language);
  page_row (g, "preferences-system-time-symbolic", "blue", _ ("Date and time"), _ ("Automatic time • Time zone"),
            ns_page_datetime);
  page_row (g, "input-keyboard-symbolic", "grey", _ ("Keyboard"), _ ("On-screen keyboard • Layouts"), ns_page_keyboard);
  page_row (g, "input-mouse-symbolic", "grey", _ ("Mouse and touchpad"), _ ("Pointer speed • Hardware keyboard"),
            ns_page_mouse);
  g = ns_group (c, NULL);
  page_row (g, "system-users-symbolic", "orange", _ ("Users"), _ ("Your account • Password"), ns_page_users);
  page_row (g, "view-grid-symbolic", "blue", _ ("Default apps"), _ ("Browser • Email • Music"), ns_page_default_apps);
  ns_push (page);
}

/* ---- About phone ---- */

static char *
first_line_after (const char *file, const char *key)
{
  g_autofree char *t = NULL;
  if (!g_file_get_contents (file, &t, NULL, NULL))
    return NULL;
  g_auto (GStrv) lines = g_strsplit (t, "\n", -1);
  for (guint i = 0; lines[i]; i++)
    if (g_str_has_prefix (lines[i], key)) {
      char *v = g_strstrip (g_strdup (lines[i] + strlen (key)));
      if (*v == '"' && v[strlen (v) - 1] == '"') {
        v[strlen (v) - 1] = 0;
        memmove (v, v + 1, strlen (v));
      }
      return v;
    }
  return NULL;
}

static void
pretty_got (GObject *src, GAsyncResult *res, gpointer name)
{
  g_autoptr (GVariant) v = g_dbus_connection_call_finish (G_DBUS_CONNECTION (src), res, NULL);
  g_autoptr (GVariant) hn = NULL;
  if (v)
    g_variant_get (v, "(v)", &hn);
  const char *pretty = hn ? g_variant_get_string (hn, NULL) : "";
  if (*pretty)
    gtk_label_set_text (GTK_LABEL (name), pretty);
  g_object_unref (name);
}

void
ns_page_about (GtkWidget *row, gpointer data)
{
  GtkWidget *c;
  AdwNavigationPage *page = ns_page_new (_ ("About phone"), &c);

  g_autofree char *model = NULL;
  g_file_get_contents ("/sys/firmware/devicetree/base/model", &model, NULL, NULL);
  if (model)
    g_strstrip (model);

  /* the head: the phone's name and model, big */
  GtkWidget *head = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
  gtk_widget_add_css_class (head, "ns-about-head");
  GtkWidget *name = gtk_label_new (g_get_host_name ());
  gtk_widget_add_css_class (name, "neo-large-title");
  GtkWidget *ml = gtk_label_new (model ? model : "");
  gtk_widget_add_css_class (ml, "neo-row-sub");
  gtk_box_append (GTK_BOX (head), name);
  gtk_box_append (GTK_BOX (head), ml);
  gtk_box_append (GTK_BOX (c), head);
  g_autoptr (GDBusConnection) bus = g_bus_get_sync (G_BUS_TYPE_SYSTEM, NULL, NULL);
  if (bus)
    g_dbus_connection_call (bus, "org.freedesktop.hostname1", "/org/freedesktop/hostname1",
                            "org.freedesktop.DBus.Properties", "Get",
                            g_variant_new ("(ss)", "org.freedesktop.hostname1", "PrettyHostname"),
                            G_VARIANT_TYPE ("(v)"), G_DBUS_CALL_FLAGS_NONE, 3000, NULL, pretty_got,
                            g_object_ref (name));

  GtkWidget *g = ns_group (c, NULL);
  g_autofree char *os = first_line_after ("/etc/os-release", "PRETTY_NAME=");
  struct utsname u;
  uname (&u);
  ns_row_info (g, _ ("Operating system"), os);
  ns_row_info (g, _ ("Kernel"), u.release);
  g_autofree char *mem = first_line_after ("/proc/meminfo", "MemTotal:");
  g_autofree char *memh = mem ? g_format_size_full ((guint64) g_ascii_strtoull (mem, NULL, 10) * 1024,
                                                    G_FORMAT_SIZE_IEC_UNITS) : NULL;
  ns_row_info (g, _ ("Memory"), memh);
  g_autoptr (GFile) root = g_file_new_for_path ("/");
  g_autoptr (GFileInfo) fi = g_file_query_filesystem_info (root, G_FILE_ATTRIBUTE_FILESYSTEM_SIZE ","
                                                           G_FILE_ATTRIBUTE_FILESYSTEM_FREE, NULL, NULL);
  g_autofree char *st = NULL;
  if (fi) {
    g_autofree char *size = g_format_size (g_file_info_get_attribute_uint64 (fi, G_FILE_ATTRIBUTE_FILESYSTEM_SIZE));
    g_autofree char *free_ = g_format_size (g_file_info_get_attribute_uint64 (fi, G_FILE_ATTRIBUTE_FILESYSTEM_FREE));
    st = g_strdup_printf (_ ("%s free of %s"), free_, size);
  }
  ns_row_info (g, _ ("Storage"), st);
  g_autofree char *cpus = g_strdup_printf (ngettext ("%u core", "%u cores", g_get_num_processors ()), g_get_num_processors ());
  ns_row_info (g, _ ("Processor"), cpus);

  g = ns_group (c, NULL);
  page_row (g, NULL, NULL, _ ("Software information"), _ ("Phone name • Versions"), ns_page_software);
  ns_push (page);
}
