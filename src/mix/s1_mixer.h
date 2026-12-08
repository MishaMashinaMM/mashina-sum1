/* SPDX-License-Identifier: MPL-2.0
 * SUM-1 portable 4-channel fixed-point USB audio mixer, drift-locked resamplers,
 * and per-channel / master real-time performance FX engine (no hardware access).
 *
 * Lock-free concurrency model on FM-1:
 *   - Producer (TIMER5 10 kHz ISR): calls s1_mixer_push_pcm() -> writes ring[ch] & w_idx
 *   - Consumer (ALNK0 44.1 kHz ISR): calls s1_mixer_render() -> reads ring[ch] & updates r_idx
 *   - Control  (main loop): updates atomic parameter fields (level, pan, filter, fx_mask, mute/solo)
 */
#ifndef S1_MIXER_H
#define S1_MIXER_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "s1_stream.h"

#define S1_DAC_RATE      44100u
#define S1_RING_FRAMES   1024u   /* power of 2: ~23 ms @ 44.1 kHz, ~64 ms @ 16 kHz */
#define S1_RING_MASK     (S1_RING_FRAMES - 1u)
#define S1_ECHO_FRAMES   16384u  /* power of 2: ~371 ms mono slapback/dub echo (32 KiB) */
#define S1_ECHO_MASK     (S1_ECHO_FRAMES - 1u)

/* 9 white-key audio effects (applicable per-channel OR on merged master output) */
typedef enum {
    S1_FX_LPF   = 0,  /* W1 (F3): warm resonant low-pass sweep */
    S1_FX_HPF   = 1,  /* W2 (G3): DJ bass-kill high-pass */
    S1_FX_CRUSH = 2,  /* W3 (A3): 6-bit + 4x sample-and-hold bitcrush */
    S1_FX_DRIVE = 3,  /* W4 (B3): warm overdrive saturation */
    S1_FX_GATE  = 4,  /* W5 (C4): rhythmic 8 Hz stutter gate */
    S1_FX_TREM  = 5,  /* W6 (D4): stereo auto-pan / tremolo */
    S1_FX_MONO  = 6,  /* W7 (E4): mono collapse (or stereo narrow) */
    S1_FX_KILL  = 7,  /* W8 (F4): instant DJ cut / mute drop */
    S1_FX_ECHO  = 8,  /* W9 (G4): dub echo send (371 ms feedback delay) */
    S1_FX_COUNT = 9
} s1_fx_id_t;

#define S1_FX_BIT(id) (1u << (uint32_t)(id))

typedef struct {
    /* 1-pole LP/HP filter state (Q15 audio) */
    int32_t lp_l, lp_r;
    int32_t hp_l, hp_r;
    int32_t dj_l, dj_r;
    /* Bitcrush sample-and-hold state */
    int16_t hold_l, hold_r;
    uint8_t hold_cnt;
} s1_dsp_state_t;

typedef struct {
    /* Lock-free SPSC stereo PCM ring (written by USB ISR, read by DAC ISR) */
    int16_t           ring[S1_RING_FRAMES * 2u];
    volatile uint32_t w_idx;
    volatile uint32_t r_idx;

    /* Source stream format & drift-locked resampler state */
    volatile uint8_t  active;      /* 1 when USB channel is attached */
    volatile uint32_t src_rate;    /* Hz (8000..48000) */
    uint8_t           primed;
    uint32_t          pos_q16;
    int16_t           prev_l, prev_r;
    uint32_t          underruns;
    uint32_t          overruns;

    /* Per-channel user strip parameters */
    volatile uint8_t  level;       /* 0..255 (default 200 ~0 dB) */
    volatile int8_t   pan;         /* -64 (L) .. 0 (C) .. +64 (R) */
    volatile int8_t   filter;      /* -64 (LPF) .. 0 (OFF) .. +64 (HPF) */
    volatile uint8_t  drive;       /* 0..255 warm saturation */
    volatile uint8_t  mute;        /* 0/1 */
    volatile uint8_t  solo;        /* 0/1 */
    volatile uint16_t fx_latched;  /* latched white-key FX bitmask */
    volatile uint16_t fx_momentary;/* momentary held white-key FX bitmask */

    /* Live post-fader L/R peak meters (0..32767, decayed by s1_mixer_meter_tick) */
    volatile uint16_t peak_l;
    volatile uint16_t peak_r;

    s1_dsp_state_t    dsp;
} s1_mix_ch_t;

typedef struct {
    s1_mix_ch_t       ch[S1_MAX_CH];

    /* Master bus controls */
    volatile uint8_t  master_vol;   /* 0..255 (from physical MASTER pot) */
    volatile uint8_t  master_mute;  /* 0/1 */
    volatile uint8_t  dac_enabled;  /* 1 = output to CS4344, 0 = silence */
    volatile int8_t   master_filter;/* -64 (LPF) .. 0 (OFF) .. +64 (HPF) */
    volatile uint8_t  master_drive; /* 0..255 */
    volatile int8_t   master_pan;   /* -64..+64 balance */
    volatile uint16_t master_fx_latched;
    volatile uint16_t master_fx_momentary;

    /* Master peak meters & clip indicator */
    volatile uint16_t master_peak_l;
    volatile uint16_t master_peak_r;
    volatile uint8_t  master_clip;

    /* Shared LFO phase for GATE & TREM (incremented per output sample) */
    uint32_t          lfo_phase;
    s1_dsp_state_t    master_dsp;

    /* Shared 371 ms dub echo delay buffer (16-bit mono sum -> stereo feedback return) */
    int16_t           echo_buf[S1_ECHO_FRAMES];
    uint32_t          echo_pos;
} s1_mixer_t;

void s1_mixer_init(s1_mixer_t *m);
void s1_mixer_reset_channel(s1_mixer_t *m, uint8_t idx);
void s1_mixer_reset_master(s1_mixer_t *m);

/* Configure/activate channel idx for a newly enumerated USB audio source (or active=0 to clear) */
void s1_mixer_set_channel_source(s1_mixer_t *m, uint8_t idx, bool active, uint32_t src_rate);

/* Producer (USB ISR): decode raw UAC1 PCM packet (16/24-bit LE, 1..8 ch) into channel ring */
void s1_mixer_push_pcm(s1_mixer_t *m, uint8_t idx, const uint8_t *p, uint32_t n,
                       uint8_t channels, uint8_t subframe);

/* Consumer (ALNK0 DAC ISR): resample, process per-channel + master FX, mix into stereo Q23 buffer */
void s1_mixer_render(s1_mixer_t *m, int32_t *out_q23_lr, uint32_t num_frames);

/* Call periodically from UI loop (~20..30 Hz) to smoothly decay peak meters */
void s1_mixer_meter_tick(s1_mixer_t *m);

/* Human-readable short name for white-key FX 0..S1_FX_COUNT-1 */
const char *s1_fx_name(uint8_t fx_id);

#endif /* S1_MIXER_H */
