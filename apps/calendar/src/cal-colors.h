/* The calendar's colours. Two kinds: the owner's own (a calendar's, an event's), which are data and are drawn as they
 * are; and what the views draw with, which is the look's in force (neo-style.h). */
#pragma once

#include <neo.h>

/* one of the owner's, 0xAARRGGBB */
static inline GdkRGBA
cal_argb (guint32 argb)
{
  return (GdkRGBA) { ((argb >> 16) & 0xff) / 255.f, ((argb >> 8) & 0xff) / 255.f, (argb & 0xff) / 255.f,
                     ((argb >> 24) & 0xff) / 255.f };
}

/* text: what one reads, what stands beside it, what is not of the period shown */
static inline GdkRGBA cal_ink   (void) { return neo_color (NEO_ON_SURFACE); }
static inline GdkRGBA cal_quiet (void) { return neo_color (NEO_ON_SURFACE_VARIANT); }
static inline GdkRGBA cal_faint (void) { return neo_color_alpha (NEO_ON_SURFACE, 0.38f); }
/* the grid's lines, the ground of what has passed, and a press on it */
static inline GdkRGBA cal_line  (void) { return neo_color_alpha (NEO_ON_SURFACE, 0.12f); }
static inline GdkRGBA cal_shade (void) { return neo_color_alpha (NEO_ON_SURFACE, 0.05f); }
static inline GdkRGBA cal_press (void) { return neo_color_alpha (NEO_ON_SURFACE, 0.16f); }

/* today, now, what is chosen; and the ink on it */
static inline GdkRGBA
cal_accent (void)
{
  return neo_theme_is_stock () ? neo_accent_fill () : neo_color (NEO_PRIMARY);
}

static inline GdkRGBA
cal_on_accent (void)
{
  return neo_color (neo_theme_is_stock () ? NEO_WHITE : NEO_ON_PRIMARY);
}
