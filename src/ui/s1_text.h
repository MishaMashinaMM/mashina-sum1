/* SPDX-License-Identifier: MPL-2.0
 * SUM-1 minimal 240x240 RGB565 framebuffer drawing (5x7 font from VizardFM gfx.c). */
#ifndef S1_TEXT_H
#define S1_TEXT_H

#include <stdint.h>

#define S1_FB_W 240
#define S1_FB_H 240

static inline uint16_t s1_rgb(uint8_t r, uint8_t g, uint8_t b) {
    return (uint16_t)(((r & 0xF8u) << 8) | ((g & 0xFCu) << 3) | (b >> 3));
}

void s1_fill(uint16_t *fb, int x, int y, int w, int h, uint16_t c);
void s1_rect(uint16_t *fb, int x, int y, int w, int h, uint16_t c);
void s1_text(uint16_t *fb, int x, int y, const char *s, uint16_t c, int scale);
void s1_icon_2x(uint16_t *fb, int ox, int oy, const uint8_t *rows, int w, int h, uint16_t col);
/* Horizontal level bar: value 0..32767 into a w-pixel bar */
void s1_bar(uint16_t *fb, int x, int y, int w, int h, uint16_t value, uint16_t on, uint16_t off);
/* Segmented studio audio meter (green -> amber -> red) for value 0..32767 */
void s1_meter(uint16_t *fb, int x, int y, int w, int h, uint16_t value, uint16_t bg);

#endif /* S1_TEXT_H */
