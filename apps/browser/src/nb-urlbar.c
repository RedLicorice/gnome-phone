/* nb-urlbar: the bar over a page (spec/jelly.md §2, §2.1, §4): the URL field, the tab count (Chrome's: the number of
 * open tabs in a rounded square; a tap opens the tab switcher, nb-switcher.c) and the menu button, the search that
 * replaces them for find in page, the 2 dp progress line, and the suggestions dropping from the field. */
#include "nb.h"
#include "nb-suggest.h"
#include "nb-widgets.h"

#include <neo.h>
#include <math.h>
#include <string.h>

/* ---- the URL text ---- */

static gboolean
is_https (const char *url)
{
  return url && g_str_has_prefix (url, "https://");
}

/* while it is not edited a label shows the URL over the field, ended by an ellipsis: a GtkText just cuts it */
static void
sync_label (NbTab *t)
{
  const char *text = gtk_editable_get_text (GTK_EDITABLE (t->entry));
  gboolean label = !t->editing && *text;

  gtk_label_set_text (GTK_LABEL (t->url_label), text);
  gtk_widget_set_visible (t->url_label, label);
  gtk_widget_set_opacity (t->entry, label ? 0 : 1);
}

static void
set_text (NbTab *t, const char *text)
{
  t->setting_text = TRUE;
  gtk_editable_set_text (GTK_EDITABLE (t->entry), text ? text : "");
  gtk_editable_set_position (GTK_EDITABLE (t->entry), 0);
  t->setting_text = FALSE;
  sync_label (t);
}

/* UrlBarLayout.url: the whole URL; the lock only for https (§2) */
void
nb_urlbar_sync (NbTab *t)
{
  const char *url = t->view ? webkit_web_view_get_uri (t->view) : t->url;

  if (!t->entry)
    return;
  if (!t->editing)
    set_text (t, url);
  gtk_widget_set_visible (t->incog_icon, t->incognito);
  gtk_widget_set_visible (t->lock, is_https (url));
  gtk_widget_set_margin_start (g_object_get_data (G_OBJECT (t->entry), "nb-text"),
                               is_https (url) ? 0 : t->incognito ? 12 : 16);
  gtk_image_set_from_icon_name (GTK_IMAGE (g_object_get_data (G_OBJECT (t->lock), "nb-image")),
                                t->tls_failed ? "jelly-warning-symbolic" : "jelly-lock-symbolic");
}

/* ---- the progress line ---- */

static void
draw_progress (GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data)
{
  NbTab *t = data;
  double p = t->view ? webkit_web_view_get_estimated_load_progress (t->view) : 0;
  GdkRGBA track = neo_color (NEO_SURFACE_CONTAINER_HIGHEST), bar = neo_color (NEO_PRIMARY);

  gdk_cairo_set_source_rgba (cr, &track);
  cairo_paint (cr);
  gdk_cairo_set_source_rgba (cr, &bar);
  /* LinearProgressIndicator.setProgress (int): whole percents, no animation */
  cairo_rectangle (cr, 0, 0, round (p * 100) / 100 * width, height);
  cairo_fill (cr);
}

void
nb_urlbar_progress (NbTab *t)
{
  gtk_widget_set_visible (t->progress, t->view && webkit_web_view_is_loading (t->view));
  gtk_widget_queue_draw (t->progress);
}

/* ---- suggestions (§2.1) ---- */

static void
hide_dropdown (NbTab *t)
{
  if (t->suggest_cancel) {
    g_cancellable_cancel (t->suggest_cancel);
    g_clear_object (&t->suggest_cancel);
  }
  gtk_widget_set_visible (t->dropdown, FALSE);
}

/* the query's matches in bold (SuggestionsAdapter.getSpannable) */
static char *
bold_matches (const char *text, const char *query)
{
  g_autofree char *lower = g_utf8_strdown (text, -1);
  gsize qlen = strlen (query);
  GString *out = g_string_new (NULL);
  const char *p = text, *l = lower;

  /* the offsets in the lower-case copy are the text's only where lower-casing kept the byte lengths */
  if (!qlen || strlen (lower) != strlen (text)) {
    g_free (g_string_free (out, TRUE));
    return g_markup_escape_text (text, -1);
  }
  for (;;) {
    const char *hit = strstr (l, query);
    if (!hit) {
      g_autofree char *rest = g_markup_escape_text (p, -1);
      g_string_append (out, rest);
      break;
    }
    g_autofree char *before = g_markup_escape_text (p, hit - l);
    g_autofree char *match = g_markup_escape_text (p + (hit - l), qlen);
    g_string_append_printf (out, "%s<b>%s</b>", before, match);
    p += hit - l + qlen;
    l = hit + qlen;
  }
  return g_string_free (out, FALSE);
}

static void
on_suggestion (NeoPressable *row, NbTab *t)
{
  const char *target = g_object_get_data (G_OBJECT (row), "nb-target");
  g_autofree char *text = g_strdup (target);

  /* UiUtils.hideKeyboard, clearFocus, then load */
  nb_urlbar_stop_editing (t);
  nb_tab_load (t, text);
}

static GtkWidget *
suggestion_label (const char *text, const char *query, const char *css)
{
  g_autofree char *markup = bold_matches (text ? text : "", query);
  GtkWidget *label = nb_label (NULL, css);

  gtk_label_set_markup (GTK_LABEL (label), markup);
  return label;
}

static GtkWidget *
suggestion_row (NbTab *t, NbSuggestion *s, const char *query)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 16), *lines = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *row = neo_pressable_new (box);

  gtk_box_append (GTK_BOX (box), nb_icon (s->url ? "jelly-history-symbolic" : "jelly-search-symbolic", 20));
  gtk_box_append (GTK_BOX (lines), suggestion_label (s->title && *s->title ? s->title : s->url, query, "nb-suggest"));
  if (s->url)
    gtk_box_append (GTK_BOX (lines), suggestion_label (s->url, query, "neo-row-sub"));
  gtk_widget_set_valign (lines, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (lines, "nb-suggest-lines");
  gtk_box_append (GTK_BOX (box), lines);
  gtk_widget_add_css_class (row, "neo-menu-item");
  neo_pressable_set_ripple (NEO_PRESSABLE (row), NEO_RIPPLE_BOUNDED, 0);
  /* SuggestItem.toString: the URL, else the title */
  g_object_set_data_full (G_OBJECT (row), "nb-target", g_strdup (s->url ? s->url : s->title), g_free);
  g_signal_connect (row, "clicked", G_CALLBACK (on_suggestion), t);
  return row;
}

static void
on_suggestions (GPtrArray *items, gpointer data)
{
  NbTab *t = data;
  GtkWidget *child;
  g_autofree char *query = g_utf8_strdown (gtk_editable_get_text (GTK_EDITABLE (t->entry)), -1);

  g_strstrip (query);
  g_clear_object (&t->suggest_cancel);
  while ((child = gtk_widget_get_first_child (t->dropdown)))
    gtk_box_remove (GTK_BOX (t->dropdown), child);
  for (guint i = 0; i < items->len; i++)
    gtk_box_append (GTK_BOX (t->dropdown), suggestion_row (t, items->pdata[i], query));
  gtk_widget_set_visible (t->dropdown, t->editing && items->len > 0);
}

static void
on_entry_changed (GtkEditable *e, NbTab *t)
{
  if (t->setting_text || !t->editing)
    return;
  sync_label (t);
  const char *text = gtk_editable_get_text (e);
  if (t->suggest_cancel)
    g_cancellable_cancel (t->suggest_cancel);
  g_clear_object (&t->suggest_cancel);
  /* completionThreshold 1; a blank text gives nothing (ItemFilter) */
  g_autofree char *stripped = g_strstrip (g_strdup (text));
  if (!*stripped) {
    hide_dropdown (t);
    return;
  }
  t->suggest_cancel = g_cancellable_new ();
  nb_suggest_fetch (nb->store, nb_store_get_string (nb->store, "suggestionProvider", "GOOGLE"), text,
                    t->suggest_cancel, on_suggestions, t);
}

/* ---- editing ---- */

static gboolean
select_all (gpointer data)
{
  NbTab *t = data;
  if (t->editing)
    gtk_editable_select_region (GTK_EDITABLE (t->entry), 0, -1);
  return G_SOURCE_REMOVE;
}

static void
on_url_focus (GtkEventControllerFocus *focus, GParamSpec *pspec, NbTab *t)
{
  gboolean in = gtk_event_controller_focus_contains_focus (focus);

  if (in == t->editing)
    return;
  t->editing = in;
  if (in) {
    /* selectAllOnFocus */
    g_idle_add (select_all, t);
    sync_label (t);
  } else {
    hide_dropdown (t);
    nb_urlbar_sync (t);
  }
  nb_tab_sync_back (t);
}

void
nb_urlbar_stop_editing (NbTab *t)
{
  hide_dropdown (t);
  if (t->editing) {
    t->editing = FALSE;
    gtk_widget_grab_focus (t->view ? GTK_WIDGET (t->view) : t->view_holder);
    gtk_window_set_focus (GTK_WINDOW (t->win), t->view ? GTK_WIDGET (t->view) : NULL);
  }
  nb_urlbar_sync (t);
  nb_tab_sync_back (t);
}

static void
on_url_activate (GtkText *entry, NbTab *t)
{
  g_autofree char *text = g_strdup (gtk_editable_get_text (GTK_EDITABLE (entry)));

  nb_urlbar_stop_editing (t);
  nb_tab_load (t, text);
}

/* ---- find in page (§4) ---- */

static void
sync_find (NbTab *t)
{
  gboolean has_input = *gtk_editable_get_text (GTK_EDITABLE (t->find_entry)) != '\0';
  gboolean results = t->find_n > 0;
  g_autofree char *count = g_strdup_printf ("%d/%u", results ? t->find_i + 1 : 0, t->find_n);

  gtk_label_set_text (GTK_LABEL (t->find_count), count);
  gtk_widget_set_visible (t->find_count, has_input);
  gtk_widget_set_sensitive (t->find_prev, results && t->find_i > 0);
  gtk_widget_set_sensitive (t->find_next, results && t->find_i + 1 < (int) t->find_n);
}

void
nb_urlbar_find_counted (NbTab *t, guint n, gboolean failed)
{
  t->find_n = failed ? 0 : n;
  if (t->find_i >= (int) t->find_n)
    t->find_i = 0;
  sync_find (t);
}

/* no search any more: nothing is marked in the page */
static void
end_search (NbTab *t)
{
  t->find_n = 0;
  t->find_i = 0;
  if (t->view)
    webkit_find_controller_search_finish (webkit_web_view_get_find_controller (t->view));
}

static void
on_find_activate (GtkText *entry, NbTab *t)
{
  const char *text = gtk_editable_get_text (GTK_EDITABLE (entry));

  if (!*text || !t->view) {
    end_search (t);
    sync_find (t);
    return;
  }
  /* WebView.findAllAsync: every match counted, the first one current; no wrapping (§4) */
  WebKitFindController *fc = webkit_web_view_get_find_controller (t->view);
  t->find_i = 0;
  t->find_n = 0;
  webkit_find_controller_search (fc, text, WEBKIT_FIND_OPTIONS_CASE_INSENSITIVE, G_MAXUINT);
  webkit_find_controller_count_matches (fc, text, WEBKIT_FIND_OPTIONS_CASE_INSENSITIVE, G_MAXUINT);
}

static void
on_find_step (GtkWidget *button, NbTab *t)
{
  gboolean next = button == t->find_next;

  if (!t->view || !t->find_n)
    return;
  WebKitFindController *fc = webkit_web_view_get_find_controller (t->view);
  if (next && t->find_i + 1 < (int) t->find_n) {
    webkit_find_controller_search_next (fc);
    t->find_i++;
  } else if (!next && t->find_i > 0) {
    webkit_find_controller_search_previous (fc);
    t->find_i--;
  }
  sync_find (t);
}

static void
on_find_changed (GtkEditable *e, NbTab *t)
{
  if (!*gtk_editable_get_text (e))
    end_search (t);
  sync_find (t);
}

void
nb_urlbar_set_finding (NbTab *t, gboolean finding)
{
  t->finding = finding;
  gtk_stack_set_visible_child_name (GTK_STACK (t->bar_stack), finding ? "find" : "url");
  if (finding) {
    hide_dropdown (t);
    gtk_widget_grab_focus (t->find_entry);
  } else {
    gtk_editable_set_text (GTK_EDITABLE (t->find_entry), "");
    if (t->view)
      gtk_widget_grab_focus (GTK_WIDGET (t->view));
  }
  nb_tab_sync_back (t);
}

static void
on_find_cancel (GtkWidget *button, NbTab *t)
{
  nb_urlbar_set_finding (t, FALSE);
}

/* ---- the tab count ---- */

void
nb_urlbar_sync_count (NbTab *t)
{
  if (!t->count_label)
    return;
  guint n = nb->tabs->len;
  /* Chrome's: the number up to 99, then a smile */
  g_autofree char *text = n > 99 ? g_strdup (":D") : g_strdup_printf ("%u", n);
  g_autofree char *name = g_strdup_printf (ngettext ("Switch tabs, %u open tab", "Switch tabs, %u open tabs", n), n);
  gtk_label_set_text (GTK_LABEL (t->count_label), text);
  gtk_accessible_update_property (GTK_ACCESSIBLE (t->count), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
}

static void
on_count (NbTab *t)
{
  nb_urlbar_stop_editing (t);
  nb_switcher_open ();
}

static GtkWidget *
count_button (NbTab *t)
{
  t->count_label = gtk_label_new ("1");
  gtk_widget_add_css_class (t->count_label, "nb-tab-count");
  gtk_widget_set_halign (t->count_label, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (t->count_label, GTK_ALIGN_CENTER);
  t->count = neo_pressable_new (t->count_label);
  neo_pressable_set_ripple (NEO_PRESSABLE (t->count), NEO_RIPPLE_CIRCLE, 20);
  gtk_widget_set_size_request (t->count, 48, 48);
  gtk_widget_set_valign (t->count, GTK_ALIGN_CENTER);
  g_signal_connect_swapped (t->count, "clicked", G_CALLBACK (on_count), t);
  return t->count;
}

/* ---- building ---- */

static void
set_name (GtkWidget *widget, const char *name)
{
  gtk_accessible_update_property (GTK_ACCESSIBLE (widget), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
}

static GtkWidget *
icon_button (const char *icon, const char *name)
{
  GtkWidget *button = neo_icon_button_new (icon);

  set_name (button, name);
  return button;
}

static GtkWidget *
url_group (NbTab *t)
{
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *pill = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *text = gtk_overlay_new ();
  GtkWidget *lock_image = nb_icon ("jelly-lock-symbolic", 20);

  gtk_widget_add_css_class (row, "neo-header");
  gtk_widget_add_css_class (pill, "neo-field");
  gtk_widget_add_css_class (pill, "neo-search");
  gtk_widget_set_hexpand (pill, TRUE);
  gtk_widget_set_valign (pill, GTK_ALIGN_CENTER);

  t->incog_icon = nb_icon ("jelly-incognito-symbolic", 20);
  gtk_widget_set_margin_start (t->incog_icon, 14);
  gtk_box_append (GTK_BOX (pill), t->incog_icon);

  /* a tap on the lock shows the certificate (§7.6) */
  t->lock = neo_pressable_new (lock_image);
  neo_pressable_set_ripple (NEO_PRESSABLE (t->lock), NEO_RIPPLE_CIRCLE, 20);
  g_object_set_data (G_OBJECT (t->lock), "nb-image", lock_image);
  gtk_widget_set_size_request (t->lock, 48, 48);
  set_name (t->lock, _ ("Certificate"));
  g_signal_connect_swapped (t->lock, "clicked", G_CALLBACK (nb_tab_show_certificate), t);
  gtk_box_append (GTK_BOX (pill), t->lock);

  t->entry = gtk_text_new ();
  gtk_text_set_placeholder_text (GTK_TEXT (t->entry), _ ("Search or type URL"));
  gtk_text_set_input_purpose (GTK_TEXT (t->entry), GTK_INPUT_PURPOSE_URL);
  gtk_text_set_input_hints (GTK_TEXT (t->entry), GTK_INPUT_HINT_NO_SPELLCHECK | GTK_INPUT_HINT_NO_EMOJI |
                            (t->incognito ? GTK_INPUT_HINT_PRIVATE : 0));
  set_name (t->entry, _ ("Search or type URL"));
  g_signal_connect (t->entry, "activate", G_CALLBACK (on_url_activate), t);
  g_signal_connect (t->entry, "changed", G_CALLBACK (on_entry_changed), t);
  GtkEventController *focus = gtk_event_controller_focus_new ();
  g_signal_connect (focus, "notify::contains-focus", G_CALLBACK (on_url_focus), t);
  gtk_widget_add_controller (t->entry, focus);
  gtk_overlay_set_child (GTK_OVERLAY (text), t->entry);
  t->url_label = nb_label (NULL, "nb-url");
  gtk_widget_set_can_target (t->url_label, FALSE);
  gtk_overlay_add_overlay (GTK_OVERLAY (text), t->url_label);
  gtk_widget_set_hexpand (text, TRUE);
  gtk_widget_set_margin_end (text, 16);
  gtk_box_append (GTK_BOX (pill), text);
  g_object_set_data (G_OBJECT (t->entry), "nb-text", text);
  gtk_box_append (GTK_BOX (row), pill);

  gtk_box_append (GTK_BOX (row), count_button (t));
  t->more = icon_button ("jelly-menu-symbolic", _ ("More"));
  g_signal_connect_swapped (t->more, "clicked", G_CALLBACK (nb_menu_open), t);
  gtk_box_append (GTK_BOX (row), t->more);
  return row;
}

static GtkWidget *
find_group (NbTab *t)
{
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *pill = neo_search_new (_ ("Search"), G_CALLBACK (on_find_cancel), t, &t->find_entry);

  gtk_widget_add_css_class (row, "neo-header");
  gtk_widget_set_hexpand (pill, TRUE);
  set_name (gtk_widget_get_first_child (pill), _ ("Cancel search"));
  set_name (gtk_widget_get_last_child (pill), _ ("Clear search"));
  gtk_text_set_input_hints (GTK_TEXT (t->find_entry), GTK_INPUT_HINT_NO_SPELLCHECK);
  g_signal_connect (t->find_entry, "activate", G_CALLBACK (on_find_activate), t);
  g_signal_connect (t->find_entry, "changed", G_CALLBACK (on_find_changed), t);
  t->find_count = gtk_label_new ("0/0");
  gtk_widget_add_css_class (t->find_count, "neo-row-sub");
  gtk_box_insert_child_after (GTK_BOX (pill), t->find_count, t->find_entry);
  gtk_box_append (GTK_BOX (row), pill);

  t->find_prev = icon_button ("jelly-prev-symbolic", _ ("Previous"));
  t->find_next = icon_button ("jelly-next-symbolic", _ ("Next"));
  g_signal_connect (t->find_prev, "clicked", G_CALLBACK (on_find_step), t);
  g_signal_connect (t->find_next, "clicked", G_CALLBACK (on_find_step), t);
  gtk_box_append (GTK_BOX (row), t->find_prev);
  gtk_box_append (GTK_BOX (row), t->find_next);
  sync_find (t);
  return row;
}

GtkWidget *
nb_urlbar_new (NbTab *t)
{
  GtkWidget *bar = gtk_overlay_new ();

  t->bar_stack = gtk_stack_new ();
  gtk_stack_add_named (GTK_STACK (t->bar_stack), url_group (t), "url");
  gtk_stack_add_named (GTK_STACK (t->bar_stack), find_group (t), "find");
  gtk_overlay_set_child (GTK_OVERLAY (bar), t->bar_stack);

  t->progress = gtk_drawing_area_new ();
  gtk_widget_set_size_request (t->progress, -1, 2);
  gtk_widget_set_valign (t->progress, GTK_ALIGN_END);
  gtk_widget_set_can_target (t->progress, FALSE);
  gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (t->progress), draw_progress, t, NULL);
  gtk_widget_set_visible (t->progress, FALSE);
  gtk_overlay_add_overlay (GTK_OVERLAY (bar), t->progress);

  /* the suggestions: a drop-down under the field, as wide as the page */
  t->dropdown = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (t->dropdown, "neo-menu");
  gtk_widget_set_overflow (t->dropdown, GTK_OVERFLOW_HIDDEN);
  gtk_widget_set_margin_start (t->dropdown, 14);
  gtk_widget_set_margin_end (t->dropdown, 14);
  gtk_widget_set_visible (t->dropdown, FALSE);
  return bar;
}
