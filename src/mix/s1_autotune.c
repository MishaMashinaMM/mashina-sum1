/* SPDX-License-Identifier: MPL-2.0
 * SUM-1 portable half-rate (22.05 kHz) fixed-point Auto-Tune DSP.
 */
#include "s1_autotune.h"
#include <stdio.h>
#include <string.h>

/* 33-entry Q12 log2(1 + i/32) LUT for i = 0..32 */
static const uint16_t k_log2_q12[33] = {
       0u,  182u,  358u,  530u,  696u,  858u, 1016u, 1169u,
    1319u, 1465u, 1607u, 1746u, 1882u, 2015u, 2145u, 2272u,
    2396u, 2518u, 2637u, 2754u, 2869u, 2982u, 3092u, 3200u,
    3307u, 3412u, 3514u, 3615u, 3715u, 3812u, 3908u, 4003u,
    4096u
};

/* 65-entry Q16 2^(i/64) LUT for i = 0..64 */
static const uint32_t k_exp2_q16[65] = {
     65536u,  66250u,  66971u,  67700u,  68438u,  69183u,  69936u,  70698u,
     71468u,  72246u,  73032u,  73828u,  74632u,  75444u,  76266u,  77096u,
     77936u,  78785u,  79642u,  80510u,  81386u,  82273u,  83169u,  84074u,
     84990u,  85915u,  86851u,  87796u,  88752u,  89719u,  90696u,  91684u,
     92682u,  93691u,  94711u,  95743u,  96785u,  97839u,  98905u,  99982u,
    101070u, 102171u, 103283u, 104408u, 105545u, 106694u, 107856u, 109031u,
    110218u, 111418u, 112631u, 113858u, 115098u, 116351u, 117618u, 118899u,
    120194u, 121502u, 122825u, 124163u, 125515u, 126882u, 128263u, 129660u,
    131072u
};

/* 65-entry Q15 Hann window sin^2(pi * i / 64) for i = 0..64 */
static const uint16_t k_hann_q15[65] = {
        0u,    79u,   315u,   705u,  1247u,  1935u,  2761u,  3719u,
     4799u,  5990u,  7282u,  8661u, 10114u, 11628u, 13188u, 14778u,
    16384u, 17990u, 19580u, 21140u, 22654u, 24107u, 25486u, 26778u,
    27969u, 29049u, 30007u, 30833u, 31521u, 32063u, 32453u, 32689u,
    32768u, 32689u, 32453u, 32063u, 31521u, 30833u, 30007u, 29049u,
    27969u, 26778u, 25486u, 24107u, 22654u, 21140u, 19580u, 17990u,
    16384u, 14778u, 13188u, 11628u, 10114u,  8661u,  7282u,  5990u,
     4799u,  3719u,  2761u,  1935u,  1247u,   705u,   315u,    79u,
        0u
};

S1_INL int32_t at_clamp32(int32_t v, int32_t lo, int32_t hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static S1_RAMFN uint32_t at_log2_q12(uint32_t x) {
    if (x <= 1u) return 0u;
    uint32_t msb = 0u;
    uint32_t t = x;
    if (t >= (1u << 16)) { t >>= 16; msb += 16u; }
    if (t >= (1u << 8))  { t >>= 8;  msb += 8u;  }
    if (t >= (1u << 4))  { t >>= 4;  msb += 4u;  }
    if (t >= (1u << 2))  { t >>= 2;  msb += 2u;  }
    if (t >= (1u << 1))  { msb += 1u; }
    uint32_t mant = (msb >= 16u) ? (x >> (msb - 16u)) : (x << (16u - msb));
    uint32_t frac = mant - 65536u;
    uint32_t idx  = frac >> 11;
    uint32_t sub  = frac & 2047u;
    uint32_t lo   = k_log2_q12[idx];
    uint32_t hi   = k_log2_q12[idx + 1u];
    return (msb << 12) + lo + (((hi - lo) * sub) >> 11);
}

S1_RAMFN uint32_t s1_at_shift_to_step_q16(int32_t shift_q8) {
    int32_t s = at_clamp32(shift_q8, -3072, 3072);
    if (s == 0) return 65536u;
    int32_t oct = 0;
    while (s < 0)     { s += 3072; oct--; }
    while (s >= 3072) { s -= 3072; oct++; }
    uint32_t pos_q12 = ((uint32_t)s * 87381u) >> 16;
    if (pos_q12 > 4095u) pos_q12 = 4095u;
    uint32_t idx = pos_q12 >> 6;
    uint32_t sub = pos_q12 & 63u;
    uint32_t lo  = k_exp2_q16[idx];
    uint32_t hi  = k_exp2_q16[idx + 1u];
    uint32_t val = lo + (((hi - lo) * sub) >> 6);
    if (oct < 0)      val >>= (uint32_t)(-oct);
    else if (oct > 0) val <<= (uint32_t)oct;
    return val;
}

static S1_RAMFN int16_t quantize_scale_q8(int16_t det_q8, uint16_t mask, uint8_t prev_midi) {
    if (mask == 0u) mask = 0x0FFFu;
    int32_t base = ((int32_t)det_q8 + 128) >> 8;
    int32_t best_m = base;
    int32_t best_d = 1000000;

    for (int32_t m = base - 12; m <= base + 12; m++) {
        if (m < 24 || m > 108) continue;
        int32_t pc = m % 12;
        if (pc < 0) pc += 12;
        if (!(mask & (uint16_t)(1u << (uint32_t)pc))) continue;
        int32_t dist = (m << 8) - (int32_t)det_q8;
        if (dist < 0) dist = -dist;
        /* +/- 15 cent hysteresis toward previous target note to prevent boundary chatter */
        if (prev_midi > 0u && m == (int32_t)prev_midi) {
            dist = (dist > 38) ? (dist - 38) : 0;
        }
        if (dist < best_d) {
            best_d = dist;
            best_m = m;
        }
    }
    return (int16_t)(best_m << 8);
}

static S1_RAMFN void at_relax_unvoiced(s1_at_state_t *st) {
    st->voiced       = 0u;
    st->unvoiced_cnt = 0u;
    st->hold_frames  = 0u;
    st->vibrato_cnt = 0u;
    st->vib_age     = 0u;
    st->vib_dir     = 0;
    st->prev_tau_q4 = 0u;
    st->shift_q8    = (int16_t)(st->shift_q8 / 2);
    if (st->shift_q8 > -4 && st->shift_q8 < 4) st->shift_q8 = 0;
    st->step_q16    = s1_at_shift_to_step_q16(st->shift_q8);
}

static S1_RAMFN void at_analyze_frame(s1_at_state_t *st, s1_at_scratch_t *scr,
                                      const uint8_t params[4],
                                      const s1_voc_snap_t *voc) {
    uint16_t tau_min, tau_max;
    int8_t oct = voc ? voc->octave : 0;
    if (oct < 0) {
        tau_min = 26u;  tau_max = 158u; /* BAS: ~70..420 Hz */
    } else if (oct > 0) {
        tau_min = 10u;  tau_max = 69u;  /* SOP: ~160..1100 Hz */
    } else {
        tau_min = 16u;  tau_max = 123u; /* ALT: ~90..700 Hz */
    }

    uint16_t total_dec = (uint16_t)(S1_AT_YIN_W + tau_max + 1u);
    uint16_t start = (uint16_t)(st->wr_pos - (uint16_t)(total_dec * 2u));
    int32_t dec_lp = 0;
    for (uint16_t k = 0u; k < total_dec; k++) {
        uint16_t p0 = (uint16_t)((start + k * 2u) & S1_AT_RING_MASK);
        uint16_t p1 = (uint16_t)((p0 + 1u) & S1_AT_RING_MASK);
        int32_t raw = ((int32_t)st->ring[p0] + (int32_t)st->ring[p1]) >> 2;
        if (k == 0u) dec_lp = raw;
        else         dec_lp += (raw - dec_lp) >> 1;
        scr->dec[k] = (int16_t)dec_lp;
    }

    uint32_t sum_abs = 0u;
    for (uint16_t j = 0u; j < S1_AT_YIN_W; j++) {
        int32_t v = scr->dec[j];
        sum_abs += (uint32_t)((v < 0) ? -v : v);
    }
    if (sum_abs < (uint32_t)S1_AT_YIN_W * 24u) {
        at_relax_unvoiced(st);
        return;
    }

    uint64_t running_sum = 0u;
    for (uint16_t tau = 1u; tau <= (uint16_t)(tau_max + 1u); tau++) {
        uint32_t acc = 0u;
        for (uint16_t j = 0u; j < S1_AT_YIN_W; j++) {
            int32_t diff = (int32_t)scr->dec[j] - (int32_t)scr->dec[j + tau];
            acc += (uint32_t)((diff * diff) >> 5);
        }
        running_sum += (uint64_t)acc;
        if (running_sum == 0u) {
            scr->d[tau] = 0u;
        } else {
            uint64_t num = (uint64_t)acc * (uint64_t)tau * 1024u;
            uint64_t rsum = running_sum;
            while ((num | rsum) > 0xFFFFFFFFULL) {
                num >>= 1;
                rsum >>= 1;
            }
            uint32_t cmnd = (rsum == 0u) ? 4096u : ((uint32_t)num / (uint32_t)rsum);
            scr->d[tau] = (cmnd > 4096u) ? 4096u : cmnd;
        }
    }

    uint16_t best_tau = 0u;
    uint32_t best_val = 4096u;
    bool has_prev = (st->prev_tau_q4 > 0u);
    uint32_t lo = has_prev ? (((uint32_t)st->prev_tau_q4 * 43691u) >> 16) : 0u;
    uint32_t hi = has_prev ? (((uint32_t)st->prev_tau_q4 * 87381u) >> 16) : 0u;
    for (uint16_t tau = tau_min; tau <= tau_max; tau++) {
        uint32_t v = scr->d[tau];
        uint32_t thresh = 184u; /* 0.18 */
        if (has_prev) {
            uint32_t t_q4 = (uint32_t)tau << 4;
            if (t_q4 >= lo && t_q4 <= hi) thresh = 225u; /* 0.22 continuity bonus */
        }
        if (v < thresh) {
            while (tau + 1u <= tau_max && scr->d[tau + 1u] < scr->d[tau]) {
                tau++;
            }
            best_tau = tau;
            best_val = scr->d[tau];
            break;
        }
        if (v < best_val) {
            best_val = v;
            best_tau = tau;
        }
    }

    uint32_t max_accept = st->voiced ? 280u : 250u;
    if (best_tau == 0u || best_val >= max_accept) {
        if (st->voiced && st->unvoiced_cnt < 2u) {
            st->unvoiced_cnt++;
            return;
        }
        at_relax_unvoiced(st);
        return;
    }
    if (has_prev && best_val > 210u) {
        uint32_t bt_q4 = (uint32_t)best_tau << 4;
        if (bt_q4 < lo || bt_q4 > hi) {
            if (st->voiced && st->unvoiced_cnt < 2u) {
                st->unvoiced_cnt++;
                return;
            }
            at_relax_unvoiced(st);
            return;
        }
    }

    /* Parabolic interpolation around best_tau -> Q4 lag at 11.025 kHz */
    int32_t delta_q4 = 0;
    if (best_tau > tau_min && best_tau < tau_max) {
        int32_t s0 = (int32_t)scr->d[best_tau - 1u];
        int32_t s1 = (int32_t)scr->d[best_tau];
        int32_t s2 = (int32_t)scr->d[best_tau + 1u];
        int32_t denom = 2 * (s0 - 2 * s1 + s2);
        if (denom > 0) {
            delta_q4 = at_clamp32(((s0 - s2) * 16) / denom, -8, 8);
        }
    }
    uint16_t tau_q4 = (uint16_t)((int32_t)best_tau * 16 + delta_q4);
    if (tau_q4 < 16u) tau_q4 = 16u;

    /* Exact fractional pitch period @ 22.05 kHz (Q16) + Choir grain length */
    uint32_t tgt_per = (uint32_t)at_clamp32((int32_t)((uint32_t)tau_q4 << 13), 20 << 16, 288 << 16);
    if (!st->voiced || st->period_q16 == 0u) {
        st->period_q16 = tgt_per;
    } else {
        st->period_q16 = (uint32_t)((int32_t)st->period_q16 + (((int32_t)tgt_per - (int32_t)st->period_q16) >> 2));
    }
    uint32_t tgt_grain = (uint32_t)at_clamp32((int32_t)(st->period_q16 >> 15), 64, 512);
    int32_t gdiff = (int32_t)tgt_grain - (int32_t)st->grain_len;
    if (gdiff > 8) gdiff = 8;
    else if (gdiff < -8) gdiff = -8;
    st->grain_len = (uint32_t)((int32_t)st->grain_len + gdiff);
    if (st->ph_q16 >= (st->grain_len << 16)) {
        st->ph_q16 %= (st->grain_len << 16);
    }

    /* Convert tau_q4 -> fractional MIDI note Q8:
     * 256 * (69 + 12 * log2(176400 / (440 * tau_q4))) = 44228 - (3072 * log2_q12(tau_q4)) >> 12 */
    int32_t note_q8 = 44228 - (int32_t)((3072u * at_log2_q12(tau_q4)) >> 12);
    note_q8 = at_clamp32(note_q8, 24 * 256, 108 * 256);

    uint8_t root  = voc ? voc->root  : 0u;
    uint8_t scale = voc ? voc->scale : (uint8_t)S1_VOC_SCL_MAJ;
    uint16_t smask = s1_voc_scale_mask(root, scale);
    int16_t tgt_q8 = quantize_scale_q8((int16_t)note_q8, smask, st->last_target_midi);
    uint8_t tgt_midi = (uint8_t)(tgt_q8 >> 8);

    if (st->voiced && tgt_midi == st->last_target_midi) {
        if (st->hold_frames < 60000u) st->hold_frames++;
    } else {
        st->hold_frames = 0u;
    }

    int32_t err_q8 = at_clamp32((int32_t)tgt_q8 - note_q8, -1536, 1536);

    if (!params) {
        st->prev_note_q8     = st->det_note_q8;
        st->det_note_q8      = (int16_t)note_q8;
        st->tgt_note_q8      = tgt_q8;
        st->shift_q8         = 0;
        st->step_q16         = 65536u;
        st->prev_tau_q4      = tau_q4;
        st->voiced           = 1u;
        st->unvoiced_cnt     = 0u;
        st->last_target_midi = tgt_midi;
        int32_t cents        = (-err_q8 * 100) / 256;
        st->last_cents       = (int8_t)at_clamp32(cents, -50, 50);
        return;
    }

    /* Flex-Tune (params[3]): relax correction on rapid slides and vibrato oscillations */
    int32_t dnote = st->voiced ? (note_q8 - (int32_t)st->det_note_q8) : 0;
    int32_t adnote = (dnote < 0) ? -dnote : dnote;
    int32_t aerr   = (err_q8 < 0) ? -err_q8 : err_q8;
    if (st->voiced && aerr < 200) {
        if (st->vib_age < 255u) st->vib_age++;
        int8_t dir = (dnote > 4) ? 1 : ((dnote < -4) ? -1 : 0);
        if (dir != 0) {
            if (st->vib_dir != 0 && dir != st->vib_dir && st->vib_age >= 3u && st->vib_age <= 26u) {
                if (st->vibrato_cnt <= 13u) st->vibrato_cnt += 3u;
                else st->vibrato_cnt = 16u;
                st->vib_age = 0u;
            } else if (st->vib_dir == 0) {
                st->vib_age = 0u;
            }
            st->vib_dir = dir;
        }
        if (st->vib_age > 26u && st->vibrato_cnt > 0u) {
            st->vibrato_cnt--;
        }
    } else {
        st->vib_dir = 0;
        st->vib_age = 0u;
        if (st->vibrato_cnt > 0u) st->vibrato_cnt--;
    }
    st->prev_note_q8  = st->det_note_q8;
    st->det_note_q8   = (int16_t)note_q8;
    st->tgt_note_q8   = tgt_q8;

    int32_t flex_raw = 0;
    if (adnote > 36) {
        flex_raw += (adnote - 36) * 2;
    }
    if (st->vibrato_cnt >= 3u) {
        flex_raw += (int32_t)(st->vibrato_cnt - 2u) * 28;
    }
    if (flex_raw > 220) flex_raw = 220;
    int32_t flex_relax = (flex_raw * (int32_t)params[3]) >> 8;

    /* Humanize (params[2]): relax correction depth on long held notes (> ~175 ms) */
    int32_t hum_relax = 0;
    if (st->hold_frames > 30u && params[2] > 0u) {
        uint16_t over = (uint16_t)(st->hold_frames - 30u);
        int32_t ramp = (over >= 60u) ? 180 : ((int32_t)over * 3);
        hum_relax = (ramp * (int32_t)params[2]) >> 8;
    }

    int32_t relax = 256 - (((256 - flex_relax) * (256 - hum_relax)) >> 8);
    if (relax > 240) relax = 240;
    int32_t desired_shift = (err_q8 * (256 - relax)) >> 8;

    /* Retune Speed (params[1]): 0 = instant step, 255 = ~100 ms exponential glide */
    int32_t alpha_q8;
    if (params[1] == 0u) {
        alpha_q8 = 256;
    } else {
        uint32_t tau_ms = ((uint32_t)params[1] * 100u + 127u) / 255u;
        alpha_q8 = (int32_t)((256u * 6u) / (tau_ms + 6u));
        if (alpha_q8 < 14) alpha_q8 = 14;
        if (alpha_q8 > 256) alpha_q8 = 256;
    }
    int32_t alpha_eff = (alpha_q8 * (256 - (relax >> 1))) >> 8;
    if (params[1] == 0u && relax == 0) {
        st->shift_q8 = (int16_t)desired_shift;
    } else {
        int32_t diff_s = desired_shift - (int32_t)st->shift_q8;
        int32_t step_s = (diff_s * alpha_eff) >> 8;
        if (step_s == 0 && diff_s != 0 && alpha_eff >= 128) {
            step_s = (diff_s > 0) ? 1 : -1;
        }
        st->shift_q8 = (int16_t)((int32_t)st->shift_q8 + step_s);
    }

    st->step_q16         = s1_at_shift_to_step_q16(st->shift_q8);
    st->prev_tau_q4      = tau_q4;
    st->voiced           = 1u;
    st->unvoiced_cnt     = 0u;
    st->last_target_midi = tgt_midi;
    int32_t cents        = (-err_q8 * 100) / 256;
    st->last_cents       = (int8_t)at_clamp32(cents, -50, 50);
}

S1_INL int32_t at_read_ring_q16(const s1_at_state_t *st, uint32_t delay_q16) {
    uint32_t int_d = delay_q16 >> 16;
    int32_t  frac  = (int32_t)((delay_q16 >> 8) & 255u);
    uint16_t idx0  = (uint16_t)((st->wr_pos - 1u - int_d) & S1_AT_RING_MASK);
    uint16_t idx1  = (uint16_t)((idx0 - 1u) & S1_AT_RING_MASK);
    int32_t  s0    = st->ring[idx0];
    int32_t  s1    = st->ring[idx1];
    return s0 + (((s1 - s0) * frac) >> 8);
}

S1_RAMFN int32_t s1_at_read_granular_22k_fast(const s1_at_state_t *st, uint32_t *ph_q16,
                                              uint32_t grain_len, uint32_t inv_g_q14,
                                              uint32_t step_q16, uint32_t base_delay_q16) {
    if (!st || !ph_q16) return 0;
    uint32_t g_len = grain_len;
    if (g_len < 64u) g_len = 64u;
    if (g_len > 512u) g_len = 512u;
    uint32_t L_q16 = g_len << 16;

    uint32_t max_base = ((S1_AT_RING_LEN - 4u) << 16) - L_q16;
    if (base_delay_q16 > max_base) base_delay_q16 = max_base;

    int32_t ph_delta = 65536 - (int32_t)step_q16;
    int32_t next_ph  = (int32_t)(*ph_q16) + ph_delta;
    while (next_ph < 0)               next_ph += (int32_t)L_q16;
    while (next_ph >= (int32_t)L_q16) next_ph -= (int32_t)L_q16;
    *ph_q16 = (uint32_t)next_ph;

    uint32_t dA = *ph_q16;
    uint32_t dB = dA + (L_q16 >> 1);
    if (dB >= L_q16) dB -= L_q16;

    int32_t sA = at_read_ring_q16(st, base_delay_q16 + dA);
    int32_t sB = at_read_ring_q16(st, base_delay_q16 + dB);

    /* Position u in [0, 64*256) across grain_len using precomputed reciprocal (zero per-sample div) */
    uint32_t u_q8 = ((dA >> 8) * inv_g_q14) >> 14;
    uint32_t widx = u_q8 >> 8;
    if (widx >= 64u) widx = 63u;
    int32_t wfrac = (int32_t)(u_q8 & 255u);
    int32_t w0 = (int32_t)k_hann_q15[widx];
    int32_t w1 = (int32_t)k_hann_q15[widx + 1u];
    int32_t wA = w0 + (((w1 - w0) * wfrac) >> 8);
    int32_t wB = 32768 - wA;

    int32_t wet = (sA * wA + sB * wB) >> 15;
    return at_clamp32(wet, -32767, 32767);
}

S1_RAMFN int32_t s1_at_read_granular_22k(const s1_at_state_t *st, uint32_t *ph_q16,
                                         uint32_t grain_len, uint32_t step_q16,
                                         uint32_t base_delay_q16) {
    uint32_t g_len = grain_len;
    if (g_len < 64u) g_len = 64u;
    if (g_len > 512u) g_len = 512u;
    uint32_t inv_g_q14 = (64u << 14) / g_len;
    return s1_at_read_granular_22k_fast(st, ph_q16, g_len, inv_g_q14, step_q16, base_delay_q16);
}

S1_RAMFN int32_t s1_at_push_ring_22k_snap(s1_at_state_t *st, s1_at_scratch_t *scr,
                                          const uint8_t params[4],
                                          const s1_voc_snap_t *voc, int32_t mono_in,
                                          bool run_yin) {
    int32_t x = at_clamp32(mono_in, -28000, 28000);
    st->dc_lp += (x - st->dc_lp) >> 7;
    int32_t x_ac = x - st->dc_lp;

    st->ring[st->wr_pos & S1_AT_RING_MASK] = (int16_t)x_ac;
    st->wr_pos = (uint16_t)((st->wr_pos + 1u) & S1_AT_RING_MASK);
    if (st->filled < S1_AT_RING_LEN) st->filled++;

    if (++st->hop_cnt >= S1_AT_HOP_22K) {
        st->hop_cnt = 0u;
        if (run_yin && st->filled >= 640u) {
            at_analyze_frame(st, scr, params, voc);
        } else if (!run_yin) {
            st->voiced   = 0u;
            st->shift_q8 = 0;
            st->step_q16 = 65536u;
        }
    }
    return x_ac;
}

S1_RAMFN int32_t s1_at_step_22k_fast(s1_at_state_t *st, s1_at_scratch_t *scr,
                                     const uint8_t params[4],
                                     const s1_voc_snap_t *voc, int32_t mono_in,
                                     uint32_t *cached_g_len,
                                     uint32_t *cached_inv_g_q14) {
    int32_t x_ac = s1_at_push_ring_22k_snap(st, scr, params, voc, mono_in, true);
    int32_t tgt_wet = (st->filled >= 512u && st->voiced && st->shift_q8 != 0) ? 32768 : 0;

    if (st->wet_env_q15 == 0 && tgt_wet == 0) {
        return x_ac;
    }

    uint32_t per = st->period_q16;
    if (per < (20u << 16)) per = (20u << 16);
    if (per > (288u << 16)) per = (288u << 16);

    if (st->wet_env_q15 == 0 && tgt_wet > 0) {
        st->win_ph_q20 = 0u;
        st->d1_q16     = per;
        st->d0_q16     = (st->step_q16 > 65536u) ? (per << 1) : 0u;
    }

    if (tgt_wet > st->wet_env_q15) {
        st->wet_env_q15 += ((tgt_wet - st->wet_env_q15) >> 5) + 1;
        if (st->wet_env_q15 > 32752) st->wet_env_q15 = 32768;
    } else if (tgt_wet < st->wet_env_q15) {
        st->wet_env_q15 -= ((st->wet_env_q15 - tgt_wet) >> 6) + 1;
        if (st->wet_env_q15 < 16) {
            st->wet_env_q15 = 0;
            return x_ac;
        }
    }

    uint32_t g_len = per >> 15;
    if (g_len < 32u) g_len = 32u;
    if (g_len > 576u) g_len = 576u;
    uint32_t inv_g;
    if (cached_g_len && cached_inv_g_q14 && *cached_g_len == g_len) {
        inv_g = *cached_inv_g_q14;
    } else {
        inv_g = (64u << 14) / g_len;
        if (cached_g_len) *cached_g_len = g_len;
        if (cached_inv_g_q14) *cached_inv_g_q14 = inv_g;
    }

    int32_t  ph_delta  = 65536 - (int32_t)st->step_q16;
    uint32_t abs_delta = (ph_delta < 0) ? (uint32_t)(-ph_delta) : (uint32_t)ph_delta;
    uint32_t win_step  = (abs_delta * inv_g) >> 16;

    int32_t nd0 = (int32_t)st->d0_q16 + ph_delta;
    int32_t nd1 = (int32_t)st->d1_q16 + ph_delta;
    uint32_t old_ph = st->win_ph_q20;
    uint32_t new_ph = old_ph + win_step;

    if (new_ph >= 0x100000u) {
        new_ph -= 0x100000u;
        if (ph_delta < 0) {
            nd0 = nd1 + (int32_t)per;
            while (nd0 < (int32_t)(per + (per >> 1))) nd0 += (int32_t)per;
            while (nd0 > (int32_t)(per * 3u))         nd0 -= (int32_t)per;
        } else {
            nd0 = nd1 - (int32_t)per;
            while (nd0 >= (int32_t)per) nd0 -= (int32_t)per;
            while (nd0 < 0)             nd0 += (int32_t)per;
        }
    } else if (old_ph < 0x080000u && new_ph >= 0x080000u) {
        if (ph_delta < 0) {
            nd1 = nd0 + (int32_t)per;
            while (nd1 < (int32_t)(per + (per >> 1))) nd1 += (int32_t)per;
            while (nd1 > (int32_t)(per * 3u))         nd1 -= (int32_t)per;
        } else {
            nd1 = nd0 - (int32_t)per;
            while (nd1 >= (int32_t)per) nd1 -= (int32_t)per;
            while (nd1 < 0)             nd1 += (int32_t)per;
        }
    }

    int32_t max_d = (int32_t)((S1_AT_RING_LEN - 8u) << 16);
    if (nd0 < 0) nd0 = 0; else if (nd0 > max_d) nd0 = max_d;
    if (nd1 < 0) nd1 = 0; else if (nd1 > max_d) nd1 = max_d;
    st->d0_q16     = (uint32_t)nd0;
    st->d1_q16     = (uint32_t)nd1;
    st->win_ph_q20 = new_ph;

    int32_t s0 = at_read_ring_q16(st, st->d0_q16);
    int32_t s1 = at_read_ring_q16(st, st->d1_q16);

    uint32_t u_q8  = new_ph >> 6;
    uint32_t widx  = u_q8 >> 8;
    if (widx >= 64u) widx = 63u;
    int32_t wfrac = (int32_t)(u_q8 & 255u);
    int32_t k0    = (int32_t)k_hann_q15[widx];
    int32_t k1    = (int32_t)k_hann_q15[widx + 1u];
    int32_t w0    = k0 + (((k1 - k0) * wfrac) >> 8);
    int32_t w1    = 32768 - w0;

    int32_t wet = (s0 * w0 + s1 * w1) >> 15;
    return at_clamp32(wet, -32767, 32767);
}

S1_RAMFN void s1_at_feed_block(s1_at_state_t *st, s1_at_scratch_t *scr,
                               const s1_voc_snap_t *voc,
                               const int32_t *bl, const int32_t *br,
                               uint32_t n, bool run_yin) {
    if (!st || !scr || !bl || !br || n == 0u) return;
    for (uint32_t i = 0u; i < n; i++) {
        int32_t mono = (bl[i] + br[i]) >> 1;
        if (st->filled == 0u) st->prev_in = mono;
        st->half_tick ^= 1u;
        if (!st->half_tick) {
            st->prev_in = mono;
            continue;
        }
        (void)s1_at_push_ring_22k_snap(st, scr, NULL, voc, (st->prev_in + mono) >> 1, run_yin);
    }
}

void s1_at_feed_sample(s1_at_state_t *st, s1_at_scratch_t *scr,
                       const s1_voc_cfg_t *voc,
                       int32_t sl, int32_t sr, bool run_yin) {
    if (!st || !scr) return;
    s1_voc_snap_t v_snap;
    if (voc) s1_voc_snap_from_cfg(&v_snap, voc);
    S1_FAR(s1_at_feed_block)(st, scr, voc ? &v_snap : NULL, &sl, &sr, 1u, run_yin);
}

void s1_at_reset_state(s1_at_state_t *st) {
    if (!st) return;
    memset(st, 0, sizeof(*st));
    st->grain_len  = 256u;
    st->period_q16 = 128u << 16;
    st->d0_q16     = 128u << 16;
    st->d1_q16     = 256u << 16;
    st->step_q16   = 65536u;
}

S1_RAMFN void s1_at_process_block(s1_at_state_t *st, s1_at_scratch_t *scr,
                                  const uint8_t params[4],
                                  const s1_voc_snap_t *voc,
                                  int32_t *bl, int32_t *br, uint32_t n) {
    if (!st || !scr || !params || !bl || !br || n == 0u) return;
    uint8_t mix = params[0];
    if (mix == 0u) return;

    int32_t mix_w = (int32_t)mix + ((int32_t)mix >> 7);
    uint32_t cached_g_len = 0u;
    uint32_t cached_inv_g = 0u;

    for (uint32_t i = 0u; i < n; i++) {
        int32_t dry_l = bl[i];
        int32_t dry_r = br[i];
        int32_t mono  = (dry_l + dry_r) >> 1;
        if (st->filled == 0u) st->prev_in = mono;
        int32_t wet;

        st->half_tick ^= 1u;
        if (st->half_tick) {
            int32_t avg_in = (st->prev_in + mono) >> 1;
            st->prev_out = st->cur_out;
            st->cur_out  = s1_at_step_22k_fast(st, scr, params, voc, avg_in,
                                                 &cached_g_len, &cached_inv_g);
            wet = (st->prev_out + st->cur_out) >> 1;
        } else {
            st->prev_in = mono;
            wet = st->cur_out;
        }

        int32_t eff_mix = (mix_w * st->wet_env_q15) >> 15;
        if (eff_mix >= 256) {
            bl[i] = wet;
            br[i] = wet;
        } else if (eff_mix > 0) {
            int32_t eff_dry = 256 - eff_mix;
            bl[i] = (dry_l * eff_dry + wet * eff_mix) >> 8;
            br[i] = (dry_r * eff_dry + wet * eff_mix) >> 8;
        }
    }
}

void s1_at_process_sample(s1_at_state_t *st, s1_at_scratch_t *scr,
                          const volatile uint8_t params[4],
                          const s1_voc_cfg_t *voc,
                          int32_t *sl, int32_t *sr) {
    if (!st || !scr || !params || !sl || !sr) return;
    uint8_t p_snap[4];
    for (uint8_t i = 0u; i < 4u; i++) p_snap[i] = params[i];
    s1_voc_snap_t v_snap;
    if (voc) s1_voc_snap_from_cfg(&v_snap, voc);
    S1_FAR(s1_at_process_block)(st, scr, p_snap, voc ? &v_snap : NULL, sl, sr, 1u);
}

const char *s1_at_range_name(int8_t octave) {
    if (octave < 0) return "BAS";
    if (octave > 0) return "SOP";
    return "ALT";
}

void s1_at_format_note(uint8_t midi, char *out, size_t cap) {
    if (!out || cap == 0u) return;
    if (midi == 0u) {
        snprintf(out, cap, "--");
        return;
    }
    int oct = ((int)midi / 12) - 1;
    snprintf(out, cap, "%s%d", s1_voc_root_name((uint8_t)(midi % 12u)), oct);
}
