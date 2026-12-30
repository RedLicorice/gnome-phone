/* QuickContact (ct-quick.h, spec §3).
 *
 * How it is built. Android's MultiShrinkScroller moves three things with one gesture: the transparent space above
 * the sheet, the header's height (from a square as wide as the screen down to the 56 dp toolbar), and the cards'
 * own scroll. Opened from the list it starts fully expanded, so there is no transparent space, and what is left is
 * a header that shrinks while the cards rise under it, then stays 56 dp tall while the cards scroll on beneath.
 *
 * That is one scroll view here (SpongyScrollView, the fling and the stretch of every other list), whose content
 * (QcContent) is the cards below a header-sized gap, with the header (QcHeader) kept at the top of the view and as
 * tall as the gap still showing: max_h − offset, never under min_h. The header is drawn after the cards and picked
 * before them, so the cards pass under it; a drag that starts on the header still scrolls, because the scroll
 * view takes drags in the capture phase.
 *
 * The page is translucent (Theme.QuickContact): the list stays drawn under the 0xC8 scrim, and the sheet animates
 * itself, rising from the bottom in 300 ms (linear_out_slow_in) and falling off it in 250 ms on Back.
 *
 * Left out, for want of anything on this phone to back them:
 *   - the menu's Link and View linked contacts (EDS does not aggregate contacts, ct-store.h), Create shortcut (the
 *     launcher takes no pinned shortcuts) and Set ringtone (no per-contact ringtones in the Dialer);
 *   - a phone entry's third button (call with a note, video call) and an address's Directions (no navigation app);
 *   - tapping an event (the Calendar has no "show this day" entry point) or a relation (a contact search by name);
 *   - the Palette swatch of a photo: a photo contact takes the default #607d8b, as a photo without a vibrant
 *     swatch does on Android (§3.4, the measured contacts-card);
 *   - pulling the sheet down to dismiss it, and the landscape two-panel layout. Back closes it. */
#include "ct-quick.h"
#include "ct-avatar.h"
#include "ct-dialogs.h"
#include "ct-minerva.h"
#include "ct-mnv.h"
#include "ct-removal.h"
#include "ct-page.h"
#include "ct-popup.h"
#include "ct-settings.h"
#include "ct-ui.h"
#include "ct-window.h"

#include "phone-number.h"
#include "text.h"

#include <glib/gi18n.h>
#include <math.h>
#include <neo.h>
#include <spongy-gtk.h>

#define BAR_H           56
#define BAR_PAD         4                       /* .neo-header's */
#define NAME_MARGIN     26                      /* .neo-big-title-block's */
#define NAME_BOTTOM     18
#define FACE            112                     /* the avatar of someone without a photo */
#define FACE_GAP        14
#define NAME_STYLE      ((TextStyle) { 32, 700 })
#define PHONETIC_STYLE  ((TextStyle) { 18, 500 })
#define BAR_STYLE       ((TextStyle) { 20, 700 })     /* .neo-head */

typedef struct _Quick Quick;

struct _Quick {
  GtkWidget *page, *window;
  CtStore *store;
  GSettings *settings;
  char *uid;
  gboolean profile;             /* "My info" */

  EContact *contact;            /* the card shown (a ref) */
  char *name, *phonetic;
  GdkTexture *photo;

  GtkWidget *stage, *scrim, *scroll, *content, *header, *cards;
  GtkWidget *back, *actions, *star, *edit, *overflow;
  GtkWidget *minerva;           /* the Minerva card (ct-minerva.h, a ref kept across rebuilds), NULL without one */
  double max_h, min_h;          /* the header's heights */
  double view_h;                /* the sheet's height */

  double sheet;                 /* how far the sheet is below its place: 0 in place … 1 off the bottom */
  NeoAnim *sheet_anim, *scrim_anim, *expand_anim;
  gboolean closing;

};

static void rebuild (Quick *quick);
static void quick_close (Quick *quick);

/* the header's height now: what is left of the header-sized gap at the top of the content */
static double
header_height (Quick *quick)
{
  double offset = quick->scroll ? spongy_scroll_view_get_offset (SPONGY_SCROLL_VIEW (quick->scroll)) : 0;

  return CLAMP (quick->max_h - MAX (offset, 0), quick->min_h, quick->max_h);
}

/* ===== QcHeader: the photo or the large avatar, the title, the bar ============================================== */

#define QC_TYPE_HEADER (qc_header_get_type ())
G_DECLARE_FINAL_TYPE (QcHeader, qc_header, QC, HEADER, GtkWidget)

struct _QcHeader {
  GtkWidget parent;
  Quick *quick;
};

G_DEFINE_FINAL_TYPE (QcHeader, qc_header, GTK_TYPE_WIDGET)

static void
qc_header_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                   int *minimum_baseline, int *natural_baseline)
{
  *minimum = *natural = 0;
}

/* the bar over the header's top: Back at its start, the actions at its end */
static void
qc_header_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  Quick *quick = QC_HEADER (widget)->quick;
  int back, natural, bar = (int) quick->min_h;

  gtk_widget_measure (quick->back, GTK_ORIENTATION_HORIZONTAL, -1, NULL, &back, NULL, NULL);
  gtk_widget_allocate (quick->back, back, bar, -1, gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (BAR_PAD, 0)));
  gtk_widget_measure (quick->actions, GTK_ORIENTATION_HORIZONTAL, -1, NULL, &natural, NULL, NULL);
  gtk_widget_allocate (quick->actions, natural, bar, -1,
                       gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT ((float) (width - natural - BAR_PAD), 0)));
}

/* the header takes touches only where it shows; under it, the cards do */
static gboolean
qc_header_contains (GtkWidget *widget, double x, double y)
{
  Quick *quick = QC_HEADER (widget)->quick;

  return x >= 0 && x < gtk_widget_get_width (widget) && y >= 0 && y < header_height (quick);
}

/* the name over the first card, as a page's big title (two lines at most), and the phonetic name under it */
static PangoLayout *
big_name (Quick *quick, GtkWidget *widget, double width)
{
  PangoLayout *layout = text_layout (widget, NAME_STYLE, quick->name, width - 2 * NAME_MARGIN);

  pango_layout_set_wrap (layout, PANGO_WRAP_WORD_CHAR);
  pango_layout_set_height (layout, -2);
  pango_layout_set_alignment (layout, quick->photo ? PANGO_ALIGN_LEFT : PANGO_ALIGN_CENTER);
  return layout;
}

static double
name_block_height (Quick *quick, GtkWidget *widget, double width)
{
  g_autoptr(PangoLayout) name = big_name (quick, widget, width);
  double height = text_box_height (name, NAME_STYLE);

  if (quick->phonetic)
    {
      g_autoptr(PangoLayout) phonetic = text_layout (widget, PHONETIC_STYLE, quick->phonetic, width - 2 * NAME_MARGIN);

      height += text_box_height (phonetic, PHONETIC_STYLE);
    }
  return height;
}

/* the buttons are white over the photo, the look's ink once it has gone */
static void
mark_over_photo (Quick *quick, gboolean over)
{
  GtkWidget *bar[] = { quick->back, quick->actions };

  for (guint i = 0; i < G_N_ELEMENTS (bar); i++)
    if (over)
      gtk_widget_add_css_class (bar[i], "neo-over-photo");
    else
      gtk_widget_remove_css_class (bar[i], "neo-over-photo");
}

static void
append_gradient (GtkSnapshot *snapshot, double y, double width, double height, double alpha, gboolean dark_bottom)
{
  GdkRGBA dark = { 0, 0, 0, 0.53f }, clear = { 0, 0, 0, 0 };
  GskColorStop stops[2];

  dark.alpha *= alpha;
  stops[0] = (GskColorStop) { 0, dark_bottom ? clear : dark };
  stops[1] = (GskColorStop) { 1, dark_bottom ? dark : clear };
  gtk_snapshot_append_linear_gradient (snapshot, &GRAPHENE_RECT_INIT (0, (float) y, (float) width, (float) height),
                                       &GRAPHENE_POINT_INIT (0, (float) y),
                                       &GRAPHENE_POINT_INIT (0, (float) (y + height)), stops, 2);
}

static void
qc_header_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  Quick *quick = QC_HEADER (widget)->quick;
  double width = gtk_widget_get_width (widget);
  double height = header_height (quick);
  double ratio = (height - quick->min_h) / MAX (quick->max_h - quick->min_h, 1);     /* 1 at its full height … 0: the bar */
  double shown = CLAMP ((ratio - 0.25) / 0.35, 0, 1);         /* what goes as the header shrinks */
  double bar = 1 - CLAMP (ratio / 0.25, 0, 1);                /* what comes in its place: the name in the bar */
  graphene_rect_t bounds = GRAPHENE_RECT_INIT (0, 0, (float) width, (float) height);
  GdkRGBA ink = neo_color (NEO_ON_SURFACE), white = { 1, 1, 1, 1 }, quiet = neo_color (NEO_ON_SURFACE_VARIANT);
  double block = name_block_height (quick, widget, width);
  double top = height - NAME_BOTTOM - block;

  gtk_snapshot_push_clip (snapshot, &bounds);
  if (shown > 0)
    {
      g_autoptr(PangoLayout) name = big_name (quick, widget, width);

      gtk_snapshot_push_opacity (snapshot, shown);
      if (quick->photo)
        {
          double gradient = block + NAME_BOTTOM + 32;

          ct_avatar_banner_snapshot (snapshot, &bounds, quick->photo);
          append_gradient (snapshot, height - gradient, width, gradient, 1, TRUE);
          append_gradient (snapshot, 0, width, quick->min_h, 1, FALSE);
        }
      else
        ct_avatar_snapshot (snapshot, widget, width / 2, top - FACE_GAP - FACE / 2, FACE, quick->uid, quick->name, NULL);
      text_draw (snapshot, name, NAME_STYLE, NAME_MARGIN, top, quick->photo ? &white : &ink);
      if (quick->phonetic)
        {
          g_autoptr(PangoLayout) phonetic = text_layout (widget, PHONETIC_STYLE, quick->phonetic,
                                                         width - 2 * NAME_MARGIN);

          pango_layout_set_alignment (phonetic, quick->photo ? PANGO_ALIGN_LEFT : PANGO_ALIGN_CENTER);
          text_draw (snapshot, phonetic, PHONETIC_STYLE, NAME_MARGIN, top + text_box_height (name, NAME_STYLE),
                     quick->photo ? &white : &quiet);
        }
      gtk_snapshot_pop (snapshot);
    }
  if (bar > 0)
    {
      double x = BAR_PAD + gtk_widget_get_width (quick->back) + 4;
      double end = width - BAR_PAD - gtk_widget_get_width (quick->actions);
      g_autoptr(PangoLayout) name = text_layout (widget, BAR_STYLE, quick->name, MAX (end - x, 1));

      gtk_snapshot_push_opacity (snapshot, bar);
      text_draw (snapshot, name, BAR_STYLE, x, (quick->min_h - text_box_height (name, BAR_STYLE)) / 2, &ink);
      gtk_snapshot_pop (snapshot);
    }
  gtk_snapshot_pop (snapshot);

  gtk_widget_snapshot_child (widget, quick->back, snapshot);
  gtk_widget_snapshot_child (widget, quick->actions, snapshot);
}

static void
qc_header_dispose (GObject *object)
{
  GtkWidget *child;

  while ((child = gtk_widget_get_first_child (GTK_WIDGET (object))))
    gtk_widget_unparent (child);
  G_OBJECT_CLASS (qc_header_parent_class)->dispose (object);
}

static void
qc_header_class_init (QcHeaderClass *klass)
{
  G_OBJECT_CLASS (klass)->dispose = qc_header_dispose;
  GTK_WIDGET_CLASS (klass)->measure = qc_header_measure;
  GTK_WIDGET_CLASS (klass)->size_allocate = qc_header_size_allocate;
  GTK_WIDGET_CLASS (klass)->contains = qc_header_contains;
  GTK_WIDGET_CLASS (klass)->snapshot = qc_header_snapshot;
  gtk_widget_class_set_css_name (GTK_WIDGET_CLASS (klass), "ct-qc-header");
}

static void
qc_header_init (QcHeader *self)
{
}

/* ===== QcContent: the cards under a header-sized gap, the header pinned over them ============================== */

#define QC_TYPE_CONTENT (qc_content_get_type ())
G_DECLARE_FINAL_TYPE (QcContent, qc_content, QC, CONTENT, GtkWidget)

struct _QcContent {
  GtkWidget parent;
  Quick *quick;
};

G_DEFINE_FINAL_TYPE (QcContent, qc_content, GTK_TYPE_WIDGET)

/* the header at its full height: a photo is a square as wide as the screen (less the status bar over the window); the
 * avatar and the name take what they need */
static double
max_header_height (Quick *quick, double width)
{
  if (width <= 0)
    return BAR_H;
  if (quick->photo)
    return MAX (width - CT_STATUSBAR_H_PX / (double) CT_PX_PER_DP, BAR_H);
  return BAR_H + FACE + FACE_GAP + name_block_height (quick, quick->header, width) + NAME_BOTTOM;
}

static void
qc_content_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                    int *minimum_baseline, int *natural_baseline)
{
  Quick *quick = QC_CONTENT (widget)->quick;

  if (orientation == GTK_ORIENTATION_HORIZONTAL)
    {
      gtk_widget_measure (quick->cards, orientation, -1, minimum, natural, NULL, NULL);
      return;
    }
  /* the cards are at least as tall as the view under the collapsed header, so the header can always shrink all
   * the way (getMaximumScrollUpwards) */
  {
    int cards_min, cards_nat;
    double view = quick->view_h;
    double gap = max_header_height (quick, for_size);

    gtk_widget_measure (quick->cards, orientation, for_size, &cards_min, &cards_nat, NULL, NULL);
    *minimum = *natural = (int) ceil (gap + MAX (cards_nat, view - quick->min_h));
  }
}

static GtkSizeRequestMode
qc_content_get_request_mode (GtkWidget *widget)
{
  return GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH;
}

static void
qc_content_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  Quick *quick = QC_CONTENT (widget)->quick;
  double offset = MAX (spongy_scroll_view_get_offset (SPONGY_SCROLL_VIEW (quick->scroll)), 0);

  quick->max_h = ceil (max_header_height (quick, width));
  gtk_widget_allocate (quick->cards, width, (int) (height - quick->max_h), -1,
                       gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (0, (float) quick->max_h)));
  /* the header at the top of the view, wherever the content is scrolled to */
  gtk_widget_allocate (quick->header, width, (int) ceil (quick->max_h), -1,
                       gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (0, (float) offset)));
}

/* the cards pass under the header, whose ground is the sheet's own: they are drawn only below it */
static void
qc_content_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  Quick *quick = QC_CONTENT (widget)->quick;
  double offset = MAX (spongy_scroll_view_get_offset (SPONGY_SCROLL_VIEW (quick->scroll)), 0);
  double top = offset + header_height (quick);

  gtk_snapshot_push_clip (snapshot, &GRAPHENE_RECT_INIT (0, (float) top, gtk_widget_get_width (widget),
                                                         (float) MAX (gtk_widget_get_height (widget) - top, 0)));
  gtk_widget_snapshot_child (widget, quick->cards, snapshot);
  gtk_snapshot_pop (snapshot);
  gtk_widget_snapshot_child (widget, quick->header, snapshot);
}

static void
qc_content_dispose (GObject *object)
{
  GtkWidget *child;

  while ((child = gtk_widget_get_first_child (GTK_WIDGET (object))))
    gtk_widget_unparent (child);
  G_OBJECT_CLASS (qc_content_parent_class)->dispose (object);
}

static void
qc_content_class_init (QcContentClass *klass)
{
  G_OBJECT_CLASS (klass)->dispose = qc_content_dispose;
  GTK_WIDGET_CLASS (klass)->measure = qc_content_measure;
  GTK_WIDGET_CLASS (klass)->get_request_mode = qc_content_get_request_mode;
  GTK_WIDGET_CLASS (klass)->size_allocate = qc_content_size_allocate;
  GTK_WIDGET_CLASS (klass)->snapshot = qc_content_snapshot;
  gtk_widget_class_set_css_name (GTK_WIDGET_CLASS (klass), "ct-qc-content");
}

static void
qc_content_init (QcContent *self)
{
}

/* ===== QcStage: the scrim and the sheet sliding over it ======================================================== */

#define QC_TYPE_STAGE (qc_stage_get_type ())
G_DECLARE_FINAL_TYPE (QcStage, qc_stage, QC, STAGE, GtkWidget)

struct _QcStage {
  GtkWidget parent;
  Quick *quick;
};

G_DEFINE_FINAL_TYPE (QcStage, qc_stage, GTK_TYPE_WIDGET)

static void
qc_stage_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                  int *minimum_baseline, int *natural_baseline)
{
  *minimum = *natural = 0;
}

static void
qc_stage_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  Quick *quick = QC_STAGE (widget)->quick;

  /* the cards' least height follows the sheet's (qc_content_measure): measured again before it is placed */
  if (height != quick->view_h)
    {
      quick->view_h = height;
      gtk_widget_queue_resize (quick->content);
    }
  gtk_widget_allocate (quick->scrim, width, height, -1, NULL);
  gtk_widget_allocate (quick->scroll, width, height, -1,
                       gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (0, (float) round (quick->sheet * height))));
}

static void
qc_stage_dispose (GObject *object)
{
  GtkWidget *child;

  while ((child = gtk_widget_get_first_child (GTK_WIDGET (object))))
    gtk_widget_unparent (child);
  G_OBJECT_CLASS (qc_stage_parent_class)->dispose (object);
}

static void
qc_stage_class_init (QcStageClass *klass)
{
  G_OBJECT_CLASS (klass)->dispose = qc_stage_dispose;
  GTK_WIDGET_CLASS (klass)->measure = qc_stage_measure;
  GTK_WIDGET_CLASS (klass)->size_allocate = qc_stage_size_allocate;
  gtk_widget_class_set_css_name (GTK_WIDGET_CLASS (klass), "ct-qc-stage");
  /* QuickContact has no Back button: as a dialog, the shell's back gesture sends it Escape (extension/a11y.js) */
  gtk_widget_class_set_accessible_role (GTK_WIDGET_CLASS (klass), GTK_ACCESSIBLE_ROLE_DIALOG);
}

static void
qc_stage_init (QcStage *self)
{
  gtk_widget_set_overflow (GTK_WIDGET (self), GTK_OVERFLOW_HIDDEN);
}

/* ===== the entries ============================================================================================= */

typedef struct {
  const char *icon, *tint;
  const char *header, *sub;
  char *uri;                    /* what a tap opens, NULL for nothing */
  const char *alt_icon;         /* the 48 dp button at the end (a number's SMS) */
  char *alt_uri, *alt_name;
  char *copy;                   /* what a long press copies */
  CtKind kind;                  /* for Set default: the kind and the row's index */
  int index;
  int n_of_kind;
  gboolean add;                 /* "Add phone number" / "Add email": grey, opens the editor */
} Entry;

static void
entry_clear (Entry *entry)
{
  g_free (entry->uri);
  g_free (entry->alt_uri);
  g_free (entry->alt_name);
  g_free (entry->copy);
}

static void
open_or_alert (Quick *quick, const char *uri)
{
  if (!ct_open_uri (quick->window, uri))
    neo_dialog_alert (quick->window, _("No app was found to handle this action."), NULL);
}

static void
on_entry_clicked (GtkWidget *row, gpointer data)
{
  Quick *quick = data;
  const char *uri = g_object_get_data (G_OBJECT (row), "ct-uri");

  if (g_object_get_data (G_OBJECT (row), "ct-add"))
    ct_window_edit_contact (quick->window, quick->profile ? CT_PROFILE_UID : quick->uid);
  else if (uri)
    open_or_alert (quick, uri);
}

static void
on_alt_clicked (NeoPressable *button, Quick *quick)
{
  open_or_alert (quick, g_object_get_data (G_OBJECT (button), "ct-uri"));
}

/* "Set default" / "Clear default": the row becomes the kind's PREF one, or none is */
static void
set_default (Quick *quick, CtKind kind, int index, gboolean make_default)
{
  g_autoptr(EContact) copy = e_contact_duplicate (quick->contact);
  g_autoptr(GPtrArray) items = ct_contact_get_items (copy, kind);

  for (guint i = 0; i < items->len; i++)
    ((CtItem *) items->pdata[i])->primary = make_default && (int) i == index;
  ct_contact_set_items (copy, kind, items);
  if (quick->profile)
    ct_store_save_profile (quick->store, copy, NULL, NULL);
  else
    {
      g_autoptr(GPtrArray) contacts = g_ptr_array_new_with_free_func (g_object_unref);

      g_ptr_array_add (contacts, g_object_ref (copy));
      ct_store_modify (quick->store, contacts, NULL, NULL);
    }
}

typedef struct {
  Quick *quick;
  GtkWidget *row;
  int actions[2];
} Context;

enum { CONTEXT_COPY, CONTEXT_SET_DEFAULT, CONTEXT_CLEAR_DEFAULT };

static void
on_context_chosen (int index, gpointer data)
{
  Context *context = data;
  Quick *quick = context->quick;
  GtkWidget *row = context->row;

  switch (context->actions[index])
    {
    case CONTEXT_COPY:
      ct_copy_text (row, g_object_get_data (G_OBJECT (row), "ct-copy"));
      ct_window_toast (quick->window, _("Text copied"));
      break;
    case CONTEXT_SET_DEFAULT:
    case CONTEXT_CLEAR_DEFAULT:
      set_default (quick, GPOINTER_TO_INT (g_object_get_data (G_OBJECT (row), "ct-kind")),
                   GPOINTER_TO_INT (g_object_get_data (G_OBJECT (row), "ct-index")),
                   context->actions[index] == CONTEXT_SET_DEFAULT);
      break;
    }
}

/* the context menu (§3.7) at the finger: Copy to clipboard, and for a number or an address of several of its kind,
 * Set default or Clear default ("Call via" needs several calling accounts, which this phone does not have) */
static void
on_entry_long_pressed (GtkGestureLongPress *press, double x, double y, Quick *quick)
{
  GtkWidget *row = gtk_event_controller_get_widget (GTK_EVENT_CONTROLLER (press));
  static Context context;
  const char *labels[2];
  int n = 0;
  int n_of_kind = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (row), "ct-n-of-kind"));

  if (!g_object_get_data (G_OBJECT (row), "ct-copy"))
    return;
  gtk_gesture_set_state (GTK_GESTURE (press), GTK_EVENT_SEQUENCE_CLAIMED);      /* no tap comes of it */
  context.quick = quick;
  context.row = row;
  labels[n] = _("Copy to clipboard");
  context.actions[n++] = CONTEXT_COPY;
  if (n_of_kind > 1)
    {
      gboolean is_default = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (row), "ct-default"));

      labels[n] = is_default ? _("Clear default") : _("Set default");
      context.actions[n++] = is_default ? CONTEXT_CLEAR_DEFAULT : CONTEXT_SET_DEFAULT;
    }
  ct_popup_show_at (row, x, y, labels, n, on_context_chosen, &context);
}

/* a row of a card: what it is of the person over its kind, and a button at the end for the kind's other use */
static GtkWidget *
entry_row (Quick *quick, GtkWidget *card, const Entry *entry)
{
  GtkWidget *row = neo_row_new (card, entry->icon, entry->tint, entry->header, entry->sub);
  GtkGesture *press = gtk_gesture_long_press_new ();

  if (entry->alt_icon)
    {
      GtkWidget *alt = ct_icon_button (entry->alt_icon, entry->alt_name);

      g_object_set_data_full (G_OBJECT (alt), "ct-uri", g_strdup (entry->alt_uri), g_free);
      g_signal_connect (alt, "clicked", G_CALLBACK (on_alt_clicked), quick);
      neo_row_add_suffix (row, alt);
    }
  g_object_set_data_full (G_OBJECT (row), "ct-uri", g_strdup (entry->uri), g_free);
  g_object_set_data_full (G_OBJECT (row), "ct-copy", g_strdup (entry->copy), g_free);
  g_object_set_data (G_OBJECT (row), "ct-add", GINT_TO_POINTER (entry->add));
  g_object_set_data (G_OBJECT (row), "ct-kind", GINT_TO_POINTER (entry->kind));
  g_object_set_data (G_OBJECT (row), "ct-index", GINT_TO_POINTER (entry->index));
  g_object_set_data (G_OBJECT (row), "ct-n-of-kind", GINT_TO_POINTER (entry->n_of_kind));
  if (entry->uri || entry->add)
    neo_row_on_activate (row, on_entry_clicked, quick);
  gtk_gesture_single_set_touch_only (GTK_GESTURE_SINGLE (press), FALSE);
  g_signal_connect (press, "pressed", G_CALLBACK (on_entry_long_pressed), quick);
  gtk_widget_add_controller (row, GTK_EVENT_CONTROLLER (press));
  return row;
}

/* the rows of @kind, the default (PREF) one first, as QuickContact sorts super-primary first; each item keeps its
 * vCard index for Set default */
static GPtrArray *
sorted_items (EContact *contact, CtKind kind, GArray **indexes)
{
  GPtrArray *items = ct_contact_get_items (contact, kind);
  GPtrArray *sorted = g_ptr_array_new ();

  *indexes = g_array_new (FALSE, FALSE, sizeof (int));
  for (int pass = 0; pass < 2; pass++)
    for (guint i = 0; i < items->len; i++)
      {
        CtItem *item = items->pdata[i];
        int index = (int) i;

        if (ct_item_is_empty (item) || (pass == 0) != item->primary)
          continue;
        g_ptr_array_add (sorted, item);
        g_array_append_val (*indexes, index);
      }
  /* the sorted array borrows the items; they go with it */
  g_ptr_array_set_free_func (items, NULL);
  g_ptr_array_set_free_func (sorted, (GDestroyNotify) ct_item_free);
  for (guint i = 0; i < items->len; i++)
    if (!g_ptr_array_find (sorted, items->pdata[i], NULL))
      ct_item_free (items->pdata[i]);
  g_ptr_array_unref (items);
  return sorted;
}

static char *
escaped (const char *value)
{
  return g_uri_escape_string (value, "+@,", TRUE);
}

/* the communication card (§3.7): numbers, SIP addresses, email addresses, postal addresses, in that order */
static void
add_contact_card (Quick *quick)
{
  static const CtKind kinds[] = { CT_KIND_PHONE, CT_KIND_SIP, CT_KIND_EMAIL, CT_KIND_ADDRESS };
  static const char *const icons[] = { "ct-phone-symbolic", "ct-dialer-sip-symbolic", "ct-email-symbolic",
                                       "ct-place-symbolic" };
  static const char *const tints[] = { "green", "purple", "blue", "orange" };
  GtkWidget *card = neo_group_new (quick->cards, NULL);
  const char *country = phone_number_locale_country ();
  gboolean any = FALSE;

  for (guint k = 0; k < G_N_ELEMENTS (kinds); k++)
    {
      GArray *indexes;
      g_autoptr(GPtrArray) items = sorted_items (quick->contact, kinds[k], &indexes);

      for (guint i = 0; i < items->len; i++)
        {
          CtItem *item = items->pdata[i];
          Entry entry = { 0 };
          g_autofree char *header = NULL;
          g_autofree char *value = NULL;
          GtkWidget *row;

          entry.icon = icons[k];
          entry.tint = tints[k];
          entry.kind = kinds[k];
          entry.index = g_array_index (indexes, int, i);
          entry.n_of_kind = (int) items->len;
          entry.sub = ct_type_label (kinds[k], item->type, item->label);
          entry.copy = g_strdup (item->value);
          value = escaped (item->value);
          switch (kinds[k])
            {
            case CT_KIND_PHONE:
              header = phone_number_format (item->value, country);
              entry.uri = g_strconcat ("tel:", value, NULL);
              entry.alt_icon = "ct-message-symbolic";
              entry.alt_uri = g_strconcat ("sms:", value, NULL);
              entry.alt_name = g_strdup_printf (_("Text %s"), header);
              break;
            case CT_KIND_SIP:
              entry.uri = g_strconcat ("sip:", value, NULL);
              break;
            case CT_KIND_EMAIL:
              entry.uri = g_strconcat ("mailto:", value, NULL);
              break;
            default:
              entry.uri = g_strconcat ("geo:0,0?q=", value, NULL);
              break;
            }
          entry.header = header ? header : item->value;
          row = entry_row (quick, card, &entry);
          g_object_set_data (G_OBJECT (row), "ct-default", GINT_TO_POINTER (item->primary));
          entry_clear (&entry);
          any = TRUE;
        }
      g_array_unref (indexes);
    }
  /* no number and no address: "Add phone number" and "Add email", into the editor (no_contact_data_card) */
  if (!any)
    {
      Entry phone = { .icon = "ct-phone-symbolic", .tint = "green", .header = _("Add phone number"), .add = TRUE };
      Entry email = { .icon = "ct-email-symbolic", .tint = "blue", .header = _("Add email"), .add = TRUE };

      entry_row (quick, card, &phone);
      entry_row (quick, card, &email);
    }
}

/* one line of the About card, which is made with its first one: the value over what it is */
static void
about_entry (Quick *quick, GtkWidget **card, const char *title, const char *icon, const char *tint, const char *value,
             const char *what, char *uri)
{
  Entry entry = { .icon = icon, .tint = tint, .header = value, .sub = what, .uri = uri, .copy = g_strdup (value),
                  .kind = CT_N_KINDS };
  GtkWidget *row;

  if (!*card)
    *card = neo_group_new (quick->cards, title);
  row = entry_row (quick, *card, &entry);
  /* a note is read whole */
  gtk_label_set_lines (GTK_LABEL (neo_row_get_title (row)), -1);
  gtk_label_set_ellipsize (GTK_LABEL (neo_row_get_title (row)), PANGO_ELLIPSIZE_NONE);
  entry_clear (&entry);
}

/* the About card (§3.7): nickname, website, organization, events, relations, IM, note; its title "About" and the given
 * name. None when there is nothing to put in it. */
static void
add_about_card (Quick *quick)
{
  g_autoptr(CtName) name = ct_contact_get_name (quick->contact);
  g_autofree char *title = *name->given ? g_strdup_printf (_("About %s"), name->given) : g_strdup (_("About"));
  GtkWidget *card = NULL;
  g_autoptr(GPtrArray) items = NULL;

  items = ct_contact_get_items (quick->contact, CT_KIND_NICKNAME);
  for (guint i = 0; i < items->len; i++)
    {
      CtItem *item = items->pdata[i];

      about_entry (quick, &card, title, "ct-person-symbolic", "yellow", item->value, _("Nickname"), NULL);
    }
  g_ptr_array_unref (items);

  items = ct_contact_get_items (quick->contact, CT_KIND_WEBSITE);
  for (guint i = 0; i < items->len; i++)
    {
      CtItem *item = items->pdata[i];
      char *uri = strstr (item->value, "://") ? g_strdup (item->value) : g_strconcat ("http://", item->value, NULL);

      about_entry (quick, &card, title, "ct-public-symbolic", "blue", item->value, _("Website"), uri);
    }
  g_ptr_array_unref (items);

  /* organization_entry_two_field / _all_field: "Company • Title", "Company • Department • Title" */
  items = ct_contact_get_items (quick->contact, CT_KIND_ORGANIZATION);
  for (guint i = 0; i < items->len; i++)
    {
      CtItem *item = items->pdata[i];
      g_autoptr(GString) text = g_string_new (NULL);
      const char *parts[] = { item->value, item->value3, item->value2 };

      for (guint p = 0; p < G_N_ELEMENTS (parts); p++)
        if (parts[p] && *parts[p])
          g_string_append_printf (text, "%s%s", text->len ? " • " : "", parts[p]);
      if (text->len)
        about_entry (quick, &card, title, "ct-business-symbolic", "purple", text->str, _("Organization"), NULL);
    }
  g_ptr_array_unref (items);

  items = ct_contact_get_items (quick->contact, CT_KIND_EVENT);
  for (guint i = 0; i < items->len; i++)
    {
      CtItem *item = items->pdata[i];
      g_autofree char *date = ct_date_format_display (item->value);

      about_entry (quick, &card, title, "ct-event-symbolic", "red", date ? date : item->value,
                   ct_type_label (CT_KIND_EVENT, item->type, item->label), NULL);
    }
  g_ptr_array_unref (items);

  items = ct_contact_get_items (quick->contact, CT_KIND_RELATION);
  for (guint i = 0; i < items->len; i++)
    {
      CtItem *item = items->pdata[i];

      about_entry (quick, &card, title, "ct-circles-ext-symbolic", "green", item->value,
                   ct_type_label (CT_KIND_RELATION, item->type, item->label), NULL);
    }
  g_ptr_array_unref (items);

  items = ct_contact_get_items (quick->contact, CT_KIND_IM);
  for (guint i = 0; i < items->len; i++)
    {
      CtItem *item = items->pdata[i];

      about_entry (quick, &card, title, "ct-message-symbolic", "green", item->value,
                   item->value2 && *item->value2 ? item->value2 : _("IM"), NULL);
    }
  g_ptr_array_unref (items);

  items = ct_contact_get_items (quick->contact, CT_KIND_NOTE);
  for (guint i = 0; i < items->len; i++)
    {
      CtItem *item = items->pdata[i];

      about_entry (quick, &card, title, "ct-insert-comment-symbolic", "grey", item->value, _("Note"), NULL);
    }
}

/* ===== the toolbar ============================================================================================= */

static void
update_star (Quick *quick)
{
  gboolean starred = ct_contact_is_starred (quick->contact);
  GtkWidget *image = neo_pressable_get_child (NEO_PRESSABLE (quick->star));

  gtk_image_set_from_icon_name (GTK_IMAGE (image), starred ? "ct-star-symbolic" : "ct-star-border-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (quick->star), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  starred ? _("Remove from favorites") : _("Add to favorites"), -1);
  gtk_widget_set_visible (quick->star, !quick->profile);
}

static void
on_star (NeoPressable *button, Quick *quick)
{
  ct_store_set_starred (quick->store, quick->uid, !ct_contact_is_starred (quick->contact));
}

static void
on_edit (NeoPressable *button, Quick *quick)
{
  ct_window_edit_contact (quick->window, quick->profile ? CT_PROFILE_UID : quick->uid);
}

static void
on_deleted (const char *uid, const GError *error, gpointer data)
{
  Quick *quick = data;

  if (error)
    {
      neo_dialog_alert (quick->window, _("Contact not deleted"), error->message);
      return;
    }
  {
    g_autofree char *text = g_strdup_printf (_("%s deleted"), quick->name);

    ct_window_toast (quick->window, text);
  }
  ct_window_pop (quick->window, quick->page);
}

static void
on_delete_confirmed (int response, gpointer data)
{
  Quick *quick = data;
  g_autoptr(GPtrArray) uids = g_ptr_array_new_with_free_func (g_free);

  if (response != CT_DIALOG_OK)
    return;
  g_ptr_array_add (uids, g_strdup (quick->uid));
  ct_store_delete (quick->store, uids, on_deleted, quick);
}

static void
on_removed (guint deleted, gpointer data)
{
  Quick *quick = data;

  if (deleted)
    ct_window_pop (quick->window, quick->page);
}

enum {
  MENU_DELETE,
  MENU_MERGE,
  MENU_SHARE,
};

static void
on_menu_chosen (int index, gpointer data)
{
  Quick *quick = data;
  const int *items = g_object_get_data (G_OBJECT (quick->overflow), "ct-menu-items");

  switch (items[index])
    {
    case MENU_DELETE:
      if (ct_removal_active ())
        {
          g_autoptr(GPtrArray) uids = g_ptr_array_new_with_free_func (g_free);

          g_ptr_array_add (uids, g_strdup (quick->uid));
          ct_removal_delete (quick->window, uids, on_removed, quick);
        }
      else
        ct_confirm_dialog (quick->page, NULL, _("Delete this contact?"), _("Delete"), on_delete_confirmed, quick);
      break;
    case MENU_MERGE:
      ct_removal_merge (quick->window, quick->uid, NULL, NULL);
      break;
    default:
      {
        g_autoptr(GPtrArray) uids = g_ptr_array_new_with_free_func (g_free);

        g_ptr_array_add (uids, g_strdup (quick->profile ? CT_PROFILE_UID : quick->uid));
        ct_export_contacts (quick->window, uids, g_dngettext (NULL, "Share contact via", "Share contacts via", 1));
      }
    }
}

/* quickcontact.xml (§3.8): Delete (not for "My info") and Share; the rest is left out (the top comment). With
 * Minerva, Merge too (not for "My info"): the contact picks a second one to take in. */
static void
on_overflow (NeoPressable *button, Quick *quick)
{
  static int items[3];
  const char *labels[3];
  int n = 0;

  if (!quick->profile)
    {
      items[n] = MENU_DELETE;
      labels[n++] = _("Delete");
    }
  if (!quick->profile && ct_removal_active ())
    {
      items[n] = MENU_MERGE;
      labels[n++] = ct_mnv_text ("merge_menu");
    }
  items[n] = MENU_SHARE;
  labels[n++] = _("Share");
  g_object_set_data (G_OBJECT (quick->overflow), "ct-menu-items", items);
  ct_popup_show (GTK_WIDGET (button), labels, n, CT_POPUP_OVER_END, on_menu_chosen, quick);
}

static void
on_nav (NeoPressable *button, Quick *quick)
{
  ct_page_back (CT_PAGE (quick->page));
}

static void
make_actions (Quick *quick)
{
  quick->back = ct_icon_button ("go-previous-symbolic", _("Back"));
  quick->actions = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  quick->star = ct_icon_button ("ct-star-border-symbolic", _("Add to favorites"));
  quick->edit = ct_icon_button ("ct-create-symbolic", _("Edit"));
  quick->overflow = ct_icon_button ("ct-more-vert-symbolic", _("More options"));
  g_signal_connect (quick->back, "clicked", G_CALLBACK (on_nav), quick);
  g_signal_connect (quick->star, "clicked", G_CALLBACK (on_star), quick);
  g_signal_connect (quick->edit, "clicked", G_CALLBACK (on_edit), quick);
  g_signal_connect (quick->overflow, "clicked", G_CALLBACK (on_overflow), quick);
  gtk_box_append (GTK_BOX (quick->actions), quick->star);
  gtk_box_append (GTK_BOX (quick->actions), quick->edit);
  gtk_box_append (GTK_BOX (quick->actions), quick->overflow);
}

/* ===== the contact ============================================================================================= */

/* the card's contact now: the profile, or the entry of @uid */
static EContact *
current_contact (Quick *quick, GBytes **photo)
{
  EContact *contact;

  *photo = NULL;
  if (quick->profile)
    {
      EContactPhoto *picture;

      contact = ct_store_get_profile (quick->store);
      picture = contact ? e_contact_get (contact, E_CONTACT_PHOTO) : NULL;
      if (picture && picture->type == E_CONTACT_PHOTO_TYPE_INLINED && picture->data.inlined.length)
        *photo = g_bytes_new (picture->data.inlined.data, picture->data.inlined.length);
      if (picture)
        e_contact_photo_free (picture);
      return contact;
    }
  else
    {
      CtEntry *entry = ct_store_lookup (quick->store, quick->uid);

      if (!entry)
        return NULL;
      if (entry->photo)
        *photo = g_bytes_ref (entry->photo);
      return entry->contact;
    }
}

static void
update_bar (Quick *quick)
{
  mark_over_photo (quick, quick->photo && header_height (quick) - quick->min_h > (quick->max_h - quick->min_h) * 0.4);
}

static void
rebuild (Quick *quick)
{
  GBytes *photo_bytes = NULL;
  EContact *contact = current_contact (quick, &photo_bytes);
  CtNameOrder order = ct_display_order (quick->settings);
  GtkWidget *child;

  if (!contact)
    return;
  g_set_object (&quick->contact, contact);
  g_free (quick->name);
  g_free (quick->phonetic);
  quick->name = ct_contact_display_name (contact, order);
  if (!*quick->name)
    {
      g_free (quick->name);
      quick->name = g_strdup (_("(No name)"));
    }
  quick->phonetic = ct_contact_phonetic_name (contact);
  if (quick->phonetic && !*quick->phonetic)
    g_clear_pointer (&quick->phonetic, g_free);
  g_clear_object (&quick->photo);
  if (photo_bytes)
    {
      quick->photo = ct_avatar_photo_now (photo_bytes);
      g_bytes_unref (photo_bytes);
    }

  while ((child = gtk_widget_get_first_child (quick->cards)))
    gtk_box_remove (GTK_BOX (quick->cards), child);
  add_contact_card (quick);
  add_about_card (quick);
  if (quick->minerva)
    {
      ct_minerva_card_update (quick->minerva, quick->name);
      gtk_box_append (GTK_BOX (quick->cards), quick->minerva);
    }
  update_star (quick);
  update_bar (quick);
  gtk_accessible_update_property (GTK_ACCESSIBLE (quick->stage), GTK_ACCESSIBLE_PROPERTY_LABEL, quick->name, -1);
  gtk_widget_queue_resize (quick->content);
  gtk_widget_queue_draw (quick->header);
}

static void
on_store_changed (CtStore *store, Quick *quick)
{
  if (quick->closing)
    return;
  if (!quick->profile && !ct_store_lookup (store, quick->uid))
    {
      /* deleted (here or elsewhere): there is nothing left to show */
      ct_window_pop (quick->window, quick->page);
      return;
    }
  rebuild (quick);
}

/* ===== coming and going ======================================================================================== */

static void
on_sheet (NeoAnim *anim, double value, gpointer data)
{
  Quick *quick = data;

  quick->sheet = value;
  /* going, the scrim fades as the sheet uncovers it (alpha × (1 − transparent height / height)) */
  if (quick->closing)
    gtk_widget_set_opacity (quick->scrim, 1 - value);
  gtk_widget_queue_allocate (quick->stage);
  if (quick->closing && value >= 1)
    ct_window_pop (quick->window, quick->page);
}

static void
on_scrim (NeoAnim *anim, double value, gpointer data)
{
  Quick *quick = data;

  gtk_widget_set_opacity (quick->scrim, value);
}

/* scrollUpForEntranceAnimation: from below the bottom straight to fully expanded, 300 ms linear_out_slow_in; the
 * scrim from 0 to 0xC8 in config_shortAnimTime */
static void
on_map (GtkWidget *stage, Quick *quick)
{
  if (quick->closing || quick->sheet == 0)
    return;
  neo_anim_start (quick->sheet_anim, 1, 0, CT_QC_ENTRANCE_MS, 0, SPONGY_LINEAR_OUT_SLOW_IN);
  neo_anim_start (quick->scrim_anim, 0, 1, CT_QC_SCRIM_FADE_MS, 0, SPONGY_LINEAR);
}

/* scrollOffBottom: 250 ms, accelerating from the drag's speed (none, for Back: t²), then finish() without an
 * animation */
static void
quick_close (Quick *quick)
{
  if (quick->closing)
    return;
  quick->closing = TRUE;
  neo_anim_stop (quick->scrim_anim);
  gtk_widget_set_can_target (quick->stage, FALSE);
  neo_anim_start (quick->sheet_anim, quick->sheet, 1, CT_QC_EXIT_MS, 0, SPONGY_ACCELERATE);
}

static gboolean
on_back (CtPage *page, gpointer data)
{
  quick_close (data);
  return TRUE;
}

/* a tap on the header below its full height: back to the full height and the cards' top (expandHeader, 300 ms) */
static void
on_expand (NeoAnim *anim, double value, gpointer data)
{
  Quick *quick = data;

  spongy_scroll_view_scroll_to (SPONGY_SCROLL_VIEW (quick->scroll), value);
}

static void
on_header_released (GtkGestureClick *gesture, int n, double x, double y, Quick *quick)
{
  double offset = spongy_scroll_view_get_offset (SPONGY_SCROLL_VIEW (quick->scroll));

  if (header_height (quick) >= quick->max_h - 0.5 || offset <= 0)
    return;
  neo_anim_start (quick->expand_anim, offset, 0, CT_QC_EXPAND_HEADER_MS, 0, SPONGY_ACCELERATE_DECELERATE);
}

static void
on_scrolled (GtkAdjustment *adjustment, Quick *quick)
{
  update_bar (quick);
  gtk_widget_queue_allocate (quick->content);
  gtk_widget_queue_draw (quick->header);
}

static void
quick_free (gpointer data)
{
  Quick *quick = data;

  g_signal_handlers_disconnect_by_data (quick->store, quick);
  g_clear_pointer (&quick->sheet_anim, neo_anim_free);
  g_clear_pointer (&quick->scrim_anim, neo_anim_free);
  g_clear_pointer (&quick->expand_anim, neo_anim_free);
  g_clear_object (&quick->contact);
  g_clear_object (&quick->photo);
  g_clear_object (&quick->minerva);
  g_free (quick->name);
  g_free (quick->phonetic);
  g_free (quick->uid);
  g_object_unref (quick->store);
  g_object_unref (quick->settings);
  g_free (quick);
}

GtkWidget *
ct_quick_new (GtkWidget *window, const char *uid)
{
  CtStore *store = ct_window_get_store (window);
  gboolean profile = g_strcmp0 (uid, CT_PROFILE_UID) == 0;
  Quick *quick;
  GtkGesture *tap;

  if (profile ? !ct_store_get_profile (store) : !ct_store_lookup (store, uid))
    {
      neo_dialog_alert (window, _("The contact doesn't exist."), NULL);
      return NULL;
    }
  quick = g_new0 (Quick, 1);
  quick->window = window;
  quick->store = g_object_ref (store);
  quick->settings = g_object_ref (ct_window_get_settings (window));
  quick->uid = g_strdup (uid);
  quick->profile = profile;
  quick->min_h = quick->max_h = BAR_H;
  quick->sheet = 1;

  quick->page = ct_page_new (window);
  ct_page_set_translucent (CT_PAGE (quick->page), TRUE);
  ct_page_set_back_handler (CT_PAGE (quick->page), on_back, quick);
  g_object_set_data_full (G_OBJECT (quick->page), "ct-quick", quick, quick_free);

  quick->stage = g_object_new (QC_TYPE_STAGE, NULL);
  QC_STAGE (quick->stage)->quick = quick;
  gtk_widget_set_vexpand (quick->stage, TRUE);
  quick->scrim = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (quick->scrim, "ct-qc-scrim");
  gtk_widget_set_opacity (quick->scrim, 0);
  gtk_widget_set_parent (quick->scrim, quick->stage);

  quick->scroll = spongy_scroll_view_new ();
  gtk_widget_add_css_class (quick->scroll, "neo-ground");   /* the list is under it */
  quick->content = g_object_new (QC_TYPE_CONTENT, NULL);
  QC_CONTENT (quick->content)->quick = quick;
  quick->cards = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (quick->cards, "neo-column");
  gtk_widget_set_parent (quick->cards, quick->content);
  quick->header = g_object_new (QC_TYPE_HEADER, NULL);
  QC_HEADER (quick->header)->quick = quick;
  make_actions (quick);
  gtk_widget_set_parent (quick->back, quick->header);
  gtk_widget_set_parent (quick->actions, quick->header);
  /* the header after the cards: drawn over them, picked before them */
  gtk_widget_set_parent (quick->header, quick->content);
  tap = gtk_gesture_click_new ();
  g_signal_connect (tap, "released", G_CALLBACK (on_header_released), quick);
  gtk_widget_add_controller (quick->header, GTK_EVENT_CONTROLLER (tap));
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (quick->scroll), quick->content);
  gtk_widget_set_parent (quick->scroll, quick->stage);
  g_signal_connect (spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (quick->scroll)), "value-changed",
                    G_CALLBACK (on_scrolled), quick);
  gtk_box_append (GTK_BOX (quick->page), quick->stage);

  quick->sheet_anim = neo_anim_new (quick->stage, on_sheet, quick);
  quick->scrim_anim = neo_anim_new (quick->stage, on_scrim, quick);
  quick->expand_anim = neo_anim_new (quick->stage, on_expand, quick);
  g_signal_connect_after (quick->stage, "map", G_CALLBACK (on_map), quick);

  g_signal_connect (store, "changed", G_CALLBACK (on_store_changed), quick);
  if (profile)
    g_signal_connect (store, "profile-changed", G_CALLBACK (on_store_changed), quick);
  /* not for "My info": Minerva's owner is a person of her own, not a contact's */
  quick->minerva = profile ? NULL : ct_minerva_card_new (window, uid);
  if (quick->minerva)
    g_object_ref_sink (quick->minerva);
  rebuild (quick);
  return quick->page;
}
