/* SPDX-License-Identifier: MPL-2.0
 * SUM-1 animated 240x240 RGB565 boot splash for the M-VAVE FM-1. */
#ifndef S1_SPLASH_H
#define S1_SPLASH_H

#include <stdint.h>
#include <stdbool.h>

#define S1_SPLASH_DURATION_MS 2200u

/* Render one frame of the 240x240 SUM-1 boot splash at elapsed_ms.
 * Returns true while the animation is active, false once elapsed_ms >= S1_SPLASH_DURATION_MS. */
bool s1_splash_render(uint16_t *fb, uint32_t elapsed_ms);

#endif /* S1_SPLASH_H */
