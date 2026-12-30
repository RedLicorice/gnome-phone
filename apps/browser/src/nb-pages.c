/* nb-pages: the pages a tab opens over its browser page (spec/jelly.md §1): History (§6), Favorites (§7.1), Downloads
 * (§14: in place of DocumentsUI) and Desktop shortcuts (§7.5). Each is a page of libneo's, a card of rows under its
 * title, pushed on the tab's navigator; its Back closes it. */
#include "nb.h"
#include "nb-widgets.h"

#include <math.h>
#include <neo.h>
#include <spongy-gtk.h>
#include <string.h>

#define DELETE_MARGIN          20          /* a row's side */

/* ==== the frame shared by every page ============================================================================= */

typedef struct {
  NbTab     *t;
  GtkWidget *page, *list, *empty;
} Frame;

static void
on_back (GtkWidget *button, Frame *f)
{
  nb_tab_pop_page (f->t);
}

/* a page: `list`, and `icon` over `text` in its place while there is nothing */
static Frame *
frame_new (NbTab *t, const char *title, GtkWidget *list, const char *icon, const char *text)
{
  Frame *f = g_new0 (Frame, 1);
  GtkWidget *content;

  f->t = t;
  f->page = neo_page_new (title, G_CALLBACK (on_back), f, &content);
  g_object_set_data_full (G_OBJECT (f->page), "nb-frame", f, g_free);
  f->list = list;
  f->empty = neo_empty_new (icon, text, NULL, NULL, NULL);
  gtk_box_append (GTK_BOX (content), f->list);
  gtk_box_append (GTK_BOX (content), f->empty);
  return f;
}

static void
frame_set_empty (Frame *f, gboolean empty)
{
  gtk_widget_set_visible (f->list, !empty);
  gtk_widget_set_visible (f->empty, empty);
}

/* a button at the end of the page's bar */
static GtkWidget *
frame_add_action (Frame *f, const char *icon, const char *name)
{
  GtkWidget *button = neo_icon_button_new (icon);

  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
  gtk_box_append (GTK_BOX (neo_page_get_header (f->page)), button);
  return button;
}

/* ==== History (§6) ================================================================================================ */

typedef struct _History History;

/* a row the finger can swipe away to the left (ItemTouchHelper + HistoryCallBack): the alarm colour opens behind it with
 * the bin at its end; let go past half the width (or flung left faster than 120 dp/s) it leaves,
 * else it settles back; once gone the gap closes over 250 ms, still red (HistoryAnimationDecorator) */

#define NB_TYPE_SWIPE_ROW (nb_swipe_row_get_type ())
G_DECLARE_FINAL_TYPE (NbSwipeRow, nb_swipe_row, NB, SWIPE_ROW, GtkWidget)

#define SWIPE_SLOP        8          /* ViewConfiguration's touch slop */
#define SWIPE_ESCAPE      120        /* ItemTouchHelper's swipe escape velocity, dp/s */
#define SWIPE_MS          250        /* DEFAULT_SWIPE_ANIMATION_DURATION */
#define MOVE_MS           250        /* DefaultItemAnimator's move duration */

typedef enum { ANIM_NONE, ANIM_SETTLE, ANIM_OUT, ANIM_COLLAPSE } SwipeAnim;

struct _NbSwipeRow {
  GtkWidget  parent;
  GtkWidget *child;
  History   *history;
  char      *url, *title;
  double     time;
  double     dx, from_dx, shrink;   /* shrink: 1 = full height, 0 = closed */
  gboolean   dragging, gone;
  SwipeAnim  kind;
  NeoAnim   *anim;
  double     start_x, last_x, vx;
  gint64     last_us;
};

G_DEFINE_FINAL_TYPE (NbSwipeRow, nb_swipe_row, GTK_TYPE_WIDGET)

struct _History {
  Frame     *f;
  NbTab     *t;
  GPtrArray *pending;        /* NbEntry copies not built into rows yet */
  guint      next, build_id;
  NbSwipeRow *last_deleted;
};

static void
nb_swipe_row_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                      int *minimum_baseline, int *natural_baseline)
{
  NbSwipeRow *self = NB_SWIPE_ROW (widget);

  gtk_widget_measure (self->child, orientation, for_size, minimum, natural, NULL, NULL);
  if (orientation == GTK_ORIENTATION_VERTICAL) {
    *minimum = (int) ceil (*minimum * self->shrink);
    *natural = (int) ceil (*natural * self->shrink);
  }
}

static void
nb_swipe_row_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  NbSwipeRow *self = NB_SWIPE_ROW (widget);
  int h;

  gtk_widget_measure (self->child, GTK_ORIENTATION_VERTICAL, width, NULL, &h, NULL, NULL);
  gtk_widget_allocate (self->child, width, MAX (h, height), -1,
                       gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (self->dx, 0)));
}

static void
nb_swipe_row_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  NbSwipeRow *self = NB_SWIPE_ROW (widget);
  double w = gtk_widget_get_width (widget), h = gtk_widget_get_height (widget);
  GdkRGBA red = neo_color (NEO_ERROR);

  if (self->gone) {
    gtk_snapshot_append_color (snapshot, &red, &GRAPHENE_RECT_INIT (0, 0, w, h));
    return;
  }
  if (self->dx < 0) {
    GdkRGBA ink = neo_color (NEO_WHITE);
    gtk_snapshot_append_color (snapshot, &red, &GRAPHENE_RECT_INIT (w + self->dx, 0, -self->dx, h));
    neo_snapshot_icon (snapshot, widget, "jelly-delete-symbolic", w - DELETE_MARGIN - 24, (h - 24) / 2, 24, &ink);
  }
  gtk_widget_snapshot_child (widget, self->child, snapshot);
}

static void history_row_deleted (History *h, NbSwipeRow *row);

static void
on_swipe_anim (NeoAnim *anim, double value, gpointer data)
{
  NbSwipeRow *self = data;
  double w = gtk_widget_get_width (GTK_WIDGET (self));

  switch (self->kind) {
  case ANIM_SETTLE:
    self->dx = self->from_dx * (1 - value);
    break;
  case ANIM_OUT:
    self->dx = self->from_dx + (-w - self->from_dx) * value;
    break;
  case ANIM_COLLAPSE:
    self->shrink = 1 - value;
    break;
  case ANIM_NONE:
    return;
  }
  gtk_widget_queue_allocate (GTK_WIDGET (self));
  gtk_widget_queue_draw (GTK_WIDGET (self));
  if (neo_anim_is_running (anim))
    return;
  SwipeAnim done = self->kind;
  self->kind = ANIM_NONE;
  if (done == ANIM_OUT) {
    /* onSwiped: the entry goes, the gap closes */
    self->gone = TRUE;
    history_row_deleted (self->history, self);
    self->kind = ANIM_COLLAPSE;
    neo_anim_start (self->anim, 0, 1, MOVE_MS, 0, SPONGY_ACCELERATE_DECELERATE);
  } else if (done == ANIM_COLLAPSE) {
    gtk_widget_set_visible (GTK_WIDGET (self), FALSE);
  }
}

static void
swipe_track (NbSwipeRow *self, double x)
{
  gint64 now = g_get_monotonic_time ();
  double dt = (now - self->last_us) / 1e6;

  if (self->last_us && dt > 0.001)
    self->vx = 0.6 * self->vx + 0.4 * (x - self->last_x) / dt;
  self->last_x = x;
  self->last_us = now;
}

static void
on_drag_begin (GtkGestureDrag *drag, double x, double y, NbSwipeRow *self)
{
  if (self->gone || self->kind == ANIM_OUT || self->kind == ANIM_COLLAPSE) {
    gtk_gesture_set_state (GTK_GESTURE (drag), GTK_EVENT_SEQUENCE_DENIED);
    return;
  }
  neo_anim_stop (self->anim);
  self->kind = ANIM_NONE;
  self->start_x = self->dx;
  self->dragging = FALSE;
  self->vx = 0;
  self->last_us = 0;
  swipe_track (self, x);
}

static void
on_drag_update (GtkGestureDrag *drag, double ox, double oy, NbSwipeRow *self)
{
  double x, y;

  gtk_gesture_drag_get_start_point (drag, &x, &y);
  swipe_track (self, x + ox);
  if (!self->dragging) {
    /* a horizontal move past the slop takes the touch from the list's scrolling and the row's tap */
    if (fabs (ox) < SWIPE_SLOP || fabs (ox) < fabs (oy))
      return;
    self->dragging = TRUE;
    gtk_gesture_set_state (GTK_GESTURE (drag), GTK_EVENT_SEQUENCE_CLAIMED);
  }
  /* SimpleCallback (0, LEFT): only to the left */
  self->dx = MIN (0, self->start_x + ox);
  gtk_widget_queue_allocate (GTK_WIDGET (self));
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
on_drag_end (GtkGestureDrag *drag, double ox, double oy, NbSwipeRow *self)
{
  if (!self->dragging)
    return;
  self->dragging = FALSE;
  double w = gtk_widget_get_width (GTK_WIDGET (self));
  gboolean out = self->dx < -w / 2 || (self->vx <= -SWIPE_ESCAPE && self->dx < 0);
  self->from_dx = self->dx;
  self->kind = out ? ANIM_OUT : ANIM_SETTLE;
  neo_anim_start (self->anim, 0, 1, SWIPE_MS, 0, SPONGY_FAST_OUT_SLOW_IN);
}

static void
on_drag_cancel (GtkGesture *gesture, GdkEventSequence *seq, NbSwipeRow *self)
{
  if (!self->dragging)
    return;
  self->dragging = FALSE;
  self->from_dx = self->dx;
  self->kind = ANIM_SETTLE;
  neo_anim_start (self->anim, 0, 1, SWIPE_MS, 0, SPONGY_FAST_OUT_SLOW_IN);
}

static void
nb_swipe_row_dispose (GObject *object)
{
  NbSwipeRow *self = NB_SWIPE_ROW (object);

  g_clear_pointer (&self->anim, neo_anim_free);
  g_clear_pointer (&self->child, gtk_widget_unparent);
  G_OBJECT_CLASS (nb_swipe_row_parent_class)->dispose (object);
}

static void
nb_swipe_row_finalize (GObject *object)
{
  NbSwipeRow *self = NB_SWIPE_ROW (object);

  g_free (self->url);
  g_free (self->title);
  G_OBJECT_CLASS (nb_swipe_row_parent_class)->finalize (object);
}

static void
nb_swipe_row_class_init (NbSwipeRowClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = nb_swipe_row_dispose;
  G_OBJECT_CLASS (klass)->finalize = nb_swipe_row_finalize;
  widget_class->measure = nb_swipe_row_measure;
  widget_class->size_allocate = nb_swipe_row_size_allocate;
  widget_class->snapshot = nb_swipe_row_snapshot;
  gtk_widget_class_set_css_name (widget_class, "nb-swipe-row");
}

static void
nb_swipe_row_init (NbSwipeRow *self)
{
  self->shrink = 1;
  gtk_widget_set_overflow (GTK_WIDGET (self), GTK_OVERFLOW_HIDDEN);
  self->anim = neo_anim_new (GTK_WIDGET (self), on_swipe_anim, self);
  GtkGesture *drag = gtk_gesture_drag_new ();
  gtk_gesture_single_set_touch_only (GTK_GESTURE_SINGLE (drag), FALSE);
  g_signal_connect (drag, "drag-begin", G_CALLBACK (on_drag_begin), self);
  g_signal_connect (drag, "drag-update", G_CALLBACK (on_drag_update), self);
  g_signal_connect (drag, "drag-end", G_CALLBACK (on_drag_end), self);
  g_signal_connect (drag, "cancel", G_CALLBACK (on_drag_cancel), self);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (drag));
}

/* "Sat Nov 7 2026, 04:41": short enough for a row */
static char *
history_date (double time)
{
  g_autoptr (GDateTime) dt = g_date_time_new_from_unix_local ((gint64) time);
  /* xgettext:no-c-format */
  return dt ? g_date_time_format (dt, _ ("%a %b %-d %Y, %H:%M")) : g_strdup ("");
}

/* HistoryAdapter: an empty title shows the URL's third '/' piece, the host */
static char *
history_title (const char *url, const char *title)
{
  if (title && *title)
    return g_strdup (title);
  g_auto (GStrv) parts = g_strsplit (url, "/", 4);
  return g_strdup (g_strv_length (parts) > 2 ? parts[2] : url);
}

static void
on_history_row (GtkWidget *pressable, NbSwipeRow *row)
{
  /* a row opens its page in a new tab (an Intent to MainActivity: a new document) */
  nb_open_tab (row->url, FALSE, NULL, NULL);
}

static GtkWidget *
history_row_new (History *h, const NbEntry *e)
{
  NbSwipeRow *row = g_object_new (NB_TYPE_SWIPE_ROW, NULL);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 18), *lines = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  g_autofree char *title = history_title (e->url, e->title);
  g_autofree char *date = history_date (e->time);

  row->history = h;
  row->url = g_strdup (e->url);
  row->title = g_strdup (e->title);
  row->time = e->time;
  gtk_widget_add_css_class (GTK_WIDGET (row), "neo-li");
  gtk_widget_add_css_class (box, "neo-row");
  gtk_box_append (GTK_BOX (box), nb_face_new (e->url));
  gtk_widget_set_valign (lines, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (lines), nb_label (title, "neo-row-title"));
  gtk_box_append (GTK_BOX (lines), nb_label (date, "neo-row-sub"));
  gtk_box_append (GTK_BOX (box), lines);
  GtkWidget *pressable = neo_pressable_new (box);
  g_signal_connect (pressable, "clicked", G_CALLBACK (on_history_row), row);
  row->child = pressable;
  gtk_widget_set_parent (pressable, GTK_WIDGET (row));
  return GTK_WIDGET (row);
}

static guint
visible_rows (History *h)
{
  guint n = 0;
  for (GtkWidget *c = gtk_widget_get_first_child (h->f->list); c; c = gtk_widget_get_next_sibling (c))
    n += gtk_widget_get_visible (c) && !NB_SWIPE_ROW (c)->gone;
  return n + (h->pending ? h->pending->len - h->next : 0);
}

/* the deleted entry the snackbar's Undo puts back. One at a time: a newer deletion (here or in another tab's
 * History) keeps the older for good, and an older snackbar's Undo then does nothing */
static struct {
  guint    serial;
  NbEntry *entry;
  guint    index;
  GWeakRef row;
} undo;

static void
on_undo (gpointer data)
{
  if (GPOINTER_TO_UINT (data) != undo.serial || !undo.entry)
    return;
  /* model.insert (entry): back where it was */
  nb_store_put_history (nb->store, MIN (undo.index, nb->store->history->len), g_steal_pointer (&undo.entry));
  g_autoptr (NbSwipeRow) row = g_weak_ref_get (&undo.row);
  if (!row || !row->history)
    return;
  neo_anim_stop (row->anim);
  row->kind = ANIM_NONE;
  row->gone = FALSE;
  row->dx = 0;
  row->shrink = 1;
  gtk_widget_set_visible (GTK_WIDGET (row), TRUE);
  gtk_widget_queue_resize (GTK_WIDGET (row));
  frame_set_empty (row->history->f, FALSE);
}

static void
history_row_deleted (History *h, NbSwipeRow *row)
{
  /* model.delete (id), and the snackbar: "Entry deleted" with Undo, LENGTH_LONG */
  for (guint i = 0; i < nb->store->history->len; i++) {
    NbEntry *e = nb->store->history->pdata[i];
    if (!g_strcmp0 (e->url, row->url)) {
      g_clear_pointer (&undo.entry, nb_entry_free);
      undo.entry = nb_store_take_history (nb->store, i);
      undo.index = i;
      g_weak_ref_set (&undo.row, row);
      undo.serial++;
      nb_tab_snackbar (h->t, _ ("Entry deleted"), _ ("Undo"), on_undo, GUINT_TO_POINTER (undo.serial));
      break;
    }
  }
  if (!visible_rows (h))
    frame_set_empty (h->f, TRUE);
}

static gboolean
build_rows (gpointer data)
{
  History *h = data;
  /* the first screenful at once, the rest in batches so a long history opens at once too */
  guint batch = h->next == 0 ? 30 : 100;

  for (guint n = 0; n < batch && h->next < h->pending->len; n++, h->next++)
    gtk_box_append (GTK_BOX (h->f->list), history_row_new (h, h->pending->pdata[h->next]));
  if (h->next < h->pending->len)
    return G_SOURCE_CONTINUE;
  h->build_id = 0;
  return G_SOURCE_REMOVE;
}

static void
history_free (gpointer data)
{
  History *h = data;

  g_clear_handle_id (&h->build_id, g_source_remove);
  g_clear_pointer (&h->pending, g_ptr_array_unref);
  /* a row Undo finds must not reach back into a page that is gone */
  for (GtkWidget *c = gtk_widget_get_first_child (h->f->list); c; c = gtk_widget_get_next_sibling (c))
    NB_SWIPE_ROW (c)->history = NULL;
  g_free (h);
}

static void
on_clear_response (NeoDialog *d, int response, History *h)
{
  GtkWidget *c;

  if (response != NEO_RESPONSE_OK)
    return;
  nb_store_clear_history (nb->store);
  g_clear_handle_id (&h->build_id, g_source_remove);
  h->next = h->pending->len;
  while ((c = gtk_widget_get_first_child (h->f->list)))
    gtk_box_remove (GTK_BOX (h->f->list), c);
  frame_set_empty (h->f, TRUE);
}

static void
on_clear_history (GtkWidget *button, History *h)
{
  NeoDialog *d = neo_dialog_new (_ ("Clear history?"));

  neo_dialog_add_button (d, _ ("Cancel"), NEO_RESPONSE_CANCEL);
  neo_dialog_add_button (d, _ ("Clear"), NEO_RESPONSE_OK);
  g_signal_connect (d, "response", G_CALLBACK (on_clear_response), h);
  neo_dialog_present (d, h->t->win);
}

static void
entry_copy_free (gpointer data)
{
  NbEntry *e = data;
  g_free (e->url);
  g_free (e->title);
  g_free (e);
}

GtkWidget *
nb_history_page_new (NbTab *t)
{
  History *h = g_new0 (History, 1);
  GtkWidget *list = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);

  h->t = t;
  gtk_widget_add_css_class (list, "neo-list");
  gtk_widget_set_overflow (list, GTK_OVERFLOW_HIDDEN);
  h->f = frame_new (t, _ ("History"), list, "jelly-history-symbolic", _ ("No history"));
  g_signal_connect (frame_add_action (h->f, "jelly-delete-symbolic", _ ("Clear history")), "clicked",
                    G_CALLBACK (on_clear_history), h);
  g_object_set_data_full (G_OBJECT (h->f->page), "nb-history", h, history_free);

  /* the rows are copies: another tab may change the store while this page shows it */
  h->pending = g_ptr_array_new_with_free_func (entry_copy_free);
  for (guint i = 0; i < nb->store->history->len; i++) {
    NbEntry *e = nb->store->history->pdata[i], *c = g_new0 (NbEntry, 1);
    c->url = g_strdup (e->url);
    c->title = g_strdup (e->title);
    c->time = e->time;
    g_ptr_array_add (h->pending, c);
  }
  frame_set_empty (h->f, h->pending->len == 0);
  if (build_rows (h))
    h->build_id = g_idle_add_full (G_PRIORITY_LOW, build_rows, h, NULL);
  return h->f->page;
}

/* ==== Favorites (§7.1) ============================================================================================ */

typedef struct {
  Frame *f;
  NbTab *t;
} Favorites;

typedef struct {
  Favorites *fav;
  char      *url;
  GtkWidget *title_entry, *url_entry;
} FavEdit;

static void favorites_fill (Favorites *fav);

static void
fav_edit_free (gpointer data)
{
  FavEdit *e = data;
  g_free (e->url);
  g_free (e);
}

static gboolean
fav_url_is_bad (FavEdit *e)
{
  return !strstr (gtk_editable_get_text (GTK_EDITABLE (e->url_entry)), "http");
}

/* the URL field's TextWatcher: in the alarm colour while there is no "http" in it */
static void
on_fav_url_changed (GtkEditable *editable, FavEdit *e)
{
  if (fav_url_is_bad (e))
    gtk_widget_add_css_class (e->url_entry, "neo-danger");
  else
    gtk_widget_remove_css_class (e->url_entry, "neo-danger");
}

/* Jelly saves whatever is there; a favourite that cannot open is kept from being made instead: the dialog stays, and
 * why is a popup (§14) */
static gboolean
accept_fav (NeoDialog *d, int response, gpointer data)
{
  FavEdit *e = data;

  if (response != NEO_RESPONSE_OK || !fav_url_is_bad (e))
    return TRUE;
  neo_dialog_alert (e->url_entry, _ ("Insert a valid URL"), NULL);
  return FALSE;
}

static void
on_fav_edit_response (NeoDialog *d, int response, FavEdit *e)
{
  if (response == NEO_RESPONSE_OK)
    nb_store_edit_favorite (nb->store, e->url, gtk_editable_get_text (GTK_EDITABLE (e->url_entry)),
                            gtk_editable_get_text (GTK_EDITABLE (e->title_entry)));
  else if (response == NB_RESPONSE_NEUTRAL)
    nb_store_remove_favorite (nb->store, e->url);
  else
    return;
  favorites_fill (e->fav);
}

static void
on_fav_long_press (GtkGestureLongPress *press, double x, double y, Favorites *fav)
{
  GtkWidget *row = gtk_event_controller_get_widget (GTK_EVENT_CONTROLLER (press));
  FavEdit *e = g_new0 (FavEdit, 1);
  NeoDialog *d = neo_dialog_new (_ ("Edit favorite"));
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 14);

  gtk_gesture_set_state (GTK_GESTURE (press), GTK_EVENT_SEQUENCE_CLAIMED);
  e->fav = fav;
  e->url = g_strdup (g_object_get_data (G_OBJECT (row), "nb-url"));
  gtk_box_append (GTK_BOX (box), nb_field_new (_ ("Title"), g_object_get_data (G_OBJECT (row), "nb-title"), FALSE,
                                               &e->title_entry));
  gtk_box_append (GTK_BOX (box), nb_field_new (_ ("URL"), e->url, FALSE, &e->url_entry));
  gtk_text_set_input_purpose (GTK_TEXT (e->url_entry), GTK_INPUT_PURPOSE_URL);
  g_signal_connect (e->url_entry, "changed", G_CALLBACK (on_fav_url_changed), e);
  neo_dialog_set_content (d, box);
  neo_dialog_add_button (d, _ ("Delete"), NB_RESPONSE_NEUTRAL);
  neo_dialog_add_button (d, _ ("Cancel"), NEO_RESPONSE_CANCEL);
  neo_dialog_add_button (d, _ ("Save"), NEO_RESPONSE_OK);
  neo_dialog_set_accept (d, accept_fav, e);
  g_object_set_data_full (G_OBJECT (d), "nb-data", e, fav_edit_free);
  g_signal_connect (d, "response", G_CALLBACK (on_fav_edit_response), e);
  neo_dialog_present (d, fav->t->win);
}

static void
on_fav_row (GtkWidget *row, gpointer data)
{
  nb_open_tab (g_object_get_data (G_OBJECT (row), "nb-url"), FALSE, NULL, NULL);
}

static void
favorites_fill (Favorites *fav)
{
  gtk_list_box_remove_all (GTK_LIST_BOX (fav->f->list));
  for (guint i = 0; i < nb->store->bookmarks->len; i++) {
    const NbEntry *e = nb->store->bookmarks->pdata[i];
    g_autofree char *host = nb_host (e->url);
    GtkWidget *row = neo_row_new (fav->f->list, NULL, NULL, e->title && *e->title ? e->title : e->url, host);
    GtkGesture *press = gtk_gesture_long_press_new ();

    neo_row_set_leading (row, nb_face_new (e->url));
    g_object_set_data_full (G_OBJECT (row), "nb-url", g_strdup (e->url), g_free);
    g_object_set_data_full (G_OBJECT (row), "nb-title", g_strdup (e->title), g_free);
    neo_row_on_activate (row, on_fav_row, NULL);
    g_signal_connect (press, "pressed", G_CALLBACK (on_fav_long_press), fav);
    gtk_widget_add_controller (row, GTK_EVENT_CONTROLLER (press));
  }
  frame_set_empty (fav->f, nb->store->bookmarks->len == 0);
}

GtkWidget *
nb_favorites_page_new (NbTab *t)
{
  Favorites *fav = g_new0 (Favorites, 1);

  fav->t = t;
  fav->f = frame_new (t, _ ("Favorites"), neo_group_new (NULL, NULL), "jelly-favorite-symbolic", _ ("No favorites"));
  g_object_set_data_full (G_OBJECT (fav->f->page), "nb-favorites", fav, g_free);
  favorites_fill (fav);
  return fav->f->page;
}

/* ==== Downloads (§14): DocumentsUI's Downloads root, as still:downloads lists it ==================================== */

typedef struct {
  Frame     *f;
  NbTab     *t;
  guint      refresh_id;
} Downloads;

/* Formatter.formatFileSize: SI units, two decimals under 100 */
static char *
format_size (guint64 bytes)
{
  static const char *const units[] = { "B", "kB", "MB", "GB", "TB" };
  double v = bytes;
  int u = 0;
  while (v > 900 && u < 4) {
    v /= 1000;
    u++;
  }
  if (u == 0)
    return g_strdup_printf ("%" G_GUINT64_FORMAT " B", bytes);
  return g_strdup_printf (v < 100 ? "%.2f %s" : "%.0f %s", v, units[u]);
}

/* DateUtils as DocumentsUI uses it: the time today, "Nov 4" this year, else with the year */
static char *
format_day (gint64 time)
{
  g_autoptr (GDateTime) dt = g_date_time_new_from_unix_local (time);
  g_autoptr (GDateTime) now = g_date_time_new_now_local ();
  if (!dt)
    return g_strdup ("");
  if (g_date_time_get_year (dt) == g_date_time_get_year (now) &&
      g_date_time_get_day_of_year (dt) == g_date_time_get_day_of_year (now))
    return g_date_time_format (dt, "%H:%M");
  if (g_date_time_get_year (dt) == g_date_time_get_year (now))
    /* xgettext:no-c-format */
    return g_date_time_format (dt, _ ("%b %-d"));
  /* xgettext:no-c-format */
  return g_date_time_format (dt, _ ("%b %-d, %Y"));
}

static void
on_download_row (GtkWidget *row, gpointer data)
{
  NbTab *t = data;
  g_autoptr (GFile) file = g_file_new_for_path (g_object_get_data (G_OBJECT (row), "nb-path"));
  g_autoptr (GtkFileLauncher) launcher = gtk_file_launcher_new (file);

  gtk_file_launcher_launch (launcher, GTK_WINDOW (t->win), NULL, NULL, NULL);
}

/* the badge's tint, as in Files */
static const char *
type_tint (const char *mime)
{
  static const struct { const char *start, *tint; } tints[] = {
    { "image/", "pink" }, { "audio/", "purple" }, { "video/", "red" }, { "text/", "blue" },
    { "application/pdf", "red" }, { "application/zip", "orange" }, { "application/x-tar", "orange" },
  };

  for (guint i = 0; mime && i < G_N_ELEMENTS (tints); i++)
    if (g_str_has_prefix (mime, tints[i].start))
      return tints[i].tint;
  return "grey";
}

static void
download_row (Downloads *dl, NbDownload *e)
{
  g_autofree char *type = e->mime ? g_content_type_from_mime_type (e->mime) : NULL;
  g_autofree char *sub = NULL;
  GtkWidget *row;

  if (!type && e->mime)
    type = g_strdup (e->mime);
  if (e->failed) {
    sub = g_strdup (_ ("Download failed"));
  } else if (!e->done && e->d) {
    sub = g_strdup_printf (_ ("Downloading… %d%%"), (int) round (webkit_download_get_estimated_progress (e->d) * 100));
  } else {
    g_autofree char *day = format_day (e->time);
    g_autofree char *size = format_size (e->size);
    g_autofree char *desc = type ? g_content_type_get_description (type) : g_strdup (_ ("File"));
    sub = g_strdup_printf ("%s, %s, %s", day, size, desc);
  }
  row = neo_row_new (dl->f->list, "jelly-file-download-symbolic", type_tint (e->mime), e->name ? e->name : "", sub);
  if (type) {
    g_autoptr (GIcon) icon = g_content_type_get_symbolic_icon (type);
    gtk_image_set_from_gicon (GTK_IMAGE (neo_row_get_badge (row)), icon);
    gtk_widget_add_css_class (neo_row_get_badge (row), "nb-type");
  }
  if (e->done && !e->failed && e->path) {
    g_object_set_data_full (G_OBJECT (row), "nb-path", g_strdup (e->path), g_free);
    neo_row_on_activate (row, on_download_row, dl->t);
  }
}

static void
downloads_fill (Downloads *dl)
{
  gtk_list_box_remove_all (GTK_LIST_BOX (dl->f->list));
  for (guint i = 0; i < nb->downloads->len; i++)
    download_row (dl, nb->downloads->pdata[i]);
  frame_set_empty (dl->f, nb->downloads->len == 0);
}

static gboolean
on_refresh_due (gpointer data)
{
  Downloads *dl = data;
  dl->refresh_id = 0;
  downloads_fill (dl);
  return G_SOURCE_REMOVE;
}

void
nb_downloads_page_refresh (GtkWidget *page)
{
  Downloads *dl = g_object_get_data (G_OBJECT (page), "nb-downloads");
  /* progress comes many times a second: the list is redrawn four times a second at most */
  if (dl && !dl->refresh_id)
    dl->refresh_id = g_timeout_add (250, on_refresh_due, dl);
}

static void
downloads_free (gpointer data)
{
  Downloads *dl = data;
  g_clear_handle_id (&dl->refresh_id, g_source_remove);
  if (dl->t->downloads_page == dl->f->page)
    dl->t->downloads_page = NULL;
  g_free (dl);
}

GtkWidget *
nb_downloads_page_new (NbTab *t)
{
  Downloads *dl = g_new0 (Downloads, 1);

  dl->t = t;
  dl->f = frame_new (t, _ ("Downloads"), neo_group_new (NULL, NULL), "jelly-file-download-symbolic",
                     _ ("No downloads"));
  g_object_set_data_full (G_OBJECT (dl->f->page), "nb-downloads", dl, downloads_free);
  nb_scan_downloads ();
  downloads_fill (dl);
  t->downloads_page = dl->f->page;
  return dl->f->page;
}

/* ==== Desktop shortcuts (§7.5) ==================================================================================== */

typedef struct {
  Frame      *f;
  NbTab      *t;
  GHashTable *selected;     /* shortcut ids */
  GPtrArray  *shortcuts;    /* NbShortcut */
} Shortcuts;

static void
shortcuts_free (gpointer data)
{
  Shortcuts *s = data;
  g_hash_table_unref (s->selected);
  g_ptr_array_unref (s->shortcuts);
  g_free (s);
}

static void
on_shortcut_switch (GtkSwitch *sw, GParamSpec *pspec, Shortcuts *s)
{
  const char *id = g_object_get_data (G_OBJECT (sw), "nb-id");

  if (gtk_switch_get_active (sw))
    g_hash_table_add (s->selected, g_strdup (id));
  else
    g_hash_table_remove (s->selected, id);
}

static void
on_shortcuts_save (GtkWidget *button, Shortcuts *s)
{
  /* save (): only ids that still exist, then finish () */
  g_autoptr (GPtrArray) ids = g_ptr_array_new ();
  for (guint i = 0; i < s->shortcuts->len; i++) {
    NbShortcut *sc = s->shortcuts->pdata[i];
    if (g_hash_table_contains (s->selected, sc->id))
      g_ptr_array_add (ids, sc->id);
  }
  g_ptr_array_add (ids, NULL);
  nb_store_set_strv (nb->store, "desktopShortcuts", (const char *const *) ids->pdata);
  nb_tab_pop_page (s->t);
}

static int
shortcut_cmp (gconstpointer a, gconstpointer b)
{
  const NbShortcut *x = *(NbShortcut **) a, *y = *(NbShortcut **) b;
  return g_utf8_collate (x->name, y->name);
}

GtkWidget *
nb_desktop_shortcuts_page_new (NbTab *t)
{
  Shortcuts *s = g_new0 (Shortcuts, 1);

  s->t = t;
  s->f = frame_new (t, _ ("Desktop shortcuts"), neo_group_new (NULL, NULL), "jelly-apps-symbolic", _ ("No shortcuts"));
  g_object_set_data_full (G_OBJECT (s->f->page), "nb-shortcuts", s, shortcuts_free);
  s->shortcuts = nb_list_shortcuts ();
  g_ptr_array_sort (s->shortcuts, shortcut_cmp);
  s->selected = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  g_auto (GStrv) saved = nb_store_get_strv (nb->store, "desktopShortcuts");
  for (guint i = 0; saved && saved[i]; i++)
    g_hash_table_add (s->selected, g_strdup (saved[i]));
  for (guint i = 0; i < s->shortcuts->len; i++) {
    NbShortcut *sc = s->shortcuts->pdata[i];
    GtkWidget *sw = neo_row_new_switch (s->f->list, sc->name, NULL, g_hash_table_contains (s->selected, sc->id), NULL);

    g_object_set_data (G_OBJECT (sw), "nb-id", sc->id);
    g_signal_connect (sw, "notify::active", G_CALLBACK (on_shortcut_switch), s);
  }
  frame_set_empty (s->f, s->shortcuts->len == 0);
  if (s->shortcuts->len)
    g_signal_connect (frame_add_action (s->f, "jelly-check-symbolic", _ ("Save")), "clicked",
                      G_CALLBACK (on_shortcuts_save), s);
  return s->f->page;
}
