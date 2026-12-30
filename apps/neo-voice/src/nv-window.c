/* Neo Voice's window: see nv-window.h. */
#include "nv-window.h"
#include "nv-wave.h"

#include <glib/gi18n.h>
#include <neo.h>
#include <spongy-gtk.h>

typedef struct {
  NvStore      *store;
  GtkWindow    *win;
  GtkWidget    *box, *stack, *side, *back_btn, *snackbar;
  GtkWidget    *list_root, *detail_root, *status, *filters, *rows, *empty;
  /* the detail: a page, or (landscape, before one is picked) the hint in its place */
  GtkWidget    *pick_hint, *detail_page, *facts, *no_audio, *clip_group, *wave, *play_row, *labels, *note;
  GtkMediaStream *media;
  GBytes       *clip;
  JsonNode     *records;   /* the last list (an array) */
  JsonObject   *sel;       /* the selected record (inside records, or the reply of a change) */
  JsonNode     *sel_node;
  char         *sel_id, *want_id;
  char         *filter;    /* the id of filters_order */
  gboolean      landscape, laid_out, detail_open;
} Win;

static void load (Win *self);
static void show_detail (Win *self, JsonObject *record);

#define ACCEPTED_ICON "object-select-symbolic"
#define REJECTED_ICON "window-close-symbolic"

/* ---- small shapes ---- */

static const char *
str (JsonObject *o, const char *key)
{
  JsonNode *node = o ? json_object_get_member (o, key) : NULL;

  return node && JSON_NODE_HOLDS_VALUE (node) && json_node_get_value_type (node) == G_TYPE_STRING
         ? json_node_get_string (node) : "";
}

static gboolean
num (JsonObject *o, const char *key, double *out)
{
  JsonNode *node = o ? json_object_get_member (o, key) : NULL;

  if (!node || !JSON_NODE_HOLDS_VALUE (node) || json_node_get_value_type (node) == G_TYPE_STRING)
    return FALSE;
  *out = json_node_get_double (node);
  return TRUE;
}

/* a name of the ui file under `group` for this id ("reason.not_heard"); the id itself when it has none */
static const char *
named (Win *self, const char *group, const char *id)
{
  g_autofree char *key = g_strdup_printf ("%s.%s", group, id);
  const char *text = nv_ui (self->store, key);

  return g_strcmp0 (text, key) ? text : id;
}

static void
snack (Win *self, const char *text)
{
  neo_snackbar_show (NEO_SNACKBAR (self->snackbar), text, NULL, NULL, NULL, NEO_SNACKBAR_SHORT);
}

/* a failure: a popup, never the snackbar (that tells what worked) */
static void
snack_error (Win *self, const char *error)
{
  neo_dialog_alert (self->box, nv_ui (self->store, "errors.action"), error);
}

/* the record's local time, "20/11 17:42:05" */
static char *
when (JsonObject *record)
{
  g_autoptr(GDateTime) at = g_date_time_new_from_iso8601 (str (record, "at"), NULL);
  g_autoptr(GDateTime) local = at ? g_date_time_to_local (at) : NULL;

  return local ? g_date_time_format (local, "%d/%m %H:%M:%S") : g_strdup (str (record, "id"));
}

static char *
score_text (JsonObject *record)
{
  double v = 0;

  if (num (record, "score_milli", &v))
    return g_strdup_printf ("%.2f", v / 1000.0);
  if (num (record, "score", &v))
    return g_strdup_printf ("%.2f", v);
  return g_strdup ("");
}

static gboolean
accepted (JsonObject *record)
{
  return !g_strcmp0 (str (record, "outcome"), "accepted");
}

/* the engine that heard it, with its score: "Vosk 0.42" */
static char *
engine_text (Win *self, JsonObject *record)
{
  g_autofree char *score = score_text (record);

  return g_strdup_printf ("%s%s%s", named (self, "engine", str (record, "engine")), *score ? " " : "", score);
}

/* the line under a record's time, and under it the words the voice service heard, in quotes */
static char *
row_sub (Win *self, JsonObject *r)
{
  g_autofree char *engine = engine_text (self, r);
  GString *s = g_string_new (named (self, "outcome", str (r, "outcome")));

  g_string_append_printf (s, " · %s", engine);
  if (*str (r, "reason"))
    g_string_append_printf (s, " · %s", named (self, "reason", str (r, "reason")));
  g_string_append_printf (s, " · %s", named (self, "band", str (r, "speaker_band")));
  g_string_append_printf (s, " · %s", named (self, "label", str (r, "label")));
  if (*str (r, "heard"))
    {
      g_string_append_c (s, '\n');
      g_string_append_printf (s, _ ("\"%s\""), str (r, "heard"));
    }
  return g_string_free (s, FALSE);
}

/* the selected record's row, while its detail is beside the list (landscape) */
static void
mark_row (Win *self)
{
  for (GtkWidget *row = self->rows ? gtk_widget_get_first_child (self->rows) : NULL; row;
       row = gtk_widget_get_next_sibling (row))
    {
      if (self->landscape && self->sel_id && !g_strcmp0 (str (g_object_get_data (G_OBJECT (row), "nv-record"), "id"), self->sel_id))
        gtk_widget_add_css_class (row, "neo-picked");
      else
        gtk_widget_remove_css_class (row, "neo-picked");
    }
}

/* ---- the layout: rotation ---- */

static void
update_chrome (Win *self)
{
  gboolean detail = !self->landscape && self->detail_open;

  gtk_widget_set_visible (self->back_btn, !self->landscape);
  mark_row (self);
  if (!self->landscape)
    gtk_stack_set_visible_child (GTK_STACK (self->stack), detail ? self->detail_root : self->list_root);
}

static void
relayout (Win *self, gboolean landscape)
{
  if (self->laid_out && self->landscape == landscape)
    return;
  self->laid_out = TRUE;
  self->landscape = landscape;
  g_object_ref (self->list_root);
  g_object_ref (self->detail_root);
  for (GtkWidget *w = self->list_root; w; w = w == self->list_root ? self->detail_root : NULL)
    {
      GtkWidget *parent = gtk_widget_get_parent (w);

      if (parent == self->stack)
        gtk_stack_remove (GTK_STACK (self->stack), w);
      else if (parent)
        gtk_box_remove (GTK_BOX (parent), w);
    }
  if (landscape)
    {
      gtk_box_append (GTK_BOX (self->side), self->list_root);
      gtk_box_append (GTK_BOX (self->box), self->detail_root);
    }
  else
    {
      gtk_stack_add_named (GTK_STACK (self->stack), self->list_root, "list");
      gtk_stack_add_named (GTK_STACK (self->stack), self->detail_root, "detail");
    }
  g_object_unref (self->list_root);
  g_object_unref (self->detail_root);
  gtk_widget_set_visible (self->side, landscape);
  gtk_widget_set_visible (self->stack, !landscape);
  update_chrome (self);
}

static void
on_surface_layout (GdkSurface *surface, int width, int height, gpointer data)
{
  Win *self = data;
  double aspect = nv_conf_double (self->store, "landscape_aspect");

  relayout (self, aspect > 0 && height > 0 && width >= height * aspect);
}

static void
on_realize (GtkWidget *window, gpointer data)
{
  g_signal_connect (gtk_native_get_surface (GTK_NATIVE (window)), "layout", G_CALLBACK (on_surface_layout), data);
}

static void
back (Win *self)
{
  if (!self->landscape && self->detail_open)
    {
      self->detail_open = FALSE;
      if (self->media)
        gtk_media_stream_pause (self->media);
      update_chrome (self);
    }
  else
    gtk_window_close (self->win);
}

static void
on_back (GtkWidget *button, gpointer data)
{
  back (data);
}

static gboolean
on_back_action (GtkWidget *widget, GVariant *args, gpointer data)
{
  back (data);
  return TRUE;
}

/* ---- chips ---- */

/* chips, one for each id of the ui file's list `order`, named by `group`; a narrow page breaks them over two lines */
static GtkWidget *
chips_new (Win *self, const char *order, const char *group, GCallback clicked)
{
  g_autoptr(GPtrArray) ids = nv_ui_list (self->store, order);
  GtkWidget *chips = gtk_flow_box_new ();

  gtk_flow_box_set_selection_mode (GTK_FLOW_BOX (chips), GTK_SELECTION_NONE);
  gtk_flow_box_set_max_children_per_line (GTK_FLOW_BOX (chips), MAX (1, ids->len));
  gtk_flow_box_set_column_spacing (GTK_FLOW_BOX (chips), 8);
  gtk_flow_box_set_row_spacing (GTK_FLOW_BOX (chips), 8);
  gtk_widget_set_halign (chips, GTK_ALIGN_START);
  gtk_widget_add_css_class (chips, "nv-chips");
  for (guint i = 0; i < ids->len; i++)
    {
      g_autofree char *key = g_strdup_printf ("%s.%s", group, (char *) ids->pdata[i]);
      GtkWidget *chip = neo_pressable_new (gtk_label_new (nv_ui (self->store, key)));

      gtk_widget_add_css_class (chip, "neo-chip");
      gtk_widget_add_css_class (chip, "nv-chip");
      neo_pressable_set_ripple (NEO_PRESSABLE (chip), NEO_RIPPLE_BOUNDED, 24);
      g_object_set_data_full (G_OBJECT (chip), "nv-id", g_strdup (ids->pdata[i]), g_free);
      g_signal_connect (chip, "clicked", clicked, self);
      gtk_flow_box_append (GTK_FLOW_BOX (chips), chip);
    }
  return chips;
}

/* the chip of `id` is on, the others off */
static void
chips_choose (GtkWidget *chips, const char *id)
{
  for (GtkWidget *w = gtk_widget_get_first_child (chips); w; w = gtk_widget_get_next_sibling (w))
    {
      GtkWidget *chip = gtk_flow_box_child_get_child (GTK_FLOW_BOX_CHILD (w));

      if (!g_strcmp0 (g_object_get_data (G_OBJECT (chip), "nv-id"), id))
        gtk_widget_add_css_class (chip, "neo-on");
      else
        gtk_widget_remove_css_class (chip, "neo-on");
    }
}

/* ---- the list ---- */

static void
on_row (GtkWidget *row, gpointer data)
{
  show_detail (data, g_object_get_data (G_OBJECT (row), "nv-record"));
}

static void
fill_rows (Win *self)
{
  JsonArray *array = self->records && JSON_NODE_HOLDS_ARRAY (self->records) ? json_node_get_array (self->records) : NULL;
  guint n = array ? json_array_get_length (array) : 0;

  gtk_list_box_remove_all (GTK_LIST_BOX (self->rows));
  gtk_widget_set_visible (self->rows, n > 0);
  gtk_widget_set_visible (self->empty, n == 0);
  for (guint i = 0; i < n; i++)
    {
      JsonObject *r = json_array_get_object_element (array, i);
      g_autofree char *time = when (r), *sub = row_sub (self, r);
      GtkWidget *row = neo_row_new (self->rows, accepted (r) ? ACCEPTED_ICON : REJECTED_ICON,
                                    accepted (r) ? "green" : "grey", time, sub);

      g_object_set_data (G_OBJECT (row), "nv-record", r);
      neo_row_on_activate (row, on_row, self);
    }
  mark_row (self);
}

static void
on_list (gpointer data, JsonNode *reply, const char *error)
{
  Win *self = data;
  JsonArray *array = NULL;

  if (error)
    {
      neo_dialog_alert (self->box, nv_ui (self->store, "errors.list"), error);
      return;
    }
  g_clear_pointer (&self->records, json_node_unref);
  self->records = json_node_ref (reply);
  fill_rows (self);
  array = JSON_NODE_HOLDS_ARRAY (reply) ? json_node_get_array (reply) : NULL;
  for (guint i = 0; array && i < json_array_get_length (array); i++)   /* the selection stays across a reload */
    {
      JsonObject *r = json_array_get_object_element (array, i);
      const char *want = self->want_id ? self->want_id : self->sel_id;

      if (want && !g_strcmp0 (str (r, "id"), want))
        {
          gboolean opened = self->detail_open || self->want_id;

          g_clear_pointer (&self->want_id, g_free);
          show_detail (self, r);
          self->detail_open = opened;
          update_chrome (self);
          return;
        }
    }
}

static void
on_status (gpointer data, JsonNode *reply, const char *error)
{
  Win *self = data;
  JsonObject *s = reply && JSON_NODE_HOLDS_OBJECT (reply) ? json_node_get_object (reply) : NULL;
  double rate = 0, fal = -1, pos = 0, neg = 0;
  g_autofree char *fal_text = NULL, *text = NULL;

  if (!s)
    {
      gtk_widget_set_visible (self->status, FALSE);
      return;
    }
  num (s, "triggers_per_h", &rate);
  num (s, "owner_pos_since_retrain", &pos);
  num (s, "owner_neg_since_retrain", &neg);
  fal_text = num (s, "false_trigger_rate", &fal) ? g_strdup_printf ("%.0f%%", fal * 100)
                                                 : g_strdup (nv_ui (self->store, "status_none"));
  text = g_strdup_printf (nv_ui (self->store, "status"), rate, fal_text, (int) pos, (int) neg);
  gtk_label_set_text (GTK_LABEL (self->status), text);
  gtk_widget_set_visible (self->status, TRUE);
}

static char *
filter_json (Win *self)
{
  g_autoptr(JsonBuilder) b = json_builder_new ();
  g_autoptr(JsonGenerator) gen = json_generator_new ();
  g_autoptr(JsonNode) root = NULL;

  json_builder_begin_object (b);
  if (!g_strcmp0 (self->filter, "unlabelled"))
    {
      json_builder_set_member_name (b, "label");
      json_builder_add_string_value (b, "unlabelled");
    }
  else if (!g_strcmp0 (self->filter, "accepted") || !g_strcmp0 (self->filter, "rejected"))
    {
      json_builder_set_member_name (b, "outcome");
      json_builder_add_string_value (b, self->filter);
    }
  json_builder_set_member_name (b, "limit");
  json_builder_add_int_value (b, nv_conf_int (self->store, "list_limit"));
  json_builder_end_object (b);
  root = json_builder_get_root (b);
  json_generator_set_root (gen, root);
  return json_generator_to_data (gen, NULL);
}

static void
load (Win *self)
{
  g_autofree char *filter = filter_json (self);

  nv_list (self->store, filter, on_list, self);
  nv_status (self->store, on_status, self);
}

static void
on_filter (GtkWidget *button, gpointer data)
{
  Win *self = data;

  g_free (self->filter);
  self->filter = g_strdup (g_object_get_data (G_OBJECT (button), "nv-id"));
  chips_choose (self->filters, self->filter);
  load (self);
}

/* ---- the detail ---- */

static void
on_playing (GObject *media, GParamSpec *pspec, gpointer data)
{
  Win *self = data;
  gboolean playing = gtk_media_stream_get_playing (GTK_MEDIA_STREAM (media));

  gtk_label_set_text (GTK_LABEL (neo_row_get_title (self->play_row)),
                      nv_ui (self->store, playing ? "detail.stop" : "detail.play"));
  gtk_image_set_from_icon_name (GTK_IMAGE (neo_row_get_badge (self->play_row)),
                                playing ? "media-playback-stop-symbolic" : "media-playback-start-symbolic");
  if (!playing)
    nv_wave_set_playhead (self->wave, -1);
}

static void
on_timestamp (GObject *media, GParamSpec *pspec, gpointer data)
{
  Win *self = data;

  if (gtk_media_stream_get_playing (GTK_MEDIA_STREAM (media)))
    nv_wave_set_playhead (self->wave, (int) (gtk_media_stream_get_timestamp (GTK_MEDIA_STREAM (media)) / 1000));
}

static void
on_play (GtkWidget *row, gpointer data)
{
  Win *self = data;

  if (!self->clip)
    return;
  if (self->media && gtk_media_stream_get_playing (self->media))
    {
      gtk_media_stream_pause (self->media);
      return;
    }
  if (!self->media)
    {
      g_autoptr(GInputStream) in = g_memory_input_stream_new_from_bytes (self->clip);

      self->media = gtk_media_file_new_for_input_stream (in);
      g_signal_connect (self->media, "notify::playing", G_CALLBACK (on_playing), self);
      g_signal_connect (self->media, "notify::timestamp", G_CALLBACK (on_timestamp), self);
    }
  gtk_media_stream_seek (self->media, 0);
  gtk_media_stream_play (self->media);
}

static void
on_clip (gpointer data, GBytes *wav, const char *error)
{
  Win *self = data;
  double a = 0, b = 0, wa = 0, wb = 0;
  JsonArray *trim = self->sel && json_object_has_member (self->sel, "trim_ms")
                    ? json_object_get_array_member (self->sel, "trim_ms") : NULL;
  JsonArray *word = self->sel && json_object_has_member (self->sel, "word_ms")
                    ? json_object_get_array_member (self->sel, "word_ms") : NULL;

  if (error)
    snack_error (self, error);
  g_clear_pointer (&self->clip, g_bytes_unref);
  self->clip = wav ? g_bytes_ref (wav) : NULL;
  if (trim && json_array_get_length (trim) == 2)
    a = json_array_get_int_element (trim, 0), b = json_array_get_int_element (trim, 1);
  if (word && json_array_get_length (word) == 2)
    wa = json_array_get_int_element (word, 0), wb = json_array_get_int_element (word, 1);
  nv_wave_set (self->wave, wav, (int) a, (int) b, (int) wa, (int) wb);
  gtk_widget_set_sensitive (self->play_row, wav != NULL);
}

static void
show_detail (Win *self, JsonObject *record)
{
  g_autofree char *time = NULL, *engine = NULL, *turn = NULL, *loud = NULL;
  double level = 0;
  gboolean audio = FALSE;

  if (!record)
    return;
  if (self->media)
    gtk_media_stream_pause (self->media);
  g_clear_object (&self->media);
  g_clear_pointer (&self->sel_node, json_node_unref);
  self->sel_node = json_node_init_object (json_node_alloc (), record);   /* a reload replaces the list */
  self->sel = json_node_get_object (self->sel_node);
  g_free (self->sel_id);
  self->sel_id = g_strdup (str (record, "id"));
  self->detail_open = TRUE;

  time = when (record);
  engine = engine_text (self, record);
  if (*str (record, "turn"))
    turn = g_strdup_printf (nv_ui (self->store, "detail.turn"), named (self, "reason", str (record, "turn")));
  if (num (record, "energy_dbfs", &level))
    loud = g_strdup_printf (nv_ui (self->store, "detail.level"), level);
  neo_page_set_title (self->detail_page, time);
  gtk_list_box_remove_all (GTK_LIST_BOX (self->facts));
  neo_row_new (self->facts, accepted (record) ? ACCEPTED_ICON : REJECTED_ICON, accepted (record) ? "green" : "grey",
               named (self, "outcome", str (record, "outcome")),
               *str (record, "reason") ? named (self, "reason", str (record, "reason")) : NULL);
  if (*str (record, "heard"))
    {
      g_autofree char *heard = g_strdup_printf (_ ("\"%s\""), str (record, "heard"));

      neo_row_new (self->facts, "audio-volume-high-symbolic", "orange", heard, nv_ui (self->store, "detail.heard"));
    }
  neo_row_new (self->facts, "avatar-default-symbolic", "blue", named (self, "band", str (record, "speaker_band")), turn);
  neo_row_new (self->facts, "audio-input-microphone-symbolic", "purple", engine, loud);
  gtk_editable_set_text (GTK_EDITABLE (self->note), str (record, "note"));
  chips_choose (self->labels, str (record, "label"));

  audio = json_object_has_member (record, "audio") && json_object_get_boolean_member (record, "audio");
  gtk_widget_set_visible (self->clip_group, audio);
  gtk_widget_set_visible (self->no_audio, !audio);
  gtk_widget_set_visible (self->pick_hint, FALSE);
  gtk_widget_set_visible (self->detail_page, TRUE);
  g_clear_pointer (&self->clip, g_bytes_unref);
  nv_wave_set (self->wave, NULL, 0, 0, 0, 0);
  if (audio)
    nv_clip (self->store, self->sel_id, on_clip, self);
  update_chrome (self);
}

/* a change's reply is the record as it is now */
static void
on_changed (Win *self, JsonNode *reply, const char *error, const char *done)
{
  if (error)
    {
      snack_error (self, error);
      return;
    }
  snack (self, nv_ui (self->store, done));
  load (self);
}

static void on_labelled (gpointer d, JsonNode *r, const char *e) { on_changed (d, r, e, "snack.labelled"); }
static void on_noted (gpointer d, JsonNode *r, const char *e) { on_changed (d, r, e, "snack.noted"); }
static void on_trimmed (gpointer d, JsonNode *r, const char *e) { on_changed (d, r, e, "snack.trimmed"); }

static void
on_label (GtkWidget *button, gpointer data)
{
  Win *self = data;
  const char *label = g_object_get_data (G_OBJECT (button), "nv-id");

  if (!self->sel_id)
    return;
  /* the same label again takes it back: the record is unlabelled (undone by the next one) */
  if (!g_strcmp0 (label, str (self->sel, "label")))
    label = "unlabelled";
  nv_label (self->store, self->sel_id, label, gtk_editable_get_text (GTK_EDITABLE (self->note)), on_labelled, self);
}

static void
on_note (GtkWidget *button, gpointer data)
{
  Win *self = data;
  const char *label = str (self->sel, "label");

  if (self->sel_id)
    nv_label (self->store, self->sel_id, *label ? label : "unlabelled", gtk_editable_get_text (GTK_EDITABLE (self->note)),
              on_noted, self);
}

static void
on_trim_save (GtkWidget *row, gpointer data)
{
  Win *self = data;
  int a = 0, b = 0;

  nv_wave_get_trim (self->wave, &a, &b);
  if (self->sel_id)
    nv_trim (self->store, self->sel_id, a, b, on_trimmed, self);
}

static void
on_trim_reset (GtkWidget *row, gpointer data)
{
  Win *self = data;

  nv_wave_reset_trim (self->wave);
  if (self->sel_id)
    nv_trim (self->store, self->sel_id, 0, nv_wave_length_ms (self->wave), on_trimmed, self);
}

static void
on_deleted (gpointer data, JsonNode *reply, const char *error)
{
  Win *self = data;

  if (error)
    {
      snack_error (self, error);
      return;
    }
  g_clear_pointer (&self->sel_id, g_free);
  self->sel = NULL;
  self->detail_open = FALSE;
  gtk_widget_set_visible (self->detail_page, FALSE);
  gtk_widget_set_visible (self->pick_hint, TRUE);
  update_chrome (self);
  snack (self, nv_ui (self->store, "snack.deleted"));
  load (self);
}

static void
on_delete_response (NeoDialog *dialog, int response, gpointer data)
{
  Win *self = data;

  if (response == GTK_RESPONSE_ACCEPT && self->sel_id)
    nv_delete (self->store, self->sel_id, on_deleted, self);
}

static void
on_delete (GtkWidget *row, gpointer data)
{
  Win *self = data;
  NeoDialog *dialog = neo_dialog_new (nv_ui (self->store, "confirm.delete_title"));

  neo_dialog_set_message (dialog, nv_ui (self->store, "confirm.delete_msg"));
  neo_dialog_add_button (dialog, nv_ui (self->store, "confirm.cancel"), GTK_RESPONSE_CANCEL);
  neo_dialog_add_button (dialog, nv_ui (self->store, "confirm.delete"), GTK_RESPONSE_ACCEPT);
  g_signal_connect (dialog, "response", G_CALLBACK (on_delete_response), self);
  neo_dialog_present (dialog, GTK_WIDGET (self->win));
}

static GtkWidget *
detail_page (Win *self)
{
  GtkWidget *root = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *content = NULL, *row = NULL, *save = NULL;
  GtkWidget *wave_row = gtk_list_box_row_new (), *note_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 4);

  gtk_widget_set_hexpand (root, TRUE);
  self->pick_hint = neo_empty_new ("audio-input-microphone-symbolic", nv_ui (self->store, "app.choose"), NULL, NULL, NULL);
  self->detail_page = neo_page_new ("", G_CALLBACK (on_back), self, &content);
  self->back_btn = gtk_widget_get_first_child (neo_page_get_header (self->detail_page));
  gtk_widget_set_vexpand (self->detail_page, TRUE);
  gtk_widget_set_visible (self->detail_page, FALSE);
  gtk_box_append (GTK_BOX (root), self->pick_hint);
  gtk_box_append (GTK_BOX (root), self->detail_page);

  self->facts = neo_group_new (content, NULL);

  self->no_audio = neo_group_new (content, NULL);
  neo_row_new (self->no_audio, "audio-volume-muted-symbolic", "grey", nv_ui (self->store, "detail.no_audio"),
               nv_ui (self->store, "detail.no_audio_why"));
  self->wave = nv_wave_new ((int) nv_conf_int (self->store, "wave_height"),
                            (int) nv_conf_int (self->store, "handle_grab_px"));
  self->clip_group = neo_group_new (content, NULL);
  gtk_list_box_row_set_activatable (GTK_LIST_BOX_ROW (wave_row), FALSE);
  gtk_list_box_row_set_child (GTK_LIST_BOX_ROW (wave_row), self->wave);
  gtk_list_box_append (GTK_LIST_BOX (self->clip_group), wave_row);
  self->play_row = neo_row_new (self->clip_group, "media-playback-start-symbolic", "green",
                                nv_ui (self->store, "detail.play"), NULL);
  neo_row_on_activate (self->play_row, on_play, self);
  row = neo_row_new (self->clip_group, "edit-cut-symbolic", "blue", nv_ui (self->store, "detail.trim_save"), NULL);
  neo_row_on_activate (row, on_trim_save, self);
  row = neo_row_new (self->clip_group, "edit-undo-symbolic", "orange", nv_ui (self->store, "detail.trim_reset"), NULL);
  neo_row_on_activate (row, on_trim_reset, self);

  self->labels = chips_new (self, "labels_order", "label", G_CALLBACK (on_label));
  gtk_box_append (GTK_BOX (content), self->labels);

  self->note = gtk_entry_new ();
  gtk_entry_set_placeholder_text (GTK_ENTRY (self->note), nv_ui (self->store, "detail.note"));
  gtk_editable_set_width_chars (GTK_EDITABLE (self->note), 8);
  gtk_widget_add_css_class (self->note, "neo-field");
  gtk_widget_set_hexpand (self->note, TRUE);
  save = neo_text_button_new (nv_ui (self->store, "detail.note_save"));
  g_signal_connect (save, "clicked", G_CALLBACK (on_note), self);
  gtk_widget_add_css_class (note_row, "nv-note");
  gtk_box_append (GTK_BOX (note_row), self->note);
  gtk_box_append (GTK_BOX (note_row), save);
  gtk_box_append (GTK_BOX (content), note_row);

  row = neo_row_new (neo_group_new (content, NULL), NULL, NULL, nv_ui (self->store, "detail.delete"), NULL);
  gtk_widget_add_css_class (neo_row_get_title (row), "neo-danger");
  neo_row_on_activate (row, on_delete, self);
  return root;
}

static GtkWidget *
list_page (Win *self)
{
  GtkWidget *page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *header = neo_header_new (nv_ui (self->store, "app.name"), TRUE);
  GtkWidget *refresh = neo_icon_button_new ("view-refresh-symbolic");
  GtkWidget *scroller = spongy_scroll_view_new ();
  GtkWidget *column = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  g_autoptr(GPtrArray) order = nv_ui_list (self->store, "filters_order");

  gtk_accessible_update_property (GTK_ACCESSIBLE (refresh), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  nv_ui (self->store, "app.refresh"), -1);
  g_signal_connect_swapped (refresh, "clicked", G_CALLBACK (load), self);
  gtk_box_append (GTK_BOX (header), refresh);

  self->filters = chips_new (self, "filters_order", "filters", G_CALLBACK (on_filter));
  if (order->len)
    self->filter = g_strdup (order->pdata[0]);
  chips_choose (self->filters, self->filter);

  self->status = gtk_label_new (NULL);
  gtk_label_set_xalign (GTK_LABEL (self->status), 0);
  gtk_label_set_wrap (GTK_LABEL (self->status), TRUE);
  gtk_widget_add_css_class (self->status, "neo-note");
  gtk_widget_set_visible (self->status, FALSE);
  self->empty = neo_empty_new ("audio-input-microphone-symbolic", nv_ui (self->store, "app.empty"), NULL, NULL, NULL);
  gtk_widget_set_visible (self->empty, FALSE);
  gtk_widget_add_css_class (column, "neo-column");
  gtk_box_append (GTK_BOX (column), self->status);
  self->rows = neo_group_new (column, NULL);
  gtk_box_append (GTK_BOX (column), self->empty);
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroller), column);
  gtk_widget_set_vexpand (scroller, TRUE);
  gtk_box_append (GTK_BOX (page), header);
  gtk_box_append (GTK_BOX (page), self->filters);
  gtk_box_append (GTK_BOX (page), scroller);
  return page;
}

static void
win_free (Win *self)
{
  g_clear_object (&self->media);
  g_clear_pointer (&self->clip, g_bytes_unref);
  g_clear_pointer (&self->records, json_node_unref);
  g_clear_pointer (&self->sel_node, json_node_unref);
  g_free (self->sel_id);
  g_free (self->want_id);
  g_free (self->filter);
  g_free (self);
}

void
nv_window_select (GtkWidget *window, const char *id)
{
  Win *self = g_object_get_data (G_OBJECT (window), "nv-win");

  g_free (self->want_id);
  self->want_id = g_strdup (id);
  load (self);
}

GtkWidget *
nv_window_new (GtkApplication *app, NvStore *store)
{
  Win *self = g_new0 (Win, 1);
  GtkWidget *window = neo_window_new (app);
  GtkEventController *keys = gtk_shortcut_controller_new ();
  GtkOverlay *overlay = NULL;

  self->store = store;
  self->win = GTK_WINDOW (window);
  g_object_set_data_full (G_OBJECT (window), "nv-win", self, (GDestroyNotify) win_free);
  g_signal_connect (window, "realize", G_CALLBACK (on_realize), self);
  gtk_shortcut_controller_add_shortcut (
    GTK_SHORTCUT_CONTROLLER (keys),
    gtk_shortcut_new (gtk_alternative_trigger_new (gtk_shortcut_trigger_parse_string ("<Alt>Left"),
                                                   gtk_shortcut_trigger_parse_string ("Escape")),
                      gtk_callback_action_new (on_back_action, self, NULL)));
  gtk_widget_add_controller (window, keys);

  self->list_root = list_page (self);
  self->detail_root = detail_page (self);
  self->snackbar = neo_snackbar_new ();
  self->stack = gtk_stack_new ();
  gtk_widget_set_hexpand (self->stack, TRUE);
  self->side = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_set_size_request (self->side, (int) nv_conf_int (store, "list_width"), -1);
  self->box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_box_append (GTK_BOX (self->box), self->side);
  gtk_box_append (GTK_BOX (self->box), self->stack);
  neo_window_set_content (self->win, self->box);
  overlay = neo_window_get_overlay (self->box);
  if (overlay)
    gtk_overlay_add_overlay (overlay, self->snackbar);
  relayout (self, FALSE);
  load (self);
  return window;
}
