/* The rows the calendar's pages share (cal-prefs.h). */
#include "cal-prefs.h"
#include "cal-colors.h"
#include "cal-dialogs.h"
#include "cal-format.h"
#include "cal-page.h"

#include <glib/gi18n.h>
#include <stdlib.h>

/* --- a colour of the owner's */

#define DOT 40                  /* a badge's room */
#define DOT_DISC 22.0
#define DOT_RING 3.0

typedef struct {
  guint32 rgb;
  gboolean shown;
} Dot;

static void
draw_dot (GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data)
{
  const Dot *dot = data;
  GdkRGBA color = cal_argb (0xff000000 | dot->rgb);

  gdk_cairo_set_source_rgba (cr, &color);
  cairo_arc (cr, width / 2.0, height / 2.0, (dot->shown ? DOT_DISC : DOT_DISC - DOT_RING) / 2, 0, 2 * G_PI);
  cairo_set_line_width (cr, DOT_RING);
  if (dot->shown)
    cairo_fill (cr);
  else
    cairo_stroke (cr);
}

GtkWidget *
cal_dot_new (guint32 rgb, gboolean shown)
{
  GtkWidget *area = gtk_drawing_area_new ();
  Dot *dot = g_new0 (Dot, 1);

  gtk_widget_set_size_request (area, DOT, DOT);
  gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (area), draw_dot, dot, g_free);
  g_object_set_data (G_OBJECT (area), "cal-dot", dot);
  cal_dot_set (area, rgb, shown);
  return area;
}

void
cal_dot_set (GtkWidget *area, guint32 rgb, gboolean shown)
{
  Dot *dot = g_object_get_data (G_OBJECT (area), "cal-dot");

  dot->rgb = rgb & 0xffffff;
  dot->shown = shown;
  gtk_widget_queue_draw (area);
}

/* --- pages and rows */

GtkWidget *
cal_pref_page (GtkWidget *window, const char *title, GtkWidget **list)
{
  GtkWidget *page = cal_page_new (window);

  *list = cal_page_column (CAL_PAGE (page), title, NULL);
  return page;
}

GtkWidget *
cal_pref_switch (GtkWidget *group, GSettings *settings, const char *key, const char *title, const char *sub)
{
  GtkWidget *row, *control = neo_row_new_switch (group, title, sub, g_settings_get_boolean (settings, key), &row);

  g_settings_bind (settings, key, control, "active", G_SETTINGS_BIND_DEFAULT);
  return row;
}

/* --- one of a few */

struct _CalPick {
  GtkWidget *row;
  char *title;
  GStrv labels;
  int selected;
  CalPickChanged changed;
  gpointer changed_data;
};

static void
pick_free (gpointer data)
{
  CalPick *pick = data;

  g_free (pick->title);
  g_strfreev (pick->labels);
  g_free (pick);
}

static void
on_picked (int index, gpointer data)
{
  CalPick *pick = data;

  if (index < 0 || index == pick->selected)
    return;
  pick->selected = index;
  neo_row_set_sub (pick->row, pick->labels[index]);
  if (pick->changed)
    pick->changed (pick, pick->changed_data);
}

static void
on_pick (GtkWidget *row, gpointer data)
{
  CalPick *pick = data;

  cal_list_dialog (row, pick->title, (const char *const *) pick->labels, (int) g_strv_length (pick->labels),
                   pick->selected, on_picked, pick);
}

CalPick *
cal_pick_new (GtkWidget *group, const char *icon, const char *tint, const char *title, const char *const *labels,
              int n_labels, int selected)
{
  CalPick *pick = g_new0 (CalPick, 1);

  pick->title = g_strdup (title);
  pick->labels = g_new0 (char *, n_labels + 1);
  for (int i = 0; i < n_labels; i++)
    pick->labels[i] = g_strdup (labels[i]);
  pick->selected = selected;
  pick->row = neo_row_new (group, icon, tint, title, selected >= 0 && selected < n_labels ? labels[selected] : NULL);
  g_object_set_data_full (G_OBJECT (pick->row), "cal-pick", pick, pick_free);
  neo_row_on_activate (pick->row, on_pick, pick);
  return pick;
}

GtkWidget *
cal_pick_get_row (CalPick *pick)
{
  return pick->row;
}

int
cal_pick_get_selected (CalPick *pick)
{
  return pick->selected;
}

void
cal_pick_set_changed (CalPick *pick, CalPickChanged changed, gpointer data)
{
  pick->changed = changed;
  pick->changed_data = data;
}

/* --- the same over a GSettings key */

struct _CalListPref {
  GSettings *settings;
  char *key, *title;
  gboolean is_string;
  GPtrArray *labels;            /* the entries */
  GPtrArray *values;            /* the values, as strings */
};

static void
list_pref_free (gpointer data)
{
  CalListPref *list = data;

  g_object_unref (list->settings);
  g_free (list->key);
  g_free (list->title);
  g_ptr_array_unref (list->labels);
  g_ptr_array_unref (list->values);
  g_free (list);
}

static int
list_index (CalListPref *list)
{
  g_autofree char *value = list->is_string ? g_settings_get_string (list->settings, list->key)
                                           : g_strdup_printf ("%d", g_settings_get_int (list->settings, list->key));

  for (guint i = 0; i < list->values->len; i++)
    if (g_str_equal (list->values->pdata[i], value))
      return (int) i;
  return -1;
}

static void
on_list_picked (CalPick *pick, gpointer data)
{
  CalListPref *list = data;
  const char *value = list->values->pdata[cal_pick_get_selected (pick)];

  if (list->is_string)
    g_settings_set_string (list->settings, list->key, value);
  else
    g_settings_set_int (list->settings, list->key, atoi (value));
}

CalListPref *
cal_list_pref_new (GSettings *settings, const char *key, const char *title, gboolean is_string)
{
  CalListPref *list = g_new0 (CalListPref, 1);

  list->settings = g_object_ref (settings);
  list->key = g_strdup (key);
  list->title = g_strdup (title);
  list->is_string = is_string;
  list->labels = g_ptr_array_new_with_free_func (g_free);
  list->values = g_ptr_array_new_with_free_func (g_free);
  return list;
}

void
cal_list_pref_add (CalListPref *list, char *label, char *value)
{
  g_ptr_array_add (list->labels, label);
  g_ptr_array_add (list->values, value);
}

GtkWidget *
cal_list_pref_widget (CalListPref *list, GtkWidget *group)
{
  CalPick *pick = cal_pick_new (group, NULL, NULL, list->title, (const char *const *) list->labels->pdata,
                                (int) list->labels->len, list_index (list));

  cal_pick_set_changed (pick, on_list_picked, list);
  g_object_set_data_full (G_OBJECT (cal_pick_get_row (pick)), "cal-list", list, list_pref_free);
  return cal_pick_get_row (pick);
}

char *
cal_pref_minutes_label (int minutes)
{
  return minutes < 0 ? g_strdup (_("None")) : cal_format_reminder_minutes (minutes);
}

GtkWidget *
cal_pref_minutes (GtkWidget *group, GSettings *settings, const char *key, const char *title, const int *values,
                  int n_values)
{
  CalListPref *list = cal_list_pref_new (settings, key, title, FALSE);

  for (int i = 0; i < n_values; i++)
    cal_list_pref_add (list, cal_pref_minutes_label (values[i]), g_strdup_printf ("%d", values[i]));
  return cal_list_pref_widget (list, group);
}
