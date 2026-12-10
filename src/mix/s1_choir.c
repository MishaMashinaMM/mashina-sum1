/* SPDX-License-Identifier: MPL-2.0
 * SUM-1 portable half-rate (22.05 kHz) 4-voice fixed-point Choir / Harmonizer DSP.
 */
#include "s1_choir.h"
#include <string.h>

static inline int32_t cho_clamp32(int32_t v, int32_t lo, int32_t hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

void s1_cho_reset_state(s1_cho_state_t *st) {
    if (!st) return;
    memset(st, 0, sizeof(*st));
    st->lfo_ph[0] = 0x00000000u;
    st->lfo_ph[1] = 0x40000000u;
    st->lfo_ph[2] = 0x80000000u;
    st->lfo_ph[3] = 0xC0000000u;
    st->vgate_q15 = 32768;
}

bool s1_cho_needs_yin(uint8_t voi_param) {
    uint8_t voi = (uint8_t)(voi_param >> 5);
    return (voi != S1_CHO_VOI_UNI);
}

const char *s1_cho_voicing_name(uint8_t id) {
    static const char *const k_names[S1_CHO_VOI_COUNT] = {
        "UNI", "OCT", "3RD", "5TH", "TRI", "7TH", "OPN", "SUB"
    };
    return (id < S1_CHO_VOI_COUNT) ? k_names[id] : "TRI";
}

static void cho_target_intervals(uint8_t voi, uint8_t base_midi,
                                 const s1_voc_cfg_t *voc, int8_t iv_out[S1_CHO_VOICES]) {
    uint8_t root  = voc ? voc->root  : 0u;
    uint8_t scale = voc ? voc->scale : (uint8_t)S1_VOC_SCL_MAJ;

    switch (voi) {
    case S1_CHO_VOI_UNI:
        iv_out[0] = 0; iv_out[1] = 0; iv_out[2] = 0; iv_out[3] = 0;
        break;
    case S1_CHO_VOI_OCT:
        iv_out[0] = -12; iv_out[1] = 12; iv_out[2] = 0; iv_out[3] = -12;
        break;
    case S1_CHO_VOI_3RD: {
        int8_t up3 = s1_voc_diatonic_shift(base_midi,  2, root, scale);
        int8_t dn3 = s1_voc_diatonic_shift(base_midi, -2, root, scale);
        iv_out[0] = up3; iv_out[1] = dn3; iv_out[2] = up3; iv_out[3] = dn3;
        break;
    }
    case S1_CHO_VOI_5TH:
        iv_out[0] = 7; iv_out[1] = -12; iv_out[2] = -5; iv_out[3] = 12;
        break;
    case S1_CHO_VOI_TRI: {
        int8_t d3 = s1_voc_diatonic_shift(base_midi, 2, root, scale);
        int8_t d5 = s1_voc_diatonic_shift(base_midi, 4, root, scale);
        iv_out[0] = d3; iv_out[1] = d5; iv_out[2] = -12; iv_out[3] = d3;
        break;
    }
    case S1_CHO_VOI_7TH: {
        int8_t d3 = s1_voc_diatonic_shift(base_midi, 2, root, scale);
        int8_t d5 = s1_voc_diatonic_shift(base_midi, 4, root, scale);
        int8_t d7 = s1_voc_diatonic_shift(base_midi, 6, root, scale);
        iv_out[0] = d3; iv_out[1] = d5; iv_out[2] = d7; iv_out[3] = -12;
        break;
    }
    case S1_CHO_VOI_OPN: {
        int8_t dn5 = s1_voc_diatonic_shift(base_midi, -4, root, scale);
        int8_t up3 = s1_voc_diatonic_shift(base_midi,  2, root, scale);
        int8_t up5 = s1_voc_diatonic_shift(base_midi,  4, root, scale);
        iv_out[0] = dn5; iv_out[1] = up3; iv_out[2] = 12; iv_out[3] = up5;
        break;
    }
    case S1_CHO_VOI_SUB:
        iv_out[0] = -12; iv_out[1] = -5; iv_out[2] = 0; iv_out[3] = -12;
        break;
    default:
        iv_out[0] = 0; iv_out[1] = 0; iv_out[2] = 0; iv_out[3] = 0;
        break;
    }
}

static void cho_step_22k(s1_cho_state_t *st, const s1_at_state_t *at,
                         const volatile uint8_t params[4], uint8_t tune_mix,
                         const s1_voc_cfg_t *voc, int32_t dry_mono) {
    if (at->filled < 512u) {
        st->cur_l = dry_mono;
        st->cur_r = dry_mono;
        return;
    }

    uint8_t voi = (uint8_t)(params[1] >> 5);
    int32_t spr = (int32_t)params[2];
    int32_t mod = (int32_t)params[3];

    uint8_t base_midi = 60u;
    if (at->voiced) {
        if (tune_mix > 0u && at->last_target_midi > 0u) {
            base_midi = at->last_target_midi;
        } else {
            int32_t bm = ((int32_t)at->det_note_q8 + 128) >> 8;
            base_midi = (uint8_t)cho_clamp32(bm, 24, 108);
        }
    }

    int8_t tgt_iv[S1_CHO_VOICES];
    cho_target_intervals(voi, base_midi, voc, tgt_iv);

    int32_t base_tune_shift = 0;
    if (tune_mix > 0u) {
        base_tune_shift = ((int32_t)at->shift_q8 * (int32_t)tune_mix) / 255;
    }

    /* Smooth unvoiced consonant ducking for interval voicings */
    int32_t vgate_tgt = (voi == S1_CHO_VOI_UNI || at->voiced) ? 32768 : 8192;
    if (vgate_tgt > st->vgate_q15) {
        st->vgate_q15 += ((vgate_tgt - st->vgate_q15) >> 5) + 1;
        if (st->vgate_q15 > vgate_tgt) st->vgate_q15 = vgate_tgt;
    } else if (vgate_tgt < st->vgate_q15) {
        st->vgate_q15 -= ((st->vgate_q15 - vgate_tgt) >> 7) + 1;
        if (st->vgate_q15 < vgate_tgt) st->vgate_q15 = vgate_tgt;
    }

    static const uint32_t k_lfo_inc[S1_CHO_VOICES] = {
        87645u, 122703u, 157761u, 208402u /* ~0.45..1.07 Hz @ 22.05 kHz */
    };
    static const int32_t k_stagger[S1_CHO_VOICES] = { 0, 180, 320, 440 };
    static const int32_t k_pan_base[S1_CHO_VOICES] = { -256, 256, -140, 140 };

    int32_t vgain[S1_CHO_VOICES];
    vgain[0] = 256;
    vgain[1] = 256;
    vgain[2] = (spr <= 64) ? 0 : ((spr >= 128) ? 256 : ((spr - 64) * 4));
    vgain[3] = (spr <= 140) ? 0 : ((spr >= 210) ? 256 : (((spr - 140) * 256) / 70));

    int32_t det_depth = (mod * 66) >> 8; /* up to +-26 cents */
    if (voi == S1_CHO_VOI_UNI && det_depth < 8) det_depth = 8;
    int32_t drift_amp = (mod * 28) >> 8; /* up to +-28 samples (~1.3 ms) */
    int32_t width     = 48 + ((spr * 207) / 255); /* stereo spread 48..255 */

    uint32_t g_len = at->grain_len;
    if (g_len < 64u) g_len = 64u;
    if (g_len > 384u) g_len = 384u;

    int32_t acc_l = 0, acc_r = 0;
    int32_t w_sum = 0;

    for (uint8_t v = 0u; v < S1_CHO_VOICES; v++) {
        st->lfo_ph[v] += k_lfo_inc[v];
        if (vgain[v] == 0) continue;

        int32_t tgt_q8 = (int32_t)tgt_iv[v] << 8;
        int32_t cur_q8 = (int32_t)st->cur_iv_q8[v];
        if (cur_q8 != tgt_q8) {
            int32_t diff = tgt_q8 - cur_q8;
            int32_t step = diff >> 5;
            if (step == 0) step = (diff > 0) ? 1 : -1;
            st->cur_iv_q8[v] = (int16_t)(cur_q8 + step);
        }

        uint32_t tri_raw = st->lfo_ph[v] >> 16;
        int32_t tri_q14 = (tri_raw < 32768u) ? ((int32_t)tri_raw - 16384) : (49152 - (int32_t)tri_raw);

        int32_t det_q8   = (tri_q14 * det_depth) >> 14;
        int32_t sh_q8    = base_tune_shift + (int32_t)st->cur_iv_q8[v] + det_q8;
        uint32_t step_q16 = s1_at_shift_to_step_q16(sh_q8);

        int32_t d_samp = ((k_stagger[v] * mod) >> 8) + ((tri_q14 * drift_amp) >> 14);
        d_samp = cho_clamp32(d_samp, 0, 468);
        int32_t vs = s1_at_read_granular_22k(at, &st->ph_q16[v], g_len, step_q16, (uint32_t)d_samp << 16);

        int32_t g = vgain[v];
        if (tgt_iv[v] >= 10 || tgt_iv[v] <= -10) {
            g = (g * 192) >> 8; /* balance wide octave shifts against close intervals */
        }
        if (tgt_iv[v] != 0) {
            g = (g * st->vgate_q15) >> 15;
        }

        int32_t pan = (k_pan_base[v] * width) >> 8; /* -255..+255 */
        int32_t gl  = (pan > 0) ? (256 - (pan >> 1)) : 256;
        int32_t gr  = (pan < 0) ? (256 + (pan >> 1)) : 256;

        acc_l += ((vs * g) >> 8) * gl >> 8;
        acc_r += ((vs * g) >> 8) * gr >> 8;
        w_sum += vgain[v];
    }

    int32_t wet_l = 0, wet_r = 0;
    if (w_sum > 0) {
        /* Smooth equal-ish loudness normalization across 2..4 active voices */
        int32_t norm = (w_sum <= 512) ? 360 : ((w_sum <= 768) ? 300 : 256);
        wet_l = (acc_l * norm) >> 9;
        wet_r = (acc_r * norm) >> 9;
    }

    /* Wet-bus tone shaping: ~140 Hz HPF + ~3.5 kHz LPF to sit naturally behind dry lead */
    st->hpf_l += ((wet_l - st->hpf_l) * 10) >> 8;
    st->hpf_r += ((wet_r - st->hpf_r) * 10) >> 8;
    wet_l -= st->hpf_l;
    wet_r -= st->hpf_r;
    st->lpf_l += ((wet_l - st->lpf_l) * 155) >> 8;
    st->lpf_r += ((wet_r - st->lpf_r) * 155) >> 8;

    st->cur_l = cho_clamp32(st->lpf_l, -32767, 32767);
    st->cur_r = cho_clamp32(st->lpf_r, -32767, 32767);
}

void s1_cho_process_sample(s1_cho_state_t *st, const s1_at_state_t *at,
                           const volatile uint8_t params[4],
                           uint8_t tune_mix, const s1_voc_cfg_t *voc,
                           int32_t *sl, int32_t *sr) {
    if (!st || !at || !params || !sl || !sr) return;
    uint8_t mix = params[0];
    if (mix == 0u) return;

    st->active_seen = 1u;
    int32_t dry_l = *sl;
    int32_t dry_r = *sr;
    int32_t wet_l, wet_r;

    if (at->half_tick) {
        st->prev_l = st->cur_l;
        st->prev_r = st->cur_r;
        cho_step_22k(st, at, params, tune_mix, voc, (dry_l + dry_r) >> 1);
        wet_l = st->cur_l;
        wet_r = st->cur_r;
    } else {
        wet_l = (st->prev_l + st->cur_l) >> 1;
        wet_r = (st->prev_r + st->cur_r) >> 1;
    }

    if (mix == 255u) {
        *sl = wet_l;
        *sr = wet_r;
    } else {
        int32_t dry_w = 255 - (int32_t)mix;
        *sl = (dry_l * dry_w + wet_l * (int32_t)mix) / 255;
        *sr = (dry_r * dry_w + wet_r * (int32_t)mix) / 255;
    }
}
