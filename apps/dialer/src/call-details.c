/* Call details: see call-details.h. The rules are CallDetailsActivityCommon's (dialer/calldetails); the page is libneo's
 * (neo-parts.h): the caller, the calls, what can be done, each a card. */
#include "call-details.h"
#include "avatar.h"
#include "call-dates.h"
#include "call-log.h"
#include "calls-client.h"
#include "contacts-app.h"
#include "phone.h"
#include "phone-number.h"
#include "dialer-window.h"

#include <glib/gi18n.h>
#include <neo.h>

#define PHOTO           40

struct _CallDetails
{
  GtkWidget parent;
  GtkWidget *page;              /* the page (neo-parts.h) */
  GtkWidget *caller, *entries;  /* the caller's card, the calls' */
  Contacts *contacts;
  NeoSnackbar *snackbar;
  char *number;
  Presentation presentation;
  GArray *ids;                  /* gint64 */
  GCancellable *loading;
};

G_DEFINE_FINAL_TYPE (CallDetails, call_details, GTK_TYPE_WIDGET)

enum { CLOSED, EDIT_NUMBER, N_SIGNALS };
static guint signals[N_SIGNALS];

static const char *
country (void)
{
  const char *country = calls_client_get_country (calls_client_get ());

  return country && *country ? country : phone_number_locale_country ();
}

static void
close_screen (CallDetails *self)
{
  g_signal_emit (self, signals[CLOSED], 0);
}

/* ---- the header (CallDetailsHeaderViewHolder.updateContactInfo) --------------------------------------------- */

static void
on_dialed (guint id, const GError *error, gpointer data)
{
  CallDetails *self = data;

  if (error)
    dialer_call_failed (GTK_WIDGET (self), error);
  else
    phone_start_app (INCALL_APP_ID);
  g_object_unref (self);
}

/* the call-back button: a voice call at once (PreCall, CALL_DETAILS) */
static void
on_call (CallDetails *self)
{
  calls_client_dial (calls_client_get (), self->number, on_dialed, g_object_ref (self));
}

static void
on_contact (GtkWidget *row, gpointer data)
{
  contacts_app_view (row, g_object_get_data (G_OBJECT (row), "uid"));
}

void
caller_card_fill (GtkWidget *card, Contacts *contacts, const char *number, Presentation presentation, GCallback call,
                  gpointer data)
{
  const char *withheld = phone_number_presentation_name (phone_number_presentation (number, presentation));
  const Contact *contact = withheld ? NULL : contacts_lookup (contacts, number, country ());
  g_autofree char *formatted = withheld ? NULL : phone_number_format (number, country ());
  gboolean is_contact = contact && contact->name && *contact->name;
  const char *name = is_contact ? contact->name : withheld ? withheld : formatted;
  g_autofree char *secondary = NULL;
  GtkWidget *avatar = dialer_avatar_new (PHOTO), *row;

  gtk_list_box_remove_all (GTK_LIST_BOX (card));
  /* the number's kind and the number under a contact's name ("Mobile +49 176 …"); an emergency number is named so,
   * with nothing under it */
  if (!withheld && phone_number_is_emergency (number))
    name = _("Emergency number");
  else if (is_contact)
    {
      const char *kind = contact_number_label (contact, number, country ());

      secondary = kind && *kind ? g_strdup_printf (C_("call_subject_type_and_number", "%1$s %2$s"), kind, formatted)
                                : g_strdup (formatted);
    }
  row = neo_row_new (card, NULL, NULL, name, secondary);
  dialer_avatar_set (DIALER_AVATAR (avatar), is_contact ? contact->uid : name, is_contact ? contact->name : NULL,
                     is_contact ? contact->photo : NULL);
  neo_row_set_leading (row, avatar);
  if (is_contact && contacts_app_installed ())
    {
      g_object_set_data_full (G_OBJECT (row), "uid", g_strdup (contact->uid), g_free);
      neo_row_on_activate (row, on_contact, NULL);
    }
  if (!withheld && *number)
    {
      GtkWidget *button = neo_icon_button_new ("dialer-call-symbolic");

      gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Call"), -1);
      g_signal_connect_swapped (button, "clicked", call, data);
      neo_row_add_suffix (row, button);
    }
}

/* ---- the calls (CallDetailsEntryViewHolder) ---------------------------------------------------------------- */

/* the arrow, its badge's tint and the words for a call of this type */
static void
call_type (CallType type, const char **icon, const char **tint, const char **text)
{
  switch (type)
    {
    case CALL_TYPE_INCOMING:
      *icon = "dialer-call-received-symbolic";
      *tint = "blue";
      *text = _("Incoming call");
      break;
    case CALL_TYPE_ANSWERED_EXTERNALLY:
      *icon = "dialer-call-received-symbolic";
      *tint = "blue";
      *text = _("Call answered on another device");
      break;
    case CALL_TYPE_OUTGOING:
      *icon = "dialer-call-made-symbolic";
      *tint = "green";
      *text = _("Outgoing call");
      break;
    case CALL_TYPE_VOICEMAIL:
      *icon = "dialer-voicemail-symbolic";
      *tint = "grey";
      *text = _("Voicemail");
      break;
    case CALL_TYPE_REJECTED:
      *icon = "dialer-call-missed-symbolic";
      *tint = "red";
      *text = _("Declined call");
      break;
    case CALL_TYPE_BLOCKED:
      *icon = "dialer-block-symbolic";
      *tint = "grey";
      *text = _("Blocked call");
      break;
    case CALL_TYPE_MISSED:
    default:
      *icon = "dialer-call-missed-symbolic";
      *tint = "red";
      *text = _("Missed call");
      break;
    }
}

/* CallTypeHelper.isMissedCallType: anything but a call that was talked on (or a voicemail) */
static gboolean
is_missed_type (CallType type)
{
  return type != CALL_TYPE_INCOMING && type != CALL_TYPE_OUTGOING && type != CALL_TYPE_VOICEMAIL
         && type != CALL_TYPE_ANSWERED_EXTERNALLY;
}

static void
add_entry (GtkWidget *group, const CallLogEntry *entry)
{
  const char *icon, *tint, *type;
  g_autofree char *when = call_dates_details (entry->date);
  GtkWidget *row;

  call_type (entry->type, &icon, &tint, &type);
  row = neo_row_new (group, icon, tint, type, when);
  /* the duration; none for a call that was not talked on */
  if (!is_missed_type (entry->type))
    {
      g_autofree char *duration = call_dates_duration (entry->duration);
      GtkWidget *label = gtk_label_new (duration);

      gtk_widget_add_css_class (label, "neo-row-sub");
      neo_row_add_suffix (row, label);
    }
}

/* ---- what can be done with the entry -------------------------------------------------------------------------- */

/* ClipboardUtils.copyText with its toast */
static void
on_copy (GtkWidget *row, gpointer data)
{
  CallDetails *self = data;

  gdk_clipboard_set_text (gtk_widget_get_clipboard (GTK_WIDGET (self)), self->number);
  neo_snackbar_show (self->snackbar, _("Text copied"), NULL, NULL, NULL, NEO_SNACKBAR_SHORT);
}

/* ACTION_DIAL: the dialpad with the number, in the main screen */
static void
on_edit (GtkWidget *row, gpointer data)
{
  CallDetails *self = data;

  g_signal_emit (self, signals[EDIT_NUMBER], 0, self->number);
}

/* every call of the entry, no confirmation; then the screen goes (RESULT_OK) */
static void
on_delete (GtkWidget *row, gpointer data)
{
  CallDetails *self = data;

  calls_client_delete_call_log (calls_client_get (), (gint64 *) self->ids->data, self->ids->len);
  close_screen (self);
}

static void
add_actions (CallDetails *self, GtkWidget *content)
{
  GtkWidget *group = neo_group_new (content, NULL);

  /* the number rows only with a number; "Report inaccurate number" never shows (no caller-id service) */
  if (*self->number && !phone_number_presentation_name (phone_number_presentation (self->number, self->presentation)))
    {
      neo_row_on_activate (neo_row_new (group, "dialer-copy-symbolic", "blue", _("Copy number"), NULL), on_copy, self);
      neo_row_on_activate (neo_row_new (group, "dialer-edit-symbolic", "orange", _("Edit number before call"), NULL),
                           on_edit, self);
    }
  neo_row_on_activate (neo_row_new (group, "dialer-delete-symbolic", "red", _("Delete"), NULL), on_delete, self);
}

/* ---- loading ------------------------------------------------------------------------------------------------ */

static gboolean
has_id (CallDetails *self, gint64 id)
{
  for (guint i = 0; i < self->ids->len; i++)
    if (g_array_index (self->ids, gint64, i) == id)
      return TRUE;
  return FALSE;
}

static void
on_loaded (GObject *source, GAsyncResult *result, gpointer data)
{
  CallDetails *self = data;
  g_autoptr(GError) error = NULL;
  g_autoptr(GPtrArray) entries = calls_client_get_call_log_finish (CALLS_CLIENT (source), result, &error);
  guint shown = 0;

  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;
  g_clear_object (&self->loading);
  if (!entries)
    {
      g_warning ("call details: %s", error->message);
      return;
    }
  gtk_list_box_remove_all (GTK_LIST_BOX (self->entries));
  /* the log is newest first, as the entry's calls are */
  for (guint i = 0; i < entries->len; i++)
    {
      const CallLogEntry *entry = entries->pdata[i];

      if (!has_id (self, entry->id))
        continue;
      add_entry (self->entries, entry);
      shown++;
    }
  /* its calls were deleted from elsewhere: nothing is left to show */
  if (!shown)
    close_screen (self);
}

static void
load (CallDetails *self)
{
  if (self->loading)
    g_cancellable_cancel (self->loading);
  g_clear_object (&self->loading);
  self->loading = g_cancellable_new ();
  calls_client_get_call_log (calls_client_get (), self->loading, on_loaded, self);
}

/* the caller, and again when a contact was added or changed (in the Contacts app, say) */
static void
show_caller (CallDetails *self)
{
  caller_card_fill (self->caller, self->contacts, self->number, self->presentation, G_CALLBACK (on_call), self);
}

/* ---- the screen --------------------------------------------------------------------------------------------- */

static gboolean
on_key (GtkEventControllerKey *keys, guint keyval, guint keycode, GdkModifierType state, CallDetails *self)
{
  if (keyval != GDK_KEY_Escape && keyval != GDK_KEY_Back)
    return FALSE;
  close_screen (self);
  return TRUE;
}

static void
on_back (GtkWidget *button, CallDetails *self)
{
  close_screen (self);
}

static void
call_details_dispose (GObject *object)
{
  CallDetails *self = CALL_DETAILS (object);

  if (self->loading)
    g_cancellable_cancel (self->loading);
  g_clear_object (&self->loading);
  g_signal_handlers_disconnect_by_data (calls_client_get (), self);
  if (self->contacts)
    g_signal_handlers_disconnect_by_data (self->contacts, self);
  g_clear_object (&self->contacts);
  g_clear_pointer (&self->page, gtk_widget_unparent);
  g_clear_pointer (&self->number, g_free);
  g_clear_pointer (&self->ids, g_array_unref);
  G_OBJECT_CLASS (call_details_parent_class)->dispose (object);
}

static void
call_details_class_init (CallDetailsClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = call_details_dispose;
  gtk_widget_class_set_layout_manager_type (widget_class, GTK_TYPE_BIN_LAYOUT);
  gtk_widget_class_set_css_name (widget_class, "call-details");
  signals[CLOSED] = g_signal_new ("closed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                  G_TYPE_NONE, 0);
  signals[EDIT_NUMBER] = g_signal_new ("edit-number", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                       NULL, G_TYPE_NONE, 1, G_TYPE_STRING);
}

static void
call_details_init (CallDetails *self)
{
}

GtkWidget *
call_details_new (Contacts *contacts, NeoSnackbar *snackbar, const char *number, Presentation presentation,
                  const gint64 *ids, guint n_ids)
{
  CallDetails *self = g_object_new (CALL_TYPE_DETAILS, NULL);
  GtkEventController *keys = gtk_event_controller_key_new ();
  GtkWidget *content;

  self->contacts = g_object_ref (contacts);
  self->snackbar = snackbar;
  self->number = g_strdup (number ? number : "");
  self->presentation = presentation;
  self->ids = g_array_new (FALSE, FALSE, sizeof (gint64));
  g_array_append_vals (self->ids, ids, n_ids);

  self->page = neo_page_new (_("Call details"), G_CALLBACK (on_back), self, &content);
  gtk_widget_set_parent (self->page, GTK_WIDGET (self));
  self->caller = neo_group_new (content, NULL);
  show_caller (self);
  self->entries = neo_group_new (content, NULL);
  add_actions (self, content);

  g_signal_connect_swapped (calls_client_get (), "call-log-changed", G_CALLBACK (load), self);
  g_signal_connect_swapped (contacts, "changed", G_CALLBACK (show_caller), self);
  g_signal_connect (keys, "key-pressed", G_CALLBACK (on_key), self);
  gtk_widget_add_controller (GTK_WIDGET (self), keys);
  gtk_widget_set_focusable (GTK_WIDGET (self), TRUE);
  load (self);
  return GTK_WIDGET (self);
}
