/* Contacts' own numbers: sizes in dp (1 dp is 1 GTK px on the phone), times in ms, measured on LineageOS 23.2 Contacts
 * (spec/contacts.md; the section is named where it helps). They are how the app moves; how it looks is libneo's
 * (neo-look.css, neo-parts.h). */
#pragma once

#define CT_PX_PER_DP                      3
#define CT_STATUSBAR_H_PX               116          /* portrait, §0.5 */

/* the list (§1.3), its fast scroller (§1.5), its main button (§1.6) */
#define CT_LIST_PAD_TOP_DP                7.0f
#define CT_FS_FADE_IN_MS                150
#define CT_FS_FADE_OUT_MS               300
#define CT_FS_HIDE_DELAY_MS            1500
#define CT_FAB_SCALE_IN_MS              186          /* EASE_IN (0,0,0.2,1) */
#define CT_FAB_SCALE_OUT_MS             175          /* EASE_OUT (0.4,0,1,1) */
#define CT_LIST_LOAD_MS                 190          /* LOSI */
#define CT_LIST_LOAD_DELAY_FRAC           0.10f
#define CT_LIST_LOAD_TRANSLATE_FRAC       0.05f

/* the drawer (§1.7, §7.6) */
#define CT_DRAWER_W_DP                  320.0f
#define CT_DRAWER_EDGE_DP                20.0f
#define CT_DRAWER_SETTLE_BASE_MS        256
#define CT_DRAWER_SETTLE_MAX_MS         600

/* the search's and the selection's bars (§1.10, §2) */
#define CT_ACTIONBAR_ANIM_MS            195

/* the contact's card (§3) */
#define CT_QC_SCRIM_FADE_MS             200
#define CT_QC_ENTRANCE_MS               300          /* LOSI */
#define CT_QC_EXIT_MS                   250          /* AcceleratingFlingInterpolator */
#define CT_QC_EXPAND_HEADER_MS          300

/* the editor's rows: in after CT_ED_ANIM_MS, and out (§4) */
#define CT_ED_ANIM_MS                   200

/* touches and pages */
#define CT_TAP_TIMEOUT_MS               100
#define CT_LONG_PRESS_MS                400
#define CT_TOUCH_SLOP_DP                  8.0f
#define CT_ACTIVITY_SLIDE_DP             96.0f       /* FOESI */
#define CT_ACTIVITY_ANIM_MS             450
#define CT_ACTIVITY_OPEN_FADE_DELAY_MS   50
#define CT_ACTIVITY_CLOSE_FADE_DELAY_MS  35
#define CT_ACTIVITY_FADE_MS              83
#define CT_TOAST_SHORT_MS              2000

/* curves: FOSI (0.4,0,0.2,1)  LOSI (0,0,0.2,1)  FOLI (0.4,0,1,1)  STD (0.2,0,0,1)  STD_ACC (0.3,0,1,1)
   FOESI: path M0,0 C0.05,0 0.133333,0.06 0.166666,0.4 C0.208333,0.82 0.25,1 1,1
   quintic out: t' = (t-1)^5 + 1 (the card's fling, the drawer's settle) */
