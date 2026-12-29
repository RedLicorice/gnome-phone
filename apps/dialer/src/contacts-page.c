/* The Contacts tab: see contacts-page.h. The rules are ContactsAdapter's and ContactsFragment's (the anchored header). */
#include "contacts-page.h"
#include "avatar.h"
#include "contacts-app.h"
#include "text.h"

#include <glib/gi18n.h>
#include <math.h>
#include <neo.h>
#include <spongy-gtk.h>

#define ROW_HEIGHT      56      /* contact_row_height */
#define LETTERS         44      /* the section letters' column, beside the card */
#define LIST_TOP        6       /* .neo-list's margin */
#define PAD_X           20      /* a row's own (.neo-row): the picture, 18 px, the name */
#define PHOTO           40
#define NAME_START      (PAD_X + PHOTO + 18)
#define NAME_END        20
#define FIRST_ROWS      20      /* rows made at once; the rest come in chunks while idle */
#define CHUNK_ROWS      40

#define THUMB_WIDTH     4       /* fast_scroller_scroll_bar */
#define THUMB_HEIGHT    32
#define THUMB_END       5       /* in the card's margin */
#define SCROLLER_MARGIN 8       /* the fast scroller's top and bottom margins */
#define TOUCH_WIDTH     20      /* fast_scroller_touch_target_width */
#define BUBBLE          88

#define BUBBLE_STYLE    ((TextStyle) { 44, 600 })
#define LETTER_STYLE    ((TextStyle) { 16, 700 })

/* ---- an entry: what a row needs of a contact, which outlives the model's next "changed" --------------------- */

typedef struct
{
  char *uid;
  char *name;
  char *section;                /* "A", "#", "…" */
  GBytes *photo;
} Entry;

static void
entry_free (Entry *entry)
{
  if (!entry)
    return;
  g_free (entry->uid);
  g_free (entry->name);
  g_free (entry->section);
  g_clear_pointer (&entry->photo, g_bytes_unref);
  g_free (entry);
}

/* the address-book index the way CP2 makes it for a Latin locale: a name's first letter without its accents, "#"
 * for a digit, and the underflow bucket "…" for anything else (a symbol, an emoji). ICU's AlphabeticIndex would
 * also fold some letters of other scripts together; the base letter is what it gives for these */
static char *
section_of (const char *name)
{
  gunichar c, base;
  g_autofree char *first = NULL, *decomposed = NULL;

  while (*name && g_unichar_isspace (g_utf8_get_char (name)))
    name = g_utf8_next_char (name);
  c = g_utf8_get_char (name);
  if (g_unichar_isdigit (c))
    return g_strdup ("#");
  if (!g_unichar_isalpha (c))
    return g_strdup ("…");
  first = g_ucs4_to_utf8 (&c, 1, NULL, NULL, NULL);
  decomposed = g_utf8_normalize (first, -1, G_NORMALIZE_NFD);
  base = g_unichar_toupper (g_utf8_get_char (decomposed));
  return g_ucs4_to_utf8 (&base, 1, NULL, NULL, NULL);
}

static Entry *
entry_new (const Contact *contact)
{
  Entry *entry = g_new0 (Entry, 1);

  entry->uid = g_strdup (contact->uid);
  entry->name = g_strdup (contact->name && *contact->name ? contact->name : "");
  /* the letter of the name the list is sorted by: under "Sort by: Last name", Anna Schmidt is under S */
  entry->section = section_of (contact->sort_name && *contact->sort_name ? contact->sort_name : "");
  entry->photo = contact->photo ? g_bytes_ref (contact->photo) : NULL;
  return entry;
}

/* ---- a row: the section letter and the click target with the picture and the name -------------------------- */

#define CONTACTS_TYPE_CONTENT (contacts_content_get_type ())
G_DECLARE_FINAL_TYPE (ContactsContent, contacts_content, CONTACTS, CONTENT, GtkWidget)

struct _ContactsContent
{
  GtkWidget parent;
  const Entry *entry;
  PangoLayout *name;
  double laid_out;
};

G_DEFINE_FINAL_TYPE (ContactsContent, contacts_content, GTK_TYPE_WIDGET)

static void
contacts_content_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                          int *minimum_baseline, int *natural_baseline)
{
  *minimum = *natural = orientation == GTK_ORIENTATION_VERTICAL ? ROW_HEIGHT : 0;
}

static void
contacts_content_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  ContactsContent *self = CONTACTS_CONTENT (widget);
  const Entry *entry = self->entry;
  double width = gtk_widget_get_width (widget), height = gtk_widget_get_height (widget);
  double x = NAME_START;
  GdkRGBA color = neo_color (NEO_ON_SURFACE);
  GdkTexture *photo = entry->photo ? avatar_photo (widget, entry->uid, entry->photo) : NULL;

  if (self->laid_out != width)
    {
      g_clear_object (&self->name);
      self->name = text_layout (widget, TEXT_PRIMARY, entry->name, MAX (width - x - NAME_END, 1));
      self->laid_out = width;
    }
  avatar_snapshot (snapshot, widget, PAD_X + PHOTO / 2.0, height / 2.0, PHOTO, entry->uid, entry->name,
                   photo);
  /* the name is centred in the row (gravity center_vertical) */
  text_draw (snapshot, self->name, TEXT_PRIMARY, x, (height - text_box_height (self->name, TEXT_PRIMARY)) / 2, &color);
}

static void
contacts_content_dispose (GObject *object)
{
  g_clear_object (&CONTACTS_CONTENT (object)->name);
  G_OBJECT_CLASS (contacts_content_parent_class)->dispose (object);
}

static void
contacts_content_class_init (ContactsContentClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = contacts_content_dispose;
  widget_class->measure = contacts_content_measure;
  widget_class->snapshot = contacts_content_snapshot;
}

static void
contacts_content_init (ContactsContent *self)
{
}

#define CONTACTS_TYPE_ROW (contacts_row_get_type ())
G_DECLARE_FINAL_TYPE (ContactsRow, contacts_row, CONTACTS, ROW, GtkWidget)

struct _ContactsRow
{
  GtkWidget parent;
  ContactsPage *page;
  Entry *entry;
  gboolean first;               /* the first row of its section (showHeader) */
  gboolean header_hidden;       /* the anchored header shows its letter instead */
  PangoLayout *header;
  GtkWidget *target;            /* a NeoPressable around the content */
  ContactsContent *content;
};

G_DEFINE_FINAL_TYPE (ContactsRow, contacts_row, GTK_TYPE_WIDGET)

static void page_open_contact (ContactsPage *page, const Entry *entry);

static void
contacts_row_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                      int *minimum_baseline, int *natural_baseline)
{
  *minimum = *natural = orientation == GTK_ORIENTATION_VERTICAL ? ROW_HEIGHT : 0;
}

static void
contacts_row_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  ContactsRow *self = CONTACTS_ROW (widget);

  gtk_widget_allocate (self->target, width, height, -1, NULL);
}

static void
draw_section (GtkSnapshot *snapshot, PangoLayout *layout, double left, double top)
{
  GdkRGBA color = neo_color (NEO_PRIMARY);
  PangoRectangle ink, logical;

  pango_layout_get_pixel_extents (layout, &ink, &logical);
  text_draw (snapshot, layout, LETTER_STYLE, left + (LETTERS - logical.width) / 2.0 - logical.x,
             top + (ROW_HEIGHT - text_box_height (layout, LETTER_STYLE)) / 2, &color);
}

static void
contacts_row_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  ContactsRow *self = CONTACTS_ROW (widget);

  if (self->first && !self->header_hidden)
    draw_section (snapshot, self->header, -LETTERS, 0);        /* beside the card, left of the row */
  gtk_widget_snapshot_child (widget, self->target, snapshot);
}

static void
on_target_clicked (ContactsRow *self)
{
  page_open_contact (self->page, self->entry);
}

static void
contacts_row_set_entry (ContactsRow *self, Entry *entry, gboolean first)
{
  entry_free (self->entry);
  self->entry = entry;
  self->first = first;
  self->header_hidden = FALSE;
  self->content->entry = entry;
  self->content->laid_out = 0;
  g_clear_object (&self->header);
  if (first)
    self->header = text_layout (GTK_WIDGET (self), LETTER_STYLE, entry->section, 0);
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->target), GTK_ACCESSIBLE_PROPERTY_LABEL, entry->name, -1);
  gtk_widget_queue_draw (GTK_WIDGET (self->content));
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
contacts_row_set_header_hidden (ContactsRow *self, gboolean hidden)
{
  if (hidden == self->header_hidden)
    return;
  self->header_hidden = hidden;
  if (self->first)
    gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
contacts_row_dispose (GObject *object)
{
  ContactsRow *self = CONTACTS_ROW (object);

  g_clear_pointer (&self->target, gtk_widget_unparent);
  g_clear_object (&self->header);
  g_clear_pointer (&self->entry, entry_free);
  G_OBJECT_CLASS (contacts_row_parent_class)->dispose (object);
}

static void
contacts_row_class_init (ContactsRowClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = contacts_row_dispose;
  widget_class->measure = contacts_row_measure;
  widget_class->size_allocate = contacts_row_size_allocate;
  widget_class->snapshot = contacts_row_snapshot;
  gtk_widget_class_set_css_name (widget_class, "contacts-row");
}

static void
contacts_row_init (ContactsRow *self)
{
  self->content = g_object_new (CONTACTS_TYPE_CONTENT, NULL);
  self->target = neo_pressable_new (GTK_WIDGET (self->content));
  neo_pressable_set_ripple (NEO_PRESSABLE (self->target), NEO_RIPPLE_BOUNDED, 0);
  gtk_widget_set_parent (self->target, GTK_WIDGET (self));
  g_signal_connect_swapped (self->target, "clicked", G_CALLBACK (on_target_clicked), self);
}

static ContactsRow *
contacts_row_new (ContactsPage *page, Entry *entry, gboolean first)
{
  ContactsRow *self = g_object_new (CONTACTS_TYPE_ROW, NULL);

  self->page = page;
  contacts_row_set_entry (self, entry, first);
  return self;
}

/* ---- the page ----------------------------------------------------------------------------------------------- */

struct _ContactsPage
{
  GtkWidget parent;
  Contacts *contacts;
  NeoSnackbar *snackbar;
  GtkWidget *stack, *scroller, *list, *add, *empty;
  GPtrArray *entries;           /* Entry, not yet given to a row */
  guint n_rows;
  guint build_id;
  PangoLayout *anchored;        /* the pinned letter, or NULL while the rows show their own */
  char *anchored_section;
  ContactsRow *hidden[2];       /* the rows whose letter the pinned one stands for */
  gboolean picker;
  gboolean empty_creates;       /* the empty view has "Create new contact" */
  gboolean dragging;            /* the fast scroller's thumb is held */
  PangoLayout *bubble;          /* its letter while it is */
};

G_DEFINE_FINAL_TYPE (ContactsPage, contacts_page, GTK_TYPE_WIDGET)

enum { PICKED, N_SIGNALS };
static guint signals[N_SIGNALS];

/* The anchored header (ContactsFragment.onScrolled): when the first visible row and the first completely visible
 * one are in the same section, the letter is pinned at the top and those rows' own letters hide; otherwise the
 * rows show theirs, so the next letter pushes the last one out. The "Create new contact" row does not count. */
static double
first_row (ContactsPage *self)
{
  return LIST_TOP + (gtk_widget_get_visible (self->add) ? ROW_HEIGHT : 0);
}

static ContactsRow *
row_at (ContactsPage *self, int index)
{
  GtkWidget *child = gtk_widget_get_next_sibling (self->add);

  for (int i = 0; child && i < index; i++)
    child = gtk_widget_get_next_sibling (child);
  return (ContactsRow *) child;
}

static void
update_anchored (ContactsPage *self)
{
  /* the rows are all as tall, the add row (a picker has none) too */
  double y = spongy_scroll_view_get_offset (SPONGY_SCROLL_VIEW (self->scroller)) - first_row (self);
  ContactsRow *visible = NULL, *complete = NULL;
  const char *section = NULL;

  for (guint i = 0; i < G_N_ELEMENTS (self->hidden); i++)
    if (self->hidden[i])
      contacts_row_set_header_hidden (g_steal_pointer (&self->hidden[i]), FALSE);
  if (y > 0)
    {
      visible = row_at (self, (int) floor (y / ROW_HEIGHT));
      complete = row_at (self, (int) ceil (y / ROW_HEIGHT));
    }
  if (visible && complete && visible != complete && g_str_equal (visible->entry->section, complete->entry->section))
    {
      section = visible->entry->section;
      self->hidden[0] = visible;
      self->hidden[1] = complete;
      contacts_row_set_header_hidden (visible, TRUE);
      contacts_row_set_header_hidden (complete, TRUE);
    }
  if (g_strcmp0 (section, self->anchored_section) == 0)
    return;
  g_free (self->anchored_section);
  self->anchored_section = g_strdup (section);
  g_clear_object (&self->anchored);
  if (section)
    self->anchored = text_layout (GTK_WIDGET (self), LETTER_STYLE, section, 0);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

/* ---- the fast scroller (FastScroller.java) ----------------------------------------------------------------- */

static GtkAdjustment *
vadjustment (ContactsPage *self)
{
  return spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (self->scroller));
}

/* the thumb's top: down the track as far as the list is scrolled (setThumbPosition) */
static double
thumb_top (ContactsPage *self)
{
  GtkAdjustment *adj = vadjustment (self);
  double track = gtk_widget_get_height (GTK_WIDGET (self)) - 2 * SCROLLER_MARGIN;
  double range = gtk_adjustment_get_upper (adj) - gtk_adjustment_get_page_size (adj);
  double proportion = range > 0 ? CLAMP (gtk_adjustment_get_value (adj) / range, 0, 1) : 0;

  return SCROLLER_MARGIN + proportion * (track - THUMB_HEIGHT);
}

static gboolean
scroller_shown (ContactsPage *self)
{
  GtkAdjustment *adj = vadjustment (self);

  return gtk_stack_get_visible_child (GTK_STACK (self->stack)) == self->scroller
         && gtk_adjustment_get_upper (adj) > gtk_adjustment_get_page_size (adj);
}

static void
draw_fast_scroller (ContactsPage *self, GtkSnapshot *snapshot)
{
  double width = gtk_widget_get_width (GTK_WIDGET (self));
  double top = thumb_top (self);
  graphene_rect_t thumb = GRAPHENE_RECT_INIT (width - THUMB_END - THUMB_WIDTH, top, THUMB_WIDTH, THUMB_HEIGHT);
  GskRoundedRect shape;
  GdkRGBA color = neo_color (self->dragging ? NEO_PRIMARY : NEO_ON_SURFACE_VARIANT);

  gsk_rounded_rect_init_from_rect (&shape, &thumb, 2);
  gtk_snapshot_push_rounded_clip (snapshot, &shape);
  gtk_snapshot_append_color (snapshot, &color, &thumb);
  gtk_snapshot_pop (snapshot);

  /* the bubble: an 88 dp teardrop pointing at the thumb, left of it, its foot level with the thumb's centre */
  if (self->dragging && self->bubble)
    {
      graphene_rect_t box = GRAPHENE_RECT_INIT (thumb.origin.x - BUBBLE, top + THUMB_HEIGHT / 2.0 - BUBBLE, BUBBLE,
                                                BUBBLE);
      graphene_size_t round = GRAPHENE_SIZE_INIT (BUBBLE / 2.0, BUBBLE / 2.0), square = GRAPHENE_SIZE_INIT (0, 0);
      GdkRGBA fill = neo_color (NEO_SURFACE_CONTAINER_HIGHEST), ink = neo_color (NEO_PRIMARY);
      PangoRectangle logical;

      box.origin.y = MAX (box.origin.y, 0);
      gsk_rounded_rect_init (&shape, &box, &round, &round, &square, &round);
      gtk_snapshot_push_rounded_clip (snapshot, &shape);
      gtk_snapshot_append_color (snapshot, &fill, &box);
      gtk_snapshot_pop (snapshot);
      pango_layout_get_pixel_extents (self->bubble, NULL, &logical);
      text_draw (snapshot, self->bubble, BUBBLE_STYLE, box.origin.x + (BUBBLE - logical.width) / 2.0 - logical.x,
                 box.origin.y + (BUBBLE - text_box_height (self->bubble, BUBBLE_STYLE)) / 2, &ink);
    }
}

/* the row under @y of the track, as setRecyclerViewPosition maps it: the list scrolls to put it on top */
static void
drag_to (ContactsPage *self, double y)
{
  double track = gtk_widget_get_height (GTK_WIDGET (self));
  guint rows = self->n_rows;
  guint index;
  ContactsRow *row;
  GtkAdjustment *adj = vadjustment (self);

  if (!rows || track <= 0)
    return;
  index = MIN ((guint) (CLAMP (y / track, 0, 1) * rows), rows - 1);
  spongy_scroll_view_scroll_to (SPONGY_SCROLL_VIEW (self->scroller),
                                MIN (first_row (self) + index * ROW_HEIGHT,
                                     gtk_adjustment_get_upper (adj) - gtk_adjustment_get_page_size (adj)));
  row = row_at (self, index);
  g_clear_object (&self->bubble);
  if (row)
    self->bubble = text_layout (GTK_WIDGET (self), BUBBLE_STYLE, row->entry->section, 0);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
on_drag_begin (GtkGestureDrag *drag, double x, double y, ContactsPage *self)
{
  if (!scroller_shown (self) || x < gtk_widget_get_width (GTK_WIDGET (self)) - TOUCH_WIDTH)
    {
      gtk_gesture_set_state (GTK_GESTURE (drag), GTK_EVENT_SEQUENCE_DENIED);
      return;
    }
  gtk_gesture_set_state (GTK_GESTURE (drag), GTK_EVENT_SEQUENCE_CLAIMED);
  self->dragging = TRUE;
  drag_to (self, y);
}

static void
on_drag_update (GtkGestureDrag *drag, double dx, double dy, ContactsPage *self)
{
  double x, y;

  if (self->dragging && gtk_gesture_drag_get_start_point (drag, &x, &y))
    drag_to (self, y + dy);
}

static void
on_drag_end (GtkGestureDrag *drag, double dx, double dy, ContactsPage *self)
{
  self->dragging = FALSE;
  g_clear_object (&self->bubble);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
contacts_page_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  ContactsPage *self = CONTACTS_PAGE (widget);

  gtk_widget_snapshot_child (widget, self->stack, snapshot);
  /* the pinned header, over the list at its top-left */
  if (self->anchored && gtk_stack_get_visible_child (GTK_STACK (self->stack)) == self->scroller)
    draw_section (snapshot, self->anchored, 0, 0);
  if (scroller_shown (self))
    draw_fast_scroller (self, snapshot);
}

static void
on_scrolled (ContactsPage *self)
{
  update_anchored (self);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static gboolean
build_rows (gpointer data)
{
  ContactsPage *self = data;
  GtkWidget *child = gtk_widget_get_next_sibling (self->add);
  guint limit = self->n_rows ? self->n_rows + CHUNK_ROWS : FIRST_ROWS;
  const char *previous = NULL;
  guint i = 0;

  self->build_id = 0;
  /* the rows already made keep theirs; the section of the row before the first new one says if it starts one */
  for (; i < self->n_rows && child; i++)
    {
      previous = CONTACTS_ROW (child)->entry->section;
      child = gtk_widget_get_next_sibling (child);
    }
  for (; i < self->entries->len && i < limit; i++)
    {
      Entry *entry = g_steal_pointer (&self->entries->pdata[i]);
      gboolean first = !previous || !g_str_equal (previous, entry->section);

      previous = entry->section;
      if (child)
        {
          contacts_row_set_entry (CONTACTS_ROW (child), entry, first);
          child = gtk_widget_get_next_sibling (child);
        }
      else
        {
          GtkWidget *row = GTK_WIDGET (contacts_row_new (self, entry, first));

          gtk_widget_add_css_class (row, "neo-li");
          gtk_box_append (GTK_BOX (self->list), row);
        }
    }
  self->n_rows = i;
  if (i < self->entries->len)
    {
      self->build_id = g_idle_add (build_rows, self);
      return G_SOURCE_REMOVE;
    }
  while (child)
    {
      GtkWidget *next = gtk_widget_get_next_sibling (child);

      gtk_box_remove (GTK_BOX (self->list), child);
      child = next;
    }
  update_anchored (self);
  return G_SOURCE_REMOVE;
}

static void
load (ContactsPage *self)
{
  GPtrArray *all = contacts_get_all (self->contacts);

  g_clear_handle_id (&self->build_id, g_source_remove);
  g_clear_pointer (&self->entries, g_ptr_array_unref);
  /* the rows are rebound (their letters showing again) or go */
  self->hidden[0] = self->hidden[1] = NULL;
  self->entries = g_ptr_array_new_full (all->len, (GDestroyNotify) entry_free);
  for (guint i = 0; i < all->len; i++)
    g_ptr_array_add (self->entries, entry_new (all->pdata[i]));
  self->n_rows = 0;
  /* the empty view only once the address books have been read: until then "no contacts" is not known */
  gtk_stack_set_visible_child (GTK_STACK (self->stack),
                               all->len || !contacts_is_loaded (self->contacts) ? self->scroller : self->empty);
  build_rows (self);
}

static void
on_contacts_changed (ContactsPage *self)
{
  load (self);
}

/* a tap on a contact: its card in the Contacts app (QuickContact), or in a picker the contact picked */
static void
page_open_contact (ContactsPage *self, const Entry *entry)
{
  if (self->picker)
    g_signal_emit (self, signals[PICKED], 0, entry->uid);
  else
    contacts_app_view (GTK_WIDGET (self), entry->uid);
}

/* "Create new contact": the Contacts app's editor for a new contact (Intent.ACTION_INSERT) */
static void
on_add_clicked (ContactsPage *self)
{
  contacts_app_insert (GTK_WIDGET (self), NULL);
}

static void
on_create (GtkWidget *button, gpointer data)
{
  contacts_app_insert (button, NULL);
}

/* "Create new contact", on top of the list and under the empty view's line, only where the Contacts app is there to
 * make one: looked at again each time the page shows, as an app can come or go meanwhile */
static void
update_create (ContactsPage *self)
{
  gboolean can_create = !self->picker && contacts_app_installed ();
  GtkWidget *empty;

  gtk_widget_set_visible (self->add, can_create);
  if (self->empty && can_create == self->empty_creates)
    return;
  empty = neo_empty_new ("dialer-people-symbolic", _("You don't have any contacts yet"),
                          can_create ? _("Create new contact") : NULL, G_CALLBACK (on_create), self);
  gtk_stack_add_child (GTK_STACK (self->stack), empty);
  if (self->empty)
    {
      if (gtk_stack_get_visible_child (GTK_STACK (self->stack)) == self->empty)
        gtk_stack_set_visible_child (GTK_STACK (self->stack), empty);
      gtk_stack_remove (GTK_STACK (self->stack), self->empty);
    }
  self->empty = empty;
  self->empty_creates = can_create;
  update_anchored (self);
}

/* "Create new contact", the card's first row: as tall as the contacts' */
static GtkWidget *
add_contact_row (ContactsPage *self)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, NAME_START - PAD_X - PHOTO);
  GtkWidget *label = gtk_label_new (_("Create new contact"));
  GtkWidget *row;

  gtk_widget_set_size_request (box, -1, ROW_HEIGHT);
  gtk_widget_set_margin_start (box, PAD_X);
  gtk_widget_set_margin_end (box, NAME_END);
  gtk_box_append (GTK_BOX (box), neo_badge_new ("dialer-person-add-symbolic", "blue"));
  gtk_label_set_xalign (GTK_LABEL (label), 0);
  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
  gtk_widget_set_hexpand (label, TRUE);
  gtk_widget_add_css_class (label, "neo-row-title");
  gtk_box_append (GTK_BOX (box), label);
  row = neo_pressable_new (box);
  neo_pressable_set_ripple (NEO_PRESSABLE (row), NEO_RIPPLE_BOUNDED, 0);
  gtk_widget_add_css_class (row, "neo-li");
  gtk_accessible_update_property (GTK_ACCESSIBLE (row), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Create new contact"), -1);
  g_signal_connect_swapped (row, "clicked", G_CALLBACK (on_add_clicked), self);
  return row;
}

void
contacts_page_reset (ContactsPage *self)
{
  spongy_scroll_view_scroll_to (SPONGY_SCROLL_VIEW (self->scroller), 0);
}

static void
contacts_page_dispose (GObject *object)
{
  ContactsPage *self = CONTACTS_PAGE (object);

  g_clear_handle_id (&self->build_id, g_source_remove);
  if (self->contacts)
    g_signal_handlers_disconnect_by_data (self->contacts, self);
  g_clear_object (&self->contacts);
  g_clear_pointer (&self->entries, g_ptr_array_unref);
  g_clear_object (&self->anchored);
  g_clear_object (&self->bubble);
  g_clear_pointer (&self->anchored_section, g_free);
  g_clear_pointer (&self->stack, gtk_widget_unparent);
  G_OBJECT_CLASS (contacts_page_parent_class)->dispose (object);
}

static void
contacts_page_class_init (ContactsPageClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = contacts_page_dispose;
  widget_class->snapshot = contacts_page_snapshot;
  gtk_widget_class_set_layout_manager_type (widget_class, GTK_TYPE_BIN_LAYOUT);
  gtk_widget_class_set_css_name (widget_class, "contacts-page");
  signals[PICKED] = g_signal_new ("picked", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                  G_TYPE_NONE, 1, G_TYPE_STRING);
}

static void
contacts_page_init (ContactsPage *self)
{
  GtkGesture *drag;

  self->stack = gtk_stack_new ();
  gtk_widget_set_parent (self->stack, GTK_WIDGET (self));

  self->list = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (self->list, "neo-list");   /* one card (neo-look.css), the letters beside it */
  gtk_widget_set_margin_start (self->list, LETTERS - NEO_CARD_MARGIN);
  gtk_widget_set_margin_bottom (self->list, NEO_MAIN_BUTTON_SPACE - 24);
  gtk_widget_set_valign (self->list, GTK_ALIGN_START);
  self->add = add_contact_row (self);
  gtk_box_append (GTK_BOX (self->list), self->add);
  self->scroller = spongy_scroll_view_new ();
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (self->scroller), self->list);
  gtk_stack_add_child (GTK_STACK (self->stack), self->scroller);
  g_signal_connect_swapped (spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (self->scroller)),
                            "value-changed", G_CALLBACK (on_scrolled), self);

  /* the fast scroller's 20 dp strip at the end: it takes the touch before the list can */
  drag = gtk_gesture_drag_new ();
  gtk_event_controller_set_propagation_phase (GTK_EVENT_CONTROLLER (drag), GTK_PHASE_CAPTURE);
  g_signal_connect (drag, "drag-begin", G_CALLBACK (on_drag_begin), self);
  g_signal_connect (drag, "drag-update", G_CALLBACK (on_drag_update), self);
  g_signal_connect (drag, "drag-end", G_CALLBACK (on_drag_end), self);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (drag));
}

GtkWidget *
contacts_page_new (Contacts *contacts, NeoSnackbar *snackbar)
{
  ContactsPage *self = g_object_new (CONTACTS_TYPE_PAGE, NULL);

  self->contacts = g_object_ref (contacts);
  self->snackbar = snackbar;
  update_create (self);
  g_signal_connect (self, "map", G_CALLBACK (update_create), NULL);
  g_signal_connect_swapped (contacts, "changed", G_CALLBACK (on_contacts_changed), self);
  load (self);
  return GTK_WIDGET (self);
}

GtkWidget *
contacts_page_new_picker (Contacts *contacts, NeoSnackbar *snackbar)
{
  ContactsPage *self = g_object_new (CONTACTS_TYPE_PAGE, NULL);

  self->picker = TRUE;
  gtk_widget_set_visible (self->add, FALSE);
  self->contacts = g_object_ref (contacts);
  self->snackbar = snackbar;
  self->empty = neo_empty_new ("dialer-people-symbolic", _("You don't have any contacts yet"),
                                NULL, NULL, NULL);
  gtk_stack_add_child (GTK_STACK (self->stack), self->empty);
  g_signal_connect_swapped (contacts, "changed", G_CALLBACK (on_contacts_changed), self);
  load (self);
  return GTK_WIDGET (self);
}
