/* The contact picker (contact-picker.h). */
#include "contact-picker.h"
#include "msg-avatar.h"
#include "msg-ui.h"
#include "phone-number.h"

#include <glib/gi18n.h>
#include <neo.h>
#include <spongy-gtk.h>

#define LETTERS 44              /* the section letters' column, beside the card, as in Contacts */
#define FREQUENTS 20            /* how many Frequents shows */

struct _ContactPicker {
  GtkWidget parent;
  SmsClient *client;
  Contacts *contacts;

  GtkWidget *box, *field, *dialpad_action;
  GtkWidget *tabs, *pages;
  GtkWidget *frequents, *frequents_empty, *all, *all_empty, *results, *results_empty;
  guint tab;
  gboolean phone_input;
};

G_DEFINE_FINAL_TYPE (ContactPicker, contact_picker, GTK_TYPE_WIDGET)

enum { PICKED, CLOSED, N_SIGNALS };
static guint signals[N_SIGNALS];

static const char *
country (ContactPicker *self)
{
  return sms_client_get_country (self->client);
}

/* --- rows (§3.3) */

static void
on_row_clicked (GtkWidget *row, gpointer data)
{
  ContactPicker *self = data;

  g_signal_emit (self, signals[PICKED], 0, g_object_get_data (G_OBJECT (row), "number"));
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

/* adds one of a contact's numbers to @list, a slice of its card: with the avatar and the name on the contact's @first,
 * only the number on the others. @letter: the All contacts list's column beside the card, the letter shown on a letter's
 * first contact ("" for the others), or NULL for a list without the column. @contact NULL: a typed number, the avatar and
 * the number only */
static void
add_row (ContactPicker *self, GtkWidget *list, const Contact *contact, const char *number, const char *label,
         gboolean first, const char *letter)
{
  GtkWidget *before = gtk_widget_get_last_child (list);
  GtkWidget *line = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *slice = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 18);
  GtkWidget *avatar = msg_avatar_new (MSG_AVATAR_ROW);
  GtkWidget *column = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  g_autofree char *formatted = phone_number_format (number, country (self));
  g_autofree char *detail = label ? g_strdup_printf ("%s  %s", label, formatted) : g_strdup (formatted);
  GtkWidget *row;

  if (contact)
    msg_avatar_set_person (MSG_AVATAR (avatar), contact->name_primary, contact->uid, contact->photo);
  else
    msg_avatar_set_person (MSG_AVATAR (avatar), NULL, number, NULL);
  /* a contact's other numbers: its avatar's place kept, empty */
  gtk_widget_set_opacity (avatar, first ? 1 : 0);
  gtk_widget_set_valign (avatar, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (box), avatar);
  if (first)
    gtk_box_append (GTK_BOX (column), text_label (contact ? contact->name : formatted, "neo-row-title"));
  if (contact)
    gtk_box_append (GTK_BOX (column), text_label (detail, "neo-row-sub"));
  gtk_widget_set_valign (column, GTK_ALIGN_CENTER);
  gtk_widget_set_hexpand (column, TRUE);
  gtk_box_append (GTK_BOX (box), column);
  gtk_widget_add_css_class (box, "neo-row");
  row = neo_pressable_new (box);
  g_object_set_data_full (G_OBJECT (row), "number", g_strdup (number), g_free);
  gtk_accessible_update_property (GTK_ACCESSIBLE (row), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  contact ? contact->name : formatted, -1);
  g_signal_connect (row, "clicked", G_CALLBACK (on_row_clicked), self);

  /* the card's top on the first slice, its foot on the last one so far */
  gtk_widget_add_css_class (slice, "neo-li");
  gtk_widget_add_css_class (slice, "neo-li-last");
  gtk_widget_set_overflow (slice, GTK_OVERFLOW_HIDDEN);
  if (before)
    {
      gtk_widget_remove_css_class (gtk_widget_get_last_child (before), "neo-li-last");
      gtk_box_append (GTK_BOX (slice), gtk_separator_new (GTK_ORIENTATION_HORIZONTAL));
    }
  else
    gtk_widget_add_css_class (slice, "neo-li-first");
  gtk_box_append (GTK_BOX (slice), row);
  gtk_widget_set_hexpand (slice, TRUE);
  if (letter)
    {
      GtkWidget *header = gtk_label_new (letter);

      gtk_widget_set_size_request (header, LETTERS, -1);
      gtk_widget_add_css_class (header, "neo-accent");
      gtk_widget_add_css_class (header, "msg-letter");
      gtk_box_append (GTK_BOX (line), header);
    }
  else
    gtk_widget_set_margin_start (slice, NEO_CARD_MARGIN);
  gtk_widget_set_margin_end (slice, NEO_CARD_MARGIN);
  gtk_box_append (GTK_BOX (line), slice);
  g_object_set_data (G_OBJECT (line), "row", row);
  gtk_box_append (GTK_BOX (list), line);
}

static void
clear (GtkWidget *list)
{
  GtkWidget *child;

  while ((child = gtk_widget_get_first_child (list)))
    gtk_box_remove (GTK_BOX (list), child);
}

/* a contact's numbers, one row each */
static void
append_contact (ContactPicker *self, GtkWidget *list, const Contact *contact, const char *letter,
                const char *only_matching)
{
  gboolean first = TRUE;

  for (guint i = 0; i < contact->numbers->len; i++)
    {
      ContactNumber *number = contact->numbers->pdata[i];

      if (only_matching)
        {
          g_autofree char *digits = phone_number_normalize (number->number);

          if (!strstr (digits, only_matching))
            continue;
        }
      add_row (self, list, contact, number->number, number->label, first, letter ? (first ? letter : "") : NULL);
      first = FALSE;
    }
}

/* --- the lists */

static char *
first_letter (const Contact *contact)
{
  const char *name = contact->sort_name ? contact->sort_name : contact->name;
  gunichar c = name ? g_unichar_toupper (g_utf8_get_char (name)) : 0;
  char letter[8] = "";

  /* ContactsContract's address book index: a letter, else "#" */
  if (!g_unichar_isalpha (c))
    return g_strdup ("#");
  letter[g_unichar_to_utf8 (c, letter)] = '\0';
  return g_strdup (letter);
}

static void
fill_all (ContactPicker *self)
{
  GPtrArray *contacts = contacts_get_all (self->contacts);
  g_autofree char *previous = NULL;

  clear (self->all);
  for (guint i = 0; contacts && i < contacts->len; i++)
    {
      const Contact *contact = contacts->pdata[i];
      g_autofree char *letter = first_letter (contact);
      gboolean new_letter = g_strcmp0 (letter, previous) != 0;

      append_contact (self, self->all, contact, new_letter ? letter : "", NULL);
      g_free (previous);
      previous = g_steal_pointer (&letter);
    }
  gtk_widget_set_visible (self->all_empty, !gtk_widget_get_first_child (self->all));
}

/* the contacts written with most (Bugle's are the contacts provider's "frequently contacted"; here the messages say
 * who they are) */
static void
fill_frequents (ContactPicker *self)
{
  SmsStore *store = sms_client_get_store (self->client);
  g_auto(GStrv) frequent = store ? sms_store_list_frequent (store, FREQUENTS * 2) : NULL;
  guint shown = 0;

  clear (self->frequents);
  for (guint i = 0; frequent && frequent[i] && shown < FREQUENTS; i++)
    {
      const Contact *contact = contacts_lookup (self->contacts, frequent[i], country (self));

      if (!contact)
        continue;
      add_row (self, self->frequents, contact, frequent[i],
               contact_number_label (contact, frequent[i], country (self)), TRUE, NULL);
      shown++;
    }
  gtk_widget_set_visible (self->frequents_empty, shown == 0);
}

/* the folded words of @text: lower case, no accents */
static char *
fold (const char *text)
{
  g_autofree char *normal = g_utf8_normalize (text, -1, G_NORMALIZE_NFD);
  g_autoptr(GString) folded = g_string_new (NULL);

  for (const char *p = normal; p && *p; p = g_utf8_next_char (p))
    {
      gunichar c = g_utf8_get_char (p);

      if (g_unichar_ismark (c))
        continue;
      g_string_append_unichar (folded, g_unichar_tolower (c));
    }
  return g_string_free (g_steal_pointer (&folded), FALSE);
}

/* the contacts provider's filter: each word of the query starts a word of the name */
static gboolean
name_matches (const char *name, char **query_words)
{
  g_autofree char *folded = fold (name);
  g_auto(GStrv) words = g_strsplit_set (folded, " -.,", -1);

  for (guint q = 0; query_words[q]; q++)
    {
      gboolean found = FALSE;

      if (!*query_words[q])
        continue;
      for (guint w = 0; words[w] && !found; w++)
        found = g_str_has_prefix (words[w], query_words[q]);
      if (!found)
        return FALSE;
    }
  return TRUE;
}

static gboolean
looks_like_number (const char *text)
{
  guint digits = 0;

  for (const char *p = text; *p; p++)
    if (g_ascii_isdigit (*p))
      digits++;
    else if (!strchr ("+ ()-./", *p))
      return FALSE;
  return digits > 0;
}

static void
fill_results (ContactPicker *self, const char *query)
{
  GPtrArray *contacts = contacts_get_all (self->contacts);
  g_autofree char *folded = fold (query);
  g_auto(GStrv) words = g_strsplit (g_strstrip (folded), " ", -1);
  gboolean numeric = looks_like_number (query);
  g_autofree char *digits = numeric ? phone_number_normalize (query) : NULL;

  clear (self->results);
  /* the number typed, picked as it is */
  if (numeric)
    add_row (self, self->results, NULL, digits, NULL, TRUE, NULL);
  for (guint i = 0; contacts && i < contacts->len; i++)
    {
      const Contact *contact = contacts->pdata[i];

      if (contact->name && name_matches (contact->name, words))
        append_contact (self, self->results, contact, NULL, NULL);
      else if (numeric)
        append_contact (self, self->results, contact, NULL, digits);
    }
  gtk_widget_set_visible (self->results_empty, !gtk_widget_get_first_child (self->results));
}

/* --- the two lists (§3.2): Frequents and All contacts, a chip each */

static void
on_tab_toggled (GtkToggleButton *chip, gpointer data)
{
  ContactPicker *self = data;

  if (!gtk_toggle_button_get_active (chip))
    return;
  self->tab = GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (chip), "tab"));
  gtk_stack_set_visible_child_name (GTK_STACK (self->pages), self->tab == 0 ? "frequents" : "all");
}

static GtkWidget *
make_tabs (ContactPicker *self)
{
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  const char *titles[] = { N_("Frequents"), N_("All contacts") };

  for (guint i = 0; i < G_N_ELEMENTS (titles); i++)
    {
      GtkWidget *chip = msg_chip_new (row, _(titles[i]));

      g_object_set_data (G_OBJECT (chip), "tab", GUINT_TO_POINTER (i));
      gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (chip), i == 0);
      g_signal_connect (chip, "toggled", G_CALLBACK (on_tab_toggled), self);
    }
  gtk_widget_add_css_class (row, "msg-chips");
  return row;
}

/* --- the field (§3.1) */

static void
on_field_changed (GtkEditable *field, gpointer data)
{
  ContactPicker *self = data;
  const char *text = gtk_editable_get_text (field);
  g_autofree char *stripped = g_strstrip (g_strdup (text));

  /* the dialpad toggle while it is empty; the search's own X once there is text */
  gtk_widget_set_visible (self->dialpad_action, !*text);
  gtk_widget_set_visible (self->tabs, !*stripped);
  gtk_stack_set_visible_child_name (GTK_STACK (self->pages), *stripped ? "results"
                                                            : self->tab == 0 ? "frequents" : "all");
  if (*stripped)
    fill_results (self, stripped);
}

/* Enter: the typed number, or the first match */
static void
on_field_activate (GtkText *field, gpointer data)
{
  ContactPicker *self = data;
  GtkWidget *first = gtk_widget_get_first_child (self->results);

  if (first && g_str_equal (gtk_stack_get_visible_child_name (GTK_STACK (self->pages)), "results"))
    on_row_clicked (g_object_get_data (G_OBJECT (first), "row"), self);
}

static void
on_dialpad_toggle (GtkWidget *button, gpointer data)
{
  ContactPicker *self = data;

  /* the IME between letters and the phone pad (TYPE_CLASS_TEXT / TYPE_CLASS_PHONE) */
  self->phone_input = !self->phone_input;
  gtk_text_set_input_purpose (GTK_TEXT (self->field), self->phone_input ? GTK_INPUT_PURPOSE_PHONE
                                                                        : GTK_INPUT_PURPOSE_FREE_FORM);
  gtk_widget_grab_focus (self->field);
}

static void
on_back (GtkWidget *button, gpointer data)
{
  g_signal_emit (data, signals[CLOSED], 0);
}

static void
on_contacts_changed (Contacts *contacts, gpointer data)
{
  ContactPicker *self = data;
  const char *text = gtk_editable_get_text (GTK_EDITABLE (self->field));
  g_autofree char *stripped = g_strstrip (g_strdup (text));

  fill_frequents (self);
  fill_all (self);
  if (*stripped)
    fill_results (self, stripped);
}

/* --- the page */

/* a page of the stack: a list that scrolls, and what shows in its place while it has nothing */
static GtkWidget *
add_page (ContactPicker *self, const char *name, GtkWidget **empty)
{
  GtkWidget *page = gtk_overlay_new (), *scroll = spongy_scroll_view_new ();
  GtkWidget *list = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);

  gtk_widget_add_css_class (list, "msg-people");
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroll), list);
  gtk_overlay_set_child (GTK_OVERLAY (page), scroll);
  *empty = neo_empty_new ("messaging-person-symbolic", _("No contacts found"), NULL, NULL, NULL);
  gtk_widget_set_can_target (*empty, FALSE);
  gtk_widget_set_visible (*empty, FALSE);
  gtk_overlay_add_overlay (GTK_OVERLAY (page), *empty);
  gtk_stack_add_named (GTK_STACK (self->pages), page, name);
  return list;
}

static void
contact_picker_dispose (GObject *object)
{
  ContactPicker *self = MSG_CONTACT_PICKER (object);

  if (self->contacts)
    g_signal_handlers_disconnect_by_data (self->contacts, self);
  g_clear_object (&self->client);
  g_clear_object (&self->contacts);
  g_clear_pointer (&self->box, gtk_widget_unparent);
  G_OBJECT_CLASS (contact_picker_parent_class)->dispose (object);
}

static gboolean
contact_picker_grab_focus (GtkWidget *widget)
{
  return gtk_widget_grab_focus (MSG_CONTACT_PICKER (widget)->field);
}

static void
contact_picker_class_init (ContactPickerClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = contact_picker_dispose;
  widget_class->grab_focus = contact_picker_grab_focus;
  gtk_widget_class_set_layout_manager_type (widget_class, GTK_TYPE_BIN_LAYOUT);
  gtk_widget_class_set_css_name (widget_class, "msg-picker");
  signals[PICKED] = g_signal_new ("picked", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                  G_TYPE_NONE, 1, G_TYPE_STRING);
  signals[CLOSED] = g_signal_new ("closed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                  G_TYPE_NONE, 0);
}

static void
contact_picker_init (ContactPicker *self)
{
}

GtkWidget *
contact_picker_new (SmsClient *client, Contacts *contacts)
{
  ContactPicker *self = g_object_new (MSG_TYPE_CONTACT_PICKER, NULL);
  GtkWidget *search;

  self->client = g_object_ref (client);
  self->contacts = g_object_ref (contacts);
  self->box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_set_parent (self->box, GTK_WIDGET (self));
  gtk_widget_add_css_class (self->box, "neo-ground");

  /* in the bar's place: Back, "To", the dialpad toggle or the X */
  search = neo_search_new (_("To"), G_CALLBACK (on_back), self, &self->field);
  gtk_text_set_input_hints (GTK_TEXT (self->field), GTK_INPUT_HINT_NO_SPELLCHECK);
  g_signal_connect (self->field, "changed", G_CALLBACK (on_field_changed), self);
  g_signal_connect (self->field, "activate", G_CALLBACK (on_field_activate), self);
  self->dialpad_action = msg_header_add_button (search, "messaging-dialpad-symbolic",
                                                _("Switch between entering text and numbers"));
  g_signal_connect (self->dialpad_action, "clicked", G_CALLBACK (on_dialpad_toggle), self);
  gtk_box_append (GTK_BOX (self->box), search);

  self->pages = gtk_stack_new ();
  gtk_stack_set_transition_type (GTK_STACK (self->pages), GTK_STACK_TRANSITION_TYPE_NONE);
  self->frequents = add_page (self, "frequents", &self->frequents_empty);
  self->all = add_page (self, "all", &self->all_empty);
  self->results = add_page (self, "results", &self->results_empty);
  self->tabs = make_tabs (self);
  gtk_box_append (GTK_BOX (self->box), self->tabs);
  gtk_widget_set_vexpand (self->pages, TRUE);
  gtk_box_append (GTK_BOX (self->box), self->pages);

  g_signal_connect (contacts, "changed", G_CALLBACK (on_contacts_changed), self);
  fill_frequents (self);
  fill_all (self);
  return GTK_WIDGET (self);
}
