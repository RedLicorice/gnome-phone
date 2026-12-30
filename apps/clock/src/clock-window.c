/* The Clock's window: see clock-window.h. */
#include "clock-window.h"
#include "alarm-page.h"
#include "city-picker.h"
#include "clock-navigator.h"
#include "clock-page.h"
#include "clock-tab.h"
#include "ringtone-picker.h"
#include "screensaver.h"
#include "settings-page.h"
#include "stopwatch-page.h"
#include "timer-page.h"

#include <glib/gi18n.h>
#include <neo.h>

#define SIDE_MARGIN   14        /* the side buttons' row: as the cards, from the window's start ... */
#define FOOT_MARGIN   20        /* ... and its 48 px centred on the 56 px main button, 16 px up */
#define SCALE_MS      200       /* the main button coming and going */

typedef enum { TAB_ALARM, TAB_CLOCK, TAB_TIMER, TAB_STOPWATCH, N_TABS } Tab;

typedef struct
{
  GtkWidget *window;
  GSettings *settings;
  GtkWidget *navigator;         /* the window's pages: this shell, then the cities picker, Settings ... */
  GtkWidget *title, *stack, *content, *nav;
  NeoSnackbar *snackbar;
  GtkWidget *pages[N_TABS];
  Tab tab;
  GtkWidget *buttons[CLOCK_N_BUTTONS];          /* the main button, and the side ones in words */
  GtkWidget *sides;                             /* the row the side ones are in */
  NeoAnim *scale;                               /* the main button's */
  int main_margin;                              /* the main button's own margin under it */
  gboolean grow_back;                           /* this shrink is the first half of a shrink-and-expand */
} Shell;

/* bottom_navigation_menu.xml */
static const struct
{
  const char *name, *icon;
} tabs[N_TABS] = {
  [TAB_ALARM] = { N_("Alarm"), "clock-tab-alarm-symbolic" },
  [TAB_CLOCK] = { N_("Clock"), "clock-tab-clock-symbolic" },
  [TAB_TIMER] = { N_("Timer"), "clock-tab-timer-symbolic" },
  [TAB_STOPWATCH] = { N_("Stopwatch"), "clock-tab-stopwatch-symbolic" },
};

/* --- the buttons */

/* the selected tab's buttons as they are now */
static void
apply (Shell *shell, gboolean main_button, gboolean sides)
{
  ClockButton buttons[CLOCK_N_BUTTONS];

  clock_tab_get_buttons (CLOCK_TAB (shell->pages[shell->tab]), buttons);
  for (int i = 0; i < CLOCK_N_BUTTONS; i++)
    {
      GtkWidget *widget = shell->buttons[i];

      if (i == CLOCK_FAB ? !main_button : !sides)
        continue;
      gtk_widget_set_visible (widget, buttons[i].description != NULL);
      if (!buttons[i].description)
        continue;
      if (i == CLOCK_FAB)
        neo_fab_set_icon (NEO_PRESSABLE (widget), buttons[i].icon);
      else
        gtk_label_set_text (GTK_LABEL (neo_pressable_get_child (NEO_PRESSABLE (widget))), buttons[i].description);
      gtk_accessible_update_property (GTK_ACCESSIBLE (widget), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                      buttons[i].description, -1);
    }
}

static void
scale (Shell *shell, double to, gboolean grow_back)
{
  shell->grow_back = grow_back;
  neo_anim_start (shell->scale, neo_pressable_get_scale (NEO_PRESSABLE (shell->buttons[CLOCK_FAB])), to, SCALE_MS, 0,
                  SPONGY_ACCELERATE_DECELERATE);
}

static void
on_scale (NeoAnim *anim, double value, gpointer data)
{
  Shell *shell = data;

  neo_pressable_set_scale (NEO_PRESSABLE (shell->buttons[CLOCK_FAB]), value);
  if (neo_anim_is_running (anim) || value > 0)
    return;
  /* shrunk to nothing: its new state goes on now, and it grows back if this was the first half */
  apply (shell, TRUE, FALSE);
  if (shell->grow_back)
    scale (shell, 1, FALSE);
}

static void
update_buttons (Shell *shell, ClockUpdate how)
{
  if (how & CLOCK_FAB_IMMEDIATE)
    apply (shell, TRUE, FALSE);
  if (how & CLOCK_BUTTONS_IMMEDIATE)
    apply (shell, FALSE, TRUE);
  if (how & CLOCK_FAB_SHRINK_AND_EXPAND)
    scale (shell, 0, TRUE);
  if (how & CLOCK_ALL_SHRINK)
    {
      gtk_widget_set_visible (shell->sides, FALSE);
      scale (shell, 0, FALSE);
    }
  if (how & CLOCK_ALL_EXPAND)
    {
      gtk_widget_set_visible (shell->sides, TRUE);
      scale (shell, 1, FALSE);
    }
}

static void
on_update_buttons (ClockTab *tab, int how, Shell *shell)
{
  if (GTK_WIDGET (tab) == shell->pages[shell->tab])
    update_buttons (shell, how);
}

static void
on_button (NeoPressable *widget, Shell *shell)
{
  for (int i = 0; i < CLOCK_N_BUTTONS; i++)
    if (shell->buttons[i] == GTK_WIDGET (widget))
      clock_tab_clicked (CLOCK_TAB (shell->pages[shell->tab]), i);
}

/* --- tabs */

static void
select_tab (Shell *shell, Tab tab)
{
  gboolean had = clock_tab_has_fab (CLOCK_TAB (shell->pages[shell->tab]));
  gboolean has = clock_tab_has_fab (CLOCK_TAB (shell->pages[tab]));

  shell->tab = tab;
  g_settings_set_enum (shell->settings, "selected-tab", tab);
  gtk_stack_set_visible_child (GTK_STACK (shell->stack), shell->pages[tab]);
  gtk_label_set_text (GTK_LABEL (shell->title), _(tabs[tab].name));

  /* the main button coming or going scales; otherwise its icon changes at once */
  if (had && !has)
    update_buttons (shell, CLOCK_BUTTONS_IMMEDIATE | CLOCK_ALL_SHRINK);
  else
    {
      update_buttons (shell, CLOCK_ALL_IMMEDIATE);
      if (!had && has)
        update_buttons (shell, CLOCK_ALL_EXPAND);
    }
}

static void
on_nav (NeoNavBar *nav, int index, Shell *shell)
{
  select_tab (shell, index);
}

/* keys go to the tab on screen first (DeskClock.onKeyDown): the timer's keypad takes digits. Not while a page is
 * open over the tabs */
static gboolean
on_key (GtkEventControllerKey *controller, guint keyval, guint keycode, GdkModifierType state, Shell *shell)
{
  if (clock_navigator_get_depth (CLOCK_NAVIGATOR (shell->navigator)) > 1)
    return FALSE;
  return clock_tab_key_pressed (CLOCK_TAB (shell->pages[shell->tab]), keyval);
}

/* --- the pages over the tabs (the other activities) */

static void
close_page (GtkWidget *page, Shell *shell)
{
  /* a page closing itself goes only if it is the one on top */
  if (clock_navigator_get_top (CLOCK_NAVIGATOR (shell->navigator)) == page)
    clock_navigator_pop (CLOCK_NAVIGATOR (shell->navigator));
}

static void
show_ringtone_picker (Shell *shell, GtkWidget *picker)
{
  g_signal_connect (picker, "closed", G_CALLBACK (close_page), shell);
  clock_navigator_push (CLOCK_NAVIGATOR (shell->navigator), picker);
}

static void
on_pick_timer_sound (GtkWidget *page, Shell *shell)
{
  show_ringtone_picker (shell, ringtone_picker_new_for_timer (shell->settings));
}

static void
on_pick_ringtone (AlarmPage *page, guint alarm_id, Shell *shell)
{
  show_ringtone_picker (shell, ringtone_picker_new_for_alarm (shell->settings, alarm_id));
}

/* Settings ▸ Screen saver ▸ Preview, or a long press on the Clock tab (ClockFragment's StartScreenSaverListener) */
static void
on_show_screensaver (GtkWidget *page, Shell *shell)
{
  screensaver_present (gtk_window_get_application (GTK_WINDOW (shell->window)), shell->settings);
}

/* Settings ▸ Screen saver ▸ Settings: ScreensaverSettingsActivity, over Settings */
static void
on_screensaver_settings (GtkWidget *settings_page, Shell *shell)
{
  GtkWidget *page = settings_page_new_screensaver (shell->settings);

  g_signal_connect (page, "closed", G_CALLBACK (close_page), shell);
  clock_navigator_push (CLOCK_NAVIGATOR (shell->navigator), page);
}

/* SettingsMenuItemController: the gear, or the cities picker's menu */
static void
show_settings (Shell *shell)
{
  GtkWidget *page = settings_page_new (shell->settings);

  g_signal_connect (page, "closed", G_CALLBACK (close_page), shell);
  g_signal_connect (page, "pick-timer-sound", G_CALLBACK (on_pick_timer_sound), shell);
  g_signal_connect (page, "show-screensaver", G_CALLBACK (on_show_screensaver), shell);
  g_signal_connect (page, "show-screensaver-settings", G_CALLBACK (on_screensaver_settings), shell);
  clock_navigator_push (CLOCK_NAVIGATOR (shell->navigator), page);
}

static void
on_settings_button (NeoPressable *button, Shell *shell)
{
  show_settings (shell);
}

static void
on_picker_settings (GtkWidget *picker, Shell *shell)
{
  show_settings (shell);
}

/* the Clock tab's FAB: the cities picker */
static void
on_show_cities (ClockPage *page, Shell *shell)
{
  GtkWidget *picker = city_picker_new (shell->settings);

  g_signal_connect (picker, "closed", G_CALLBACK (close_page), shell);
  g_signal_connect (picker, "show-settings", G_CALLBACK (on_picker_settings), shell);
  clock_navigator_push (CLOCK_NAVIGATOR (shell->navigator), picker);
}

/* Escape is Back (a keyboard's; the shell's back gesture presses a page's "Back" button): it closes the page on
 * top. Over the tabs it does nothing, as before */
static gboolean
on_escape (GtkWidget *widget, GVariant *args, gpointer data)
{
  Shell *shell = data;

  return clock_navigator_pop (CLOCK_NAVIGATOR (shell->navigator));
}

static void
show_tab (Shell *shell, Tab tab)
{
  /* a notification's "show": the tabs, over whatever page was open */
  if (clock_navigator_get_depth (CLOCK_NAVIGATOR (shell->navigator)) > 1)
    clock_navigator_pop_to_root (CLOCK_NAVIGATOR (shell->navigator));
  neo_nav_bar_set_selected (NEO_NAV_BAR (shell->nav), tab);
  select_tab (shell, tab);
}

/* --- layout */

/* a message at the foot raises the buttons by what it covers */
static void
on_lift (NeoSnackbar *snackbar, GParamSpec *pspec, Shell *shell)
{
  int lift = (int) neo_snackbar_get_lift (snackbar);

  gtk_widget_set_margin_bottom (shell->buttons[CLOCK_FAB], shell->main_margin + lift);
  gtk_widget_set_margin_bottom (shell->sides, FOOT_MARGIN + lift);
}

/* --- in front */

/* The service shows no timer or stopwatch notification while the app is in front, as the tabs show them
 * (NotificationModel.isApplicationInForeground). The window being the active one is in front: the lock screen,
 * the launcher or another app takes that from it. */
static void
on_active (GtkWindow *window, GParamSpec *pspec, Shell *shell)
{
  GDBusConnection *bus = g_application_get_dbus_connection (g_application_get_default ());

  if (bus)
    g_dbus_connection_call (bus, "de.yesman.Clock.Alarms", "/de/yesman/Clock/App", "de.yesman.Clock.App",
                            "SetForeground", g_variant_new ("(b)", gtk_window_is_active (window)), NULL,
                            G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
}

static void
shell_free (gpointer data)
{
  Shell *shell = data;

  neo_anim_free (shell->scale);
  g_object_unref (shell->settings);
  g_free (shell);
}

GtkWidget *
clock_window_new (GtkApplication *app, GSettings *settings)
{
  Shell *shell = g_new0 (Shell, 1);
  GtkWidget *window = neo_window_new (app);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *bar = neo_header_new (NULL, TRUE);
  GtkWidget *settings_button = neo_icon_button_new ("clock-settings-symbolic");
  GtkEventController *key, *shortcuts;

  shell->window = window;
  shell->settings = g_object_ref (settings);
  g_object_set_data_full (G_OBJECT (window), "clock-shell", shell, shell_free);
  gtk_window_set_title (GTK_WINDOW (window), _("Clock"));

  /* the bar: the tab's name, and Settings */
  shell->title = neo_header_get_title (bar);
  gtk_accessible_update_property (GTK_ACCESSIBLE (settings_button), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Settings"),
                                  -1);
  g_signal_connect (settings_button, "clicked", G_CALLBACK (on_settings_button), shell);
  gtk_box_append (GTK_BOX (bar), settings_button);
  gtk_box_append (GTK_BOX (box), bar);

  /* the content: the pages, then the row of buttons and the snackbar over their bottom */
  shell->stack = gtk_stack_new ();
  gtk_stack_set_transition_type (GTK_STACK (shell->stack), GTK_STACK_TRANSITION_TYPE_NONE);
  shell->snackbar = NEO_SNACKBAR (neo_snackbar_new ());
  shell->pages[TAB_ALARM] = alarm_page_new (settings, shell->snackbar);
  shell->pages[TAB_CLOCK] = clock_page_new (settings);
  shell->pages[TAB_TIMER] = timer_page_new ();
  shell->pages[TAB_STOPWATCH] = stopwatch_page_new (shell->snackbar);
  g_signal_connect (shell->pages[TAB_CLOCK], "show-cities", G_CALLBACK (on_show_cities), shell);
  g_signal_connect (shell->pages[TAB_CLOCK], "show-screensaver", G_CALLBACK (on_show_screensaver), shell);
  g_signal_connect (shell->pages[TAB_ALARM], "pick-ringtone", G_CALLBACK (on_pick_ringtone), shell);
  for (int i = 0; i < N_TABS; i++)
    {
      gtk_stack_add_child (GTK_STACK (shell->stack), shell->pages[i]);
      g_signal_connect (shell->pages[i], "update-buttons", G_CALLBACK (on_update_buttons), shell);
    }

  shell->content = gtk_overlay_new ();
  gtk_widget_set_vexpand (shell->content, TRUE);
  gtk_overlay_set_child (GTK_OVERLAY (shell->content), shell->stack);

  /* the main button, and the side ones in words at the start of its row; hidden until a tab sets them */
  shell->sides = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_set_halign (shell->sides, GTK_ALIGN_START);
  gtk_widget_set_valign (shell->sides, GTK_ALIGN_END);
  gtk_widget_set_margin_start (shell->sides, SIDE_MARGIN);
  gtk_widget_set_margin_end (shell->sides, NEO_MAIN_BUTTON_SPACE);
  gtk_widget_set_margin_bottom (shell->sides, FOOT_MARGIN);
  for (int i = 0; i < CLOCK_N_BUTTONS; i++)
    {
      shell->buttons[i] = i == CLOCK_FAB ? neo_main_button_new ("clock-add-symbolic", "") : neo_button_new ("", FALSE);
      gtk_widget_set_visible (shell->buttons[i], FALSE);
      g_signal_connect (shell->buttons[i], "clicked", G_CALLBACK (on_button), shell);
      if (i != CLOCK_FAB)
        gtk_box_append (GTK_BOX (shell->sides), shell->buttons[i]);
    }
  shell->main_margin = gtk_widget_get_margin_bottom (shell->buttons[CLOCK_FAB]);
  shell->scale = neo_anim_new (shell->buttons[CLOCK_FAB], on_scale, shell);
  gtk_overlay_add_overlay (GTK_OVERLAY (shell->content), shell->sides);
  gtk_overlay_add_overlay (GTK_OVERLAY (shell->content), shell->buttons[CLOCK_FAB]);
  gtk_overlay_add_overlay (GTK_OVERLAY (shell->content), GTK_WIDGET (shell->snackbar));
  g_signal_connect (shell->snackbar, "notify::lift", G_CALLBACK (on_lift), shell);
  gtk_box_append (GTK_BOX (box), shell->content);

  shell->nav = neo_nav_bar_new ();
  for (int i = 0; i < N_TABS; i++)
    neo_nav_bar_append (NEO_NAV_BAR (shell->nav), tabs[i].icon, _(tabs[i].name));
  g_signal_connect (shell->nav, "selected", G_CALLBACK (on_nav), shell);
  gtk_box_append (GTK_BOX (box), shell->nav);

  /* the tabs are the first page; the cities picker and Settings open over them */
  shell->navigator = clock_navigator_new ();
  clock_navigator_push (CLOCK_NAVIGATOR (shell->navigator), box);
  neo_window_set_content (GTK_WINDOW (window), shell->navigator);
  shortcuts = gtk_shortcut_controller_new ();
  gtk_shortcut_controller_add_shortcut (GTK_SHORTCUT_CONTROLLER (shortcuts),
                                        gtk_shortcut_new (gtk_keyval_trigger_new (GDK_KEY_Escape, 0),
                                                          gtk_callback_action_new (on_escape, shell, NULL)));
  gtk_widget_add_controller (window, shortcuts);
  g_signal_connect (window, "notify::is-active", G_CALLBACK (on_active), shell);
  key = gtk_event_controller_key_new ();
  g_signal_connect (key, "key-pressed", G_CALLBACK (on_key), shell);
  gtk_widget_add_controller (window, key);
  /* the tab it was left on (UiDataModel.getSelectedTab) */
  shell->tab = g_settings_get_enum (settings, "selected-tab");
  neo_nav_bar_set_selected (NEO_NAV_BAR (shell->nav), shell->tab);
  select_tab (shell, shell->tab);
  return window;
}

void
clock_window_show_alarm (GtkWidget *window, guint alarm_id)
{
  Shell *shell = g_object_get_data (G_OBJECT (window), "clock-shell");

  show_tab (shell, TAB_ALARM);
  alarm_page_show_alarm (ALARM_PAGE (shell->pages[TAB_ALARM]), alarm_id);
}

void
clock_window_show_timer (GtkWidget *window, guint timer_id)
{
  Shell *shell = g_object_get_data (G_OBJECT (window), "clock-shell");

  show_tab (shell, TAB_TIMER);
  timer_page_show_timer (TIMER_PAGE (shell->pages[TAB_TIMER]), timer_id);
}

void
clock_window_show_stopwatch (GtkWidget *window)
{
  Shell *shell = g_object_get_data (G_OBJECT (window), "clock-shell");

  show_tab (shell, TAB_STOPWATCH);
}
