/* SPDX-License-Identifier: MPL-2.0
 * SUM-1 portable half-rate (22.05 kHz) fixed-point Auto-Tune DSP
 * (11.025 kHz YIN pitch detector + pitch-synchronous dual-head granular shifter,
 *  Retune Speed, Humanize, and Flex-Tune; no hardware access, no floats, no malloc).
 */
#ifndef S1_AUTOTUNE_H
#define S1_AUTOTUNE_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "s1_vocoder.h"

#define S1_AT_RING_LEN  1024u
#define S1_AT_RING_MASK (S1_AT_RING_LEN - 1u)
#define S1_AT_YIN_W     160u
#define S1_AT_TAU_MIN   10u
#define S1_AT_TAU_MAX   158u
#define S1_AT_HOP_22K   128u

/* Shared YIN analysis scratch (~1.28 KiB, one instance in s1_mixer_t) */
typedef struct {
    int16_t  dec[S1_AT_YIN_W + S1_AT_TAU_MAX + 2u];
    uint32_t d[S1_AT_TAU_MAX + 2u];
} s1_at_scratch_t;

/* Per-channel Auto-Tune state (~2.12 KiB) */
typedef struct {
    int16_t          ring[S1_AT_RING_LEN];
    uint16_t         wr_pos;
    uint16_t         filled;
    uint16_t         hold_frames;
    uint16_t         prev_tau_q4;
    uint8_t          half_tick;
    uint8_t          hop_cnt;
    uint8_t          vibrato_cnt;
    uint8_t          vib_age;
    int8_t           vib_dir;
    uint8_t          unvoiced_cnt;
    volatile uint8_t voiced;
    volatile uint8_t last_target_midi;
    volatile int8_t  last_cents;
    int32_t          dc_lp;
    int32_t          prev_in;
    int32_t          prev_out;
    int32_t          cur_out;
    int32_t          wet_env_q15;
    uint32_t         ph_q16;
    uint32_t         d0_q16;
    uint32_t         d1_q16;
    uint32_t         win_ph_q20;
    uint32_t         period_q16;
    uint32_t         grain_len;
    uint32_t         step_q16;
    int16_t          det_note_q8;
    int16_t          prev_note_q8;
    int16_t          tgt_note_q8;
    int16_t          shift_q8;
} s1_at_state_t;

void s1_at_reset_state(s1_at_state_t *st);

/* Process one 44.1 kHz stereo sample frame in-place (runs at 22.05 kHz with
 * linear interpolation; params[0..3] = MIX, SPD, HUM, FLX; root/scale/range
 * read from voc). */
void s1_at_process_sample(s1_at_state_t *st, s1_at_scratch_t *scr,
                          const volatile uint8_t params[4],
                          const s1_voc_cfg_t *voc,
                          int32_t *sl, int32_t *sr);

/* Block-wise RAM-resident Auto-Tune & YIN feed APIs on non-volatile snapshots */
S1_RAMFN void s1_at_process_block(s1_at_state_t *st, s1_at_scratch_t *scr,
                                  const uint8_t params[4],
                                  const s1_voc_snap_t *voc,
                                  int32_t *bl, int32_t *br, uint32_t n);
S1_RAMFN void s1_at_feed_block(s1_at_state_t *st, s1_at_scratch_t *scr,
                               const s1_voc_snap_t *voc,
                               const int32_t *bl, const int32_t *br,
                               uint32_t n, bool run_yin);

/* Shared ring-buffer & YIN helpers used by Choir (and lockstep TUN+CHO block) */
void s1_at_feed_sample(s1_at_state_t *st, s1_at_scratch_t *scr,
                       const s1_voc_cfg_t *voc,
                       int32_t sl, int32_t sr, bool run_yin);
S1_RAMFN int32_t s1_at_push_ring_22k_snap(s1_at_state_t *st, s1_at_scratch_t *scr,
                                          const uint8_t params[4],
                                          const s1_voc_snap_t *voc,
                                          int32_t mono_in, bool run_yin);
S1_RAMFN int32_t s1_at_step_22k_fast(s1_at_state_t *st, s1_at_scratch_t *scr,
                                     const uint8_t params[4],
                                     const s1_voc_snap_t *voc,
                                     int32_t mono_in,
                                     uint32_t *cached_g_len,
                                     uint32_t *cached_inv_g_q14);
S1_RAMFN uint32_t s1_at_shift_to_step_q16(int32_t shift_q8);
S1_RAMFN int32_t s1_at_read_granular_22k_fast(const s1_at_state_t *st, uint32_t *ph_q16,
                                              uint32_t grain_len, uint32_t inv_g_q14,
                                              uint32_t step_q16, uint32_t base_delay_q16);
S1_RAMFN int32_t s1_at_read_granular_22k(const s1_at_state_t *st, uint32_t *ph_q16,
                                         uint32_t grain_len, uint32_t step_q16,
                                         uint32_t base_delay_q16);

const char *s1_at_range_name(int8_t octave);
void s1_at_format_note(uint8_t midi, char *out, size_t cap);

#endif /* S1_AUTOTUNE_H */
