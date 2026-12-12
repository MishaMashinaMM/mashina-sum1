/* SPDX-License-Identifier: MPL-2.0
 * SUM-1 portable half-rate (22.05 kHz) 4-voice fixed-point Choir / Harmonizer DSP.
 * Shares the channel's 22.05 kHz Auto-Tune ring buffer and YIN pitch tracker so
 * stacking TUN + CHO runs in a single granular pass with zero double-windowing.
 */
#ifndef S1_CHOIR_H
#define S1_CHOIR_H

#include <stdint.h>
#include <stdbool.h>
#include "s1_autotune.h"

#define S1_CHO_VOICES 4u

typedef enum {
    S1_CHO_VOI_UNI = 0, /* Unison 4-voice ensemble */
    S1_CHO_VOI_OCT = 1, /* -12 / +12 / 0 / -12 */
    S1_CHO_VOI_3RD = 2, /* Diatonic +3rd / -3rd */
    S1_CHO_VOI_5TH = 3, /* +5th / -oct / -5th / +oct */
    S1_CHO_VOI_TRI = 4, /* Diatonic triad + sub octave */
    S1_CHO_VOI_7TH = 5, /* Diatonic 7th chord */
    S1_CHO_VOI_OPN = 6, /* Open cathedral (-5th / +3rd / +oct / +5th) */
    S1_CHO_VOI_SUB = 7, /* Low bass choir (-oct / -5th / 0 / -oct) */
    S1_CHO_VOI_COUNT = 8
} s1_cho_voicing_t;

/* Per-channel Choir DSP state (~80 bytes) */
typedef struct {
    uint32_t ph_q16[S1_CHO_VOICES];
    uint32_t lfo_ph[S1_CHO_VOICES];
    int16_t  cur_iv_q8[S1_CHO_VOICES];
    int32_t  hpf_l, hpf_r;
    int32_t  lpf_l, lpf_r;
    int32_t  prev_l, prev_r;
    int32_t  cur_l, cur_r;
    int32_t  vgate_q15;
    uint8_t  active_seen;
} s1_cho_state_t;

void s1_cho_reset_state(s1_cho_state_t *st);
bool s1_cho_needs_yin(uint8_t voi_param);
const char *s1_cho_voicing_name(uint8_t id);

/* Process one 44.1 kHz stereo sample frame in-place (synced to at->half_tick;
 * params[0..3] = MIX, VOI, SPR, MOD; tune_mix = channel TUN MIX param). */
void s1_cho_process_sample(s1_cho_state_t *st, const s1_at_state_t *at,
                           const volatile uint8_t params[4],
                           uint8_t tune_mix, const s1_voc_cfg_t *voc,
                           int32_t *sl, int32_t *sr);

/* Lockstep block-wise Auto-Tune (or YIN feed) + 4-voice Choir in .ram_text,
 * preserving exact at->half_tick / at->wr_pos alignment across TUN + CHO. */
S1_RAMFN void s1_cho_process_with_at_block(s1_cho_state_t *st, s1_at_state_t *at,
                                           s1_at_scratch_t *scr,
                                           const uint8_t cho_p[4],
                                           const uint8_t tun_p[4], bool tun_on,
                                           const s1_voc_snap_t *voc,
                                           int32_t *bl, int32_t *br, uint32_t n);

#endif /* S1_CHOIR_H */
