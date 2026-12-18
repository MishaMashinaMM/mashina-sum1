/* SPDX-License-Identifier: MPL-2.0 */
#include "s1_splash.h"
#include "s1_text.h"
#include "s1_palette.h"
#include "s1_splash_glyphs.inc"

#define SPLASH_LOGO_Y         98
#define SPLASH_LOGO_H         45

#define SPLASH_CHAR_STAGGER   185u
#define SPLASH_CHAR_DUR       280u
#define SPLASH_STRIPE_START   900u
#define SPLASH_STRIPE_DUR     650u
#define SPLASH_FADE_START     2000u

#define SPLASH_STRIPE_Y0      117
#define SPLASH_STRIPE_Y1      124
#define SPLASH_STRIPE_REST_X  186
#define SPLASH_STRIPE_REST_W  44
#define SPLASH_STRIPE_END_X   (SPLASH_STRIPE_REST_X + SPLASH_STRIPE_REST_W)

typedef struct {
    int            x;
    int            w;
    int            stride;
    const uint8_t *data;
} s1_splash_glyph_t;

static const s1_splash_glyph_t k_glyphs[4] = {
    { SPLASH_G_S_X, SPLASH_G_S_W, SPLASH_G_S_STRIDE, k_glyph_S_4bpp },
    { SPLASH_G_U_X, SPLASH_G_U_W, SPLASH_G_U_STRIDE, k_glyph_U_4bpp },
    { SPLASH_G_M_X, SPLASH_G_M_W, SPLASH_G_M_STRIDE, k_glyph_M_4bpp },
    { SPLASH_G_1_X, SPLASH_G_1_W, SPLASH_G_1_STRIDE, k_glyph_1_4bpp },
};

/* Pure integer cubic ease-out: u in 0..256 -> 0..256 */
static uint32_t splash_ease_out(uint32_t u) {
    if (u >= 256u) return 256u;
    uint32_t inv = 256u - u;
    return 256u - ((inv * inv * inv) >> 16);
}

/* Sample 4bpp pixel alpha (0..15) at (sx, row) */
static inline uint8_t glyph_alpha4(const s1_splash_glyph_t *g, int sx, int row) {
    uint8_t byte = g->data[row * g->stride + (sx >> 1)];
    return (sx & 1) ? (uint8_t)(byte & 0x0Fu) : (uint8_t)(byte >> 4);
}

/* Blend an RGB888 color (with 8-bit alpha a in 0..255) over an existing RGB565 pixel */
static inline uint16_t blend_rgb565(uint16_t dst, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (a == 0u) return dst;
    if (a == 255u) return s1_rgb(r, g, b);
    uint32_t dr = ((dst >> 11) & 0x1Fu) * 255u / 31u;
    uint32_t dg = ((dst >> 5)  & 0x3Fu) * 255u / 63u;
    uint32_t db = ( dst        & 0x1Fu) * 255u / 31u;
    uint32_t inv = 255u - a;
    uint8_t or_ = (uint8_t)((dr * inv + (uint32_t)r * a) / 255u);
    uint8_t og  = (uint8_t)((dg * inv + (uint32_t)g * a) / 255u);
    uint8_t ob  = (uint8_t)((db * inv + (uint32_t)b * a) / 255u);
    return s1_rgb(or_, og, ob);
}

static void render_glyph(uint16_t *fb, const s1_splash_glyph_t *g, uint32_t local_ms,
                         bool cut_stripe, int cut_head_x, uint8_t master_a) {
    uint32_t u = (local_ms >= SPLASH_CHAR_DUR) ? 256u : ((local_ms * 256u) / SPLASH_CHAR_DUR);
    uint32_t p = splash_ease_out(u);
    int cur_w = (int)(((uint32_t)g->w * p) >> 8);
    if (cur_w <= 0) return;

    int cx = g->x + (g->w / 2);
    int start_x = cx - (cur_w / 2);

    for (int row = 0; row < SPLASH_LOGO_H; row++) {
        int py = SPLASH_LOGO_Y + row;
        bool in_cut_y = cut_stripe && (py >= SPLASH_STRIPE_Y0 && py < SPLASH_STRIPE_Y1);

        /* Original logo's RGB888 gradient, before applying overall fade. */
        uint8_t gr = s1_palette_lerp(S1_RGB_R(S1_BOOT_TOP_RGB), S1_RGB_R(S1_BOOT_BOTTOM_RGB), row, SPLASH_LOGO_H - 1);
        uint8_t gg = s1_palette_lerp(S1_RGB_G(S1_BOOT_TOP_RGB), S1_RGB_G(S1_BOOT_BOTTOM_RGB), row, SPLASH_LOGO_H - 1);
        uint8_t gb = s1_palette_lerp(S1_RGB_B(S1_BOOT_TOP_RGB), S1_RGB_B(S1_BOOT_BOTTOM_RGB), row, SPLASH_LOGO_H - 1);
        if (master_a < 255u) {
            gr = (uint8_t)(((uint32_t)gr * master_a) / 255u);
            gg = (uint8_t)(((uint32_t)gg * master_a) / 255u);
            gb = (uint8_t)(((uint32_t)gb * master_a) / 255u);
        }

        uint16_t *dst_row = &fb[py * S1_FB_W];
        for (int dx = 0; dx < cur_w; dx++) {
            int px = start_x + dx;
            if ((unsigned)px >= S1_FB_W) continue;
            if (in_cut_y && px < cut_head_x) continue;

            int sx = (cur_w == g->w) ? dx : ((dx * g->w) / cur_w);
            uint8_t a4 = glyph_alpha4(g, sx, row);
            if (a4 == 0u) continue;
            uint8_t a8 = (uint8_t)(a4 * 17u);
            dst_row[px] = blend_rgb565(dst_row[px], gr, gg, gb, a8);
        }
    }
}

static void apply_one_halo(uint16_t *fb) {
    for (int row = 0; row < SPLASH_LOGO_H; row++) {
        int py = SPLASH_LOGO_Y + row;
        if (py < SPLASH_STRIPE_Y0 || py >= SPLASH_STRIPE_Y1) continue;
        uint16_t *dst_row = &fb[py * S1_FB_W];
        const uint8_t *src = &k_halo_1_4bpp[row * SPLASH_HALO_STRIDE];
        for (int x = 0; x < SPLASH_HALO_W; x++) {
            int px = SPLASH_HALO_X + x;
            if ((unsigned)px >= S1_FB_W) continue;
            uint8_t byte = src[x >> 1];
            uint8_t ha4 = (x & 1) ? (uint8_t)(byte & 0x0Fu) : (uint8_t)(byte >> 4);
            if (ha4 == 0u) continue;
            if (ha4 == 15u) {
                dst_row[px] = S1_COL_BOOT_BLACK;
            } else {
                uint8_t ha8 = (uint8_t)(ha4 * 17u);
                dst_row[px] = blend_rgb565(dst_row[px], S1_RGB_R(S1_BOOT_BLACK_RGB), S1_RGB_G(S1_BOOT_BLACK_RGB), S1_RGB_B(S1_BOOT_BLACK_RGB), ha8);
            }
        }
    }
}

bool s1_splash_render(uint16_t *fb, uint32_t elapsed_ms) {
    if (!fb) return false;
    if (elapsed_ms >= S1_SPLASH_DURATION_MS) return false;

    /* Pure black background */
    for (int i = 0; i < S1_FB_W * S1_FB_H; i++) {
        fb[i] = S1_COL_BOOT_BLACK;
    }

    uint8_t master_a = 255u;
    if (elapsed_ms > SPLASH_FADE_START) {
        uint32_t rem  = S1_SPLASH_DURATION_MS - elapsed_ms;
        uint32_t span = S1_SPLASH_DURATION_MS - SPLASH_FADE_START;
        master_a = (uint8_t)((rem * 255u) / span);
    }

    bool stripe_active = (elapsed_ms >= SPLASH_STRIPE_START);
    int head_x = 0;
    int tail_x = 0;
    if (stripe_active) {
        uint32_t slocal = elapsed_ms - SPLASH_STRIPE_START;
        uint32_t su = (slocal >= SPLASH_STRIPE_DUR) ? 256u : ((slocal * 256u) / SPLASH_STRIPE_DUR);
        uint32_t sp = splash_ease_out(su);
        head_x = (int)(((uint32_t)SPLASH_STRIPE_END_X * sp) >> 8);
        uint32_t inv = 256u - su;
        uint32_t vel = (inv * inv) >> 8;
        int extra_w = (int)((22u * vel) >> 8);
        tail_x = head_x - (SPLASH_STRIPE_REST_W + extra_w);
    }

    /* 1. Render S, U, M (carving the black stripe wake as the purple bar passes) */
    for (uint32_t i = 0; i < 3u; i++) {
        uint32_t start = i * SPLASH_CHAR_STAGGER;
        if (elapsed_ms < start) continue;
        render_glyph(fb, &k_glyphs[i], elapsed_ms - start, stripe_active, head_x, master_a);
    }

    /* 2. Render purple stripe traveling over SUM and settling behind 1 */
    if (stripe_active && head_x > 0) {
        int x0 = (tail_x < 0) ? 0 : tail_x;
        int x1 = (head_x > S1_FB_W) ? S1_FB_W : head_x;
        if (x1 > x0) {
            uint8_t pr = (uint8_t)((S1_RGB_R(S1_BOOT_STRIPE_RGB) * (uint32_t)master_a) / 255u);
            uint8_t pg = (uint8_t)((S1_RGB_G(S1_BOOT_STRIPE_RGB) * (uint32_t)master_a) / 255u);
            uint8_t pb = (uint8_t)((S1_RGB_B(S1_BOOT_STRIPE_RGB) * (uint32_t)master_a) / 255u);
            uint16_t pcol = s1_rgb(pr, pg, pb);
            s1_fill(fb, x0, SPLASH_STRIPE_Y0, x1 - x0, SPLASH_STRIPE_Y1 - SPLASH_STRIPE_Y0, pcol);
        }
    }

    /* 3. Render 1's knockout halo (when stripe active) and the 1 glyph on top */
    {
        uint32_t start1 = 3u * SPLASH_CHAR_STAGGER;
        if (elapsed_ms >= start1) {
            if (stripe_active) {
                apply_one_halo(fb);
            }
            render_glyph(fb, &k_glyphs[3], elapsed_ms - start1, false, 0, master_a);
        }
    }

    return true;
}
