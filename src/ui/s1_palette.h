/* SPDX-License-Identifier: MPL-2.0
 * MASHINA SUM-1 display palette. True-black surfaces for the FM-1 LCD.
 * Use semantic roles in renderers; do not introduce local RGB literals.
 * All large surfaces are RGB565 zero; only small status accents use color. */
#ifndef S1_PALETTE_H
#define S1_PALETTE_H

#include "s1_text.h"

/* Core screen colors. On the physical LCD even low blue/green RGB values
 * appeared brightly tinted. Use genuine black, not near-black, for all
 * broad surfaces. Neutral grays are reserved for tracks and disabled states. */
#define S1_COL_BG                   s1_rgb(0, 0, 0)
#define S1_COL_PANEL                S1_COL_BG
#define S1_COL_PANEL_OFF            S1_COL_BG
#define S1_COL_BORDER               s1_rgb(36, 96, 94)
#define S1_COL_BORDER_OFF           s1_rgb(24, 24, 24)
#define S1_COL_TEXT                 S1_COL_WHITE
#define S1_COL_TEXT_DIM             s1_rgb(112, 112, 112)
#define S1_COL_TEXT_DISABLED        s1_rgb(72, 72, 72)
#define S1_COL_TEAL                 s1_rgb(40, 220, 175)
#define S1_COL_AMBER                s1_rgb(255, 184, 77)
#define S1_COL_CYAN                 s1_rgb(80, 210, 255)
#define S1_COL_RED                  s1_rgb(255, 76, 76)
#define S1_COL_VIOLET               s1_rgb(210, 120, 255)
#define S1_COL_WHITE                s1_rgb(255, 255, 255)

/* HOME panels, FX and meter states */
#define S1_COL_PARAM_PANEL          S1_COL_BG
#define S1_COL_METER_BG             s1_rgb(16, 16, 16)
#define S1_COL_PEAK_HOLD            s1_rgb(245, 250, 248)
#define S1_COL_FX_OFF               s1_rgb(48, 48, 48)
#define S1_COL_FX_UNAVAILABLE       s1_rgb(8, 8, 8)
#define S1_COL_FX_BYPASS            s1_rgb(220, 160, 65)
#define S1_COL_EQ_FLAT              s1_rgb(96, 96, 96)
#define S1_COL_TUNER_BG             S1_COL_METER_BG

/* Shared status bar (retain the bright connectivity and warning colors) */
#define S1_COL_HEADER               S1_COL_BG
#define S1_COL_HEADER_BORDER        s1_rgb(48, 48, 48)
#define S1_COL_ICON_OFF             s1_rgb(80, 80, 80)
#define S1_COL_ICON_GREEN           s1_rgb(64, 245, 140)
#define S1_COL_ICON_CYAN            s1_rgb(64, 225, 255)
#define S1_COL_ICON_BLUE            s1_rgb(82, 150, 255)
#define S1_COL_ICON_RED             s1_rgb(255, 72, 72)
#define S1_COL_TEXT_ON_BRIGHT       S1_COL_BG
#define S1_COL_SELECT_BG            s1_rgb(32, 32, 32)
#define S1_COL_ICON_WIFI_SPARK      s1_rgb(255, 240, 180)
#define S1_COL_ICON_WIFI_ALERT      s1_rgb(255, 220, 120)
#define S1_COL_BATTERY_CHARGE       s1_rgb(135, 225, 250)
#define S1_COL_BATTERY_FRAME        s1_rgb(192, 192, 192)
#define S1_COL_HEADER_DIVIDER       s1_rgb(48, 48, 48)
#define S1_COL_CHANNEL_COUNT_ON     s1_rgb(24, 24, 24)
#define S1_COL_CHANNEL_COUNT_OFF    S1_COL_BG

/* Additional semantic states */
#define S1_COL_LAYER_BG             s1_rgb(46, 26, 72)
#define S1_COL_WARNING_BG           s1_rgb(56, 42, 16)
#define S1_COL_ERROR_BG             s1_rgb(76, 30, 30)
#define S1_COL_KEY_WHITE            s1_rgb(184, 184, 184)
#define S1_COL_FAULT_BG             s1_rgb(128, 0, 0)

/* Meter gradient endpoints and boot-logo artwork in RGB888.
 * These are interpolated before RGB565 quantization. */
#define S1_METER_GREEN_RGB   0x28E878u
#define S1_METER_YELLOW_RGB  0xFFE030u
#define S1_METER_RED_RGB     0xFF3838u
/* Effect-amount colors: preserve the original active green, with the same
 * yellow and red endpoints as the meter palette. */
#define S1_FX_AMOUNT_LOW_RGB  0x40F568u
#define S1_FX_AMOUNT_MID_RGB  S1_METER_YELLOW_RGB
#define S1_FX_AMOUNT_HIGH_RGB S1_METER_RED_RGB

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

/* Calculate a color from the actual K1/MIDI amount, not the audio level.
 * The native range is 0..255: CC 1 -> 2, CC 64 -> 128, CC 127 -> 255.
 * A tiny native amount of 1 is the same green as CC 1. Zero stays OFF.
 * Interpolate in RGB888 before quantizing to the physical RGB565 display. */
static inline uint16_t s1_palette_lerp_rgb(uint32_t from, uint32_t to,
                                          int progress, int span) {
    return s1_rgb(s1_palette_lerp(S1_RGB_R(from), S1_RGB_R(to), progress, span),
                  s1_palette_lerp(S1_RGB_G(from), S1_RGB_G(to), progress, span),
                  s1_palette_lerp(S1_RGB_B(from), S1_RGB_B(to), progress, span));
}

static inline uint16_t s1_palette_fx_amount(uint8_t amount) {
    if (!amount) return S1_COL_FX_OFF;
    if (amount <= 128u)
        return s1_palette_lerp_rgb(S1_FX_AMOUNT_LOW_RGB, S1_FX_AMOUNT_MID_RGB,
                                   amount <= 2u ? 0 : (int)amount - 2, 126);
    return s1_palette_lerp_rgb(S1_FX_AMOUNT_MID_RGB, S1_FX_AMOUNT_HIGH_RGB,
                               (int)amount - 128, 127);
}

#endif /* S1_PALETTE_H */
