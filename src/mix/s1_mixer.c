/* SPDX-License-Identifier: MPL-2.0 */
#include "s1_mixer.h"
#include <stdio.h>
#include <string.h>

_Static_assert(sizeof(s1_mixer_t) < 92000u, "s1_mixer_t must fit FM-1 SRAM budget");

S1_INL int32_t clamp32(int32_t v, int32_t lo, int32_t hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

S1_INL uint16_t abs16(int32_t v) {
    if (v < 0) v = -v;
    return (uint16_t)(v > 32767 ? 32767 : v);
}

/* 65-entry quarter-wave sine table in Q15 (0 .. pi/2 inclusive) */
static const uint16_t k_sin_q15[65] = {
        0,   804,  1608,  2410,  3212,  4011,  4808,  5602,
     6393,  7179,  7962,  8739,  9512, 10278, 11039, 11793,
    12539, 13279, 14010, 14732, 15446, 16151, 16846, 17530,
    18204, 18868, 19519, 20159, 20787, 21403, 22005, 22594,
    23170, 23731, 24279, 24811, 25329, 25832, 26319, 26790,
    27245, 27683, 28105, 28510, 28898, 29268, 29621, 29956,
    30273, 30571, 30852, 31113, 31356, 31580, 31785, 31971,
    32137, 32285, 32412, 32521, 32609, 32678, 32728, 32757,
    32767
};

S1_INL int32_t sin_q15(uint32_t ph32) {
    uint32_t q   = ph32 >> 30;
    uint32_t idx = (ph32 >> 24) & 63u;
    uint32_t fr  = (ph32 >> 16) & 255u;
    int32_t  s;
    if ((q & 1u) == 0u) {
        int32_t a = k_sin_q15[idx];
        int32_t b = k_sin_q15[idx + 1u];
        s = a + (((b - a) * (int32_t)fr) >> 8);
    } else {
        uint32_t r = 64u - idx;
        int32_t a = k_sin_q15[r];
        int32_t b = k_sin_q15[r - 1u];
        s = a + (((b - a) * (int32_t)fr) >> 8);
    }
    return (q >= 2u) ? -s : s;
}

S1_INL int32_t cos_q15(uint32_t ph32) {
    return sin_q15(ph32 + 0x40000000u);
}

/* Soft saturation curve on Q15 [-32768..32767] */
S1_INL int32_t soft_clip_q15(int32_t x) {
    if (x > 49152)  return 32767;
    if (x < -49152) return -32768;
    if (x <= 16384 && x >= -16384) return x;
    int32_t ax = (x < 0) ? -x : x;
    int32_t d  = ax - 16384;
    int32_t y  = 16384 + d - (int32_t)(((uint32_t)d * (uint32_t)d) >> 16);
    if (y > 32767) y = 32767;
    return (x < 0) ? -y : y;
}

/* Smooth soft limiter for final 24-bit Q23 DAC output [-8388608..+8388607] */
static const uint16_t k_recip_q15[33] = {
    32768u, 31775u, 30840u, 29959u, 29127u, 28340u, 27594u, 26887u,
    26214u, 25575u, 24966u, 24385u, 23831u, 23302u, 22795u, 22310u,
    21845u, 21399u, 20972u, 20560u, 20165u, 19784u, 19418u, 19065u,
    18725u, 18396u, 18079u, 17772u, 17476u, 17190u, 16913u, 16644u,
    16384u
};

/* Approximate (num * 32768) / den for 0 <= num <= den (den > 0) without division */
S1_INL uint32_t approx_div_q15(uint32_t num, uint32_t den) {
    if (den == 0u || num >= den) return 32768u;
    uint32_t msb = 0u;
    uint32_t t = den;
    if (t >= (1u << 16)) { t >>= 16; msb += 16u; }
    if (t >= (1u << 8))  { t >>= 8;  msb += 8u;  }
    if (t >= (1u << 4))  { t >>= 4;  msb += 4u;  }
    if (t >= (1u << 2))  { t >>= 2;  msb += 2u;  }
    if (t >= (1u << 1))  { msb += 1u; }
    uint32_t norm = (msb >= 10u) ? (den >> (msb - 10u)) : (den << (10u - msb));
    uint32_t frac = norm - 1024u;
    uint32_t idx  = frac >> 5;
    uint32_t sub  = frac & 31u;
    uint32_t r0   = k_recip_q15[idx];
    uint32_t r1   = k_recip_q15[idx + 1u];
    uint32_t r    = r0 - (((r0 - r1) * sub) >> 5);
    if (msb > 16u) {
        num >>= (msb - 16u);
        msb = 16u;
    }
    uint32_t res = (num * r) >> msb;
    return (res > 32768u) ? 32768u : res;
}

S1_INL int32_t soft_clip_q23(int32_t x, uint8_t *clipped) {
    const int32_t knee = 6291456;
    const int32_t lim  = 8388607;
    int32_t ax = (x < 0) ? -x : x;
    if (ax <= knee) return x;
    if (clipped) *clipped = 1u;
    if (ax >= 24000000) return (x < 0) ? -lim : lim;
    uint32_t num  = (uint32_t)(ax - knee);
    uint32_t den  = num + 2097152u;
    uint32_t frac = approx_div_q15(num >> 9, den >> 9);
    int32_t  y    = knee + (int32_t)(frac << 6);
    if (y > lim) y = lim;
    return (x < 0) ? -y : y;
}

/* Quadratic gain taper: level 0..255 -> Q15 gain (200 ~= 1.0 unity, 255 ~= +4.2 dB) */
S1_INL int32_t level_to_gain_q15(uint8_t lvl) {
    uint32_t sq = (uint32_t)lvl * (uint32_t)lvl;
    return (int32_t)((sq * 819u) >> 10);
}

/* 2nd-order all-pass step: y[n] = a*(x[n] - y[n-2]) + x[n-2] (a in Q15) */
S1_INL int32_t ap2_step(s1_ap2_t *s, int32_t x, int32_t a_q15) {
    int32_t d = clamp32(x - s->y2, -65535, 65535);
    int32_t y = (((a_q15 >> 1) * d) >> 14) + s->x2;
    s->x2 = s->x1;
    s->x1 = x;
    s->y2 = s->y1;
    s->y1 = y;
    return y;
}

#define S1_BLOCK_FRAMES 64u

typedef struct {
    uint8_t p[S1_FX_PARAMS];
} s1_fx_snap_t;

typedef struct {
    uint8_t  in_mode;
    uint8_t  phase_inv;
    uint8_t  lc_a;
    int32_t  pre_gain_q12;
} s1_ch_in_snap_t;

typedef struct {
    int32_t  g_lo;
    int32_t  g_mid;
    int32_t  g_hi;
    int32_t  f_q14;
} s1_eq_snap_t;

static const uint16_t k_db_q12[31] = {
     1029u,  1154u,  1295u,  1453u,  1631u,  1830u,  2053u,  2303u,
     2584u,  2900u,  3254u,  3651u,  4096u,  4596u,  5157u,  5786u,
     6492u,  7284u,  8173u,  9170u, 10289u, 11544u, 12953u, 14533u,
    16306u, 18296u, 20529u, 23033u, 25844u, 28997u, 32536u
};

static const uint16_t k_eq_mid_f_q14[16] = {
     584u,  703u,  845u, 1016u, 1223u, 1470u, 1768u, 2126u,
    2556u, 3073u, 3692u, 4436u, 5323u, 6385u, 7649u, 9155u
};

S1_INL void eq_snap_from_cfg(const s1_eq_cfg_t *cfg, s1_eq_snap_t *out) {
    int32_t lo = clamp32((int32_t)cfg->low_db, -12, 12);
    int32_t md = clamp32((int32_t)cfg->mid_db, -12, 12);
    int32_t hi = clamp32((int32_t)cfg->hi_db,  -12, 12);
    out->g_lo  = (int32_t)k_db_q12[lo + 12] - 4096;
    out->g_mid = (int32_t)k_db_q12[md + 12] - 4096;
    out->g_hi  = (int32_t)k_db_q12[hi + 12] - 4096;
    out->f_q14 = (int32_t)k_eq_mid_f_q14[cfg->mid_frq >> 4];
}

/* 3-band shelving + SVF mid EQ (zero-cost bypass when flat) */
static S1_RAMFN void apply_eq_block(const s1_eq_snap_t *eq, s1_eq_state_t *st,
                                    int32_t *bl, int32_t *br, uint32_t n) {
    if (eq->g_lo == 0 && eq->g_mid == 0 && eq->g_hi == 0) return;
    int32_t g_lo  = eq->g_lo;
    int32_t g_mid = eq->g_mid;
    int32_t g_hi  = eq->g_hi;
    int32_t f_q14 = eq->f_q14;
    for (uint32_t i = 0u; i < n; i++) {
        int32_t xl = bl[i], xr = br[i];
        st->lo_l += ((xl - st->lo_l) * 6) >> 8;
        st->lo_r += ((xr - st->lo_r) * 6) >> 8;
        st->hi_l += ((xl - st->hi_l) * 100) >> 8;
        st->hi_r += ((xr - st->hi_r) * 100) >> 8;
        int32_t hil = xl - st->hi_l;
        int32_t hir = xr - st->hi_r;
        int32_t hpl = xl - st->mlp_l - st->mbp_l;
        int32_t hpr = xr - st->mlp_r - st->mbp_r;
        st->mbp_l = clamp32(st->mbp_l + ((hpl * f_q14) >> 14), -65535, 65535);
        st->mbp_r = clamp32(st->mbp_r + ((hpr * f_q14) >> 14), -65535, 65535);
        st->mlp_l = clamp32(st->mlp_l + ((st->mbp_l * f_q14) >> 14), -65535, 65535);
        st->mlp_r = clamp32(st->mlp_r + ((st->mbp_r * f_q14) >> 14), -65535, 65535);
        int32_t dl = (st->lo_l * g_lo + st->mbp_l * g_mid + hil * g_hi) >> 12;
        int32_t dr = (st->lo_r * g_lo + st->mbp_r * g_mid + hir * g_hi) >> 12;
        bl[i] = clamp32(xl + dl, -65535, 65535);
        br[i] = clamp32(xr + dr, -65535, 65535);
    }
}

/* Per-channel Anti-Feedback stage (block-wise in .ram_text) */
static S1_RAMFN void apply_afb_block(const s1_fx_snap_t *cfg, s1_afb_state_t *st,
                                     int32_t *bl, int32_t *br, uint32_t n) {
    uint8_t amt = cfg->p[0];
    if (amt == 0u || n == 0u) return;

    uint8_t  gat_p   = cfg->p[1];
    uint8_t  shf_p   = cfg->p[2];
    uint8_t  hpf_p   = cfg->p[3];
    int32_t  hpf_a   = (hpf_p > 0u) ? (2 + ((int32_t)hpf_p >> 4)) : 0;
    int32_t  thresh  = (int32_t)gat_p * 16;
    uint32_t shf_inc = (uint32_t)shf_p * 4583u;
    int32_t  w       = (int32_t)amt;
    int32_t  d       = 255 - w;

    for (uint32_t i = 0u; i < n; i++) {
        int32_t l = bl[i], r = br[i];
        int32_t dry_l = l, dry_r = r;

        if (hpf_p > 0u) {
            st->hpf_l += ((l - st->hpf_l) * hpf_a) >> 8;
            st->hpf_r += ((r - st->hpf_r) * hpf_a) >> 8;
            l -= st->hpf_l;
            r -= st->hpf_r;
        }

        if (gat_p > 0u) {
            int32_t pk = (l < 0 ? -l : l);
            int32_t pr_abs = (r < 0 ? -r : r);
            if (pr_abs > pk) pk = pr_abs;
            if (pk > st->env) {
                st->env += (pk - st->env) >> 4;
            } else {
                st->env += (pk - st->env) >> 10;
            }
            int32_t tgt = (st->env >= thresh) ? 32768 : 512;
            if (tgt > st->gate_gain) {
                st->gate_gain += (tgt - st->gate_gain) >> 5;
            } else {
                st->gate_gain += (tgt - st->gate_gain) >> 9;
            }
            l = (l * st->gate_gain) >> 15;
            r = (r * st->gate_gain) >> 15;
        }

        if (shf_p > 0u) {
            int32_t mono = (l + r) >> 1;
            int32_t qa = ap2_step(&st->a2, ap2_step(&st->a1, mono, 5300), 24020);
            int32_t i_sig = st->a_dly;
            st->a_dly = qa;
            int32_t q_sig = ap2_step(&st->b2, ap2_step(&st->b1, mono, 15709), 28712);

            st->osc_phase += shf_inc;
            int32_t cs = cos_q15(st->osc_phase);
            int32_t sn = sin_q15(st->osc_phase);
            int32_t shifted = ((i_sig * cs) - (q_sig * sn)) >> 15;
            int32_t side = (l - r) >> 2;
            l = clamp32(shifted + side, -32768, 32767);
            r = clamp32(shifted - side, -32768, 32767);
        }

        if (amt < 255u) {
            l = (dry_l * d + l * w) >> 8;
            r = (dry_r * d + r * w) >> 8;
        }
        bl[i] = l;
        br[i] = r;
    }
}

/* Apply active stackable FX stages one stage per block (tight I-cache, hoisted coefficients) */
static S1_RAMFN void apply_stack_fx_block(const s1_fx_snap_t fx[S1_FX_COUNT], uint16_t mask,
                                          s1_dsp_state_t *st, int32_t *bl, int32_t *br,
                                          uint32_t n, uint32_t bp_start, uint32_t beat_step,
                                          int32_t *echo_blk) {
    if (n == 0u) return;

    for (uint32_t i = 0u; i < n; i++) {
        bl[i] = clamp32(bl[i], -65535, 65535);
        br[i] = clamp32(br[i], -65535, 65535);
    }

    /* 1. LPF (AMT=cutoff sweep, RES=slope/feedback, DRV=warmth, MIX=wet/dry) */
    if (mask & S1_FX_BIT(S1_FX_LPF)) {
        uint8_t amt = fx[S1_FX_LPF].p[0];
        uint8_t res = fx[S1_FX_LPF].p[1];
        uint8_t drv = fx[S1_FX_LPF].p[2];
        uint8_t mix = fx[S1_FX_LPF].p[3];
        int32_t a   = 240 - (((int32_t)amt * 233) >> 8);
        if (a < 6) a = 6;
        int32_t g   = 256 + (int32_t)drv * 2;
        int32_t fb  = ((int32_t)res * 96) >> 8;
        int32_t dw  = 255 - (int32_t)mix;
        for (uint32_t i = 0u; i < n; i++) {
            int32_t l = bl[i], r = br[i];
            int32_t in_l = l, in_r = r;
            if (drv > 0u) {
                in_l = soft_clip_q15((in_l * g) >> 8);
                in_r = soft_clip_q15((in_r * g) >> 8);
            }
            int32_t dl = clamp32(in_l - (((st->lp2_l - st->lp1_l) * fb) >> 8), -40000, 40000);
            int32_t dr = clamp32(in_r - (((st->lp2_r - st->lp1_r) * fb) >> 8), -40000, 40000);
            st->lp1_l += ((dl - st->lp1_l) * a) >> 8;
            st->lp1_r += ((dr - st->lp1_r) * a) >> 8;
            st->lp2_l += ((st->lp1_l - st->lp2_l) * a) >> 8;
            st->lp2_r += ((st->lp1_r - st->lp2_r) * a) >> 8;
            int32_t wl = (res > 64u) ? st->lp2_l : st->lp1_l;
            int32_t wr = (res > 64u) ? st->lp2_r : st->lp1_r;
            bl[i] = (l * dw + wl * (int32_t)mix) >> 8;
            br[i] = (r * dw + wr * (int32_t)mix) >> 8;
        }
    } else {
        st->lp1_l = st->lp2_l = bl[n - 1u];
        st->lp1_r = st->lp2_r = br[n - 1u];
    }

    /* 2. HPF (AMT=cutoff sweep, SLP=2-pole steepness, AIR=high boost, MIX=wet/dry) */
    if (mask & S1_FX_BIT(S1_FX_HPF)) {
        uint8_t amt   = fx[S1_FX_HPF].p[0];
        uint8_t slp   = fx[S1_FX_HPF].p[1];
        uint8_t air   = fx[S1_FX_HPF].p[2];
        uint8_t mix   = fx[S1_FX_HPF].p[3];
        int32_t a     = 4 + (((int32_t)amt * 191) >> 8);
        int32_t slp_d = 255 - (int32_t)slp;
        int32_t dw    = 255 - (int32_t)mix;
        for (uint32_t i = 0u; i < n; i++) {
            int32_t l = bl[i], r = br[i];
            st->hp1_l += ((l - st->hp1_l) * a) >> 8;
            st->hp1_r += ((r - st->hp1_r) * a) >> 8;
            int32_t wl = l - st->hp1_l;
            int32_t wr = r - st->hp1_r;
            if (slp > 64u) {
                st->hp2_l += ((wl - st->hp2_l) * a) >> 8;
                st->hp2_r += ((wr - st->hp2_r) * a) >> 8;
                int32_t wl2 = wl - st->hp2_l;
                int32_t wr2 = wr - st->hp2_r;
                wl = (wl * slp_d + wl2 * (int32_t)slp) >> 8;
                wr = (wr * slp_d + wr2 * (int32_t)slp) >> 8;
            }
            if (air > 0u) {
                wl += (wl * (int32_t)air) >> 9;
                wr += (wr * (int32_t)air) >> 9;
            }
            bl[i] = (l * dw + wl * (int32_t)mix) >> 8;
            br[i] = (r * dw + wr * (int32_t)mix) >> 8;
        }
    } else {
        st->hp1_l = st->hp2_l = bl[n - 1u];
        st->hp1_r = st->hp2_r = br[n - 1u];
    }

    /* 3. CRUSH (AMT=mix, BIT=bitcrush depth, DEC=sample-rate decimation, TON=post-LPF) */
    if (mask & S1_FX_BIT(S1_FX_CRUSH)) {
        uint8_t amt    = fx[S1_FX_CRUSH].p[0];
        uint8_t bit    = fx[S1_FX_CRUSH].p[1];
        uint8_t dec    = fx[S1_FX_CRUSH].p[2];
        uint8_t ton    = fx[S1_FX_CRUSH].p[3];
        uint8_t hold_n = (uint8_t)(1u + (dec >> 4));
        uint8_t shift  = (uint8_t)(((uint32_t)bit * 13u) >> 8);
        if (shift > 12u) shift = 12u;
        int32_t qmask  = ~((1 << shift) - 1);
        int32_t ta     = 16 + (((int32_t)ton * 241) >> 8);
        int32_t dw     = 255 - (int32_t)amt;
        for (uint32_t i = 0u; i < n; i++) {
            int32_t l = bl[i], r = br[i];
            if (++st->hold_cnt >= hold_n) {
                st->hold_cnt = 0u;
                st->hold_l = (int16_t)(clamp32(l, -32768, 32767) & qmask);
                st->hold_r = (int16_t)(clamp32(r, -32768, 32767) & qmask);
            }
            int32_t wl = st->hold_l, wr = st->hold_r;
            st->crs_lp_l += ((wl - st->crs_lp_l) * ta) >> 8;
            st->crs_lp_r += ((wr - st->crs_lp_r) * ta) >> 8;
            bl[i] = (l * dw + st->crs_lp_l * (int32_t)amt) >> 8;
            br[i] = (r * dw + st->crs_lp_r * (int32_t)amt) >> 8;
        }
    }

    /* 4. DRIVE (AMT=gain, TON=post tone, ASY=asymmetric bias, MIX=wet/dry) */
    if (mask & S1_FX_BIT(S1_FX_DRIVE)) {
        uint8_t amt   = fx[S1_FX_DRIVE].p[0];
        uint8_t ton   = fx[S1_FX_DRIVE].p[1];
        uint8_t asy   = fx[S1_FX_DRIVE].p[2];
        uint8_t mix   = fx[S1_FX_DRIVE].p[3];
        int32_t g     = 256 + (int32_t)amt * 4;
        int32_t bias  = (int32_t)asy * 24;
        int32_t bias4 = bias >> 2;
        int32_t ta    = 24 + (((int32_t)ton * 233) >> 8);
        int32_t dw    = 255 - (int32_t)mix;
        for (uint32_t i = 0u; i < n; i++) {
            int32_t l = bl[i], r = br[i];
            int32_t wl = soft_clip_q15(((l * g) >> 8) + bias) - bias4;
            int32_t wr = soft_clip_q15(((r * g) >> 8) + bias) - bias4;
            st->drv_lp_l += ((wl - st->drv_lp_l) * ta) >> 8;
            st->drv_lp_r += ((wr - st->drv_lp_r) * ta) >> 8;
            bl[i] = (l * dw + st->drv_lp_l * (int32_t)mix) >> 8;
            br[i] = (r * dw + st->drv_lp_r * (int32_t)mix) >> 8;
        }
    }

    /* 5. GATE (BPM-synced rhythmic chop: AMT=depth, DIV=1/4..1/32, DTY=duty, SMH=smooth) */
    if (mask & S1_FX_BIT(S1_FX_GATE)) {
        uint8_t  amt        = fx[S1_FX_GATE].p[0];
        uint8_t  div        = fx[S1_FX_GATE].p[1] >> 6;
        uint8_t  dty        = fx[S1_FX_GATE].p[2];
        uint8_t  smh        = fx[S1_FX_GATE].p[3];
        uint32_t open_w     = 38u + (((uint32_t)dty * 180u) >> 8);
        int32_t  closed_lvl = (int32_t)(((uint32_t)(255u - amt) * 32896u) >> 8);
        int32_t  sh         = 3 + (smh >> 6);
        uint8_t  ph_sh      = (uint8_t)(16u - div);
        uint32_t bp         = bp_start;
        for (uint32_t i = 0u; i < n; i++) {
            bp += beat_step;
            uint32_t ph  = (bp >> ph_sh) & 255u;
            int32_t  tgt = (ph < open_w) ? 32768 : closed_lvl;
            st->gate_env += (tgt - st->gate_env) >> sh;
            int32_t ge = st->gate_env >> 1;
            bl[i] = (bl[i] * ge) >> 14;
            br[i] = (br[i] * ge) >> 14;
        }
    } else {
        st->gate_env = 32768;
    }

    /* 6. TREM (BPM auto-pan / tremolo: AMT=depth, DIV=1/2..1/16, PAN=spread, SHP=tri..sq) */
    if (mask & S1_FX_BIT(S1_FX_TREM)) {
        uint8_t  amt   = fx[S1_FX_TREM].p[0];
        uint8_t  div   = fx[S1_FX_TREM].p[1] >> 6;
        uint8_t  pan   = fx[S1_FX_TREM].p[2];
        uint8_t  shp   = fx[S1_FX_TREM].p[3];
        uint8_t  ph_sh = (uint8_t)(17u - div);
        int32_t  shp_d = 255 - (int32_t)shp;
        int32_t  pan_d = 255 - (int32_t)pan;
        uint32_t bp    = bp_start;
        for (uint32_t i = 0u; i < n; i++) {
            bp += beat_step;
            uint32_t ph = (bp >> ph_sh) & 255u;
            int32_t tri = (ph < 128u) ? (int32_t)(ph * 2u) : (int32_t)((255u - ph) * 2u);
            int32_t sq  = (ph < 128u) ? 255 : 0;
            int32_t mod_l = (tri * shp_d + sq * (int32_t)shp) >> 8;
            int32_t mod_r = (mod_l * pan_d + (255 - mod_l) * (int32_t)pan) >> 8;
            int32_t gl = 256 - (((255 - mod_l) * (int32_t)amt) >> 8);
            int32_t gr = 256 - (((255 - mod_r) * (int32_t)amt) >> 8);
            bl[i] = (bl[i] * gl) >> 8;
            br[i] = (br[i] * gr) >> 8;
        }
    }

    /* 7. MONO / WIDTH (AMT=mono collapse, BAS=bass mono, BAL=L/R balance, SID=width) */
    if (mask & S1_FX_BIT(S1_FX_MONO)) {
        uint8_t amt   = fx[S1_FX_MONO].p[0];
        uint8_t bas   = fx[S1_FX_MONO].p[1];
        uint8_t bal   = fx[S1_FX_MONO].p[2];
        int32_t a     = 6 + (bas >> 4);
        int32_t amt_d = 255 - (int32_t)amt;
        int32_t b     = (int32_t)bal - 128;
        int32_t bal_l = (b > 0) ? (128 - b) : 128;
        int32_t bal_r = (b < 0) ? (128 + b) : 128;
        for (uint32_t i = 0u; i < n; i++) {
            int32_t l = bl[i], r = br[i];
            int32_t mid = (l + r) >> 1;
            int32_t side = (l - r) >> 1;
            if (bas > 0u) {
                st->mono_lp_l += ((side - st->mono_lp_l) * a) >> 8;
                side -= st->mono_lp_l;
            }
            side = (side * amt_d) >> 8;
            l = mid + side;
            r = mid - side;
            if (b > 0)      l = (l * bal_l) >> 7;
            else if (b < 0) r = (r * bal_r) >> 7;
            bl[i] = l;
            br[i] = r;
        }
    }

    /* 8. KILL / DJ CUT (AMT=cut depth, MOD=FULL/LOW/MID/HI, FRQ=crossover, MIX=wet) */
    if (mask & S1_FX_BIT(S1_FX_KILL)) {
        uint8_t amt = fx[S1_FX_KILL].p[0];
        uint8_t mod = fx[S1_FX_KILL].p[1] >> 6;
        uint8_t frq = fx[S1_FX_KILL].p[2];
        int32_t al  = 12 + (frq >> 3);
        int32_t ah  = 60 + (frq >> 1);
        if (ah > 220) ah = 220;
        int32_t km  = (int32_t)amt + ((int32_t)amt >> 7);
        for (uint32_t i = 0u; i < n; i++) {
            int32_t l = bl[i], r = br[i];
            st->kill_lp_l += ((l - st->kill_lp_l) * al) >> 8;
            st->kill_lp_r += ((r - st->kill_lp_r) * al) >> 8;
            st->kill_hp_l += ((l - st->kill_hp_l) * ah) >> 8;
            st->kill_hp_r += ((r - st->kill_hp_r) * ah) >> 8;
            int32_t cut_l, cut_r;
            if (mod == 0u)      { cut_l = l; cut_r = r; }
            else if (mod == 1u) { cut_l = st->kill_lp_l; cut_r = st->kill_lp_r; }
            else if (mod == 2u) { cut_l = st->kill_hp_l - st->kill_lp_l; cut_r = st->kill_hp_r - st->kill_lp_r; }
            else                { cut_l = l - st->kill_hp_l; cut_r = r - st->kill_hp_r; }
            bl[i] = l - ((cut_l * km) >> 8);
            br[i] = r - ((cut_r * km) >> 8);
        }
    }

    /* 9. ECHO send (Master bus send between KILL and COMP) */
    if (echo_blk && (mask & S1_FX_BIT(S1_FX_ECHO))) {
        int32_t snd = (int32_t)fx[S1_FX_ECHO].p[0];
        for (uint32_t i = 0u; i < n; i++) {
            int32_t mono = (bl[i] + br[i]) >> 1;
            echo_blk[i] += (mono * snd) >> 8;
        }
    }

    /* 11. COMP / PUMP (AMT=blend, THR=threshold, PMP=BPM sidechain duck, MUP=makeup gain) */
    if (mask & S1_FX_BIT(S1_FX_COMP)) {
        uint8_t  amt   = fx[S1_FX_COMP].p[0];
        uint8_t  thr_p = fx[S1_FX_COMP].p[1];
        uint8_t  pmp_p = fx[S1_FX_COMP].p[2];
        uint8_t  mup_p = fx[S1_FX_COMP].p[3];
        int32_t  thr   = 24000 - (((int32_t)thr_p * 21500) >> 8);
        if (thr < 2500) thr = 2500;
        int32_t  mup_q8 = 256 + (((int32_t)mup_p * (int32_t)amt * 3) >> 8);
        uint32_t bp     = bp_start;
        for (uint32_t i = 0u; i < n; i++) {
            bp += beat_step;
            int32_t l = bl[i], r = br[i];
            int32_t al = (l < 0) ? -l : l;
            int32_t ar = (r < 0) ? -r : r;
            int32_t pk = (al > ar) ? al : ar;
            if (pk > st->comp_env) st->comp_env += (pk - st->comp_env) >> 4;
            else                   st->comp_env += (pk - st->comp_env) >> 9;

            int32_t tgt_g = 32768;
            if (st->comp_env > thr && st->comp_env > 0) {
                int32_t out_env = thr + ((st->comp_env - thr) >> 2);
                tgt_g = (int32_t)approx_div_q15((uint32_t)out_env, (uint32_t)st->comp_env);
            }
            tgt_g = 32768 - (((32768 - tgt_g) * (int32_t)amt) >> 8);
            if (tgt_g < st->comp_gain) st->comp_gain += (tgt_g - st->comp_gain) >> 4;
            else                       st->comp_gain += (tgt_g - st->comp_gain) >> 8;

            int32_t pump_q8 = 256;
            if (pmp_p > 0u) {
                uint32_t ph  = (bp >> 16) & 255u;
                int32_t  inv = 255 - (int32_t)ph;
                int32_t  dk  = ((int32_t)pmp_p * inv * inv) >> 16;
                pump_q8 = 256 - ((dk * (int32_t)amt) >> 8);
                if (pump_q8 < 16) pump_q8 = 16;
            }
            int32_t gm    = (st->comp_gain * mup_q8) >> 8;
            int32_t g_q15 = (gm * pump_q8) >> 8;
            int32_t g_q12 = g_q15 >> 3;
            bl[i] = soft_clip_q15((clamp32(l, -131071, 131071) * g_q12) >> 12);
            br[i] = soft_clip_q15((clamp32(r, -131071, 131071) * g_q12) >> 12);
        }
    } else {
        st->comp_env  = 0;
        st->comp_gain = 32768;
    }

    /* 12. PHASER (4-stage stereo allpass: AMT=depth/mix, RAT=LFO rate, FBK=resonance, CLR=center) */
    if (mask & S1_FX_BIT(S1_FX_PHASER)) {
        uint8_t  amt     = fx[S1_FX_PHASER].p[0];
        uint8_t  rat     = fx[S1_FX_PHASER].p[1];
        uint8_t  fbk     = fx[S1_FX_PHASER].p[2];
        uint8_t  clr     = fx[S1_FX_PHASER].p[3];
        uint32_t lfo_inc = 14500u + (uint32_t)rat * 2250u;
        int32_t  ctr     = 8000 + (((int32_t)clr * 16000) >> 8);
        int32_t  fbk_q8  = ((int32_t)fbk * 180) >> 8;
        int32_t  dw      = 255 - (int32_t)amt;
        for (uint32_t i = 0u; i < n; i++) {
            int32_t l = bl[i], r = br[i];
            st->ph_lfo += lfo_inc;
            int32_t lfo_l = (sin_q15(st->ph_lfo) + 32768) >> 1;
            int32_t lfo_r = (sin_q15(st->ph_lfo + 0x40000000u) + 32768) >> 1;
            int32_t a_l   = clamp32(ctr + (((lfo_l - 16384) * 11000) >> 14), 3276, 30500);
            int32_t a_r   = clamp32(ctr + (((lfo_r - 16384) * 11000) >> 14), 3276, 30500);

            int32_t xl = clamp32(l + ((st->ph_fb_l * fbk_q8) >> 8), -40000, 40000);
            int32_t xr = clamp32(r + ((st->ph_fb_r * fbk_q8) >> 8), -40000, 40000);
            for (uint8_t s = 0u; s < 4u; s++) {
                int32_t vl = xl - ((a_l * st->ph_ap_l[s]) >> 15);
                xl = st->ph_ap_l[s] + ((a_l * vl) >> 15);
                st->ph_ap_l[s] = clamp32(vl, -45000, 45000);

                int32_t vr = xr - ((a_r * st->ph_ap_r[s]) >> 15);
                xr = st->ph_ap_r[s] + ((a_r * vr) >> 15);
                st->ph_ap_r[s] = clamp32(vr, -45000, 45000);
            }
            st->ph_fb_l = clamp32(xl, -32768, 32767);
            st->ph_fb_r = clamp32(xr, -32768, 32767);
            int32_t wl = clamp32((l + xl) >> 1, -32768, 32767);
            int32_t wr = clamp32((r + xr) >> 1, -32768, 32767);
            bl[i] = (l * dw + wl * (int32_t)amt) >> 8;
            br[i] = (r * dw + wr * (int32_t)amt) >> 8;
        }
    } else {
        for (uint8_t s = 0u; s < 4u; s++) {
            st->ph_ap_l[s] = 0;
            st->ph_ap_r[s] = 0;
        }
        st->ph_fb_l = 0;
        st->ph_fb_r = 0;
    }
}

static S1_RAMFN void reverb_process_block(s1_reverb_t *rev, const s1_fx_snap_t *cfg,
                                          const int32_t *rev_blk, int32_t *sum_l, int32_t *sum_r,
                                          uint32_t n) {
    if (n == 0u) return;

    static const uint16_t k_comb_len[4] = { 557u, 593u, 631u, 677u };
    int16_t *const k_comb_buf[4] = { rev->c0, rev->c1, rev->c2, rev->c3 };

    uint32_t pre_dly = 1u + (((uint32_t)cfg->p[3] * 990u) >> 8);
    if (pre_dly >= S1_REV_PRE_LEN) pre_dly = S1_REV_PRE_LEN - 1u;
    int32_t fbk = 80 + (((int32_t)cfg->p[1] * 148) >> 8);
    int32_t dmp = 32 + (((255 - (int32_t)cfg->p[2]) * 210) >> 8);

    for (uint32_t i = 0u; i < n; i++) {
        int32_t rin = rev_blk[i];
        if (rin == 0 && rev->tail_cnt == 0u) continue;

        rev->half_tick ^= 1u;
        if (rev->half_tick) {
            rev->prev_l = rev->cur_l;
            rev->prev_r = rev->cur_r;

            if (rin != 0) {
                rev->tail_cnt = 66150u; /* ~3 s decay window @ 22.05 kHz */
            } else if (rev->tail_cnt > 0u) {
                rev->tail_cnt--;
            }

            if (rev->tail_cnt > 0u) {
                rev->pre[rev->pre_pos] = (int16_t)clamp32(rin, -32768, 32767);
                int32_t xin = rev->pre[(rev->pre_pos - pre_dly) & S1_REV_PRE_MASK];
                rev->pre_pos = (uint16_t)((rev->pre_pos + 1u) & S1_REV_PRE_MASK);

                int32_t c_out[4];
                for (uint8_t c = 0u; c < 4u; c++) {
                    uint16_t idx = rev->cp[c];
                    int32_t  rd  = k_comb_buf[c][idx];
                    rev->clp[c] += ((rd - rev->clp[c]) * dmp) >> 8;
                    int32_t wr   = clamp32(xin + ((rev->clp[c] * fbk) >> 8), -32768, 32767);
                    k_comb_buf[c][idx] = (int16_t)wr;
                    if (++idx >= k_comb_len[c]) idx = 0u;
                    rev->cp[c] = idx;
                    c_out[c] = rd;
                }

                int32_t sl = (c_out[0] + c_out[2]) >> 1;
                int32_t sr = (c_out[1] + c_out[3]) >> 1;

                {
                    uint16_t idx = rev->app[0];
                    int32_t  buf = rev->ap0[idx];
                    int32_t  v   = clamp32(sl + (buf >> 1), -32768, 32767);
                    rev->ap0[idx] = (int16_t)v;
                    sl = clamp32(buf - (v >> 1), -32768, 32767);
                    if (++idx >= 113u) idx = 0u;
                    rev->app[0] = idx;
                }
                {
                    uint16_t idx = rev->app[1];
                    int32_t  buf = rev->ap1[idx];
                    int32_t  v   = clamp32(sr + (buf >> 1), -32768, 32767);
                    rev->ap1[idx] = (int16_t)v;
                    sr = clamp32(buf - (v >> 1), -32768, 32767);
                    if (++idx >= 277u) idx = 0u;
                    rev->app[1] = idx;
                }
                rev->cur_l = sl;
                rev->cur_r = sr;
            } else {
                rev->cur_l = 0;
                rev->cur_r = 0;
            }
        }

        int32_t wl = rev->half_tick ? ((rev->prev_l + rev->cur_l) >> 1) : rev->cur_l;
        int32_t wr = rev->half_tick ? ((rev->prev_r + rev->cur_r) >> 1) : rev->cur_r;
        sum_l[i] += (wl * 140) >> 8;
        sum_r[i] += (wr * 140) >> 8;
    }
}

static S1_RAMFN void stut_process_block(s1_stut_t *st, const s1_fx_snap_t *cfg,
                                        uint16_t bpm, int32_t *bl, int32_t *br, uint32_t n) {
    uint8_t amt = cfg->p[0];
    if (amt == 0u || n == 0u) return;

    uint8_t  div      = cfg->p[1] >> 6; /* 0=1/4, 1=1/8, 2=1/16, 3=1/32 */
    uint32_t q22      = 1323000u / (uint32_t)bpm;
    uint32_t slen     = q22 >> div;
    if (slen < 256u) slen = 256u;
    if (slen >= S1_STUT_FRAMES) slen = S1_STUT_FRAMES - 1u;

    uint8_t  pit      = cfg->p[2];
    uint32_t step_q16 = (pit < 128u)
                            ? (32768u + (uint32_t)pit * 256u)
                            : (65536u + (uint32_t)(pit - 128u) * 516u);
    uint8_t  dec      = cfg->p[3];
    int32_t  dec_mul  = 256 - (int32_t)(dec >> 2);
    int32_t  dw       = 255 - (int32_t)amt;

    for (uint32_t i = 0u; i < n; i++) {
        int32_t dry_l = bl[i], dry_r = br[i];
        st->half_tick ^= 1u;
        if (st->half_tick) {
            st->prev_out = st->cur_out;
            if (!st->frozen) {
                st->slice_len = slen;
                st->buf[st->wr_pos] = (int16_t)clamp32((dry_l + dry_r) >> 1, -32768, 32767);
                st->wr_pos++;
                if (st->wr_pos >= slen) {
                    st->cap_len  = st->wr_pos;
                    st->frozen   = 1u;
                    st->rd_q16   = 0u;
                    st->rep_gain = 32768;
                }
                st->cur_out = (dry_l + dry_r) >> 1;
            } else {
                uint32_t max_l = (st->cap_len > 0u) ? (uint32_t)st->cap_len : st->slice_len;
                uint32_t L = (slen <= max_l) ? slen : max_l;
                if (L < 256u) L = 256u;
                st->slice_len = L;
                uint32_t L_q16 = L << 16;
                while (st->rd_q16 >= L_q16) st->rd_q16 -= L_q16;
                uint32_t idx0 = st->rd_q16 >> 16;
                if (idx0 >= L) idx0 = L - 1u;
                uint32_t idx1 = (idx0 + 1u < L) ? (idx0 + 1u) : 0u;
                int32_t frac = (int32_t)((st->rd_q16 >> 8) & 255u);
                int32_t s = st->buf[idx0] + (((st->buf[idx1] - st->buf[idx0]) * frac) >> 8);

                if (L > 64u && idx0 >= L - 32u) {
                    uint32_t k = L - idx0;
                    uint32_t head_i = 32u - k;
                    int32_t h = st->buf[head_i];
                    s = (s * (int32_t)k + h * (int32_t)(32u - k)) >> 5;
                }

                st->cur_out = (s * st->rep_gain) >> 15;
                st->rd_q16 += step_q16;
                if (st->rd_q16 >= L_q16) {
                    while (st->rd_q16 >= L_q16) st->rd_q16 -= L_q16;
                    if (dec > 0u) {
                        st->rep_gain = (st->rep_gain * dec_mul) >> 8;
                    }
                }
            }
        }

        if (!st->frozen) continue;

        int32_t wet = st->half_tick ? ((st->prev_out + st->cur_out) >> 1) : st->cur_out;
        if (amt >= 240u) {
            bl[i] = wet;
            br[i] = wet;
        } else {
            bl[i] = (dry_l * dw + wet * (int32_t)amt) >> 8;
            br[i] = (dry_r * dw + wet * (int32_t)amt) >> 8;
        }
    }
}

void s1_mixer_reset_fx_slot(s1_fx_slot_t *slot, uint8_t fx_id) {
    if (!slot || fx_id >= S1_FX_COUNT) return;
    /* p[0] ALWAYS starts at 0 (0% = bypassed/disabled); p[1..3] hold musical defaults */
    static const uint8_t k_def[S1_FX_COUNT][S1_FX_PARAMS] = {
        [S1_FX_LPF]   = { 0u,  48u,   0u, 255u }, /* AMT=0, RES=19%, DRV=0%,  MIX=100% */
        [S1_FX_HPF]   = { 0u,  64u,   0u, 255u }, /* AMT=0, SLP=25%, AIR=0%,  MIX=100% */
        [S1_FX_CRUSH] = { 0u, 150u,  80u, 200u }, /* AMT=0, BIT=7b,  DEC=6x,  TON=78%  */
        [S1_FX_DRIVE] = { 0u, 180u,  64u, 255u }, /* AMT=0, TON=70%, ASY=25%, MIX=100% */
        [S1_FX_GATE]  = { 0u, 128u, 128u,  64u }, /* AMT=0, DIV=1/16,DTY=50%, SMH=25%  */
        [S1_FX_TREM]  = { 0u,  96u, 220u,  32u }, /* AMT=0, DIV=1/4, PAN=86%, SHP=TRI  */
        [S1_FX_MONO]  = { 0u, 128u, 128u, 128u }, /* AMT=0, BAS=50%, BAL=C,   SID=50%  */
        [S1_FX_KILL]  = { 0u,   0u, 128u, 255u }, /* AMT=0, MOD=FULL,FRQ=50%, MIX=100% */
        [S1_FX_ECHO]   = { 0u, 128u, 145u, 150u }, /* SND=0, DIV=1/8, FBK=57%, TON=59%  */
        [S1_FX_REVERB] = { 0u, 150u, 128u,  48u }, /* SND=0, DEC=59%, DMP=50%, PRE=8ms  */
        [S1_FX_COMP]   = { 0u, 128u,   0u,  64u }, /* AMT=0, THR=50%, PMP=0%,  MUP=25%  */
        [S1_FX_PHASER] = { 0u,  64u, 128u, 128u }, /* AMT=0, RAT=25%, FBK=50%, CLR=50%  */
        [S1_FX_STUT]   = { 0u, 128u, 128u,  48u }, /* AMT=0, DIV=1/16,PIT=1.0x,DEC=19%  */
        [S1_FX_TUNE]   = { 0u,  38u,  64u,  96u }, /* MIX=0, SPD=15ms,HUM=25%, FLX=38%  */
        [S1_FX_CHOIR]  = { 0u, 128u, 160u,  96u }, /* MIX=0, VOI=TRI, SPR=63%, MOD=38%  */
        [S1_FX_AFB]    = { 0u,  96u, 128u, 110u }, /* AMT=0, GAT=38%, SHF=+6Hz,HPF=43%  */
    };
    for (uint8_t i = 0; i < S1_FX_PARAMS; i++) {
        slot->p[i] = k_def[fx_id][i];
    }
}

void s1_mixer_reset_ch_in(s1_ch_in_t *in) {
    if (!in) return;
    in->pre_db    = 0;
    in->in_mode   = S1_IN_STEREO;
    in->phase_inv = 0u;
    in->low_cut   = 0u;
}

void s1_mixer_reset_eq(s1_eq_cfg_t *eq) {
    if (!eq) return;
    eq->low_db  = 0;
    eq->mid_db  = 0;
    eq->hi_db   = 0;
    eq->mid_frq = 128u;
}

void s1_mixer_reset_duck(s1_duck_cfg_t *d) {
    if (!d) return;
    d->src    = 0u;
    d->depth  = 128u;
    d->thresh = 96u;
    d->rel    = 96u;
}

s1_voc_cfg_t s1_mixer_eff_voc(const s1_mixer_t *m, uint8_t ch) {
    s1_voc_cfg_t eff;
    s1_voc_cfg_default(&eff);
    if (!m || ch >= S1_MAX_CH) return eff;
    eff = m->ch[ch].voc;
    if (!eff.key_ovr) {
        eff.root  = (m->song_root < 12u) ? m->song_root : 0u;
        eff.scale = (m->song_scale < S1_VOC_SCL_COUNT) ? m->song_scale : (uint8_t)S1_VOC_SCL_MAJ;
    }
    return eff;
}

s1_fx_slot_t *s1_mixer_bus_fx(s1_mixer_t *m, int8_t ch_or_master) {
    if (!m) return NULL;
    if (ch_or_master >= 0 && ch_or_master < (int8_t)S1_MAX_CH) {
        return m->ch[ch_or_master].fx;
    }
    return m->master_fx;
}

uint16_t s1_mixer_bus_fx_mask(const s1_mixer_t *m, int8_t ch_or_master) {
    if (!m) return 0u;
    const s1_fx_slot_t *arr = (ch_or_master >= 0 && ch_or_master < (int8_t)S1_MAX_CH)
                                  ? m->ch[ch_or_master].fx
                                  : m->master_fx;
    uint16_t mask = 0u;
    for (uint8_t i = 0; i < S1_FX_COUNT; i++) {
        if (ch_or_master < 0 && i >= S1_FX_MASTER_COUNT) continue;
        if (arr[i].p[0] > 0u) mask |= (uint16_t)S1_FX_BIT(i);
    }
    return mask;
}

bool s1_mixer_set_fx_enabled(s1_mixer_t *m, int8_t scope, uint8_t fx_id, bool enabled) {
    if (!m || scope < -1 || scope >= (int8_t)S1_MAX_CH ||
        fx_id >= (scope < 0 ? S1_FX_MASTER_COUNT : S1_FX_COUNT)) return false;
    s1_fx_slot_t *slot = &s1_mixer_bus_fx(m, scope)[fx_id];
    uint8_t *saved = &m->remote_fx_amount[(uint8_t)(scope + 1)][fx_id];
    uint8_t amount = slot->p[0];
    if (enabled) {
        if (amount != 0u) return false;
        slot->p[0] = *saved != 0u ? *saved : 128u;
    } else {
        if (amount == 0u) return false;
        *saved = amount;
        slot->p[0] = 0u;
    }
    return true;
}

void s1_mixer_reset_fx(s1_mixer_t *m, int8_t ch_or_master, uint8_t fx_id) {
    s1_fx_slot_t *arr = s1_mixer_bus_fx(m, ch_or_master);
    if (!arr || fx_id >= S1_FX_COUNT) return;
    s1_mixer_reset_fx_slot(&arr[fx_id], fx_id);
    if (ch_or_master >= -1 && ch_or_master < (int8_t)S1_MAX_CH)
        m->remote_fx_amount[(uint8_t)(ch_or_master + 1)][fx_id] = 0u;
    if (ch_or_master >= 0 && ch_or_master < (int8_t)S1_MAX_CH) {
        if (fx_id == S1_FX_TUNE)       s1_at_reset_state(&m->ch[ch_or_master].at_st);
        else if (fx_id == S1_FX_CHOIR) s1_cho_reset_state(&m->ch[ch_or_master].cho_st);
        else if (fx_id == S1_FX_AFB) {
            memset(&m->ch[ch_or_master].afb_st, 0, sizeof(m->ch[ch_or_master].afb_st));
            m->ch[ch_or_master].afb_st.gate_gain = 32768;
        }
    }
    if (fx_id == S1_FX_STUT && m->stut.owner_bus == ch_or_master) {
        m->stut.frozen   = 0u;
        m->stut.wr_pos   = 0u;
        m->stut.cap_len  = 0u;
        m->stut.rd_q16   = 0u;
        m->stut.rep_gain = 32768;
    }
}

void s1_mixer_reset_channel(s1_mixer_t *m, uint8_t idx) {
    if (!m || idx >= S1_MAX_CH) return;
    s1_mix_ch_t *c = &m->ch[idx];
    memset(m->remote_fx_amount[idx + 1u], 0, S1_FX_COUNT);
    c->level = 200u; /* ~0 dB unity */
    c->pan   = 0;
    c->mute  = 0u;
    c->solo  = 0u;
    s1_mixer_reset_ch_in(&c->in_cfg);
    c->in_lc_l = 0;
    c->in_lc_r = 0;
    s1_mixer_reset_eq(&c->eq);
    memset(&c->eq_st, 0, sizeof(c->eq_st));
    memset(&c->afb_st, 0, sizeof(c->afb_st));
    c->afb_st.gate_gain = 32768;
    s1_voc_cfg_default(&c->voc);
    s1_at_reset_state(&c->at_st);
    s1_cho_reset_state(&c->cho_st);
    for (uint8_t i = 0; i < S1_FX_COUNT; i++) {
        s1_mixer_reset_fx_slot(&c->fx[i], i);
    }
    c->fx_bypass = 0u;
    memset(&c->dsp, 0, sizeof(c->dsp));
    c->dsp.gate_env  = 32768;
    c->dsp.comp_gain = 32768;
}

void s1_mixer_reset_master(s1_mixer_t *m) {
    if (!m) return;
    memset(m->remote_fx_amount[0], 0, S1_FX_COUNT);
    m->master_vol  = 200u;
    m->master_trim = 200u;
    m->master_mute = 0u;
    m->dac_enabled = 1u;
    m->master_pan  = 0;
    m->song_root   = 0u;
    m->song_scale  = S1_VOC_SCL_MAJ;
    m->master_lim       = 0u;
    m->master_mono      = 0u;
    m->master_fx_bypass = 0u;
    m->master_fade_out  = 0u;
    m->master_fade_q20  = (1 << 20);
    s1_mixer_reset_eq(&m->master_eq);
    memset(&m->master_eq_st, 0, sizeof(m->master_eq_st));
    s1_mixer_reset_duck(&m->duck);
    m->duck_env      = 0;
    m->duck_gain_q15 = 32768;
    m->duck_active   = 0u;
    m->bpm         = S1_BPM_DEFAULT;
    m->bpm_running = 0u; /* transport stopped on boot -> first SEQ press sends Start (0xFA) */
    for (uint8_t i = 0; i < S1_FX_COUNT; i++) {
        s1_mixer_reset_fx_slot(&m->master_fx[i], i);
    }
    memset(&m->master_dsp, 0, sizeof(m->master_dsp));
    m->master_dsp.gate_env  = 32768;
    m->master_dsp.comp_gain = 32768;
}

void s1_mixer_init(s1_mixer_t *m) {
    if (!m) return;
    memset(m, 0, sizeof(*m));
    for (uint8_t i = 0; i < S1_MAX_CH; i++) {
        s1_mixer_reset_channel(m, i);
    }
    s1_mixer_reset_master(m);
    m->voc_ch         = -1;
    m->tuner_ch       = -1;
    m->stut.owner_bus = -2;
    m->stut.rep_gain  = 32768;
    s1_voc_reset_state(&m->voc_st);
}

void s1_mixer_set_channel_source(s1_mixer_t *m, uint8_t idx, bool active, uint32_t src_rate) {
    if (!m || idx >= S1_MAX_CH) return;
    s1_mix_ch_t *c = &m->ch[idx];
    c->active   = 0u;
    __asm__ volatile("" ::: "memory");
    c->src_rate   = src_rate ? src_rate : S1_DAC_RATE;
    c->r_idx      = c->w_idx;
    c->primed     = 0u;
    c->pos_q16    = 0u;
    c->err_ema_q4 = 0;
    c->prev_l     = 0;
    c->prev_r     = 0;
    c->peak_l      = 0u;
    c->peak_r      = 0u;
    c->peak_hold_l = 0u;
    c->peak_hold_r = 0u;
    c->hold_cnt_l  = 0u;
    c->hold_cnt_r  = 0u;
    c->clip        = 0u;
    c->cur_gl      = 0;
    c->cur_gr      = 0;
    c->gain_init   = 0u;
    c->in_lc_l     = 0;
    c->in_lc_r  = 0;
    memset(&c->eq_st, 0, sizeof(c->eq_st));
    memset(&c->dsp, 0, sizeof(c->dsp));
    c->dsp.gate_env  = 32768;
    c->dsp.comp_gain = 32768;
    memset(&c->afb_st, 0, sizeof(c->afb_st));
    c->afb_st.gate_gain = 32768;
    s1_at_reset_state(&c->at_st);
    s1_cho_reset_state(&c->cho_st);
    __asm__ volatile("" ::: "memory");
    c->active   = active ? 1u : 0u;
}

void s1_mixer_push_pcm(s1_mixer_t *m, uint8_t idx, const uint8_t *p, uint32_t n,
                       uint8_t channels, uint8_t subframe) {
    if (!m || idx >= S1_MAX_CH || !p || channels < 1u || (subframe != 2u && subframe != 3u)) return;
    s1_mix_ch_t *c = &m->ch[idx];
    if (!c->active) return;

    uint32_t step = (uint32_t)channels * subframe;
    uint32_t nf = n / step;
    uint32_t w = c->w_idx;
    uint32_t r = c->r_idx;

    for (uint32_t f = 0; f < nf; f++, p += step) {
        int16_t l, rch;
        if (subframe == 3u) {
            l   = (int16_t)((uint16_t)p[1] | ((uint16_t)p[2] << 8));
            rch = (channels >= 2u) ? (int16_t)((uint16_t)p[4] | ((uint16_t)p[5] << 8)) : l;
        } else {
            l   = (int16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
            rch = (channels >= 2u) ? (int16_t)((uint16_t)p[2] | ((uint16_t)p[3] << 8)) : l;
        }
        if ((uint32_t)(w - r) < S1_RING_FRAMES) {
            uint32_t slot = (w & S1_RING_MASK) * 2u;
            c->ring[slot]      = l;
            c->ring[slot + 1u] = rch;
            w++;
        } else {
            c->overruns++;
        }
    }
    __asm__ volatile("" ::: "memory");
    c->w_idx = w;
}

S1_INL uint32_t echo_delay_samples(uint16_t bpm, uint8_t div_param) {
    if (bpm < S1_BPM_MIN) bpm = S1_BPM_MIN;
    if (bpm > S1_BPM_MAX) bpm = S1_BPM_MAX;
    uint32_t q = 2646000u / (uint32_t)bpm; /* samples per quarter note @ 44.1 kHz */
    uint32_t d;
    if (div_param < 51u)       d = q / 4u;          /* 1/16 */
    else if (div_param < 102u) d = q / 3u;          /* 1/12 triplet */
    else if (div_param < 153u) d = q / 2u;          /* 1/8  */
    else if (div_param < 204u) d = (q * 3u) / 4u;   /* 3/16 dotted */
    else                       d = q;               /* 1/4  */
    if (d < 512u) d = 512u;
    if (d >= S1_ECHO_FRAMES) d = S1_ECHO_FRAMES - 1u;
    return d;
}

static s1_c1_run_fn  g_c1_run;
static s1_c1_wait_fn g_c1_wait;

void s1_mixer_set_cpu1_hooks(s1_c1_run_fn run_fn, s1_c1_wait_fn wait_fn) {
    g_c1_run  = run_fn;
    g_c1_wait = wait_fn;
}

/* Private Auto-Tune scratch & parallel channel job buffer for CPU1 */
static s1_at_scratch_t s_at_scratch_c1;

typedef struct {
    s1_mixer_t     *m;
    uint32_t        n;
    uint32_t        bp_start;
    uint32_t        beat_step;
    uint16_t        bpm;
    int8_t          stut_owner;
    int8_t          voc_ch;
    int8_t          tuner_ch;
    uint8_t         voc_notes[S1_VOC_VOICES];
    uint8_t         count;
    uint8_t         ch_id[3];
    uint32_t        got[3];
    int16_t         in_l[3][S1_BLOCK_FRAMES];
    int16_t         in_r[3][S1_BLOCK_FRAMES];
    s1_ch_in_snap_t in_snap[3];
    s1_eq_snap_t    eq_snap[3];
    s1_fx_snap_t    fx_snap[3][S1_FX_COUNT];
    uint16_t        fx_mask[3];
    s1_voc_snap_t   eff_voc[3];
    int32_t         gain_l[3];
    int32_t         gain_r[3];
    int32_t         cur_gl[3];
    int32_t         cur_gr[3];
    int32_t         sum_l[S1_BLOCK_FRAMES];
    int32_t         sum_r[S1_BLOCK_FRAMES];
    int32_t         echo_blk[S1_BLOCK_FRAMES];
    int32_t         rev_blk[S1_BLOCK_FRAMES];
    uint16_t        pl[3];
    uint16_t        pr[3];
    uint8_t         clip[3];
} s1_c1_job_t;

static s1_c1_job_t s_c1_job;

S1_INL uint32_t resample_ch_block(s1_mix_ch_t *c, uint32_t *step_q16,
                                         int32_t *bl32, int32_t *br32,
                                         int16_t *bl16, int16_t *br16, uint32_t n) {
    uint32_t stp = *step_q16;
    if (stp == 0u) return 0u;
    uint32_t w = c->w_idx;
    for (uint32_t i = 0u; i < n; i++) {
        while (c->pos_q16 >= 65536u && c->r_idx != w) {
            uint32_t idx = (c->r_idx & S1_RING_MASK) * 2u;
            c->prev_l = c->ring[idx];
            c->prev_r = c->ring[idx + 1u];
            c->r_idx++;
            c->pos_q16 -= 65536u;
        }
        if (c->r_idx != w) {
            uint32_t idx   = (c->r_idx & S1_RING_MASK) * 2u;
            int32_t  cur_l = c->ring[idx];
            int32_t  cur_r = c->ring[idx + 1u];
            int32_t  f8    = (int32_t)(c->pos_q16 >> 8);
            int32_t  sl    = ((int32_t)c->prev_l * (256 - f8) + cur_l * f8) >> 8;
            int32_t  sr    = ((int32_t)c->prev_r * (256 - f8) + cur_r * f8) >> 8;
            if (bl32) { bl32[i] = sl; br32[i] = sr; }
            else      { bl16[i] = (int16_t)sl; br16[i] = (int16_t)sr; }
            c->pos_q16 += stp;
        } else {
            c->primed = 0u;
            c->underruns++;
            *step_q16 = 0u;
            return i;
        }
    }
    return n;
}

S1_INL void drain_ch_block(s1_mix_ch_t *c, uint32_t *step_q16, uint32_t n) {
    uint32_t stp = *step_q16;
    if (stp == 0u) return;
    uint32_t w = c->w_idx;
    for (uint32_t i = 0u; i < n; i++) {
        while (c->pos_q16 >= 65536u && c->r_idx != w) {
            uint32_t idx = (c->r_idx & S1_RING_MASK) * 2u;
            c->prev_l = c->ring[idx];
            c->prev_r = c->ring[idx + 1u];
            c->r_idx++;
            c->pos_q16 -= 65536u;
        }
        if (c->r_idx != w) {
            c->pos_q16 += stp;
        } else {
            c->primed = 0u;
            c->underruns++;
            *step_q16 = 0u;
            return;
        }
    }
}

static S1_RAMFN void process_channel_dsp(s1_mixer_t *m, uint8_t ch,
                                         s1_at_scratch_t *at_scr,
                                         const s1_ch_in_snap_t *in,
                                         const s1_eq_snap_t *eq,
                                         const s1_fx_snap_t fx[S1_FX_COUNT],
                                         uint16_t fx_mask,
                                         const s1_voc_snap_t *eff_voc,
                                         int8_t voc_ch,
                                         int8_t tuner_ch,
                                         const uint8_t voc_notes[S1_VOC_VOICES],
                                         int8_t stut_owner, uint16_t bpm,
                                         uint32_t bp_start, uint32_t beat_step,
                                         int32_t gain_l, int32_t gain_r,
                                         int32_t *io_cur_gl, int32_t *io_cur_gr,
                                         int32_t *bl, int32_t *br, uint32_t n,
                                         int32_t *sum_l, int32_t *sum_r,
                                         int32_t *echo_blk, int32_t *rev_blk,
                                         uint16_t *out_pl, uint16_t *out_pr,
                                         uint8_t *out_clip) {
    s1_mix_ch_t *c = &m->ch[ch];

    /* 0. Stage-0 Input Strip (routing, phase invert, pre-gain -12..+18 dB, low-cut) */
    {
        uint8_t im    = in->in_mode;
        uint8_t pinv  = in->phase_inv;
        int32_t pgain = in->pre_gain_q12;
        uint8_t lc_a  = in->lc_a;
        for (uint32_t i = 0u; i < n; i++) {
            int32_t sl = bl[i], sr = br[i];
            if (im == S1_IN_LEFT)       { sr = sl; }
            else if (im == S1_IN_RIGHT) { sl = sr; }
            else if (im == S1_IN_MONO)  { int32_t mm = (sl + sr) >> 1; sl = mm; sr = mm; }
            if (pinv) { sl = -sl; sr = -sr; }
            if (pgain != 4096) {
                sl = clamp32((sl * pgain) >> 12, -32768, 32767);
                sr = clamp32((sr * pgain) >> 12, -32768, 32767);
            }
            if (lc_a > 0u) {
                c->in_lc_l += ((sl - c->in_lc_l) * (int32_t)lc_a) >> 8;
                c->in_lc_r += ((sr - c->in_lc_r) * (int32_t)lc_a) >> 8;
                sl -= c->in_lc_l;
                sr -= c->in_lc_r;
            }
            bl[i] = sl;
            br[i] = sr;
        }
        if (lc_a == 0u) {
            c->in_lc_l = bl[n - 1u];
            c->in_lc_r = br[n - 1u];
        }
    }

    /* 0b. Per-channel 3-band EQ (flat = bypass) */
    apply_eq_block(eq, &c->eq_st, bl, br, n);

    /* 1. Per-channel Anti-Feedback stage (runs pre-Vocoder / pre-Auto-Tune / pre-FX) */
    if (fx_mask & S1_FX_BIT(S1_FX_AFB)) {
        apply_afb_block(&fx[S1_FX_AFB], &c->afb_st, bl, br, n);
    }

    /* 1b. Optional channel vocoder (LFO), Auto-Tune (W14 TUN), and/or Choir (W15 CHO) */
    if (voc_ch == (int8_t)ch) {
        c->at_st.voiced = 0u;
        s1_voc_process_block(&m->voc_st, eff_voc, voc_notes, bl, br, n);
    } else {
        bool tun_on = (fx_mask & S1_FX_BIT(S1_FX_TUNE)) != 0u;
        bool cho_on = (fx_mask & S1_FX_BIT(S1_FX_CHOIR)) != 0u;
        if (cho_on) {
            s1_cho_process_with_at_block(&c->cho_st, &c->at_st, at_scr,
                                         fx[S1_FX_CHOIR].p, fx[S1_FX_TUNE].p, tun_on,
                                         eff_voc, bl, br, n);
        } else {
            if (c->cho_st.active_seen) {
                S1_FAR(s1_cho_reset_state)(&c->cho_st);
            }
            if (tun_on) {
                s1_at_process_block(&c->at_st, at_scr, fx[S1_FX_TUNE].p, eff_voc, bl, br, n);
            } else if (tuner_ch == (int8_t)ch) {
                s1_at_feed_block(&c->at_st, at_scr, eff_voc, bl, br, n, true);
            } else if (c->at_st.filled > 0u) {
                S1_FAR(s1_at_reset_state)(&c->at_st);
            }
        }
    }

    /* 2. Stackable per-channel FX (skip echo/reverb/stut/tune/choir/afb) */
    {
        uint16_t stack_mask = fx_mask & (uint16_t)~(S1_FX_BIT(S1_FX_ECHO) | S1_FX_BIT(S1_FX_REVERB) |
                                                    S1_FX_BIT(S1_FX_STUT) | S1_FX_BIT(S1_FX_TUNE) |
                                                    S1_FX_BIT(S1_FX_CHOIR) | S1_FX_BIT(S1_FX_AFB));
        if (stack_mask != 0u) {
            apply_stack_fx_block(fx, stack_mask, &c->dsp, bl, br, n, bp_start, beat_step, NULL);
        }
    }
    if (stut_owner == (int8_t)ch) {
        stut_process_block(&m->stut, &fx[S1_FX_STUT], bpm, bl, br, n);
    }

    /* 3. Per-channel level (with click-free slew), pan, sends, metering, and bus sum */
    {
        int32_t  cgl      = *io_cur_gl;
        int32_t  cgr      = *io_cur_gr;
        uint8_t  echo_snd = fx[S1_FX_ECHO].p[0];
        uint8_t  rev_snd  = fx[S1_FX_REVERB].p[0];
        uint16_t pl       = *out_pl;
        uint16_t pr       = *out_pr;
        uint8_t  cclip    = *out_clip;
        bool     slewing  = (cgl != gain_l || cgr != gain_r);
        int32_t  gl_h     = cgl >> 1;
        int32_t  gr_h     = cgr >> 1;
        for (uint32_t i = 0u; i < n; i++) {
            if (slewing) {
                if (cgl < gain_l) { cgl += 192; if (cgl > gain_l) cgl = gain_l; }
                else if (cgl > gain_l) { cgl -= 192; if (cgl < gain_l) cgl = gain_l; }
                if (cgr < gain_r) { cgr += 192; if (cgr > gain_r) cgr = gain_r; }
                else if (cgr > gain_r) { cgr -= 192; if (cgr < gain_r) cgr = gain_r; }
                gl_h = cgl >> 1;
                gr_h = cgr >> 1;
                if (cgl == gain_l && cgr == gain_r) slewing = false;
            }
            int32_t raw_l = bl[i], raw_r = br[i];
            if (raw_l >= 32600 || raw_l <= -32600 || raw_r >= 32600 || raw_r <= -32600) {
                cclip = 1u;
            }
            int32_t sl = (clamp32(raw_l, -65535, 65535) * gl_h) >> 14;
            int32_t sr = (clamp32(raw_r, -65535, 65535) * gr_h) >> 14;
            if (echo_snd > 0u) {
                echo_blk[i] += (((sl + sr) >> 1) * (int32_t)echo_snd) >> 8;
            }
            if (rev_snd > 0u) {
                rev_blk[i] += (((sl + sr) >> 1) * (int32_t)rev_snd) >> 8;
            }
            uint16_t al = abs16(sl), ar = abs16(sr);
            if (al >= 32500u || ar >= 32500u) cclip = 1u;
            if (al > pl) pl = al;
            if (ar > pr) pr = ar;
            sum_l[i] += sl;
            sum_r[i] += sr;
        }
        *io_cur_gl = cgl;
        *io_cur_gr = cgr;
        *out_pl    = pl;
        *out_pr    = pr;
        *out_clip  = cclip;
    }
}

static S1_RAMFN void s1_c1_channel_worker(uint32_t arg) {
    (void)arg;
    s1_c1_job_t *j = &s_c1_job;
    uint32_t n = j->n;
    for (uint32_t i = 0u; i < n; i++) {
        j->sum_l[i]    = 0;
        j->sum_r[i]    = 0;
        j->echo_blk[i] = 0;
        j->rev_blk[i]  = 0;
    }
    int32_t ch_l[S1_BLOCK_FRAMES];
    int32_t ch_r[S1_BLOCK_FRAMES];
    for (uint8_t k = 0u; k < j->count; k++) {
        uint32_t got = j->got[k];
        if (got == 0u) continue;
        for (uint32_t i = 0u; i < got; i++) {
            ch_l[i] = (int32_t)j->in_l[k][i];
            ch_r[i] = (int32_t)j->in_r[k][i];
        }
        process_channel_dsp(j->m, j->ch_id[k], &s_at_scratch_c1,
                            &j->in_snap[k], &j->eq_snap[k], j->fx_snap[k], j->fx_mask[k],
                            &j->eff_voc[k], j->voc_ch, j->tuner_ch, j->voc_notes,
                            j->stut_owner, j->bpm, j->bp_start, j->beat_step,
                            j->gain_l[k], j->gain_r[k],
                            &j->cur_gl[k], &j->cur_gr[k],
                            ch_l, ch_r, got,
                            j->sum_l, j->sum_r, j->echo_blk, j->rev_blk,
                            &j->pl[k], &j->pr[k], &j->clip[k]);
    }
}

S1_RAMFN void s1_mixer_render(s1_mixer_t *m, int32_t *out_q23_lr, uint32_t num_frames) {
    if (!m || !out_q23_lr || num_frames == 0u) return;

    static const uint8_t k_lc_a[4] = { 0u, 3u, 5u, 8u };

    uint8_t any_solo = 0u;
    for (uint8_t ch = 0u; ch < S1_MAX_CH; ch++) {
        if (m->ch[ch].active && m->ch[ch].solo) {
            any_solo = 1u;
            break;
        }
    }

    uint32_t        step_q16[S1_MAX_CH];
    int32_t         gain_l[S1_MAX_CH], gain_r[S1_MAX_CH];
    uint16_t        ch_fx_mask[S1_MAX_CH];
    uint8_t         ch_audible[S1_MAX_CH];
    uint16_t        ch_pl[S1_MAX_CH], ch_pr[S1_MAX_CH];
    uint8_t         ch_clip[S1_MAX_CH];
    s1_ch_in_snap_t ch_in_snap[S1_MAX_CH];
    s1_eq_snap_t    ch_eq_snap[S1_MAX_CH];
    s1_fx_snap_t    ch_fx_snap[S1_MAX_CH][S1_FX_COUNT];
    s1_voc_snap_t   ch_voc_snap[S1_MAX_CH];

    /* Pick echo & reverb bus parameters from Master if enabled, else first active channel */
    const s1_fx_slot_t *echo_cfg = &m->master_fx[S1_FX_ECHO];
    if (echo_cfg->p[0] == 0u) {
        for (uint8_t ch = 0u; ch < S1_MAX_CH; ch++) {
            if (m->ch[ch].active && m->ch[ch].fx[S1_FX_ECHO].p[0] > 0u) {
                echo_cfg = &m->ch[ch].fx[S1_FX_ECHO];
                break;
            }
        }
    }
    const s1_fx_slot_t *rev_cfg = &m->master_fx[S1_FX_REVERB];
    if (rev_cfg->p[0] == 0u) {
        for (uint8_t ch = 0u; ch < S1_MAX_CH; ch++) {
            if (m->ch[ch].active && m->ch[ch].fx[S1_FX_REVERB].p[0] > 0u) {
                rev_cfg = &m->ch[ch].fx[S1_FX_REVERB];
                break;
            }
        }
    }
    s1_fx_snap_t echo_cfg_snap, rev_cfg_snap;
    for (uint8_t p = 0u; p < S1_FX_PARAMS; p++) {
        echo_cfg_snap.p[p] = echo_cfg->p[p];
        rev_cfg_snap.p[p]  = rev_cfg->p[p];
    }

    int8_t stut_owner = -2;
    if (!m->master_fx_bypass && m->master_fx[S1_FX_STUT].p[0] > 0u) {
        stut_owner = -1;
    } else {
        for (uint8_t ch = 0u; ch < S1_MAX_CH; ch++) {
            if (m->ch[ch].active && !m->ch[ch].fx_bypass && m->ch[ch].fx[S1_FX_STUT].p[0] > 0u) {
                stut_owner = (int8_t)ch;
                break;
            }
        }
    }
    if (stut_owner != m->stut.owner_bus) {
        m->stut.owner_bus = stut_owner;
        m->stut.frozen    = 0u;
        m->stut.wr_pos    = 0u;
        m->stut.cap_len   = 0u;
        m->stut.rd_q16    = 0u;
        m->stut.rep_gain  = 32768;
        m->stut.prev_out  = 0;
        m->stut.cur_out   = 0;
    }

    uint16_t bpm = m->bpm;
    if (bpm < S1_BPM_MIN) bpm = S1_BPM_MIN;
    if (bpm > S1_BPM_MAX) bpm = S1_BPM_MAX;
    uint32_t beat_step = ((uint32_t)bpm * 2048u) / 323u;
    uint32_t echo_dly  = echo_delay_samples(bpm, echo_cfg_snap.p[1]);
    int32_t  echo_fbk  = ((int32_t)echo_cfg_snap.p[2] * 224) >> 8;
    int32_t  echo_ton  = 24 + (((int32_t)echo_cfg_snap.p[3] * 232) >> 8);

    int8_t  voc_ch    = m->voc_ch;
    int8_t  tuner_ch  = m->tuner_ch;
    uint8_t s_root    = (m->song_root < 12u) ? m->song_root : 0u;
    uint8_t s_scale   = (m->song_scale < S1_VOC_SCL_COUNT) ? m->song_scale : (uint8_t)S1_VOC_SCL_MAJ;
    uint8_t voc_notes[S1_VOC_VOICES];
    for (uint8_t v = 0u; v < S1_VOC_VOICES; v++) {
        voc_notes[v] = (voc_ch >= 0) ? m->voc_notes[v] : 0u;
    }

    uint8_t audible_cnt = 0u;
    for (uint8_t ch = 0u; ch < S1_MAX_CH; ch++) {
        s1_mix_ch_t *c = &m->ch[ch];
        step_q16[ch]   = 0u;
        gain_l[ch]     = 0;
        gain_r[ch]     = 0;
        ch_audible[ch] = 0u;
        ch_fx_mask[ch] = 0u;
        ch_pl[ch]      = 0u;
        ch_pr[ch]      = 0u;
        ch_clip[ch]    = 0u;

        if (!c->active) continue;

        uint32_t src_rate = c->src_rate ? c->src_rate : S1_DAC_RATE;
        uint32_t target = src_rate / 86u;
        if (target < 192u) target = 192u;
        if (target > 512u) target = 512u;

        uint32_t w = c->w_idx;
        uint32_t fill = w - c->r_idx;
        if (fill > S1_RING_FRAMES) {
            c->r_idx = w - target;
            fill = target;
        }
        if (!c->primed && fill >= target) {
            c->primed  = 1u;
            c->pos_q16 = 0u;
            uint32_t idx0 = (c->r_idx & S1_RING_MASK) * 2u;
            c->prev_l = c->ring[idx0];
            c->prev_r = c->ring[idx0 + 1u];
            c->r_idx++;
            fill--;
        }
        if (!c->primed || fill == 0u) continue;

        int32_t base_step = (int32_t)(((src_rate / 100u) << 16) / 441u);
        int32_t err       = (int32_t)fill - (int32_t)target;
        c->err_ema_q4    += ((err << 4) - c->err_ema_q4) >> 3;
        int32_t avg_err   = c->err_ema_q4 >> 4;
        int32_t max_pull  = base_step >> 7; /* +-0.78% at any sample rate */
        if (max_pull < 64) max_pull = 64;
        int32_t pull = (avg_err * (base_step >> 10)) >> 5;
        if (pull > max_pull) pull = max_pull;
        else if (pull < -max_pull) pull = -max_pull;
        int32_t stp = base_step + pull;
        if (stp < 1024) stp = 1024;
        step_q16[ch] = (uint32_t)stp;

        uint8_t muted = c->mute || (any_solo && !c->solo);
        bool ramp_down = (muted || c->level == 0u) && (c->cur_gl > 0 || c->cur_gr > 0);
        bool silent_tuner = (muted || c->level == 0u) && !ramp_down && (tuner_ch == (int8_t)ch);
        if ((!muted && c->level > 0u) || ramp_down || silent_tuner) {
            if (ramp_down || silent_tuner) {
                gain_l[ch] = 0;
                gain_r[ch] = 0;
                if (silent_tuner && !c->gain_init) {
                    c->cur_gl    = 0;
                    c->cur_gr    = 0;
                    c->gain_init = 1u;
                }
            } else {
                int32_t g   = level_to_gain_q15(c->level);
                int32_t pan = c->pan;
                gain_l[ch]  = (pan > 0) ? ((g * (64 - pan)) >> 6) : g;
                gain_r[ch]  = (pan < 0) ? ((g * (64 + pan)) >> 6) : g;
                if (!c->gain_init) {
                    c->cur_gl    = gain_l[ch];
                    c->cur_gr    = gain_r[ch];
                    c->gain_init = 1u;
                }
            }
            ch_audible[ch] = 1u;
            audible_cnt++;

            /* Snapshot Stage-0 Input Strip */
            ch_in_snap[ch].in_mode   = c->in_cfg.in_mode;
            ch_in_snap[ch].phase_inv = c->in_cfg.phase_inv;
            int32_t pdb = clamp32((int32_t)c->in_cfg.pre_db, -12, 18);
            ch_in_snap[ch].pre_gain_q12 = (int32_t)k_db_q12[pdb + 12];
            uint8_t lc = c->in_cfg.low_cut;
            ch_in_snap[ch].lc_a = (lc > 0u && lc < 4u) ? k_lc_a[lc] : 0u;
            eq_snap_from_cfg(&c->eq, &ch_eq_snap[ch]);

            /* Snapshot all 16 FX slots and build bitmask once */
            uint16_t mask = 0u;
            for (uint8_t fx = 0u; fx < S1_FX_COUNT; fx++) {
                uint8_t p0 = c->fx[fx].p[0];
                ch_fx_snap[ch][fx].p[0] = p0;
                if (p0 > 0u) {
                    mask |= (uint16_t)S1_FX_BIT(fx);
                    ch_fx_snap[ch][fx].p[1] = c->fx[fx].p[1];
                    ch_fx_snap[ch][fx].p[2] = c->fx[fx].p[2];
                    ch_fx_snap[ch][fx].p[3] = c->fx[fx].p[3];
                } else {
                    ch_fx_snap[ch][fx].p[1] = 0u;
                    ch_fx_snap[ch][fx].p[2] = 0u;
                    ch_fx_snap[ch][fx].p[3] = 0u;
                }
            }
            if (c->fx_bypass) {
                /* Preserve Anti-Feedback (FB) for mic safety while bypassing creative FX */
                mask &= (uint16_t)S1_FX_BIT(S1_FX_AFB);
            }
            ch_fx_mask[ch] = mask;

            /* Snapshot effective Vocoder/Tune/Choir/Tuner config when active */
            if (voc_ch == (int8_t)ch || tuner_ch == (int8_t)ch ||
                (mask & (S1_FX_BIT(S1_FX_TUNE) | S1_FX_BIT(S1_FX_CHOIR)))) {
                s1_voc_snap_from_cfg(&ch_voc_snap[ch], &c->voc);
                if (tuner_ch == (int8_t)ch && voc_ch != (int8_t)ch &&
                    !(mask & (S1_FX_BIT(S1_FX_TUNE) | S1_FX_BIT(S1_FX_CHOIR)))) {
                    ch_voc_snap[ch].root  = 0u;
                    ch_voc_snap[ch].scale = S1_VOC_SCL_CHR;
                } else if (!ch_voc_snap[ch].key_ovr) {
                    ch_voc_snap[ch].root  = s_root;
                    ch_voc_snap[ch].scale = s_scale;
                }
            }
        }
    }

    s1_fx_snap_t m_fx_snap[S1_FX_COUNT];
    uint16_t     m_fx_mask = 0u;
    for (uint8_t fx = 0u; fx < S1_FX_MASTER_COUNT; fx++) {
        uint8_t p0 = m->master_fx[fx].p[0];
        m_fx_snap[fx].p[0] = p0;
        if (p0 > 0u) {
            m_fx_mask |= (uint16_t)S1_FX_BIT(fx);
            m_fx_snap[fx].p[1] = m->master_fx[fx].p[1];
            m_fx_snap[fx].p[2] = m->master_fx[fx].p[2];
            m_fx_snap[fx].p[3] = m->master_fx[fx].p[3];
        } else {
            m_fx_snap[fx].p[1] = 0u;
            m_fx_snap[fx].p[2] = 0u;
            m_fx_snap[fx].p[3] = 0u;
        }
    }
    if (m->master_fx_bypass) m_fx_mask = 0u;

    s1_eq_snap_t m_eq_snap;
    eq_snap_from_cfg(&m->master_eq, &m_eq_snap);

    /* Apply Master Talkover Ducker gain to non-trigger channels */
    uint8_t duck_src = m->duck.src;
    if (duck_src >= 1u && duck_src <= S1_MAX_CH && m->duck.depth > 0u && m->duck_gain_q15 < 32768) {
        int32_t dg = m->duck_gain_q15;
        for (uint8_t ch = 0u; ch < S1_MAX_CH; ch++) {
            if (ch != (uint8_t)(duck_src - 1u) && ch_audible[ch]) {
                gain_l[ch] = (gain_l[ch] * dg) >> 15;
                gain_r[ch] = (gain_r[ch] * dg) >> 15;
            }
        }
    }

    int32_t m_pot  = (!m->dac_enabled || m->master_mute) ? 0 : level_to_gain_q15(m->master_vol);
    int32_t m_trim = level_to_gain_q15(m->master_trim);
    int32_t m_gain = (m_pot * (m_trim >> 1)) >> 14; /* Q15 */
    if (m_gain > 65535) m_gain = 65535;
    int32_t m_gl   = (m->master_pan > 0) ? ((m_gain * (64 - m->master_pan)) >> 6) : m_gain;
    int32_t m_gr   = (m->master_pan < 0) ? ((m_gain * (64 + m->master_pan)) >> 6) : m_gain;
    uint8_t m_mono = m->master_mono;
    uint8_t m_lim  = m->master_lim;
    if (!m->master_gain_init) {
        m->master_cur_gl    = m_gl;
        m->master_cur_gr    = m_gr;
        m->master_gain_init = 1u;
    }
    uint16_t mpl = 0u, mpr = 0u;
    uint8_t mclip = 0u;

    /* Partition audible channels between CPU0 and CPU1 when dual-core hooks are active */
    uint8_t c0_list[S1_MAX_CH], c0_cnt = 0u;
    uint8_t c1_cnt = 0u;
    bool use_c1 = (g_c1_run != NULL && g_c1_wait != NULL && audible_cnt >= 2u);
    if (use_c1) {
        uint32_t w0 = (m_fx_mask != 0u) ? 2u : 0u;
        uint32_t w1 = 0u;
        uint8_t  seen = 0u;
        for (uint8_t ch = 0u; ch < S1_MAX_CH; ch++) {
            if (!ch_audible[ch]) continue;
            seen++;
            uint16_t fm = ch_fx_mask[ch];
            uint32_t wt = 1u;
            if (voc_ch == (int8_t)ch)          wt += 6u;
            if ((fm & S1_FX_BIT(S1_FX_TUNE)) || tuner_ch == (int8_t)ch) wt += 6u;
            if (fm & S1_FX_BIT(S1_FX_CHOIR))   wt += 6u;
            if (fm & S1_FX_BIT(S1_FX_AFB))     wt += 3u;
            if (fm & S1_FX_BIT(S1_FX_PHASER))  wt += 2u;
            if (fm & S1_FX_BIT(S1_FX_COMP))    wt += 1u;
            for (uint8_t fx = 0u; fx < S1_FX_MASTER_COUNT; fx++) {
                if (fm & S1_FX_BIT(fx)) wt++;
            }
            bool pick_c1 = (c1_cnt < 3u) && (w1 <= w0 || (c0_cnt > 0u && c1_cnt == 0u));
            if (c0_cnt == 0u && seen == audible_cnt) pick_c1 = false;
            if (pick_c1) {
                uint8_t k = c1_cnt++;
                s_c1_job.ch_id[k]              = ch;
                s_c1_job.in_snap[k].in_mode    = ch_in_snap[ch].in_mode;
                s_c1_job.in_snap[k].phase_inv  = ch_in_snap[ch].phase_inv;
                s_c1_job.in_snap[k].lc_a       = ch_in_snap[ch].lc_a;
                s_c1_job.in_snap[k].pre_gain_q12 = ch_in_snap[ch].pre_gain_q12;
                s_c1_job.eq_snap[k].g_lo         = ch_eq_snap[ch].g_lo;
                s_c1_job.eq_snap[k].g_mid        = ch_eq_snap[ch].g_mid;
                s_c1_job.eq_snap[k].g_hi         = ch_eq_snap[ch].g_hi;
                s_c1_job.eq_snap[k].f_q14        = ch_eq_snap[ch].f_q14;
                for (uint8_t fx = 0u; fx < S1_FX_COUNT; fx++) {
                    for (uint8_t p = 0u; p < S1_FX_PARAMS; p++) {
                        s_c1_job.fx_snap[k][fx].p[p] = ch_fx_snap[ch][fx].p[p];
                    }
                }
                s_c1_job.fx_mask[k]          = fm;
                s_c1_job.eff_voc[k].mix      = ch_voc_snap[ch].mix;
                s_c1_job.eff_voc[k].carrier  = ch_voc_snap[ch].carrier;
                s_c1_job.eff_voc[k].root     = ch_voc_snap[ch].root;
                s_c1_job.eff_voc[k].scale    = ch_voc_snap[ch].scale;
                s_c1_job.eff_voc[k].chord    = ch_voc_snap[ch].chord;
                s_c1_job.eff_voc[k].release  = ch_voc_snap[ch].release;
                s_c1_job.eff_voc[k].key_ovr  = ch_voc_snap[ch].key_ovr;
                s_c1_job.eff_voc[k].octave   = ch_voc_snap[ch].octave;
                s_c1_job.eff_voc[k].formant  = ch_voc_snap[ch].formant;
                s_c1_job.gain_l[k]  = gain_l[ch];
                s_c1_job.gain_r[k]  = gain_r[ch];
                s_c1_job.cur_gl[k]  = m->ch[ch].cur_gl;
                s_c1_job.cur_gr[k]  = m->ch[ch].cur_gr;
                s_c1_job.pl[k]      = 0u;
                s_c1_job.pr[k]      = 0u;
                s_c1_job.clip[k]    = 0u;
                w1 += wt;
            } else {
                c0_list[c0_cnt++] = ch;
                w0 += wt;
            }
        }
        if (c1_cnt == 0u) {
            use_c1 = false;
        } else {
            s_c1_job.m          = m;
            s_c1_job.beat_step  = beat_step;
            s_c1_job.bpm        = bpm;
            s_c1_job.stut_owner = stut_owner;
            s_c1_job.voc_ch     = voc_ch;
            s_c1_job.tuner_ch   = tuner_ch;
            for (uint8_t v = 0u; v < S1_VOC_VOICES; v++) s_c1_job.voc_notes[v] = voc_notes[v];
            s_c1_job.count      = c1_cnt;
        }
    }
    if (!use_c1) {
        for (uint8_t ch = 0u; ch < S1_MAX_CH; ch++) {
            if (ch_audible[ch]) c0_list[c0_cnt++] = ch;
        }
    }

    int32_t blk_l[S1_BLOCK_FRAMES], blk_r[S1_BLOCK_FRAMES];
    int32_t echo_blk[S1_BLOCK_FRAMES], rev_blk[S1_BLOCK_FRAMES];
    int32_t ch_l[S1_BLOCK_FRAMES], ch_r[S1_BLOCK_FRAMES];

    for (uint32_t off = 0u; off < num_frames; off += S1_BLOCK_FRAMES) {
        uint32_t n = num_frames - off;
        if (n > S1_BLOCK_FRAMES) n = S1_BLOCK_FRAMES;

        uint32_t bp_start = m->beat_phase;
        m->beat_phase = bp_start + n * beat_step;

        for (uint32_t i = 0u; i < n; i++) {
            blk_l[i]    = 0;
            blk_r[i]    = 0;
            echo_blk[i] = 0;
            rev_blk[i]  = 0;
        }

        /* Drain muted / zero-level active channels without running FX */
        for (uint8_t ch = 0u; ch < S1_MAX_CH; ch++) {
            if (step_q16[ch] > 0u && !ch_audible[ch]) {
                drain_ch_block(&m->ch[ch], &step_q16[ch], n);
            }
        }

        /* Pre-resample CPU1 channels on CPU0 (keeps ring access strictly on CPU0) */
        bool c1_dispatched = false;
        bool c1_has_work   = false;
        if (use_c1) {
            s_c1_job.n        = n;
            s_c1_job.bp_start = bp_start;
            for (uint8_t k = 0u; k < c1_cnt; k++) {
                uint8_t ch = s_c1_job.ch_id[k];
                uint32_t got = resample_ch_block(&m->ch[ch], &step_q16[ch],
                                                 NULL, NULL,
                                                 s_c1_job.in_l[k], s_c1_job.in_r[k], n);
                s_c1_job.got[k] = got;
                if (got > 0u) c1_has_work = true;
            }
            if (c1_has_work) {
                c1_dispatched = (g_c1_run(s1_c1_channel_worker, 0u) != 0);
            }
        }

        /* CPU0 resamples and processes its assigned channels in parallel */
        for (uint8_t k = 0u; k < c0_cnt; k++) {
            uint8_t ch = c0_list[k];
            uint32_t got = resample_ch_block(&m->ch[ch], &step_q16[ch], ch_l, ch_r, NULL, NULL, n);
            if (got == 0u) continue;
            process_channel_dsp(m, ch, &m->at_scratch,
                                &ch_in_snap[ch], &ch_eq_snap[ch], ch_fx_snap[ch], ch_fx_mask[ch],
                                &ch_voc_snap[ch], voc_ch, tuner_ch, voc_notes,
                                stut_owner, bpm, bp_start, beat_step,
                                gain_l[ch], gain_r[ch],
                                &m->ch[ch].cur_gl, &m->ch[ch].cur_gr,
                                ch_l, ch_r, got,
                                blk_l, blk_r, echo_blk, rev_blk,
                                &ch_pl[ch], &ch_pr[ch], &ch_clip[ch]);
        }

        /* Wait for CPU1 (or fall back locally) and merge its stereo/send buffers */
        if (use_c1 && c1_has_work) {
            if (!c1_dispatched || g_c1_wait() != 0) {
                s1_c1_channel_worker(0u);
            }
            for (uint32_t i = 0u; i < n; i++) {
                blk_l[i]    += s_c1_job.sum_l[i];
                blk_r[i]    += s_c1_job.sum_r[i];
                echo_blk[i] += s_c1_job.echo_blk[i];
                rev_blk[i]  += s_c1_job.rev_blk[i];
            }
        }

        /* Stackable Master FX on merged stereo sum */
        if (m_fx_mask != 0u) {
            apply_stack_fx_block(m_fx_snap, m_fx_mask, &m->master_dsp,
                                 blk_l, blk_r, n, bp_start, beat_step, echo_blk);
            if (stut_owner == -1) {
                stut_process_block(&m->stut, &m_fx_snap[S1_FX_STUT], bpm, blk_l, blk_r, n);
            }
            if (m_fx_mask & S1_FX_BIT(S1_FX_REVERB)) {
                int32_t rev_snd = (int32_t)m_fx_snap[S1_FX_REVERB].p[0];
                for (uint32_t i = 0u; i < n; i++) {
                    rev_blk[i] += (((blk_l[i] + blk_r[i]) >> 1) * rev_snd) >> 8;
                }
            }
        }

        /* Shared BPM-synced tape-damped dub echo return (decays smoothly after send -> 0) */
        {
            uint32_t epos = m->echo_pos;
            int32_t  elp  = m->echo_lp;
            for (uint32_t i = 0u; i < n; i++) {
                uint32_t rd_pos = (epos - echo_dly) & S1_ECHO_MASK;
                int32_t delayed = m->echo_buf[rd_pos];
                elp += ((delayed - elp) * echo_ton) >> 8;
                int32_t next_echo = clamp32(echo_blk[i] + ((elp * echo_fbk) >> 8), -32768, 32767);
                m->echo_buf[epos] = (int16_t)next_echo;
                epos = (epos + 1u) & S1_ECHO_MASK;
                if (elp != 0) {
                    int32_t wet = (elp * 180) >> 8;
                    blk_l[i] += wet;
                    blk_r[i] += wet;
                }
            }
            m->echo_pos = epos;
            m->echo_lp  = elp;
        }

        /* Shared stereo Reverb return (decays naturally after send -> 0) */
        {
            uint32_t rev_nz = 0u;
            for (uint32_t i = 0u; i < n; i++) rev_nz |= (uint32_t)rev_blk[i];
            if (rev_nz != 0u || m->rev.tail_cnt > 0u) {
                reverb_process_block(&m->rev, &rev_cfg_snap, rev_blk, blk_l, blk_r, n);
            }
        }

        /* Master 3-band EQ (flat = bypass) */
        apply_eq_block(&m_eq_snap, &m->master_eq_st, blk_l, blk_r, n);

        /* Master output stage + optional mono fold + fade + Q23 soft limiter + click-free slew */
        {
            int32_t  m_cgl    = m->master_cur_gl;
            int32_t  m_cgr    = m->master_cur_gr;
            bool     m_slew   = (m_cgl != m_gl || m_cgr != m_gr);
            int32_t  m_gl_h   = m_cgl >> 1;
            int32_t  m_gr_h   = m_cgr >> 1;
            int32_t  fade_q20 = m->master_fade_q20;
            int32_t  fade_tgt = m->master_fade_out ? 0 : (1 << 20);
            int32_t  drv      = 256 + (int32_t)m_lim;
            int32_t *outp     = out_q23_lr + off * 2u;
            for (uint32_t i = 0u; i < n; i++) {
                if (m_slew) {
                    if (m_cgl < m_gl) { m_cgl += 192; if (m_cgl > m_gl) m_cgl = m_gl; }
                    else if (m_cgl > m_gl) { m_cgl -= 192; if (m_cgl < m_gl) m_cgl = m_gl; }
                    if (m_cgr < m_gr) { m_cgr += 192; if (m_cgr > m_gr) m_cgr = m_gr; }
                    else if (m_cgr > m_gr) { m_cgr -= 192; if (m_cgr < m_gr) m_cgr = m_gr; }
                    m_gl_h = m_cgl >> 1;
                    m_gr_h = m_cgr >> 1;
                    if (m_cgl == m_gl && m_cgr == m_gr) m_slew = false;
                }
                if (fade_q20 < fade_tgt) {
                    fade_q20 += 8;
                    if (fade_q20 > fade_tgt) fade_q20 = fade_tgt;
                } else if (fade_q20 > fade_tgt) {
                    fade_q20 -= 8;
                    if (fade_q20 < fade_tgt) fade_q20 = fade_tgt;
                }
                int32_t sl = blk_l[i], sr = blk_r[i];
                if (m_mono) {
                    int32_t mm = (sl + sr) >> 1;
                    sl = mm;
                    sr = mm;
                }
                sl = clamp32(sl, -65535, 65535);
                sr = clamp32(sr, -65535, 65535);
                int32_t out_l = (sl * m_gl_h) >> 6;
                int32_t out_r = (sr * m_gr_h) >> 6;
                if (m_lim > 0u) {
                    out_l = ((out_l >> 4) * drv) >> 4;
                    out_r = ((out_r >> 4) * drv) >> 4;
                }
                if (fade_q20 < (1 << 20)) {
                    int32_t fg13 = fade_q20 >> 7; /* 0..8192 */
                    out_l = ((out_l >> 8) * fg13) >> 5;
                    out_r = ((out_r >> 8) * fg13) >> 5;
                }
                out_l = soft_clip_q23(out_l, &mclip);
                out_r = soft_clip_q23(out_r, &mclip);
                outp[i * 2u]      = out_l;
                outp[i * 2u + 1u] = out_r;

                uint16_t aml = abs16(out_l >> 8), amr = abs16(out_r >> 8);
                if (aml > mpl) mpl = aml;
                if (amr > mpr) mpr = amr;
            }
            m->master_cur_gl   = m_cgl;
            m->master_cur_gr   = m_cgr;
            m->master_fade_q20 = fade_q20;
        }
    }

    if (use_c1) {
        for (uint8_t k = 0u; k < c1_cnt; k++) {
            uint8_t ch = s_c1_job.ch_id[k];
            m->ch[ch].cur_gl = s_c1_job.cur_gl[k];
            m->ch[ch].cur_gr = s_c1_job.cur_gr[k];
            if (s_c1_job.pl[k] > ch_pl[ch]) ch_pl[ch] = s_c1_job.pl[k];
            if (s_c1_job.pr[k] > ch_pr[ch]) ch_pr[ch] = s_c1_job.pr[k];
            if (s_c1_job.clip[k]) ch_clip[ch] = 1u;
        }
    }
    for (uint8_t ch = 0u; ch < S1_MAX_CH; ch++) {
        if (ch_pl[ch] > m->ch[ch].peak_l) m->ch[ch].peak_l = ch_pl[ch];
        if (ch_pr[ch] > m->ch[ch].peak_r) m->ch[ch].peak_r = ch_pr[ch];
        if (ch_clip[ch]) m->ch[ch].clip = 15u;
    }
    if (mpl > m->master_peak_l) m->master_peak_l = mpl;
    if (mpr > m->master_peak_r) m->master_peak_r = mpr;
    if (mclip) m->master_clip = 10u;

    /* Update Master Talkover Ducker envelope & smoothed gain for next render */
    if (duck_src >= 1u && duck_src <= S1_MAX_CH && m->duck.depth > 0u) {
        uint8_t kch = (uint8_t)(duck_src - 1u);
        int32_t kpk = (int32_t)((ch_pl[kch] > ch_pr[kch]) ? ch_pl[kch] : ch_pr[kch]);
        if (kpk > m->duck_env) {
            m->duck_env += (kpk - m->duck_env) >> 1;
        } else {
            int32_t rsh = 2 + (int32_t)(m->duck.rel >> 5);
            m->duck_env += (kpk - m->duck_env) >> rsh;
        }
        int32_t thr = 16000 - (((int32_t)m->duck.thresh * 15000) >> 8);
        if (thr < 800) thr = 800;
        int32_t u = 255 - (int32_t)m->duck.depth;
        int32_t min_g = 2068 + ((u * u * 30700) >> 16);
        int32_t tgt_g = (m->ch[kch].active && m->duck_env > thr) ? min_g : 32768;
        int32_t dg = m->duck_gain_q15;
        if (dg > tgt_g) {
            dg -= 3072;
            if (dg < tgt_g) dg = tgt_g;
        } else if (dg < tgt_g) {
            int32_t rel_step = 128 + (((255 - (int32_t)m->duck.rel) * 3584) >> 8);
            dg += rel_step;
            if (dg > tgt_g) dg = tgt_g;
        }
        m->duck_gain_q15 = dg;
        m->duck_active   = (dg < 31000) ? 1u : 0u;
    } else {
        m->duck_env = 0;
        if (m->duck_gain_q15 < 32768) {
            m->duck_gain_q15 += 2048;
            if (m->duck_gain_q15 > 32768) m->duck_gain_q15 = 32768;
        }
        m->duck_active = 0u;
    }
}

static void meter_hold_step(uint16_t peak, volatile uint16_t *hold, uint8_t *cnt) {
    if (peak >= *hold) {
        *hold = peak;
        *cnt  = 30u;
    } else if (*cnt > 0u) {
        (*cnt)--;
    } else {
        *hold = (uint16_t)((*hold * 7u) / 8u);
    }
}

void s1_mixer_meter_tick(s1_mixer_t *m) {
    if (!m) return;
    for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
        meter_hold_step(m->ch[ch].peak_l, &m->ch[ch].peak_hold_l, &m->ch[ch].hold_cnt_l);
        meter_hold_step(m->ch[ch].peak_r, &m->ch[ch].peak_hold_r, &m->ch[ch].hold_cnt_r);
        m->ch[ch].peak_l = (uint16_t)((m->ch[ch].peak_l * 7u) / 8u);
        m->ch[ch].peak_r = (uint16_t)((m->ch[ch].peak_r * 7u) / 8u);
        if (m->ch[ch].clip > 0u) m->ch[ch].clip--;
    }
    meter_hold_step(m->master_peak_l, &m->master_hold_l, &m->master_hold_cnt_l);
    meter_hold_step(m->master_peak_r, &m->master_hold_r, &m->master_hold_cnt_r);
    m->master_peak_l = (uint16_t)((m->master_peak_l * 7u) / 8u);
    m->master_peak_r = (uint16_t)((m->master_peak_r * 7u) / 8u);
    if (m->master_clip > 0u) m->master_clip--;
}

const char *s1_fx_name(uint8_t fx_id) {
    static const char *const k_names[S1_FX_COUNT] = {
        "LPF", "HPF", "CRUSH", "DRIVE", "GATE", "TREM", "MONO", "KILL",
        "ECHO", "REVERB", "COMP", "PHASER", "STUT", "TUNE", "CHOIR", "ANTI-FB"
    };
    return (fx_id < S1_FX_COUNT) ? k_names[fx_id] : "---";
}

const char *s1_fx_tag(uint8_t fx_id) {
    static const char *const k_tags[S1_FX_COUNT] = {
        "LP", "HP", "CR", "DR", "GT", "TR", "MN", "KL",
        "EC", "RV", "CP", "PH", "ST", "TN", "CH", "FB"
    };
    return (fx_id < S1_FX_COUNT) ? k_tags[fx_id] : "--";
}

const char *s1_fx_param_name(uint8_t fx_id, uint8_t param_idx) {
    static const char *const k_p[S1_FX_COUNT][S1_FX_PARAMS] = {
        [S1_FX_LPF]    = { "AMT", "RES", "DRV", "MIX" },
        [S1_FX_HPF]    = { "AMT", "SLP", "AIR", "MIX" },
        [S1_FX_CRUSH]  = { "AMT", "BIT", "DEC", "TON" },
        [S1_FX_DRIVE]  = { "AMT", "TON", "ASY", "MIX" },
        [S1_FX_GATE]   = { "AMT", "DIV", "DTY", "SMH" },
        [S1_FX_TREM]   = { "AMT", "DIV", "PAN", "SHP" },
        [S1_FX_MONO]   = { "AMT", "BAS", "BAL", "SID" },
        [S1_FX_KILL]   = { "AMT", "MOD", "FRQ", "MIX" },
        [S1_FX_ECHO]   = { "SND", "DIV", "FBK", "TON" },
        [S1_FX_REVERB] = { "SND", "DEC", "DMP", "PRE" },
        [S1_FX_COMP]   = { "AMT", "THR", "PMP", "MUP" },
        [S1_FX_PHASER] = { "AMT", "RAT", "FBK", "CLR" },
        [S1_FX_STUT]   = { "AMT", "DIV", "PIT", "DEC" },
        [S1_FX_TUNE]   = { "MIX", "SPD", "HUM", "FLX" },
        [S1_FX_CHOIR]  = { "MIX", "VOI", "SPR", "MOD" },
        [S1_FX_AFB]    = { "AMT", "GAT", "SHF", "HPF" },
    };
    return (fx_id < S1_FX_COUNT && param_idx < S1_FX_PARAMS) ? k_p[fx_id][param_idx] : "---";
}

void s1_fx_format_param(uint8_t fx_id, uint8_t param_idx, uint8_t val, char *out, size_t cap) {
    if (!out || cap == 0u) return;
    if ((fx_id == S1_FX_GATE || fx_id == S1_FX_STUT) && param_idx == 1u) {
        static const char *const k_gdiv[4] = { "1/4", "1/8", "1/16", "1/32" };
        snprintf(out, cap, "%s", k_gdiv[val >> 6]);
        return;
    }
    if (fx_id == S1_FX_TREM && param_idx == 1u) {
        static const char *const k_tdiv[4] = { "1/2", "1/4", "1/8", "1/16" };
        snprintf(out, cap, "%s", k_tdiv[val >> 6]);
        return;
    }
    if (fx_id == S1_FX_KILL && param_idx == 1u) {
        static const char *const k_kmod[4] = { "FULL", "LOW", "MID", "HI" };
        snprintf(out, cap, "%s", k_kmod[val >> 6]);
        return;
    }
    if (fx_id == S1_FX_ECHO && param_idx == 1u) {
        const char *d = (val < 51u) ? "1/16" : (val < 102u) ? "1/12" :
                        (val < 153u) ? "1/8" : (val < 204u) ? "3/16" : "1/4";
        snprintf(out, cap, "%s", d);
        return;
    }
    if (fx_id == S1_FX_REVERB && param_idx == 3u) {
        unsigned ms = (unsigned)(((uint32_t)val * 45u + 127u) / 255u);
        snprintf(out, cap, "%ums", ms);
        return;
    }
    if (fx_id == S1_FX_PHASER && param_idx == 1u) {
        /* ~0.15..6.0 Hz */
        unsigned tenths = 1u + (unsigned)(((uint32_t)val * 59u + 127u) / 255u);
        snprintf(out, cap, "%u.%uH", tenths / 10u, tenths % 10u);
        return;
    }
    if (fx_id == S1_FX_STUT && param_idx == 2u) {
        unsigned tenths = (val < 128u)
                              ? (5u + ((uint32_t)val * 5u + 64u) / 128u)
                              : (10u + ((uint32_t)(val - 128u) * 10u + 63u) / 127u);
        snprintf(out, cap, "%u.%ux", tenths / 10u, tenths % 10u);
        return;
    }
    if (fx_id == S1_FX_TUNE && param_idx == 1u) {
        unsigned ms = (unsigned)(((uint32_t)val * 100u + 127u) / 255u);
        snprintf(out, cap, "%ums", ms);
        return;
    }
    if (fx_id == S1_FX_CHOIR && param_idx == 1u) {
        snprintf(out, cap, "%s", s1_cho_voicing_name((uint8_t)(val >> 5)));
        return;
    }
    if (fx_id == S1_FX_AFB && param_idx == 2u) {
        /* 0..12.0 Hz displayed as e.g. "+6.0" */
        unsigned tenths = (unsigned)(((uint32_t)val * 120u + 127u) / 255u);
        snprintf(out, cap, "+%u.%u", tenths / 10u, tenths % 10u);
        return;
    }
    snprintf(out, cap, "%u%%", (unsigned)(((int)val * 100 + 127) / 255));
}

const char *s1_in_mode_name(uint8_t mode) {
    static const char *const k_modes[S1_IN_MODE_COUNT] = { "ST", "L", "R", "L+R" };
    return (mode < S1_IN_MODE_COUNT) ? k_modes[mode] : "ST";
}

const char *s1_low_cut_name(uint8_t lc) {
    static const char *const k_lc[4] = { "OFF", "80H", "120H", "180H" };
    return (lc < 4u) ? k_lc[lc] : "OFF";
}

void s1_eq_format_frq(uint8_t frq, char *out, size_t cap) {
    static const char *const k_names[16] = {
        "250H", "301H", "362H", "435H", "524H", "630H", "758H", "912H",
        "1.1K", "1.3K", "1.6K", "1.9K", "2.3K", "2.8K", "3.3K", "4.0K"
    };
    if (!out || cap == 0u) return;
    snprintf(out, cap, "%s", k_names[frq >> 4]);
}

void s1_duck_format_rel(uint8_t rel, char *out, size_t cap) {
    if (!out || cap == 0u) return;
    uint32_t ms = 50u + (((uint32_t)rel * 1450u + 127u) / 255u);
    if (ms >= 1000u) {
        uint32_t tenths = (ms + 50u) / 100u;
        snprintf(out, cap, "%u.%us", (unsigned)(tenths / 10u), (unsigned)(tenths % 10u));
    } else {
        snprintf(out, cap, "%um", (unsigned)ms);
    }
}
