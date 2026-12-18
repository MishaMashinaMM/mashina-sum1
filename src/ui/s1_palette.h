/* SPDX-License-Identifier: MPL-2.0
 * MASHINA SUM-1 display palette. The approved HOME design is authoritative.
 * Use semantic roles in renderers; do not introduce local RGB literals.
 * Distinct icon, FX and meter shades are deliberate, not screen-specific themes. */
#ifndef S1_PALETTE_H
#define S1_PALETTE_H

#include "s1_text.h"

/* Core screen colors */
#define S1_COL_BG                   s1_rgb(8, 12, 16)
#define S1_COL_PANEL                s1_rgb(14, 25, 30)
#define S1_COL_PANEL_OFF            s1_rgb(12, 15, 18)
#define S1_COL_BORDER               s1_rgb(36, 96, 94)
#define S1_COL_BORDER_OFF           s1_rgb(30, 38, 44)
#define S1_COL_TEXT                 s1_rgb(235, 248, 244)
#define S1_COL_TEXT_DIM             s1_rgb(104, 122, 132)
#define S1_COL_TEXT_DISABLED        s1_rgb(64, 76, 84)
#define S1_COL_TEAL                 s1_rgb(40, 220, 175)
#define S1_COL_AMBER                s1_rgb(255, 184, 77)
#define S1_COL_CYAN                 s1_rgb(80, 210, 255)
#define S1_COL_RED                  s1_rgb(255, 76, 76)
#define S1_COL_VIOLET               s1_rgb(210, 120, 255)
#define S1_COL_WHITE                s1_rgb(255, 255, 255)

/* HOME panels, FX and meter states */
#define S1_COL_PARAM_PANEL          s1_rgb(13, 24, 28)
#define S1_COL_METER_BG             s1_rgb(20, 30, 36)
#define S1_COL_PEAK_HOLD            s1_rgb(245, 250, 248)
#define S1_COL_FX_ON                s1_rgb(64, 245, 104)
#define S1_COL_FX_OFF               s1_rgb(40, 55, 62)
#define S1_COL_FX_UNAVAILABLE       s1_rgb(17, 22, 26)
#define S1_COL_FX_BYPASS            s1_rgb(220, 160, 65)
#define S1_COL_EQ_FLAT              s1_rgb(86, 106, 116)
#define S1_COL_TUNER_BG             s1_rgb(20, 32, 38)

/* Shared status bar (existing approved HOME icon shades) */
#define S1_COL_HEADER               s1_rgb(12, 24, 28)
#define S1_COL_HEADER_BORDER        s1_rgb(28, 66, 66)
#define S1_COL_ICON_OFF             s1_rgb(72, 86, 94)
#define S1_COL_ICON_GREEN           s1_rgb(64, 245, 140)
#define S1_COL_ICON_CYAN            s1_rgb(64, 225, 255)
#define S1_COL_ICON_BLUE            s1_rgb(82, 150, 255)
#define S1_COL_ICON_RED             s1_rgb(255, 72, 72)
#define S1_COL_TEXT_ON_BRIGHT       s1_rgb(10, 14, 16)
#define S1_COL_SELECT_BG            s1_rgb(22, 62, 58)
#define S1_COL_ICON_WIFI_SPARK      s1_rgb(255, 240, 180)
#define S1_COL_ICON_WIFI_ALERT      s1_rgb(255, 220, 120)
#define S1_COL_BATTERY_CHARGE       s1_rgb(135, 225, 250)
#define S1_COL_BATTERY_FRAME        s1_rgb(185, 205, 212)
#define S1_COL_HEADER_DIVIDER       s1_rgb(52, 70, 76)
#define S1_COL_CHANNEL_COUNT_ON     s1_rgb(18, 52, 46)
#define S1_COL_CHANNEL_COUNT_OFF    s1_rgb(20, 28, 32)

/* Additional semantic states */
#define S1_COL_LAYER_BG             s1_rgb(46, 26, 72)
#define S1_COL_WARNING_BG           s1_rgb(56, 42, 16)
#define S1_COL_ERROR_BG             s1_rgb(76, 30, 30)
#define S1_COL_KEY_WHITE            s1_rgb(168, 186, 190)
#define S1_COL_FAULT_BG             s1_rgb(128, 0, 0)

/* Meter gradient endpoints and boot-logo artwork in RGB888.
 * These are interpolated before RGB565 quantization. */
#define S1_METER_GREEN_RGB   0x28E878u
#define S1_METER_YELLOW_RGB  0xFFE030u
#define S1_METER_RED_RGB     0xFF3838u
#define S1_BOOT_BLACK_RGB    0x000000u
#define S1_BOOT_TOP_RGB      0xFFB400u
#define S1_BOOT_BOTTOM_RGB   0x7800FFu
#define S1_BOOT_STRIPE_RGB   0x7A02FCu

#define S1_RGB_R(rgb) (((rgb) >> 16) & 0xFFu)
#define S1_RGB_G(rgb) (((rgb) >>  8) & 0xFFu)
#define S1_RGB_B(rgb) ( (rgb)        & 0xFFu)
#define S1_COL_BOOT_BLACK s1_rgb(S1_RGB_R(S1_BOOT_BLACK_RGB), S1_RGB_G(S1_BOOT_BLACK_RGB), S1_RGB_B(S1_BOOT_BLACK_RGB))

/* Interpolate RGB888 channels before converting to the display format.
 * Signed arithmetic supports either direction while preserving the original
 * meter/boot rounding (truncation toward zero). Span must be positive. */
static inline uint8_t s1_palette_lerp(int start, int end, int progress, int span) {
    return (uint8_t)(start + ((end - start) * progress) / span);
}

#endif /* S1_PALETTE_H */
