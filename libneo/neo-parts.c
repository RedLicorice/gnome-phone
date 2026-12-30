/* neo-parts: see neo-parts.h. The geometry is Neo Settings' (whose rows these were). */
#include "neo-parts.h"
#include "neo-anim.h"
#include "neo-pressable.h"
#include "neo-style.h"

#include <glib/gi18n-lib.h>
#include <math.h>
#include <spongy-gtk.h>

#define DATA(widget, key) g_object_get_data (G_OBJECT (widget), key)

static GtkWidget *
label_new (const char *text, const char *css_class)
{
  GtkWidget *label = gtk_label_new (text);
  g_autoptr (PangoAttrList) attrs = pango_attr_list_new ();

  /* an address broken over two lines gets no hyphen of ours */
  pango_attr_list_insert (attrs, pango_attr_insert_hyphens_new (FALSE));
  gtk_label_set_attributes (GTK_LABEL (label), attrs);
  gtk_label_set_xalign (GTK_LABEL (label), 0);
  gtk_widget_add_css_class (label, css_class);
  return label;
}

static void
set_name (GtkWidget *widget, const char *name)
{
  gtk_accessible_update_property (GTK_ACCESSIBLE (widget), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
}

/* ---- the bar --------------------------------------------------------------------------------------------------- */

GtkWidget *
neo_header_new (const char *title, gboolean main_page)
{
  GtkWidget *header = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *label = label_new (title, main_page ? "neo-large-title" : "neo-head");

  gtk_widget_add_css_class (header, "neo-header");
  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
  gtk_widget_set_hexpand (label, TRUE);
  gtk_box_append (GTK_BOX (header), label);
  g_object_set_data (G_OBJECT (header), "neo-title", label);
  return header;
}

GtkWidget *
neo_header_get_title (GtkWidget *header)
{
  return DATA (header, "neo-title");
}

GtkWidget *
neo_header_add_back (GtkWidget *header, GCallback clicked, gpointer data)
{
  GtkWidget *back = neo_icon_button_new ("go-previous-symbolic");

  set_name (back, _("Back"));
  g_signal_connect (back, "clicked", clicked, data);
  gtk_box_prepend (GTK_BOX (header), back);
  return back;
}

/* ---- the title: big in the page, small in the bar ----
 *
 * Android's Settings pages (SettingsLib's CollapsingToolbarBaseActivity: Material's CollapsingToolbarLayout with
 * titleCollapseMode "fade", scroll|exitUntilCollapsed|snap) open with the title big, above the first card, and only the
 * back arrow in the bar. Scrolled, the big title goes up with the cards and fades out; once it is under the bar, the
 * bar's own small title fades in. Measured frame by frame on the Galaxy S10e, over the 168 dp it takes the big title's
 * block to go under the bar:
 *   the big title   fully there until a quarter of the way, gone at 62.5 %
 *   the small title  appears at 62.5 %, fully there at the end
 * (Material's fade mode: the big title fades from fadeModeStartFraction, here 0.25, to halfway between that and the end;
 * the small title over the rest.)
 *
 * Here the big title is the first thing in the scrolled column, so it moves with the content for nothing; only the two
 * opacities follow the scroll offset, which redraws but lays nothing out again. A finger let go with the block part way
 * under the bar finishes the move (Android's "snap"): to the closer end, once the scrolling has stopped.
 *
 * Every page can scroll its title all the way under the bar, however short it is: the page below the title is made at
 * least as tall as the scroller's view, as Android's content view is as tall as the screen below the collapsed bar
 * (ScrollingViewBehavior). Without that, a page of a few rows ran out of scrolling with the block a quarter of the way
 * still to go, and the bar's title stayed a third faded in. */

#define TITLE_FADE_START   0.25
#define TITLE_FADE_SWITCH  0.625   /* TITLE_FADE_START + (1 - TITLE_FADE_START) / 2 */
#define TITLE_SETTLE_MS    120

typedef struct {
  GtkWidget     *block, *big, *small;   /* the big title's block (first in the column), its label, the bar's title */
  GtkWidget     *body;                  /* the page under it, at least as tall as the view */
  GtkWidget     *scroller;
  GtkAdjustment *adj;
  NeoAnim       *snap;
  guint          settle;                /* waits for the scrolling to stop, then snaps */
  guint          fill;                  /* sets the body's height after a layout */
  int            touches;               /* fingers (or buttons) down on the page */
} Title;

static void
title_free (gpointer data)
{
  Title *t = data;

  g_clear_handle_id (&t->settle, g_source_remove);
  g_clear_handle_id (&t->fill, g_source_remove);
  neo_anim_free (t->snap);
  g_signal_handlers_disconnect_by_data (t->adj, t);
  g_object_unref (t->adj);
  g_object_unref (t->block);
  g_object_unref (t->small);
  g_object_unref (t->body);
  g_free (t);
}

/* how far the block can go: its own height, from the top of the column */
static double
title_range (Title *t)
{
  graphene_rect_t b;

  if (!gtk_widget_compute_bounds (t->block, gtk_widget_get_parent (t->block), &b))
    return 0;
  return b.origin.y + b.size.height;
}

/* 0 up to `from`, 1 from `to`, a straight line between */
static double
ramp (double from, double to, double x)
{
  return x <= from ? 0 : x >= to ? 1 : (x - from) / (to - from);
}

static void
title_fade (Title *t)
{
  double range, f;

  /* the page is going: the scroller lets go of its column first, and moves its adjustment after */
  if (!gtk_widget_get_parent (t->block))
    return;
  range = title_range (t);
  f = range > 0 ? gtk_adjustment_get_value (t->adj) / range : 0;
  gtk_widget_set_opacity (t->big, 1 - ramp (TITLE_FADE_START, TITLE_FADE_SWITCH, f));
  gtk_widget_set_opacity (t->small, ramp (TITLE_FADE_SWITCH, 1, f));
}

static void
on_snap (NeoAnim *anim, double value, gpointer data)
{
  gtk_adjustment_set_value (((Title *) data)->adj, value);
}

static gboolean
title_snap (gpointer data)
{
  Title *t = data;
  double range, at, to;

  t->settle = 0;
  if (!gtk_widget_get_parent (t->block))
    return G_SOURCE_REMOVE;
  range = title_range (t);
  at = gtk_adjustment_get_value (t->adj);
  if (t->touches || range <= 0 || at <= 0 || at >= range)
    return G_SOURCE_REMOVE;
  to = at < range / 2 ? 0 : range;
  /* AppBarLayout's timing: 150 ms, and up to 150 more for a longer way; slowing down at the end */
  neo_anim_start (t->snap, at, to, (guint) (150 * (1 + fabs (to - at) / range)), 0, SPONGY_DECELERATE);
  return G_SOURCE_REMOVE;
}

/* scrolling stopped when the offset has not moved for a moment with no finger down */
static void
title_settle_later (Title *t)
{
  g_clear_handle_id (&t->settle, g_source_remove);
  if (!t->touches)
    t->settle = g_timeout_add (TITLE_SETTLE_MS, title_snap, t);
}

static void
title_scrolled (GtkAdjustment *adj, Title *t)
{
  title_fade (t);
  /* the snap's own moves are not a scroll to wait for */
  if (!neo_anim_is_running (t->snap))
    title_settle_later (t);
}

/* The view's height is the adjustment's page size, which the scroller sets while it lays the page out; the body takes it
 * after that layout, not in the middle of it. It changes when the window does (the keyboard, a turn), and the height set
 * is the same again after the next layout, so this settles at once. */
static gboolean
title_fill (gpointer data)
{
  Title *t = data;
  int view, now;

  t->fill = 0;
  if (!gtk_widget_get_parent (t->body))
    return G_SOURCE_REMOVE;
  view = (int) ceil (gtk_adjustment_get_page_size (t->adj));
  gtk_widget_get_size_request (t->body, NULL, &now);
  if (view > 0 && view != now)
    gtk_widget_set_size_request (t->body, -1, view);
  return G_SOURCE_REMOVE;
}

static void
title_resized (GtkAdjustment *adj, Title *t)
{
  if (!t->fill)
    t->fill = g_idle_add (title_fill, t);
}

/* a finger down stops a snap, and holds the next one off until it is lifted */
static gboolean
title_touch (GtkEventControllerLegacy *controller, GdkEvent *event, Title *t)
{
  switch (gdk_event_get_event_type (event))
    {
    case GDK_BUTTON_PRESS:
    case GDK_TOUCH_BEGIN:
      t->touches++;
      neo_anim_stop (t->snap);
      g_clear_handle_id (&t->settle, g_source_remove);
      break;
    case GDK_BUTTON_RELEASE:
    case GDK_TOUCH_END:
    case GDK_TOUCH_CANCEL:
      t->touches = MAX (t->touches - 1, 0);
      title_settle_later (t);
      break;
    default:
      break;
    }
  return GDK_EVENT_PROPAGATE;
}

GtkWidget *
neo_title_scroller_new (const char *title, GtkWidget *small, GtkWidget *child)
{
  Title *t = g_new0 (Title, 1);
  GtkWidget *column = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkEventController *touch = gtk_event_controller_legacy_new ();

  t->small = g_object_ref_sink (small);
  gtk_widget_set_opacity (small, 0);
  t->block = g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  gtk_widget_add_css_class (t->block, "neo-big-title-block");
  t->big = label_new (title, "neo-big-title");
  gtk_label_set_wrap (GTK_LABEL (t->big), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (t->big), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_lines (GTK_LABEL (t->big), 3);
  gtk_label_set_ellipsize (GTK_LABEL (t->big), PANGO_ELLIPSIZE_END);
  gtk_box_append (GTK_BOX (t->block), t->big);
  gtk_box_append (GTK_BOX (column), t->block);
  /* the page at the top of a box of its own, which is made as tall as the view (title_fill) */
  t->body = g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  gtk_box_append (GTK_BOX (t->body), child);
  gtk_box_append (GTK_BOX (column), t->body);

  t->scroller = spongy_scroll_view_new ();
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (t->scroller), column);
  t->adj = g_object_ref (spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (t->scroller)));
  t->snap = neo_anim_new (t->scroller, on_snap, t);
  g_object_set_data_full (G_OBJECT (t->scroller), "neo-title", t, title_free);
  g_signal_connect (t->adj, "value-changed", G_CALLBACK (title_scrolled), t);
  g_signal_connect (t->adj, "changed", G_CALLBACK (title_resized), t);
  gtk_event_controller_set_propagation_phase (touch, GTK_PHASE_CAPTURE);
  g_signal_connect (touch, "event", G_CALLBACK (title_touch), t);
  gtk_widget_add_controller (t->scroller, touch);
  return t->scroller;
}

void
neo_title_scroller_set_title (GtkWidget *scroller, const char *title)
{
  Title *t = DATA (scroller, "neo-title");

  gtk_label_set_text (GTK_LABEL (t->small), title);
  gtk_label_set_text (GTK_LABEL (t->big), title);
}

GtkWidget *
neo_page_new (const char *title, GCallback back, gpointer data, GtkWidget **content)
{
  GtkWidget *page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *header = neo_header_new (title, FALSE);
  GtkWidget *column = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *scroller;

  gtk_widget_add_css_class (page, "neo-ground");   /* it lies over the page it was opened from */
  if (back)
    neo_header_add_back (header, back, data);
  gtk_widget_add_css_class (column, "neo-column");
  scroller = neo_title_scroller_new (title, neo_header_get_title (header), column);
  gtk_widget_set_vexpand (scroller, TRUE);
  gtk_box_append (GTK_BOX (page), header);
  gtk_box_append (GTK_BOX (page), scroller);
  g_object_set_data (G_OBJECT (page), "neo-header", header);
  g_object_set_data (G_OBJECT (page), "neo-scroller", scroller);
  *content = column;
  return page;
}

GtkWidget *
neo_page_get_header (GtkWidget *page)
{
  return DATA (page, "neo-header");
}

void
neo_page_set_title (GtkWidget *page, const char *title)
{
  neo_title_scroller_set_title (DATA (page, "neo-scroller"), title);
}

/* ---- cards of rows --------------------------------------------------------------------------------------------- */

static void
inset_lines (GtkListBoxRow *row, GtkListBoxRow *before, gpointer data)
{
  GtkWidget *line;

  if (!before || !gtk_widget_get_visible (GTK_WIDGET (before)))
    {
      gtk_list_box_row_set_header (row, NULL);
      return;
    }
  if (gtk_list_box_row_get_header (row))
    return;
  line = gtk_separator_new (GTK_ORIENTATION_HORIZONTAL);
  /* from where the text starts: past the badge, if the row has one */
  gtk_widget_add_css_class (line, DATA (row, "neo-badge") ? "neo-inset-icon" : "neo-inset");
  gtk_list_box_row_set_header (row, line);
}

static void
on_row_activated (GtkListBox *box, GtkListBoxRow *row, gpointer data)
{
  NeoRowActivate activate = DATA (row, "neo-activate");

  if (activate)
    activate (GTK_WIDGET (row), DATA (row, "neo-activate-data"));
}

GtkWidget *
neo_group_title_new (const char *title)
{
  GtkWidget *label = label_new (title, "neo-group-title");

  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
  gtk_accessible_update_property (GTK_ACCESSIBLE (label), GTK_ACCESSIBLE_PROPERTY_ROLE_DESCRIPTION, "heading", -1);
  return label;
}

/* a GtkListBox with the inset lines, whose rows are activated by neo_row_on_activate */
static GtkWidget *
rows_new (void)
{
  GtkWidget *box = gtk_list_box_new ();

  gtk_list_box_set_selection_mode (GTK_LIST_BOX (box), GTK_SELECTION_NONE);
  gtk_list_box_set_header_func (GTK_LIST_BOX (box), inset_lines, NULL, NULL);
  g_signal_connect (box, "row-activated", G_CALLBACK (on_row_activated), NULL);
  return box;
}

GtkWidget *
neo_dialog_add_list (NeoDialog *dialog)
{
  GtkWidget *list = rows_new (), *scroller = gtk_scrolled_window_new ();

  gtk_widget_add_css_class (scroller, "neo-dialog-list");
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroller), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_propagate_natural_height (GTK_SCROLLED_WINDOW (scroller), TRUE);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scroller), list);
  gtk_widget_set_vexpand (scroller, TRUE);
  neo_dialog_set_content (dialog, scroller);
  return list;
}

GtkWidget *
neo_group_new (GtkWidget *content, const char *title)
{
  GtkWidget *box = rows_new ();

  if (title && content)
    {
      GtkWidget *label = neo_group_title_new (title);

      gtk_box_append (GTK_BOX (content), label);
      g_object_set_data (G_OBJECT (box), "neo-group-title", label);
    }
  gtk_widget_set_overflow (box, GTK_OVERFLOW_HIDDEN);
  gtk_widget_add_css_class (box, "neo-card");
  gtk_widget_add_css_class (box, "neo-group");
  if (content)
    gtk_box_append (GTK_BOX (content), box);
  return box;
}

GtkWidget *
neo_group_get_title (GtkWidget *group)
{
  return DATA (group, "neo-group-title");
}

/* a day: its letter on a disc */
#define DAY_CIRCLE      38
#define NEO_TYPE_DAY (neo_day_get_type ())
G_DECLARE_FINAL_TYPE (NeoDay, neo_day, NEO, DAY, GtkWidget)

struct _NeoDay {
  GtkWidget parent;
  int day;                      /* Monday 0 … Sunday 6 */
  gboolean on;
};

G_DEFINE_FINAL_TYPE (NeoDay, neo_day, GTK_TYPE_WIDGET)

typedef struct {
  GtkWidget *row, *days[7];
  guint on;
  NeoDaysChanged changed;
  gpointer data;
} Days;

static char *
day_name (int day, const char *format)
{
  /* 2024-01-01 was a Monday */
  g_autoptr (GDateTime) date = g_date_time_new_utc (2024, 1, 1 + day, 12, 0, 0);

  return g_date_time_format (date, format);
}

static void
neo_day_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  NeoDay *self = NEO_DAY (widget);
  g_autofree char *name = day_name (self->day, "%a"), *first = g_utf8_substring (name, 0, 1);
  g_autofree char *letter = g_utf8_strup (first, -1);
  g_autoptr (PangoLayout) layout = gtk_widget_create_pango_layout (widget, letter);
  float w = gtk_widget_get_width (widget), h = gtk_widget_get_height (widget), size = MIN (DAY_CIRCLE, w - 2);
  GskRoundedRect circle;
  PangoRectangle text;
  GdkRGBA ink;

  gsk_rounded_rect_init_from_rect (&circle, &GRAPHENE_RECT_INIT ((w - size) / 2, (h - size) / 2, size, size), size / 2);
  if (self->on)
    ink = neo_toggle_append (snapshot, &circle, TRUE);
  else
    {
      /* the quiet disc of a toggle is a card's: on a card it needs a shade of its own */
      GdkRGBA quiet = neo_color_alpha (NEO_ON_SURFACE, 0.08f);

      gtk_snapshot_push_rounded_clip (snapshot, &circle);
      gtk_snapshot_append_color (snapshot, &quiet, &circle.bounds);
      gtk_snapshot_pop (snapshot);
      ink = neo_color (NEO_ON_SURFACE);
    }
  neo_layout_set_font (layout, 16, 600);
  pango_layout_get_pixel_extents (layout, NULL, &text);
  gtk_snapshot_save (snapshot);
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT ((w - text.width) / 2, (h - text.height) / 2));
  gtk_snapshot_append_layout (snapshot, layout, &ink);
  gtk_snapshot_restore (snapshot);
}

static void
neo_day_class_init (NeoDayClass *klass)
{
  GTK_WIDGET_CLASS (klass)->snapshot = neo_day_snapshot;
  gtk_widget_class_set_accessible_role (GTK_WIDGET_CLASS (klass), GTK_ACCESSIBLE_ROLE_TOGGLE_BUTTON);
}

static void
neo_day_init (NeoDay *self)
{
  gtk_widget_set_size_request (GTK_WIDGET (self), 36, 48);
  gtk_widget_set_hexpand (GTK_WIDGET (self), TRUE);
}

static void
day_set (NeoDay *self, int day, gboolean on)
{
  g_autofree char *name = day_name (day, "%A");

  self->day = day;
  self->on = on;
  set_name (GTK_WIDGET (self), name);
  gtk_accessible_update_state (GTK_ACCESSIBLE (self), GTK_ACCESSIBLE_STATE_PRESSED,
                               on ? GTK_ACCESSIBLE_TRISTATE_TRUE : GTK_ACCESSIBLE_TRISTATE_FALSE, -1);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
on_day_released (GtkGestureClick *click, int n_press, double x, double y, gpointer data)
{
  NeoDay *day = NEO_DAY (gtk_event_controller_get_widget (GTK_EVENT_CONTROLLER (click)));
  Days *days = data;

  days->on ^= 1u << day->day;
  day_set (day, day->day, !day->on);
  if (days->changed)
    days->changed (days->row, days->on, days->data);
}

GtkWidget *
neo_days_new (GtkWidget *group, NeoDaysChanged changed, gpointer data)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  Days *days = g_new0 (Days, 1);

  days->row = gtk_list_box_row_new ();
  days->changed = changed;
  days->data = data;
  gtk_list_box_row_set_activatable (GTK_LIST_BOX_ROW (days->row), FALSE);
  gtk_widget_add_css_class (days->row, "neo-days");
  g_object_set_data_full (G_OBJECT (days->row), "neo-days", days, g_free);
  for (int i = 0; i < 7; i++)
    {
      GtkGesture *click = gtk_gesture_click_new ();

      days->days[i] = g_object_new (NEO_TYPE_DAY, NULL);
      g_signal_connect (click, "released", G_CALLBACK (on_day_released), days);
      gtk_widget_add_controller (days->days[i], GTK_EVENT_CONTROLLER (click));
      gtk_box_append (GTK_BOX (box), days->days[i]);
    }
  neo_days_set (days->row, 0, 0);
  gtk_list_box_row_set_child (GTK_LIST_BOX_ROW (days->row), box);
  gtk_list_box_append (GTK_LIST_BOX (group), days->row);
  return days->row;
}

void
neo_days_set (GtkWidget *row, int first, guint on)
{
  Days *days = DATA (row, "neo-days");

  days->on = on;
  for (int i = 0; i < 7; i++)
    {
      int day = (first + i) % 7;

      day_set (NEO_DAY (days->days[i]), day, (on >> day) & 1);
    }
}

GtkWidget *
neo_badge_new (const char *icon, const char *color)
{
  GtkWidget *badge = gtk_image_new_from_icon_name (icon);
  g_autofree char *tint = g_strconcat ("neo-tint-", color ? color : "blue", NULL);

  gtk_image_set_pixel_size (GTK_IMAGE (badge), 20);
  gtk_widget_set_valign (badge, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (badge, "neo-badge");
  gtk_widget_add_css_class (badge, tint);
  return badge;
}

GtkWidget *
neo_row_new (GtkWidget *group, const char *icon, const char *color, const char *title, const char *sub)
{
  GtkWidget *row = gtk_list_box_row_new ();
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 18);
  GtkWidget *lines = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  GtkWidget *title_label = label_new (title, "neo-row-title"), *sub_label = label_new (sub, "neo-row-sub");

  gtk_list_box_row_set_activatable (GTK_LIST_BOX_ROW (row), FALSE);
  gtk_widget_add_css_class (row, "neo-row");
  if (icon)
    {
      GtkWidget *badge = neo_badge_new (icon, color);

      gtk_box_append (GTK_BOX (box), badge);
      g_object_set_data (G_OBJECT (row), "neo-badge", badge);
    }
  gtk_widget_set_hexpand (lines, TRUE);
  gtk_widget_set_valign (lines, GTK_ALIGN_CENTER);
  /* two lines at most, then an ellipsis: a long word (an address, a model id) never widens the row past the screen */
  gtk_label_set_wrap (GTK_LABEL (title_label), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (title_label), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_lines (GTK_LABEL (title_label), 4);
  gtk_label_set_ellipsize (GTK_LABEL (title_label), PANGO_ELLIPSIZE_END);
  gtk_label_set_wrap (GTK_LABEL (sub_label), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (sub_label), PANGO_WRAP_WORD_CHAR);
  gtk_widget_set_visible (sub_label, sub && *sub);
  gtk_box_append (GTK_BOX (lines), title_label);
  gtk_box_append (GTK_BOX (lines), sub_label);
  gtk_box_append (GTK_BOX (box), lines);
  gtk_list_box_row_set_child (GTK_LIST_BOX_ROW (row), box);
  g_object_set_data (G_OBJECT (row), "neo-box", box);
  g_object_set_data (G_OBJECT (row), "neo-title", title_label);
  g_object_set_data (G_OBJECT (row), "neo-sub", sub_label);
  gtk_list_box_append (GTK_LIST_BOX (group), row);
  return row;
}

void
neo_row_on_activate (GtkWidget *row, NeoRowActivate activate, gpointer data)
{
  gtk_list_box_row_set_activatable (GTK_LIST_BOX_ROW (row), TRUE);
  g_object_set_data (G_OBJECT (row), "neo-activate", activate);
  g_object_set_data (G_OBJECT (row), "neo-activate-data", data);
}

void
neo_row_add_suffix (GtkWidget *row, GtkWidget *suffix)
{
  gtk_widget_set_valign (suffix, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (neo_row_get_box (row)), suffix);
}

void
neo_row_set_sub (GtkWidget *row, const char *sub)
{
  GtkWidget *label = neo_row_get_sub (row);

  gtk_label_set_text (GTK_LABEL (label), sub ? sub : "");
  gtk_widget_set_visible (label, sub && *sub);
}

GtkWidget *
neo_row_get_box (GtkWidget *row)
{
  return DATA (row, "neo-box");
}

GtkWidget *
neo_row_get_badge (GtkWidget *row)
{
  return DATA (row, "neo-badge");
}

GtkWidget *
neo_row_get_title (GtkWidget *row)
{
  return DATA (row, "neo-title");
}

GtkWidget *
neo_row_get_sub (GtkWidget *row)
{
  return DATA (row, "neo-sub");
}

void
neo_row_set_leading (GtkWidget *row, GtkWidget *leading)
{
  GtkWidget *old = neo_row_get_badge (row), *box = neo_row_get_box (row), *line;

  if (old)
    gtk_box_remove (GTK_BOX (box), old);
  gtk_widget_set_valign (leading, GTK_ALIGN_CENTER);
  gtk_box_prepend (GTK_BOX (box), leading);
  g_object_set_data (G_OBJECT (row), "neo-badge", leading);
  /* its line was made before it had one */
  line = gtk_list_box_row_get_header (GTK_LIST_BOX_ROW (row));
  if (line)
    {
      gtk_widget_remove_css_class (line, "neo-inset");
      gtk_widget_add_css_class (line, "neo-inset-icon");
    }
}

static void
set_checked (GtkWidget *row, gboolean checked)
{
  gtk_widget_set_opacity (DATA (row, "neo-mark"), checked ? 1 : 0);
  gtk_accessible_update_state (GTK_ACCESSIBLE (row), GTK_ACCESSIBLE_STATE_SELECTED, checked, -1);
}

GtkWidget *
neo_row_new_choice (GtkWidget *group, const char *title, gboolean checked)
{
  GtkWidget *row = neo_row_new (group, NULL, NULL, title, NULL);
  GtkWidget *mark = gtk_image_new_from_icon_name ("object-select-symbolic");

  gtk_widget_add_css_class (mark, "neo-accent");
  neo_row_add_suffix (row, mark);
  g_object_set_data (G_OBJECT (row), "neo-mark", mark);
  set_checked (row, checked);
  return row;
}

void
neo_row_choose (GtkWidget *row)
{
  for (GtkWidget *r = gtk_widget_get_first_child (gtk_widget_get_parent (row)); r; r = gtk_widget_get_next_sibling (r))
    if (DATA (r, "neo-mark"))
      set_checked (r, r == row);
}

static void
toggle_switch (GtkWidget *row, gpointer data)
{
  gtk_switch_set_active (data, !gtk_switch_get_active (data));
}

GtkWidget *
neo_row_new_switch (GtkWidget *group, const char *title, const char *sub, gboolean active, GtkWidget **row)
{
  GtkWidget *line = neo_row_new (group, NULL, NULL, title, sub);
  GtkWidget *control = gtk_switch_new ();

  gtk_switch_set_active (GTK_SWITCH (control), active);
  neo_row_add_suffix (line, control);
  neo_row_on_activate (line, toggle_switch, control);
  set_name (control, title);
  if (row)
    *row = line;
  return control;
}

/* ---- buttons --------------------------------------------------------------------------------------------------- */

GtkWidget *
neo_button_new (const char *label, gboolean main_action)
{
  GtkWidget *text = gtk_label_new (label);
  GtkWidget *button = neo_pressable_new (text);

  gtk_label_set_ellipsize (GTK_LABEL (text), PANGO_ELLIPSIZE_END);
  gtk_widget_add_css_class (button, "neo-button");
  if (main_action)
    gtk_widget_add_css_class (button, "neo-on");
  neo_pressable_set_ripple (NEO_PRESSABLE (button), NEO_RIPPLE_BOUNDED, 24);
  set_name (button, label);
  return button;
}

GtkWidget *
neo_main_button_new (const char *icon, const char *name)
{
  GtkWidget *button = neo_fab_new (icon, FALSE);

  gtk_widget_set_halign (button, GTK_ALIGN_END);
  gtk_widget_set_valign (button, GTK_ALIGN_END);
  gtk_widget_set_margin_end (button, 16);
  gtk_widget_set_margin_bottom (button, 16);
  set_name (button, name);
  return button;
}

/* ---- a search ---- */

static void
on_search_text (GtkEditable *entry, GtkWidget *clear)
{
  gtk_widget_set_visible (clear, *gtk_editable_get_text (entry) != '\0');
}

static void
on_search_clear (GtkWidget *clear, GtkWidget *entry)
{
  gtk_editable_set_text (GTK_EDITABLE (entry), "");
  gtk_widget_grab_focus (entry);
}

GtkWidget *
neo_search_new (const char *hint, GCallback back, gpointer data, GtkWidget **entry)
{
  GtkWidget *bar = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *clear = neo_icon_button_new ("window-close-symbolic");

  *entry = gtk_text_new ();
  gtk_widget_add_css_class (bar, "neo-field");
  gtk_widget_add_css_class (bar, "neo-search");
  gtk_widget_set_valign (bar, GTK_ALIGN_CENTER);
  gtk_text_set_placeholder_text (GTK_TEXT (*entry), hint);
  gtk_accessible_update_property (GTK_ACCESSIBLE (*entry), GTK_ACCESSIBLE_PROPERTY_LABEL, hint, -1);
  gtk_widget_set_hexpand (*entry, TRUE);
  neo_header_add_back (bar, back, data);
  gtk_box_append (GTK_BOX (bar), *entry);
  set_name (clear, _("Clear"));
  gtk_widget_set_visible (clear, FALSE);
  g_signal_connect (*entry, "changed", G_CALLBACK (on_search_text), clear);
  g_signal_connect (clear, "clicked", G_CALLBACK (on_search_clear), *entry);
  gtk_box_append (GTK_BOX (bar), clear);
  return bar;
}

/* ---- an empty page --------------------------------------------------------------------------------------------- */

GtkWidget *
neo_empty_new (const char *icon, const char *text, const char *action, GCallback clicked, gpointer data)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *badge = neo_badge_new (icon, "grey");
  GtkWidget *label = gtk_label_new (text);

  gtk_widget_add_css_class (box, "neo-empty");
  gtk_widget_set_valign (box, GTK_ALIGN_CENTER);
  gtk_widget_set_vexpand (box, TRUE);
  gtk_widget_add_css_class (badge, "large");
  gtk_image_set_pixel_size (GTK_IMAGE (badge), 40);
  gtk_widget_set_halign (badge, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (box), badge);
  gtk_label_set_wrap (GTK_LABEL (label), TRUE);
  gtk_label_set_justify (GTK_LABEL (label), GTK_JUSTIFY_CENTER);
  gtk_widget_add_css_class (label, "neo-empty-text");
  gtk_box_append (GTK_BOX (box), label);
  if (action)
    {
      GtkWidget *button = neo_button_new (action, TRUE);

      gtk_widget_set_halign (button, GTK_ALIGN_CENTER);
      g_signal_connect (button, "clicked", clicked, data);
      gtk_box_append (GTK_BOX (box), button);
    }
  return box;
}

/* ---- a face ---------------------------------------------------------------------------------------------------- */

#define LETTER_RATIO 0.5        /* the letter's size in the disc: a badge's glyph */

void
neo_avatar_append (GtkSnapshot *snapshot, GtkWidget *widget, double cx, double cy, double diameter, const char *key,
                   const char *name, const char *icon, GdkTexture *photo)
{
  float r = (float) (diameter / 2);
  graphene_rect_t box = GRAPHENE_RECT_INIT ((float) cx - r, (float) cy - r, 2 * r, 2 * r);
  GskRoundedRect disc;
  GdkRGBA color, ink;
  gunichar first;

  gsk_rounded_rect_init_from_rect (&disc, &box, r);
  if (photo)
    {
      /* cropped to its middle square */
      double w = gdk_texture_get_width (photo), h = gdk_texture_get_height (photo), scale = diameter / MIN (w, h);

      gtk_snapshot_push_rounded_clip (snapshot, &disc);
      gtk_snapshot_append_scaled_texture (snapshot, photo, GSK_SCALING_FILTER_TRILINEAR,
                                          &GRAPHENE_RECT_INIT ((float) (cx - w * scale / 2), (float) (cy - h * scale / 2),
                                                               (float) (w * scale), (float) (h * scale)));
      gtk_snapshot_pop (snapshot);
      return;
    }
  color = neo_tint_color (neo_tint_name (name && *name ? name : key));
  ink = neo_badge_append (snapshot, &disc, &color);
  first = name && *name ? g_utf8_get_char_validated (name, -1) : 0;
  if (first && first != (gunichar) -1 && first != (gunichar) -2 && g_unichar_isalpha (first))
    {
      char letter[8] = { 0 };
      g_autoptr(PangoLayout) layout = NULL;
      PangoRectangle logical;

      g_unichar_to_utf8 (g_unichar_toupper (first), letter);
      layout = gtk_widget_create_pango_layout (widget, letter);
      neo_layout_set_font (layout, diameter * LETTER_RATIO, 600);
      {
        PangoRectangle glyph;

        pango_layout_get_extents (layout, &glyph, &logical);
        gtk_snapshot_save (snapshot);
        gtk_snapshot_translate (snapshot,
                                &GRAPHENE_POINT_INIT ((float) (cx - (glyph.x + glyph.width / 2.0) / PANGO_SCALE),
                                                      (float) (cy - (glyph.y + glyph.height / 2.0) / PANGO_SCALE)));
      }
      gtk_snapshot_append_layout (snapshot, layout, &ink);
      gtk_snapshot_restore (snapshot);
    }
  else
    neo_snapshot_icon (snapshot, widget, icon, cx - diameter * 0.3, cy - diameter * 0.3, diameter * 0.6, &ink);
}

void
neo_check_append (GtkSnapshot *snapshot, GtkWidget *widget, double cx, double cy, gboolean checked)
{
  GskRoundedRect disc;
  GdkRGBA ink;

  gsk_rounded_rect_init_from_rect (&disc, &GRAPHENE_RECT_INIT ((float) cx - 12, (float) cy - 12, 24, 24), 12);
  if (checked)
    {
      ink = neo_toggle_append (snapshot, &disc, TRUE);
      neo_snapshot_icon (snapshot, widget, "object-select-symbolic", cx - 8, cy - 8, 16, &ink);
      return;
    }
  ink = neo_color (NEO_OUTLINE);
  gtk_snapshot_append_border (snapshot, &disc, (float[]) { 2, 2, 2, 2 }, (GdkRGBA[]) { ink, ink, ink, ink });
}

#define THUMB_WIDTH     4
#define THUMB_END       5       /* in the card's margin */
#define BUBBLE          88

void
neo_fast_scroller_append (GtkSnapshot *snapshot, GtkWidget *widget, double top, gboolean held, PangoLayout *section)
{
  float x = gtk_widget_get_width (widget) - THUMB_END - THUMB_WIDTH;
  graphene_rect_t thumb = GRAPHENE_RECT_INIT (x, (float) top, THUMB_WIDTH, NEO_FAST_SCROLLER_THUMB), box;
  graphene_size_t round = GRAPHENE_SIZE_INIT (BUBBLE / 2.0f, BUBBLE / 2.0f), square = GRAPHENE_SIZE_INIT (0, 0);
  GdkRGBA color = neo_color (held ? NEO_PRIMARY : NEO_ON_SURFACE_VARIANT), fill, ink;
  GskRoundedRect shape;
  int width, height;

  gsk_rounded_rect_init_from_rect (&shape, &thumb, 2);
  gtk_snapshot_push_rounded_clip (snapshot, &shape);
  gtk_snapshot_append_color (snapshot, &color, &thumb);
  gtk_snapshot_pop (snapshot);
  if (!held || !section)
    return;
  /* the bubble: a teardrop pointing at the thumb, left of it, its foot level with the thumb's centre */
  box = GRAPHENE_RECT_INIT (x - BUBBLE, MAX ((float) top + NEO_FAST_SCROLLER_THUMB / 2.0f - BUBBLE, 0), BUBBLE, BUBBLE);
  fill = neo_color (NEO_SURFACE_CONTAINER_HIGHEST);
  ink = neo_color (NEO_PRIMARY);
  gsk_rounded_rect_init (&shape, &box, &round, &round, &square, &round);
  gtk_snapshot_push_rounded_clip (snapshot, &shape);
  gtk_snapshot_append_color (snapshot, &fill, &box);
  gtk_snapshot_pop (snapshot);
  pango_layout_get_pixel_size (section, &width, &height);
  gtk_snapshot_save (snapshot);
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (box.origin.x + (BUBBLE - width) / 2.0f,
                                                          box.origin.y + (BUBBLE - height) / 2.0f));
  gtk_snapshot_append_layout (snapshot, section, &ink);
  gtk_snapshot_restore (snapshot);
}
