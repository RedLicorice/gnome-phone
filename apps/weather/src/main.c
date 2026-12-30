/* Neo Weather: the page behind the home screen's weather widget: the weather now, the next 24 hours as a curve, today
 * against yesterday, the week, and the details, in cards of libneo's rows (the place is the page's title).
 *
 * Where: a city the user chose here (the location button in the bar: a search by name in Open-Meteo's geocoder, which
 * works with Location off, flagged "manual" and never moved); otherwise the first city in GNOME Weather, if it has
 * one; otherwise where the phone is, from GeoClue at city accuracy, named by OpenStreetMap's Nominatim. The place is
 * kept in ~/.cache/neo-launcher/weather.json (lat, lon, place, manual), so the page opens on the last place at once
 * and moves when the phone has (unless the place is manual).
 * What: one Open-Meteo forecast (no key) with yesterday in it (past_days=1), fetched in curl and kept in
 * ~/.cache/neo-launcher/forecast.json; the page shows that at once and asks again when it is 15 minutes old. */
#include <glib/gi18n.h>
#include <json-glib/json-glib.h>
#include <locale.h>
#include <math.h>
#include <neo.h>
#include <spongy-gtk.h>

#define STALE_S (15 * 60)
#define UA "neo-weather/1.0 (GNOME Phone)"
#define HOURS 24
#define COL_W 66              /* px, the least width of an hour in the hourly strip */

/* the city search: Open-Meteo's geocoder (no key, the forecast's provider) answers a name with places */
#define GEOCODE_URL      "https://geocoding-api.open-meteo.com/v1/search"
#define GEOCODE_COUNT    10   /* places listed for a name */
#define GEOCODE_MIN_LEN  2    /* characters before a search is sent */
#define GEOCODE_WAIT_S   15
#define SEARCH_DELAY_MS  400  /* the entry waits this long after the last key */

typedef struct Search Search;

typedef struct {
  GtkWidget       *win, *title, *stack, *body, *spinner;
  Search          *search;       /* the page a city is chosen on, while it is open */
  double           lat, lon;
  char            *place;
  gboolean         have_place;
  gboolean         manual;       /* the place was chosen by the user: GeoClue and GNOME Weather no longer move it */
  GDBusConnection *system;
  char            *geo_client;   /* the GeoClue client object, while it looks */
  guint            geo_signal, geo_timeout;
  gboolean         geo_asked;
} Page;

/* ---- what the weather codes (WMO) look like and are called ---- */

static const char *
wx_icon (int code, gboolean day)
{
  if (code == 0)
    return day ? "weather-clear-symbolic" : "weather-clear-night-symbolic";
  if (code <= 2)
    return day ? "weather-few-clouds-symbolic" : "weather-few-clouds-night-symbolic";
  if (code == 3)
    return "weather-overcast-symbolic";
  if (code == 45 || code == 48)
    return "weather-fog-symbolic";
  if ((code >= 51 && code <= 57) || (code >= 80 && code <= 82))
    return "weather-showers-scattered-symbolic";
  if (code >= 61 && code <= 67)
    return "weather-showers-symbolic";
  if ((code >= 71 && code <= 77) || code == 85 || code == 86)
    return "weather-snow-symbolic";
  if (code >= 95)
    return "weather-storm-symbolic";
  return "weather-overcast-symbolic";
}

static const char *
wx_name (int code)
{
  static const struct { int upto; const char *name; } names[] = {
    { 0, N_ ("Clear") }, { 1, N_ ("Mostly clear") }, { 2, N_ ("Partly cloudy") }, { 3, N_ ("Cloudy") },
    { 48, N_ ("Fog") }, { 55, N_ ("Drizzle") }, { 57, N_ ("Freezing drizzle") }, { 63, N_ ("Rain") },
    { 65, N_ ("Heavy rain") }, { 67, N_ ("Freezing rain") }, { 75, N_ ("Snow") }, { 77, N_ ("Snow grains") },
    { 81, N_ ("Showers") }, { 82, N_ ("Heavy showers") }, { 86, N_ ("Snow showers") }, { 99, N_ ("Thunderstorm") },
  };
  for (guint i = 0; i < G_N_ELEMENTS (names); i++)
    if (code <= names[i].upto)
      return _ (names[i].name);
  return _ ("Cloudy");
}

/* the sun and the moon in a tint of their own, everything else in the text's colour */
static GtkWidget *
wx_image (const char *icon, int size)
{
  GtkWidget *img = gtk_image_new_from_icon_name (icon);
  gboolean sun = g_str_has_prefix (icon, "weather-clear-symbolic") || g_str_has_prefix (icon, "daytime-");

  gtk_image_set_pixel_size (GTK_IMAGE (img), size);
  if (sun || strstr (icon, "night")) {
    gtk_widget_add_css_class (img, "neo-glyph");
    gtk_widget_add_css_class (img, sun ? "neo-tint-yellow" : "neo-tint-blue");
  }
  return img;
}

/* ---- the forecast, read ---- */

/* the object a parsed answer is, or NULL: nothing (an empty answer) or something else */
static JsonObject *
root_object (JsonParser *jp)
{
  JsonNode *root = json_parser_get_root (jp);
  return root && JSON_NODE_HOLDS_OBJECT (root) ? json_node_get_object (root) : NULL;
}

static double
num (JsonArray *a, guint i)
{
  if (!a || i >= json_array_get_length (a))
    return NAN;
  JsonNode *n = json_array_get_element (a, i);
  return JSON_NODE_HOLDS_VALUE (n) ? json_node_get_double (n) : NAN;
}

static const char *
str (JsonArray *a, guint i)
{
  if (!a || i >= json_array_get_length (a))
    return NULL;
  JsonNode *n = json_array_get_element (a, i);
  return JSON_NODE_HOLDS_VALUE (n) ? json_node_get_string (n) : NULL;
}

static JsonArray *
arr (JsonObject *o, const char *name)
{
  return o && json_object_has_member (o, name) ? json_object_get_array_member (o, name) : NULL;
}

static double
cur (JsonObject *c, const char *name)
{
  return c && json_object_has_member (c, name) ? json_object_get_double_member (c, name) : NAN;
}

static GDateTime *
parse_local (const char *t)
{
  if (!t)
    return NULL;
  g_autoptr (GTimeZone) tz = g_time_zone_new_local ();
  g_autofree char *full = strlen (t) == 16 ? g_strconcat (t, ":00", NULL) : g_strdup (t);
  return g_date_time_new_from_iso8601 (full, tz);
}

static char *
fmt_temp (double t)
{
  if (isnan (t))
    return g_strdup ("–");
  double r = round (t);
  return g_strdup_printf ("%.0f°", r == 0 ? 0 : r);     /* never "-0°" */
}

static GtkWidget *
label (const char *text, const char *cls, float xalign)
{
  GtkWidget *l = gtk_label_new (text);
  gtk_label_set_xalign (GTK_LABEL (l), xalign);
  gtk_widget_add_css_class (l, cls);
  return l;
}

/* ---- the hourly strip: a column per slot (time, icon, value, chance of rain) over the temperature curve ---- */

#define CURVE_H 34

typedef struct {
  GArray *temps;               /* double per slot */
  GArray *dots;                /* gboolean per slot */
  double  lo, hi;
} Curve;

static void
curve_free (Curve *c)
{
  g_array_unref (c->temps);
  g_array_unref (c->dots);
  g_free (c);
}

static void
draw_curve (GtkDrawingArea *area, cairo_t *cr, int w, int h, gpointer data)
{
  Curve *c = data;
  guint n = c->temps->len;
  GdkRGBA ink, accent = neo_color (NEO_PRIMARY);
  double span = MAX (c->hi - c->lo, 1);
  #define CY(t) (h - 6 - ((t) - c->lo) / span * (h - 12))
  #define CX(i) (((i) + 0.5) * w / n)
  cairo_set_line_width (cr, 1.6);
  gtk_widget_get_color (GTK_WIDGET (area), &ink);
  cairo_set_source_rgba (cr, ink.red, ink.green, ink.blue, 0.45);
  for (guint i = 0; i < n; i++) {
    double t = g_array_index (c->temps, double, i);
    if (i == 0) {
      cairo_move_to (cr, CX (i), CY (t));
      continue;
    }
    /* smooth: each segment leaves and arrives level */
    double p = g_array_index (c->temps, double, i - 1), mx = (CX (i - 1) + CX (i)) / 2;
    cairo_curve_to (cr, mx, CY (p), mx, CY (t), CX (i), CY (t));
  }
  cairo_stroke (cr);
  gdk_cairo_set_source_rgba (cr, &accent);
  for (guint i = 0; i < n; i++)
    if (g_array_index (c->dots, gboolean, i)) {
      cairo_arc (cr, CX (i), CY (g_array_index (c->temps, double, i)), 4, 0, 2 * G_PI);
      cairo_fill (cr);
    }
}

static GtkWidget *
drop_label (double pop)
{
  GtkWidget *b = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 3);
  gtk_widget_set_halign (b, GTK_ALIGN_CENTER);
  if (isnan (pop))
    return b;
  GtkWidget *d = gtk_image_new_from_icon_name ("weather-showers-symbolic");
  gtk_image_set_pixel_size (GTK_IMAGE (d), 12);
  gtk_widget_add_css_class (d, "neo-row-sub");
  g_autofree char *t = g_strdup_printf ("%.0f%%", pop);
  gtk_box_append (GTK_BOX (b), d);
  gtk_box_append (GTK_BOX (b), label (t, "neo-row-sub", 0));
  return b;
}

typedef struct {
  GtkWidget *row;              /* the columns */
  Curve     *curve;
  GPtrArray *pops;
} Strip;

static void
add_slot (Strip *st, const char *time, const char *icon, const char *value, gboolean hour, double temp, double pop,
          gboolean dot)
{
  GtkWidget *col = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  gtk_widget_set_size_request (col, COL_W, -1);
  gtk_box_append (GTK_BOX (col), label (time, "neo-row-sub", 0.5));
  GtkWidget *img = wx_image (icon, 28);
  gtk_box_append (GTK_BOX (col), img);
  gtk_box_append (GTK_BOX (col), label (value, hour ? "neo-row-title" : "neo-row-sub", 0.5));
  gtk_box_append (GTK_BOX (st->row), col);
  g_ptr_array_add (st->pops, drop_label (pop));
  g_array_append_val (st->curve->temps, temp);
  g_array_append_val (st->curve->dots, dot);
  if (!isnan (temp)) {
    st->curve->lo = MIN (st->curve->lo, temp);
    st->curve->hi = MAX (st->curve->hi, temp);
  }
}

/* the next 24 hours from `first`, with today's and tomorrow's sunrise and sunset in between */
static GtkWidget *
hourly_strip (JsonObject *hourly, guint first, JsonArray *sunrise, JsonArray *sunset)
{
  Strip st = { gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0), g_new0 (Curve, 1), g_ptr_array_new () };
  gtk_box_set_homogeneous (GTK_BOX (st.row), TRUE);      /* the curve and the chances of rain share the columns */
  st.curve->temps = g_array_new (FALSE, FALSE, sizeof (double));
  st.curve->dots = g_array_new (FALSE, FALSE, sizeof (gboolean));
  st.curve->lo = G_MAXDOUBLE;
  st.curve->hi = -G_MAXDOUBLE;
  JsonArray *time = arr (hourly, "time"), *temp = arr (hourly, "temperature_2m");
  JsonArray *code = arr (hourly, "weather_code"), *pop = arr (hourly, "precipitation_probability");
  JsonArray *isday = arr (hourly, "is_day");

  g_autoptr (GPtrArray) events = g_ptr_array_new_with_free_func ((GDestroyNotify) g_date_time_unref);
  g_autoptr (GPtrArray) kinds = g_ptr_array_new ();
  for (guint d = 0; sunrise && d < json_array_get_length (sunrise); d++) {
    GDateTime *r = parse_local (str (sunrise, d)), *s = parse_local (str (sunset, d));
    if (r) { g_ptr_array_add (events, r); g_ptr_array_add (kinds, (gpointer) "sunrise"); }
    if (s) { g_ptr_array_add (events, s); g_ptr_array_add (kinds, (gpointer) "sunset"); }
  }

  for (guint i = first; time && i < first + HOURS && i < json_array_get_length (time); i++) {
    g_autoptr (GDateTime) t = parse_local (str (time, i));
    if (!t)
      continue;
    double tc = num (temp, i);
    g_autofree char *hl = g_date_time_format (t, "%H:%M");
    g_autofree char *value = fmt_temp (tc);
    add_slot (&st, hl, wx_icon ((int) num (code, i), num (isday, i) != 0), value, TRUE, tc, num (pop, i), TRUE);
    /* a sunrise or sunset within this hour follows it */
    g_autoptr (GDateTime) next = g_date_time_add_hours (t, 1);
    for (guint e = 0; e < events->len; e++) {
      GDateTime *at = events->pdata[e];
      if (g_date_time_compare (at, t) > 0 && g_date_time_compare (at, next) < 0) {
        g_autofree char *el = g_date_time_format (at, "%H:%M");
        double frac = g_date_time_difference (at, t) / (double) G_TIME_SPAN_HOUR, tn = num (temp, i + 1);
        gboolean rise = !g_strcmp0 (kinds->pdata[e], "sunrise");
        add_slot (&st, el, rise ? "daytime-sunrise-symbolic" : "daytime-sunset-symbolic",
                  rise ? _ ("Sunrise") : _ ("Sunset"), FALSE,
                  isnan (tn) ? tc : tc + (tn - tc) * frac, NAN, FALSE);
      }
    }
  }

  GtkWidget *curve = gtk_drawing_area_new ();
  gtk_drawing_area_set_content_height (GTK_DRAWING_AREA (curve), CURVE_H);
  gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (curve), draw_curve, st.curve, (GDestroyNotify) curve_free);
  GtkWidget *pops = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_box_set_homogeneous (GTK_BOX (pops), TRUE);
  for (guint i = 0; i < st.pops->len; i++)
    gtk_box_append (GTK_BOX (pops), st.pops->pdata[i]);
  g_ptr_array_unref (st.pops);

  GtkWidget *v = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
  gtk_box_append (GTK_BOX (v), st.row);
  gtk_box_append (GTK_BOX (v), curve);
  gtk_box_append (GTK_BOX (v), pops);
  GtkWidget *sc = gtk_scrolled_window_new ();
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (sc), GTK_POLICY_EXTERNAL, GTK_POLICY_NEVER);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (sc), v);
  return sc;
}

/* ---- the page ---- */

/* a card of something that is no list of rows */
static GtkWidget *
card (GtkWidget *content, GtkOrientation orientation, const char *cls)
{
  GtkWidget *c = gtk_box_new (orientation, 10);

  gtk_widget_add_css_class (c, "neo-card");
  gtk_widget_add_css_class (c, "neo-group");
  gtk_widget_add_css_class (c, cls);
  gtk_widget_set_overflow (c, GTK_OVERFLOW_HIDDEN);
  gtk_box_append (GTK_BOX (content), c);
  return c;
}

static const char *
uv_word (double uv)
{
  return uv < 3 ? _ ("Low") : uv < 6 ? _ ("Moderate") : uv < 8 ? _ ("High") : uv < 11 ? _ ("Very high") : _ ("Extreme");
}

static void
detail (GtkWidget *group, const char *icon, const char *color, const char *title, const char *sub, const char *value)
{
  neo_row_add_suffix (neo_row_new (group, icon, color, title, sub), label (value, "neo-row-title", 1));
}

/* `text` in the middle of the page, in place of a forecast */
static void
show_empty (Page *p, const char *icon, const char *text, const char *action, GCallback clicked)
{
  GtkWidget *old = gtk_stack_get_child_by_name (GTK_STACK (p->stack), "empty");

  if (old)
    gtk_stack_remove (GTK_STACK (p->stack), old);
  gtk_stack_add_named (GTK_STACK (p->stack), neo_empty_new (icon, text, action, clicked, p), "empty");
  gtk_stack_set_visible_child_name (GTK_STACK (p->stack), "empty");
}

static void
fill (Page *p, JsonObject *o)
{
  JsonObject *c = o && json_object_has_member (o, "current") ? json_object_get_object_member (o, "current") : NULL;
  JsonObject *h = o && json_object_has_member (o, "hourly") ? json_object_get_object_member (o, "hourly") : NULL;
  JsonObject *d = o && json_object_has_member (o, "daily") ? json_object_get_object_member (o, "daily") : NULL;
  if (!c || !h || !d)
    return;
  for (GtkWidget *ch; (ch = gtk_widget_get_first_child (p->body));)
    gtk_box_remove (GTK_BOX (p->body), ch);

  int code = (int) cur (c, "weather_code");
  gboolean day = cur (c, "is_day") != 0;
  JsonArray *dmax = arr (d, "temperature_2m_max"), *dmin = arr (d, "temperature_2m_min");
  JsonArray *dcode = arr (d, "weather_code"), *dpop = arr (d, "precipitation_probability_max");
  JsonArray *dtime = arr (d, "time"), *rise = arr (d, "sunrise"), *set = arr (d, "sunset"), *uv = arr (d, "uv_index_max");
  /* daily[0] is yesterday, daily[1] today */

  /* now: the temperature, what it is, today's high and low, feels like */
  gtk_label_set_text (GTK_LABEL (p->title), p->place && *p->place ? p->place : _ ("Weather"));
  GtkWidget *head = card (p->body, GTK_ORIENTATION_HORIZONTAL, "neo-row");
  GtkWidget *lines = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  g_autofree char *now = fmt_temp (cur (c, "temperature_2m"));
  g_autofree char *hi = fmt_temp (num (dmax, 1)), *lo = fmt_temp (num (dmin, 1));
  g_autofree char *feels = fmt_temp (cur (c, "apparent_temperature"));
  g_autofree char *range = g_strdup_printf (_ ("↑%s / ↓%s\nFeels like %s"), hi, lo, feels);
  GtkWidget *what = label (wx_name (code), "neo-row-title", 0);
  gtk_label_set_wrap (GTK_LABEL (what), TRUE);
  gtk_widget_set_hexpand (lines, TRUE);
  gtk_box_append (GTK_BOX (lines), label (now, "wx-now", 0));
  gtk_box_append (GTK_BOX (lines), what);
  gtk_box_append (GTK_BOX (lines), label (range, "neo-row-sub", 0));
  gtk_box_append (GTK_BOX (head), lines);
  gtk_box_append (GTK_BOX (head), wx_image (wx_icon (code, day), 96));

  /* the next 24 hours */
  GtkWidget *hours = card (p->body, GTK_ORIENTATION_VERTICAL, "wx-hours");
  g_autofree char *summary = g_strdup_printf (_ ("%s. High %s, low %s."), wx_name ((int) num (dcode, 1)), hi, lo);
  GtkWidget *sum = label (summary, "neo-row-title", 0);
  gtk_label_set_wrap (GTK_LABEL (sum), TRUE);
  gtk_widget_set_margin_start (sum, 20);
  gtk_widget_set_margin_end (sum, 20);
  gtk_box_append (GTK_BOX (hours), sum);
  JsonArray *htime = arr (h, "time");
  g_autoptr (GDateTime) dnow = g_date_time_new_now_local ();
  g_autofree char *hour_now = g_date_time_format (dnow, "%Y-%m-%dT%H:00");
  guint first = 0;
  for (guint i = 0; htime && i < json_array_get_length (htime); i++)
    if (!g_strcmp0 (str (htime, i), hour_now)) {
      first = i;
      break;
    }
  gtk_box_append (GTK_BOX (hours), hourly_strip (h, first, rise, set));

  /* now against this hour yesterday */
  double then = num (arr (h, "temperature_2m"), first >= 24 ? first - 24 : G_MAXUINT);
  double diff = cur (c, "temperature_2m") - then;
  if (!isnan (diff)) {
    const char *say = fabs (diff) < 1 ? _ ("About the same as yesterday")
                    : diff < 0 ? (diff > -4 ? _ ("Temperatures a little lower than yesterday")
                                            : _ ("Much colder than yesterday"))
                               : (diff < 4 ? _ ("Temperatures a little higher than yesterday")
                                           : _ ("Much warmer than yesterday"));
    g_autofree char *dd = fabs (diff) < 1 ? g_strdup ("")
                                          : g_strdup_printf ("%.0f°%s", fabs (diff), diff < 0 ? "↓" : "↑");
    detail (neo_group_new (p->body, NULL), "wx-thermostat-symbolic", "orange", say, _ ("Today's temperature"), dd);
  }

  /* the week: yesterday quiet, then today and on; the columns line up */
  GtkWidget *week = neo_group_new (p->body, NULL);
  GtkSizeGroup *columns[3];
  gtk_widget_add_css_class (week, "wx-week");
  for (guint i = 0; i < G_N_ELEMENTS (columns); i++)
    columns[i] = gtk_size_group_new (GTK_SIZE_GROUP_HORIZONTAL);
  for (guint i = 0; dtime && i < json_array_get_length (dtime); i++) {
    g_autofree char *noon = g_strconcat (str (dtime, i) ? str (dtime, i) : "", "T12:00", NULL);
    g_autoptr (GDateTime) dt = parse_local (noon);
    g_autofree char *name = i == 0 ? g_strdup (_ ("Yesterday")) : i == 1 ? g_strdup (_ ("Today"))
                          : dt ? g_date_time_format (dt, "%a") : g_strdup ("");
    g_autofree char *mx = fmt_temp (num (dmax, i)), *mn = fmt_temp (num (dmin, i));
    GtkWidget *row = neo_row_new (week, NULL, NULL, name, NULL), *end = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *high = label (mx, "neo-row-title", 1), *low = label (mn, "neo-row-sub", 1);
    gtk_label_set_wrap (GTK_LABEL (neo_row_get_title (row)), FALSE);
    gtk_box_set_spacing (GTK_BOX (neo_row_get_box (row)), 8);
    if (i == 0) {
      gtk_widget_set_opacity (row, 0.6);
    } else {
      int dc = (int) num (dcode, i);
      GtkWidget *rain = drop_label (num (dpop, i));
      gtk_widget_set_halign (rain, GTK_ALIGN_FILL);
      gtk_size_group_add_widget (columns[0], rain);
      gtk_box_append (GTK_BOX (end), rain);
      gtk_box_append (GTK_BOX (end), wx_image (wx_icon (dc, TRUE), 24));
      gtk_box_append (GTK_BOX (end), wx_image (wx_icon (dc, FALSE), 24));
    }
    gtk_size_group_add_widget (columns[1], high);
    gtk_size_group_add_widget (columns[2], low);
    gtk_box_append (GTK_BOX (end), high);
    gtk_box_append (GTK_BOX (end), low);
    neo_row_add_suffix (row, end);
  }
  for (guint i = 0; i < G_N_ELEMENTS (columns); i++)
    g_object_unref (columns[i]);          /* its widgets keep it */

  /* the details */
  GtkWidget *more = neo_group_new (p->body, NULL);
  g_autoptr (GDateTime) r = parse_local (str (rise, 1));
  g_autoptr (GDateTime) s = parse_local (str (set, 1));
  g_autofree char *rs = r ? g_date_time_format (r, "%H:%M") : g_strdup ("–");
  g_autofree char *ss = s ? g_date_time_format (s, "%H:%M") : g_strdup ("–");
  double u = num (uv, 1);
  g_autofree char *uvs = isnan (u) ? g_strdup ("–") : g_strdup_printf ("%.0f", u);
  g_autofree char *hum = g_strdup_printf ("%.0f%%", cur (c, "relative_humidity_2m"));
  g_autofree char *wind = g_strdup_printf (_ ("%.0f km/h"), cur (c, "wind_speed_10m"));
  g_autofree char *pres = g_strdup_printf (_ ("%.0f hPa"), cur (c, "pressure_msl"));
  detail (more, "daytime-sunrise-symbolic", "yellow", _ ("Sunrise"), NULL, rs);
  detail (more, "daytime-sunset-symbolic", "orange", _ ("Sunset"), NULL, ss);
  detail (more, "weather-clear-symbolic", "red", _ ("UV index"), isnan (u) ? NULL : uv_word (u), uvs);
  detail (more, "weather-showers-symbolic", "blue", _ ("Humidity"), NULL, hum);
  detail (more, "weather-windy-symbolic", "green", _ ("Wind"), NULL, wind);
  detail (more, "power-profile-balanced-symbolic", "purple", _ ("Pressure"), NULL, pres);

  gtk_box_append (GTK_BOX (p->body), label ("Open-Meteo.com", "neo-note", 0.5));
  gtk_stack_set_visible_child_name (GTK_STACK (p->stack), "page");
}

/* ---- the forecast, fetched (curl, away from the main loop) and kept ---- */

static char *
cache_path (const char *name)
{
  return g_build_filename (g_get_user_cache_dir (), "neo-launcher", name, NULL);
}

static void fetch (Page *p);

static void
retry (GtkWidget *button, Page *p)
{
  fetch (p);
}

static void
fetched (GObject *src, GAsyncResult *res, gpointer data)
{
  Page *p = data;
  g_autofree char *out = NULL;
  gboolean ok = g_subprocess_communicate_utf8_finish (G_SUBPROCESS (src), res, &out, NULL, NULL) && out;
  gtk_spinner_stop (GTK_SPINNER (p->spinner));
  g_autoptr (JsonParser) jp = json_parser_new ();
  if (!ok || !json_parser_load_from_data (jp, out, -1, NULL) || !root_object (jp)) {
    g_message ("Open-Meteo gave no answer");
    if (!g_strcmp0 (gtk_stack_get_visible_child_name (GTK_STACK (p->stack)), "page"))
      neo_toast_show (p->win, _ ("No answer"));          /* what is on the page stays */
    else
      show_empty (p, "network-offline-symbolic", _ ("Check the network and try again."), _ ("Try again"),
                  G_CALLBACK (retry));
    return;
  }
  g_autofree char *path = cache_path ("forecast.json");
  g_autofree char *dir = g_path_get_dirname (path);
  g_mkdir_with_parents (dir, 0700);
  g_file_set_contents (path, out, -1, NULL);
  fill (p, root_object (jp));
}

static void
fetch (Page *p)
{
  char lat[G_ASCII_DTOSTR_BUF_SIZE], lon[G_ASCII_DTOSTR_BUF_SIZE];
  g_ascii_formatd (lat, sizeof lat, "%.4f", p->lat);
  g_ascii_formatd (lon, sizeof lon, "%.4f", p->lon);
  g_autofree char *url = g_strdup_printf (
    "https://api.open-meteo.com/v1/forecast?latitude=%s&longitude=%s&timezone=auto&past_days=1&forecast_days=8"
    "&current=temperature_2m,apparent_temperature,weather_code,is_day,relative_humidity_2m,wind_speed_10m,pressure_msl"
    "&hourly=temperature_2m,weather_code,precipitation_probability,is_day"
    "&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max,sunrise,sunset,"
    "uv_index_max", lat, lon);
  const char *argv[] = { "curl", "-sf", "--max-time", "20", "-A", UA, url, NULL };
  GSubprocess *sp = g_subprocess_newv (argv, G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL);
  if (!sp)
    return;
  gtk_spinner_start (GTK_SPINNER (p->spinner));
  g_subprocess_communicate_utf8_async (sp, NULL, NULL, fetched, p);
  g_object_unref (sp);
}

/* the cached forecast, if it is for here; TRUE when it is fresh too */
static gboolean
load_cache (Page *p)
{
  g_autofree char *path = cache_path ("forecast.json");
  g_autoptr (JsonParser) jp = json_parser_new ();
  if (!json_parser_load_from_file (jp, path, NULL) || !root_object (jp))
    return FALSE;
  JsonObject *o = root_object (jp);
  double lat = json_object_get_double_member_with_default (o, "latitude", 999);
  double lon = json_object_get_double_member_with_default (o, "longitude", 999);
  if (fabs (lat - p->lat) > 0.2 || fabs (lon - p->lon) > 0.2)
    return FALSE;
  fill (p, o);
  g_autoptr (GFile) f = g_file_new_for_path (path);
  g_autoptr (GFileInfo) info = g_file_query_info (f, G_FILE_ATTRIBUTE_TIME_MODIFIED, 0, NULL, NULL);
  return info && g_get_real_time () / G_USEC_PER_SEC -
                   (gint64) g_file_info_get_attribute_uint64 (info, G_FILE_ATTRIBUTE_TIME_MODIFIED) < STALE_S;
}

/* where: what the home screen's widget last showed */
static gboolean
load_place (Page *p)
{
  g_autofree char *path = cache_path ("weather.json");
  g_autoptr (JsonParser) jp = json_parser_new ();
  if (!json_parser_load_from_file (jp, path, NULL) || !root_object (jp))
    return FALSE;
  JsonObject *o = root_object (jp);
  p->lat = json_object_get_double_member_with_default (o, "lat", 0);
  p->lon = json_object_get_double_member_with_default (o, "lon", 0);
  p->place = g_strdup (json_object_get_string_member_with_default (o, "place", ""));
  p->manual = json_object_get_boolean_member_with_default (o, "manual", FALSE);
  return p->have_place = p->lat || p->lon;
}

/* ---- where: GNOME Weather's first city, or GeoClue (city accuracy) named by Nominatim ---- */

#define GEO_BUS     "org.freedesktop.GeoClue2"
#define GEO_MANAGER "/org/freedesktop/GeoClue2/Manager"
#define GEO_CITY    4            /* GClueAccuracyLevel: city */
#define GEO_WAIT_S  30

static void
save_place (Page *p)
{
  g_autoptr (JsonBuilder) b = json_builder_new ();
  json_builder_begin_object (b);
  json_builder_set_member_name (b, "lat");
  json_builder_add_double_value (b, p->lat);
  json_builder_set_member_name (b, "lon");
  json_builder_add_double_value (b, p->lon);
  json_builder_set_member_name (b, "place");
  json_builder_add_string_value (b, p->place ? p->place : "");
  json_builder_set_member_name (b, "manual");
  json_builder_add_boolean_value (b, p->manual);
  json_builder_end_object (b);
  g_autoptr (JsonGenerator) gen = json_generator_new ();
  g_autoptr (JsonNode) root = json_builder_get_root (b);
  json_generator_set_root (gen, root);
  g_autofree char *data = json_generator_to_data (gen, NULL);
  g_autofree char *path = cache_path ("weather.json");
  g_autofree char *dir = g_path_get_dirname (path);
  g_mkdir_with_parents (dir, 0700);
  g_file_set_contents (path, data, -1, NULL);
}

/* a place found: kept, and its forecast fetched unless the page shows this place's already (about 2 km) and that is
 * fresh; a new name alone is shown from the forecast on file. name NULL keeps the name, "" clears it. */
static void
use_place (Page *p, double lat, double lon, const char *name)
{
  gboolean moved = !p->have_place || fabs (lat - p->lat) > 0.02 || fabs (lon - p->lon) > 0.02;
  p->lat = lat;
  p->lon = lon;
  if (name) {                     /* NULL: the name stays */
    g_free (p->place);
    p->place = g_strdup (name);
  }
  p->have_place = TRUE;
  save_place (p);
  if (moved || !load_cache (p))
    fetch (p);
}

static void on_choose (GtkWidget *button, Page *p);

/* no place at all: say how to get one (a known place keeps its weather) */
static void
nowhere (Page *p)
{
  gtk_spinner_stop (GTK_SPINNER (p->spinner));
  if (p->have_place)
    return;
  show_empty (p, "find-location-symbolic", _ ("No city yet"), _ ("Choose a city"), G_CALLBACK (on_choose));
}

/* the user's language as two letters, for the services that name places ("en" when it is "C") */
static char *
lang_code (void)
{
  g_autofree char *lang = g_strndup (g_get_language_names ()[0], 2);
  return g_strdup (g_strcmp0 (lang, "C") ? lang : "en");
}

typedef struct {
  Page  *p;
  double lat, lon;
} Naming;

static void
named (GObject *src, GAsyncResult *res, gpointer data)
{
  Naming *n = data;
  g_autofree char *out = NULL;
  const char *name = NULL;
  g_autoptr (JsonParser) jp = json_parser_new ();
  if (g_subprocess_communicate_utf8_finish (G_SUBPROCESS (src), res, &out, NULL, NULL) && out &&
      json_parser_load_from_data (jp, out, -1, NULL) && root_object (jp)) {
    JsonObject *o = root_object (jp);
    JsonObject *a = json_object_has_member (o, "address") ? json_object_get_object_member (o, "address") : NULL;
    const char *keys[] = { "suburb", "city_district", "village", "town", "city", "municipality", "county" };
    for (guint i = 0; a && !name && i < G_N_ELEMENTS (keys); i++)
      if (json_object_has_member (a, keys[i]))
        name = json_object_get_string_member (a, keys[i]);
  }
  /* unnamed: the old name only if the phone is still there */
  gboolean near = n->p->have_place && fabs (n->lat - n->p->lat) <= 0.02 && fabs (n->lon - n->p->lon) <= 0.02;
  if (!n->p->manual)              /* a city chosen while the fix was on its way stays */
    use_place (n->p, n->lat, n->lon, name ? name : near ? NULL : "");
  g_free (n);
}

/* the place's name from Nominatim, in the user's language */
static void
name_place (Page *p, double lat, double lon)
{
  char la[G_ASCII_DTOSTR_BUF_SIZE], lo[G_ASCII_DTOSTR_BUF_SIZE];
  g_ascii_formatd (la, sizeof la, "%.4f", lat);
  g_ascii_formatd (lo, sizeof lo, "%.4f", lon);
  g_autofree char *lang = lang_code ();
  g_autofree char *url = g_strdup_printf ("https://nominatim.openstreetmap.org/reverse?format=jsonv2&zoom=14"
                                          "&lat=%s&lon=%s&accept-language=%s", la, lo, lang);
  const char *argv[] = { "curl", "-sf", "--max-time", "15", "-A", UA, url, NULL };
  GSubprocess *sp = g_subprocess_newv (argv, G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL);
  if (!sp) {
    use_place (p, lat, lon, NULL);
    return;
  }
  Naming *n = g_new0 (Naming, 1);
  n->p = p;
  n->lat = lat;
  n->lon = lon;
  g_subprocess_communicate_utf8_async (sp, NULL, NULL, named, n);
  g_object_unref (sp);
}

/* GeoClue drops a client whose owner leaves the bus; this ends one the app no longer needs */
static void
geo_stop (Page *p)
{
  if (p->geo_timeout)
    g_source_remove (p->geo_timeout);
  p->geo_timeout = 0;
  if (!p->geo_client)
    return;
  if (p->geo_signal)
    g_dbus_connection_signal_unsubscribe (p->system, p->geo_signal);
  p->geo_signal = 0;
  g_dbus_connection_call (p->system, GEO_BUS, p->geo_client, GEO_BUS ".Client", "Stop", NULL, NULL,
                          G_DBUS_CALL_FLAGS_NONE, 1000, NULL, NULL, NULL);
  g_dbus_connection_call (p->system, GEO_BUS, GEO_MANAGER, GEO_BUS ".Manager", "DeleteClient",
                          g_variant_new ("(o)", p->geo_client), NULL, G_DBUS_CALL_FLAGS_NONE, 1000, NULL, NULL, NULL);
  g_clear_pointer (&p->geo_client, g_free);
}

static void
geo_failed (Page *p, const char *what, GError *error)
{
  g_message ("location: %s: %s", what, error ? error->message : "none");
  geo_stop (p);
  nowhere (p);
}

static void
on_location (GDBusConnection *bus, const char *sender, const char *path, const char *iface, const char *signal,
             GVariant *params, gpointer data)
{
  Page *p = data;
  const char *old_path, *new_path;
  g_autoptr (GError) error = NULL;
  double lat, lon;

  if (p->manual) {                /* a city was chosen: the fix is not needed */
    geo_stop (p);
    return;
  }
  g_variant_get (params, "(&o&o)", &old_path, &new_path);
  g_autoptr (GVariant) all = g_dbus_connection_call_sync (bus, GEO_BUS, new_path, "org.freedesktop.DBus.Properties",
                                                          "GetAll", g_variant_new ("(s)", GEO_BUS ".Location"),
                                                          G_VARIANT_TYPE ("(a{sv})"), G_DBUS_CALL_FLAGS_NONE, 2000,
                                                          NULL, &error);
  if (!all) {
    geo_failed (p, "location", error);
    return;
  }
  g_autoptr (GVariant) props = g_variant_get_child_value (all, 0);
  if (!g_variant_lookup (props, "Latitude", "d", &lat) || !g_variant_lookup (props, "Longitude", "d", &lon)) {
    geo_failed (p, "location", NULL);
    return;
  }
  geo_stop (p);                   /* one fix is enough for a forecast */
  name_place (p, lat, lon);
}

static gboolean
geo_waited (gpointer data)
{
  Page *p = data;
  p->geo_timeout = 0;
  geo_failed (p, "no fix", NULL);
  return G_SOURCE_REMOVE;
}

static gboolean
geo_set (Page *p, const char *prop, GVariant *value, GError **error)
{
  g_autoptr (GVariant) ret = g_dbus_connection_call_sync (p->system, GEO_BUS, p->geo_client,
                                                          "org.freedesktop.DBus.Properties", "Set",
                                                          g_variant_new ("(ssv)", GEO_BUS ".Client", prop, value),
                                                          NULL, G_DBUS_CALL_FLAGS_NONE, 2000, NULL, error);
  return ret != NULL;
}

static void
on_geo_started (GObject *src, GAsyncResult *res, gpointer data)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) ret = g_dbus_connection_call_finish (G_DBUS_CONNECTION (src), res, &error);
  if (!ret)
    geo_failed (data, "start", error);   /* location off, refused, or no agent to ask */
}

static void
on_geo_client (GObject *src, GAsyncResult *res, gpointer data)
{
  Page *p = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) ret = g_dbus_connection_call_finish (G_DBUS_CONNECTION (src), res, &error);

  p->geo_asked = FALSE;
  if (!ret) {
    geo_failed (p, "client", error);
    return;
  }
  g_variant_get (ret, "(o)", &p->geo_client);
  if (!geo_set (p, "DesktopId", g_variant_new_string ("de.yesman.NeoWeather"), &error) ||
      !geo_set (p, "RequestedAccuracyLevel", g_variant_new_uint32 (GEO_CITY), &error)) {
    geo_failed (p, "client setup", error);
    return;
  }
  p->geo_signal = g_dbus_connection_signal_subscribe (p->system, GEO_BUS, GEO_BUS ".Client", "LocationUpdated",
                                                      p->geo_client, NULL, G_DBUS_SIGNAL_FLAGS_NONE, on_location, p,
                                                      NULL);
  p->geo_timeout = g_timeout_add_seconds (GEO_WAIT_S, geo_waited, p);
  g_dbus_connection_call (p->system, GEO_BUS, p->geo_client, GEO_BUS ".Client", "Start", NULL, NULL,
                          G_DBUS_CALL_FLAGS_NONE, -1, NULL, on_geo_started, p);
}

static void
locate (Page *p)
{
  if (p->geo_client || p->geo_asked)
    return;
  if (!p->system) {
    g_autoptr (GError) error = NULL;
    p->system = g_bus_get_sync (G_BUS_TYPE_SYSTEM, NULL, &error);
    if (!p->system) {
      geo_failed (p, "system bus", error);
      return;
    }
  }
  p->geo_asked = TRUE;
  gtk_spinner_start (GTK_SPINNER (p->spinner));
  g_dbus_connection_call (p->system, GEO_BUS, GEO_MANAGER, GEO_BUS ".Manager", "GetClient", NULL,
                          G_VARIANT_TYPE ("(o)"), G_DBUS_CALL_FLAGS_NONE, 5000, NULL, on_geo_client, p);
}

/* The first city in GNOME Weather (org.gnome.Weather locations: serialized GWeatherLocations, (uv) with
 * (name, code, current, [(lat, lon)], [(parent lat, lon)]), radians): a place the user chose there comes first */
static gboolean
weather_app_city (Page *p)
{
  GSettingsSchemaSource *src = g_settings_schema_source_get_default ();
  g_autoptr (GSettingsSchema) schema = src ? g_settings_schema_source_lookup (src, "org.gnome.Weather", TRUE) : NULL;
  if (!schema || !g_settings_schema_has_key (schema, "locations"))
    return FALSE;
  g_autoptr (GSettings) settings = g_settings_new_full (schema, NULL, NULL);
  g_autoptr (GVariant) all = g_settings_get_value (settings, "locations");
  if (!g_variant_is_of_type (all, G_VARIANT_TYPE ("av")) || g_variant_n_children (all) == 0)
    return FALSE;
  g_autoptr (GVariant) first = g_variant_get_child_value (all, 0);     /* v */
  g_autoptr (GVariant) loc = g_variant_get_variant (first);              /* (uv) */
  if (!g_variant_is_of_type (loc, G_VARIANT_TYPE ("(uv)")))
    return FALSE;
  g_autoptr (GVariant) inner = NULL;
  guint32 version;
  g_variant_get (loc, "(uv)", &version, &inner);
  if (!g_variant_is_of_type (inner, G_VARIANT_TYPE ("(ssba(dd)a(dd))")))
    return FALSE;
  const char *name, *code;
  gboolean current;
  g_autoptr (GVariantIter) own = NULL, parent = NULL;
  g_variant_get (inner, "(&s&sba(dd)a(dd))", &name, &code, &current, &own, &parent);
  double lat, lon;
  if (!g_variant_iter_next (own, "(dd)", &lat, &lon) && !g_variant_iter_next (parent, "(dd)", &lat, &lon))
    return FALSE;
  use_place (p, lat * 180 / G_PI, lon * 180 / G_PI, name);
  return TRUE;
}

/* a place the user chose stays; otherwise GNOME Weather's first city, then where the phone is */
static void
where (Page *p)
{
  if (p->manual && p->have_place)
    return;
  if (!weather_app_city (p))
    locate (p);
}

/* ---- choosing a city by name (works with Location off) ---- */

struct Search {
  Page         *p;
  GtkWidget    *page, *entry, *status, *results;
  guint         delay;             /* runs out once the typing pauses */
  GCancellable *cancel;            /* the search in flight */
};

typedef struct {
  double lat, lon;
  char  *name;
} Hit;

typedef struct {
  Search       *s;                 /* gone once `cancel` is cancelled */
  GCancellable *cancel;
} Query;

static void
hit_free (Hit *h)
{
  g_free (h->name);
  g_free (h);
}

static void
close_search (Page *p)
{
  Search *s = g_steal_pointer (&p->search);

  if (!s)
    return;
  g_clear_handle_id (&s->delay, g_source_remove);
  g_cancellable_cancel (s->cancel);
  g_object_unref (s->cancel);
  gtk_overlay_remove_overlay (neo_window_get_overlay (p->win), s->page);
  g_free (s);
}

static void
on_search_back (GtkWidget *button, Page *p)
{
  close_search (p);
}

/* a city picked: kept as the place (GeoClue and GNOME Weather leave it alone), its forecast fetched */
static void
hit_activated (GtkWidget *row, gpointer data)
{
  Page *p = data;
  Hit *h = g_object_get_data (G_OBJECT (row), "hit");

  geo_stop (p);
  p->manual = TRUE;
  use_place (p, h->lat, h->lon, h->name);
  close_search (p);
}

/* _ ("Use my location"): the chosen city goes, the place follows GNOME Weather or GeoClue again */
static void
mine_activated (GtkWidget *row, gpointer data)
{
  Page *p = data;

  p->manual = FALSE;
  if (p->have_place)
    save_place (p);
  close_search (p);
  where (p);
}

/* the line over the results, or (NULL) the results */
static void
search_status (Search *s, const char *text)
{
  gtk_label_set_label (GTK_LABEL (s->status), text ? text : "");
  gtk_widget_set_visible (s->status, text != NULL);
  gtk_widget_set_visible (s->results, text == NULL && gtk_widget_get_first_child (s->results));
}

/* the search failed: a popup, never the status line */
static void
search_failed (Search *s)
{
  search_status (s, NULL);
  neo_dialog_alert (s->page, _ ("No answer"), _ ("Check the network and try again."));
}

static void
search_add (Search *s, JsonObject *r)
{
  const char *name = json_object_get_string_member_with_default (r, "name", "");
  if (!*name || !json_object_has_member (r, "latitude") || !json_object_has_member (r, "longitude"))
    return;
  g_autoptr (GString) where_ = g_string_new (NULL);
  const char *parts[] = { json_object_get_string_member_with_default (r, "admin1", ""),
                          json_object_get_string_member_with_default (r, "country", "") };
  for (guint i = 0; i < G_N_ELEMENTS (parts); i++)
    if (*parts[i] && g_strcmp0 (parts[i], name))
      g_string_append_printf (where_, "%s%s", where_->len ? ", " : "", parts[i]);
  Hit *h = g_new0 (Hit, 1);
  h->lat = json_object_get_double_member (r, "latitude");
  h->lon = json_object_get_double_member (r, "longitude");
  h->name = g_strdup (name);
  GtkWidget *row = neo_row_new (s->results, "mark-location-symbolic", "green", name, where_->str);
  g_object_set_data_full (G_OBJECT (row), "hit", h, (GDestroyNotify) hit_free);
  neo_row_on_activate (row, hit_activated, s->p);
}

static void
searched (GObject *src, GAsyncResult *res, gpointer data)
{
  Query *q = data;
  g_autofree char *out = NULL;
  g_autoptr (JsonParser) jp = json_parser_new ();
  gboolean ok = g_subprocess_communicate_utf8_finish (G_SUBPROCESS (src), res, &out, NULL, NULL);
  if (!g_cancellable_is_cancelled (q->cancel)) {           /* not superseded by a newer word, nor closed */
    Search *s = q->s;
    gtk_list_box_remove_all (GTK_LIST_BOX (s->results));
    if (!ok || !out || !json_parser_load_from_data (jp, out, -1, NULL) ||
        !root_object (jp)) {
      search_failed (s);
    } else {
      JsonObject *o = root_object (jp);
      JsonArray *list = json_object_has_member (o, "results") ? json_object_get_array_member (o, "results") : NULL;
      for (guint i = 0; list && i < json_array_get_length (list); i++)
        search_add (s, json_array_get_object_element (list, i));
      search_status (s, gtk_widget_get_first_child (s->results) ? NULL : _ ("No city found."));
    }
  }
  g_object_unref (q->cancel);
  g_free (q);
}

static gboolean
search_now (gpointer data)
{
  Search *s = data;
  g_autofree char *text = g_strstrip (g_strdup (gtk_editable_get_text (GTK_EDITABLE (s->entry))));
  g_autofree char *q = g_uri_escape_string (text, NULL, FALSE);
  g_autofree char *lang = lang_code ();
  g_autofree char *url = g_strdup_printf (GEOCODE_URL "?name=%s&count=%d&language=%s&format=json", q, GEOCODE_COUNT, lang);
  g_autofree char *wait = g_strdup_printf ("%d", GEOCODE_WAIT_S);
  const char *argv[] = { "curl", "-sf", "--max-time", wait, "-A", UA, url, NULL };
  GSubprocess *sp = g_subprocess_newv (argv, G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL);

  s->delay = 0;
  if (!sp) {
    search_failed (s);
    return G_SOURCE_REMOVE;
  }
  search_status (s, _ ("Searching…"));
  Query *query = g_new0 (Query, 1);
  query->s = s;
  query->cancel = g_object_ref (s->cancel);
  g_subprocess_communicate_utf8_async (sp, NULL, s->cancel, searched, query);
  g_object_unref (sp);
  return G_SOURCE_REMOVE;
}

static void
search_changed (GtkEditable *entry, Search *s)
{
  g_autofree char *text = g_strstrip (g_strdup (gtk_editable_get_text (entry)));

  g_clear_handle_id (&s->delay, g_source_remove);
  g_cancellable_cancel (s->cancel);
  g_object_unref (s->cancel);
  s->cancel = g_cancellable_new ();
  gtk_list_box_remove_all (GTK_LIST_BOX (s->results));
  if (g_utf8_strlen (text, -1) < GEOCODE_MIN_LEN)
    search_status (s, _ ("Type the name of a city."));
  else
    s->delay = g_timeout_add (SEARCH_DELAY_MS, search_now, s);
}

/* a page's column of cards, scrolled */
static GtkWidget *
column_new (GtkWidget **scroller)
{
  GtkWidget *column = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);

  gtk_widget_add_css_class (column, "neo-column");
  *scroller = spongy_scroll_view_new ();
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (*scroller), column);
  gtk_widget_set_vexpand (*scroller, TRUE);
  return column;
}

static void
on_choose (GtkWidget *button, Page *p)
{
  GtkWidget *column, *scroller, *bar, *mine;
  Search *s;

  if (p->search)
    return;
  s = p->search = g_new0 (Search, 1);
  s->p = p;
  s->cancel = g_cancellable_new ();
  s->page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (s->page, "neo-ground");
  bar = neo_search_new (_ ("Search for a city"), G_CALLBACK (on_search_back), p, &s->entry);
  gtk_box_append (GTK_BOX (s->page), bar);
  column = column_new (&scroller);
  gtk_box_append (GTK_BOX (s->page), scroller);

  mine = neo_row_new (neo_group_new (column, NULL), "find-location-symbolic", "blue", _ ("Use my location"),
                      _ ("Needs Location turned on in Settings"));
  neo_row_on_activate (mine, mine_activated, p);
  s->status = label ("", "neo-note", 0);
  gtk_label_set_wrap (GTK_LABEL (s->status), TRUE);
  gtk_box_append (GTK_BOX (column), s->status);
  s->results = neo_group_new (column, NULL);
  search_status (s, _ ("Type the name of a city."));

  g_signal_connect (s->entry, "changed", G_CALLBACK (search_changed), s);
  gtk_overlay_add_overlay (neo_window_get_overlay (p->win), s->page);
  gtk_widget_grab_focus (s->entry);
}

static void
page_free (Page *p)
{
  geo_stop (p);
  if (p->search) {
    g_clear_handle_id (&p->search->delay, g_source_remove);
    g_cancellable_cancel (p->search->cancel);
    g_object_unref (p->search->cancel);
    g_free (p->search);
  }
  g_clear_object (&p->system);
  g_free (p->place);
  g_free (p);
}

/* ---- the window ---- */

/* reload: the forecast for the place shown, and where the phone is now */
static void
refresh_clicked (GtkWidget *b, Page *p)
{
  if (p->have_place)
    fetch (p);
  where (p);
}

/* back (Alt+Left from Neo's edge swipe) and Escape close the search, then the app, back to the home screen */
static gboolean
on_back (GtkWidget *win, GVariant *args, gpointer data)
{
  Page *p = data;

  if (p->search)
    close_search (p);
  else
    gtk_window_close (GTK_WINDOW (win));
  return TRUE;
}

static void
add_back (GtkWidget *win, Page *p)
{
  GtkEventController *keys = gtk_shortcut_controller_new ();
  gtk_shortcut_controller_set_scope (GTK_SHORTCUT_CONTROLLER (keys), GTK_SHORTCUT_SCOPE_GLOBAL);
  gtk_shortcut_controller_add_shortcut (GTK_SHORTCUT_CONTROLLER (keys),
    gtk_shortcut_new (gtk_alternative_trigger_new (gtk_shortcut_trigger_parse_string ("<Alt>Left"),
                                                   gtk_shortcut_trigger_parse_string ("Escape")),
                      gtk_callback_action_new (on_back, p, NULL)));
  gtk_widget_add_controller (win, keys);
}

static GtkWidget *
bar_button (GtkWidget *bar, const char *icon, const char *name, GCallback clicked, Page *p)
{
  GtkWidget *b = neo_icon_button_new (icon);

  gtk_accessible_update_property (GTK_ACCESSIBLE (b), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
  g_signal_connect (b, "clicked", clicked, p);
  gtk_box_append (GTK_BOX (bar), b);
  return b;
}

static void
activate (GtkApplication *app, gpointer data)
{
  GtkWindow *have = gtk_application_get_active_window (app);
  if (have) {
    gtk_window_present (have);
    return;
  }
  neo_init ();
  GtkCssProvider *css = gtk_css_provider_new ();
  gtk_css_provider_load_from_resource (css, "/de/yesman/NeoWeather/style.css");
  gtk_style_context_add_provider_for_display (gdk_display_get_default (), GTK_STYLE_PROVIDER (css),
                                              GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  g_object_unref (css);

  Page *p = g_new0 (Page, 1);
  GtkWidget *win = p->win = neo_window_new (app);
  g_object_set_data_full (G_OBJECT (win), "page", p, (GDestroyNotify) page_free);
  gtk_window_set_title (GTK_WINDOW (win), _ ("Weather"));
  add_back (win, p);

  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *scroller;
  GtkWidget *bar = neo_header_new (_ ("Weather"), TRUE);      /* the place, once there is one */
  p->title = neo_header_get_title (bar);
  p->spinner = gtk_spinner_new ();
  g_object_bind_property (p->spinner, "spinning", p->spinner, "visible", G_BINDING_SYNC_CREATE);
  gtk_box_append (GTK_BOX (bar), p->spinner);
  bar_button (bar, "mark-location-symbolic", _ ("Choose a city"), G_CALLBACK (on_choose), p);
  bar_button (bar, "view-refresh-symbolic", _ ("Refresh"), G_CALLBACK (refresh_clicked), p);
  gtk_box_append (GTK_BOX (box), bar);
  p->stack = gtk_stack_new ();
  gtk_widget_set_vexpand (p->stack, TRUE);
  p->body = column_new (&scroller);
  gtk_box_append (GTK_BOX (box), p->stack);
  neo_window_set_content (GTK_WINDOW (win), box);
  show_empty (p, "find-location-symbolic", _ ("Finding where you are…"), NULL, NULL);
  gtk_stack_add_named (GTK_STACK (p->stack), scroller, "page");

  gtk_window_present (GTK_WINDOW (win));
  /* the last place at once, then where the phone is now */
  if (load_place (p)) {
    if (!load_cache (p))
      fetch (p);
  }
  where (p);
}

int
main (int argc, char **argv)
{
  setlocale (LC_ALL, "");
  bindtextdomain (GETTEXT_PACKAGE, LOCALEDIR);
  bind_textdomain_codeset (GETTEXT_PACKAGE, "UTF-8");
  textdomain (GETTEXT_PACKAGE);
  g_autoptr (GtkApplication) app = gtk_application_new ("de.yesman.NeoWeather", G_APPLICATION_DEFAULT_FLAGS);
  g_signal_connect (app, "activate", G_CALLBACK (activate), NULL);
  return g_application_run (G_APPLICATION (app), argc, argv);
}
