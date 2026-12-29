/* Menus by index (ct-popup.h). */
#include "ct-popup.h"

#include <neo.h>

typedef struct {
  int index;
  CtPopupChosen chosen;
  CtPopupToggled toggled;
  gpointer data;
} Item;

static void
on_chosen (gpointer data)
{
  Item *item = data;

  item->chosen (item->index, item->data);
}

static void
on_toggled (gboolean checked, gpointer data)
{
  Item *item = data;

  item->toggled (item->index, checked, item->data);
}

static NeoMenu *
make_menu (const char *const *labels, int n_labels, const gboolean *checked, int n_checks, CtPopupToggled toggled,
           CtPopupChosen chosen, gpointer data)
{
  NeoMenu *menu = neo_menu_new ();
  Item *items = g_new (Item, MAX (n_labels, 1));

  g_object_set_data_full (G_OBJECT (menu), "ct-items", items, g_free);
  for (int i = 0; i < n_labels; i++)
    {
      items[i] = (Item) { i, chosen, toggled, data };
      if (i < n_checks)
        neo_menu_append_check (menu, labels[i], checked[i], on_toggled, &items[i]);
      else
        neo_menu_append (menu, labels[i], on_chosen, &items[i]);
    }
  return menu;
}

static void
present (NeoMenu *menu, GtkWidget *anchor, CtPopupPlace place)
{
  neo_menu_set_match_anchor (menu, place == CT_POPUP_BELOW);
  neo_menu_present (menu, anchor, place == CT_POPUP_BELOW ? NEO_MENU_BELOW : NEO_MENU_END);
}

void
ct_popup_show (GtkWidget *anchor, const char *const *labels, int n_labels, CtPopupPlace place, CtPopupChosen chosen,
               gpointer data)
{
  present (make_menu (labels, n_labels, NULL, 0, NULL, chosen, data), anchor, place);
}

void
ct_popup_show_at (GtkWidget *widget, double x, double y, const char *const *labels, int n_labels, CtPopupChosen chosen,
                  gpointer data)
{
  neo_menu_present_at (make_menu (labels, n_labels, NULL, 0, NULL, chosen, data), widget, x, y);
}

void
ct_popup_show_checks (GtkWidget *anchor, const char *const *labels, int n_labels, const gboolean *checked, int n_checks,
                      CtPopupToggled toggled, CtPopupChosen chosen, gpointer data)
{
  present (make_menu (labels, n_labels, checked, n_checks, toggled, chosen, data), anchor, CT_POPUP_BELOW);
}
