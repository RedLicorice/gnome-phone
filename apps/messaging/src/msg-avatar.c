/* Messaging's avatar (msg-avatar.h). */
#include "msg-avatar.h"

#include <math.h>
#include <neo.h>

#define MAX_PEOPLE 4

typedef struct {
  char *name, *identifier;      /* the letter and the tint; without a letter in the name, the person glyph */
  GdkTexture *photo;
} Person;

struct _MsgAvatar {
  GtkWidget parent;
  int size;
  Person people[MAX_PEOPLE];
  int count;
  gboolean checked;
};

G_DEFINE_FINAL_TYPE (MsgAvatar, msg_avatar, GTK_TYPE_WIDGET)

GdkRGBA
msg_avatar_color (const char *name)
{
  return neo_tint_color (neo_tint_name (name));
}

static void
clear_people (MsgAvatar *self)
{
  for (int i = 0; i < self->count; i++)
    {
      g_clear_pointer (&self->people[i].name, g_free);
      g_clear_pointer (&self->people[i].identifier, g_free);
      g_clear_object (&self->people[i].photo);
    }
  self->count = 0;
}

static void
set_one (Person *person, const char *name, const char *identifier, GBytes *photo)
{
  person->name = g_strdup (name);
  person->identifier = g_strdup (identifier);
  if (photo)
    person->photo = gdk_texture_new_from_bytes (photo, NULL);
}

void
msg_avatar_set_person (MsgAvatar *self, const char *name, const char *identifier, GBytes *photo)
{
  clear_people (self);
  set_one (&self->people[0], name, identifier, photo);
  self->count = 1;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
msg_avatar_set_group (MsgAvatar *self, const char * const *names, const char * const *identifiers,
                      GBytes * const *photos)
{
  clear_people (self);
  for (int i = 0; names && names[i] && i < MAX_PEOPLE; i++, self->count++)
    set_one (&self->people[i], names[i], identifiers ? identifiers[i] : NULL, photos ? photos[i] : NULL);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
msg_avatar_set_checked (MsgAvatar *self, gboolean checked)
{
  if (self->checked == checked)
    return;
  self->checked = checked;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

/* --- drawing */

static void
draw_person (MsgAvatar *self, GtkSnapshot *snapshot, const Person *person, double x, double y, double d)
{
  neo_avatar_append (snapshot, GTK_WIDGET (self), x + d / 2, y + d / 2, d, person->identifier, person->name,
                     "messaging-person-symbolic", person->photo);
}

static void
msg_avatar_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  MsgAvatar *self = MSG_AVATAR (widget);
  double w = gtk_widget_get_width (widget);

  if (self->checked)
    {
      /* picked: the main action's disc with a check on it */
      GdkRGBA accent = neo_accent_fill (), white = neo_color (NEO_ON_PRIMARY);
      GskRoundedRect disc;

      gsk_rounded_rect_init_from_rect (&disc, &GRAPHENE_RECT_INIT (0, 0, w, w), w / 2);
      if (neo_theme_is_glass ())
        neo_glass_append (snapshot, &disc, 1);
      else
        {
          gtk_snapshot_push_rounded_clip (snapshot, &disc);
          gtk_snapshot_append_color (snapshot, &accent, &disc.bounds);
          gtk_snapshot_pop (snapshot);
        }
      neo_snapshot_icon (snapshot, widget, "messaging-checkmark-symbolic", w / 4, w / 4, w / 2, &white);
      return;
    }
  switch (self->count)
    {
    case 0:
      break;
    case 1:
      draw_person (self, snapshot, &self->people[0], 0, 0, w);
      break;
    case 2:
      {
        /* AvatarGroupRequestDescriptor: two circles of (2 - √2) W, at the top-left and bottom-right corners */
        double d = (2 - G_SQRT2) * w;

        draw_person (self, snapshot, &self->people[0], 0, 0, d);
        draw_person (self, snapshot, &self->people[1], w - d, w - d, d);
        break;
      }
    case 3:
      {
        /* radius W/4: two at the bottom, the third above them touching both */
        double d = w / 2, top = (w - w / 4) - (w / 4) * sqrt (3) - w / 4;

        draw_person (self, snapshot, &self->people[0], w / 4, top, d);
        draw_person (self, snapshot, &self->people[1], 0, w / 2, d);
        draw_person (self, snapshot, &self->people[2], w / 2, w / 2, d);
        break;
      }
    default:
      for (int i = 0; i < MAX_PEOPLE; i++)
        draw_person (self, snapshot, &self->people[i], (i % 2) * w / 2, (i / 2) * w / 2, w / 2);
    }
}

static void
msg_avatar_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *min, int *nat,
                    int *min_baseline, int *nat_baseline)
{
  *min = *nat = MSG_AVATAR (widget)->size;
}

static void
msg_avatar_finalize (GObject *object)
{
  clear_people (MSG_AVATAR (object));
  G_OBJECT_CLASS (msg_avatar_parent_class)->finalize (object);
}

static void
msg_avatar_class_init (MsgAvatarClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->finalize = msg_avatar_finalize;
  widget_class->snapshot = msg_avatar_snapshot;
  widget_class->measure = msg_avatar_measure;
  gtk_widget_class_set_css_name (widget_class, "msg-avatar");
  gtk_widget_class_set_accessible_role (widget_class, GTK_ACCESSIBLE_ROLE_IMG);
}

static void
msg_avatar_init (MsgAvatar *self)
{
  gtk_widget_set_halign (GTK_WIDGET (self), GTK_ALIGN_START);
  gtk_widget_set_valign (GTK_WIDGET (self), GTK_ALIGN_START);
}

GtkWidget *
msg_avatar_new (int size)
{
  MsgAvatar *self = g_object_new (MSG_TYPE_AVATAR, NULL);

  self->size = size;
  return GTK_WIDGET (self);
}
