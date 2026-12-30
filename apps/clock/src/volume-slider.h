/* VolumeSlider: a slider of whole steps in a settings row (the alarm volume, the screen saver's brightness). It leaves
 * the finger to the page until it moves sideways.
 *
 * Signals: "changed" (int value): moved by a finger, step by step; "released" (): the finger let go. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define CLOCK_TYPE_VOLUME_SLIDER (volume_slider_get_type ())
G_DECLARE_FINAL_TYPE (VolumeSlider, volume_slider, CLOCK, VOLUME_SLIDER, GtkWidget)

/* steps 0 … @max */
GtkWidget *volume_slider_new (int max);
int        volume_slider_get_value (VolumeSlider *self);
/* from outside (the volume changed elsewhere): no "changed" */
void       volume_slider_set_value (VolumeSlider *self, int value);

G_END_DECLS
