/* The colour picker (cal-color-picker.h): a dialog with the palette, 4 swatches a row, sorted by hue, the ring and the
 * check on the current one. A tap chooses and closes. The swatches are the owner's data: they are drawn as they are. */
#include "cal-color-picker.h"
#include "cal-colors.h"
#include "cal-model.h"
#include "cal-window.h"

#include <glib/gi18n.h>
#include <math.h>
#include <neo.h>
#include <spongy-gtk.h>

#define COLUMNS 4
#define SWATCH 48.0
#define RING 2.0
#define RING_GAP 2.0

static const guint32 default_colors[] = {
  0xd1270c, 0x11ab64, 0x1454b9, 0x4ea719, 0x62b492, 0x6365cc, 0x6e96b9, 0x6eb3b9,
  0x7449b5, 0x8363cc, 0x85b03c, 0x8a4d38, 0x9b9b9b, 0x9e41b8, 0xa29496, 0xa37c82,
  0xa63d36, 0xc55c7e, 0xc61600, 0xc81e02, 0xc89d2d, 0xc9b64c, 0xcc3f00, 0xcc770c,
};

const guint32 *
cal_color_picker_default_colors (int *n_colors)
{
  *n_colors = G_N_ELEMENTS (default_colors);
  return default_colors;
}

/* --- the order: by hue, then saturation, then value, each the higher first */

static void
to_hsv (guint32 rgb, float *h, float *s, float *v)
{
  float r = ((rgb >> 16) & 0xff) / 255.f, g = ((rgb >> 8) & 0xff) / 255.f, b = (rgb & 0xff) / 255.f;
  float max = MAX (r, MAX (g, b)), min = MIN (r, MIN (g, b)), d = max - min;

  *v = max;
  *s = max > 0 ? d / max : 0;
  if (d == 0)
    *h = 0;
  else if (max == r)
    *h = 60 * fmodf ((g - b) / d + 6, 6);
  else if (max == g)
    *h = 60 * ((b - r) / d + 2);
  else
    *h = 60 * ((r - g) / d + 4);
}

typedef struct {
  guint32 raw, display;
} Color;

static int
compare_hsv (gconstpointer a, gconstpointer b)
{
  float h1, s1, v1, h2, s2, v2;

  to_hsv (((const Color *) a)->display, &h1, &s1, &v1);
  to_hsv (((const Color *) b)->display, &h2, &s2, &v2);
  if (h1 != h2)
    return h1 < h2 ? 1 : -1;
  if (s1 != s2)
    return s1 < s2 ? 1 : -1;
  if (v1 != v2)
    return v1 < v2 ? 1 : -1;
  return 0;
}

/* --- a swatch: a disc in its colour; the current one in a ring of it, with a check */

typedef struct {
  guint32 color;                /* the display colour */
  gboolean checked;
} Swatch;

static void
draw_swatch (GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data)
{
  const Swatch *swatch = data;
  GdkRGBA color = cal_argb (0xff000000 | swatch->color);
  double r = SWATCH / 2;

  cairo_translate (cr, width / 2.0, height / 2.0);
  gdk_cairo_set_source_rgba (cr, &color);
  if (swatch->checked)
    {
      cairo_set_line_width (cr, RING);
      cairo_arc (cr, 0, 0, r - RING / 2, 0, 2 * G_PI);
      cairo_stroke (cr);
      r -= RING + RING_GAP;
    }
  cairo_arc (cr, 0, 0, r, 0, 2 * G_PI);
  cairo_fill (cr);
  if (swatch->checked)
    {
      GdkRGBA ink = cal_argb (cal_adaptive_text_color (0xffffffff, swatch->color));

      gdk_cairo_set_source_rgba (cr, &ink);
      cairo_set_line_width (cr, 3);
      cairo_set_line_cap (cr, CAIRO_LINE_CAP_ROUND);
      cairo_set_line_join (cr, CAIRO_LINE_JOIN_ROUND);
      cairo_move_to (cr, -7, 0.5);
      cairo_line_to (cr, -2, 5.5);
      cairo_line_to (cr, 7, -4.5);
      cairo_stroke (cr);
    }
}

/* --- the dialog */

typedef struct {
  CalColorChosen chosen;
  gpointer data;
  GArray *colors;               /* Color, as shown */
  guint32 calendar_color;       /* the event dialog's "default": raw */
  NeoDialog *dialog;
} Picker;

static void
picker_free (gpointer data, GClosure *closure)
{
  Picker *picker = data;

  g_array_unref (picker->colors);
  g_free (picker);
}

#define RESPONSE_DEFAULT 2
#define RESPONSE_SWATCH 100

static void
on_response (NeoDialog *dialog, int response, Picker *picker)
{
  if (response == RESPONSE_DEFAULT)
    picker->chosen (picker->calendar_color, picker->data);
  else if (response >= RESPONSE_SWATCH)
    picker->chosen (g_array_index (picker->colors, Color, response - RESPONSE_SWATCH).raw, picker->data);
}

static void
on_swatch (NeoPressable *pressable, Picker *picker)
{
  neo_dialog_respond (picker->dialog, RESPONSE_SWATCH + GPOINTER_TO_INT (g_object_get_data (G_OBJECT (pressable),
                                                                                             "cal-index")));
}

static gboolean
real_colors (GtkWidget *parent)
{
  GtkRoot *root = gtk_widget_get_root (parent);

  /* outside the app's window (a test) there are no settings: the default, off */
  return root && g_object_get_data (G_OBJECT (root), "cal-shell")
         && g_settings_get_boolean (cal_window_get_settings (parent), "real-event-colors");
}

static GtkWidget *
swatch_new (Picker *picker, int index, guint32 current_display)
{
  const Color *color = &g_array_index (picker->colors, Color, index);
  Swatch *swatch = g_new0 (Swatch, 1);
  GtkWidget *area = gtk_drawing_area_new (), *button = neo_pressable_new (area);
  g_autofree char *name = NULL;

  swatch->color = color->display;
  swatch->checked = color->display == current_display;
  gtk_widget_set_size_request (area, SWATCH, SWATCH);
  gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (area), draw_swatch, swatch, g_free);
  neo_pressable_set_ripple (NEO_PRESSABLE (button), NEO_RIPPLE_BOUNDED, SWATCH / 2);
  g_object_set_data (G_OBJECT (button), "cal-index", GINT_TO_POINTER (index));
  g_signal_connect (button, "clicked", G_CALLBACK (on_swatch), picker);
  name = g_strdup_printf (swatch->checked ? _("Color %d selected") : _("Color %d"), index + 1);
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
  return button;
}

static void
show (GtkWidget *parent, const char *title, const guint32 *colors, int n_colors, guint32 current, gboolean event,
      guint32 calendar_color, CalColorChosen chosen, gpointer data)
{
  Picker *picker = g_new0 (Picker, 1);
  gboolean real = real_colors (parent);
  guint32 current_display = cal_display_color (current & 0xffffff, real);
  GtkWidget *grid = gtk_grid_new (), *scroll = spongy_scroll_view_new ();

  picker->chosen = chosen;
  picker->data = data;
  picker->calendar_color = calendar_color;
  picker->colors = g_array_new (FALSE, FALSE, sizeof (Color));
  for (int i = 0; i < n_colors; i++)
    {
      Color color = { colors[i] & 0xffffff, cal_display_color (colors[i] & 0xffffff, real) };
      gboolean twin = FALSE;

      /* one swatch a display colour, as the colour key map holds one */
      for (guint j = 0; j < picker->colors->len; j++)
        twin |= g_array_index (picker->colors, Color, j).display == color.display;
      if (!twin)
        g_array_append_val (picker->colors, color);
    }
  g_array_sort (picker->colors, compare_hsv);

  for (int i = 0; i < (int) picker->colors->len; i++)
    gtk_grid_attach (GTK_GRID (grid), swatch_new (picker, i, current_display), i % COLUMNS, i / COLUMNS, 1, 1);
  gtk_grid_set_column_homogeneous (GTK_GRID (grid), TRUE);
  gtk_grid_set_row_spacing (GTK_GRID (grid), 12);
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroll), grid);

  picker->dialog = neo_dialog_new (title);
  neo_dialog_set_content (picker->dialog, scroll);
  neo_dialog_add_button (picker->dialog, _("Cancel"), NEO_RESPONSE_CANCEL);
  if (event)
    neo_dialog_add_button (picker->dialog, _("Default"), RESPONSE_DEFAULT);
  g_signal_connect_data (picker->dialog, "response", G_CALLBACK (on_response), picker, picker_free, 0);
  neo_dialog_present (picker->dialog, parent);
}

void
cal_color_picker_show (GtkWidget *parent, const char *title, const guint32 *colors, int n_colors, guint32 current,
                       CalColorChosen chosen, gpointer data)
{
  show (parent, title, colors, n_colors, current, FALSE, 0, chosen, data);
}

void
cal_event_color_picker_show (GtkWidget *parent, const guint32 *colors, int n_colors, guint32 current,
                             guint32 calendar_color, CalColorChosen chosen, gpointer data)
{
  show (parent, _("Event color"), colors, n_colors, current, TRUE, calendar_color & 0xffffff, chosen, data);
}
