/* CtPage (ct-page.h). */
#include "ct-page.h"
#include "ct-ui.h"
#include "ct-window.h"

#include <glib/gi18n.h>
#include <neo.h>

struct _CtPage {
  GtkBox parent;
  GtkWidget *window;
  CtPageBack back;
  gpointer back_data;
  gboolean translucent;
  int width, height;
};

G_DEFINE_FINAL_TYPE (CtPage, ct_page, GTK_TYPE_BOX)

static guint resized_signal;

/* "resized" before the children are placed, so that what it changes (a margin) takes effect in this same pass */
static void
ct_page_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  CtPage *self = CT_PAGE (widget);

  if (width != self->width || height != self->height)
    {
      self->width = width;
      self->height = height;
      g_signal_emit (self, resized_signal, 0, width, height);
    }
  GTK_WIDGET_CLASS (ct_page_parent_class)->size_allocate (widget, width, height, baseline);
}

static void
ct_page_class_init (CtPageClass *klass)
{
  GTK_WIDGET_CLASS (klass)->size_allocate = ct_page_size_allocate;
  gtk_widget_class_set_css_name (GTK_WIDGET_CLASS (klass), "ct-page");
  resized_signal = g_signal_new ("resized", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                 G_TYPE_NONE, 2, G_TYPE_INT, G_TYPE_INT);
}

static void
ct_page_init (CtPage *self)
{
  gtk_orientable_set_orientation (GTK_ORIENTABLE (self), GTK_ORIENTATION_VERTICAL);
}

GtkWidget *
ct_page_new (GtkWidget *window)
{
  CtPage *self = g_object_new (CT_TYPE_PAGE, NULL);

  self->window = window;
  gtk_widget_add_css_class (GTK_WIDGET (self), "neo-ground");   /* it lies over the page it was opened from */
  return GTK_WIDGET (self);
}

GtkWidget *
ct_page_get_window (CtPage *self)
{
  return self->window;
}

void
ct_page_set_back_handler (CtPage *self, CtPageBack back, gpointer data)
{
  self->back = back;
  self->back_data = data;
}

void
ct_page_back (CtPage *self)
{
  if (self->back && self->back (self, self->back_data))
    return;
  ct_window_pop (self->window, GTK_WIDGET (self));
}

void
ct_page_set_translucent (CtPage *self, gboolean translucent)
{
  self->translucent = translucent;
  if (translucent)
    {
      gtk_widget_add_css_class (GTK_WIDGET (self), "translucent");
      gtk_widget_remove_css_class (GTK_WIDGET (self), "neo-ground");
    }
}

gboolean
ct_page_get_translucent (CtPage *self)
{
  return self->translucent;
}

static void
on_nav (NeoPressable *button, CtPage *self)
{
  ct_page_back (self);
}

GtkWidget *
ct_page_toolbar (CtPage *self, const char *title, gboolean close)
{
  GtkWidget *bar = neo_header_new (title, FALSE);

  if (close)
    {
      GtkWidget *button = ct_icon_button ("window-close-symbolic", _("Cancel"));

      g_signal_connect (button, "clicked", G_CALLBACK (on_nav), self);
      gtk_box_prepend (GTK_BOX (bar), button);
    }
  else
    neo_header_add_back (bar, G_CALLBACK (on_nav), self);
  return bar;
}

GtkWidget *
ct_page_column (CtPage *self, const char *title, GtkWidget **header)
{
  GtkWidget *content, *cards = neo_page_new (title, G_CALLBACK (on_nav), self, &content);

  gtk_widget_set_vexpand (cards, TRUE);
  gtk_box_append (GTK_BOX (self), cards);
  if (header)
    *header = neo_page_get_header (cards);
  return content;
}
