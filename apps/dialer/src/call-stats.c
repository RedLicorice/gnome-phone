/* Call statistics: see call-stats.h. The rules are CallStatsFragment's, CallStatsAdapter's, CallStatsDetails' and
 * CallStatsQueryHandler's (dialer/callstats); the pages are libneo's (neo-parts.h). */
#include "call-stats.h"
#include "avatar.h"
#include "call-log.h"
#include "calls-client.h"
#include "call-details.h"
#include "phone.h"
#include "phone-number.h"
#include "dialer-window.h"

#include <glib/gi18n.h>
#include <neo.h>
#include <math.h>
#include <spongy-gtk.h>
#include <string.h>

#define PHOTO           40
#define BAR             6       /* a bar's height */
#define BAR_MARGIN      6
#define TYPE_ICON       16
#define PAD_X           20      /* a card's own padding (.neo-row) */
#define PAD_Y           16

static const char *
country (void)
{
  const char *country = calls_client_get_country (calls_client_get ());

  return country && *country ? country : phone_number_locale_country ();
}

static GtkWidget *
text_label (const char *text, const char *css_class)
{
  GtkWidget *label = gtk_label_new (text);

  gtk_label_set_xalign (GTK_LABEL (label), 0);
  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
  gtk_label_set_single_line_mode (GTK_LABEL (label), TRUE);
  gtk_widget_add_css_class (label, css_class);
  return label;
}

/* ---- a number's calls (CallStatsDetails) -------------------------------------------------------------------- */

typedef struct
{
  char *number;                 /* as the log has it, from the newest call; "" for a withheld one */
  Presentation presentation;
  gint64 in_duration, out_duration;
  guint in_count, out_count, missed_count, blocked_count;
} Stat;

static Stat *
stat_copy (const Stat *stat)
{
  Stat *copy = g_memdup2 (stat, sizeof *stat);

  copy->number = g_strdup (stat->number);
  return copy;
}

static void
stat_free (Stat *stat)
{
  if (!stat)
    return;
  g_free (stat->number);
  g_free (stat);
}

static gint64
stat_duration (const Stat *stat)
{
  return stat->in_duration + stat->out_duration;
}

static guint
stat_count (const Stat *stat)
{
  return stat->in_count + stat->out_count + stat->missed_count + stat->blocked_count;
}

/* addTimeOrMissed: what is counted is an incoming, an outgoing, a missed or a blocked call; a declined call, a
 * voicemail or one answered on another device counts for nothing */
static void
stat_add (Stat *stat, CallType type, gint64 duration)
{
  switch (type)
    {
    case CALL_TYPE_INCOMING:
      stat->in_count++;
      stat->in_duration += duration;
      break;
    case CALL_TYPE_OUTGOING:
      stat->out_count++;
      stat->out_duration += duration;
      break;
    case CALL_TYPE_MISSED:
      stat->missed_count++;
      break;
    case CALL_TYPE_BLOCKED:
      stat->blocked_count++;
      break;
    default:
      break;
    }
}

static void
stat_merge (Stat *into, const Stat *other)
{
  into->in_duration += other->in_duration;
  into->out_duration += other->out_duration;
  into->in_count += other->in_count;
  into->out_count += other->out_count;
  into->missed_count += other->missed_count;
  into->blocked_count += other->blocked_count;
}

/* the number is shown as a name and can be called (PhoneNumberHelper.canPlaceCallsTo) */
static gboolean
stat_callable (const Stat *stat)
{
  return *stat->number && !phone_number_presentation_name (phone_number_presentation (stat->number,
                                                                                      stat->presentation));
}

/* getRequestedDuration / getRequestedCount with no call-type filter */
static double
stat_value (const Stat *stat, gboolean by_duration)
{
  return by_duration ? (double) stat_duration (stat) : (double) stat_count (stat);
}

/* ---- the words (CallStatsListItemViewHolder.getCallCountString, getDurationString) -------------------------- */

static char *
count_string (guint count)
{
  return g_strdup_printf (ngettext ("%d call", "%d calls", count), (int) count);
}

/* "1 hr 5 mins 3 secs", the parts that are not 0; without the seconds, rounded to the minute. As Lineage rounds,
 * 59 min 30 s comes out as "1 hr 60 mins": the hour goes up and the minutes stay */
static char *
duration_string (gint64 duration, gboolean with_seconds)
{
  int hours = (int) (duration / 3600), minutes, seconds;
  gboolean show_hours, show_minutes, show_seconds;
  GString *text = g_string_new (NULL);

  duration -= (gint64) hours * 3600;
  minutes = (int) (duration / 60);
  seconds = (int) (duration - (gint64) minutes * 60);
  if (!with_seconds)
    {
      if (seconds >= 30)
        minutes++;
      if (minutes >= 60)
        hours++;
    }
  show_hours = hours > 0;
  show_minutes = minutes > 0 || (!with_seconds && hours == 0);
  show_seconds = with_seconds && (seconds > 0 || (hours == 0 && minutes == 0));
  /* call_stats_duration: the parts in that order, a space between */
  if (show_hours)
    g_string_append_printf (text, ngettext ("%d hr", "%d hrs", hours), hours);
  if (show_minutes)
    {
      if (text->len)
        g_string_append_c (text, ' ');
      g_string_append_printf (text, ngettext ("%d min", "%d mins", minutes), minutes);
    }
  if (show_seconds)
    {
      if (text->len)
        g_string_append_c (text, ' ');
      g_string_append_printf (text, ngettext ("%d sec", "%d secs", seconds), seconds);
    }
  return g_string_free (text, FALSE);
}

/* Math.round on a float: halves go up */
static int
round_half_up (double value)
{
  return (int) floor (value + 0.5);
}

/* ---- LinearColorBar ------------------------------------------------------------------------------------------ */

#define STATS_TYPE_BAR (stats_bar_get_type ())
G_DECLARE_FINAL_TYPE (StatsBar, stats_bar, STATS, BAR, GtkWidget)

struct _StatsBar
{
  GtkWidget parent;
  double ratios[4];             /* incoming, outgoing, missed, blocked: shares of the width */
};

G_DEFINE_FINAL_TYPE (StatsBar, stats_bar, GTK_TYPE_WIDGET)

/* a kind of call's colour in the look: its tint, as Call details' badges have */
static GdkRGBA
call_color (CallType type)
{
  GdkRGBA tint = neo_tint_color (type == CALL_TYPE_INCOMING ? "blue" : type == CALL_TYPE_OUTGOING ? "green"
                                 : type == CALL_TYPE_MISSED ? "red" : "grey");

  return neo_theme_tint (&tint);
}

/* LinearColorBar.onDraw: the four parts from the start, each end cut to the whole pixel, then the rest of the
 * width in the background colour, all inside a pill (the clip path's radius is half the height) */
static void
stats_bar_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  StatsBar *self = STATS_BAR (widget);
  /* incoming, outgoing, missed and blocked calls, as the arrows beside the numbers under the bar; the rest is its track */
  GdkRGBA colors[5] = { call_color (CALL_TYPE_INCOMING), call_color (CALL_TYPE_OUTGOING),
                        call_color (CALL_TYPE_MISSED), call_color (CALL_TYPE_BLOCKED),
                        neo_color_alpha (NEO_ON_SURFACE, 0.12f) };
  double width = gtk_widget_get_width (widget), height = gtk_widget_get_height (widget);
  int scale = neo_device_scale (widget), pixels = (int) round (width * scale), left = 0, right = 0;
  GskRoundedRect clip;

  if (width <= 0 || height <= 0)
    return;
  gsk_rounded_rect_init_from_rect (&clip, &GRAPHENE_RECT_INIT (0, 0, width, height), height / 2);
  gtk_snapshot_push_rounded_clip (snapshot, &clip);
  for (int i = 0; i < 5; i++)
    {
      right = i < 4 ? right + (int) (pixels * self->ratios[i]) : pixels;
      if (left >= right)
        continue;
      gtk_snapshot_append_color (snapshot, &colors[i],
                                 &GRAPHENE_RECT_INIT ((double) left / scale, 0, (double) (right - left) / scale,
                                                      height));
      left = right;
    }
  gtk_snapshot_pop (snapshot);
}

static void
stats_bar_class_init (StatsBarClass *klass)
{
  GTK_WIDGET_CLASS (klass)->snapshot = stats_bar_snapshot;
  gtk_widget_class_set_css_name (GTK_WIDGET_CLASS (klass), "stats-bar");
}

static void
stats_bar_init (StatsBar *self)
{
}

static GtkWidget *
stats_bar_new (int height, int margin, double incoming, double outgoing, double missed, double blocked)
{
  StatsBar *self = g_object_new (STATS_TYPE_BAR, NULL);

  self->ratios[0] = isfinite (incoming) ? incoming : 0;
  self->ratios[1] = isfinite (outgoing) ? outgoing : 0;
  self->ratios[2] = isfinite (missed) ? missed : 0;
  self->ratios[3] = isfinite (blocked) ? blocked : 0;
  gtk_widget_set_size_request (GTK_WIDGET (self), -1, height);
  gtk_widget_set_hexpand (GTK_WIDGET (self), TRUE);
  gtk_widget_set_margin_top (GTK_WIDGET (self), margin);
  gtk_widget_set_margin_bottom (GTK_WIDGET (self), margin);
  return GTK_WIDGET (self);
}

/* ---- a number's statistics (CallStatsDetailActivity) -------------------------------------------------------- */

#define STATS_TYPE_DETAIL (stats_detail_get_type ())
G_DECLARE_FINAL_TYPE (StatsDetail, stats_detail, STATS, DETAIL, GtkWidget)

struct _StatsDetail
{
  GtkWidget parent;
  GtkWidget *page, *caller;     /* the page (neo-parts.h), the caller's card */
  Contacts *contacts;
  NeoSnackbar *snackbar;
  Stat *stat, *total;           /* the number's and every number's, as they were when it opened */
};

G_DEFINE_FINAL_TYPE (StatsDetail, stats_detail, GTK_TYPE_WIDGET)

enum { DETAIL_CLOSED, DETAIL_EDIT_NUMBER, N_DETAIL_SIGNALS };
static guint detail_signals[N_DETAIL_SIGNALS];

static void
detail_close (StatsDetail *self)
{
  g_signal_emit (self, detail_signals[DETAIL_CLOSED], 0);
}

static void
on_detail_dialed (guint id, const GError *error, gpointer data)
{
  StatsDetail *self = data;

  if (error)
    dialer_call_failed (GTK_WIDGET (self), error);
  else
    phone_start_app (INCALL_APP_ID);
  g_object_unref (self);
}

/* the call button: a voice call at once (CallIntentBuilder, CALL_LOG) */
static void
on_detail_call (StatsDetail *self)
{
  calls_client_dial (calls_client_get (), self->stat->number, on_detail_dialed, g_object_ref (self));
}

/* a line of a card (call_stats_detail_line.xml): the call type's small icon, "Incoming: 1 min", the percent */
static GtkWidget *
detail_line (CallType type, const char *value, int percent)
{
  static const struct { CallType type; const char *icon, *tint, *format; } kinds[] = {
    { CALL_TYPE_INCOMING, "dialer-call-received-symbolic", "neo-tint-blue", N_("Incoming: %s") },
    { CALL_TYPE_OUTGOING, "dialer-call-made-symbolic", "neo-tint-green", N_("Outgoing: %s") },
    { CALL_TYPE_MISSED, "dialer-call-missed-symbolic", "neo-tint-red", N_("Missed: %s") },
    { CALL_TYPE_BLOCKED, "dialer-block-symbolic", "neo-tint-grey", N_("Blocked: %s") },
  };
  GtkWidget *line = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *icon, *label;
  g_autofree char *text = NULL;
  guint i;

  for (i = 0; i < G_N_ELEMENTS (kinds) - 1 && kinds[i].type != type; i++)
    ;
  text = g_strdup_printf (_(kinds[i].format), value);
  gtk_widget_set_margin_top (line, 8);

  icon = gtk_image_new_from_icon_name (kinds[i].icon);
  gtk_image_set_pixel_size (GTK_IMAGE (icon), TYPE_ICON);
  gtk_widget_set_valign (icon, GTK_ALIGN_CENTER);
  gtk_widget_set_margin_end (icon, 8);
  gtk_widget_add_css_class (icon, "neo-glyph");
  gtk_widget_add_css_class (icon, kinds[i].tint);
  gtk_box_append (GTK_BOX (line), icon);

  label = text_label (text, "stats-line");
  gtk_widget_set_hexpand (label, TRUE);
  gtk_widget_set_valign (label, GTK_ALIGN_BASELINE_FILL);
  gtk_box_append (GTK_BOX (line), label);
  if (percent >= 0)
    {
      g_autofree char *shown = g_strdup_printf (_("%d%%"), percent);
      GtkWidget *right = text_label (shown, "neo-row-sub");

      gtk_label_set_ellipsize (GTK_LABEL (right), PANGO_ELLIPSIZE_NONE);
      gtk_widget_set_valign (right, GTK_ALIGN_BASELINE_FILL);
      gtk_widget_set_margin_start (right, 8);
      gtk_box_append (GTK_BOX (line), right);
    }
  return line;
}

/* DetailLine.updateFromDurations: none for a type never talked on */
static void
add_duration_line (GtkWidget *lines, CallType type, gint64 duration, gint64 total)
{
  g_autofree char *value = NULL;

  if (duration == 0)
    return;
  value = duration_string (duration, TRUE);
  gtk_box_append (GTK_BOX (lines), detail_line (type, value, round_half_up (100.0 * duration / total)));
}

/* DetailLine.updateFromCounts */
static void
add_count_line (GtkWidget *lines, CallType type, guint count, guint total)
{
  g_autofree char *value = NULL;

  if (count == 0 && total > 0)
    return;
  value = count_string (count);
  gtk_box_append (GTK_BOX (lines), detail_line (type, value, total ? round_half_up (100.0 * count / total) : 0));
}

/* DetailLine.updateAsAverage: no percent */
static void
add_average_line (GtkWidget *lines, CallType type, gint64 duration, guint count)
{
  g_autofree char *value = NULL;

  if (count == 0)
    return;
  value = duration_string (round_half_up ((double) duration / count), TRUE);
  gtk_box_append (GTK_BOX (lines), detail_line (type, value, -1));
}

/* "Of total" or "This number" at the start of a line, the value at its end, on one baseline */
static GtkWidget *
total_line (const char *title, const char *value)
{
  GtkWidget *line = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *start = text_label (title, "stats-line");
  GtkWidget *end = text_label (value, "stats-line");

  gtk_widget_set_hexpand (start, TRUE);
  gtk_widget_set_valign (start, GTK_ALIGN_BASELINE_FILL);
  gtk_label_set_ellipsize (GTK_LABEL (end), PANGO_ELLIPSIZE_NONE);
  gtk_widget_set_valign (end, GTK_ALIGN_BASELINE_FILL);
  gtk_box_append (GTK_BOX (line), start);
  gtk_box_append (GTK_BOX (line), end);
  return line;
}

/* a card under its heading, for what is no row: bars and their numbers */
static void
make_card (GtkWidget *content, const char *title, GtkWidget **inside)
{
  gtk_box_append (GTK_BOX (content), neo_group_title_new (title));
  *inside = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (*inside, "neo-card");
  gtk_widget_add_css_class (*inside, "neo-group");
  gtk_widget_add_css_class (*inside, "stats-card");
  gtk_box_append (GTK_BOX (content), *inside);
}

/* the three cards */
static void
make_cards (StatsDetail *self, GtkWidget *page)
{
  const Stat *stat = self->stat, *total = self->total;
  gint64 duration = stat_duration (stat), all_duration = stat_duration (total);
  guint count = stat_count (stat), all_count = stat_count (total);
  GtkWidget *content, *lines;

  /* none for a number never talked to */
  if (duration != 0)
    {
      g_autofree char *of_total = duration_string (all_duration, TRUE);
      g_autofree char *this_number = duration_string (duration, TRUE);

      make_card (page, _("Call durations"), &content);
      gtk_box_append (GTK_BOX (content), total_line (_("Of total"), of_total));
      gtk_box_append (GTK_BOX (content),
                      stats_bar_new (BAR, BAR_MARGIN, (double) stat->in_duration / all_duration,
                                     (double) stat->out_duration / all_duration, 0, 0));
      gtk_box_append (GTK_BOX (content), total_line (_("This number"), this_number));
      gtk_box_append (GTK_BOX (content),
                      stats_bar_new (BAR, BAR_MARGIN, (double) stat->in_duration / duration,
                                     (double) stat->out_duration / duration, 0, 0));
      lines = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
      gtk_widget_set_margin_top (lines, 4);
      add_duration_line (lines, CALL_TYPE_INCOMING, stat->in_duration, duration);
      add_duration_line (lines, CALL_TYPE_OUTGOING, stat->out_duration, duration);
      gtk_box_append (GTK_BOX (content), lines);
    }

  make_card (page, _("Call count"), &content);
  {
    g_autofree char *of_total = count_string (all_count);
    g_autofree char *this_number = count_string (count);

    gtk_box_append (GTK_BOX (content), total_line (_("Of total"), of_total));
    gtk_box_append (GTK_BOX (content),
                    stats_bar_new (BAR, BAR_MARGIN, (double) stat->in_count / all_count,
                                   (double) stat->out_count / all_count, (double) stat->missed_count / all_count,
                                   (double) stat->blocked_count / all_count));
    gtk_box_append (GTK_BOX (content), total_line (_("This number"), this_number));
    gtk_box_append (GTK_BOX (content),
                    stats_bar_new (BAR, BAR_MARGIN, (double) stat->in_count / count,
                                   (double) stat->out_count / count, (double) stat->missed_count / count,
                                   (double) stat->blocked_count / count));
    lines = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_margin_top (lines, 4);
    add_count_line (lines, CALL_TYPE_INCOMING, stat->in_count, count);
    add_count_line (lines, CALL_TYPE_OUTGOING, stat->out_count, count);
    add_count_line (lines, CALL_TYPE_MISSED, stat->missed_count, count);
    add_count_line (lines, CALL_TYPE_BLOCKED, stat->blocked_count, count);
    gtk_box_append (GTK_BOX (content), lines);
  }

  if (duration == 0)
    return;
  make_card (page, _("Average call duration"), &content);
  add_average_line (content, CALL_TYPE_INCOMING, stat->in_duration, stat->in_count);
  add_average_line (content, CALL_TYPE_OUTGOING, stat->out_duration, stat->out_count);
}

/* ClipboardUtils.copyText with its toast */
static void
on_detail_copy (GtkWidget *row, gpointer data)
{
  StatsDetail *self = data;

  gdk_clipboard_set_text (gtk_widget_get_clipboard (GTK_WIDGET (self)), self->stat->number);
  neo_snackbar_show (self->snackbar, _("Text copied"), NULL, NULL, NULL, NEO_SNACKBAR_SHORT);
}

/* ACTION_DIAL: the dialpad with the number, in the main screen */
static void
on_detail_edit (GtkWidget *row, gpointer data)
{
  StatsDetail *self = data;

  g_signal_emit (self, detail_signals[DETAIL_EDIT_NUMBER], 0, self->stat->number);
}

/* for a number that can be called; a SIP address has no Edit number before call */
static void
add_actions (StatsDetail *self, GtkWidget *content)
{
  GtkWidget *group;

  if (!stat_callable (self->stat))
    return;
  group = neo_group_new (content, NULL);
  neo_row_on_activate (neo_row_new (group, "dialer-copy-symbolic", "blue", _("Copy number"), NULL), on_detail_copy, self);
  if (!strchr (self->stat->number, '@'))
    neo_row_on_activate (neo_row_new (group, "dialer-edit-symbolic", "orange", _("Edit number before call"), NULL),
                         on_detail_edit, self);
}

/* the caller, and again when a contact was added or changed */
static void
show_caller (StatsDetail *self)
{
  caller_card_fill (self->caller, self->contacts, self->stat->number, self->stat->presentation,
                    G_CALLBACK (on_detail_call), self);
}

static gboolean
on_detail_key (GtkEventControllerKey *keys, guint keyval, guint keycode, GdkModifierType state, StatsDetail *self)
{
  if (keyval != GDK_KEY_Escape && keyval != GDK_KEY_Back)
    return FALSE;
  detail_close (self);
  return TRUE;
}

static void
on_detail_back (GtkWidget *button, StatsDetail *self)
{
  detail_close (self);
}

static void
stats_detail_dispose (GObject *object)
{
  StatsDetail *self = STATS_DETAIL (object);

  if (self->contacts)
    g_signal_handlers_disconnect_by_data (self->contacts, self);
  g_clear_object (&self->contacts);
  g_clear_pointer (&self->page, gtk_widget_unparent);
  g_clear_pointer (&self->stat, stat_free);
  g_clear_pointer (&self->total, stat_free);
  G_OBJECT_CLASS (stats_detail_parent_class)->dispose (object);
}

static void
stats_detail_class_init (StatsDetailClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = stats_detail_dispose;
  gtk_widget_class_set_layout_manager_type (widget_class, GTK_TYPE_BIN_LAYOUT);
  gtk_widget_class_set_css_name (widget_class, "call-stats-detail");
  detail_signals[DETAIL_CLOSED] = g_signal_new ("closed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                                NULL, NULL, G_TYPE_NONE, 0);
  detail_signals[DETAIL_EDIT_NUMBER] = g_signal_new ("edit-number", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0,
                                                     NULL, NULL, NULL, G_TYPE_NONE, 1, G_TYPE_STRING);
}

static void
stats_detail_init (StatsDetail *self)
{
}

static GtkWidget *
stats_detail_new (Contacts *contacts, NeoSnackbar *snackbar, const Stat *stat, const Stat *total)
{
  StatsDetail *self = g_object_new (STATS_TYPE_DETAIL, NULL);
  GtkEventController *keys = gtk_event_controller_key_new ();
  GtkWidget *content;

  self->contacts = g_object_ref (contacts);
  self->snackbar = snackbar;
  self->stat = stat_copy (stat);
  self->total = stat_copy (total);

  self->page = neo_page_new (_("Contact statistics details"), G_CALLBACK (on_detail_back), self, &content);
  gtk_widget_set_parent (self->page, GTK_WIDGET (self));
  self->caller = neo_group_new (content, NULL);
  show_caller (self);
  make_cards (self, content);
  add_actions (self, content);

  g_signal_connect_swapped (contacts, "changed", G_CALLBACK (show_caller), self);
  g_signal_connect (keys, "key-pressed", G_CALLBACK (on_detail_key), self);
  gtk_widget_add_controller (GTK_WIDGET (self), keys);
  gtk_widget_set_focusable (GTK_WIDGET (self), TRUE);
  return GTK_WIDGET (self);
}

/* ---- the tab ------------------------------------------------------------------------------------------------- */

struct _CallStats
{
  GtkWidget parent;
  GtkWidget *stack, *scroller, *header, *rows, *empty;
  Contacts *contacts;
  NeoSnackbar *snackbar;
  GPtrArray *stats;             /* Stat: every number in the log, the newest first */
  Stat total;                   /* all of them together (mTotalItem) */
  GCancellable *loading;
  gboolean loaded, by_duration;
};

G_DEFINE_FINAL_TYPE (CallStats, call_stats, GTK_TYPE_WIDGET)

enum { SHOW_SCREEN, EDIT_NUMBER, N_SIGNALS };
static guint signals[N_SIGNALS];

/* what a row and its context menu act on */
typedef struct
{
  CallStats *page;              /* not a reference: the row is the page's */
  Stat *stat;
} RowData;

static void
row_data_free (RowData *data)
{
  stat_free (data->stat);
  g_free (data);
}

static void
on_detail_edit_number (CallStats *self, const char *number)
{
  g_signal_emit (self, signals[EDIT_NUMBER], 0, number);
}

/* a tap: the number's statistics over Call history */
static void
on_row_clicked (GtkWidget *row, gpointer row_data)
{
  RowData *data = row_data;
  CallStats *self = data->page;
  GtkWidget *screen = stats_detail_new (self->contacts, self->snackbar, data->stat, &self->total);

  g_signal_connect_swapped (screen, "edit-number", G_CALLBACK (on_detail_edit_number), self);
  g_signal_emit (self, signals[SHOW_SCREEN], 0, screen);
}

/* the context menu's own copy of the number */
typedef struct
{
  CallStats *page;
  char *number;
} MenuTarget;

static void
menu_target_free (gpointer data)
{
  MenuTarget *target = data;

  g_object_unref (target->page);
  g_free (target->number);
  g_free (target);
}

static void
on_menu_copy (gpointer data)
{
  MenuTarget *target = data;

  gdk_clipboard_set_text (gtk_widget_get_clipboard (GTK_WIDGET (target->page)), target->number);
  neo_snackbar_show (target->page->snackbar, _("Text copied"), NULL, NULL, NULL, NEO_SNACKBAR_SHORT);
}

static void
on_menu_edit (gpointer data)
{
  MenuTarget *target = data;

  g_signal_emit (target->page, signals[EDIT_NUMBER], 0, target->number);
}

/* CallStatsAdapter's context menu: the number as it is, Copy number and, for a number that can be called and is no
 * SIP address, Edit number before call; a number the network did not send has none */
static void
on_row_long_pressed (GtkGestureLongPress *press, double x, double y, RowData *data)
{
  GtkWidget *row = gtk_event_controller_get_widget (GTK_EVENT_CONTROLLER (press));
  NeoMenu *menu;
  MenuTarget *target;

  if (!*data->stat->number)
    return;
  gtk_gesture_set_state (GTK_GESTURE (press), GTK_EVENT_SEQUENCE_CLAIMED);
  menu = neo_menu_new ();
  target = g_new0 (MenuTarget, 1);
  target->page = g_object_ref (data->page);
  target->number = g_strdup (data->stat->number);
  g_object_set_data_full (G_OBJECT (menu), "menu-target", target, menu_target_free);
  neo_menu_set_header (menu, target->number);
  neo_menu_append (menu, _("Copy number"), on_menu_copy, target);
  if (stat_callable (data->stat) && !strchr (data->stat->number, '@'))
    neo_menu_append (menu, _("Edit number before call"), on_menu_edit, target);
  neo_menu_present_at (menu, row, x, y);
}

/* a number: who, its share, and a bar as long as its share of @first's, the top row's */
static void
add_row (CallStats *self, const Stat *stat, const Stat *first)
{
  const char *withheld = phone_number_presentation_name (phone_number_presentation (stat->number,
                                                                                    stat->presentation));
  const Contact *contact = withheld ? NULL : contacts_lookup (self->contacts, stat->number, country ());
  g_autofree char *formatted = withheld ? NULL : phone_number_format (stat->number, country ());
  gboolean is_contact = contact && contact->name && *contact->name;
  const char *shown = withheld ? withheld : formatted;
  const char *kind = is_contact ? contact_number_label (contact, stat->number, country ()) : NULL;
  gboolean by = self->by_duration;
  double value = stat_value (stat, by), ratio = value / stat_value (first, by);
  double in = (by ? stat->in_duration : stat->in_count) * ratio / value;
  double out = (by ? stat->out_duration : stat->out_count) * ratio / value;
  double missed = by ? 0 : stat->missed_count * ratio / value;
  double blocked = by ? 0 : stat->blocked_count * ratio / value;
  g_autofree char *percent = g_strdup_printf ("%.1f%%", (float) (value * 100.0 / stat_value (&self->total, by)));
  g_autofree char *sub = !is_contact ? NULL : kind && *kind ? g_strdup_printf ("%s %s", kind, shown) : g_strdup (shown);
  GtkWidget *avatar = dialer_avatar_new (PHOTO);
  GtkWidget *row = neo_row_new (self->rows, NULL, NULL, is_contact ? contact->name : shown, sub);
  GtkWidget *share;
  GtkGesture *press = gtk_gesture_long_press_new ();
  RowData *data = g_new0 (RowData, 1);

  dialer_avatar_set (DIALER_AVATAR (avatar), is_contact ? contact->uid : shown, is_contact ? contact->name : NULL,
                     is_contact ? contact->photo : NULL);
  neo_row_set_leading (row, avatar);
  /* by duration incoming and outgoing; by count missed and blocked too */
  gtk_box_insert_child_after (GTK_BOX (gtk_widget_get_parent (neo_row_get_title (row))),
                              stats_bar_new (BAR, BAR_MARGIN, in, out, missed, blocked), neo_row_get_title (row));
  share = gtk_label_new (percent);
  gtk_widget_add_css_class (share, "neo-row-sub");
  neo_row_add_suffix (row, share);

  /* a tap the number's statistics, a long press the context menu */
  data->page = self;
  data->stat = stat_copy (stat);
  g_object_set_data_full (G_OBJECT (row), "row-data", data, (GDestroyNotify) row_data_free);
  neo_row_on_activate (row, on_row_clicked, data);
  g_signal_connect (press, "pressed", G_CALLBACK (on_row_long_pressed), data);
  gtk_widget_add_controller (row, GTK_EVENT_CONTROLLER (press));
}

static int
compare_stats (gconstpointer a, gconstpointer b, gpointer by_duration)
{
  double va = stat_value (*(Stat **) a, GPOINTER_TO_INT (by_duration));
  double vb = stat_value (*(Stat **) b, GPOINTER_TO_INT (by_duration));

  return va < vb ? 1 : va > vb ? -1 : 0;
}

/* updateDisplayedData, updateHeader, updateEmptyVisibilityAndMessage: the rows with anything to show (by duration a
 * number talked to, by count any), most first, under "Total: 12 calls, 1 hr 5 mins" */
static void
show (CallStats *self)
{
  g_autoptr(GPtrArray) shown = g_ptr_array_new ();
  g_autofree char *calls = count_string (stat_count (&self->total));
  g_autofree char *duration = duration_string (stat_duration (&self->total), FALSE);
  g_autofree char *header = g_strdup_printf (_("Total: %1$s, %2$s"), calls, duration);

  gtk_list_box_remove_all (GTK_LIST_BOX (self->rows));
  for (guint i = 0; self->stats && i < self->stats->len; i++)
    if (stat_value (self->stats->pdata[i], self->by_duration) > 0)
      g_ptr_array_add (shown, self->stats->pdata[i]);
  /* stable: equal ones stay newest first */
  g_ptr_array_sort_with_data (shown, compare_stats, GINT_TO_POINTER (self->by_duration));
  for (guint i = 0; i < shown->len; i++)
    add_row (self, shown->pdata[i], shown->pdata[0]);
  gtk_label_set_text (GTK_LABEL (self->header), header);
  gtk_widget_set_visible (self->header, shown->len > 0);
  gtk_widget_set_visible (self->rows, shown->len > 0);
  /* the empty view only once the log was read */
  gtk_stack_set_visible_child (GTK_STACK (self->stack), self->loaded && !shown->len ? self->empty : self->scroller);
}

/* CallStatsQueryHandler.processData and mergeItemsByNumber: one item per number, the same line in another format
 * being the same number; every withheld call is one item ("" is "") */
static void
on_loaded (GObject *source, GAsyncResult *result, gpointer data)
{
  CallStats *self = data;
  g_autoptr(GError) error = NULL;
  g_autoptr(GPtrArray) entries = calls_client_get_call_log_finish (CALLS_CLIENT (source), result, &error);
  g_autoptr(GHashTable) by_number = NULL;

  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;
  g_clear_object (&self->loading);
  if (!entries)
    {
      g_warning ("call statistics: %s", error->message);
      return;
    }
  by_number = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  g_clear_pointer (&self->stats, g_ptr_array_unref);
  self->stats = g_ptr_array_new_with_free_func ((GDestroyNotify) stat_free);
  memset (&self->total, 0, sizeof self->total);
  for (guint i = 0; i < entries->len; i++)
    {
      const CallLogEntry *entry = entries->pdata[i];
      const char *number = entry->number ? entry->number : "";
      gboolean withheld = !*number
                          || phone_number_presentation_name (phone_number_presentation (number, entry->presentation));
      g_autofree char *key = withheld ? g_strdup ("") : phone_number_canonical (number, country ());
      Stat *stat = g_hash_table_lookup (by_number, key);

      if (!stat)
        {
          stat = g_new0 (Stat, 1);
          stat->number = g_strdup (withheld ? "" : number);
          stat->presentation = entry->presentation;
          g_ptr_array_add (self->stats, stat);
          g_hash_table_insert (by_number, g_steal_pointer (&key), stat);
        }
      stat_add (stat, entry->type, entry->duration);
    }
  for (guint i = 0; i < self->stats->len; i++)
    stat_merge (&self->total, self->stats->pdata[i]);
  self->loaded = TRUE;
  show (self);
}

static void
load (CallStats *self)
{
  if (self->loading)
    g_cancellable_cancel (self->loading);
  g_clear_object (&self->loading);
  self->loading = g_cancellable_new ();
  calls_client_get_call_log (calls_client_get (), self->loading, on_loaded, self);
}

/* the contacts changed: the names and pictures again */
static void
on_contacts_changed (CallStats *self)
{
  if (self->loaded)
    show (self);
}

gboolean
call_stats_get_sort_by_duration (CallStats *self)
{
  g_return_val_if_fail (CALL_IS_STATS (self), TRUE);
  return self->by_duration;
}

void
call_stats_set_sort_by_duration (CallStats *self, gboolean by_duration)
{
  g_return_if_fail (CALL_IS_STATS (self));
  if (self->by_duration == !!by_duration)
    return;
  self->by_duration = !!by_duration;
  show (self);
}

static void
call_stats_dispose (GObject *object)
{
  CallStats *self = CALL_STATS (object);

  if (self->loading)
    g_cancellable_cancel (self->loading);
  g_clear_object (&self->loading);
  g_signal_handlers_disconnect_by_data (calls_client_get (), self);
  if (self->contacts)
    g_signal_handlers_disconnect_by_data (self->contacts, self);
  g_clear_object (&self->contacts);
  g_clear_pointer (&self->stack, gtk_widget_unparent);
  g_clear_pointer (&self->stats, g_ptr_array_unref);
  G_OBJECT_CLASS (call_stats_parent_class)->dispose (object);
}

static void
call_stats_class_init (CallStatsClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = call_stats_dispose;
  gtk_widget_class_set_layout_manager_type (widget_class, GTK_TYPE_BIN_LAYOUT);
  gtk_widget_class_set_css_name (widget_class, "call-stats");
  signals[SHOW_SCREEN] = g_signal_new ("show-screen", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                       NULL, G_TYPE_NONE, 1, GTK_TYPE_WIDGET);
  signals[EDIT_NUMBER] = g_signal_new ("edit-number", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                       NULL, G_TYPE_NONE, 1, G_TYPE_STRING);
}

static void
call_stats_init (CallStats *self)
{
  self->by_duration = TRUE;
}

GtkWidget *
call_stats_new (Contacts *contacts, NeoSnackbar *snackbar)
{
  CallStats *self = g_object_new (CALL_TYPE_STATS, NULL);
  GtkWidget *content = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);

  self->contacts = g_object_ref (contacts);
  self->snackbar = snackbar;
  self->stack = gtk_stack_new ();
  gtk_widget_set_parent (self->stack, GTK_WIDGET (self));

  gtk_widget_set_valign (content, GTK_ALIGN_START);
  gtk_widget_add_css_class (content, "neo-column");
  self->rows = neo_group_new (content, "");
  self->header = neo_group_get_title (self->rows);
  gtk_widget_set_visible (self->header, FALSE);
  self->scroller = spongy_scroll_view_new ();
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (self->scroller), content);
  gtk_stack_add_child (GTK_STACK (self->stack), self->scroller);

  self->empty = neo_empty_new ("dialer-access-time-symbolic", _("Your call history is empty"), NULL, NULL, NULL);
  gtk_stack_add_child (GTK_STACK (self->stack), self->empty);

  g_signal_connect_swapped (calls_client_get (), "call-log-changed", G_CALLBACK (load), self);
  g_signal_connect_swapped (contacts, "changed", G_CALLBACK (on_contacts_changed), self);
  load (self);
  return GTK_WIDGET (self);
}
