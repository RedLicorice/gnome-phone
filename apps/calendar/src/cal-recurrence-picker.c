/* The repeat page and the rules it works on (cal-recurrence-picker.h): RFC 5545's rules as the app writes them, the model
 * between a rule and the page, and the page itself.
 *
 * Built without CAL_RECURRENCE_NO_UI it is all of them; with it, only the rule and the model, for the tests. */
#include "cal-recurrence-picker.h"

#include <glib/gi18n.h>
#include <stdlib.h>
#include <string.h>

/* --- EventRecurrence */

static const char *const day_codes[] = { "SU", "MO", "TU", "WE", "TH", "FR", "SA" };
static const char *const freq_names[] = {
  NULL, "SECONDLY", "MINUTELY", "HOURLY", "DAILY", "WEEKLY", "MONTHLY", "YEARLY",
};

enum {
  PARSED_FREQ = 1 << 0, PARSED_UNTIL = 1 << 1, PARSED_COUNT = 1 << 2, PARSED_INTERVAL = 1 << 3,
  PARSED_BYSECOND = 1 << 4, PARSED_BYMINUTE = 1 << 5, PARSED_BYHOUR = 1 << 6, PARSED_BYDAY = 1 << 7,
  PARSED_BYMONTHDAY = 1 << 8, PARSED_BYYEARDAY = 1 << 9, PARSED_BYWEEKNO = 1 << 10, PARSED_BYMONTH = 1 << 11,
  PARSED_BYSETPOS = 1 << 12, PARSED_WKST = 1 << 13,
};

static void
list_set (CalRecurList *list, int n, const int *values)
{
  g_free (list->values);
  list->n = n;
  list->values = n ? g_memdup2 (values, n * sizeof (int)) : NULL;
}

void
cal_recurrence_free (CalRecurrence *er)
{
  CalRecurList *lists[] = { &er->bysecond, &er->byminute, &er->byhour, &er->bymonthday, &er->byyearday,
                            &er->byweekno, &er->bymonth, &er->bysetpos };

  for (guint i = 0; i < G_N_ELEMENTS (lists); i++)
    g_free (lists[i]->values);
  g_free (er->until);
  g_free (er->byday);
  g_free (er->byday_num);
  g_free (er);
}

CalRecurrence *
cal_recurrence_new (int wkst)
{
  CalRecurrence *er = g_new0 (CalRecurrence, 1);

  er->wkst = wkst;
  return er;
}

/* PartParser.parseIntRange: an int (a leading '+' allowed), within [min, max], 0 only when allowed */
static gboolean
parse_int_range (const char *str, gint64 min, gint64 max, gboolean allow_zero, int *out)
{
  const char *digits;
  char *end;
  gint64 value;

  if (*str == '+')
    str++;
  digits = *str == '-' ? str + 1 : str;
  if (!g_ascii_isdigit (*digits))
    return FALSE;
  value = g_ascii_strtoll (str, &end, 10);
  /* Integer.parseInt: digits to the end, within an int */
  if (*end || value < G_MININT32 || value > G_MAXINT32)
    return FALSE;
  if (value < min || value > max || (value == 0 && !allow_zero))
    return FALSE;
  *out = (int) value;
  return TRUE;
}

/* String.split (","), which drops empty strings at the end only */
static GStrv
split_list (const char *text)
{
  GStrv items = g_strsplit (text, ",", -1);
  int n = (int) g_strv_length (items);

  while (n > 0 && !*items[n - 1])
    {
      g_free (items[n - 1]);
      items[--n] = NULL;
    }
  return items;
}

/* PartParser.parseNumberList */
static gboolean
parse_number_list (const char *text, gint64 min, gint64 max, gboolean allow_zero, CalRecurList *list)
{
  g_auto(GStrv) items = split_list (text);
  int n = (int) g_strv_length (items);
  g_autofree int *values = g_new0 (int, MAX (n, 1));

  if (n == 0)
    return FALSE;
  for (int i = 0; i < n; i++)
    if (!parse_int_range (items[i], min, max, allow_zero, &values[i]))
      return FALSE;
  list_set (list, n, values);
  return TRUE;
}

static int
weekday_of (const char *code)
{
  for (int i = 0; i < 7; i++)
    if (g_str_equal (code, day_codes[i]))
      return i;
  return -1;
}

/* ParseByDay: "1SU,-1SU" into weekdays and their numbers */
static gboolean
parse_byday (const char *value, CalRecurrence *er)
{
  g_autofree char *trimmed = g_strstrip (g_strdup (value));
  g_auto(GStrv) items = split_list (trimmed);
  int n = (int) g_strv_length (items);

  if (n == 0)
    return FALSE;
  g_free (er->byday);
  g_free (er->byday_num);
  er->byday = g_new0 (int, n);
  er->byday_num = g_new0 (int, n);
  er->byday_count = n;
  for (int i = 0; i < n; i++)
    {
      const char *item = items[i];
      int start = (int) strlen (item) - 2;

      /* parseWday: a number before the weekday's two letters */
      if (start > 0)
        {
          g_autofree char *number = g_strndup (item, start);

          if (!parse_int_range (number, -53, 53, FALSE, &er->byday_num[i]))
            return FALSE;
          item += start;
        }
      if ((er->byday[i] = weekday_of (item)) < 0)
        return FALSE;
    }
  return TRUE;
}

/* one part: its PARSED_ flag, 0 for a name without a parser, −1 for a value it refuses */
static int
parse_part (const char *name, const char *value, CalRecurrence *er)
{
  if (g_str_equal (name, "FREQ"))
    {
      for (int i = CAL_RECUR_SECONDLY; i <= CAL_RECUR_YEARLY; i++)
        if (g_str_equal (value, freq_names[i]))
          {
            er->freq = i;
            return PARSED_FREQ;
          }
      return -1;
    }
  if (g_str_equal (name, "UNTIL"))
    {
      /* VALIDATE_UNTIL is off: kept as written */
      g_free (er->until);
      er->until = g_strdup (value);
      return PARSED_UNTIL;
    }
  if (g_str_equal (name, "COUNT"))
    {
      if (!parse_int_range (value, G_MININT32, G_MAXINT32, TRUE, &er->count))
        return -1;
      if (er->count < 0)
        er->count = 1;                  /* "Invalid Count. Forcing COUNT to 1" */
      return PARSED_COUNT;
    }
  if (g_str_equal (name, "INTERVAL"))
    {
      if (!parse_int_range (value, G_MININT32, G_MAXINT32, TRUE, &er->interval))
        return -1;
      if (er->interval < 1)
        er->interval = 1;
      return PARSED_INTERVAL;
    }
  if (g_str_equal (name, "BYSECOND"))
    return parse_number_list (value, 0, 59, TRUE, &er->bysecond) ? PARSED_BYSECOND : -1;
  if (g_str_equal (name, "BYMINUTE"))
    return parse_number_list (value, 0, 59, TRUE, &er->byminute) ? PARSED_BYMINUTE : -1;
  if (g_str_equal (name, "BYHOUR"))
    return parse_number_list (value, 0, 23, TRUE, &er->byhour) ? PARSED_BYHOUR : -1;
  if (g_str_equal (name, "BYDAY"))
    return parse_byday (value, er) ? PARSED_BYDAY : -1;
  if (g_str_equal (name, "BYMONTHDAY"))
    return parse_number_list (value, -31, 31, FALSE, &er->bymonthday) ? PARSED_BYMONTHDAY : -1;
  if (g_str_equal (name, "BYYEARDAY"))
    return parse_number_list (value, -366, 366, FALSE, &er->byyearday) ? PARSED_BYYEARDAY : -1;
  if (g_str_equal (name, "BYWEEKNO"))
    return parse_number_list (value, -53, 53, FALSE, &er->byweekno) ? PARSED_BYWEEKNO : -1;
  if (g_str_equal (name, "BYMONTH"))
    return parse_number_list (value, 1, 12, FALSE, &er->bymonth) ? PARSED_BYMONTH : -1;
  if (g_str_equal (name, "BYSETPOS"))
    return parse_number_list (value, G_MININT32, G_MAXINT32, TRUE, &er->bysetpos) ? PARSED_BYSETPOS : -1;
  if (g_str_equal (name, "WKST"))
    return (er->wkst = weekday_of (value)) >= 0 ? PARSED_WKST : -1;
  return 0;
}

CalRecurrence *
cal_recurrence_parse (const char *rrule)
{
  g_autoptr(CalRecurrence) er = cal_recurrence_new (-1);
  g_autofree char *upper = NULL;
  g_auto(GStrv) parts = NULL;
  int parsed = 0;

  if (!rrule)
    return NULL;
  /* ALLOW_LOWER_CASE: the whole rule upper-cased */
  upper = g_ascii_strup (rrule, -1);
  parts = g_strsplit (upper, ";", -1);
  for (int i = 0; parts[i]; i++)
    {
      char *part = parts[i], *equal;
      int flag;

      if (!*part)                       /* ";;" */
        continue;
      equal = strchr (part, '=');
      if (!equal || equal == part || !equal[1])
        return NULL;                    /* "Missing LHS", "Missing RHS" */
      *equal = '\0';
      flag = parse_part (part, equal + 1, er);
      if (flag == 0 && g_str_has_prefix (part, "X-"))
        continue;                       /* "Ignoring custom part" */
      if (flag <= 0 || (parsed & flag))
        return NULL;                    /* no parser, a bad value, a part given twice */
      parsed |= flag;
    }
  if (!(parsed & PARSED_WKST))
    er->wkst = 1;                       /* "If not specified, week starts on Monday" */
  if (!(parsed & PARSED_FREQ))
    return NULL;
  /* both UNTIL and COUNT: ONLY_ONE_UNTIL_COUNT is off, so Etar only warns (canHandleRecurrenceRule refuses it) */
  return g_steal_pointer (&er);
}

static void
append_numbers (GString *s, const char *label, const CalRecurList *list)
{
  if (list->n <= 0)
    return;
  g_string_append (s, label);
  for (int i = 0; i < list->n; i++)
    g_string_append_printf (s, i ? ",%d" : "%d", list->values[i]);
}

char *
cal_recurrence_to_string (const CalRecurrence *er)
{
  GString *s = g_string_new ("FREQ=");

  if (er->freq >= CAL_RECUR_SECONDLY && er->freq <= CAL_RECUR_YEARLY)
    g_string_append (s, freq_names[er->freq]);
  if (er->until && *er->until)
    g_string_append_printf (s, ";UNTIL=%s", er->until);
  if (er->count != 0)
    g_string_append_printf (s, ";COUNT=%d", er->count);
  if (er->interval != 0)
    g_string_append_printf (s, ";INTERVAL=%d", er->interval);
  if (er->wkst >= 0 && er->wkst < 7)
    g_string_append_printf (s, ";WKST=%s", day_codes[er->wkst]);
  append_numbers (s, ";BYSECOND=", &er->bysecond);
  append_numbers (s, ";BYMINUTE=", &er->byminute);
  /* Etar labels the hours ";BYSECOND=" too (a slip: BYHOUR=9 would come back as a second BYSECOND, a rule its own
   * parser refuses); written as what they are */
  append_numbers (s, ";BYHOUR=", &er->byhour);
  for (int i = 0; i < er->byday_count; i++)
    {
      g_string_append (s, i ? "," : ";BYDAY=");
      if (er->byday_num[i] != 0)
        g_string_append_printf (s, "%d", er->byday_num[i]);
      g_string_append (s, day_codes[er->byday[i]]);
    }
  append_numbers (s, ";BYMONTHDAY=", &er->bymonthday);
  append_numbers (s, ";BYYEARDAY=", &er->byyearday);
  append_numbers (s, ";BYWEEKNO=", &er->byweekno);
  append_numbers (s, ";BYMONTH=", &er->bymonth);
  append_numbers (s, ";BYSETPOS=", &er->bysetpos);
  return g_string_free (s, FALSE);
}

/* --- RecurrencePickerDialog's rule logic */

#define FIFTH_WEEK_IN_A_MONTH 5
#define LAST_NTH_DAY_OF_WEEK  (-1)

static gboolean
is_supported_monthly_by_nth_day_of_week (int num)
{
  /* "greater then 0 but less then 5", or −1 for the last one */
  return (num > 0 && num <= FIFTH_WEEK_IN_A_MONTH) || num == LAST_NTH_DAY_OF_WEEK;
}

/* canHandleRecurrenceRule */
static gboolean
can_handle_recurrence (const CalRecurrence *er)
{
  int nth = 0;

  switch (er->freq)
    {
    case CAL_RECUR_DAILY:
    case CAL_RECUR_MONTHLY:
    case CAL_RECUR_YEARLY:
    case CAL_RECUR_WEEKLY:
      break;
    default:
      return FALSE;
    }
  if (er->count > 0 && er->until && *er->until)
    return FALSE;
  /* the nth of a weekday: one, and only in a monthly rule */
  for (int i = 0; i < er->byday_count; i++)
    if (is_supported_monthly_by_nth_day_of_week (er->byday_num[i]))
      nth++;
  if (nth > 1)
    return FALSE;
  if (nth > 0 && er->freq != CAL_RECUR_MONTHLY)
    return FALSE;
  /* one day of the month, not the 9th and the 10th */
  if (er->bymonthday.n > 1)
    return FALSE;
  if (er->freq == CAL_RECUR_MONTHLY)
    {
      if (er->byday_count > 1)
        return FALSE;
      if (er->byday_count > 0 && er->bymonthday.n > 0)
        return FALSE;
    }
  return TRUE;
}

static GTimeZone *
event_zone (const char *tzid)
{
  GTimeZone *zone = tzid ? g_time_zone_new_identifier (tzid) : NULL;

  return zone ? zone : g_time_zone_new_local ();
}

static int
day_number_of (int year, int month, int day)
{
  GDate date;

  g_date_clear (&date, 1);
  g_date_set_dmy (&date, day, month, year);
  return (int) g_date_get_julian (&date);
}

/* the event's start (mTime): its day, time of day, weekday and day of the month, in its zone */
typedef struct {
  int day, second, weekday, month_day;
} Moment;

static Moment
moment_of (gint64 time, const char *tzid)
{
  g_autoptr(GTimeZone) zone = event_zone (tzid);
  g_autoptr(GDateTime) utc = g_date_time_new_from_unix_utc (time);
  g_autoptr(GDateTime) there = g_date_time_to_timezone (utc, zone);

  return (Moment) {
    day_number_of (g_date_time_get_year (there), g_date_time_get_month (there), g_date_time_get_day_of_month (there)),
    g_date_time_get_hour (there) * 3600 + g_date_time_get_minute (there) * 60 + g_date_time_get_second (there),
    g_date_time_get_day_of_week (there) % 7,
    g_date_time_get_day_of_month (there),
  };
}

static GDateTime *
time_at (int day, int second, const char *tzid)
{
  g_autoptr(GTimeZone) zone = event_zone (tzid);
  GDate date;

  g_date_clear (&date, 1);
  g_date_set_julian (&date, day);
  return g_date_time_new (zone, g_date_get_year (&date), g_date_get_month (&date), g_date_get_day (&date),
                          second / 3600, second / 60 % 60, second % 60);
}

/* Time.setMonth (month + n).normalize (): a day past the month's end runs into the next (Jan 31 + 1 → Mar 3) */
static int
add_months (int day, int months)
{
  GDate date;
  int total;

  g_date_clear (&date, 1);
  g_date_set_julian (&date, day);
  total = g_date_get_month (&date) - 1 + months;
  return day_number_of (g_date_get_year (&date) + total / 12, total % 12 + 1, 1) + g_date_get_day (&date) - 1;
}

/* Time.parse: "YYYYMMDD" (a date: @second −1), "YYYYMMDDTHHMMSS" (in the event's zone) or that with "Z" (UTC);
 * FALSE for anything else (TimeFormatException) */
static gboolean
parse_until (const char *until, const char *tzid, int *day, int *second)
{
  size_t length = strlen (until);
  int y, mo, d, h = 0, mi = 0, s = 0;

  if (length != 8 && length != 15 && length != 16)
    return FALSE;
  for (size_t i = 0; i < length; i++)
    if (i == 8 ? until[i] != 'T' : i == 15 ? until[i] != 'Z' : !g_ascii_isdigit (until[i]))
      return FALSE;
  if (sscanf (until, "%4d%2d%2d", &y, &mo, &d) != 3 || !g_date_valid_dmy (d, mo, y))
    return FALSE;
  if (length > 8 && (sscanf (until + 9, "%2d%2d%2d", &h, &mi, &s) != 3 || h > 23 || mi > 59 || s > 59))
    return FALSE;
  if (length == 16)
    {
      g_autoptr(GDateTime) utc = g_date_time_new_utc (y, mo, d, h, mi, s);
      g_autoptr(GTimeZone) zone = event_zone (tzid);
      g_autoptr(GDateTime) there = g_date_time_to_timezone (utc, zone);

      *day = day_number_of (g_date_time_get_year (there), g_date_time_get_month (there),
                            g_date_time_get_day_of_month (there));
      *second = g_date_time_get_hour (there) * 3600 + g_date_time_get_minute (there) * 60
                + g_date_time_get_second (there);
      return TRUE;
    }
  *day = day_number_of (y, mo, d);
  *second = length == 8 ? -1 : h * 3600 + mi * 60 + s;
  return TRUE;
}

char *
cal_recurrence_fit_until (const char *rrule, gint64 start, const char *tzid)
{
  g_auto(GStrv) parts = rrule ? g_strsplit (rrule, ";", -1) : NULL;

  for (int i = 0; parts && parts[i]; i++)
    {
      const char *value = parts[i] + 6;
      int day, second;
      gboolean date;

      if (g_ascii_strncasecmp (parts[i], "UNTIL=", 6) != 0 || !parse_until (value, tzid, &day, &second))
        continue;
      date = strlen (value) == 8;
      if (!tzid && !date)
        {
          GDate d;

          g_date_clear (&d, 1);
          g_date_set_julian (&d, day);
          g_free (parts[i]);
          parts[i] = g_strdup_printf ("UNTIL=%04d%02d%02d", g_date_get_year (&d), g_date_get_month (&d),
                                      g_date_get_day (&d));
        }
      else if (tzid && date)
        {
          g_autoptr(GDateTime) there = time_at (day, moment_of (start, tzid).second, tzid);
          g_autoptr(GDateTime) utc = g_date_time_to_utc (there);
          g_autofree char *text = g_date_time_format (utc, "%Y%m%dT%H%M%SZ");

          g_free (parts[i]);
          parts[i] = g_strconcat ("UNTIL=", text, NULL);
        }
      return g_strjoinv (";", parts);
    }
  return g_strdup (rrule);
}

/* copyEventRecurrenceToModel; FALSE where it throws IllegalStateException */
static gboolean
copy_recurrence_to_model (const CalRecurrence *er, CalRecurrenceModel *model, const char *tzid)
{
  int nth = 0;

  switch (er->freq)
    {
    case CAL_RECUR_DAILY:   model->freq = CAL_REPEAT_DAILY;   break;
    case CAL_RECUR_MONTHLY: model->freq = CAL_REPEAT_MONTHLY; break;
    case CAL_RECUR_YEARLY:  model->freq = CAL_REPEAT_YEARLY;  break;
    case CAL_RECUR_WEEKLY:  model->freq = CAL_REPEAT_WEEKLY;  break;
    default:
      return FALSE;
    }
  if (er->interval > 0)
    model->interval = er->interval;
  /* the end: by count (a rule without COUNT leaves 0, which "For a number of events" makes 1) … */
  model->end_count = er->count;
  if (model->end_count > 0)
    model->end = CAL_REPEAT_END_BY_COUNT;
  /* … or by date (one Time.parse cannot read is none: the default end date is used) */
  if (er->until && *er->until)
    {
      gboolean parsed = parse_until (er->until, tzid, &model->end_day, &model->end_second);

      if (model->end == CAL_REPEAT_END_BY_COUNT && parsed)
        return FALSE;                   /* "The UI can only handle END_BY_DATE or END_BY_COUNT" */
      if (!parsed)
        model->end_day = 0;
      model->end = CAL_REPEAT_END_BY_DATE;
    }
  /* weekly by weekday, or monthly by the nth weekday */
  memset (model->weekly_by_day_of_week, 0, sizeof model->weekly_by_day_of_week);
  if (er->byday_count > 0)
    {
      for (int i = 0; i < er->byday_count; i++)
        {
          model->weekly_by_day_of_week[er->byday[i]] = TRUE;
          if (model->freq == CAL_REPEAT_MONTHLY && is_supported_monthly_by_nth_day_of_week (er->byday_num[i]))
            {
              model->monthly_by_day_of_week = er->byday[i];
              model->monthly_by_nth_day_of_week = er->byday_num[i];
              model->monthly_repeat = CAL_REPEAT_MONTHLY_BY_NTH_DAY_OF_WEEK;
              nth++;
            }
        }
      if (model->freq == CAL_REPEAT_MONTHLY && (er->byday_count != 1 || nth != 1))
        return FALSE;                   /* one weekday, and which of them in the month */
    }
  if (model->freq == CAL_REPEAT_MONTHLY)
    {
      if (er->bymonthday.n == 1)
        {
          if (model->monthly_repeat == CAL_REPEAT_MONTHLY_BY_NTH_DAY_OF_WEEK)
            return FALSE;
          model->monthly_by_month_day = er->bymonthday.values[0];
          model->monthly_repeat = CAL_REPEAT_MONTHLY_BY_DATE;
        }
      else if (er->bymonth.n > 1)
        return FALSE;                   /* Etar tests BYMONTH's count here, meaning BYMONTHDAY's: kept, so a
                                         * monthly rule in two months is refused as Etar's dialog refuses it */
    }
  return TRUE;
}

gboolean
cal_recurrence_model_init (CalRecurrenceModel *model, const CalRecurrence *er, gint64 start, const char *tzid)
{
  Moment first = moment_of (start, tzid);

  memset (model, 0, sizeof *model);
  model->freq = CAL_REPEAT_WEEKLY;
  model->interval = 1;
  model->end = CAL_REPEAT_END_NEVER;
  model->end_count = CAL_REPEAT_COUNT_DEFAULT;
  model->end_second = -1;
  model->weekly_by_day_of_week[first.weekday] = TRUE;
  if (er && er->freq)
    {
      model->repeats = TRUE;
      if (!copy_recurrence_to_model (er, model, tzid))
        return FALSE;
      /* "Leave today's day of week as checked by default in weekly view" */
      if (er->byday_count == 0)
        model->weekly_by_day_of_week[first.weekday] = TRUE;
    }
  /* no end date: the start's, a month on for a daily or weekly rule, three for a monthly one, three years for a
   * yearly one, at the start's time of day */
  if (model->end_day == 0)
    {
      model->end_day = add_months (first.day, model->freq == CAL_REPEAT_MONTHLY ? 3
                                               : model->freq == CAL_REPEAT_YEARLY ? 36 : 1);
      model->end_second = first.second;
    }
  else if (model->end_second < 0)
    model->end_second = first.second;
  /* updateDialog: "on every [nth] [weekday]" of the start, the fifth one being the last */
  if (model->monthly_by_nth_day_of_week == 0)
    {
      model->monthly_by_nth_day_of_week = (first.month_day + 6) / 7;
      if (model->monthly_by_nth_day_of_week >= FIFTH_WEEK_IN_A_MONTH)
        model->monthly_by_nth_day_of_week = LAST_NTH_DAY_OF_WEEK;
      model->monthly_by_day_of_week = first.weekday;
    }
  return TRUE;
}

static char *
until_string (const CalRecurrenceModel *model, const char *tzid)
{
  g_autoptr(GDateTime) local = time_at (model->end_day, MAX (model->end_second, 0), tzid);
  g_autoptr(GDateTime) utc = NULL;

  /* an all-day event: a DATE, as RFC 5545 has an all-day start's UNTIL (a UTC time at the zone's midnight would
   * fall on the day before, and libical would end the rule a day early) */
  if (!tzid)
    return g_date_time_format (local, "%Y%m%d");
  /* switchTimezone (UTC), format2445 */
  utc = g_date_time_to_utc (local);
  return g_date_time_format (utc, "%Y%m%dT%H%M%SZ");
}

char *
cal_recurrence_model_store (const CalRecurrenceModel *model, CalRecurrence *er, const char *tzid)
{
  static const CalRecurFreq freqs[] = { CAL_RECUR_DAILY, CAL_RECUR_WEEKLY, CAL_RECUR_MONTHLY, CAL_RECUR_YEARLY };

  if (!model->repeats)
    return NULL;
  er->freq = freqs[model->freq];
  er->interval = model->interval <= 1 ? 0 : model->interval;
  switch (model->end)
    {
    case CAL_REPEAT_END_BY_DATE:
      g_free (er->until);
      er->until = until_string (model, tzid);
      er->count = 0;
      break;
    case CAL_REPEAT_END_BY_COUNT:
      er->count = model->end_count;
      g_clear_pointer (&er->until, g_free);
      if (er->count <= 0)
        return NULL;                    /* "count is 0" */
      break;
    default:
      er->count = 0;
      g_clear_pointer (&er->until, g_free);
      break;
    }
  /* the weekly and monthly patterns, from what the dialog shows */
  er->byday_count = 0;
  list_set (&er->bymonthday, 0, NULL);
  switch (model->freq)
    {
    case CAL_REPEAT_MONTHLY:
      if (model->monthly_repeat == CAL_REPEAT_MONTHLY_BY_DATE)
        {
          if (model->monthly_by_month_day > 0)
            list_set (&er->bymonthday, 1, &model->monthly_by_month_day);
        }
      else
        {
          if (!is_supported_monthly_by_nth_day_of_week (model->monthly_by_nth_day_of_week))
            return NULL;
          g_free (er->byday);
          g_free (er->byday_num);
          er->byday = g_new (int, 1);
          er->byday_num = g_new (int, 1);
          er->byday[0] = model->monthly_by_day_of_week;
          er->byday_num[0] = model->monthly_by_nth_day_of_week;
          er->byday_count = 1;
        }
      break;
    case CAL_REPEAT_WEEKLY:
      g_free (er->byday);
      g_free (er->byday_num);
      er->byday = g_new0 (int, 7);
      er->byday_num = g_new0 (int, 7);
      /* Sunday first, whatever the week's start */
      for (int i = 0; i < 7; i++)
        if (model->weekly_by_day_of_week[i])
          er->byday[er->byday_count++] = i;
      break;
    default:
      break;
    }
  if (!can_handle_recurrence (er))
    return NULL;                        /* "UI generated recurrence that it can't handle" */
  return cal_recurrence_to_string (er);
}

gboolean
cal_recurrence_model_equal (const CalRecurrenceModel *a, const CalRecurrenceModel *b)
{
  if (a->repeats != b->repeats || a->freq != b->freq || a->interval != b->interval || a->end != b->end
      || a->end_day != b->end_day || a->end_second != b->end_second || a->end_count != b->end_count
      || a->monthly_repeat != b->monthly_repeat || a->monthly_by_month_day != b->monthly_by_month_day
      || a->monthly_by_day_of_week != b->monthly_by_day_of_week
      || a->monthly_by_nth_day_of_week != b->monthly_by_nth_day_of_week)
    return FALSE;
  for (int i = 0; i < 7; i++)
    if (!a->weekly_by_day_of_week[i] != !b->weekly_by_day_of_week[i])
      return FALSE;
  return TRUE;
}

gboolean
cal_recurrence_picker_can_handle (const char *rrule)
{
  g_autoptr(CalRecurrence) er = NULL;
  CalRecurrenceModel model;

  /* EditEventView.populateRepeats: no rule, the button is on */
  if (!rrule || !*rrule)
    return TRUE;
  er = cal_recurrence_parse (rrule);
  /* the start makes no difference to whether the dialog would throw */
  return er && can_handle_recurrence (er) && cal_recurrence_model_init (&model, er, 0, "UTC");
}

#ifndef CAL_RECURRENCE_NO_UI

/* --- the page */

#include "cal-date-picker.h"
#include "cal-format.h"
#include "cal-page.h"
#include "cal-prefs.h"
#include "cal-window.h"

#include <neo.h>
#include <spongy-gtk.h>

typedef struct {
  GtkWidget *window;
  CalRecurrenceSet done;
  gpointer data;

  char *rrule;                          /* the rule it opened with */
  CalRecurrence *er;
  CalRecurrenceModel model, initial;    /* as shown, and as it opened */
  char *tzid;
  int updating;                         /* text set by the page, not typed */

  GtkWidget *options;                   /* what shows while the event repeats */
  GtkWidget *interval_row, *interval, *days, *month, *by_date, *by_nth;
  GtkWidget *ends[3], *end_date, *count_row, *count;
  GtkWidget *done_button;
} Picker;

static void
picker_free (gpointer data)
{
  Picker *picker = data;

  g_free (picker->rrule);
  g_clear_pointer (&picker->er, cal_recurrence_free);
  g_free (picker->tzid);
  g_free (picker);
}

static char *
interval_text (CalRepeatFreq freq, int n)
{
  switch (freq)
    {
    case CAL_REPEAT_DAILY:
      return g_strdup_printf (g_dngettext (NULL, "Every %d day", "Every %d days", n), n);
    case CAL_REPEAT_WEEKLY:
      return g_strdup_printf (g_dngettext (NULL, "Every %d week", "Every %d weeks", n), n);
    case CAL_REPEAT_MONTHLY:
      return g_strdup_printf (g_dngettext (NULL, "Every %d month", "Every %d months", n), n);
    default:
      return g_strdup_printf (g_dngettext (NULL, "Every %d year", "Every %d years", n), n);
    }
}

static int
text_value (GtkWidget *text)
{
  return atoi (gtk_editable_get_text (GTK_EDITABLE (text)));
}

static gboolean
text_empty (GtkWidget *text)
{
  return !*gtk_editable_get_text (GTK_EDITABLE (text));
}

static void
set_number (Picker *picker, GtkWidget *text, int value)
{
  g_autofree char *string = g_strdup_printf ("%d", value);

  /* checked first, so the cursor stays where it is */
  if (g_str_equal (string, gtk_editable_get_text (GTK_EDITABLE (text))))
    return;
  picker->updating++;
  gtk_editable_set_text (GTK_EDITABLE (text), string);
  picker->updating--;
}

/* Done needs a number where one is asked for, and a day of the week in a weekly rule */
static void
update_done (Picker *picker)
{
  const CalRecurrenceModel *model = &picker->model;
  gboolean enabled = TRUE;

  if (model->repeats)
    {
      enabled = !text_empty (picker->interval) && !(model->end == CAL_REPEAT_END_BY_COUNT && text_empty (picker->count));
      if (model->freq == CAL_REPEAT_WEEKLY)
        {
          gboolean any = FALSE;

          for (int i = 0; i < 7; i++)
            any |= model->weekly_by_day_of_week[i];
          enabled &= any;
        }
    }
  gtk_widget_set_sensitive (picker->done_button, enabled);
}

static void
update (Picker *picker)
{
  const CalRecurrenceModel *model = &picker->model;
  g_autofree char *every = interval_text (model->freq, model->interval);
  g_autofree char *events = g_strdup_printf (g_dngettext (NULL, "For %d event", "For %d events", model->end_count),
                                             model->end_count);

  gtk_widget_set_visible (picker->options, model->repeats);
  gtk_label_set_label (GTK_LABEL (neo_row_get_title (picker->interval_row)), every);
  gtk_label_set_label (GTK_LABEL (neo_row_get_title (picker->count_row)), events);
  gtk_widget_set_visible (picker->days, model->freq == CAL_REPEAT_WEEKLY);
  gtk_widget_set_visible (picker->month, model->freq == CAL_REPEAT_MONTHLY);
  gtk_widget_set_visible (picker->end_date, model->end == CAL_REPEAT_END_BY_DATE);
  gtk_widget_set_visible (picker->count_row, model->end == CAL_REPEAT_END_BY_COUNT);
  if (model->end == CAL_REPEAT_END_BY_DATE)
    {
      g_autoptr(GDateTime) date = time_at (model->end_day, 12 * 3600, NULL);
      g_autofree char *text = cal_format_skeleton (date, "yMMMd");

      neo_row_set_sub (picker->end_date, text);
    }
  update_done (picker);
}

/* --- the controls */

static void
on_switch (GObject *object, GParamSpec *pspec, Picker *picker)
{
  picker->model.repeats = gtk_switch_get_active (GTK_SWITCH (object));
  update (picker);
}

static void
on_freq (CalPick *pick, gpointer data)
{
  Picker *picker = data;

  picker->model.freq = cal_pick_get_selected (pick);
  update (picker);
}

/* the number typed, held within 1 and @max; an empty field leaves *@value */
static void
watch_number (Picker *picker, GtkWidget *text, int max, int *value)
{
  if (picker->updating)
    return;
  if (!text_empty (text))
    {
      *value = CLAMP (text_value (text), 1, max);
      set_number (picker, text, *value);
    }
  update (picker);
}

static void
on_interval_changed (GtkEditable *text, Picker *picker)
{
  watch_number (picker, GTK_WIDGET (text), CAL_REPEAT_INTERVAL_MAX, &picker->model.interval);
}

static void
on_count_changed (GtkEditable *text, Picker *picker)
{
  watch_number (picker, GTK_WIDGET (text), CAL_REPEAT_COUNT_MAX, &picker->model.end_count);
}

static void
on_end (GtkWidget *row, gpointer data)
{
  Picker *picker = data;

  neo_row_choose (row);
  for (int i = 0; i < 3; i++)
    if (row == picker->ends[i])
      picker->model.end = i;
  picker->model.end_count = CLAMP (picker->model.end_count, 1, CAL_REPEAT_COUNT_MAX);
  update (picker);
}

static void
on_end_date_chosen (int day, gpointer data)
{
  Picker *picker = data;

  /* the day changes, the time of day stays */
  picker->model.end_day = day;
  update (picker);
}

static void
on_end_date (GtkWidget *row, gpointer data)
{
  Picker *picker = data;

  cal_date_picker_show (row, _("Select date"), picker->model.end_day, cal_week_start (-1), on_end_date_chosen, picker);
}

static void
on_month (GtkWidget *row, gpointer data)
{
  Picker *picker = data;

  neo_row_choose (row);
  picker->model.monthly_repeat = row == picker->by_nth ? CAL_REPEAT_MONTHLY_BY_NTH_DAY_OF_WEEK
                                                       : CAL_REPEAT_MONTHLY_BY_DATE;
}

/* the row's days are Monday 0 … Sunday 6, a rule's Sunday 0 … Saturday 6 */
static void
on_days (GtkWidget *row, guint days, gpointer data)
{
  Picker *picker = data;

  for (int i = 0; i < 7; i++)
    picker->model.weekly_by_day_of_week[(i + 1) % 7] = (days >> i) & 1;
  update_done (picker);
}

static void
on_done (NeoPressable *button, Picker *picker)
{
  GtkWidget *window = picker->window;
  g_autofree char *rrule = NULL;

  /* the rule as it opened, untouched: answered as it was written, rather than rewritten (which drops X- parts, a
   * daily rule's BYDAY, a negative BYMONTHDAY …) */
  if (cal_recurrence_model_equal (&picker->model, &picker->initial))
    rrule = g_strdup (picker->model.repeats ? picker->rrule : NULL);
  else
    rrule = cal_recurrence_model_store (&picker->model, picker->er, picker->tzid);
  if (picker->model.repeats && !rrule)
    return;
  picker->done (rrule, picker->data);
  cal_window_pop (window);
}

static void
on_insert_digits (GtkEditable *editable, const char *text, int length, int *position, gpointer data)
{
  if (length < 0)
    length = (int) strlen (text);
  for (int i = 0; i < length; i++)
    if (!g_ascii_isdigit (text[i]))
      {
        g_signal_stop_emission_by_name (editable, "insert-text");
        return;
      }
}

/* a number at a row's end */
static GtkWidget *
number_row (Picker *picker, GtkWidget *group, const char *name, int digits, GCallback changed, GtkWidget **text_out)
{
  GtkWidget *row = neo_row_new (group, NULL, NULL, name, NULL), *text = gtk_text_new ();

  gtk_text_set_max_length (GTK_TEXT (text), digits);
  gtk_text_set_input_purpose (GTK_TEXT (text), GTK_INPUT_PURPOSE_DIGITS);
  gtk_editable_set_alignment (GTK_EDITABLE (text), 0.5);
  gtk_editable_set_width_chars (GTK_EDITABLE (text), 3);
  gtk_editable_set_max_width_chars (GTK_EDITABLE (text), 3);
  gtk_widget_set_valign (text, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (text, "neo-field");
  gtk_accessible_update_property (GTK_ACCESSIBLE (text), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
  g_signal_connect (text, "insert-text", G_CALLBACK (on_insert_digits), NULL);
  g_signal_connect (text, "changed", changed, picker);
  neo_row_add_suffix (row, text);
  *text_out = text;
  return row;
}

static int
first_day_of_week (void)
{
  /* the "Week starts on" setting */
  GSettingsSchemaSource *source = g_settings_schema_source_get_default ();
  g_autoptr(GSettingsSchema) schema = source ? g_settings_schema_source_lookup (source, "de.yesman.Calendar", TRUE)
                                             : NULL;
  g_autoptr(GSettings) settings = schema ? g_settings_new ("de.yesman.Calendar") : NULL;

  return cal_week_start (settings ? g_settings_get_int (settings, "week-start") : -1);
}

void
cal_recurrence_picker_show (GtkWidget *parent, const char *rrule, gint64 start, const char *tzid,
                            CalRecurrenceSet done, gpointer data)
{
  Picker *picker = g_new0 (Picker, 1);
  const char *freqs[] = { _("Every day"), _("Every week"), _("Every month"), _("Every year") };
  const char *ends[] = { _("Forever"), _("Until a date"), _("For a number of events") };
  GtkWidget *page, *cards, *content, *group, *control;
  g_autofree char *nth = NULL;
  int week_start = first_day_of_week ();
  guint days = 0;

  picker->window = GTK_WIDGET (gtk_widget_get_root (parent));
  picker->done = done;
  picker->data = data;
  picker->tzid = g_strdup (tzid);
  picker->rrule = rrule && *rrule ? g_strdup (rrule) : NULL;
  /* the rule's parts, else a new one with the week's start as WKST */
  picker->er = picker->rrule ? cal_recurrence_parse (picker->rrule) : NULL;
  if (!picker->er || !cal_recurrence_model_init (&picker->model, picker->er, start, tzid))
    {
      /* the editor's row is off for these (cal_recurrence_picker_can_handle) */
      g_clear_pointer (&picker->er, cal_recurrence_free);
      if (picker->rrule)
        {
          g_warning ("the repeat page cannot show %s", picker->rrule);
          picker_free (picker);
          return;
        }
      picker->er = cal_recurrence_new (week_start);
      cal_recurrence_model_init (&picker->model, NULL, start, tzid);
    }
  /* a rule may hold more than the page's fields do */
  picker->model.interval = CLAMP (picker->model.interval, 1, CAL_REPEAT_INTERVAL_MAX);
  if (picker->model.end == CAL_REPEAT_END_BY_COUNT)
    picker->model.end_count = CLAMP (picker->model.end_count, 1, CAL_REPEAT_COUNT_MAX);
  picker->initial = picker->model;

  page = cal_page_new (picker->window);
  g_object_set_data_full (G_OBJECT (page), "cal-recurrence", picker, picker_free);
  content = cal_page_column (CAL_PAGE (page), _("Repeat"), &cards);
  picker->done_button = neo_text_button_new (_("Done"));
  gtk_widget_set_valign (picker->done_button, GTK_ALIGN_CENTER);
  g_signal_connect (picker->done_button, "clicked", G_CALLBACK (on_done), picker);
  gtk_box_append (GTK_BOX (neo_page_get_header (cards)), picker->done_button);

  control = neo_row_new_switch (neo_group_new (content, NULL), _("Repeat event"), NULL, picker->model.repeats, NULL);
  g_signal_connect (control, "notify::active", G_CALLBACK (on_switch), picker);
  picker->options = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_box_append (GTK_BOX (content), picker->options);

  /* how often */
  group = neo_group_new (picker->options, NULL);
  cal_pick_set_changed (cal_pick_new (group, NULL, NULL, _("Frequency"), freqs, G_N_ELEMENTS (freqs),
                                      picker->model.freq), on_freq, picker);
  picker->interval_row = number_row (picker, group, _("Interval"), 2, G_CALLBACK (on_interval_changed),
                                     &picker->interval);
  picker->days = neo_days_new (group, on_days, picker);
  for (int i = 0; i < 7; i++)
    if (picker->model.weekly_by_day_of_week[(i + 1) % 7])
      days |= 1u << i;
  neo_days_set (picker->days, (week_start + 6) % 7, days);

  /* a monthly rule: by the date, or by the nth weekday */
  picker->month = neo_group_new (picker->options, NULL);
  picker->by_date = neo_row_new_choice (picker->month, _("On the same day each month"),
                                        picker->model.monthly_repeat == CAL_REPEAT_MONTHLY_BY_DATE);
  nth = cal_format_capital (g_strdup (cal_format_nth_weekday (picker->model.monthly_by_day_of_week,
                                                              (picker->model.monthly_by_nth_day_of_week < 0
                                                               ? FIFTH_WEEK_IN_A_MONTH
                                                               : picker->model.monthly_by_nth_day_of_week) - 1)));
  picker->by_nth = neo_row_new_choice (picker->month, nth,
                                       picker->model.monthly_repeat == CAL_REPEAT_MONTHLY_BY_NTH_DAY_OF_WEEK);
  neo_row_on_activate (picker->by_date, on_month, picker);
  neo_row_on_activate (picker->by_nth, on_month, picker);

  /* the end; under the choices, the date or the count of the one chosen */
  group = neo_group_new (picker->options, _("End"));
  for (int i = 0; i < 3; i++)
    {
      picker->ends[i] = neo_row_new_choice (group, ends[i], (int) picker->model.end == i);
      neo_row_on_activate (picker->ends[i], on_end, picker);
    }
  picker->end_date = neo_row_new (group, NULL, NULL, _("End date"), NULL);
  neo_row_on_activate (picker->end_date, on_end_date, picker);
  picker->count_row = number_row (picker, group, _("Number of events"), 3, G_CALLBACK (on_count_changed), &picker->count);

  set_number (picker, picker->interval, picker->model.interval);
  set_number (picker, picker->count, picker->model.end_count);
  update (picker);
  cal_window_push (picker->window, page);
}

#endif /* CAL_RECURRENCE_NO_UI */
