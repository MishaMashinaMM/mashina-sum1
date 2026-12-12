/* SPDX-License-Identifier: MPL-2.0 */
#include "s1_mixer.h"
#include <stdio.h>
#include <string.h>

_Static_assert(sizeof(s1_mixer_t) < 92000u, "s1_mixer_t must fit FM-1 SRAM budget");

static inline int32_t clamp32(int32_t v, int32_t lo, int32_t hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

static inline uint16_t abs16(int32_t v) {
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

static inline int32_t sin_q15(uint32_t ph32) {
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

static inline int32_t cos_q15(uint32_t ph32) {
    return sin_q15(ph32 + 0x40000000u);
}

/* Soft saturation curve on Q15 [-32768..32767] */
static inline int32_t soft_clip_q15(int32_t x) {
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
static inline int32_t soft_clip_q23(int32_t x, uint8_t *clipped) {
    const int32_t knee = 6291456;
    const int32_t lim  = 8388607;
    int32_t ax = (x < 0) ? -x : x;
    if (ax <= knee) return x;
    if (clipped) *clipped = 1u;
    if (ax >= 24000000) return (x < 0) ? -lim : lim;
    uint32_t num = (uint32_t)(ax - knee);
    uint32_t den = num + 2097152u;
    uint32_t add = ((num >> 4) * (2097151u >> 10)) / ((den >> 14) ? (den >> 14) : 1u);
    int32_t y = knee + (int32_t)add;
    if (y > lim) y = lim;
    return (x < 0) ? -y : y;
}

/* Quadratic gain taper: level 0..255 -> Q15 gain (200 ~= 1.0 unity, 255 ~= +4.2 dB) */
static inline int32_t level_to_gain_q15(uint8_t lvl) {
    uint32_t sq = (uint32_t)lvl * (uint32_t)lvl;
    return (int32_t)((sq * 819u) >> 10);
}

/* 2nd-order all-pass step: y[n] = a*(x[n] - y[n-2]) + x[n-2] (a in Q15) */
static inline int32_t ap2_step(s1_ap2_t *s, int32_t x, int32_t a_q15) {
    int32_t d = clamp32(x - s->y2, -65535, 65535);
    int32_t y = (((a_q15 >> 1) * d) >> 14) + s->x2;
    s->x2 = s->x1;
    s->x1 = x;
    s->y2 = s->y1;
    s->y1 = y;
    return y;
}

/* Per-channel Anti-Feedback stage:
 *   p[0] = AMT (0=OFF, 1..255 = wet intensity)
 *   p[1] = GAT (noise gate threshold; ducks idle room bleed by -36 dB)
 *   p[2] = SHF (Bode/Hilbert frequency shift 0..12 Hz; breaks acoustic phase lock)
 *   p[3] = HPF (rumble high-pass 60..300 Hz) */
static void apply_afb_sample(const s1_fx_slot_t *cfg, s1_afb_state_t *st,
                             int32_t *pl, int32_t *pr) {
    uint8_t amt = cfg->p[0];
    if (amt == 0u) return;

    int32_t l = *pl, r = *pr;
    int32_t dry_l = l, dry_r = r;

    /* 1. High-pass rumble cut (alpha ~4..24 in Q8 -> ~100..650 Hz gentle slope) */
    uint8_t hpf_p = cfg->p[3];
    if (hpf_p > 0u) {
        int32_t a = 2 + ((int32_t)hpf_p >> 4); /* 2..17 */
        st->hpf_l += ((l - st->hpf_l) * a) >> 8;
        st->hpf_r += ((r - st->hpf_r) * a) >> 8;
        l -= st->hpf_l;
        r -= st->hpf_r;
    }

    /* 2. Fast Noise Gate (prevents silent-room speaker bleed from starting feedback) */
    uint8_t gat_p = cfg->p[1];
    if (gat_p > 0u) {
        int32_t pk = (l < 0 ? -l : l);
        int32_t pr_abs = (r < 0 ? -r : r);
        if (pr_abs > pk) pk = pr_abs;
        if (pk > st->env) {
            st->env += (pk - st->env) >> 4;   /* fast attack ~0.5 ms */
        } else {
            st->env += (pk - st->env) >> 10;  /* smooth release ~23 ms */
        }
        int32_t thresh = (int32_t)gat_p * 16; /* 0..4080 Q15 (-60..-18 dBFS) */
        int32_t tgt = (st->env >= thresh) ? 32768 : 512; /* open vs -36 dB floor */
        if (tgt > st->gate_gain) {
            st->gate_gain += (tgt - st->gate_gain) >> 5;
        } else {
            st->gate_gain += (tgt - st->gate_gain) >> 9;
        }
        l = (l * st->gate_gain) >> 15;
        r = (r * st->gate_gain) >> 15;
    }

    /* 3. Bode/Hilbert upward frequency shifter (+0..12 Hz breaks feedback phase coherence) */
    uint8_t shf_p = cfg->p[2];
    if (shf_p > 0u) {
        int32_t mono = (l + r) >> 1;
        /* Olli Niemitalo 4-stage wideband 90-deg Hilbert coefficients (Q15) */
        int32_t qa = ap2_step(&st->a2, ap2_step(&st->a1, mono, 5300), 24020);
        int32_t i_sig = st->a_dly;
        st->a_dly = qa;
        int32_t q_sig = ap2_step(&st->b2, ap2_step(&st->b1, mono, 15709), 28712);

        st->osc_phase += (uint32_t)shf_p * 4583u; /* 0..12.0 Hz @ 44.1 kHz */
        int32_t cs = cos_q15(st->osc_phase);
        int32_t sn = sin_q15(st->osc_phase);
        int32_t shifted = ((i_sig * cs) - (q_sig * sn)) >> 15;
        /* Preserve stereo side difference lightly while shifting the mono feedback loop */
        int32_t side = (l - r) >> 2;
        l = clamp32(shifted + side, -32768, 32767);
        r = clamp32(shifted - side, -32768, 32767);
    }

    /* Dry/wet crossfade controlled by K1:AMT (255 = 100% processed) */
    if (amt < 255u) {
        int32_t w = (int32_t)amt;
        int32_t d = 255 - w;
        l = (dry_l * d + l * w) >> 8;
        r = (dry_r * d + r * w) >> 8;
    }
    *pl = l;
    *pr = r;
}

/* Apply all 9 stackable 4-parameter FX to one stereo Q15 sample pair */
static void apply_stack_fx(const s1_fx_slot_t fx[S1_FX_COUNT], s1_dsp_state_t *st,
                           int32_t *pl, int32_t *pr, uint32_t beat_phase,
                           int32_t *echo_send) {
    int32_t l = clamp32(*pl, -65535, 65535), r = clamp32(*pr, -65535, 65535);

    /* 1. LPF (AMT=cutoff sweep, RES=slope/feedback, DRV=warmth, MIX=wet/dry) */
    if (fx[S1_FX_LPF].p[0] > 0u) {
        uint8_t amt = fx[S1_FX_LPF].p[0];
        uint8_t res = fx[S1_FX_LPF].p[1];
        uint8_t drv = fx[S1_FX_LPF].p[2];
        uint8_t mix = fx[S1_FX_LPF].p[3];
        int32_t a = 240 - (((int32_t)amt * 233) >> 8); /* 240 (open) .. 8 (deep) */
        if (a < 6) a = 6;
        int32_t in_l = l, in_r = r;
        if (drv > 0u) {
            int32_t g = 256 + (int32_t)drv * 2;
            in_l = soft_clip_q15((in_l * g) >> 8);
            in_r = soft_clip_q15((in_r * g) >> 8);
        }
        /* Subtle 2-pole resonant ladder approximation */
        int32_t fb = ((int32_t)res * 96) >> 8; /* max 0.375 Q8 (always stable) */
        int32_t dl = clamp32(in_l - (((st->lp2_l - st->lp1_l) * fb) >> 8), -40000, 40000);
        int32_t dr = clamp32(in_r - (((st->lp2_r - st->lp1_r) * fb) >> 8), -40000, 40000);
        st->lp1_l += ((dl - st->lp1_l) * a) >> 8;
        st->lp1_r += ((dr - st->lp1_r) * a) >> 8;
        st->lp2_l += ((st->lp1_l - st->lp2_l) * a) >> 8;
        st->lp2_r += ((st->lp1_r - st->lp2_r) * a) >> 8;
        int32_t wl = (res > 64u) ? st->lp2_l : st->lp1_l;
        int32_t wr = (res > 64u) ? st->lp2_r : st->lp1_r;
        l = (l * (255 - mix) + wl * mix) >> 8;
        r = (r * (255 - mix) + wr * mix) >> 8;
    } else {
        st->lp1_l = st->lp2_l = l;
        st->lp1_r = st->lp2_r = r;
    }

    /* 2. HPF (AMT=cutoff sweep, SLP=2-pole steepness, AIR=high boost, MIX=wet/dry) */
    if (fx[S1_FX_HPF].p[0] > 0u) {
        uint8_t amt = fx[S1_FX_HPF].p[0];
        uint8_t slp = fx[S1_FX_HPF].p[1];
        uint8_t air = fx[S1_FX_HPF].p[2];
        uint8_t mix = fx[S1_FX_HPF].p[3];
        int32_t a = 4 + (((int32_t)amt * 191) >> 8);
        st->hp1_l += ((l - st->hp1_l) * a) >> 8;
        st->hp1_r += ((r - st->hp1_r) * a) >> 8;
        int32_t wl = l - st->hp1_l;
        int32_t wr = r - st->hp1_r;
        if (slp > 64u) {
            st->hp2_l += ((wl - st->hp2_l) * a) >> 8;
            st->hp2_r += ((wr - st->hp2_r) * a) >> 8;
            int32_t wl2 = wl - st->hp2_l;
            int32_t wr2 = wr - st->hp2_r;
            wl = (wl * (255 - slp) + wl2 * slp) >> 8;
            wr = (wr * (255 - slp) + wr2 * slp) >> 8;
        }
        if (air > 0u) {
            wl += (wl * (int32_t)air) >> 9;
            wr += (wr * (int32_t)air) >> 9;
        }
        l = (l * (255 - mix) + wl * mix) >> 8;
        r = (r * (255 - mix) + wr * mix) >> 8;
    } else {
        st->hp1_l = st->hp2_l = l;
        st->hp1_r = st->hp2_r = r;
    }

    /* 3. CRUSH (AMT=mix, BIT=bitcrush depth, DEC=sample-rate decimation, TON=post-LPF) */
    if (fx[S1_FX_CRUSH].p[0] > 0u) {
        uint8_t amt = fx[S1_FX_CRUSH].p[0];
        uint8_t bit = fx[S1_FX_CRUSH].p[1];
        uint8_t dec = fx[S1_FX_CRUSH].p[2];
        uint8_t ton = fx[S1_FX_CRUSH].p[3];
        uint8_t hold_n = (uint8_t)(1u + (dec >> 4)); /* 1..16x downsample */
        uint8_t shift  = (uint8_t)(((uint32_t)bit * 13u) >> 8); /* 0..12 bits dropped */
        if (shift > 12u) shift = 12u;
        int32_t mask   = ~((1 << shift) - 1);
        if (++st->hold_cnt >= hold_n) {
            st->hold_cnt = 0u;
            st->hold_l = (int16_t)(clamp32(l, -32768, 32767) & mask);
            st->hold_r = (int16_t)(clamp32(r, -32768, 32767) & mask);
        }
        int32_t wl = st->hold_l, wr = st->hold_r;
        int32_t ta = 16 + (((int32_t)ton * 241) >> 8);
        st->crs_lp_l += ((wl - st->crs_lp_l) * ta) >> 8;
        st->crs_lp_r += ((wr - st->crs_lp_r) * ta) >> 8;
        l = (l * (255 - amt) + st->crs_lp_l * amt) >> 8;
        r = (r * (255 - amt) + st->crs_lp_r * amt) >> 8;
    }

    /* 4. DRIVE (AMT=gain, TON=post tone, ASY=asymmetric bias, MIX=wet/dry) */
    if (fx[S1_FX_DRIVE].p[0] > 0u) {
        uint8_t amt = fx[S1_FX_DRIVE].p[0];
        uint8_t ton = fx[S1_FX_DRIVE].p[1];
        uint8_t asy = fx[S1_FX_DRIVE].p[2];
        uint8_t mix = fx[S1_FX_DRIVE].p[3];
        int32_t g    = 256 + (int32_t)amt * 4; /* 1.0x .. 5.0x */
        int32_t bias = (int32_t)asy * 24;
        int32_t wl = soft_clip_q15(((l * g) >> 8) + bias) - (bias >> 2);
        int32_t wr = soft_clip_q15(((r * g) >> 8) + bias) - (bias >> 2);
        int32_t ta = 24 + (((int32_t)ton * 233) >> 8);
        st->drv_lp_l += ((wl - st->drv_lp_l) * ta) >> 8;
        st->drv_lp_r += ((wr - st->drv_lp_r) * ta) >> 8;
        l = (l * (255 - mix) + st->drv_lp_l * mix) >> 8;
        r = (r * (255 - mix) + st->drv_lp_r * mix) >> 8;
    }

    /* 5. GATE (BPM-synced rhythmic chop: AMT=depth, DIV=1/4..1/32, DTY=duty, SMH=smooth) */
    if (fx[S1_FX_GATE].p[0] > 0u) {
        uint8_t amt = fx[S1_FX_GATE].p[0];
        uint8_t div = fx[S1_FX_GATE].p[1] >> 6; /* 0=1/4, 1=1/8, 2=1/16, 3=1/32 */
        uint8_t dty = fx[S1_FX_GATE].p[2];      /* 0..255 -> ~15..85% open */
        uint8_t smh = fx[S1_FX_GATE].p[3];
        uint32_t ph = (beat_phase >> (16u - div)) & 255u;
        uint32_t open_w = 38u + (((uint32_t)dty * 180u) >> 8);
        int32_t closed_lvl = (int32_t)(((uint32_t)(255u - amt) * 32896u) >> 8);
        int32_t tgt = (ph < open_w) ? 32768 : closed_lvl;
        int32_t sh  = 3 + (smh >> 6); /* 3..6 -> ~0.2..1.5 ms edge */
        st->gate_env += (tgt - st->gate_env) >> sh;
        int32_t ge = st->gate_env >> 1;
        l = (l * ge) >> 14;
        r = (r * ge) >> 14;
    } else {
        st->gate_env = 32768;
    }

    /* 6. TREM (BPM auto-pan / tremolo: AMT=depth, DIV=1/2..1/16, PAN=spread, SHP=tri..sq) */
    if (fx[S1_FX_TREM].p[0] > 0u) {
        uint8_t amt = fx[S1_FX_TREM].p[0];
        uint8_t div = fx[S1_FX_TREM].p[1] >> 6; /* 0=1/2, 1=1/4, 2=1/8, 3=1/16 */
        uint8_t pan = fx[S1_FX_TREM].p[2];      /* 0=mono trem, 255=full ping-pong */
        uint8_t shp = fx[S1_FX_TREM].p[3];
        uint32_t ph = (beat_phase >> (17u - div)) & 255u;
        int32_t tri = (ph < 128u) ? (int32_t)(ph * 2u) : (int32_t)((255u - ph) * 2u);
        int32_t sq  = (ph < 128u) ? 255 : 0;
        int32_t mod_l = (tri * (255 - shp) + sq * shp) >> 8;
        int32_t mod_r = (mod_l * (255 - pan) + (255 - mod_l) * pan) >> 8;
        int32_t gl = 256 - (((255 - mod_l) * (int32_t)amt) >> 8);
        int32_t gr = 256 - (((255 - mod_r) * (int32_t)amt) >> 8);
        l = (l * gl) >> 8;
        r = (r * gr) >> 8;
    }

    /* 7. MONO / WIDTH (AMT=mono collapse, BAS=bass mono, BAL=L/R balance, SID=width) */
    if (fx[S1_FX_MONO].p[0] > 0u) {
        uint8_t amt = fx[S1_FX_MONO].p[0];
        uint8_t bas = fx[S1_FX_MONO].p[1];
        uint8_t bal = fx[S1_FX_MONO].p[2];
        int32_t mid = (l + r) >> 1;
        int32_t side = (l - r) >> 1;
        if (bas > 0u) {
            int32_t a = 6 + (bas >> 4);
            st->mono_lp_l += ((side - st->mono_lp_l) * a) >> 8;
            side -= st->mono_lp_l; /* collapse low-end side to mono */
        }
        side = (side * (255 - amt)) >> 8;
        l = mid + side;
        r = mid - side;
        int32_t b = (int32_t)bal - 128;
        if (b > 0)      l = (l * (128 - b)) >> 7;
        else if (b < 0) r = (r * (128 + b)) >> 7;
    }

    /* 8. KILL / DJ CUT (AMT=cut depth, MOD=FULL/LOW/MID/HI, FRQ=crossover, MIX=wet) */
    if (fx[S1_FX_KILL].p[0] > 0u) {
        uint8_t amt = fx[S1_FX_KILL].p[0];
        uint8_t mod = fx[S1_FX_KILL].p[1] >> 6; /* 0=FULL, 1=LOW, 2=MID, 3=HIGH */
        uint8_t frq = fx[S1_FX_KILL].p[2];
        int32_t al = 12 + (frq >> 3); /* low split */
        int32_t ah = 60 + (frq >> 1); /* high split */
        if (ah > 220) ah = 220;
        st->kill_lp_l += ((l - st->kill_lp_l) * al) >> 8;
        st->kill_lp_r += ((r - st->kill_lp_r) * al) >> 8;
        st->kill_hp_l += ((l - st->kill_hp_l) * ah) >> 8;
        st->kill_hp_r += ((r - st->kill_hp_r) * ah) >> 8;
        int32_t cut_l, cut_r;
        if (mod == 0u)      { cut_l = l; cut_r = r; }                                    /* FULL */
        else if (mod == 1u) { cut_l = st->kill_lp_l; cut_r = st->kill_lp_r; }            /* LOW */
        else if (mod == 2u) { cut_l = st->kill_hp_l - st->kill_lp_l; cut_r = st->kill_hp_r - st->kill_lp_r; } /* MID */
        else                { cut_l = l - st->kill_hp_l; cut_r = r - st->kill_hp_r; }    /* HIGH */
        int32_t km = (int32_t)amt + ((int32_t)amt >> 7); /* 0..256 */
        l -= (cut_l * km) >> 8;
        r -= (cut_r * km) >> 8;
    }

    /* 9. ECHO send (SND=send level, DIV/FBK/TON handled by shared echo bus) */
    if (echo_send && fx[S1_FX_ECHO].p[0] > 0u) {
        int32_t mono = (l + r) >> 1;
        *echo_send += (mono * (int32_t)fx[S1_FX_ECHO].p[0]) >> 8;
    }

    /* 10. REVERB send handled at channel post-fader & Master bus */

    /* 11. COMP / PUMP (AMT=blend, THR=threshold, PMP=BPM sidechain duck, MUP=makeup gain) */
    if (fx[S1_FX_COMP].p[0] > 0u) {
        uint8_t amt   = fx[S1_FX_COMP].p[0];
        uint8_t thr_p = fx[S1_FX_COMP].p[1];
        uint8_t pmp_p = fx[S1_FX_COMP].p[2];
        uint8_t mup_p = fx[S1_FX_COMP].p[3];

        int32_t al = (l < 0) ? -l : l;
        int32_t ar = (r < 0) ? -r : r;
        int32_t pk = (al > ar) ? al : ar;
        if (pk > st->comp_env) st->comp_env += (pk - st->comp_env) >> 4;
        else                   st->comp_env += (pk - st->comp_env) >> 9;

        int32_t thr = 24000 - (((int32_t)thr_p * 21500) >> 8);
        if (thr < 2500) thr = 2500;
        int32_t tgt_g = 32768;
        if (st->comp_env > thr && st->comp_env > 0) {
            int32_t out_env = thr + ((st->comp_env - thr) >> 2); /* 4:1 ratio */
            tgt_g = (int32_t)(((int64_t)out_env * 32768) / st->comp_env);
        }
        tgt_g = 32768 - (((32768 - tgt_g) * (int32_t)amt) >> 8);
        if (tgt_g < st->comp_gain) st->comp_gain += (tgt_g - st->comp_gain) >> 4;
        else                       st->comp_gain += (tgt_g - st->comp_gain) >> 8;

        int32_t mup_q8 = 256 + (((int32_t)mup_p * (int32_t)amt * 3) >> 8); /* 1.0x..4.0x */
        int32_t pump_q8 = 256;
        if (pmp_p > 0u) {
            uint32_t ph  = (beat_phase >> 16) & 255u;
            int32_t  inv = 255 - (int32_t)ph;
            int32_t  dk  = ((int32_t)pmp_p * inv * inv) >> 16;
            pump_q8 = 256 - ((dk * (int32_t)amt) >> 8);
            if (pump_q8 < 16) pump_q8 = 16;
        }
        int32_t g_q15 = (int32_t)(((int64_t)st->comp_gain * mup_q8 * pump_q8) >> 16);
        l = soft_clip_q15((int32_t)(((int64_t)l * g_q15) >> 15));
        r = soft_clip_q15((int32_t)(((int64_t)r * g_q15) >> 15));
    } else {
        st->comp_env  = 0;
        st->comp_gain = 32768;
    }

    /* 12. PHASER (4-stage stereo allpass: AMT=depth/mix, RAT=LFO rate, FBK=resonance, CLR=center) */
    if (fx[S1_FX_PHASER].p[0] > 0u) {
        uint8_t amt = fx[S1_FX_PHASER].p[0];
        uint8_t rat = fx[S1_FX_PHASER].p[1];
        uint8_t fbk = fx[S1_FX_PHASER].p[2];
        uint8_t clr = fx[S1_FX_PHASER].p[3];

        st->ph_lfo += 14500u + (uint32_t)rat * 2250u;
        int32_t lfo_l = (sin_q15(st->ph_lfo) + 32768) >> 1;
        int32_t lfo_r = (sin_q15(st->ph_lfo + 0x40000000u) + 32768) >> 1;
        int32_t ctr   = 8000 + (((int32_t)clr * 16000) >> 8);
        int32_t a_l   = clamp32(ctr + (((lfo_l - 16384) * 11000) >> 14), 3276, 30500);
        int32_t a_r   = clamp32(ctr + (((lfo_r - 16384) * 11000) >> 14), 3276, 30500);
        int32_t fbk_q8 = ((int32_t)fbk * 180) >> 8;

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
        l = (l * (255 - amt) + wl * amt) >> 8;
        r = (r * (255 - amt) + wr * amt) >> 8;
    } else {
        for (uint8_t s = 0u; s < 4u; s++) {
            st->ph_ap_l[s] = 0;
            st->ph_ap_r[s] = 0;
        }
        st->ph_fb_l = 0;
        st->ph_fb_r = 0;
    }

    *pl = l;
    *pr = r;
}

static void reverb_process_sample(s1_reverb_t *rev, const s1_fx_slot_t *cfg,
                                  int32_t rev_in, int32_t *out_l, int32_t *out_r) {
    rev->half_tick ^= 1u;
    if (rev->half_tick) {
        rev->prev_l = rev->cur_l;
        rev->prev_r = rev->cur_r;

        if (rev_in != 0) {
            rev->tail_cnt = 66150u; /* ~3 s decay window @ 22.05 kHz */
        } else if (rev->tail_cnt > 0u) {
            rev->tail_cnt--;
        }

        if (rev->tail_cnt > 0u) {
            static const uint16_t k_comb_len[4] = { 557u, 593u, 631u, 677u };
            int16_t *const k_comb_buf[4] = { rev->c0, rev->c1, rev->c2, rev->c3 };

            uint32_t pre_dly = 1u + (((uint32_t)cfg->p[3] * 990u) >> 8);
            if (pre_dly >= S1_REV_PRE_LEN) pre_dly = S1_REV_PRE_LEN - 1u;
            rev->pre[rev->pre_pos] = (int16_t)clamp32(rev_in, -32768, 32767);
            int32_t xin = rev->pre[(rev->pre_pos - pre_dly) & S1_REV_PRE_MASK];
            rev->pre_pos = (uint16_t)((rev->pre_pos + 1u) & S1_REV_PRE_MASK);

            int32_t fbk = 80 + (((int32_t)cfg->p[1] * 148) >> 8); /* 80..228 (~0.31..0.89) */
            int32_t dmp = 32 + (((255 - (int32_t)cfg->p[2]) * 210) >> 8); /* high DMP = darker */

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

            /* 2 parallel-branch allpass diffusers (L: 113, R: 277) */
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

    int32_t wl = rev->half_tick ? rev->cur_l : ((rev->prev_l + rev->cur_l) >> 1);
    int32_t wr = rev->half_tick ? rev->cur_r : ((rev->prev_r + rev->cur_r) >> 1);
    *out_l = (wl * 140) >> 8;
    *out_r = (wr * 140) >> 8;
}

static void stut_process_sample(s1_stut_t *st, const s1_fx_slot_t *cfg,
                                uint16_t bpm, int32_t *pl, int32_t *pr) {
    uint8_t amt = cfg->p[0];
    if (amt == 0u) return;

    uint8_t div = cfg->p[1] >> 6; /* 0=1/4, 1=1/8, 2=1/16, 3=1/32 */
    uint32_t q22 = 1323000u / (uint32_t)bpm; /* samples per quarter note @ 22.05 kHz */
    uint32_t slen = q22 >> div;
    if (slen < 256u) slen = 256u;
    if (slen >= S1_STUT_FRAMES) slen = S1_STUT_FRAMES - 1u;

    int32_t dry_l = *pl, dry_r = *pr;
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
            if (st->rd_q16 >= L_q16) st->rd_q16 %= L_q16;
            uint8_t pit = cfg->p[2];
            uint32_t step_q16 = (pit < 128u)
                                    ? (32768u + (uint32_t)pit * 256u)
                                    : (65536u + ((uint32_t)(pit - 128u) * 65536u) / 127u);
            uint32_t idx0 = st->rd_q16 >> 16;
            if (idx0 >= L) idx0 = L - 1u;
            uint32_t idx1 = (idx0 + 1u < L) ? (idx0 + 1u) : 0u;
            int32_t frac = (int32_t)((st->rd_q16 >> 8) & 255u);
            int32_t s = st->buf[idx0] + (((st->buf[idx1] - st->buf[idx0]) * frac) >> 8);

            /* 32-sample loop-boundary crossfade to eliminate clicks */
            if (L > 64u && idx0 >= L - 32u) {
                uint32_t k = L - idx0; /* 32..1 */
                uint32_t head_i = 32u - k;
                int32_t h = st->buf[head_i];
                s = (s * (int32_t)k + h * (int32_t)(32u - k)) >> 5;
            }

            st->cur_out = (s * st->rep_gain) >> 15;
            st->rd_q16 += step_q16;
            if (st->rd_q16 >= L_q16) {
                st->rd_q16 %= L_q16;
                uint8_t dec = cfg->p[3];
                if (dec > 0u) {
                    st->rep_gain = (st->rep_gain * (256 - (int32_t)(dec >> 2))) >> 8;
                }
            }
        }
    }

    if (!st->frozen) return; /* pass dry audio cleanly while capturing initial slice */

    int32_t wet = st->half_tick ? st->cur_out : ((st->prev_out + st->cur_out) >> 1);
    if (amt >= 240u) {
        *pl = wet;
        *pr = wet;
    } else {
        int32_t dw = 255 - (int32_t)amt;
        *pl = (dry_l * dw + wet * (int32_t)amt) >> 8;
        *pr = (dry_r * dw + wet * (int32_t)amt) >> 8;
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

void s1_mixer_reset_fx(s1_mixer_t *m, int8_t ch_or_master, uint8_t fx_id) {
    s1_fx_slot_t *arr = s1_mixer_bus_fx(m, ch_or_master);
    if (!arr || fx_id >= S1_FX_COUNT) return;
    s1_mixer_reset_fx_slot(&arr[fx_id], fx_id);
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
    c->level = 200u; /* ~0 dB unity */
    c->pan   = 0;
    c->mute  = 0u;
    c->solo  = 0u;
    s1_mixer_reset_ch_in(&c->in_cfg);
    c->in_lc_l = 0;
    c->in_lc_r = 0;
    memset(&c->afb_st, 0, sizeof(c->afb_st));
    c->afb_st.gate_gain = 32768;
    s1_voc_cfg_default(&c->voc);
    s1_at_reset_state(&c->at_st);
    s1_cho_reset_state(&c->cho_st);
    for (uint8_t i = 0; i < S1_FX_COUNT; i++) {
        s1_mixer_reset_fx_slot(&c->fx[i], i);
    }
    memset(&c->dsp, 0, sizeof(c->dsp));
    c->dsp.gate_env  = 32768;
    c->dsp.comp_gain = 32768;
}

void s1_mixer_reset_master(s1_mixer_t *m) {
    if (!m) return;
    m->master_vol  = 200u;
    m->master_trim = 200u;
    m->master_mute = 0u;
    m->dac_enabled = 1u;
    m->master_pan  = 0;
    m->song_root   = 0u;
    m->song_scale  = S1_VOC_SCL_MAJ;
    m->master_lim  = 0u;
    m->master_mono = 0u;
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
    m->stut.owner_bus = -2;
    m->stut.rep_gain  = 32768;
    s1_voc_reset_state(&m->voc_st);
}

void s1_mixer_set_channel_source(s1_mixer_t *m, uint8_t idx, bool active, uint32_t src_rate) {
    if (!m || idx >= S1_MAX_CH) return;
    s1_mix_ch_t *c = &m->ch[idx];
    c->active   = 0u;
    __asm__ volatile("" ::: "memory");
    c->src_rate = src_rate ? src_rate : S1_DAC_RATE;
    c->r_idx    = c->w_idx;
    c->primed   = 0u;
    c->pos_q16  = 0u;
    c->prev_l   = 0;
    c->prev_r   = 0;
    c->peak_l   = 0u;
    c->peak_r   = 0u;
    c->in_lc_l  = 0;
    c->in_lc_r  = 0;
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

static uint32_t echo_delay_samples(uint16_t bpm, uint8_t div_param) {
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

void s1_mixer_render(s1_mixer_t *m, int32_t *out_q23_lr, uint32_t num_frames) {
    if (!m || !out_q23_lr || num_frames == 0u) return;

    uint8_t any_solo = 0u;
    for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
        if (m->ch[ch].active && m->ch[ch].solo) {
            any_solo = 1u;
            break;
        }
    }

    uint32_t step_q16[S1_MAX_CH];
    int32_t  gain_l[S1_MAX_CH], gain_r[S1_MAX_CH];
    uint16_t ch_fx_mask[S1_MAX_CH];
    uint8_t  ch_audible[S1_MAX_CH];
    uint16_t ch_pl[S1_MAX_CH] = { 0 }, ch_pr[S1_MAX_CH] = { 0 };

    /* Pick echo & reverb bus parameters from Master if enabled, else first active channel */
    const s1_fx_slot_t *echo_cfg = &m->master_fx[S1_FX_ECHO];
    if (echo_cfg->p[0] == 0u) {
        for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
            if (m->ch[ch].active && m->ch[ch].fx[S1_FX_ECHO].p[0] > 0u) {
                echo_cfg = &m->ch[ch].fx[S1_FX_ECHO];
                break;
            }
        }
    }
    const s1_fx_slot_t *rev_cfg = &m->master_fx[S1_FX_REVERB];
    if (rev_cfg->p[0] == 0u) {
        for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
            if (m->ch[ch].active && m->ch[ch].fx[S1_FX_REVERB].p[0] > 0u) {
                rev_cfg = &m->ch[ch].fx[S1_FX_REVERB];
                break;
            }
        }
    }
    int8_t stut_owner = -2;
    if (m->master_fx[S1_FX_STUT].p[0] > 0u) {
        stut_owner = -1;
    } else {
        for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
            if (m->ch[ch].active && m->ch[ch].fx[S1_FX_STUT].p[0] > 0u) {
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
    uint32_t echo_dly  = echo_delay_samples(bpm, echo_cfg->p[1]);
    int32_t  echo_fbk  = ((int32_t)echo_cfg->p[2] * 224) >> 8; /* max ~0.875 feedback */
    int32_t  echo_ton  = 24 + (((int32_t)echo_cfg->p[3] * 232) >> 8);

    for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
        s1_mix_ch_t *c = &m->ch[ch];
        step_q16[ch]   = 0u;
        gain_l[ch]     = 0;
        gain_r[ch]     = 0;
        ch_audible[ch] = 0u;
        ch_fx_mask[ch] = s1_mixer_bus_fx_mask(m, (int8_t)ch);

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
        int32_t err  = (int32_t)fill - (int32_t)target;
        int32_t pull = err * 2;
        if (pull > 512) pull = 512;
        else if (pull < -512) pull = -512;
        int32_t stp = base_step + pull;
        if (stp < 1024) stp = 1024;
        step_q16[ch] = (uint32_t)stp;

        uint8_t muted = c->mute || (any_solo && !c->solo);
        if (!muted && c->level > 0u) {
            int32_t g   = level_to_gain_q15(c->level);
            int32_t pan = c->pan;
            gain_l[ch]  = (pan > 0) ? ((g * (64 - pan)) >> 6) : g;
            gain_r[ch]  = (pan < 0) ? ((g * (64 + pan)) >> 6) : g;
            ch_audible[ch] = 1u;
        }
    }

    uint16_t m_fx_mask = s1_mixer_bus_fx_mask(m, -1);
    int32_t m_pot  = (!m->dac_enabled || m->master_mute) ? 0 : level_to_gain_q15(m->master_vol);
    int32_t m_trim = level_to_gain_q15(m->master_trim);
    int32_t m_gain = (m_pot * (m_trim >> 1)) >> 14; /* Q15 */
    if (m_gain > 65535) m_gain = 65535;
    int32_t m_gl   = (m->master_pan > 0) ? ((m_gain * (64 - m->master_pan)) >> 6) : m_gain;
    int32_t m_gr   = (m->master_pan < 0) ? ((m_gain * (64 + m->master_pan)) >> 6) : m_gain;
    uint16_t mpl = 0u, mpr = 0u;
    uint8_t mclip = 0u;

    for (uint32_t i = 0; i < num_frames; i++) {
        m->beat_phase += beat_step;
        uint32_t bp = m->beat_phase;
        int32_t sum_l = 0, sum_r = 0;
        int32_t echo_in = 0;
        int32_t rev_in  = 0;

        for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
            s1_mix_ch_t *c = &m->ch[ch];
            if (step_q16[ch] == 0u) continue;

            uint32_t w = c->w_idx;
            while (c->pos_q16 >= 65536u && c->r_idx != w) {
                uint32_t idx = (c->r_idx & S1_RING_MASK) * 2u;
                c->prev_l = c->ring[idx];
                c->prev_r = c->ring[idx + 1u];
                c->r_idx++;
                c->pos_q16 -= 65536u;
            }
            int32_t sl = 0, sr = 0;
            if (c->r_idx != w) {
                uint32_t idx = (c->r_idx & S1_RING_MASK) * 2u;
                int32_t cur_l = c->ring[idx];
                int32_t cur_r = c->ring[idx + 1u];
                int32_t f8 = (int32_t)(c->pos_q16 >> 8);
                sl = ((int32_t)c->prev_l * (256 - f8) + cur_l * f8) >> 8;
                sr = ((int32_t)c->prev_r * (256 - f8) + cur_r * f8) >> 8;
                c->pos_q16 += step_q16[ch];
            } else {
                c->primed = 0u;
                c->underruns++;
                step_q16[ch] = 0u;
                continue;
            }

            /* 0. Stage-0 Input Strip (routing, phase invert, pre-gain -12..+18 dB, low-cut) */
            {
                static const uint16_t k_db_q12[31] = {
                     1029u,  1154u,  1295u,  1453u,  1631u,  1830u,  2053u,  2303u,
                     2584u,  2900u,  3254u,  3651u,  4096u,  4596u,  5157u,  5786u,
                     6492u,  7284u,  8173u,  9170u, 10289u, 11544u, 12953u, 14533u,
                    16306u, 18296u, 20529u, 23033u, 25844u, 28997u, 32536u
                };
                static const uint8_t k_lc_a[4] = { 0u, 3u, 5u, 8u };
                uint8_t im = c->in_cfg.in_mode;
                if (im == S1_IN_LEFT)       { sr = sl; }
                else if (im == S1_IN_RIGHT) { sl = sr; }
                else if (im == S1_IN_MONO)  { int32_t mm = (sl + sr) >> 1; sl = mm; sr = mm; }
                if (c->in_cfg.phase_inv) { sl = -sl; sr = -sr; }
                int32_t pdb = clamp32((int32_t)c->in_cfg.pre_db, -12, 18);
                if (pdb != 0) {
                    int32_t g = (int32_t)k_db_q12[pdb + 12];
                    sl = clamp32((sl * g) >> 12, -32768, 32767);
                    sr = clamp32((sr * g) >> 12, -32768, 32767);
                }
                uint8_t lc = c->in_cfg.low_cut;
                if (lc > 0u && lc < 4u) {
                    int32_t a = (int32_t)k_lc_a[lc];
                    c->in_lc_l += ((sl - c->in_lc_l) * a) >> 8;
                    c->in_lc_r += ((sr - c->in_lc_r) * a) >> 8;
                    sl -= c->in_lc_l;
                    sr -= c->in_lc_r;
                } else {
                    c->in_lc_l = sl;
                    c->in_lc_r = sr;
                }
            }

            /* 1. Per-channel Anti-Feedback stage (runs pre-Vocoder / pre-Auto-Tune / pre-FX) */
            if (c->fx[S1_FX_AFB].p[0] > 0u) {
                apply_afb_sample(&c->fx[S1_FX_AFB], &c->afb_st, &sl, &sr);
            }

            /* 1b. Optional channel vocoder (LFO), Auto-Tune (W10 TUN), and/or Choir (W11 CHO) */
            {
                s1_voc_cfg_t eff_voc = s1_mixer_eff_voc(m, ch);
                if (m->voc_ch == (int8_t)ch) {
                    c->at_st.voiced = 0u;
                    s1_voc_process_sample(&m->voc_st, &eff_voc, m->voc_notes, &sl, &sr);
                } else {
                    bool tun_on = (c->fx[S1_FX_TUNE].p[0] > 0u);
                    bool cho_on = (c->fx[S1_FX_CHOIR].p[0] > 0u);
                    if (tun_on) {
                        s1_at_process_sample(&c->at_st, &m->at_scratch, c->fx[S1_FX_TUNE].p, &eff_voc, &sl, &sr);
                    } else if (cho_on) {
                        s1_at_feed_sample(&c->at_st, &m->at_scratch, &eff_voc, sl, sr,
                                          s1_cho_needs_yin(c->fx[S1_FX_CHOIR].p[1]));
                    } else if (c->at_st.filled > 0u) {
                        s1_at_reset_state(&c->at_st);
                    }
                    if (cho_on) {
                        s1_cho_process_sample(&c->cho_st, &c->at_st, c->fx[S1_FX_CHOIR].p,
                                              c->fx[S1_FX_TUNE].p[0], &eff_voc, &sl, &sr);
                    } else if (c->cho_st.active_seen) {
                        s1_cho_reset_state(&c->cho_st);
                    }
                }
            }

            /* 2. Stackable per-channel FX (skip echo/reverb/stut/tune/choir/afb) */
            if (ch_fx_mask[ch] & ~(S1_FX_BIT(S1_FX_ECHO) | S1_FX_BIT(S1_FX_REVERB) |
                                   S1_FX_BIT(S1_FX_STUT) | S1_FX_BIT(S1_FX_TUNE) |
                                   S1_FX_BIT(S1_FX_CHOIR) | S1_FX_BIT(S1_FX_AFB))) {
                apply_stack_fx(c->fx, &c->dsp, &sl, &sr, bp, NULL);
            }
            if (stut_owner == (int8_t)ch) {
                stut_process_sample(&m->stut, &c->fx[S1_FX_STUT], bpm, &sl, &sr);
            }

            /* 3. Per-channel level, pan, post-fader echo/reverb sends, and metering */
            if (ch_audible[ch]) {
                sl = clamp32(sl, -65535, 65535);
                sr = clamp32(sr, -65535, 65535);
                sl = (sl * (gain_l[ch] >> 1)) >> 14;
                sr = (sr * (gain_r[ch] >> 1)) >> 14;
                if (c->fx[S1_FX_ECHO].p[0] > 0u) {
                    echo_in += (((sl + sr) >> 1) * (int32_t)c->fx[S1_FX_ECHO].p[0]) >> 8;
                }
                if (c->fx[S1_FX_REVERB].p[0] > 0u) {
                    rev_in += (((sl + sr) >> 1) * (int32_t)c->fx[S1_FX_REVERB].p[0]) >> 8;
                }
                uint16_t al = abs16(sl), ar = abs16(sr);
                if (al > ch_pl[ch]) ch_pl[ch] = al;
                if (ar > ch_pr[ch]) ch_pr[ch] = ar;
                sum_l += sl;
                sum_r += sr;
            }
        }

        /* Stackable Master FX on merged stereo sum */
        if (m_fx_mask != 0u) {
            apply_stack_fx(m->master_fx, &m->master_dsp, &sum_l, &sum_r, bp, &echo_in);
            if (stut_owner == -1) {
                stut_process_sample(&m->stut, &m->master_fx[S1_FX_STUT], bpm, &sum_l, &sum_r);
            }
            if (m->master_fx[S1_FX_REVERB].p[0] > 0u) {
                rev_in += (((sum_l + sum_r) >> 1) * (int32_t)m->master_fx[S1_FX_REVERB].p[0]) >> 8;
            }
        }

        /* Shared BPM-synced tape-damped dub echo return (decays smoothly after send -> 0) */
        uint32_t rd_pos = (m->echo_pos - echo_dly) & S1_ECHO_MASK;
        int32_t delayed = m->echo_buf[rd_pos];
        m->echo_lp += ((delayed - m->echo_lp) * echo_ton) >> 8;
        int32_t next_echo = clamp32(echo_in + ((m->echo_lp * echo_fbk) >> 8), -32768, 32767);
        m->echo_buf[m->echo_pos] = (int16_t)next_echo;
        m->echo_pos = (m->echo_pos + 1u) & S1_ECHO_MASK;
        if (m->echo_lp != 0) {
            int32_t wet = (m->echo_lp * 180) >> 8;
            sum_l += wet;
            sum_r += wet;
        }

        /* Shared stereo Reverb return (decays naturally after send -> 0) */
        if (rev_in != 0 || m->rev.tail_cnt > 0u) {
            int32_t rwl = 0, rwr = 0;
            reverb_process_sample(&m->rev, rev_cfg, rev_in, &rwl, &rwr);
            sum_l += rwl;
            sum_r += rwr;
        }

        /* Master output stage + optional mono fold + Q23 soft limiter */
        if (m->master_mono) {
            int32_t mm = (sum_l + sum_r) >> 1;
            sum_l = mm;
            sum_r = mm;
        }
        sum_l = clamp32(sum_l, -65535, 65535);
        sum_r = clamp32(sum_r, -65535, 65535);
        int32_t out_l = (sum_l * (m_gl >> 1)) >> 6;
        int32_t out_r = (sum_r * (m_gr >> 1)) >> 6;
        if (m->master_lim > 0u) {
            int32_t drv = 256 + (int32_t)m->master_lim; /* 1.0x .. 2.0x soft-limiter glue */
            out_l = (int32_t)(((int64_t)out_l * drv) >> 8);
            out_r = (int32_t)(((int64_t)out_r * drv) >> 8);
        }
        out_l = soft_clip_q23(out_l, &mclip);
        out_r = soft_clip_q23(out_r, &mclip);

        out_q23_lr[i * 2u]      = out_l;
        out_q23_lr[i * 2u + 1u] = out_r;

        uint16_t aml = abs16(out_l >> 8), amr = abs16(out_r >> 8);
        if (aml > mpl) mpl = aml;
        if (amr > mpr) mpr = amr;
    }

    for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
        if (ch_pl[ch] > m->ch[ch].peak_l) m->ch[ch].peak_l = ch_pl[ch];
        if (ch_pr[ch] > m->ch[ch].peak_r) m->ch[ch].peak_r = ch_pr[ch];
    }
    if (mpl > m->master_peak_l) m->master_peak_l = mpl;
    if (mpr > m->master_peak_r) m->master_peak_r = mpr;
    if (mclip) m->master_clip = 10u;
}

void s1_mixer_meter_tick(s1_mixer_t *m) {
    if (!m) return;
    for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
        m->ch[ch].peak_l = (uint16_t)((m->ch[ch].peak_l * 7u) / 8u);
        m->ch[ch].peak_r = (uint16_t)((m->ch[ch].peak_r * 7u) / 8u);
    }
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
