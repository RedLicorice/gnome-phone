/* Time zones (cal-tz-picker.h): com.android.timezonepicker as Etar ships it — TimeZoneData, TimeZoneInfo,
 * TimeZonePickerView, TimeZoneResultAdapter, TimeZoneFilterTypeAdapter, TimeZonePickerUtils — on ICU (ucal, uloc)
 * and the system's zone.tab.
 *
 * The zones (TimeZoneData): zone.tab's, grouped by country (uloc_getDisplayCountry; PS is "Palestine"), a zone left
 * out when its country already has one with the same rules (hasSameRules: the same raw offset, and for a zone with
 * daylight saving time the same transitions, here since 1970); the zone being edited goes in at its zone.tab line
 * (an old id found through ICU's IANA id, as the library's "backward" file does) ahead of an identical one; then the
 * Etc/GMT zones, which have no country. Sorted by the offset now (east first), the country (none last), the
 * standard name. Each row: the name at the event's time (or one of the library's renames, "Mountain Standard -
 * Arizona"), the time now in the zone with its offset and the sun of a zone with DST, the country.
 *
 * The page: the search field over a card of zones. With nothing typed they are the zone being edited, then the three
 * chosen last (newest first). Typing lists countries and offsets ("+5", "gmt-3", a country's start, a word in it, its
 * initials, "usa"); one tapped lists that country's zones or that hour's. A zone tapped is the answer, and the page
 * goes. */
#include "cal-tz-picker.h"
#include "cal-format.h"
#include "cal-page.h"
#include "cal-window.h"

#include <glib/gi18n.h>
#include <neo.h>
#include <spongy-gtk.h>
#include <string.h>
#include <unicode/ucal.h>
#include <unicode/uenum.h>
#include <unicode/uloc.h>
#include <unicode/ustring.h>

/* a zone with daylight saving time: a sun in the text's own colour (U+FE0E: a glyph, not an emoji) */
#define DST_SYMBOL "\u2600\ufe0e"
#define MAX_RECENTS 3                   /* TimeZoneResultAdapter.MAX_RECENT_TIMEZONES */
#define OFFSET_BASE 20                  /* TimeZoneData.OFFSET_ARRAY_OFFSET: hours −20 … +19 */
#define OFFSET_SLOTS 40
#define HOUR_MS 3600000
#define MONTH_MS (30.44 * 24 * HOUR_MS)
#define SINCE_MS 0.0                    /* hasSameRules compares the transitions from 1970 … */
#define UNTIL_MS 2145916800000.0        /* … to 2038, the span zic writes out */

/* --- ICU */

static char *
utf8 (const UChar *text, int32_t length)
{
  UErrorCode status = U_ZERO_ERROR;
  int32_t size = 0;
  char *out;

  u_strToUTF8 (NULL, 0, &size, text, length, &status);
  if (status != U_BUFFER_OVERFLOW_ERROR && U_FAILURE (status))
    return NULL;
  status = U_ZERO_ERROR;
  out = g_malloc (size + 1);
  u_strToUTF8 (out, size + 1, NULL, text, length, &status);
  if (U_FAILURE (status))
    g_clear_pointer (&out, g_free);
  return out;
}

static UCalendar *
calendar_new (void)
{
  UErrorCode status = U_ZERO_ERROR;
  UCalendar *calendar = ucal_open (NULL, 0, uloc_getDefault (), UCAL_GREGORIAN, &status);

  return U_SUCCESS (status) ? calendar : NULL;
}

/* @id into @calendar; FALSE for an id ICU does not know (it would quietly be "Etc/Unknown", GMT) */
static gboolean
set_zone (UCalendar *calendar, const char *id)
{
  UChar zone[128], canonical[128];
  UErrorCode status = U_ZERO_ERROR;
  UBool system = FALSE;

  if (!id || strlen (id) >= G_N_ELEMENTS (zone) || !g_str_is_ascii (id))
    return FALSE;
  u_uastrcpy (zone, id);
  ucal_getCanonicalTimeZoneID (zone, -1, canonical, G_N_ELEMENTS (canonical), &system, &status);
  if (U_FAILURE (status) || !system)
    return FALSE;
  ucal_setTimeZone (calendar, zone, -1, &status);
  return U_SUCCESS (status);
}

/* the zone's offset from UTC at @ms, and whether it is daylight time then */
static int
offset_at (UCalendar *calendar, UDate ms, gboolean *dst)
{
  UErrorCode status = U_ZERO_ERROR;
  int zone, daylight;

  ucal_setMillis (calendar, ms, &status);
  zone = ucal_get (calendar, UCAL_ZONE_OFFSET, &status);
  daylight = ucal_get (calendar, UCAL_DST_OFFSET, &status);
  if (dst)
    *dst = daylight != 0;
  return U_SUCCESS (status) ? zone + daylight : 0;
}

static UDate
now_ms (void)
{
  return (UDate) (g_get_real_time () / 1000);
}

static UDate
year_start_ms (void)
{
  g_autoptr(GDateTime) now = g_date_time_new_now_utc ();
  g_autoptr(GDateTime) start = g_date_time_new_utc (g_date_time_get_year (now), 1, 1, 0, 0, 0);

  return (UDate) g_date_time_to_unix (start) * 1000;
}

/* TimeZone.useDaylightTime: daylight time this year or next */
static gboolean
uses_daylight (UCalendar *calendar, UDate year_start)
{
  for (int i = 0; i < 24; i++)
    {
      gboolean dst;

      offset_at (calendar, year_start + i * MONTH_MS, &dst);
      if (dst)
        return TRUE;
    }
  return FALSE;
}

/* TimeZone.getDisplayName(daylight, LONG, the default locale) */
static char *
display_name (UCalendar *calendar, gboolean dst)
{
  UChar name[256];
  UErrorCode status = U_ZERO_ERROR;
  int32_t length = ucal_getTimeZoneDisplayName (calendar, dst ? UCAL_DST : UCAL_STANDARD, uloc_getDefault (), name,
                                                G_N_ELEMENTS (name), &status);

  return U_SUCCESS (status) ? utf8 (name, length) : NULL;
}

/* an IANA id from what an event may carry: libical's prefixed ids, a Windows name (an Outlook invitation's) */
static char *
normalize_id (const char *tzid)
{
  static const char *prefixes[] = { "/freeassociation.sourceforge.net/Tzfile/", "/freeassociation.sourceforge.net/" };
  UCalendar *calendar;
  UChar windows[128], iana[128];
  UErrorCode status = U_ZERO_ERROR;
  gboolean known;
  int32_t length;

  if (!tzid || !*tzid)
    return NULL;
  for (guint i = 0; i < G_N_ELEMENTS (prefixes); i++)
    if (g_str_has_prefix (tzid, prefixes[i]))
      return g_strdup (tzid + strlen (prefixes[i]));
  calendar = calendar_new ();
  known = !calendar || set_zone (calendar, tzid);
  g_clear_pointer (&calendar, ucal_close);
  if (known || strlen (tzid) >= G_N_ELEMENTS (windows) || !g_str_is_ascii (tzid))
    return g_strdup (tzid);
  u_uastrcpy (windows, tzid);
  length = ucal_getTimeZoneIDForWindowsID (windows, -1, NULL, iana, G_N_ELEMENTS (iana), &status);
  return U_SUCCESS (status) && length > 0 ? utf8 (iana, length) : g_strdup (tzid);
}

/* the library's renames (timezone_rename_ids, timezone_rename_labels): names ICU gives several zones alike */
static const struct {
  const char *id, *label;
} renames[] = {
  { "Australia/Darwin", N_("Australian Central - NT") },
  { "Australia/Adelaide", N_("Australian Central - SA") },
  { "Australia/Brisbane", N_("Australian Eastern - QLD") },
  { "Australia/Sydney", N_("Australian Eastern - NSW") },
  { "America/Dawson_Creek", N_("Mountain Standard - Dawson Creek") },
  { "America/Regina", N_("Central Standard - Saskatchewan") },
  { "America/Atikokan", N_("Eastern Standard - Atikokan") },
  { "America/Blanc-Sablon", N_("Atlantic Standard - Quebec") },
  { "Pacific/Honolulu", N_("Hawaii-Aleutian - Hawaii") },
  { "America/Adak", N_("Hawaii-Aleutian - Alaska") },
  { "America/Metlakatla", N_("Pacific Standard - Metlakatla") },
  { "America/Phoenix", N_("Mountain Standard - Arizona") },
  { "America/Tijuana", N_("Pacific - Baja California") },
  { "America/Ojinaga", N_("Mountain - Chihuahua") },
  { "America/Matamoros", N_("Central - Tamaulipas") },
  { "America/Hermosillo", N_("Mountain - Sonora") },
  { "Africa/Juba", N_("East Africa Time") },
  { "America/Kralendijk", N_("Atlantic Standard Time") },
  { "America/Lower_Princes", N_("Atlantic Standard Time") },
  { "Europe/Minsk", N_("Eastern European Time") },
  { "Europe/Kaliningrad", N_("Kaliningrad Time") },
  { "America/Porto_Velho", N_("Amazon - Rondônia") },
  { "America/Belem", N_("Brasilia - Pará") },
};

static const char *
renamed (const char *id)
{
  for (guint i = 0; i < G_N_ELEMENTS (renames); i++)
    if (g_str_equal (id, renames[i].id))
      return _(renames[i].label);
  return NULL;
}

/* TimeZonePickerUtils.appendGmtOffset: "GMT+1", "GMT-3:30", "GMT+0" */
static void
append_gmt_offset (GString *text, int offset)
{
  int p = ABS (offset), minutes = (p / 60000) % 60;

  g_string_append_printf (text, "GMT%c%d", offset < 0 ? '-' : '+', p / HOUR_MS);
  if (minutes)
    g_string_append_printf (text, ":%02d", minutes);
}

char *
cal_tz_label (const char *tzid, gint64 at)
{
  g_autofree char *id = normalize_id (tzid);
  g_autofree char *name = NULL;
  UCalendar *calendar = calendar_new ();
  GString *text;
  gboolean dst, daylight;
  int offset;

  if (!id || !calendar || !set_zone (calendar, id))
    {
      g_clear_pointer (&calendar, ucal_close);
      return g_strdup (tzid ? tzid : "");
    }
  offset = offset_at (calendar, at ? (UDate) at * 1000 : now_ms (), &dst);
  name = renamed (id) ? g_strdup (renamed (id)) : display_name (calendar, dst);
  daylight = uses_daylight (calendar, year_start_ms ());
  ucal_close (calendar);
  text = g_string_new (name ? name : id);
  g_string_append (text, "  ");
  append_gmt_offset (text, offset);
  if (daylight)
    g_string_append (text, " " DST_SYMBOL);
  return g_string_free (text, FALSE);
}

/* --- the zones (TimeZoneData) */

typedef struct {
  char *id;
  char *country;                /* NULL: an Etc/GMT zone */
  int raw;                      /* getRawOffset */
  int offset;                   /* getNowOffsetMillis */
  gboolean dst;                 /* useDaylightTime */
  GArray *transitions;          /* since 1970: the time and the offset after it; a DST zone's, when asked for */
  char *sort_name;              /* getDisplayName(Locale): the standard name, the sort's last key */
  char *name;                   /* mDisplayName */
} Zone;

static void
zone_free (gpointer data)
{
  Zone *zone = data;

  g_free (zone->id);
  g_free (zone->country);
  g_clear_pointer (&zone->transitions, g_array_unref);
  g_free (zone->sort_name);
  g_free (zone->name);
  g_free (zone);
}

typedef struct {
  UCalendar *calendar;
  GPtrArray *zones;             /* Zone, sorted */
  char *current_id;             /* mDefaultTimeZoneId */
  Zone *current;                /* mDefaultTimeZoneInfo, or NULL */
  int current_index;
  GPtrArray *countries;         /* the countries in list order (the zones' strings) */
  GHashTable *by_country;       /* country → GArray of indices */
  GArray *by_offset[OFFSET_SLOTS];
} Zones;

static void
zones_free (Zones *zones)
{
  g_clear_pointer (&zones->calendar, ucal_close);
  g_free (zones->current_id);
  g_ptr_array_unref (zones->zones);
  g_ptr_array_unref (zones->countries);
  g_hash_table_unref (zones->by_country);
  for (int i = 0; i < OFFSET_SLOTS; i++)
    g_clear_pointer (&zones->by_offset[i], g_array_unref);
  g_free (zones);
}

static Zone *
zone_new (Zones *zones, const char *id, const char *country, UDate now, UDate year_start)
{
  UErrorCode status = U_ZERO_ERROR;
  Zone *zone;

  if (!set_zone (zones->calendar, id))
    return NULL;
  zone = g_new0 (Zone, 1);
  zone->id = g_strdup (id);
  zone->country = g_strdup (country);
  ucal_setMillis (zones->calendar, now, &status);
  zone->raw = ucal_get (zones->calendar, UCAL_ZONE_OFFSET, &status);
  zone->offset = zone->raw + ucal_get (zones->calendar, UCAL_DST_OFFSET, &status);
  zone->dst = uses_daylight (zones->calendar, year_start);
  return zone;
}

/* ZoneInfo's transitions, as far as the list needs them: each change of offset from 1970 to 2038 */
static GArray *
transitions (Zones *zones, Zone *zone)
{
  UErrorCode status = U_ZERO_ERROR;
  UDate next;

  if (zone->transitions)
    return zone->transitions;
  zone->transitions = g_array_new (FALSE, FALSE, sizeof (double));
  if (!set_zone (zones->calendar, zone->id))
    return zone->transitions;
  ucal_setMillis (zones->calendar, SINCE_MS, &status);
  for (int i = 0; i < 1000; i++)
    {
      double offset;

      if (!ucal_getTimeZoneTransitionDate (zones->calendar, UCAL_TZ_TRANSITION_NEXT, &next, &status)
          || U_FAILURE (status) || next >= UNTIL_MS)
        break;
      offset = offset_at (zones->calendar, next, NULL);
      g_array_append_val (zone->transitions, next);
      g_array_append_val (zone->transitions, offset);
    }
  return zone->transitions;
}

/* TimeZoneInfo.hasSameRules (ZoneInfo.hasSameRules) */
static gboolean
same_rules (Zones *zones, Zone *a, Zone *b)
{
  GArray *ta, *tb;

  if (a->raw != b->raw || a->dst != b->dst)
    return FALSE;
  if (!a->dst)
    return TRUE;
  ta = transitions (zones, a);
  tb = transitions (zones, b);
  return ta->len == tb->len && memcmp (ta->data, tb->data, ta->len * sizeof (double)) == 0;
}

/* getIdenticalTimeZoneInTheCountry */
static int
identical_in_country (Zones *zones, Zone *zone)
{
  for (guint i = 0; i < zones->zones->len; i++)
    {
      Zone *other = zones->zones->pdata[i];

      if (g_strcmp0 (other->country, zone->country) == 0 && same_rules (zones, other, zone))
        return (int) i;
    }
  return -1;
}

/* getCountryNames: the country in the default locale; Palestine by the library's own name */
static const char *
country_name (const char *code)
{
  static GHashTable *names;
  char *name;

  if (!names)
    names = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);
  if (g_hash_table_lookup_extended (names, code, NULL, (gpointer *) &name))
    return name;
  if (g_ascii_strcasecmp (code, "PS") == 0)
    name = g_strdup (_("Palestine"));
  else
    {
      g_autofree char *locale = g_strdup_printf ("_%s", code);
      UChar text[128];
      UErrorCode status = U_ZERO_ERROR;
      int32_t length = uloc_getDisplayCountry (locale, uloc_getDefault (), text, G_N_ELEMENTS (text), &status);

      name = U_SUCCESS (status) && length > 0 ? utf8 (text, length) : NULL;
      if (g_strcmp0 (name, code) == 0)
        g_clear_pointer (&name, g_free);
    }
  g_hash_table_insert (names, g_strdup (code), name);
  return name;
}

typedef struct {
  Zones *zones;
  GHashTable *done;             /* processedTimeZones */
  const char *current, *current_iana;
  UDate now, year_start;
} Loader;

/* one zone.tab line: the zone being edited first when this is its line, then this one unless the country has its
 * like */
static void
add_location (Loader *loader, const char *code, const char *id)
{
  const char *country = country_name (code);
  Zone *zone;

  if (loader->current && !loader->zones->current && g_str_equal (id, loader->current_iana))
    {
      Zone *current = zone_new (loader->zones, loader->current, country, loader->now, loader->year_start);

      if (current)
        {
          int same = identical_in_country (loader->zones, current);

          if (same < 0)
            g_ptr_array_add (loader->zones->zones, current);
          else
            g_ptr_array_insert (loader->zones->zones, same, current);
          loader->zones->current = current;
        }
    }
  zone = zone_new (loader->zones, id, country, loader->now, loader->year_start);
  if (!zone)
    return;
  g_hash_table_add (loader->done, g_strdup (id));
  if (identical_in_country (loader->zones, zone) < 0)
    g_ptr_array_add (loader->zones->zones, zone);
  else
    zone_free (zone);
}

/* zone.tab, or without tzdata ICU's own zones by country */
static void
load_locations (Loader *loader)
{
  g_autofree char *contents = NULL;

  if (g_file_get_contents ("/usr/share/zoneinfo/zone.tab", &contents, NULL, NULL))
    {
      g_auto(GStrv) lines = g_strsplit (contents, "\n", -1);

      for (char **line = lines; *line; line++)
        {
          g_auto(GStrv) fields = NULL;

          if (**line == '#' || !**line)
            continue;
          fields = g_strsplit (*line, "\t", 4);
          if (g_strv_length (fields) >= 3)
            add_location (loader, fields[0], fields[2]);
        }
      return;
    }
  for (const char *const *code = uloc_getISOCountries (); *code; code++)
    {
      UErrorCode status = U_ZERO_ERROR;
      UEnumeration *ids = ucal_openTimeZoneIDEnumeration (UCAL_ZONE_TYPE_CANONICAL_LOCATION, *code, NULL, &status);
      const char *id;

      while (U_SUCCESS (status) && (id = uenum_next (ids, NULL, &status)))
        add_location (loader, *code, id);
      uenum_close (ids);
    }
}

/* TimeZoneInfo.compareTo */
static int
zone_compare (gconstpointer pa, gconstpointer pb)
{
  const Zone *a = *(Zone **) pa, *b = *(Zone **) pb;
  int diff;

  if (a->offset != b->offset)
    return b->offset < a->offset ? -1 : 1;
  if (!a->country && b->country)
    return 1;
  if (a->country && !b->country)
    return -1;
  if (a->country && (diff = strcmp (a->country, b->country)))
    return diff;
  return g_strcmp0 (a->sort_name, b->sort_name);
}

static Zones *
zones_new (const char *current, gint64 at)
{
  Zones *zones = g_new0 (Zones, 1);
  g_autofree char *iana = NULL;
  Loader loader = { zones, g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL), current, NULL,
                    now_ms (), year_start_ms () };
  UDate when = at ? (UDate) at * 1000 : loader.now;
  UErrorCode status = U_ZERO_ERROR;
  UEnumeration *all;
  const char *id;

  zones->calendar = calendar_new ();
  zones->current_id = g_strdup (current);
  zones->zones = g_ptr_array_new_with_free_func (zone_free);
  zones->countries = g_ptr_array_new ();
  zones->by_country = g_hash_table_new_full (g_str_hash, g_str_equal, NULL, (GDestroyNotify) g_array_unref);
  zones->current_index = -1;
  if (!zones->calendar)
    {
      g_hash_table_unref (loader.done);
      return zones;
    }

  /* the zone being edited under its zone.tab id: "Asia/Calcutta" is listed as "Asia/Kolkata" */
  if (current && g_str_is_ascii (current) && strlen (current) < 128)
    {
      UChar zone[128], found[128];
      int32_t length;

      u_uastrcpy (zone, current);
      length = ucal_getIanaTimeZoneID (zone, -1, found, G_N_ELEMENTS (found), &status);
      iana = U_SUCCESS (status) && length > 0 ? utf8 (found, length) : NULL;
      status = U_ZERO_ERROR;
    }
  loader.current_iana = iana ? iana : current;
  load_locations (&loader);

  /* the Etc/GMT zones, one for each offset */
  all = ucal_openTimeZones (&status);
  while (U_SUCCESS (status) && (id = uenum_next (all, NULL, &status)))
    {
      Zone *zone;

      if (g_hash_table_contains (loader.done, id) || !g_str_has_prefix (id, "Etc/GMT"))
        continue;
      zone = zone_new (zones, id, NULL, loader.now, loader.year_start);
      if (zone && identical_in_country (zones, zone) < 0)
        g_ptr_array_add (zones->zones, zone);
      else if (zone)
        zone_free (zone);
    }
  uenum_close (all);
  g_hash_table_unref (loader.done);

  for (guint i = 0; i < zones->zones->len; i++)
    {
      Zone *zone = zones->zones->pdata[i];

      set_zone (zones->calendar, zone->id);
      zone->sort_name = display_name (zones->calendar, FALSE);
    }
  g_ptr_array_sort (zones->zones, zone_compare);

  for (guint i = 0; i < zones->zones->len; i++)
    {
      Zone *zone = zones->zones->pdata[i];
      int slot = OFFSET_BASE + zone->offset / HOUR_MS;
      gboolean dst;

      set_zone (zones->calendar, zone->id);
      offset_at (zones->calendar, when, &dst);
      zone->name = renamed (zone->id) ? g_strdup (renamed (zone->id)) : display_name (zones->calendar, dst);
      if (!zone->name)
        zone->name = g_strdup (zone->id);
      if (zone == zones->current)
        zones->current_index = (int) i;
      if (zone->country)
        {
          GArray *group = g_hash_table_lookup (zones->by_country, zone->country);

          if (!group)
            {
              group = g_array_new (FALSE, FALSE, sizeof (int));
              g_hash_table_insert (zones->by_country, zone->country, group);
              g_ptr_array_add (zones->countries, zone->country);
            }
          g_array_append_val (group, i);
        }
      if (slot >= 0 && slot < OFFSET_SLOTS)
        {
          if (!zones->by_offset[slot])
            zones->by_offset[slot] = g_array_new (FALSE, FALSE, sizeof (int));
          g_array_append_val (zones->by_offset[slot], i);
        }
    }
  return zones;
}

static gboolean
has_hour (Zones *zones, int hours)
{
  int slot = hours + OFFSET_BASE;

  return slot >= 0 && slot < OFFSET_SLOTS && zones->by_offset[slot];
}

static int
find_zone (Zones *zones, const char *id)
{
  for (guint i = 0; i < zones->zones->len; i++)
    if (g_str_equal (((Zone *) zones->zones->pdata[i])->id, id))
      return (int) i;
  return -1;
}

/* --- the zones chosen last (preferences_recent_timezones, oldest first): the app's setting when its schema has
 * the key, else for as long as the app runs */

static GPtrArray *recent_memory;

static GSettings *
recent_settings (void)
{
  GSettingsSchemaSource *source = g_settings_schema_source_get_default ();
  g_autoptr(GSettingsSchema) schema = source ? g_settings_schema_source_lookup (source, "de.yesman.Calendar", TRUE)
                                             : NULL;

  if (!schema || !g_settings_schema_has_key (schema, "recent-timezones"))
    return NULL;
  return g_settings_new_full (schema, NULL, NULL);
}

static char **
recent_zones (void)
{
  g_autoptr(GSettings) settings = recent_settings ();
  GStrvBuilder *builder;

  if (settings)
    return g_settings_get_strv (settings, "recent-timezones");
  builder = g_strv_builder_new ();
  for (guint i = 0; recent_memory && i < recent_memory->len; i++)
    g_strv_builder_add (builder, recent_memory->pdata[i]);
  {
    char **zones = g_strv_builder_end (builder);

    g_strv_builder_unref (builder);
    return zones;
  }
}

/* saveRecentTimezone: the zone last, once; the oldest go past three */
static void
save_recent (const char *id)
{
  g_autoptr(GSettings) settings = recent_settings ();
  g_auto(GStrv) old = recent_zones ();
  g_autoptr(GPtrArray) recents = g_ptr_array_new ();
  g_autoptr(GStrvBuilder) builder = g_strv_builder_new ();
  g_auto(GStrv) strv = NULL;

  for (char **zone = old; *zone; zone++)
    if (!g_str_equal (*zone, id) && !g_ptr_array_find_with_equal_func (recents, *zone, g_str_equal, NULL))
      g_ptr_array_add (recents, *zone);
  while (recents->len >= MAX_RECENTS)
    g_ptr_array_remove_index (recents, 0);
  g_ptr_array_add (recents, (gpointer) id);
  for (guint i = 0; i < recents->len; i++)
    g_strv_builder_add (builder, recents->pdata[i]);
  strv = g_strv_builder_end (builder);
  if (settings)
    g_settings_set_strv (settings, "recent-timezones", (const char *const *) strv);
  else
    {
      if (!recent_memory)
        recent_memory = g_ptr_array_new_with_free_func (g_free);
      g_ptr_array_set_size (recent_memory, 0);
      for (char **zone = strv; *zone; zone++)
        g_ptr_array_add (recent_memory, g_strdup (*zone));
    }
}

/* --- the search (TimeZoneFilterTypeAdapter) */

enum { FILTER_GMT, FILTER_COUNTRY };

typedef struct {
  int type;
  char *text;
  int hours;
} Suggestion;

static void
suggestion_free (gpointer data)
{
  Suggestion *suggestion = data;

  g_free (suggestion->text);
  g_free (suggestion);
}

static void
suggest (GPtrArray *found, int type, char *text, int hours)
{
  Suggestion *suggestion = g_new0 (Suggestion, 1);

  suggestion->type = type;
  suggestion->text = text;
  suggestion->hours = hours;
  g_ptr_array_add (found, suggestion);
}

/* parseNum: [+-]?d{1,2} from @start, else G_MININT */
static int
parse_num (const char *text, gsize start)
{
  gsize i = start, length = strlen (text);
  int sign = 1, number;

  if (i >= length)
    return G_MININT;
  if (text[i] == '-' || text[i] == '+')
    {
      sign = text[i] == '-' ? -1 : 1;
      if (++i >= length)
        return G_MININT;
    }
  if (!g_ascii_isdigit (text[i]))
    return G_MININT;
  number = text[i++] - '0';
  if (i < length)
    {
      if (!g_ascii_isdigit (text[i]))
        return G_MININT;
      number = number * 10 + text[i++] - '0';
    }
  return i == length ? sign * number : G_MININT;
}

/* handleSearchByGmt: "1" offers GMT+19 … GMT+10 as well, "-1" GMT-10 … GMT-19 */
static void
search_by_gmt (Zones *zones, GPtrArray *found, int number, gboolean positive_only)
{
  if (number >= 0)
    {
      if (number == 1)
        for (int i = 19; i >= 10; i--)
          if (has_hour (zones, i))
            suggest (found, FILTER_GMT, g_strdup_printf ("GMT+%d", i), i);
      if (has_hour (zones, number))
        suggest (found, FILTER_GMT, g_strdup_printf ("GMT+%d", number), number);
      number = -number;
    }
  if (!positive_only && number != 0)
    {
      if (has_hour (zones, number))
        suggest (found, FILTER_GMT, g_strdup_printf ("GMT%d", number), number);
      if (number == -1)
        for (int i = -10; i >= -19; i--)
          if (has_hour (zones, i))
            suggest (found, FILTER_GMT, g_strdup_printf ("GMT%d", i), i);
    }
}

/* isStartingInitialsFor: "ua" for "united arab emirates", "us" for "u.s. virgin islands" */
static gboolean
starting_initials (const char *prefix, const char *text)
{
  glong count = g_utf8_strlen (prefix, -1), matched = 0;
  gboolean word_break = TRUE;

  for (const char *p = text; *p; p = g_utf8_next_char (p))
    {
      gunichar c = g_utf8_get_char (p);

      if (!g_unichar_isalpha (c))
        {
          word_break = TRUE;
          continue;
        }
      if (word_break)
        {
          if (g_utf8_get_char (g_utf8_offset_to_pointer (prefix, matched++)) != c)
            return FALSE;
          if (matched == count)
            return TRUE;
          word_break = FALSE;
        }
    }
  return g_str_equal (prefix, "usa") && g_str_equal (text, "united states");
}

static gboolean
country_matches (const char *prefix, const char *country)
{
  g_autofree char *lower = g_utf8_strdown (country, -1);

  if (g_str_has_prefix (lower, prefix)
      || (g_utf8_get_char (lower) == g_utf8_get_char (prefix) && starting_initials (prefix, lower)))
    return TRUE;
  /* "Korea" finds "South Korea" */
  if (strchr (lower, ' '))
    {
      g_auto(GStrv) words = g_strsplit (lower, " ", -1);

      for (char **word = words; *word; word++)
        if (g_str_has_prefix (*word, prefix))
          return TRUE;
    }
  return FALSE;
}

static int
compare_strings (gconstpointer a, gconstpointer b)
{
  return strcmp (*(const char **) a, *(const char **) b);
}

/* performFiltering */
static GPtrArray *
search (Zones *zones, const char *text)
{
  GPtrArray *found = g_ptr_array_new_with_free_func (suggestion_free);
  g_autofree char *trimmed = g_strstrip (g_strdup (text));
  g_autofree char *prefix = g_utf8_strdown (trimmed, -1);
  g_autoptr(GPtrArray) countries = g_ptr_array_new ();
  gboolean gmt_only;
  gsize start = 0;
  int number;

  if (!*prefix)
    return found;
  gmt_only = *prefix == '+' || *prefix == '-';
  if (g_str_has_prefix (prefix, "gmt"))
    {
      start = 3;
      gmt_only = TRUE;
    }
  number = parse_num (prefix, start);
  if (number != G_MININT)
    search_by_gmt (zones, found, number, prefix[start] == '+');
  if (gmt_only)
    return found;
  for (guint i = 0; i < zones->countries->len; i++)
    if (country_matches (prefix, zones->countries->pdata[i]))
      g_ptr_array_add (countries, zones->countries->pdata[i]);
  g_ptr_array_sort (countries, compare_strings);
  for (guint i = 0; i < countries->len; i++)
    suggest (found, FILTER_COUNTRY, g_strdup (countries->pdata[i]), 0);
  return found;
}

/* --- the page */

typedef struct {
  GtkWidget *window;
  Zones *zones;
  CalTzChosen chosen;
  gpointer data;
  GtkWidget *text;              /* the search */
  GtkWidget *views;             /* GtkStack: the list, or that there is nothing to list */
  GtkWidget *scroll, *column;
  gboolean setting_text;        /* a suggestion's text going in: no search */
  gboolean use_24h;
} Picker;

static void
picker_free (gpointer data)
{
  Picker *picker = data;

  zones_free (picker->zones);
  g_free (picker);
}

/* a new card for what is listed */
static GtkWidget *
clear_rows (Picker *picker)
{
  GtkWidget *child;

  while ((child = gtk_widget_get_first_child (picker->column)))
    gtk_box_remove (GTK_BOX (picker->column), child);
  spongy_scroll_view_scroll_to (SPONGY_SCROLL_VIEW (picker->scroll), 0);
  gtk_stack_set_visible_child_name (GTK_STACK (picker->views), "list");
  return neo_group_new (picker->column, NULL);
}

/* a zone chosen: kept among the recent ones, and the page goes */
static void
on_zone_row (GtkWidget *row, gpointer data)
{
  Picker *picker = data;
  GtkWidget *window = picker->window;
  Zone *zone = picker->zones->zones->pdata[GPOINTER_TO_INT (g_object_get_data (G_OBJECT (row), "cal-tz-index"))];
  g_autofree char *id = g_strdup (zone->id);

  save_recent (id);
  picker->chosen (id, picker->data);
  cal_window_pop (window);
}

/* the zone's name; under it the time now there, its offset, its country */
static void
add_zone_row (Picker *picker, GtkWidget *group, int index)
{
  Zone *zone = picker->zones->zones->pdata[index];
  g_autoptr(GDateTime) time = g_date_time_new_from_unix_utc (g_get_real_time () / G_USEC_PER_SEC
                                                             + zone->offset / 1000);
  g_autofree char *clock = g_date_time_format (time, picker->use_24h ? "%H:%M" : "%-I:%M %p");
  GString *sub = g_string_new (clock);
  GtkWidget *row;

  g_string_append (sub, "  ");
  append_gmt_offset (sub, zone->offset);
  if (zone->dst)
    g_string_append (sub, " " DST_SYMBOL);
  if (zone->country)
    g_string_append_printf (sub, " · %s", zone->country);
  row = neo_row_new (group, NULL, NULL, zone->name, sub->str);
  g_object_set_data (G_OBJECT (row), "cal-tz-index", GINT_TO_POINTER (index));
  neo_row_on_activate (row, on_zone_row, picker);
  g_string_free (sub, TRUE);
}

static void
show_zones (Picker *picker, GArray *indices)
{
  GtkWidget *group = clear_rows (picker);

  for (guint i = 0; indices && i < indices->len; i++)
    add_zone_row (picker, group, g_array_index (indices, int, i));
}

/* the zone being edited, then the ones chosen last, newest first */
static void
show_recent (Picker *picker)
{
  Zones *zones = picker->zones;
  g_auto(GStrv) recents = recent_zones ();
  g_autoptr(GArray) indices = g_array_new (FALSE, FALSE, sizeof (int));

  if (zones->current_index >= 0)
    g_array_append_val (indices, zones->current_index);
  for (int i = (int) g_strv_length (recents) - 1; i >= 0; i--)
    {
      int index = *recents[i] && g_strcmp0 (recents[i], zones->current_id) != 0 ? find_zone (zones, recents[i]) : -1;

      if (index >= 0)
        g_array_append_val (indices, index);
    }
  if (indices->len)
    show_zones (picker, indices);
  else
    gtk_box_remove (GTK_BOX (picker->column), clear_rows (picker));
}

/* a country or an offset chosen: its text in the field, the keyboard down, its zones */
static void
on_suggestion (GtkWidget *row, gpointer data)
{
  Picker *picker = data;
  Suggestion *suggestion = g_object_get_data (G_OBJECT (row), "cal-tz-suggestion");
  Zones *zones = picker->zones;
  GArray *indices = suggestion->type == FILTER_GMT ? zones->by_offset[suggestion->hours + OFFSET_BASE]
                                                   : g_hash_table_lookup (zones->by_country, suggestion->text);

  picker->setting_text = TRUE;
  gtk_editable_set_text (GTK_EDITABLE (picker->text), suggestion->text);
  picker->setting_text = FALSE;
  gtk_window_set_focus (GTK_WINDOW (picker->window), NULL);
  show_zones (picker, indices);
}

static void
on_text_changed (GtkEditable *editable, Picker *picker)
{
  const char *text = gtk_editable_get_text (editable);
  g_autoptr(GPtrArray) found = NULL;
  GtkWidget *group;

  if (picker->setting_text)
    return;
  if (!*text)
    {
      show_recent (picker);
      return;
    }
  found = search (picker->zones, text);
  if (!found->len)
    {
      gtk_stack_set_visible_child_name (GTK_STACK (picker->views), "none");
      return;
    }
  group = clear_rows (picker);
  while (found->len)
    {
      Suggestion *suggestion = g_ptr_array_steal_index (found, 0);
      GtkWidget *row = neo_row_new (group, NULL, NULL, suggestion->text, NULL);

      g_object_set_data_full (G_OBJECT (row), "cal-tz-suggestion", suggestion, suggestion_free);
      neo_row_on_activate (row, on_suggestion, picker);
    }
}

static void
on_back (NeoPressable *button, CalPage *page)
{
  cal_page_back (page);
}

void
cal_tz_picker_show (GtkWidget *parent, const char *current, gint64 at, CalTzChosen chosen, gpointer data)
{
  Picker *picker = g_new0 (Picker, 1);
  g_autofree char *id = normalize_id (current);
  GtkWidget *page;

  picker->window = GTK_WIDGET (gtk_widget_get_root (parent));
  picker->zones = zones_new (id, at);
  picker->chosen = chosen;
  picker->data = data;
  picker->use_24h = cal_format_uses_24h ();

  page = cal_page_new (picker->window);
  g_object_set_data_full (G_OBJECT (page), "cal-tz-picker", picker, picker_free);
  gtk_box_append (GTK_BOX (page), neo_search_new (_("Type country name"), G_CALLBACK (on_back), page, &picker->text));
  g_signal_connect (picker->text, "changed", G_CALLBACK (on_text_changed), picker);

  picker->column = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (picker->column, "neo-column");
  picker->scroll = spongy_scroll_view_new ();
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (picker->scroll), picker->column);
  picker->views = gtk_stack_new ();
  gtk_widget_set_vexpand (picker->views, TRUE);
  gtk_stack_add_named (GTK_STACK (picker->views), picker->scroll, "list");
  gtk_stack_add_named (GTK_STACK (picker->views),
                       neo_empty_new ("cal-schedule-symbolic", _("No results found"), NULL, NULL, NULL), "none");
  gtk_box_append (GTK_BOX (page), picker->views);
  show_recent (picker);

  cal_window_push (picker->window, page);
  gtk_widget_grab_focus (picker->text);
}
