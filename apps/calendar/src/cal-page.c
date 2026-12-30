/* CalPage (cal-page.h). */
#include "cal-page.h"
#include "cal-window.h"

#include <neo.h>

struct _CalPage {
  GtkBox parent;
  GtkWidget *window;
  CalPageBack back;
  gpointer back_data;
};

G_DEFINE_FINAL_TYPE (CalPage, cal_page, GTK_TYPE_BOX)

static void
cal_page_class_init (CalPageClass *klass)
{
}

static void
cal_page_init (CalPage *self)
{
  gtk_orientable_set_orientation (GTK_ORIENTABLE (self), GTK_ORIENTATION_VERTICAL);
  gtk_widget_add_css_class (GTK_WIDGET (self), "neo-ground");   /* it lies over the page it was opened from */
}

GtkWidget *
cal_page_new (GtkWidget *window)
{
  CalPage *self = g_object_new (CAL_TYPE_PAGE, NULL);

  self->window = window;
  return GTK_WIDGET (self);
}

void
cal_page_set_back_handler (CalPage *self, CalPageBack back, gpointer data)
{
  self->back = back;
  self->back_data = data;
}

void
cal_page_back (CalPage *self)
{
  if (self->back && self->back (self, self->back_data))
    return;
  cal_window_pop (self->window);
}

static void
on_back (NeoPressable *button, CalPage *self)
{
  cal_page_back (self);
}

GtkWidget *
cal_page_header (CalPage *self, const char *title)
{
  GtkWidget *bar = neo_header_new (title, FALSE);

  neo_header_add_back (bar, G_CALLBACK (on_back), self);
  gtk_box_append (GTK_BOX (self), bar);
  return bar;
}

GtkWidget *
cal_page_column (CalPage *self, const char *title, GtkWidget **cards)
{
  GtkWidget *content, *page = neo_page_new (title, G_CALLBACK (on_back), self, &content);

  gtk_widget_set_vexpand (page, TRUE);
  gtk_box_append (GTK_BOX (self), page);
  if (cards)
    *cards = page;
  return content;
}

GtkWidget *
cal_page_action (const char *icon_name, const char *name)
{
  GtkWidget *button = neo_icon_button_new (icon_name);

  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
  return button;
}
