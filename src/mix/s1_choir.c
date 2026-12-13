/* SPDX-License-Identifier: MPL-2.0
 * SUM-1 portable half-rate (22.05 kHz) 4-voice fixed-point Choir / Harmonizer DSP.
 */
#include "s1_choir.h"
#include <string.h>

S1_INL int32_t cho_clamp32(int32_t v, int32_t lo, int32_t hi) {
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

static S1_RAMFN void cho_target_intervals(uint8_t voi, uint8_t base_midi,
                                          const s1_voc_snap_t *voc,
                                          int8_t iv_out[S1_CHO_VOICES]) {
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

static S1_RAMFN void cho_step_22k_fast(s1_cho_state_t *st, const s1_at_state_t *at,
                                       uint8_t voi, int32_t mod,
                                       const int8_t tgt_iv[S1_CHO_VOICES],
                                       int32_t base_tune_shift,
                                       int32_t det_depth, int32_t drift_amp,
                                       int32_t width, const int32_t vgain[S1_CHO_VOICES],
                                       uint32_t g_len, uint32_t inv_g_q14,
                                       int32_t dry_mono) {
    if (at->filled < 512u) {
        st->cur_l = dry_mono;
        st->cur_r = dry_mono;
        return;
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
        int32_t vs = s1_at_read_granular_22k_fast(at, &st->ph_q16[v], g_len, inv_g_q14,
                                                  step_q16, (uint32_t)d_samp << 16);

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

static S1_RAMFN uint8_t cho_compute_base_midi(const s1_at_state_t *at, uint8_t tune_mix) {
    uint8_t base_midi = 60u;
    if (at->voiced) {
        if (tune_mix > 0u && at->last_target_midi > 0u) {
            base_midi = at->last_target_midi;
        } else {
            int32_t bm = ((int32_t)at->det_note_q8 + 128) >> 8;
            base_midi = (uint8_t)cho_clamp32(bm, 24, 108);
        }
    }
    return base_midi;
}

static S1_RAMFN void cho_step_22k_snap(s1_cho_state_t *st, const s1_at_state_t *at,
                                       const uint8_t params[4], uint8_t tune_mix,
                                       const s1_voc_snap_t *voc, int32_t dry_mono) {
    uint8_t voi = (uint8_t)(params[1] >> 5);
    int32_t spr = (int32_t)params[2];
    int32_t mod = (int32_t)params[3];

    uint8_t base_midi = cho_compute_base_midi(at, tune_mix);
    int8_t tgt_iv[S1_CHO_VOICES];
    cho_target_intervals(voi, base_midi, voc, tgt_iv);

    int32_t tun_mix_w = (int32_t)tune_mix + ((int32_t)tune_mix >> 7);
    int32_t base_tune_shift = (tune_mix > 0u) ? (((int32_t)at->shift_q8 * tun_mix_w) >> 8) : 0;

    int32_t vgain[S1_CHO_VOICES];
    vgain[0] = 256;
    vgain[1] = 256;
    vgain[2] = (spr <= 64) ? 0 : ((spr >= 128) ? 256 : ((spr - 64) * 4));
    vgain[3] = (spr <= 140) ? 0 : ((spr >= 210) ? 256 : (((spr - 140) * 936) >> 8));

    int32_t det_depth = (mod * 66) >> 8;
    if (voi == S1_CHO_VOI_UNI && det_depth < 8) det_depth = 8;
    int32_t drift_amp = (mod * 28) >> 8;
    int32_t width     = 48 + ((spr * 208) >> 8);

    uint32_t g_len = at->grain_len;
    if (g_len < 64u) g_len = 64u;
    if (g_len > 384u) g_len = 384u;
    uint32_t inv_g_q14 = (64u << 14) / g_len;

    cho_step_22k_fast(st, at, voi, mod, tgt_iv, base_tune_shift,
                      det_depth, drift_amp, width, vgain, g_len, inv_g_q14, dry_mono);
}

S1_RAMFN void s1_cho_process_with_at_block(s1_cho_state_t *st, s1_at_state_t *at,
                                           s1_at_scratch_t *scr,
                                           const uint8_t cho_p[4],
                                           const uint8_t tun_p[4], bool tun_on,
                                           const s1_voc_snap_t *voc,
                                           int32_t *bl, int32_t *br, uint32_t n) {
    if (!st || !at || !scr || !cho_p || !bl || !br || n == 0u) return;
    uint8_t cho_mix = cho_p[0];
    if (cho_mix == 0u) {
        if (tun_on && tun_p) {
            s1_at_process_block(at, scr, tun_p, voc, bl, br, n);
        }
        return;
    }

    st->active_seen = 1u;

    uint8_t voi      = (uint8_t)(cho_p[1] >> 5);
    bool    run_yin  = (voi != S1_CHO_VOI_UNI);
    int32_t spr      = (int32_t)cho_p[2];
    int32_t mod      = (int32_t)cho_p[3];
    int32_t cho_mix_w = (int32_t)cho_mix + ((int32_t)cho_mix >> 7);
    int32_t cho_dry_w = 256 - cho_mix_w;

    uint8_t tun_mix   = (tun_on && tun_p) ? tun_p[0] : 0u;
    int32_t tun_mix_w = (int32_t)tun_mix + ((int32_t)tun_mix >> 7);

    int32_t vgain[S1_CHO_VOICES];
    vgain[0] = 256;
    vgain[1] = 256;
    vgain[2] = (spr <= 64) ? 0 : ((spr >= 128) ? 256 : ((spr - 64) * 4));
    vgain[3] = (spr <= 140) ? 0 : ((spr >= 210) ? 256 : (((spr - 140) * 936) >> 8));

    int32_t det_depth = (mod * 66) >> 8;
    if (voi == S1_CHO_VOI_UNI && det_depth < 8) det_depth = 8;
    int32_t drift_amp = (mod * 28) >> 8;
    int32_t width     = 48 + ((spr * 208) >> 8);

    uint32_t at_cached_g_len = 0u, at_cached_inv_g = 0u;
    uint32_t cho_cached_g_len = 0u, cho_cached_inv_g = 0u;
    uint8_t  cached_base_midi = 255u;
    int8_t   tgt_iv[S1_CHO_VOICES] = { 0, 0, 0, 0 };

    for (uint32_t i = 0u; i < n; i++) {
        int32_t sl = bl[i];
        int32_t sr = br[i];
        int32_t mono = (sl + sr) >> 1;
        if (at->filled == 0u) at->prev_in = mono;

        at->half_tick ^= 1u;
        if (at->half_tick) {
            int32_t avg_in = (at->prev_in + mono) >> 1;
            if (tun_on) {
                at->prev_out = at->cur_out;
                at->cur_out  = s1_at_step_22k_fast(at, scr, tun_p, voc, avg_in,
                                                   &at_cached_g_len, &at_cached_inv_g);
                int32_t twet = (at->prev_out + at->cur_out) >> 1;
                int32_t eff_tun = (tun_mix_w * at->wet_env_q15) >> 15;
                if (eff_tun >= 256) {
                    sl = twet;
                    sr = twet;
                } else if (eff_tun > 0) {
                    int32_t eff_dry = 256 - eff_tun;
                    sl = (sl * eff_dry + twet * eff_tun) >> 8;
                    sr = (sr * eff_dry + twet * eff_tun) >> 8;
                }
            } else {
                (void)s1_at_push_ring_22k_snap(at, scr, NULL, voc, avg_in, run_yin);
            }

            uint8_t base_midi = cho_compute_base_midi(at, tun_mix);
            if (base_midi != cached_base_midi) {
                cached_base_midi = base_midi;
                cho_target_intervals(voi, base_midi, voc, tgt_iv);
            }
            uint32_t g_len = at->grain_len;
            if (g_len < 64u) g_len = 64u;
            if (g_len > 384u) g_len = 384u;
            if (g_len != cho_cached_g_len) {
                cho_cached_g_len = g_len;
                cho_cached_inv_g = (64u << 14) / g_len;
            }
            int32_t base_tune_shift = (tun_mix > 0u) ? (((int32_t)at->shift_q8 * tun_mix_w) >> 8) : 0;

            st->prev_l = st->cur_l;
            st->prev_r = st->cur_r;
            cho_step_22k_fast(st, at, voi, mod, tgt_iv, base_tune_shift,
                              det_depth, drift_amp, width, vgain,
                              cho_cached_g_len, cho_cached_inv_g, (sl + sr) >> 1);
            int32_t wet_l = (st->prev_l + st->cur_l) >> 1;
            int32_t wet_r = (st->prev_r + st->cur_r) >> 1;
            if (cho_mix == 255u) {
                bl[i] = wet_l;
                br[i] = wet_r;
            } else {
                bl[i] = (sl * cho_dry_w + wet_l * cho_mix_w) >> 8;
                br[i] = (sr * cho_dry_w + wet_r * cho_mix_w) >> 8;
            }
        } else {
            at->prev_in = mono;
            if (tun_on) {
                int32_t twet = at->cur_out;
                int32_t eff_tun = (tun_mix_w * at->wet_env_q15) >> 15;
                if (eff_tun >= 256) {
                    sl = twet;
                    sr = twet;
                } else if (eff_tun > 0) {
                    int32_t eff_dry = 256 - eff_tun;
                    sl = (sl * eff_dry + twet * eff_tun) >> 8;
                    sr = (sr * eff_dry + twet * eff_tun) >> 8;
                }
            }
            int32_t wet_l = st->cur_l;
            int32_t wet_r = st->cur_r;
            if (cho_mix == 255u) {
                bl[i] = wet_l;
                br[i] = wet_r;
            } else {
                bl[i] = (sl * cho_dry_w + wet_l * cho_mix_w) >> 8;
                br[i] = (sr * cho_dry_w + wet_r * cho_mix_w) >> 8;
            }
        }
    }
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
        uint8_t p_snap[4];
        for (uint8_t i = 0u; i < 4u; i++) p_snap[i] = params[i];
        s1_voc_snap_t v_snap;
        if (voc) s1_voc_snap_from_cfg(&v_snap, voc);
        st->prev_l = st->cur_l;
        st->prev_r = st->cur_r;
        S1_FAR(cho_step_22k_snap)(st, at, p_snap, tune_mix, voc ? &v_snap : NULL, (dry_l + dry_r) >> 1);
        wet_l = (st->prev_l + st->cur_l) >> 1;
        wet_r = (st->prev_r + st->cur_r) >> 1;
    } else {
        wet_l = st->cur_l;
        wet_r = st->cur_r;
    }

    if (mix == 255u) {
        *sl = wet_l;
        *sr = wet_r;
    } else {
        int32_t mix_w = (int32_t)mix + ((int32_t)mix >> 7);
        int32_t dry_w = 256 - mix_w;
        *sl = (dry_l * dry_w + wet_l * mix_w) >> 8;
        *sr = (dry_r * dry_w + wet_r * mix_w) >> 8;
    }
}
