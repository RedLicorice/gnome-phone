/* NeoMenu: see neo-menu.h. The motion is the framework's popup_window_enter / _exit transitions: the card's clip grows
 * down from its top while it fades in. */
#include "neo-menu.h"
#include "neo-anim.h"
#include "neo-pressable.h"
#include "neo-style.h"

#include <spongy-gtk.h>

#define MIN_WIDTH       196     /* abc_popup_menu_item_layout: minWidth 196 dip */
#define EDGE            8       /* it stays this far from the window's edges */
#define ENTER_MS        250     /* popup_window_enter: EpicenterTranslateClipReveal + fade */
#define EXIT_MS         150

typedef struct
{
  NeoMenuAction action;
  NeoMenuToggled toggled;
  gpointer data;
  GtkWidget *check;             /* a check row's mark */
} Row;

struct _NeoMenu
{
  GtkWidget parent;
  GtkWidget *card, *list;       /* the card, and its rows in a scroll view */
  GtkWidget *icons;             /* the line of icon buttons over the rows, once there is one */
  NeoMenuPlace place;
  gboolean match_anchor;
  graphene_rect_t anchor_bounds;
  NeoAnim *anim;
  double shown;                 /* 0 … 1 */
  gboolean closing;
  GtkWidget *focus;             /* what had the focus before it, weak: gets it back */
};

G_DEFINE_FINAL_TYPE (NeoMenu, neo_menu, GTK_TYPE_WIDGET)

static void
neo_menu_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                  int *minimum_baseline, int *natural_baseline)
{
  *minimum = *natural = 0;      /* it covers the window it is in, to see the taps outside the card */
}

static void
neo_menu_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  NeoMenu *self = NEO_MENU (widget);
  const graphene_rect_t *a = &self->anchor_bounds;
  int min, nat, w, h, least = self->match_anchor ? MAX (MIN_WIDTH, (int) a->size.width) : MIN_WIDTH;
  double x, y;

  gtk_widget_measure (self->list, GTK_ORIENTATION_HORIZONTAL, -1, &min, &nat, NULL, NULL);
  w = MIN (MAX (nat + 2, least), width - 2 * EDGE);           /* the card's stroke on both sides */
  gtk_widget_measure (self->list, GTK_ORIENTATION_VERTICAL, w, &min, &nat, NULL, NULL);
  gtk_widget_measure (self->card, GTK_ORIENTATION_VERTICAL, w, &min, &h, NULL, NULL);
  h = MIN (MAX (nat + 18, min), height - 2 * EDGE);           /* the card's padding and stroke (.neo-menu) */
  x = self->place == NEO_MENU_END ? a->origin.x + a->size.width - w : a->origin.x;
  y = a->origin.y;
  if (self->place == NEO_MENU_BELOW)
    {
      /* under the anchor; with no room there, over it (PopupWindow.findDropDownPosition) */
      y += a->size.height;
      if (y + h > height - EDGE && a->origin.y - h >= EDGE)
        y = a->origin.y - h;
    }
  x = CLAMP (x, EDGE, width - EDGE - w);
  y = CLAMP (y, EDGE, MAX (EDGE, height - EDGE - h));
  gtk_widget_allocate (self->card, w, h, -1, gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (x, y)));
}

static void
neo_menu_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  NeoMenu *self = NEO_MENU (widget);
  graphene_rect_t card;
  double reveal = self->closing ? 1 : spongy_curve (SPONGY_FAST_OUT_SLOW_IN, self->shown);

  if (!gtk_widget_compute_bounds (self->card, widget, &card))
    return;
  gtk_snapshot_push_opacity (snapshot, self->closing ? self->shown : MIN (1, self->shown * 2));
  /* the clip reveal: from the top edge down */
  gtk_snapshot_push_clip (snapshot, &GRAPHENE_RECT_INIT (0, 0, gtk_widget_get_width (widget),
                                                         reveal >= 1 ? gtk_widget_get_height (widget)
                                                                     : card.origin.y + card.size.height * reveal));
  gtk_widget_snapshot_child (widget, self->card, snapshot);
  gtk_snapshot_pop (snapshot);
  gtk_snapshot_pop (snapshot);
}

static void
on_anim (NeoAnim *anim, double value, gpointer data)
{
  NeoMenu *self = data;

  self->shown = value;
  gtk_widget_queue_draw (GTK_WIDGET (self));
  if (self->closing && !neo_anim_is_running (anim))
    {
      GtkWidget *overlay = gtk_widget_get_parent (GTK_WIDGET (self));

      if (overlay)
        gtk_overlay_remove_overlay (GTK_OVERLAY (overlay), GTK_WIDGET (self));
    }
}

static void
dismiss (NeoMenu *self)
{
  if (self->closing)
    return;
  self->closing = TRUE;
  neo_focus_restore (GTK_WIDGET (self), &self->focus);
  neo_anim_start (self->anim, self->shown, 0, EXIT_MS, 0, SPONGY_LINEAR);
}

static void
on_row_clicked (GtkWidget *button, NeoMenu *self)
{
  Row row = *(Row *) g_object_get_data (G_OBJECT (button), "neo-menu-row");

  if (self->closing)
    return;
  if (row.check)
    {
      gboolean checked = gtk_widget_get_opacity (row.check) < 0.5;

      gtk_widget_set_opacity (row.check, checked);
      gtk_accessible_update_state (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_STATE_CHECKED, checked, -1);
      row.toggled (checked, row.data);
      return;
    }
  /* the menu goes, then the action runs: it may open a dialog over where the menu was */
  dismiss (self);
  row.action (row.data);
}

static void
on_pressed (GtkGestureClick *click, int n_press, double x, double y, NeoMenu *self)
{
  graphene_rect_t card;

  if (gtk_widget_compute_bounds (self->card, GTK_WIDGET (self), &card)
      && graphene_rect_contains_point (&card, &GRAPHENE_POINT_INIT (x, y)))
    return;
  /* a touch outside: the menu goes and the touch does nothing else */
  gtk_gesture_set_state (GTK_GESTURE (click), GTK_EVENT_SEQUENCE_CLAIMED);
  dismiss (self);
}

static gboolean
on_key (GtkEventControllerKey *keys, guint keyval, guint keycode, GdkModifierType state, NeoMenu *self)
{
  if (keyval != GDK_KEY_Escape && keyval != GDK_KEY_Back)
    return FALSE;
  dismiss (self);
  return TRUE;
}

static void
neo_menu_dispose (GObject *object)
{
  NeoMenu *self = NEO_MENU (object);

  g_clear_pointer (&self->anim, neo_anim_free);
  g_clear_weak_pointer (&self->focus);
  g_clear_pointer (&self->card, gtk_widget_unparent);
  G_OBJECT_CLASS (neo_menu_parent_class)->dispose (object);
}

static void
neo_menu_class_init (NeoMenuClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = neo_menu_dispose;
  widget_class->measure = neo_menu_measure;
  widget_class->size_allocate = neo_menu_size_allocate;
  widget_class->snapshot = neo_menu_snapshot;
  gtk_widget_class_set_css_name (widget_class, "neo-menu-layer");
  gtk_widget_class_set_accessible_role (widget_class, GTK_ACCESSIBLE_ROLE_MENU);
}

static void
neo_menu_init (NeoMenu *self)
{
  GtkGesture *click = gtk_gesture_click_new ();
  GtkEventController *keys = gtk_event_controller_key_new ();
  GtkWidget *scroll;

  self->list = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  scroll = spongy_scroll_view_new ();
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroll), self->list);
  gtk_widget_set_vexpand (scroll, TRUE);
  self->card = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_box_append (GTK_BOX (self->card), scroll);
  gtk_widget_add_css_class (self->card, "neo-menu");
  gtk_widget_set_overflow (self->card, GTK_OVERFLOW_HIDDEN);
  gtk_widget_set_parent (self->card, GTK_WIDGET (self));
  self->anim = neo_anim_new (GTK_WIDGET (self), on_anim, self);
  g_signal_connect (click, "pressed", G_CALLBACK (on_pressed), self);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (click));
  g_signal_connect (keys, "key-pressed", G_CALLBACK (on_key), self);
  gtk_widget_add_controller (GTK_WIDGET (self), keys);
}

NeoMenu *
neo_menu_new (void)
{
  return g_object_new (NEO_TYPE_MENU, NULL);
}

static GtkWidget *
row_label (const char *label)
{
  GtkWidget *text = gtk_label_new (label);

  gtk_label_set_xalign (GTK_LABEL (text), 0);
  gtk_label_set_ellipsize (GTK_LABEL (text), PANGO_ELLIPSIZE_END);
  gtk_label_set_max_width_chars (GTK_LABEL (text), 40);
  gtk_widget_set_hexpand (text, TRUE);
  return text;
}

static GtkWidget *
append_row (NeoMenu *self, const char *label, Row row)
{
  GtkWidget *line = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 16), *item = neo_pressable_new (line);

  gtk_box_append (GTK_BOX (line), row_label (label));
  if (row.toggled)
    {
      row.check = gtk_image_new_from_icon_name ("object-select-symbolic");
      gtk_widget_add_css_class (row.check, "neo-accent");
      gtk_box_append (GTK_BOX (line), row.check);
    }
  gtk_widget_add_css_class (item, "neo-menu-item");
  gtk_accessible_update_property (GTK_ACCESSIBLE (item), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
  gtk_widget_set_sensitive (item, row.action || row.toggled);
  neo_pressable_set_ripple (NEO_PRESSABLE (item), NEO_RIPPLE_BOUNDED, 0);
  g_object_set_data_full (G_OBJECT (item), "neo-menu-row", g_memdup2 (&row, sizeof row), g_free);
  g_signal_connect (item, "clicked", G_CALLBACK (on_row_clicked), self);
  gtk_box_append (GTK_BOX (self->list), item);
  return item;
}

GtkWidget *
neo_menu_append (NeoMenu *self, const char *label, NeoMenuAction action, gpointer data)
{
  return append_row (self, label, (Row) { .action = action, .data = data });
}

GtkWidget *
neo_menu_append_icon (NeoMenu *self, const char *icon, const char *name, NeoMenuAction action, gpointer data)
{
  GtkWidget *button = neo_icon_button_new (icon);
  Row row = { .action = action, .data = data };

  if (!self->icons)
    {
      self->icons = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
      gtk_box_set_homogeneous (GTK_BOX (self->icons), TRUE);
      gtk_widget_add_css_class (self->icons, "neo-menu-icons");
      gtk_box_prepend (GTK_BOX (self->list), self->icons);
    }
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
  gtk_widget_set_sensitive (button, action != NULL);
  g_object_set_data_full (G_OBJECT (button), "neo-menu-row", g_memdup2 (&row, sizeof row), g_free);
  g_signal_connect (button, "clicked", G_CALLBACK (on_row_clicked), self);
  gtk_box_append (GTK_BOX (self->icons), button);
  return button;
}

void
neo_menu_append_check (NeoMenu *self, const char *label, gboolean checked, NeoMenuToggled toggled, gpointer data)
{
  GtkWidget *item = append_row (self, label, (Row) { .toggled = toggled, .data = data });

  gtk_widget_set_opacity (((Row *) g_object_get_data (G_OBJECT (item), "neo-menu-row"))->check, checked);
  gtk_accessible_update_state (GTK_ACCESSIBLE (item), GTK_ACCESSIBLE_STATE_CHECKED, checked, -1);
}

void
neo_menu_set_header (NeoMenu *self, const char *header)
{
  GtkWidget *text = row_label (header);

  gtk_widget_add_css_class (text, "neo-menu-title");
  gtk_widget_add_css_class (text, "neo-row-sub");
  gtk_box_prepend (GTK_BOX (self->list), text);
}

void
neo_menu_set_match_anchor (NeoMenu *self, gboolean match)
{
  self->match_anchor = match;
}

static NeoMenu *
open_menu (GtkOverlay *overlay)
{
  for (GtkWidget *child = gtk_widget_get_last_child (GTK_WIDGET (overlay)); child;
       child = gtk_widget_get_prev_sibling (child))
    if (NEO_IS_MENU (child) && !NEO_MENU (child)->closing)
      return NEO_MENU (child);
  return NULL;
}

gboolean
neo_menu_dismiss (GtkWidget *widget)
{
  GtkOverlay *overlay = neo_window_get_overlay (widget);
  NeoMenu *menu = overlay ? open_menu (overlay) : NULL;

  if (menu)
    dismiss (menu);
  return menu != NULL;
}

static void
present (NeoMenu *self, GtkOverlay *overlay)
{
  NeoMenu *open = open_menu (overlay);

  if (open)
    dismiss (open);
  neo_focus_save (GTK_WIDGET (overlay), &self->focus);
  gtk_overlay_add_overlay (overlay, GTK_WIDGET (self));
  gtk_overlay_set_measure_overlay (overlay, GTK_WIDGET (self), FALSE);
  gtk_overlay_set_clip_overlay (overlay, GTK_WIDGET (self), TRUE);
  gtk_widget_set_focusable (GTK_WIDGET (self), TRUE);
  gtk_widget_grab_focus (GTK_WIDGET (self));
  neo_anim_start (self->anim, 0, 1, ENTER_MS, 0, SPONGY_LINEAR);
}

void
neo_menu_present (NeoMenu *self, GtkWidget *anchor, NeoMenuPlace place)
{
  GtkOverlay *overlay = neo_window_get_overlay (anchor);
  GtkWidget *root = GTK_WIDGET (overlay);

  g_return_if_fail (overlay != NULL);
  self->place = place;
  if (!gtk_widget_compute_bounds (anchor, root, &self->anchor_bounds))
    graphene_rect_init (&self->anchor_bounds, 0, 0, 0, 0);
  present (self, overlay);
}

void
neo_menu_present_at (NeoMenu *self, GtkWidget *widget, double x, double y)
{
  GtkOverlay *overlay = neo_window_get_overlay (widget);
  GtkWidget *root = GTK_WIDGET (overlay);
  graphene_point_t point;

  g_return_if_fail (overlay != NULL);
  self->place = NEO_MENU_START;
  if (!gtk_widget_compute_point (widget, root, &GRAPHENE_POINT_INIT (x, y), &point))
    point = GRAPHENE_POINT_INIT (0, 0);
  graphene_rect_init (&self->anchor_bounds, point.x, point.y, 0, 0);
  present (self, overlay);
}
