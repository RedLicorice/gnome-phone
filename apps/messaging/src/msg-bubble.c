/* A message's bubble (msg-bubble.h). */
#include "msg-bubble.h"

#include <math.h>

#define SNAP 20                 /* message_bubble_width_snap */
#define MIN_HEIGHT 48

struct _MsgBubble {
  GtkWidget parent;
  GtkWidget *child;
};

G_DEFINE_FINAL_TYPE (MsgBubble, msg_bubble, GTK_TYPE_WIDGET)

static void
msg_bubble_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *min, int *nat,
                    int *min_baseline, int *nat_baseline)
{
  MsgBubble *self = MSG_BUBBLE (widget);

  if (orientation == GTK_ORIENTATION_HORIZONTAL)
    {
      int child_min, child_nat;

      /* Height-for-width only: the width does not depend on a height. A box that allocates the bubble asks for its
       * width at the row's height; passing that height on makes every wrapping label search the narrowest width
       * that fits it (GtkLabel's width-for-height, a full Pango relayout per step), about 30 relayouts per message */
      gtk_widget_measure (self->child, orientation, -1, &child_min, &child_nat, NULL, NULL);
      /* MessageBubbleBackground.onMeasure: the width rounded up to the snap */
      *min = child_min;
      *nat = (int) ceil (child_nat / (double) SNAP) * SNAP;
    }
  else
    {
      gtk_widget_measure (self->child, orientation, for_size, min, nat, NULL, NULL);
      *min = MAX (*min, MIN_HEIGHT);
      *nat = MAX (*nat, MIN_HEIGHT);
    }
}

/* the text wraps: its height follows the width it gets */
static GtkSizeRequestMode
msg_bubble_get_request_mode (GtkWidget *widget)
{
  return GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH;
}

static void
msg_bubble_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  gtk_widget_allocate (MSG_BUBBLE (widget)->child, width, height, -1, NULL);
}

static void
msg_bubble_dispose (GObject *object)
{
  g_clear_pointer (&MSG_BUBBLE (object)->child, gtk_widget_unparent);
  G_OBJECT_CLASS (msg_bubble_parent_class)->dispose (object);
}

static void
msg_bubble_class_init (MsgBubbleClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = msg_bubble_dispose;
  widget_class->get_request_mode = msg_bubble_get_request_mode;
  widget_class->measure = msg_bubble_measure;
  widget_class->size_allocate = msg_bubble_size_allocate;
  gtk_widget_class_set_css_name (widget_class, "msg-bubble");
}

static void
msg_bubble_init (MsgBubble *self)
{
}

GtkWidget *
msg_bubble_new (GtkWidget *child)
{
  MsgBubble *self = g_object_new (MSG_TYPE_BUBBLE, NULL);

  self->child = child;
  gtk_widget_set_parent (child, GTK_WIDGET (self));
  return GTK_WIDGET (self);
}
