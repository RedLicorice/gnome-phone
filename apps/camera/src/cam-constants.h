/* The Camera's measures: spec/camera.md §25.5, every value from Aperture's layouts, drawables and animators or a
 * measurement of the reference phone (the § says where). Sizes are dp, which are GTK's pixels on the phone. */
#pragma once

#include <neo.h>

/* bands, chained bottom-up from the window's bottom edge (§2) */
#define CAM_MODE_SELECTOR_H        80       /* 16 + 48 + 16                                  §2     */
#define CAM_MODE_PAD               16
#define CAM_MODE_BUTTON_W          88
#define CAM_MODE_BUTTON_H          48
#define CAM_MODE_COLUMN_W          104      /* landscape: the 88 dp buttons and 8 dp each side            */
#define CAM_MODE_PILL_H            40       /* 4 dp insets top and bottom                    §3     */
#define CAM_PRIMARY_BAR_H          91       /* 16 padding + 75                               §2     */
#define CAM_PRIMARY_BAR_PAD        16
#define CAM_SHUTTER_VIEW           75
#define CAM_SHUTTER_DRAW           72       /* the vector, drawn unscaled                    §4.1   */
#define CAM_GALLERY_SIZE           60
#define CAM_GALLERY_MARGIN         32
#define CAM_GALLERY_RADIUS         16
#define CAM_GALLERY_ICON           30       /* the 60 dp ImageView at scale 0.5              §5.1   */
#define CAM_FLIP_SIZE              60
#define CAM_FLIP_ICON              32
#define CAM_PAUSE_SIZE             48       /* to touch; the disc is 32                                       */
#define CAM_SECONDARY_BAR_H        72       /*                                               §2     */
#define CAM_BAR_BUTTON             48
#define CAM_BAR_BUTTON_PAD         4
#define CAM_BAR_BUTTON_MARGIN      40
#define CAM_BAR_ICON               24
#define CAM_LENS_BUTTON            32
#define CAM_LENS_W                 44       /* to touch: 44 x 48 around the pill                              */
#define CAM_LENS_H                 48
#define CAM_LENS_PAD               8        /* a wider pill's side padding (not in Aperture: it has the ratio only) */
#define CAM_DIVIDER_H              1
#define CAM_PRO_ROW_H              (253.0 / 3) /* measured: 1298…1551 px                     §7     */
#define CAM_PRO_ROW_PAD_V          8
#define CAM_PRO_ROW_SPACER         16
#define CAM_PRO_BUTTON_W           96
#define CAM_PRO_ICON               24
#define CAM_PRO_ICON_TOP           9        /* the icon from the button's top (glyphs measured)   §7     */
#define CAM_PRO_LABEL_TOP          46       /* the label's cap top, 138 px                   §7     */
#define CAM_ISLAND_H               36
#define CAM_ISLAND_RADIUS          18
#define CAM_ISLAND_MARGIN          12
#define CAM_FOCUS_RING             75
#define CAM_FOCUS_RING_INSET       8        /* padding 0 → 8 dp while focusing              §9     */
#define CAM_ZOOM_SLIDER_W          250
#define CAM_ZOOM_SLIDER_MIN_W      160      /* beside a long name in the tuning sheet                         */
#define CAM_ZOOM_SLIDER_H          32
#define CAM_FOCUS_SLIDER_GAP       8        /* the manual focus slider over the zoom slider */
#define CAM_TUNE_MARGIN            8        /* the sheet's distance from the viewfinder's edges and bottom           */
#define CAM_FLING_MIN              75       /*                                               §1     */
#define CAM_FLING_MIN_VELOCITY     50       /* ViewConfiguration's minimum fling, dp/s              */
#define CAM_RIPPLE_RADIUS          34       /* half the 48 dp button's diagonal (102 px)     §6.1   */

/* text drawn in a shape, in the theme's face */
#define CAM_DP_LENS_TEXT           11
#define CAM_DP_COUNTDOWN           125
#define CAM_DP_SLIDER_TEXT         10

/* colours: the screen is a picture on black, by day as by night, so what lies on it is white and its grounds black
 * (what is on or chosen takes the look's own: neo_toggle_append) */
#define CAM_WHITE(alpha)           neo_color_alpha (NEO_WHITE, alpha)
#define CAM_BLACK(alpha)           ((GdkRGBA) { 0, 0, 0, alpha })
#define CAM_RED                    neo_tint_color ("red")      /* recording, a focus not found                */
#define CAM_YELLOW                 neo_tint_color ("yellow")   /* level, in focus                             */
#define CAM_A_OFF                  0.45f    /* a control that cannot be used now                              */
#define CAM_A_VEIL                 0.60f    /* a panel over the picture                                       */
#define CAM_A_LINE                 0.50f    /* the grid (2 px lines), the leveler (4 px), a slider's track    */
#define CAM_A_DIVIDER              0.12f

/* timing (ms) */
#define CAM_MS_DEFAULT             300      /* the platform's default animator, AD          §0.3   */
#define CAM_MS_PHOTO_PULSE         100      /* ×2 (reverse), FOSI, scale 0.625              §4.2   */
#define CAM_MS_SHUTTER_MORPH       300      /* FOSI; colour 300 AD                          §4.3   */
#define CAM_MS_FLIP                500      /* AD, 0 → −180°                                §5.2   */
#define CAM_MS_PAUSE_MORPH         200      /* + 100 delay                                  §5.3   */
#define CAM_MS_SLIDE_UP            250      /* the pro row                                  §7     */
#define CAM_MS_SLIDE_DOWN          200
#define CAM_MS_SLIDER_HIDE         2000
#define CAM_MS_FOCUS_HIDE          500
#define CAM_MS_FOCUS_FAILED_HIDE   1000     /* a ring that did not find its focus stays longer: it says why */
#define CAM_MS_FOCUS_SPIN          900      /* the arc that runs round the ring while the lens searches: one turn */
#define CAM_FOCUS_ARC_STEPS        12
#define CAM_MS_PINCH_GUARD         500      /* no mode fling after a pinch                  §8     */
#define CAM_MS_COUNTDOWN_FADE      800      /* scale 1 → 2.5, alpha 1 → 0, AD               §10    */
#define CAM_MS_COUNTDOWN_TICK      1000
#define CAM_MS_START_SOUND_GAP     500      /* before a recording starts                    §11.1  */
#define CAM_MS_BLINK               300      /* 0 → 255 → 0 black, AD                        §12.1  */
#define CAM_MS_ISLAND_FADE         200
#define CAM_MS_THUMB_CROSSFADE     200
#define CAM_MS_TOAST               2000
#define CAM_MS_ROTATE              300      /* View.animate().rotationBy, AD                §17    */

#define CAM_PHOTO_PULSE_SCALE      0.625
#define CAM_VIDEO_DOT_SCALE        0.3125
#define CAM_VIDEO_DOT_END_SCALE    0.0625
#define CAM_COUNTDOWN_END_SCALE    2.5
#define CAM_LEVEL_ZONE_DEG         2
#define CAM_LEVEL_LINE_FRAC        0.15
#define CAM_LEVEL_BASE_X_FRAC      0.15
#define CAM_LEVEL_BASE_Y_FRAC      0.01
#define CAM_GOLDEN_RATIO           0.618
#define CAM_JPEG_QUALITY           90
#define CAM_BLUR_RADIUS            (25.0 / 3) /* RenderEffect radius 25 px                   §1     */

/* the stream: about 2 MP for the aspect asked for (owner, 11-10), from the sizes libcamera lists */
#define CAM_STREAM_TARGET_PIXELS   2000000
#define CAM_THUMB_PX               225      /* Coil decodes the thumbnail at 75 dp          §5.1   */
