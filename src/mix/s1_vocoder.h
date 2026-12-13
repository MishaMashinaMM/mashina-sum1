/* SPDX-License-Identifier: MPL-2.0
 * SUM-1 portable 12-band half-rate (22.05 kHz) fixed-point polyphonic channel
 * vocoder with scale quantizer, automatic chords, 7 carrier waveforms, and
 * unvoiced sibilance pass-through (no hardware access, no floats, no malloc).
 */
#ifndef S1_VOCODER_H
#define S1_VOCODER_H

#include <stdint.h>
#include <stdbool.h>
#include "s1_dsp.h"

#define S1_VOC_BANDS      12u
#define S1_VOC_VOICES     4u
#define S1_VOC_WHITE_KEYS 16u
#define S1_VOC_HOLD_KEY   25u /* F#5 (rightmost black key on 27-key keyboard) */

typedef enum {
    S1_VOC_CAR_SAW = 0,
    S1_VOC_CAR_SUB = 1,
    S1_VOC_CAR_SUP = 2,
    S1_VOC_CAR_PLS = 3,
    S1_VOC_CAR_SQR = 4,
    S1_VOC_CAR_SYN = 5,
    S1_VOC_CAR_WHS = 6,
    S1_VOC_CAR_COUNT = 7
} s1_voc_carrier_t;

typedef enum {
    S1_VOC_SCL_CHR = 0,
    S1_VOC_SCL_MAJ = 1,
    S1_VOC_SCL_MIN = 2,
    S1_VOC_SCL_DOR = 3,
    S1_VOC_SCL_MIX = 4,
    S1_VOC_SCL_PMJ = 5,
    S1_VOC_SCL_PMN = 6,
    S1_VOC_SCL_BLU = 7,
    S1_VOC_SCL_COUNT = 8
} s1_voc_scale_t;

typedef enum {
    S1_VOC_CHD_OFF  = 0,
    S1_VOC_CHD_OCT  = 1,
    S1_VOC_CHD_5TH  = 2,
    S1_VOC_CHD_TRI  = 3,
    S1_VOC_CHD_7TH  = 4,
    S1_VOC_CHD_SUS2 = 5,
    S1_VOC_CHD_SUS4 = 6,
    S1_VOC_CHD_COUNT = 7
} s1_voc_chord_t;

/* Per-channel vocoder parameters (persisted per USB device on SAVE) */
typedef struct {
    volatile uint8_t mix;     /* 0 = bypass/dry .. 255 = 100% vocoded (default 255) */
    volatile uint8_t carrier; /* 0..S1_VOC_CAR_COUNT-1 (default SAW) */
    volatile uint8_t root;    /* 0..11 C..B (default C) */
    volatile uint8_t scale;   /* 0..S1_VOC_SCL_COUNT-1 (default MAJ) */
    volatile uint8_t chord;   /* 0..S1_VOC_CHD_COUNT-1 (default OFF / 4-voice poly) */
    volatile int8_t  octave;  /* -1..+1 (default 0) */
    volatile int8_t  formant; /* -3..+3 band formant shift (default 0) */
    volatile uint8_t release; /* 0..255 envelope release/smear (default 64) */
    volatile uint8_t key_ovr; /* 0 = GLB (follow song key), 1 = CH override (default 0) */
} s1_voc_cfg_t;

/* Non-volatile snapshot of s1_voc_cfg_t for zero-reload block DSP */
typedef struct {
    uint8_t mix;
    uint8_t carrier;
    uint8_t root;
    uint8_t scale;
    uint8_t chord;
    uint8_t release;
    uint8_t key_ovr;
    int8_t  octave;
    int8_t  formant;
} s1_voc_snap_t;

S1_INL void s1_voc_snap_from_cfg(s1_voc_snap_t *dst, const s1_voc_cfg_t *src) {
    dst->mix     = src->mix;
    dst->carrier = src->carrier;
    dst->root    = src->root;
    dst->scale   = src->scale;
    dst->chord   = src->chord;
    dst->release = src->release;
    dst->key_ovr = src->key_ovr;
    dst->octave  = src->octave;
    dst->formant = src->formant;
}

typedef struct {
    int32_t x1, x2;
    int32_t y1, y2;
} s1_voc_bq_t;

/* Shared half-rate (22.05 kHz) 12-band channel vocoder DSP state (~660 bytes) */
typedef struct {
    s1_voc_bq_t mod_bq[S1_VOC_BANDS];
    s1_voc_bq_t car_bq[S1_VOC_BANDS];
    int32_t     env[S1_VOC_BANDS];     /* Q8 smoothed per-band modulator envelope */
    uint32_t    phase[S1_VOC_VOICES];
    uint32_t    phase2[S1_VOC_VOICES];
    int32_t     v_env[S1_VOC_VOICES];  /* Q15 smooth voice amplitude (0..32768) */
    uint8_t     v_note[S1_VOC_VOICES]; /* last nonzero MIDI note for smooth release */
    int32_t     mod_dc;                /* 1-pole DC/hum blocker on modulator */
    int32_t     mod_pre_x1;            /* modulator +6 dB/oct speech pre-emphasis delay */
    int32_t     car_pre_x1;            /* carrier +6 dB/oct harmonic pre-emphasis delay */
    int32_t     mod_env;               /* Q8 smoothed broadband modulator level */
    int32_t     gate_q15;              /* smooth idle modulator noise gate (0..32768) */
    int32_t     mod_lp;                /* 1-pole LP for sibilance HPF split */
    int32_t     sib_env;               /* smoothed unvoiced high-frequency envelope */
    uint32_t    lfsr;                  /* 32-bit noise generator for WHS + sibilance */
    int32_t     prev_in;               /* previous 44.1 kHz sample for 2-tap anti-alias decimation */
    int32_t     prev_out;              /* previous 22.05 kHz sample for 2x interpolation */
    int32_t     cur_out;               /* current 22.05 kHz sample */
    uint8_t     half_tick;             /* toggles 0/1 every 44.1 kHz frame */
} s1_voc_state_t;

void s1_voc_cfg_default(s1_voc_cfg_t *cfg);
void s1_voc_reset_state(s1_voc_state_t *st);

/* Process one 44.1 kHz stereo sample frame in-place (runs vocoder at 22.05 kHz
 * with linear interpolation and dry/wet blend controlled by cfg->mix). */
void s1_voc_process_sample(s1_voc_state_t *st, const s1_voc_cfg_t *cfg,
                           const volatile uint8_t notes[S1_VOC_VOICES],
                           int32_t *sl, int32_t *sr);

/* Block-wise RAM-resident vocoder processing on non-volatile snapshots */
S1_RAMFN void s1_voc_process_block(s1_voc_state_t *st, const s1_voc_snap_t *cfg,
                                   const uint8_t notes[S1_VOC_VOICES],
                                   int32_t *bl, int32_t *br, uint32_t n);

/* Map a 16-bit white-key mask into up to 4 MIDI note numbers (0 = inactive) */
void s1_voc_build_notes(const s1_voc_cfg_t *cfg, uint16_t wkey_mask,
                        uint8_t last_wkey, uint8_t out_notes[S1_VOC_VOICES]);

/* True if white key wkey_idx (0..15) falls on the active root degree */
bool s1_voc_is_root_wkey(const s1_voc_cfg_t *cfg, uint8_t wkey_idx);

/* 12-bit pitch-class mask (bit 0 = C .. bit 11 = B) for root + scale */
S1_RAMFN uint16_t s1_voc_scale_mask(uint8_t root, uint8_t scale);

/* Semitone offset (clamped -12..+12) for shifting base_midi by `steps` scale degrees */
S1_RAMFN int8_t s1_voc_diatonic_shift(uint8_t base_midi, int8_t steps, uint8_t root, uint8_t scale);

const char *s1_voc_carrier_name(uint8_t id);
const char *s1_voc_root_name(uint8_t id);
const char *s1_voc_scale_name(uint8_t id);
const char *s1_voc_chord_name(uint8_t id);

#endif /* S1_VOCODER_H */
