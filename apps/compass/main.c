/* Compass: which way the phone points, on a drawn compass rose, and where you are. The dial is the GJS
 * de.yesman.Compass's (yesman gnome/compass), in the look's colours and type; the page is libneo's.
 *
 * The heading comes from iio-sensor-proxy (net.hadess.SensorProxy.Compass, fed by the sensor hub's
 * bcm4775-compass); the dial turns so its N points at magnetic north. The position comes from GeoClue.
 *
 * Both are claimed only while the window is in front: in the background the sensor hub stops streaming (several
 * DSP and CPU wakeups a second) and the GPS is let go. iio-sensor-proxy crashes on a quick claim / release / claim
 * of the compass, so the sensor is released only after 3 s in the background, and coming back within that time
 * keeps it. */
#include <glib/gi18n.h>
#include <locale.h>
#include <math.h>
#include <neo.h>

#define APP_ID      "de.yesman.Compass"
#define SENSOR_BUS  "net.hadess.SensorProxy"
#define SENSOR_PATH "/net/hadess/SensorProxy/Compass"
#define SENSOR_IF   "net.hadess.SensorProxy.Compass"
#define GEO_BUS     "org.freedesktop.GeoClue2"
#define GEO_MANAGER "/org/freedesktop/GeoClue2/Manager"
#define RELEASE_S   3
/* the needle closes 15 % of the gap per 60 Hz frame in the GJS app; as a time constant it is the same at 120 Hz */
#define EASE_TAU_US 102600.0
#define GEO_EXACT   8          /* GClueAccuracyLevel: exact (the dial prints tenths of a second) */

/* a compass point's letters (NC_ in the tables) in the reader's language */
#define POINT(s)    g_dpgettext2 (GETTEXT_PACKAGE, "compass point", (s))

static const char *const NAMES[] = {NC_ ("compass point", "N"), NC_ ("compass point", "NE"),
                                    NC_ ("compass point", "E"), NC_ ("compass point", "SE"),
                                    NC_ ("compass point", "S"), NC_ ("compass point", "SW"),
                                    NC_ ("compass point", "W"), NC_ ("compass point", "NW")};

typedef struct {
  GtkWidget    *win, *stack, *area, *place;   /* place: the row that says where you are */
  gboolean      active;         /* in front: the sensor and the GPS are wanted */
  guint         release_id;

  GDBusProxy   *sensor;
  gboolean      sensor_asked;   /* the proxy is being made */
  gboolean      claimed;
  double        heading;        /* degrees, < 0 = no reading yet */
  double        shown;          /* where the dial is drawn, easing towards heading */
  guint         tick_id;
  gint64        last_frame;

  GDBusConnection *system;
  char         *geo_client;     /* the GeoClue client object, while started */
  guint         geo_signal;
  gboolean      geo_asked;
  gboolean      have_position;
} Compass;

static void claim (Compass *c);
static void release (Compass *c);
static void geo_start (Compass *c);
static void geo_stop (Compass *c);

/* ---- the needle: eased towards the reading at the display's rate, only while it is still moving ---- */

static gboolean
on_tick (GtkWidget *w, GdkFrameClock *clock, gpointer data)
{
  Compass *c = data;
  gint64 now = gdk_frame_clock_get_frame_time (clock);
  double dt = c->last_frame ? (double) (now - c->last_frame) : 16667.0;
  c->last_frame = now;

  double diff = fmod (c->heading - c->shown + 540.0, 360.0) - 180.0;   /* the short way round */
  if (fabs (diff) <= 0.05) {
    c->shown = c->heading;
    gtk_widget_queue_draw (c->area);
    c->tick_id = 0;
    c->last_frame = 0;
    return G_SOURCE_REMOVE;
  }
  c->shown = fmod (c->shown + diff * (1.0 - exp (-dt / EASE_TAU_US)) + 360.0, 360.0);
  gtk_widget_queue_draw (c->area);
  return G_SOURCE_CONTINUE;
}

static void
start_tick (Compass *c)
{
  if (!c->tick_id && c->active && c->heading >= 0)
    c->tick_id = gtk_widget_add_tick_callback (c->area, on_tick, c, NULL);
}

static void
stop_tick (Compass *c)
{
  if (c->tick_id)
    gtk_widget_remove_tick_callback (c->area, c->tick_id);
  c->tick_id = 0;
  c->last_frame = 0;
}

/* ---- the sensor ---- */

static void
on_sensor_props (GDBusProxy *proxy, GVariant *changed, GStrv invalidated, gpointer data)
{
  Compass *c = data;
  double h;

  if (!g_variant_lookup (changed, "CompassHeading", "d", &h) || h < 0)   /* -1: not known yet */
    return;
  c->heading = h;
  start_tick (c);
}

static void
on_claimed (GObject *src, GAsyncResult *res, gpointer data)
{
  Compass *c = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) ret = g_dbus_proxy_call_finish (G_DBUS_PROXY (src), res, &error);

  if (!ret) {
    c->claimed = FALSE;
    g_message ("compass: claim failed: %s", error->message);
    neo_dialog_alert (c->win, _ ("Could not use the compass"), error->message);
  }
}

static void
claim_call (Compass *c)
{
  if (!c->active || c->claimed || !c->sensor)
    return;
  c->claimed = TRUE;
  g_dbus_proxy_call (c->sensor, "ClaimCompass", NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, on_claimed, c);
}

static void
on_sensor_proxy (GObject *src, GAsyncResult *res, gpointer data)
{
  Compass *c = data;
  g_autoptr (GError) error = NULL;

  c->sensor = g_dbus_proxy_new_for_bus_finish (res, &error);
  c->sensor_asked = FALSE;
  if (!c->sensor) {
    neo_dialog_alert (c->win, _ ("The sensor service does not answer"), error->message);
    return;
  }
  g_autoptr (GVariant) has = g_dbus_proxy_get_cached_property (c->sensor, "HasCompass");
  if (has && !g_variant_get_boolean (has)) {
    gtk_stack_set_visible_child_name (GTK_STACK (c->stack), "none");
    g_clear_object (&c->sensor);
    return;
  }
  g_signal_connect (c->sensor, "g-properties-changed", G_CALLBACK (on_sensor_props), c);
  claim_call (c);
}

static void
claim (Compass *c)
{
  if (c->sensor) {
    claim_call (c);
    return;
  }
  if (c->sensor_asked)
    return;
  c->sensor_asked = TRUE;
  g_dbus_proxy_new_for_bus (G_BUS_TYPE_SYSTEM, G_DBUS_PROXY_FLAGS_NONE, NULL, SENSOR_BUS, SENSOR_PATH, SENSOR_IF,
                            NULL, on_sensor_proxy, c);
}

static void
release (Compass *c)
{
  if (!c->claimed || !c->sensor)
    return;
  c->claimed = FALSE;
  g_dbus_proxy_call (c->sensor, "ReleaseCompass", NULL, G_DBUS_CALL_FLAGS_NONE, 1000, NULL, NULL, NULL);
}

/* ---- where you are: one GeoClue client, started while in front ---- */

static void
geo_failed (Compass *c, const char *what, GError *error)
{
  g_message ("compass: %s: %s", what, error ? error->message : "?");
  if (!c->have_position)
    neo_row_set_sub (c->place, "—");   /* and no popup: refused, off, or no agent to ask */
}

static void
dms (char *out, gsize n, double v, const char *pos, const char *neg)
{
  double a = fabs (v);
  int d = (int) floor (a);
  int m = (int) floor ((a - d) * 60);
  double s = ((a - d) * 60 - m) * 60;

  g_snprintf (out, n, "%d°%02d'%.1f\"%s", d, m, s, v >= 0 ? pos : neg);
}

static void
on_location (GDBusConnection *bus, const char *sender, const char *path, const char *iface, const char *signal,
             GVariant *params, gpointer data)
{
  Compass *c = data;
  const char *old_path, *new_path;
  double lat, lon;
  g_autoptr (GError) error = NULL;

  g_variant_get (params, "(&o&o)", &old_path, &new_path);
  g_autoptr (GVariant) all = g_dbus_connection_call_sync (bus, GEO_BUS, new_path, "org.freedesktop.DBus.Properties",
                                                          "GetAll", g_variant_new ("(s)", "org.freedesktop.GeoClue2.Location"),
                                                          G_VARIANT_TYPE ("(a{sv})"), G_DBUS_CALL_FLAGS_NONE, 2000,
                                                          NULL, &error);
  if (!all) {
    geo_failed (c, "location", error);
    return;
  }
  g_autoptr (GVariant) props = g_variant_get_child_value (all, 0);
  if (g_variant_lookup (props, "Latitude", "d", &lat) && g_variant_lookup (props, "Longitude", "d", &lon)) {
    char la[32], lo[32];
    dms (la, sizeof la, lat, C_ ("compass point", "N"), C_ ("compass point", "S"));
    dms (lo, sizeof lo, lon, C_ ("compass point", "E"), C_ ("compass point", "W"));
    g_autofree char *text = g_strdup_printf ("%s  %s", la, lo);
    neo_row_set_sub (c->place, text);
    c->have_position = TRUE;
  }
}

static gboolean
geo_set (Compass *c, const char *prop, GVariant *value, GError **error)
{
  g_autoptr (GVariant) ret = g_dbus_connection_call_sync (c->system, GEO_BUS, c->geo_client,
                                                          "org.freedesktop.DBus.Properties", "Set",
                                                          g_variant_new ("(ssv)", "org.freedesktop.GeoClue2.Client",
                                                                         prop, value),
                                                          NULL, G_DBUS_CALL_FLAGS_NONE, 2000, NULL, error);
  return ret != NULL;
}

static void
on_geo_started (GObject *src, GAsyncResult *res, gpointer data)
{
  Compass *c = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) ret = g_dbus_connection_call_finish (G_DBUS_CONNECTION (src), res, &error);

  if (!ret)
    geo_failed (c, "start", error);   /* refused, or no agent to ask */
}

static void
on_geo_client (GObject *src, GAsyncResult *res, gpointer data)
{
  Compass *c = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) ret = g_dbus_connection_call_finish (G_DBUS_CONNECTION (src), res, &error);

  c->geo_asked = FALSE;
  if (!ret) {
    geo_failed (c, "client", error);
    return;
  }
  g_variant_get (ret, "(o)", &c->geo_client);
  if (!geo_set (c, "DesktopId", g_variant_new_string (APP_ID), &error) ||
      !geo_set (c, "RequestedAccuracyLevel", g_variant_new_uint32 (GEO_EXACT), &error)) {
    geo_failed (c, "client setup", error);
    g_clear_pointer (&c->geo_client, g_free);
    return;
  }
  c->geo_signal = g_dbus_connection_signal_subscribe (c->system, GEO_BUS, "org.freedesktop.GeoClue2.Client",
                                                      "LocationUpdated", c->geo_client, NULL,
                                                      G_DBUS_SIGNAL_FLAGS_NONE, on_location, c, NULL);
  if (!c->active) {             /* backgrounded while the client was made */
    geo_stop (c);
    return;
  }
  g_dbus_connection_call (c->system, GEO_BUS, c->geo_client, "org.freedesktop.GeoClue2.Client", "Start", NULL,
                          NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, on_geo_started, c);
}

static void
geo_start (Compass *c)
{
  if (c->geo_client || c->geo_asked)
    return;
  if (!c->system) {
    g_autoptr (GError) error = NULL;
    c->system = g_bus_get_sync (G_BUS_TYPE_SYSTEM, NULL, &error);
    if (!c->system) {
      geo_failed (c, "system bus", error);
      return;
    }
  }
  c->geo_asked = TRUE;
  g_dbus_connection_call (c->system, GEO_BUS, GEO_MANAGER, "org.freedesktop.GeoClue2.Manager", "GetClient", NULL,
                          G_VARIANT_TYPE ("(o)"), G_DBUS_CALL_FLAGS_NONE, 5000, NULL, on_geo_client, c);
}

/* GeoClue drops a client whose owner leaves the bus, so this matters only while the app runs in the background */
static void
geo_stop (Compass *c)
{
  if (!c->geo_client)
    return;
  if (c->geo_signal)
    g_dbus_connection_signal_unsubscribe (c->system, c->geo_signal);
  c->geo_signal = 0;
  g_dbus_connection_call (c->system, GEO_BUS, c->geo_client, "org.freedesktop.GeoClue2.Client", "Stop", NULL, NULL,
                          G_DBUS_CALL_FLAGS_NONE, 1000, NULL, NULL, NULL);
  g_dbus_connection_call (c->system, GEO_BUS, GEO_MANAGER, "org.freedesktop.GeoClue2.Manager", "DeleteClient",
                          g_variant_new ("(o)", c->geo_client), NULL, G_DBUS_CALL_FLAGS_NONE, 1000, NULL, NULL, NULL);
  g_clear_pointer (&c->geo_client, g_free);
}

/* ---- in front or not ---- */

static gboolean
on_release_timeout (gpointer data)
{
  Compass *c = data;

  c->release_id = 0;
  if (!c->active) {
    release (c);
    geo_stop (c);
  }
  return G_SOURCE_REMOVE;
}

static void
set_active (Compass *c, gboolean on)
{
  if (on == c->active)
    return;
  c->active = on;
  if (on) {
    g_clear_handle_id (&c->release_id, g_source_remove);
    claim (c);
    geo_start (c);
    start_tick (c);
  } else {
    stop_tick (c);
    if (!c->release_id)
      c->release_id = g_timeout_add_seconds (RELEASE_S, on_release_timeout, c);
  }
}

/* in front = focused and not suspended (the shell covers an app with another or with the lock screen) */
static void
sync_active (Compass *c)
{
  set_active (c, gtk_window_is_active (GTK_WINDOW (c->win)) && !gtk_window_is_suspended (GTK_WINDOW (c->win)));
}

static void
on_window_notify (GObject *win, GParamSpec *pspec, gpointer data)
{
  sync_active (data);
}

static gboolean
on_close (GtkWindow *win, gpointer data)
{
  Compass *c = data;

  g_clear_handle_id (&c->release_id, g_source_remove);
  stop_tick (c);
  release (c);
  geo_stop (c);
  return FALSE;
}

/* ---- the dial ---- */

static double
rad (double d)
{
  return d * G_PI / 180.0;
}

/* text along the dial, `size` px, centred on its own middle at `dist` from the centre and turned to angle `a` */
static void
along (GtkSnapshot *snapshot, GtkWidget *w, double a, double dist, const char *text, double size, int weight,
       const GdkRGBA *color)
{
  PangoRectangle ink;
  g_autoptr (PangoLayout) layout = gtk_widget_create_pango_layout (w, text);

  neo_layout_set_font (layout, size, weight);
  pango_layout_get_pixel_extents (layout, &ink, NULL);
  gtk_snapshot_save (snapshot);
  gtk_snapshot_rotate (snapshot, a);
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (-ink.width / 2.0f - ink.x,
                                                          (float) -dist - ink.height / 2.0f - ink.y));
  gtk_snapshot_append_layout (snapshot, layout, color);
  gtk_snapshot_restore (snapshot);
}

/* the rim's ticks: every 2°, longer every 10°, the longest at the cardinals */
static void
draw_ticks (cairo_t *cr, double R)
{
  GdkRGBA ink = neo_color (NEO_ON_SURFACE);

  for (int a = 0; a < 360; a += 2) {
    gboolean card = a % 90 == 0, ten = a % 10 == 0;
    cairo_save (cr);
    cairo_rotate (cr, rad (a));
    cairo_set_source_rgba (cr, ink.red, ink.green, ink.blue, card ? 1 : ten ? 0.85 : 0.45);
    cairo_set_line_width (cr, card ? 3 : ten ? 1.8 : 1);
    cairo_move_to (cr, 0, -R + 6);
    cairo_line_to (cr, 0, -R + (card ? 24 : ten ? 17 : 12));
    cairo_stroke (cr);
    cairo_restore (cr);
  }
}

#define COMPASS_TYPE_DIAL (compass_dial_get_type ())
G_DECLARE_FINAL_TYPE (CompassDial, compass_dial, COMPASS, DIAL, GtkWidget)

struct _CompassDial {
  GtkWidget parent;
  Compass  *c;
};

G_DEFINE_FINAL_TYPE (CompassDial, compass_dial, GTK_TYPE_WIDGET)

/* A round card: ticks and degrees on the rim, N/E/S/W and the intercardinals inside, all turning with the heading; a
 * pointer in the accent fixed at the top; the heading in the middle. */
static void
compass_dial_snapshot (GtkWidget *w, GtkSnapshot *snapshot)
{
  static const struct { int a; const char *t; } points[] = {
    {0, NC_ ("compass point", "N")},   {45, NC_ ("compass point", "NE")},  {90, NC_ ("compass point", "E")},
    {135, NC_ ("compass point", "SE")}, {180, NC_ ("compass point", "S")}, {225, NC_ ("compass point", "SW")},
    {270, NC_ ("compass point", "W")}, {315, NC_ ("compass point", "NW")}};
  Compass *c = COMPASS_DIAL (w)->c;
  double width = gtk_widget_get_width (w), height = gtk_widget_get_height (w);
  double R = MIN (width, height) / 2.0 - NEO_CARD_MARGIN;
  graphene_rect_t box = GRAPHENE_RECT_INIT ((float) -R, (float) -R, (float) (2 * R), (float) (2 * R));
  GdkRGBA ink = neo_color (NEO_ON_SURFACE), dim = neo_color (NEO_ON_SURFACE_VARIANT), accent = neo_color (NEO_PRIMARY);
  GdkRGBA north = neo_color (NEO_ERROR);      /* the red of a needle's north end, as the look has it */
  GskRoundedRect disc;
  cairo_t *cr;
  char hd[32];

  if (R <= 0)
    return;
  gtk_snapshot_save (snapshot);
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT ((float) (width / 2), (float) (height / 2)));
  gsk_rounded_rect_init_from_rect (&disc, &box, (float) R);
  neo_card_append (snapshot, &disc);

  gtk_snapshot_save (snapshot);
  gtk_snapshot_rotate (snapshot, (float) -c->shown);
  cr = gtk_snapshot_append_cairo (snapshot, &box);
  draw_ticks (cr, R);
  cairo_destroy (cr);
  for (int a = 0; a < 360; a += 30) {
    char deg[8];
    g_snprintf (deg, sizeof deg, "%d", a);
    along (snapshot, w, a, R * 0.77, deg, R * 0.075, 500, &dim);
  }
  for (guint i = 0; i < G_N_ELEMENTS (points); i++) {
    gboolean cardinal = points[i].a % 90 == 0;
    along (snapshot, w, points[i].a, R * 0.60, POINT (points[i].t), R * (cardinal ? 0.15 : 0.08), cardinal ? 700 : 500,
           points[i].a == 0 ? &north : cardinal ? &ink : &dim);
  }
  gtk_snapshot_restore (snapshot);

  /* where the phone points */
  cr = gtk_snapshot_append_cairo (snapshot, &GRAPHENE_RECT_INIT (-12, (float) -R - 12, 24, 48));
  gdk_cairo_set_source_rgba (cr, &accent);
  cairo_move_to (cr, 0, -R + 14);
  cairo_line_to (cr, -10, -R - 6);
  cairo_line_to (cr, 10, -R - 6);
  cairo_close_path (cr);
  cairo_fill (cr);
  cairo_set_line_width (cr, 2.5);
  cairo_move_to (cr, 0, -R + 10);
  cairo_line_to (cr, 0, -R + 32);
  cairo_stroke (cr);
  cairo_destroy (cr);

  if (c->heading < 0)
    g_strlcpy (hd, "—", sizeof hd);
  else
    g_snprintf (hd, sizeof hd, "%d° %s", (int) lround (c->heading) % 360, POINT (NAMES[(int) lround (c->heading / 45) % 8]));
  along (snapshot, w, 0, 0, hd, R * 0.25, 600, &ink);
  gtk_snapshot_restore (snapshot);
}

static void
compass_dial_class_init (CompassDialClass *klass)
{
  GTK_WIDGET_CLASS (klass)->snapshot = compass_dial_snapshot;
  gtk_widget_class_set_css_name (GTK_WIDGET_CLASS (klass), "compass-dial");
}

static void
compass_dial_init (CompassDial *self)
{
}

/* ---- the window ---- */

static void
on_activate (GtkApplication *app, gpointer data)
{
  Compass *c = data;

  if (c->win) {
    gtk_window_present (GTK_WINDOW (c->win));
    return;
  }
  neo_init ();
  c->win = neo_window_new (app);
  gtk_window_set_title (GTK_WINDOW (c->win), _ ("Compass"));

  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  c->area = g_object_new (COMPASS_TYPE_DIAL, NULL);
  COMPASS_DIAL (c->area)->c = c;
  c->stack = gtk_stack_new ();
  gtk_widget_set_vexpand (c->stack, TRUE);
  gtk_stack_add_named (GTK_STACK (c->stack), c->area, "dial");
  gtk_stack_add_named (GTK_STACK (c->stack), neo_empty_new ("find-location-symbolic", _ ("This phone reports no compass."),
                                                            NULL, NULL, NULL), "none");
  gtk_box_append (GTK_BOX (box), neo_header_new (_ ("Compass"), TRUE));
  gtk_box_append (GTK_BOX (box), c->stack);
  c->place = neo_row_new (neo_group_new (box, NULL), "mark-location-symbolic", "green", _ ("Location"), _ ("Locating…"));
  neo_window_set_content (GTK_WINDOW (c->win), box);

  g_signal_connect (c->win, "close-request", G_CALLBACK (on_close), c);
  g_signal_connect (c->win, "notify::is-active", G_CALLBACK (on_window_notify), c);
  g_signal_connect (c->win, "notify::suspended", G_CALLBACK (on_window_notify), c);
  gtk_window_present (GTK_WINDOW (c->win));
  sync_active (c);
}

int
main (int argc, char **argv)
{
  Compass c = {.heading = -1};

  setlocale (LC_ALL, "");
  bindtextdomain (GETTEXT_PACKAGE, LOCALEDIR);
  bind_textdomain_codeset (GETTEXT_PACKAGE, "UTF-8");
  textdomain (GETTEXT_PACKAGE);
  g_autoptr (GtkApplication) app = gtk_application_new (APP_ID, G_APPLICATION_DEFAULT_FLAGS);

  g_signal_connect (app, "activate", G_CALLBACK (on_activate), &c);
  int status = g_application_run (G_APPLICATION (app), argc, argv);
  g_clear_object (&c.sensor);
  g_clear_object (&c.system);
  return status;
}
