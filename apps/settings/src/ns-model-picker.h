/* The one picker of a model, or of a speech engine, for every page that chooses one: a search over every provider on
 * top, then one card per provider, an accordion (its header opens its models, one card open at a time). A provider
 * that cannot be used now is greyed out with why, never hidden. Every row shows the provider's mark and its name
 * under the model's, and what the model can do as small icons (each with its meaning as tooltip and accessible
 * name); the one in use is ticked.
 *
 * The lists are minerva-config's (status --json or models --json): `providers` [{id, name, available, reason}] in
 * order (NULL: the providers of the items, in their order), `items` [{id, name or label, provider, provider_name,
 * vision, tools, reasoning, free, local, selectable, reason}]. */
#pragma once
#include <gtk/gtk.h>
#include <json-glib/json-glib.h>

typedef void (*NsModelChosen) (const char *id, gpointer data);

typedef struct {
  const char        *title;        /* the page's */
  const char        *current;      /* the id in use, ticked (NULL: none) */
  const char *const *exclude;      /* ids not offered, NULL-terminated (NULL: none) */
  const char        *none_label;   /* a first row of id "" ("Same as main"), or NULL */
  gboolean           vision_only;  /* only the models that see images */
} NsModelPick;

/* pushes the picker page; `chosen` gets the id tapped, after the page went back */
void       ns_model_picker (GtkWidget *from, JsonArray *providers, JsonArray *items, const NsModelPick *o,
                            NsModelChosen chosen, gpointer data);

/* the same with the lists of `minerva-config models --json`, read first (a popup when it fails) */
void       ns_model_picker_load (GtkWidget *from, const NsModelPick *o, NsModelChosen chosen, gpointer data);

/* a row that shows a choice: the provider's mark, `title`, "model • provider" under it and the model's icons */
GtkWidget *ns_model_row (GtkWidget *group, const char *title);
/* shows `id` of `items` on it; `empty` when id is "" (or NULL), `unlisted` after an id no item has */
void       ns_model_row_show (GtkWidget *row, JsonArray *items, const char *id, const char *empty,
                              const char *unlisted);
/* a row of a list (a chain): the model's name, its provider under it, the provider's mark and the model's icons */
GtkWidget *ns_model_list_row (GtkWidget *group, JsonArray *items, const char *id, const char *subtitle);

/* the provider's mark: neo-provider-<id>-symbolic, or the generic one */
const char *ns_model_provider_icon (const char *provider);
