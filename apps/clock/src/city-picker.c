/* CityPicker: see city-picker.h. */
#include "city-picker.h"
#include "cities.h"

#include <glib/gi18n.h>
#include <neo.h>
#include <spongy-gtk.h>

#define LETTER_WIDTH  40        /* the index before a name: a letter, as wide as a badge */
#define OFFSET_WIDTH  52        /* ... or a GMT offset over two lines */
#define CHECK_SIZE    24        /* neo_check_append's */

typedef struct
{
  City *city;
  GtkWidget *widget, *index, *check;
} Row;

struct _CityPicker
{
  GtkWidget parent;
  GSettings *settings;
  GtkWidget *box, *bar, *search, *entry;
  GtkWidget *scroller, *chosen, *others, *thumb;        /* the cards of the chosen cities and of the others */
  GHashTable *rows;             /* City * → Row * */
  GPtrArray *original;          /* the cities chosen when the page opened, by name (getSelectedCities at onResume) */
  GPtrArray *checked;           /* the choice as it is being made, in the order it was made */
  char *query;                  /* the search, upper-cased without " -.'"; "" when not searching */
  guint tick;
};

G_DEFINE_FINAL_TYPE (CityPicker, city_picker, GTK_TYPE_WIDGET)

enum { CLOSED, SHOW_SETTINGS, N_SIGNALS };
static guint signals[N_SIGNALS];

static CitySort
get_sort (CityPicker *self)
{
  return g_settings_get_enum (self->settings, "city-sort") ? CITY_SORT_OFFSET : CITY_SORT_NAME;
}

static gboolean
filtering (CityPicker *self)
{
  return self->query[0] != '\0';
}

/* --- the rows */

/* "Hm" or "hma" in the city's zone (getTimeCharSequence) */
static void
show_time (Row *row)
{
  g_autoptr(GDateTime) now = g_date_time_new_now (row->city->tz);
  g_autofree char *text = NULL;
  int hour = g_date_time_get_hour (now), minute = g_date_time_get_minute (now);

  if (neo_clock_uses_24h ())
    text = g_strdup_printf ("%02d:%02d", hour, minute);
  else
    text = g_strdup_printf ("%d:%02d %s", hour % 12 ? hour % 12 : 12, minute, hour < 12 ? "AM" : "PM");
  neo_row_set_sub (row->widget, text);
}

static void
show_checked (CityPicker *self, Row *row)
{
  gboolean checked = g_ptr_array_find (self->checked, row->city, NULL);

  gtk_widget_queue_draw (row->check);
  gtk_accessible_update_state (GTK_ACCESSIBLE (row->widget), GTK_ACCESSIBLE_STATE_CHECKED,
                               checked ? GTK_ACCESSIBLE_TRISTATE_TRUE : GTK_ACCESSIBLE_TRISTATE_FALSE, -1);
}

static void
on_row (GtkWidget *widget, gpointer data)
{
  CityPicker *self = data;
  Row *row = g_object_get_data (G_OBJECT (widget), "city-row");

  if (!g_ptr_array_remove (self->checked, row->city))
    g_ptr_array_add (self->checked, row->city);
  show_checked (self, row);
}

/* the mark at a row's end */
#define CITY_TYPE_CHECK (city_check_get_type ())
G_DECLARE_FINAL_TYPE (CityCheck, city_check, CITY, CHECK, GtkWidget)

struct _CityCheck
{
  GtkWidget parent;
  CityPicker *picker;
  City *city;
};

G_DEFINE_FINAL_TYPE (CityCheck, city_check, GTK_TYPE_WIDGET)

static void
city_check_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  CityCheck *self = CITY_CHECK (widget);

  neo_check_append (snapshot, widget, gtk_widget_get_width (widget) / 2.0, gtk_widget_get_height (widget) / 2.0,
                    g_ptr_array_find (self->picker->checked, self->city, NULL));
}

static void
city_check_class_init (CityCheckClass *klass)
{
  GTK_WIDGET_CLASS (klass)->snapshot = city_check_snapshot;
}

static void
city_check_init (CityCheck *self)
{
  gtk_widget_set_size_request (GTK_WIDGET (self), CHECK_SIZE, CHECK_SIZE);
}

static void
row_free (gpointer data)
{
  Row *row = data;

  g_object_unref (row->widget);
  g_free (row);
}

static Row *
make_row (CityPicker *self, City *city)
{
  Row *row = g_new0 (Row, 1);
  CityCheck *check = g_object_new (CITY_TYPE_CHECK, NULL);

  row->city = city;
  row->widget = g_object_ref (neo_row_new (self->others, NULL, NULL, city->name, NULL));
  gtk_label_set_lines (GTK_LABEL (neo_row_get_title (row->widget)), 2);
  neo_row_on_activate (row->widget, on_row, self);
  g_object_set_data (G_OBJECT (row->widget), "city-row", row);

  /* the index: a GMT offset ("GMT -10:00") wraps, the label asking for no width of its own */
  row->index = gtk_label_new (NULL);
  gtk_label_set_wrap (GTK_LABEL (row->index), TRUE);
  gtk_label_set_max_width_chars (GTK_LABEL (row->index), 1);
  gtk_label_set_justify (GTK_LABEL (row->index), GTK_JUSTIFY_CENTER);
  neo_row_set_leading (row->widget, row->index);

  check->picker = self;
  check->city = city;
  row->check = GTK_WIDGET (check);
  neo_row_add_suffix (row->widget, row->check);
  show_time (row);
  gtk_list_box_remove (GTK_LIST_BOX (self->others), row->widget);
  return row;
}

static Row *
get_row (CityPicker *self, City *city)
{
  Row *row = g_hash_table_lookup (self->rows, city);

  if (!row)
    {
      row = make_row (self, city);
      g_hash_table_insert (self->rows, city, row);
    }
  return row;
}

/* --- the list (CityAdapter) */

/* the index of a row: the section's letter by name, its GMT offset by time; an empty one keeps its width */
static void
show_index (Row *row, CitySort sort, gboolean shown)
{
  g_autofree char *text = NULL;

  if (shown && sort == CITY_SORT_NAME)
    text = g_strdup (row->city->index);
  else if (shown)
    text = clock_zone_gmt_label (row->city->tz, g_get_real_time () / G_USEC_PER_SEC);
  gtk_label_set_text (GTK_LABEL (row->index), text ? text : "");
  gtk_widget_set_css_classes (row->index, (const char *[]) { sort == CITY_SORT_NAME ? "city-letter" : "neo-row-sub",
                                                             "neo-accent", NULL });
  gtk_widget_set_size_request (row->index, sort == CITY_SORT_NAME ? LETTER_WIDTH : OFFSET_WIDTH, -1);
}

/* @cities as the rows of @group, each section's first row with its index */
static void
fill (CityPicker *self, GtkWidget *group, GPtrArray *cities)
{
  CitySort sort = get_sort (self);
  City *prior = NULL;

  gtk_list_box_remove_all (GTK_LIST_BOX (group));
  for (guint i = 0; i < cities->len; i++)
    {
      Row *row = get_row (self, cities->pdata[i]);

      show_index (row, sort, !prior || cities_compare_index (prior, row->city, sort) != 0);
      show_checked (self, row);
      gtk_list_box_append (GTK_LIST_BOX (group), row->widget);
      prior = row->city;
    }
}

/* refresh and filter: the rows in their order now. Not searching: the cities chosen when the page opened, then every
 * other. Searching: only the cities that were not chosen when it opened, whose names start with the query. */
static void
show_list (CityPicker *self)
{
  GPtrArray *all = cities_get_all ();
  g_autoptr(GPtrArray) others = g_ptr_array_new (), none = g_ptr_array_new ();
  gboolean chosen = !filtering (self) && self->original->len;

  for (guint i = 0; i < all->len; i++)
    if (!g_ptr_array_find (self->original, all->pdata[i], NULL)
        && (!filtering (self) || cities_matches (all->pdata[i], self->query)))
      g_ptr_array_add (others, all->pdata[i]);
  cities_sort (others, get_sort (self));

  /* emptied first: a row moves from one card to the other when the choice is read again */
  fill (self, self->others, none);
  fill (self, self->chosen, chosen ? self->original : none);
  fill (self, self->others, others);
  gtk_widget_set_visible (self->chosen, chosen);
  gtk_widget_set_visible (neo_group_get_title (self->chosen), chosen);
  gtk_widget_set_visible (self->others, others->len > 0);
  /* updateFastScrolling: no fast scroll while searching */
  gtk_widget_set_visible (self->thumb, !filtering (self));
}

/* onResume: the choice as saved, and the list from it */
static void
refresh (CityPicker *self)
{
  g_auto(GStrv) ids = g_settings_get_strv (self->settings, "selected-cities");
  g_autoptr(GPtrArray) selected = cities_get_selected ((const char *const *) ids);

  g_ptr_array_set_size (self->original, 0);
  g_ptr_array_set_size (self->checked, 0);
  for (guint i = 0; i < selected->len; i++)
    {
      g_ptr_array_add (self->original, selected->pdata[i]);
      g_ptr_array_add (self->checked, selected->pdata[i]);
    }
  /* CityModel.getAllCities: the chosen ones by name */
  cities_sort (self->original, CITY_SORT_NAME);
  show_list (self);
}

/* onPause: the choice is saved, in the order it was made */
static void
save (CityPicker *self)
{
  g_autoptr(GStrvBuilder) builder = g_strv_builder_new ();
  g_auto(GStrv) ids = NULL, old = g_settings_get_strv (self->settings, "selected-cities");

  for (guint i = 0; i < self->checked->len; i++)
    g_strv_builder_add (builder, ((City *) self->checked->pdata[i])->data->id);
  ids = g_strv_builder_end (builder);
  if (!g_strv_equal ((const char *const *) ids, (const char *const *) old))
    g_settings_set_strv (self->settings, "selected-cities", (const char *const *) ids);
}

/* --- the times, once a minute */

static gboolean on_tick (gpointer data);

static void
schedule_tick (CityPicker *self)
{
  g_autoptr(GDateTime) now = g_date_time_new_now_local ();

  g_clear_handle_id (&self->tick, g_source_remove);
  self->tick = g_timeout_add ((60 - g_date_time_get_second (now)) * 1000 - g_date_time_get_microsecond (now) / 1000,
                              on_tick, self);
}

static gboolean
on_tick (gpointer data)
{
  CityPicker *self = data;
  GHashTableIter iter;
  Row *row;

  self->tick = 0;
  g_hash_table_iter_init (&iter, self->rows);
  while (g_hash_table_iter_next (&iter, NULL, (gpointer *) &row))
    show_time (row);
  schedule_tick (self);
  return G_SOURCE_REMOVE;
}

/* --- searching, in the bar's place */

static void
on_query (GtkEditable *entry, CityPicker *self)
{
  g_autofree char *trimmed = g_strstrip (g_strdup (gtk_editable_get_text (entry)));

  /* isFiltering: the trimmed query; filter: the query upper-cased without " -.'" */
  g_free (self->query);
  self->query = *trimmed ? cities_search_key (gtk_editable_get_text (entry)) : g_strdup ("");
  show_list (self);
  spongy_scroll_view_scroll_to (SPONGY_SCROLL_VIEW (self->scroller), 0);
}

static void
on_search (NeoPressable *button, CityPicker *self)
{
  gtk_widget_set_visible (self->bar, FALSE);
  gtk_widget_set_visible (self->search, TRUE);
  gtk_widget_grab_focus (self->entry);
}

static void
on_search_back (NeoPressable *button, CityPicker *self)
{
  gtk_editable_set_text (GTK_EDITABLE (self->entry), "");
  gtk_widget_set_visible (self->search, FALSE);
  gtk_widget_set_visible (self->bar, TRUE);
}

/* --- the menu */

static void
on_sort (gpointer data)
{
  CityPicker *self = data;

  /* SortOrderMenuItemController: the other order, remembered */
  g_settings_set_enum (self->settings, "city-sort", get_sort (self) == CITY_SORT_NAME ? 1 : 0);
  show_list (self);
}

static void
on_settings (gpointer data)
{
  g_signal_emit (data, signals[SHOW_SETTINGS], 0);
}

static void
on_overflow (NeoPressable *button, CityPicker *self)
{
  NeoMenu *menu = neo_menu_new ();

  /* onPrepareOptionsItem: the item names the order it switches to */
  neo_menu_append (menu, get_sort (self) == CITY_SORT_NAME ? _("Sort by time") : _("Sort by name"), on_sort, self);
  neo_menu_append (menu, _("Settings"), on_settings, self);
  neo_menu_present (menu, GTK_WIDGET (button), NEO_MENU_END);
}

static void
on_up (NeoPressable *button, CityPicker *self)
{
  g_signal_emit (self, signals[CLOSED], 0);
}

/* --- the fast scroller: a thumb in the margin at the cards' end while the list moves, and a finger on it takes the
 * list to the same part of its length, with the letter it is at */

#define CITY_TYPE_THUMB (city_thumb_get_type ())
G_DECLARE_FINAL_TYPE (CityThumb, city_thumb, CITY, THUMB, GtkWidget)

#define THUMB_WIDTH   24        /* where a finger takes it */
#define THUMB_SLOP    8         /* ... and how far over and under it */
#define FADE_IN_MS    150
#define FADE_OUT_MS   300
#define STILL_MS      1500      /* it goes when the list has been still this long */

struct _CityThumb
{
  GtkWidget parent;
  CityPicker *picker;
  NeoAnim *fade;
  PangoLayout *section;
  double grab;                  /* where in the thumb the finger is */
  gboolean held;
  guint hide;
};

G_DEFINE_FINAL_TYPE (CityThumb, city_thumb, GTK_TYPE_WIDGET)

static double
thumb_room (CityThumb *self)
{
  return MAX (gtk_widget_get_height (GTK_WIDGET (self)) - NEO_FAST_SCROLLER_THUMB, 1);
}

static double
scroll_range (GtkAdjustment *adjustment)
{
  return gtk_adjustment_get_upper (adjustment) - gtk_adjustment_get_page_size (adjustment);
}

static double
thumb_top (CityThumb *self)
{
  GtkAdjustment *adjustment = spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (self->picker->scroller));
  double range = scroll_range (adjustment);

  return range > 0 ? CLAMP (gtk_adjustment_get_value (adjustment) / range, 0, 1) * thumb_room (self) : 0;
}

/* the letter of the row at the top of the view; none by time */
static void
show_section (CityThumb *self)
{
  graphene_point_t top;
  GtkListBoxRow *row = NULL;

  if (get_sort (self->picker) == CITY_SORT_NAME
      && gtk_widget_compute_point (self->picker->scroller, self->picker->others, &GRAPHENE_POINT_INIT (0, 0), &top))
    row = gtk_list_box_get_row_at_y (GTK_LIST_BOX (self->picker->others), (int) top.y);
  pango_layout_set_text (self->section,
                         row ? ((Row *) g_object_get_data (G_OBJECT (row), "city-row"))->city->index : "", -1);
}

static void
city_thumb_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  CityThumb *self = CITY_THUMB (widget);
  gboolean section = *pango_layout_get_text (self->section) != '\0';

  neo_fast_scroller_append (snapshot, widget, thumb_top (self), self->held, section ? self->section : NULL);
}

/* only the thumb takes a finger: what is beside it is the list's */
static gboolean
city_thumb_contains (GtkWidget *widget, double x, double y)
{
  CityThumb *self = CITY_THUMB (widget);
  double top = thumb_top (self);

  return gtk_widget_get_opacity (widget) > 0 && x >= 0 && x <= gtk_widget_get_width (widget)
         && y >= top - THUMB_SLOP && y <= top + NEO_FAST_SCROLLER_THUMB + THUMB_SLOP;
}

static void
on_fade (NeoAnim *anim, double value, gpointer data)
{
  gtk_widget_set_opacity (data, value);
}

static gboolean
on_still (gpointer data)
{
  CityThumb *self = data;

  self->hide = 0;
  if (!self->held)
    neo_anim_start (self->fade, gtk_widget_get_opacity (data), 0, FADE_OUT_MS, 0, SPONGY_LINEAR);
  return G_SOURCE_REMOVE;
}

static void
show_thumb (CityThumb *self)
{
  if (!self->hide && !self->held)
    neo_anim_start (self->fade, gtk_widget_get_opacity (GTK_WIDGET (self)), 1, FADE_IN_MS, 0, SPONGY_LINEAR);
  g_clear_handle_id (&self->hide, g_source_remove);
  self->hide = g_timeout_add (STILL_MS, on_still, self);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
on_scrolled (GtkAdjustment *adjustment, CityThumb *self)
{
  if (scroll_range (adjustment) > 0)
    show_thumb (self);
}

static void
on_drag_begin (GtkGestureDrag *drag, double x, double y, CityThumb *self)
{
  gtk_gesture_set_state (GTK_GESTURE (drag), GTK_EVENT_SEQUENCE_CLAIMED);
  self->grab = y - thumb_top (self);
  show_thumb (self);
  self->held = TRUE;
  show_section (self);
}

static void
on_drag_update (GtkGestureDrag *drag, double dx, double dy, CityThumb *self)
{
  GtkAdjustment *adjustment = spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (self->picker->scroller));
  double x, y;

  gtk_gesture_drag_get_start_point (drag, &x, &y);
  spongy_scroll_view_scroll_to (SPONGY_SCROLL_VIEW (self->picker->scroller),
                                CLAMP ((y + dy - self->grab) / thumb_room (self), 0, 1) * scroll_range (adjustment));
  show_section (self);
}

static void
on_drag_end (GtkGestureDrag *drag, double dx, double dy, CityThumb *self)
{
  self->held = FALSE;
  show_thumb (self);
}

static void
city_thumb_dispose (GObject *object)
{
  CityThumb *self = CITY_THUMB (object);

  g_clear_handle_id (&self->hide, g_source_remove);
  g_clear_pointer (&self->fade, neo_anim_free);
  g_clear_object (&self->section);
  G_OBJECT_CLASS (city_thumb_parent_class)->dispose (object);
}

static void
city_thumb_class_init (CityThumbClass *klass)
{
  G_OBJECT_CLASS (klass)->dispose = city_thumb_dispose;
  GTK_WIDGET_CLASS (klass)->snapshot = city_thumb_snapshot;
  GTK_WIDGET_CLASS (klass)->contains = city_thumb_contains;
}

static void
city_thumb_init (CityThumb *self)
{
  GtkWidget *widget = GTK_WIDGET (self);
  GtkGesture *drag = gtk_gesture_drag_new ();

  gtk_widget_set_size_request (widget, THUMB_WIDTH, -1);
  gtk_widget_set_halign (widget, GTK_ALIGN_END);
  gtk_widget_set_opacity (widget, 0);
  self->fade = neo_anim_new (widget, on_fade, self);
  self->section = gtk_widget_create_pango_layout (widget, NULL);
  neo_layout_set_font (self->section, 44, 600);
  g_signal_connect (drag, "drag-begin", G_CALLBACK (on_drag_begin), self);
  g_signal_connect (drag, "drag-update", G_CALLBACK (on_drag_update), self);
  g_signal_connect (drag, "drag-end", G_CALLBACK (on_drag_end), self);
  gtk_widget_add_controller (widget, GTK_EVENT_CONTROLLER (drag));
}

/* --- the widget */

static void
city_picker_map (GtkWidget *widget)
{
  CityPicker *self = CLOCK_CITY_PICKER (widget);

  GTK_WIDGET_CLASS (city_picker_parent_class)->map (widget);
  /* onResume */
  refresh (self);
  schedule_tick (self);
}

static void
city_picker_unmap (GtkWidget *widget)
{
  CityPicker *self = CLOCK_CITY_PICKER (widget);

  /* onPause: covered by Settings, closed, or the app gone */
  g_clear_handle_id (&self->tick, g_source_remove);
  save (self);
  GTK_WIDGET_CLASS (city_picker_parent_class)->unmap (widget);
}

static void
city_picker_dispose (GObject *object)
{
  CityPicker *self = CLOCK_CITY_PICKER (object);

  g_clear_handle_id (&self->tick, g_source_remove);
  g_clear_pointer (&self->box, gtk_widget_unparent);
  g_clear_pointer (&self->rows, g_hash_table_unref);
  g_clear_object (&self->settings);
  G_OBJECT_CLASS (city_picker_parent_class)->dispose (object);
}

static void
city_picker_finalize (GObject *object)
{
  CityPicker *self = CLOCK_CITY_PICKER (object);

  g_ptr_array_unref (self->original);
  g_ptr_array_unref (self->checked);
  g_free (self->query);
  G_OBJECT_CLASS (city_picker_parent_class)->finalize (object);
}

static void
city_picker_class_init (CityPickerClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = city_picker_dispose;
  G_OBJECT_CLASS (klass)->finalize = city_picker_finalize;
  widget_class->map = city_picker_map;
  widget_class->unmap = city_picker_unmap;
  gtk_widget_class_set_layout_manager_type (widget_class, GTK_TYPE_BIN_LAYOUT);
  gtk_widget_class_set_css_name (widget_class, "city-picker");
  signals[CLOSED] = g_signal_new ("closed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                  G_TYPE_NONE, 0);
  signals[SHOW_SETTINGS] = g_signal_new ("show-settings", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                         NULL, NULL, G_TYPE_NONE, 0);
}

static void
city_picker_init (CityPicker *self)
{
  GtkWidget *overlay = gtk_overlay_new ();
  GtkWidget *list = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *search = neo_icon_button_new ("system-search-symbolic"), *more = neo_icon_button_new ("view-more-symbolic");
  GtkAdjustment *adjustment;

  self->rows = g_hash_table_new_full (g_direct_hash, g_direct_equal, NULL, row_free);
  self->original = g_ptr_array_new ();
  self->checked = g_ptr_array_new ();
  self->query = g_strdup ("");
  self->box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (self->box, "neo-ground");
  gtk_widget_set_parent (self->box, GTK_WIDGET (self));

  self->bar = neo_header_new (_("Cities"), FALSE);
  neo_header_add_back (self->bar, G_CALLBACK (on_up), self);
  gtk_accessible_update_property (GTK_ACCESSIBLE (search), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Search"), -1);
  g_signal_connect (search, "clicked", G_CALLBACK (on_search), self);
  gtk_box_append (GTK_BOX (self->bar), search);
  gtk_accessible_update_property (GTK_ACCESSIBLE (more), GTK_ACCESSIBLE_PROPERTY_LABEL, _("More options"), -1);
  g_signal_connect (more, "clicked", G_CALLBACK (on_overflow), self);
  gtk_box_append (GTK_BOX (self->bar), more);
  gtk_box_append (GTK_BOX (self->box), self->bar);

  self->search = neo_search_new (_("Search cities"), G_CALLBACK (on_search_back), self, &self->entry);
  gtk_text_set_input_hints (GTK_TEXT (self->entry), GTK_INPUT_HINT_UPPERCASE_WORDS | GTK_INPUT_HINT_NO_SPELLCHECK);
  g_signal_connect (self->entry, "changed", G_CALLBACK (on_query), self);
  gtk_widget_set_visible (self->search, FALSE);
  gtk_box_append (GTK_BOX (self->box), self->search);

  gtk_widget_add_css_class (list, "neo-column");
  self->chosen = neo_group_new (list, _("Selected cities"));
  self->others = neo_group_new (list, NULL);
  self->scroller = spongy_scroll_view_new ();
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (self->scroller), list);
  gtk_overlay_set_child (GTK_OVERLAY (overlay), self->scroller);
  self->thumb = g_object_new (CITY_TYPE_THUMB, NULL);
  CITY_THUMB (self->thumb)->picker = self;
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), self->thumb);
  adjustment = spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (self->scroller));
  g_signal_connect_object (adjustment, "value-changed", G_CALLBACK (on_scrolled), self->thumb, 0);
  gtk_widget_set_vexpand (overlay, TRUE);
  gtk_box_append (GTK_BOX (self->box), overlay);
}

GtkWidget *
city_picker_new (GSettings *settings)
{
  CityPicker *self = g_object_new (CLOCK_TYPE_CITY_PICKER, NULL);

  self->settings = g_object_ref (settings);
  return GTK_WIDGET (self);
}
