/* Call history: see call-history.h. The rules are CallLogActivity's; the tabs are ViewPagerTabs' and
 * ViewPagerTabStrip's (dialer/contacts/common/list); the geometry is measured on still:dialer-call-history and
 * still:dialer-call-history-menu (spec §5.6). */
#include "call-history.h"
#include "call-stats.h"
#include "calls-client.h"
#include "recents-page.h"

#include <glib/gi18n.h>
#include <neo.h>
#include <math.h>

#define TAB_HEIGHT      48
#define TAB_PAD         10
#define UNDERLINE       3
#define PAGE_MS         200     /* ViewPager.setCurrentItem(smooth) to the next page at rest: (1 + 1) × 100 ms */
#define FLING_VELOCITY  400     /* ViewPager's MIN_FLING_VELOCITY, dp/s */

enum { PAGE_ALL, PAGE_MISSED, PAGE_STATS, N_PAGES };

/* ---- the tab strip: the tabs, and the underline under the selected one -------------------------------------- */

#define HISTORY_TYPE_TABS (history_tabs_get_type ())
G_DECLARE_FINAL_TYPE (HistoryTabs, history_tabs, HISTORY, TABS, GtkWidget)

struct _HistoryTabs
{
  GtkWidget parent;
  GtkWidget *tabs[N_PAGES];     /* the pressables; their labels carry "selected" */
  NeoAnim *anim;
  double position;              /* the underline's page: between two while the pages slide */
};

G_DEFINE_FINAL_TYPE (HistoryTabs, history_tabs, GTK_TYPE_WIDGET)

enum { TABS_SELECTED, N_TABS_SIGNALS };
static guint tabs_signals[N_TABS_SIGNALS];

/* ViewPagerTabStrip.onDraw: the underline spans the selected tab, both its ends moving toward the next tab's
 * while the pager scrolls */
static void
history_tabs_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  HistoryTabs *self = HISTORY_TABS (widget);
  int from = CLAMP ((int) floor (self->position), 0, N_PAGES - 1), to = MIN (from + 1, N_PAGES - 1);
  double t = self->position - from;
  GdkRGBA color = neo_color (NEO_PRIMARY);
  graphene_rect_t a, b;
  double left, right;

  GTK_WIDGET_CLASS (history_tabs_parent_class)->snapshot (widget, snapshot);
  if (!gtk_widget_compute_bounds (self->tabs[from], widget, &a)
      || !gtk_widget_compute_bounds (self->tabs[to], widget, &b))
    return;
  left = a.origin.x + (b.origin.x - a.origin.x) * t;
  right = a.origin.x + a.size.width + (b.origin.x + b.size.width - a.origin.x - a.size.width) * t;
  gtk_snapshot_append_color (snapshot, &color,
                             &GRAPHENE_RECT_INIT (left, gtk_widget_get_height (widget) - UNDERLINE, right - left,
                                                  UNDERLINE));
}

static void
on_tabs_anim (NeoAnim *anim, double value, gpointer data)
{
  HistoryTabs *self = data;

  self->position = value;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

/* the selected tab's text takes the accent at once; the underline follows the page as it slides */
static void
history_tabs_select (HistoryTabs *self, int page)
{
  for (int i = 0; i < N_PAGES; i++)
    {
      GtkWidget *label = neo_pressable_get_child (NEO_PRESSABLE (self->tabs[i]));

      if (i == page)
        gtk_widget_add_css_class (label, "neo-accent");
      else
        gtk_widget_remove_css_class (label, "neo-accent");
    }
  neo_anim_start (self->anim, self->position, page, PAGE_MS, 0, SPONGY_DECELERATE_QUINT);
}

static void
on_tab_clicked (GtkWidget *tab, HistoryTabs *self)
{
  g_signal_emit (self, tabs_signals[TABS_SELECTED], 0, GPOINTER_TO_INT (g_object_get_data (G_OBJECT (tab), "page")));
}

static void
history_tabs_dispose (GObject *object)
{
  HistoryTabs *self = HISTORY_TABS (object);

  g_clear_pointer (&self->anim, neo_anim_free);
  for (int i = 0; i < N_PAGES; i++)
    g_clear_pointer (&self->tabs[i], gtk_widget_unparent);
  G_OBJECT_CLASS (history_tabs_parent_class)->dispose (object);
}

static void
history_tabs_class_init (HistoryTabsClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = history_tabs_dispose;
  widget_class->snapshot = history_tabs_snapshot;
  /* the tabs are WRAP_CONTENT with weight 1: each its text and padding, plus an equal share of what is left over
   * (so they are not equally wide), which is how a box shares out room among children that expand */
  gtk_widget_class_set_layout_manager_type (widget_class, GTK_TYPE_BOX_LAYOUT);
  gtk_widget_class_set_css_name (widget_class, "history-tabs");
  gtk_widget_class_set_accessible_role (widget_class, GTK_ACCESSIBLE_ROLE_TAB_LIST);
  tabs_signals[TABS_SELECTED] = g_signal_new ("selected", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                              NULL, NULL, G_TYPE_NONE, 1, G_TYPE_INT);
}

static void
history_tabs_init (HistoryTabs *self)
{
  const char *titles[N_PAGES] = { _("All"), _("Missed"), _("Statistics") };

  gtk_widget_set_size_request (GTK_WIDGET (self), -1, TAB_HEIGHT);
  self->anim = neo_anim_new (GTK_WIDGET (self), on_tabs_anim, self);
  for (int i = 0; i < N_PAGES; i++)
    {
      GtkWidget *label = gtk_label_new (titles[i]);

      gtk_widget_add_css_class (label, "history-tab");
      gtk_widget_set_margin_start (label, TAB_PAD);
      gtk_widget_set_margin_end (label, TAB_PAD);
      /* selectableItemBackground on each tab */
      self->tabs[i] = neo_pressable_new (label);
      neo_pressable_set_ripple (NEO_PRESSABLE (self->tabs[i]), NEO_RIPPLE_BOUNDED, 0);
      gtk_widget_set_hexpand (self->tabs[i], TRUE);
      g_object_set_data (G_OBJECT (self->tabs[i]), "page", GINT_TO_POINTER (i));
      g_signal_connect (self->tabs[i], "clicked", G_CALLBACK (on_tab_clicked), self);
      gtk_widget_set_parent (self->tabs[i], GTK_WIDGET (self));
    }
  history_tabs_select (self, PAGE_ALL);
  neo_anim_finish (self->anim);
}

/* ---- the screen ---------------------------------------------------------------------------------------------- */

struct _CallHistory
{
  GtkWidget parent;
  GtkWidget *box;               /* the bar, the tabs, the pages */
  GtkWidget *overflow;
  HistoryTabs *tabs;
  GtkWidget *stack, *pages[N_PAGES];
  int page;
};

G_DEFINE_FINAL_TYPE (CallHistory, call_history, GTK_TYPE_WIDGET)

enum { CLOSED, EDIT_NUMBER, SHOW_DETAILS, SHOW_SCREEN, N_SIGNALS };
static guint signals[N_SIGNALS];

static void update_overflow (CallHistory *self);

static void
show_page (CallHistory *self, int page)
{
  if (page < 0 || page >= N_PAGES || page == self->page)
    return;
  /* onPageSelected: going to All or Missed marks the missed calls seen and takes their notification away (only a
   * change of page does; opening the screen does not); going to Statistics does not */
  if (page != PAGE_STATS)
    calls_client_mark_missed_read (calls_client_get ());
  gtk_stack_set_transition_type (GTK_STACK (self->stack), page > self->page ? GTK_STACK_TRANSITION_TYPE_SLIDE_LEFT
                                                                            : GTK_STACK_TRANSITION_TYPE_SLIDE_RIGHT);
  self->page = page;
  gtk_stack_set_visible_child (GTK_STACK (self->stack), self->pages[page]);
  history_tabs_select (self->tabs, page);
  update_overflow (self);
}

static void
on_tab_selected (HistoryTabs *tabs, int page, CallHistory *self)
{
  show_page (self, page);
}

/* a fling sideways goes to the page next to this one (the lists give a sideways drag up, spongy-gtk.c) */
static void
on_swipe (GtkGestureSwipe *swipe, double vx, double vy, CallHistory *self)
{
  if (fabs (vx) < FLING_VELOCITY || fabs (vx) < 2 * fabs (vy))
    return;
  show_page (self, self->page + (vx < 0 ? 1 : -1));
}

static void
on_back (GtkWidget *button, CallHistory *self)
{
  g_signal_emit (self, signals[CLOSED], 0);
}

static gboolean
on_key (GtkEventControllerKey *keys, guint keyval, guint keycode, GdkModifierType state, CallHistory *self)
{
  if (keyval != GDK_KEY_Escape && keyval != GDK_KEY_Back)
    return FALSE;
  g_signal_emit (self, signals[CLOSED], 0);
  return TRUE;
}

static void
on_clear_response (NeoDialog *dialog, int response, gpointer data)
{
  /* OK: the missed-call notifications go, then every row (the service does both). The "Clearing call history…"
   * progress dialog is left out: it is one DELETE here, and would only flash */
  if (response == NEO_RESPONSE_OK)
    calls_client_clear_call_log (calls_client_get ());
}

/* ClearCallLogDialog (spec §5.7.3) */
static void
on_clear (gpointer data)
{
  CallHistory *self = data;
  NeoDialog *dialog = neo_dialog_new (_("Clear call history?"));

  neo_dialog_set_message (dialog, _("This will delete all calls from your history"));
  neo_dialog_add_button (dialog, _("Cancel"), NEO_RESPONSE_CANCEL);
  neo_dialog_add_button (dialog, _("OK"), NEO_RESPONSE_OK);
  g_signal_connect (dialog, "response", G_CALLBACK (on_clear_response), NULL);
  neo_dialog_present (dialog, GTK_WIDGET (self));
}

static void
on_sort (gpointer data)
{
  CallHistory *self = data;
  CallStats *stats = CALL_STATS (self->pages[PAGE_STATS]);

  call_stats_set_sort_by_duration (stats, !call_stats_get_sort_by_duration (stats));
}

static gboolean
has_calls (CallHistory *self)
{
  return recents_page_has_calls (RECENTS_PAGE (self->pages[PAGE_ALL]));
}

/* call_log_options, and on Statistics call_stats_options before it (its items come first, orderInCategory 0 to
 * 1): the sort it is not sorted by. "Adjust time range" and "Reset time range" are left out (no time range) */
static void
on_overflow (CallHistory *self)
{
  NeoMenu *menu = neo_menu_new ();

  if (self->page == PAGE_STATS)
    neo_menu_append (menu, call_stats_get_sort_by_duration (CALL_STATS (self->pages[PAGE_STATS]))
                                      ? _("Sort by call count") : _("Sort by call duration"), on_sort, self);
  if (has_calls (self))
    neo_menu_append (menu, _("Clear call history"), on_clear, self);
  neo_menu_present (menu, self->overflow, NEO_MENU_END);
}

/* "Clear call history" only while the log has calls (onPrepareOptionsMenu); Statistics always has its sort; with no
 * item there is no overflow */
static void
update_overflow (CallHistory *self)
{
  gtk_widget_set_visible (self->overflow, self->page == PAGE_STATS || has_calls (self));
}

static void
on_edit_number (CallHistory *self, const char *number)
{
  g_signal_emit (self, signals[EDIT_NUMBER], 0, number);
}

static void
on_show_details (CallHistory *self, const char *number, int presentation, GArray *ids)
{
  g_signal_emit (self, signals[SHOW_DETAILS], 0, number, presentation, ids);
}

static void
on_show_screen (CallHistory *self, GtkWidget *screen)
{
  g_signal_emit (self, signals[SHOW_SCREEN], 0, screen);
}

static void
call_history_dispose (GObject *object)
{
  CallHistory *self = CALL_HISTORY (object);

  g_clear_pointer (&self->box, gtk_widget_unparent);
  G_OBJECT_CLASS (call_history_parent_class)->dispose (object);
}

static void
call_history_class_init (CallHistoryClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = call_history_dispose;
  gtk_widget_class_set_layout_manager_type (widget_class, GTK_TYPE_BIN_LAYOUT);
  gtk_widget_class_set_css_name (widget_class, "call-history");
  signals[CLOSED] = g_signal_new ("closed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                  G_TYPE_NONE, 0);
  signals[EDIT_NUMBER] = g_signal_new ("edit-number", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                       NULL, G_TYPE_NONE, 1, G_TYPE_STRING);
  signals[SHOW_DETAILS] = g_signal_new ("show-details", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                        NULL, G_TYPE_NONE, 3, G_TYPE_STRING, G_TYPE_INT, G_TYPE_ARRAY);
  signals[SHOW_SCREEN] = g_signal_new ("show-screen", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                       NULL, G_TYPE_NONE, 1, GTK_TYPE_WIDGET);
}

static void
call_history_init (CallHistory *self)
{
}

static GtkWidget *
make_bar (CallHistory *self)
{
  GtkWidget *bar = neo_header_new (_("Call History"), FALSE);

  neo_header_add_back (bar, G_CALLBACK (on_back), self);
  self->overflow = neo_icon_button_new ("dialer-more-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->overflow), GTK_ACCESSIBLE_PROPERTY_LABEL, _("More options"),
                                  -1);
  gtk_widget_set_visible (self->overflow, FALSE);
  g_signal_connect_swapped (self->overflow, "clicked", G_CALLBACK (on_overflow), self);
  gtk_box_append (GTK_BOX (bar), self->overflow);
  return bar;
}

GtkWidget *
call_history_new (Contacts *contacts, NeoSnackbar *snackbar)
{
  CallHistory *self = g_object_new (CALL_TYPE_HISTORY, NULL);
  GtkEventController *keys = gtk_event_controller_key_new ();
  GtkGesture *swipe = gtk_gesture_swipe_new ();

  gtk_widget_add_css_class (GTK_WIDGET (self), "neo-ground");
  self->box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_set_parent (self->box, GTK_WIDGET (self));
  gtk_box_append (GTK_BOX (self->box), make_bar (self));

  self->tabs = g_object_new (HISTORY_TYPE_TABS, NULL);
  g_signal_connect (self->tabs, "selected", G_CALLBACK (on_tab_selected), self);
  gtk_box_append (GTK_BOX (self->box), GTK_WIDGET (self->tabs));

  self->stack = gtk_stack_new ();
  gtk_stack_set_transition_duration (GTK_STACK (self->stack), PAGE_MS);
  gtk_widget_set_vexpand (self->stack, TRUE);
  for (int i = 0; i < N_PAGES; i++)
    {
      if (i == PAGE_STATS)
        {
          self->pages[i] = call_stats_new (contacts, snackbar);
          g_signal_connect_swapped (self->pages[i], "show-screen", G_CALLBACK (on_show_screen), self);
        }
      else
        {
          self->pages[i] = recents_page_new_history (contacts, snackbar, i == PAGE_MISSED);
          g_signal_connect_swapped (self->pages[i], "show-details", G_CALLBACK (on_show_details), self);
        }
      g_signal_connect_swapped (self->pages[i], "edit-number", G_CALLBACK (on_edit_number), self);
      gtk_stack_add_child (GTK_STACK (self->stack), self->pages[i]);
    }
  g_signal_connect_swapped (self->pages[PAGE_ALL], "loaded", G_CALLBACK (update_overflow), self);
  gtk_box_append (GTK_BOX (self->box), self->stack);
  self->page = PAGE_ALL;

  gtk_gesture_single_set_touch_only (GTK_GESTURE_SINGLE (swipe), FALSE);
  g_signal_connect (swipe, "swipe", G_CALLBACK (on_swipe), self);
  gtk_widget_add_controller (self->stack, GTK_EVENT_CONTROLLER (swipe));
  g_signal_connect (keys, "key-pressed", G_CALLBACK (on_key), self);
  gtk_widget_add_controller (GTK_WIDGET (self), keys);
  gtk_widget_set_focusable (GTK_WIDGET (self), TRUE);
  return GTK_WIDGET (self);
}
