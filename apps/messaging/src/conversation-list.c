/* The conversation list (conversation-list.h). */
#include "conversation-list.h"
#include "blocked-numbers.h"
#include "sms-agent.h"
#include "sms-provider.h"
#include "msg-add-contact.h"
#include "msg-assistant.h"
#include "msg-avatar.h"
#include "msg-dates.h"
#include "msg-markdown.h"
#include "msg-people.h"
#include "msg-directory.h"
#include "msg-swipe.h"
#include "msg-ui.h"

#include <glib/gi18n.h>
#include <math.h>
#include <neo.h>
#include <spongy-gtk.h>

#define SNIPPET_LINES_UNREAD 3
#define FAB_MARGIN 16           /* neo_main_button_new's, over the snackbar */
#define REFRESH_MS (60 * 1000)  /* "Just now" becomes "1 min" */

typedef struct {
  gint64 id;
  gboolean archived;
  char *destination;            /* the one other participant as stored, for Block; NULL in a group */
  MsgPerson *person;            /* that participant, for Add contact and their avatar; NULL in a group */
  GtkWidget *swipe, *avatar;
} Row;

struct _ConversationList {
  GtkWidget parent;
  SmsClient *client;
  Contacts *contacts;
  GSettings *settings;          /* de.yesman.Messaging: Swipe to delete */
  gboolean archived;

  GtkWidget *box;               /* the page, under its snackbar */
  GtkWidget *bar, *select_bar;
  GtkWidget *archive_action, *unarchive_action, *add_contact_action, *block_action;
  GtkWidget *scroll, *list, *empty, *fab;
  GtkWidget *strip, *chips;     /* the groups (SMS, and each provider of messaging.conf), main list only */
  char *chips_key;              /* the groups the chips were made for: they are made again when the file changes */
  char *group;                  /* the group shown ("" is SMS); NULL: all of them (archived) */
  NeoSnackbar *snackbar;
  GHashTable *rows;             /* id -> Row */
  GHashTable *selected;         /* ids */
  guint refresh_id;
  gboolean at_top;
};

G_DEFINE_FINAL_TYPE (ConversationList, conversation_list, GTK_TYPE_WIDGET)

enum { OPEN_CONVERSATION, START_CHAT, SHOW_ARCHIVED, SHOW_BLOCKED, SHOW_SETTINGS, CLOSED, AT_TOP_CHANGED, N_SIGNALS };
static guint signals[N_SIGNALS];

static void reload (ConversationList *self);

static const char *
country (ConversationList *self)
{
  return sms_client_get_country (self->client);
}

/* the one conversation selected, when it is with one person who is not blocked yet: what Block acts on */
static Row *
blockable (ConversationList *self)
{
  GHashTableIter iter;
  gpointer key;
  Row *row;

  if (g_hash_table_size (self->selected) != 1)
    return NULL;
  g_hash_table_iter_init (&iter, self->selected);
  g_hash_table_iter_next (&iter, &key, NULL);
  row = g_hash_table_lookup (self->rows, key);
  if (!row || !row->destination || sms_agent_name (row->destination)
      || blocked_numbers_contains (blocked_numbers_get_default (), row->destination, country (self)))
    return NULL;
  return row;
}

/* the one conversation selected, when it is with one person who is not a contact: what Add contact acts on
 * (MultiSelectActionModeCallback: one selected, not a group, no lookup key) */
static Row *
addable (ConversationList *self)
{
  GHashTableIter iter;
  gpointer key;
  Row *row;

  if (g_hash_table_size (self->selected) != 1)
    return NULL;
  g_hash_table_iter_init (&iter, self->selected);
  g_hash_table_iter_next (&iter, &key, NULL);
  row = g_hash_table_lookup (self->rows, key);
  return row && msg_contact_can_add (row->person) ? row : NULL;
}

/* --- select mode (§1.11) */

static gboolean
selecting (ConversationList *self)
{
  return g_hash_table_size (self->selected) > 0;
}

static void
sync_select (ConversationList *self)
{
  gboolean any_archived = FALSE, any_unarchived = FALSE;
  GHashTableIter iter;
  gpointer key, value;

  g_hash_table_iter_init (&iter, self->rows);
  while (g_hash_table_iter_next (&iter, &key, &value))
    {
      Row *row = value;
      gboolean on = g_hash_table_contains (self->selected, key);

      msg_avatar_set_checked (MSG_AVATAR (row->avatar), on);
      /* no swiping while selecting, nor in the archived list */
      msg_swipe_set_enabled (MSG_SWIPE (row->swipe), !self->archived && !selecting (self));
      if (on)
        {
          any_archived |= row->archived;
          any_unarchived |= !row->archived;
        }
    }
  gtk_widget_set_visible (self->select_bar, selecting (self));
  gtk_widget_set_visible (self->bar, !selecting (self));
  gtk_widget_set_visible (self->archive_action, any_unarchived);
  gtk_widget_set_visible (self->unarchive_action, any_archived);
  gtk_widget_set_visible (self->add_contact_action, addable (self) != NULL);
  gtk_widget_set_visible (self->block_action, blockable (self) != NULL);
  if (self->fab)
    gtk_widget_set_visible (self->fab, !selecting (self));
  g_signal_emit (self, signals[AT_TOP_CHANGED], 0);
}

static void
toggle_selected (ConversationList *self, gint64 id)
{
  if (!g_hash_table_remove (self->selected, &id))
    g_hash_table_add (self->selected, g_memdup2 (&id, sizeof id));
  sync_select (self);
}

gboolean
conversation_list_back (ConversationList *self)
{
  if (!selecting (self))
    return FALSE;
  g_hash_table_remove_all (self->selected);
  sync_select (self);
  return TRUE;
}

/* the selected ids, and select mode left */
static GArray *
take_selected (ConversationList *self)
{
  GArray *ids = g_array_new (FALSE, FALSE, sizeof (gint64));
  GHashTableIter iter;
  gpointer key;

  g_hash_table_iter_init (&iter, self->selected);
  while (g_hash_table_iter_next (&iter, &key, NULL))
    g_array_append_val (ids, *(gint64 *) key);
  g_hash_table_remove_all (self->selected);
  sync_select (self);
  return ids;
}

typedef struct {
  ConversationList *self;
  GArray *ids;
  gboolean archived;
} Undo;

static void
undo_free (gpointer data)
{
  Undo *undo = data;

  g_array_unref (undo->ids);
  g_object_unref (undo->self);
  g_free (undo);
}

static void
on_undo (gpointer data)
{
  Undo *undo = data;

  for (guint i = 0; i < undo->ids->len; i++)
    sms_client_set_archived (undo->self->client, g_array_index (undo->ids, gint64, i), !undo->archived);
}

/* archives or unarchives them, with the snackbar's Undo: "2 archived" */
static void
set_archived (ConversationList *self, GArray *ids, gboolean archived)
{
  Undo *undo = g_new0 (Undo, 1);
  g_autofree char *text = NULL;

  for (guint i = 0; i < ids->len; i++)
    sms_client_set_archived (self->client, g_array_index (ids, gint64, i), archived);
  text = g_strdup_printf (archived ? ngettext ("%d archived", "%d archived", ids->len)
                                   : ngettext ("%d unarchived", "%d unarchived", ids->len), ids->len);
  undo->self = g_object_ref (self);
  undo->ids = g_array_ref (ids);
  undo->archived = archived;
  /* the undo lives as long as the snackbar might call it */
  g_object_set_data_full (G_OBJECT (self->snackbar), "msg-undo", undo, undo_free);
  neo_snackbar_show (self->snackbar, text, _("Undo"), on_undo, undo, NEO_SNACKBAR_LONG);
}

static void
on_archive (ConversationList *self)
{
  g_autoptr(GArray) ids = take_selected (self);

  set_archived (self, ids, TRUE);
}

static void
on_unarchive (ConversationList *self)
{
  g_autoptr(GArray) ids = take_selected (self);

  set_archived (self, ids, FALSE);
}

static void
on_delete_response (NeoDialog *dialog, int response, gpointer data)
{
  ConversationList *self = data;
  GArray *ids = g_object_get_data (G_OBJECT (dialog), "ids");

  if (response == NEO_RESPONSE_OK)
    for (guint i = 0; i < ids->len; i++)
      sms_client_delete_conversation (self->client, g_array_index (ids, gint64, i));
}

static void
on_delete (ConversationList *self)
{
  GArray *ids = take_selected (self);
  NeoDialog *dialog = neo_dialog_new (ngettext ("Delete this conversation?", "Delete these conversations?",
                                                ids->len));

  g_object_set_data_full (G_OBJECT (dialog), "ids", ids, (GDestroyNotify) g_array_unref);
  neo_dialog_add_button (dialog, _("Cancel"), NEO_RESPONSE_CANCEL);
  neo_dialog_add_button (dialog, _("Delete"), NEO_RESPONSE_OK);
  g_signal_connect (dialog, "response", G_CALLBACK (on_delete_response), self);
  neo_dialog_present (dialog, GTK_WIDGET (self));
}

/* Block: the number goes on the blocked list (the Phone's too) and the conversation is archived; the service then
 * keeps what it sends without a notification. Undo takes both back. */

typedef struct {
  ConversationList *self;
  gint64 id;
  char *destination;
} Block;

static void
block_free (gpointer data)
{
  Block *block = data;

  g_object_unref (block->self);
  g_free (block->destination);
  g_free (block);
}

static void
on_block_undo (gpointer data)
{
  Block *block = data;
  g_autoptr(GError) error = NULL;

  if (!blocked_numbers_remove (blocked_numbers_get_default (), block->destination, country (block->self), &error))
    {
      g_warning ("messaging: %s", error->message);
      return;
    }
  sms_client_set_archived (block->self->client, block->id, FALSE);
  neo_snackbar_show (block->self->snackbar, _("Contact unblocked & unarchived"), NULL, NULL, NULL,
                     NEO_SNACKBAR_LONG);
}

static void
on_block_response (NeoDialog *dialog, int response, gpointer data)
{
  ConversationList *self = data;
  Block *block = g_object_steal_data (G_OBJECT (dialog), "block");
  g_autoptr(GError) error = NULL;

  if (response != NEO_RESPONSE_OK)
    {
      block_free (block);
      return;
    }
  if (!blocked_numbers_add (blocked_numbers_get_default (), block->destination, country (self), &error))
    {
      g_warning ("messaging: %s", error->message);
      block_free (block);
      return;
    }
  sms_client_set_archived (self->client, block->id, TRUE);
  /* the undo lives as long as the snackbar might call it */
  g_object_set_data_full (G_OBJECT (self->snackbar), "msg-undo", block, block_free);
  neo_snackbar_show (self->snackbar, _("Contact blocked & archived"), _("Undo"), on_block_undo, block,
                     NEO_SNACKBAR_LONG);
}

static void
on_block (ConversationList *self)
{
  Row *row = blockable (self);
  Block *block;
  g_autofree char *title = NULL;
  NeoDialog *dialog;

  if (!row)
    return;
  block = g_new0 (Block, 1);
  block->self = g_object_ref (self);
  block->id = row->id;
  block->destination = g_strdup (row->destination);
  g_array_unref (take_selected (self));
  /* Bugle names the number as stored, not the contact */
  title = g_strdup_printf (_("Block %s?"), block->destination);
  dialog = neo_dialog_new (title);
  neo_dialog_add_button (dialog, _("Cancel"), NEO_RESPONSE_CANCEL);
  neo_dialog_add_button (dialog, _("OK"), NEO_RESPONSE_OK);
  g_object_set_data (G_OBJECT (dialog), "block", block);
  g_signal_connect (dialog, "response", G_CALLBACK (on_block_response), self);
  neo_dialog_present (dialog, GTK_WIDGET (self));
}

/* Add contact: "Add to Contacts?" for the person, and select mode left
 * (AbstractConversationListActivity.onActionBarAddContact) */
static void
on_add_contact (ConversationList *self)
{
  Row *row = addable (self);

  if (!row)
    return;
  msg_contact_confirm_add (GTK_WIDGET (self), row->person);
  g_array_unref (take_selected (self));
}

/* --- rows (§1.4, §1.5) */

static void
on_row_clicked (GtkWidget *pressable, gpointer data)
{
  ConversationList *self = g_object_get_data (G_OBJECT (pressable), "list");
  gint64 id = *(gint64 *) g_object_get_data (G_OBJECT (pressable), "id");

  if (selecting (self))
    toggle_selected (self, id);
  else
    g_signal_emit (self, signals[OPEN_CONVERSATION], 0, id);
}

static void
on_row_long_pressed (GtkWidget *pressable, gpointer data)
{
  ConversationList *self = g_object_get_data (G_OBJECT (pressable), "list");
  gint64 id = *(gint64 *) g_object_get_data (G_OBJECT (pressable), "id");

  toggle_selected (self, id);
}

/* the avatar (ContactIconView): while selecting, a tap on it is the row's; else the person's card, or "Add to
 * Contacts?"; a group's takes the tap and does nothing. A long press is the row's. */
static void
on_avatar_clicked (GtkWidget *pressable, gpointer data)
{
  ConversationList *self = g_object_get_data (G_OBJECT (pressable), "list");
  gint64 id = *(gint64 *) g_object_get_data (G_OBJECT (pressable), "id");
  Row *row = g_hash_table_lookup (self->rows, &id);

  if (selecting (self))
    toggle_selected (self, id);
  else if (row && row->person)
    msg_contact_show_or_add (pressable, row->person);
}

static GtkWidget *
text_label (const char *text, const char *css)
{
  GtkWidget *label = gtk_label_new (text);

  gtk_label_set_xalign (GTK_LABEL (label), 0);
  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
  gtk_widget_add_css_class (label, css);
  return label;
}

/* the status words where the time goes: "Draft", "Sending…", "Not sent. Tap to try again." */
static char *
row_time (const SmsConversation *conversation, gboolean *failed, gint64 now)
{
  *failed = FALSE;
  if (conversation->show_draft)
    return g_strdup (_("Draft"));
  switch (conversation->latest_status)
    {
    case MESSAGE_STATUS_OUTGOING_YET_TO_SEND:
    case MESSAGE_STATUS_OUTGOING_SENDING:
    case MESSAGE_STATUS_OUTGOING_RESENDING:
    case MESSAGE_STATUS_OUTGOING_AWAITING_RETRY:
      return g_strdup (_("Sending…"));
    case MESSAGE_STATUS_OUTGOING_FAILED:
    case MESSAGE_STATUS_OUTGOING_FAILED_EMERGENCY_NUMBER:
      *failed = TRUE;
      return g_strdup (_("Not sent. Tap to try again."));
    default:
      return msg_dates_conversation (conversation->sort_timestamp, now);
    }
}

/* swiped away: archived, with Undo ("1 archived") */
/* archived, with Undo; or with "Swipe to delete" on, a swipe to the right deletes it, with no Undo and no question
 * (ConversationListItemView.onSwipeComplete) */
static void
on_swiped (GtkWidget *swipe, gboolean right, gpointer data)
{
  ConversationList *self = data;
  g_autoptr(GArray) ids = g_array_new (FALSE, FALSE, sizeof (gint64));
  gint64 id = *(gint64 *) g_object_get_data (G_OBJECT (swipe), "id");

  if (right && g_settings_get_boolean (self->settings, "swipe-right-deletes"))
    {
      sms_client_delete_conversation (self->client, id);
      neo_snackbar_show (self->snackbar, _("Conversation deleted"), NULL, NULL, NULL, NEO_SNACKBAR_LONG);
      return;
    }
  g_array_append_val (ids, id);
  set_archived (self, ids, TRUE);
}

static GtkWidget *
make_row (ConversationList *self, const SmsConversation *conversation, gint64 now)
{
  g_autoptr(GPtrArray) people = msg_people_new (self->contacts, (const char * const *) conversation->destinations,
                                                sms_client_get_country (self->client));
  g_autofree char *name = msg_people_name (people);
  g_autofree char *time = NULL;
  gboolean failed, unread = !conversation->read;
  GtkWidget *content = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 18);
  GtkWidget *avatar = msg_avatar_new (MSG_AVATAR_ROW);
  GtkWidget *column = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  GtkWidget *head = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *name_label, *snippet, *time_label, *pressable, *avatar_pressable;
  g_autofree char *preview = NULL;
  Row *row = g_new0 (Row, 1);

  /* the avatar: the person's, or the group's (up to four) */
  msg_avatar_set_people (MSG_AVATAR (avatar), people);
  avatar_pressable = neo_pressable_new (avatar);
  neo_pressable_set_ripple (NEO_PRESSABLE (avatar_pressable), NEO_RIPPLE_NONE, 0);
  gtk_widget_set_valign (avatar_pressable, GTK_ALIGN_START);
  gtk_box_append (GTK_BOX (content), avatar_pressable);

  name_label = text_label (name, "neo-row-title");
  /* the text as one line of plain words: GtkLabel's line limit counts per paragraph, and an agent's reply has dozens */
  preview = msg_markdown_preview (conversation->show_draft ? conversation->draft : conversation->snippet, 0);
  snippet = text_label (preview, "neo-row-sub");
  time = row_time (conversation, &failed, now);
  time_label = text_label (time, "neo-row-sub");
  /* unread: strong, the snippet up to 3 lines; read: 1 line */
  if (unread)
    {
      gtk_widget_add_css_class (snippet, "neo-strong");
      gtk_widget_add_css_class (time_label, "neo-strong");
      gtk_label_set_wrap (GTK_LABEL (snippet), TRUE);
      gtk_label_set_wrap_mode (GTK_LABEL (snippet), PANGO_WRAP_WORD_CHAR);
      gtk_label_set_lines (GTK_LABEL (snippet), SNIPPET_LINES_UNREAD);
    }
  else
    gtk_label_set_single_line_mode (GTK_LABEL (snippet), TRUE);
  if (conversation->show_draft)
    gtk_widget_add_css_class (snippet, "msg-draft");
  /* the time at the name's end; what went wrong is a sentence, on a line of its own */
  gtk_widget_set_hexpand (name_label, TRUE);
  gtk_box_append (GTK_BOX (head), name_label);
  gtk_box_append (GTK_BOX (column), head);
  gtk_box_append (GTK_BOX (column), snippet);
  if (failed)
    {
      gtk_widget_remove_css_class (time_label, "neo-row-sub");
      gtk_widget_add_css_class (time_label, "neo-danger");
      gtk_widget_add_css_class (time_label, "msg-failed");
      gtk_label_set_ellipsize (GTK_LABEL (time_label), PANGO_ELLIPSIZE_NONE);
      gtk_label_set_wrap (GTK_LABEL (time_label), TRUE);
      gtk_box_append (GTK_BOX (column), time_label);
    }
  else
    {
      gtk_label_set_ellipsize (GTK_LABEL (time_label), PANGO_ELLIPSIZE_NONE);
      gtk_widget_set_valign (time_label, GTK_ALIGN_BASELINE_CENTER);
      gtk_box_append (GTK_BOX (head), time_label);
    }
  gtk_widget_set_hexpand (column, TRUE);
  gtk_widget_set_valign (column, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (content), column);
  gtk_widget_add_css_class (content, "neo-row");

  pressable = neo_pressable_new (content);
  row->id = conversation->id;
  row->archived = conversation->archived;
  if (g_strv_length (conversation->destinations) == 1)
    row->destination = g_strdup (conversation->destinations[0]);
  if (people->len == 1)
    row->person = msg_person_copy (people->pdata[0]);
  row->avatar = avatar;
  g_object_set_data (G_OBJECT (pressable), "list", self);
  g_object_set_data_full (G_OBJECT (pressable), "id", g_memdup2 (&row->id, sizeof row->id), g_free);
  g_signal_connect (pressable, "clicked", G_CALLBACK (on_row_clicked), NULL);
  g_signal_connect (pressable, "long-pressed", G_CALLBACK (on_row_long_pressed), NULL);
  g_object_set_data (G_OBJECT (avatar_pressable), "list", self);
  g_object_set_data_full (G_OBJECT (avatar_pressable), "id", g_memdup2 (&row->id, sizeof row->id), g_free);
  g_signal_connect (avatar_pressable, "clicked", G_CALLBACK (on_avatar_clicked), NULL);
  g_signal_connect (avatar_pressable, "long-pressed", G_CALLBACK (on_row_long_pressed), NULL);
  g_hash_table_insert (self->rows, g_memdup2 (&row->id, sizeof row->id), row);
  gtk_accessible_update_property (GTK_ACCESSIBLE (pressable), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
  row->swipe = msg_swipe_new (pressable,
                              g_settings_get_boolean (self->settings, "swipe-right-deletes")
                              ? "messaging-delete-symbolic" : "messaging-archive-symbolic",
                              "messaging-archive-symbolic");
  g_object_set_data_full (G_OBJECT (row->swipe), "id", g_memdup2 (&row->id, sizeof row->id), g_free);
  g_signal_connect (row->swipe, "swiped", G_CALLBACK (on_swiped), self);
  return row->swipe;
}

static void
row_free (gpointer data)
{
  Row *row = data;

  g_free (row->destination);
  msg_person_free (row->person);
  g_free (row);
}

/* --- groups: the conversations by who they are with, taken from messaging.conf (sms-provider.h) */

static char *
group_of (const SmsConversation *conversation)
{
  char *group = sms_provider_group ((const char * const *) conversation->destinations);

  return group ? group : g_strdup ("");
}

static void
on_chip_toggled (GtkToggleButton *chip, gpointer data)
{
  ConversationList *self = data;
  const char *group = g_object_get_data (G_OBJECT (chip), "group");

  if (!gtk_toggle_button_get_active (chip) || !g_strcmp0 (group, self->group))
    return;
  g_free (self->group);
  self->group = g_strdup (group);
  g_settings_set_string (self->settings, "last-group", group);
  reload (self);
}

/* the chips of the groups, made again only when the file's providers are not the ones they were made for; the group
 * shown is the last one used, or the first when it is gone */
static void
sync_chips (ConversationList *self)
{
  g_auto(GStrv) ids = sms_provider_ids ();
  g_autofree char *key = g_strjoinv (",", ids);
  GtkWidget *first = NULL, *child, *active = NULL;

  if (!g_strcmp0 (key, self->chips_key))
    return;
  g_free (self->chips_key);
  self->chips_key = g_steal_pointer (&key);
  while ((child = gtk_widget_get_first_child (self->chips)))
    gtk_box_remove (GTK_BOX (self->chips), child);
  if (!self->group)
    self->group = g_settings_get_string (self->settings, "last-group");
  for (guint i = 0; i <= g_strv_length (ids); i++)
    {
      /* SMS first, then the providers in the file's order */
      const char *group = i ? ids[i - 1] : "";
      g_autofree char *provider_label = i ? sms_provider_label (group) : NULL;
      GtkWidget *chip = msg_chip_new (self->chips, i ? (provider_label ? provider_label : group) : _("SMS"));
      GtkWidget *dot = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);

      gtk_widget_add_css_class (dot, "msg-dot");
      gtk_widget_set_valign (dot, GTK_ALIGN_CENTER);
      gtk_widget_set_visible (dot, FALSE);
      gtk_box_append (GTK_BOX (gtk_button_get_child (GTK_BUTTON (chip))), dot);
      g_object_set_data_full (G_OBJECT (chip), "group", g_strdup (group), g_free);
      g_object_set_data (G_OBJECT (chip), "dot", dot);
      first = first ? first : chip;
      if (!g_strcmp0 (group, self->group))
        active = chip;
    }
  if (!active)
    {
      active = first;
      g_free (self->group);
      self->group = g_strdup ("");
    }
  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (active), TRUE);
  /* listening only now: making the group is not choosing one */
  for (child = gtk_widget_get_first_child (self->chips); child; child = gtk_widget_get_next_sibling (child))
    g_signal_connect (child, "toggled", G_CALLBACK (on_chip_toggled), self);
  /* no provider is no choice: no chips */
  gtk_widget_set_visible (self->strip, g_strv_length (ids) > 0);
}

/* the dot of each chip: some conversation of its group is unread */
static void
sync_dots (ConversationList *self, GHashTable *unread)
{
  for (GtkWidget *chip = gtk_widget_get_first_child (self->chips); chip; chip = gtk_widget_get_next_sibling (chip))
    gtk_widget_set_visible (g_object_get_data (G_OBJECT (chip), "dot"),
                            g_hash_table_contains (unread, g_object_get_data (G_OBJECT (chip), "group")));
}

void
conversation_list_show_group_of (ConversationList *self, gint64 id)
{
  SmsStore *store = sms_client_get_store (self->client);
  g_autoptr(SmsConversation) conversation = store && self->chips ? sms_store_get (store, id) : NULL;
  g_autofree char *group = conversation ? group_of (conversation) : NULL;

  for (GtkWidget *chip = gtk_widget_get_first_child (self->chips); group && chip;
       chip = gtk_widget_get_next_sibling (chip))
    if (!g_strcmp0 (group, g_object_get_data (G_OBJECT (chip), "group")))
      gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (chip), TRUE);
}

/* --- the agents: a list of agents only (their group) has the node's assistant first, then the order of
 * "agents-order", the others after them by name, never by recency: she is where she always is */

static int
agent_rank (char **order, const SmsConversation *conversation)
{
  if (!g_strcmp0 (msg_assistant_destination (), conversation->destinations[0]))
    return -1;
  for (int i = 0; order && order[i]; i++)
    if (!g_strcmp0 (order[i], conversation->destinations[0]))
      return i;
  return G_MAXINT;
}

static int
by_agents_order (gconstpointer a, gconstpointer b, gpointer order)
{
  const SmsConversation *x = *(SmsConversation **) a, *y = *(SmsConversation **) b;
  int rx = agent_rank (order, x), ry = agent_rank (order, y);
  g_autofree char *nx = g_utf8_casefold (sms_agent_name (x->destinations[0]), -1);
  g_autofree char *ny = g_utf8_casefold (sms_agent_name (y->destinations[0]), -1);

  return rx != ry ? (rx < ry ? -1 : 1) : g_utf8_collate (nx, ny);
}

static void
sort_agents (ConversationList *self, GPtrArray *shown)
{
  g_auto(GStrv) order = NULL;

  for (guint i = 0; i < shown->len; i++)
    if (!sms_agent_is_conversation ((const char * const *) ((SmsConversation *) shown->pdata[i])->destinations))
      return;
  order = g_settings_get_strv (self->settings, "agents-order");
  g_ptr_array_sort_with_data (shown, by_agents_order, order);
}

static void
reload (ConversationList *self)
{
  SmsStore *store = sms_client_get_store (self->client);
  g_autoptr(GPtrArray) conversations = store ? sms_store_list_conversations (store, self->archived) : NULL;
  gint64 now = g_get_real_time () / 1000;
  GtkWidget *child;
  GHashTableIter iter;
  gpointer key;
  g_autoptr(GHashTable) unread = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  g_autoptr(GPtrArray) shown = g_ptr_array_new ();

  if (self->chips)
    sync_chips (self);
  while ((child = gtk_widget_get_first_child (self->list)))
    gtk_box_remove (GTK_BOX (self->list), child);
  g_hash_table_remove_all (self->rows);
  for (guint i = 0; conversations && i < conversations->len; i++)
    {
      SmsConversation *conversation = conversations->pdata[i];
      g_autofree char *group = self->chips ? group_of (conversation) : NULL;

      if (group && !conversation->read)
        g_hash_table_add (unread, g_strdup (group));
      if (!group || !g_strcmp0 (group, self->group))
        g_ptr_array_add (shown, conversation);
    }
  if (self->chips)
    sort_agents (self, shown);
  for (guint i = 0; i < shown->len; i++)
    {
      GtkWidget *item = make_row (self, shown->pdata[i], now);

      gtk_widget_add_css_class (item, "neo-li");   /* a slice of the list's card */
      gtk_box_append (GTK_BOX (self->list), item);
    }
  if (self->chips)
    sync_dots (self, unread);
  /* what was selected and is gone stays unselected */
  g_hash_table_iter_init (&iter, self->selected);
  while (g_hash_table_iter_next (&iter, &key, NULL))
    if (!g_hash_table_contains (self->rows, key))
      g_hash_table_iter_remove (&iter);
  gtk_widget_set_visible (self->empty, g_hash_table_size (self->rows) == 0);
  /* the archive's page scrolls all it holds, the main list is what scrolls */
  gtk_widget_set_visible (self->scroll ? self->scroll : self->list, g_hash_table_size (self->rows) > 0);
  sync_select (self);
}

static void
on_changed (SmsClient *client, gint64 conversation, gpointer data)
{
  reload (data);
}

static gboolean
on_refresh (gpointer data)
{
  reload (data);
  return G_SOURCE_CONTINUE;
}

/* --- the page */

gboolean
conversation_list_is_at_top (ConversationList *self)
{
  return !selecting (self) && self->at_top;
}

static void
on_scrolled (GObject *scroll, GParamSpec *pspec, gpointer data)
{
  ConversationList *self = data;
  gboolean at_top = spongy_scroll_view_get_offset (SPONGY_SCROLL_VIEW (scroll)) <= 0;

  if (at_top != self->at_top)
    {
      self->at_top = at_top;
      g_signal_emit (self, signals[AT_TOP_CHANGED], 0);
    }
}

static void
show_archived (gpointer data)
{
  g_signal_emit (data, signals[SHOW_ARCHIVED], 0);
}

static void
show_blocked (gpointer data)
{
  g_signal_emit (data, signals[SHOW_BLOCKED], 0);
}

static void
show_settings (gpointer data)
{
  g_signal_emit (data, signals[SHOW_SETTINGS], 0);
}

static void
on_overflow (GtkWidget *button, gpointer data)
{
  ConversationList *self = data;
  NeoMenu *menu = neo_menu_new ();
  g_auto(GStrv) blocked = blocked_numbers_list (blocked_numbers_get_default ());

  neo_menu_append (menu, _("Archived"), show_archived, self);
  /* only with a blocked contact */
  if (blocked[0])
    neo_menu_append (menu, _("Blocked contacts"), show_blocked, self);
  neo_menu_append (menu, _("Settings"), show_settings, self);
  neo_menu_present (menu, button, NEO_MENU_END);
}

/* the main button rides up over the snackbar while it shows */
static void
on_snackbar_lift (GObject *snackbar, GParamSpec *pspec, gpointer data)
{
  ConversationList *self = data;

  gtk_widget_set_margin_bottom (self->fab, FAB_MARGIN + (int) round (neo_snackbar_get_lift (NEO_SNACKBAR (snackbar))));
}

static void
on_fab (GtkWidget *button, gpointer data)
{
  g_signal_emit (data, signals[START_CHAT], 0);
}

static void
on_back (GtkWidget *button, gpointer data)
{
  g_signal_emit (data, signals[CLOSED], 0);
}

static void
conversation_list_dispose (GObject *object)
{
  ConversationList *self = MSG_CONVERSATION_LIST (object);

  if (self->refresh_id)
    g_source_remove (self->refresh_id);
  self->refresh_id = 0;
  if (self->client)
    g_signal_handlers_disconnect_by_data (self->client, self);
  if (self->contacts)
    g_signal_handlers_disconnect_by_data (self->contacts, self);
  g_signal_handlers_disconnect_by_data (blocked_numbers_get_default (), self);
  if (self->settings)
    g_signal_handlers_disconnect_by_data (self->settings, self);
  g_clear_object (&self->settings);
  g_clear_pointer (&self->chips_key, g_free);
  g_clear_pointer (&self->group, g_free);
  g_clear_object (&self->client);
  g_clear_object (&self->contacts);
  g_clear_pointer (&self->box, gtk_widget_unparent);
  g_clear_pointer (&self->rows, g_hash_table_unref);
  g_clear_pointer (&self->selected, g_hash_table_unref);
  G_OBJECT_CLASS (conversation_list_parent_class)->dispose (object);
}

static void
conversation_list_class_init (ConversationListClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = conversation_list_dispose;
  gtk_widget_class_set_layout_manager_type (widget_class, GTK_TYPE_BIN_LAYOUT);
  gtk_widget_class_set_css_name (widget_class, "msg-conversation-list");
  signals[OPEN_CONVERSATION] = g_signal_new ("open-conversation", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0,
                                             NULL, NULL, NULL, G_TYPE_NONE, 1, G_TYPE_INT64);
  signals[START_CHAT] = g_signal_new ("start-chat", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                      NULL, G_TYPE_NONE, 0);
  signals[SHOW_ARCHIVED] = g_signal_new ("show-archived", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                         NULL, NULL, G_TYPE_NONE, 0);
  signals[SHOW_BLOCKED] = g_signal_new ("show-blocked", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                        NULL, NULL, G_TYPE_NONE, 0);
  signals[SHOW_SETTINGS] = g_signal_new ("show-settings", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                         NULL, NULL, G_TYPE_NONE, 0);
  signals[CLOSED] = g_signal_new ("closed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                  G_TYPE_NONE, 0);
  signals[AT_TOP_CHANGED] = g_signal_new ("at-top-changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                          NULL, NULL, G_TYPE_NONE, 0);
}

static void
conversation_list_init (ConversationList *self)
{
  self->rows = g_hash_table_new_full (g_int64_hash, g_int64_equal, g_free, row_free);
  self->selected = g_hash_table_new_full (g_int64_hash, g_int64_equal, g_free, NULL);
  self->at_top = TRUE;
  gtk_widget_set_focusable (GTK_WIDGET (self), TRUE);
}

/* select mode's bar: the X, no title, Archive or Unarchive, Delete, and Add contact and Block for one person */
static GtkWidget *
make_select_bar (ConversationList *self)
{
  GtkWidget *bar = neo_header_new ("", FALSE);

  g_signal_connect_swapped (msg_header_add_close (bar, _("Done")), "clicked", G_CALLBACK (conversation_list_back), self);
  self->archive_action = msg_header_add_button (bar, "messaging-archive-symbolic", _("Archive"));
  self->unarchive_action = msg_header_add_button (bar, "messaging-unarchive-symbolic", _("Unarchive"));
  g_signal_connect_swapped (msg_header_add_button (bar, "messaging-delete-symbolic", _("Delete")), "clicked",
                            G_CALLBACK (on_delete), self);
  self->add_contact_action = msg_header_add_button (bar, "messaging-people-add-symbolic", _("Add contact"));
  g_signal_connect_swapped (self->add_contact_action, "clicked", G_CALLBACK (on_add_contact), self);
  self->block_action = msg_header_add_button (bar, "messaging-block-symbolic", _("Block"));
  g_signal_connect_swapped (self->archive_action, "clicked", G_CALLBACK (on_archive), self);
  g_signal_connect_swapped (self->unarchive_action, "clicked", G_CALLBACK (on_unarchive), self);
  g_signal_connect_swapped (self->block_action, "clicked", G_CALLBACK (on_block), self);
  /* blocked here or in the Phone: Block goes away for that person */
  g_signal_connect_swapped (blocked_numbers_get_default (), "changed", G_CALLBACK (sync_select), self);
  gtk_widget_set_visible (bar, FALSE);
  return bar;
}

GtkWidget *
conversation_list_new (SmsClient *client, Contacts *contacts, gboolean archived)
{
  ConversationList *self = g_object_new (MSG_TYPE_CONVERSATION_LIST, NULL);
  GtkWidget *page;

  self->client = g_object_ref (client);
  self->contacts = g_object_ref (contacts);
  self->settings = g_settings_new ("de.yesman.Messaging");
  g_signal_connect_swapped (self->settings, "changed::agents-order", G_CALLBACK (reload), self);
  self->archived = archived;
  self->box = gtk_overlay_new ();
  gtk_widget_set_parent (self->box, GTK_WIDGET (self));

  self->list = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (self->list, "neo-list");   /* one card, as tall as its rows */
  gtk_widget_set_valign (self->list, GTK_ALIGN_START);
  gtk_widget_set_overflow (self->list, GTK_OVERFLOW_HIDDEN);
  if (archived)
    {
      GtkWidget *content;

      page = neo_page_new (_("Archived"), G_CALLBACK (on_back), self, &content);
      self->bar = neo_page_get_header (page);
      self->empty = neo_empty_new ("messaging-archive-symbolic", _("Archived conversations appear here"), NULL, NULL,
                                   NULL);
      gtk_box_append (GTK_BOX (content), self->empty);
      gtk_box_append (GTK_BOX (content), self->list);
    }
  else
    {
      GtkWidget *overflow, *scroll = spongy_scroll_view_new ();

      page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
      self->bar = neo_header_new (_("Messaging"), TRUE);
      overflow = msg_header_add_button (self->bar, "messaging-more-symbolic", _("More options"));
      g_signal_connect (overflow, "clicked", G_CALLBACK (on_overflow), self);
      gtk_box_append (GTK_BOX (page), self->bar);
      /* the groups, as chips that scroll sideways when there are more than fit */
      self->strip = gtk_scrolled_window_new ();
      self->chips = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
      gtk_widget_add_css_class (self->chips, "msg-chips");
      gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (self->strip), GTK_POLICY_EXTERNAL, GTK_POLICY_NEVER);
      gtk_scrolled_window_set_propagate_natural_height (GTK_SCROLLED_WINDOW (self->strip), TRUE);
      gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (self->strip), self->chips);
      gtk_widget_set_visible (self->strip, FALSE);
      gtk_box_append (GTK_BOX (page), self->strip);
      gtk_widget_set_margin_bottom (self->list, NEO_MAIN_BUTTON_SPACE);
      spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroll), self->list);
      gtk_widget_set_vexpand (scroll, TRUE);
      g_signal_connect (scroll, "notify::offset", G_CALLBACK (on_scrolled), self);
      gtk_box_append (GTK_BOX (page), scroll);
      self->scroll = scroll;
      self->empty = neo_empty_new ("messaging-message-symbolic", _("No conversations yet"), NULL, NULL, NULL);
      gtk_box_append (GTK_BOX (page), self->empty);
    }
  self->select_bar = make_select_bar (self);
  gtk_box_insert_child_after (GTK_BOX (page), self->select_bar, self->bar);
  gtk_widget_set_vexpand (page, TRUE);
  gtk_overlay_set_child (GTK_OVERLAY (self->box), page);
  self->snackbar = NEO_SNACKBAR (neo_snackbar_new ());
  if (!archived)
    {
      self->fab = neo_main_button_new ("messaging-message-symbolic", _("Start new conversation"));
      g_signal_connect (self->fab, "clicked", G_CALLBACK (on_fab), self);
      gtk_overlay_add_overlay (GTK_OVERLAY (self->box), self->fab);
      g_signal_connect (self->snackbar, "notify::lift", G_CALLBACK (on_snackbar_lift), self);
    }
  gtk_overlay_add_overlay (GTK_OVERLAY (self->box), GTK_WIDGET (self->snackbar));

  g_signal_connect (client, "changed", G_CALLBACK (on_changed), self);
  /* the network's country and the address book come in after the window opens: numbers and names as they then read
   * (before the country, a number is formatted for the locale's, and its avatar colour changes with it) */
  g_signal_connect_swapped (client, "notify::country", G_CALLBACK (reload), self);
  g_signal_connect_swapped (self->contacts, "changed", G_CALLBACK (reload), self);
  /* a provider names a chat later, or renames a group: the titles read again */
  g_signal_connect_object (msg_directory_get_default (), "changed", G_CALLBACK (reload), self, G_CONNECT_SWAPPED);
  self->refresh_id = g_timeout_add (REFRESH_MS, on_refresh, self);
  reload (self);
  return GTK_WIDGET (self);
}
