/* SPDX-License-Identifier: MPL-2.0
 * SUM-1 portable 4-channel fixed-point USB audio mixer, drift-locked resamplers,
 * stackable 4-parameter performance FX (per-channel + master), per-channel
 * Anti-Feedback DSP (HPF + noise gate + Bode/Hilbert frequency shifter),
 * and BPM-synced LFO / dub echo engine (no hardware access).
 *
 * Lock-free concurrency model on FM-1:
 *   - Producer (TIMER5 10 kHz ISR): calls s1_mixer_push_pcm() -> writes ring[ch] & w_idx
 *   - Consumer (ALNK0 44.1 kHz ISR): calls s1_mixer_render() -> reads ring[ch] & updates r_idx
 *   - Control  (main loop): updates atomic parameter fields (level, pan, fx params, bpm)
 */
#ifndef S1_MIXER_H
#define S1_MIXER_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "s1_stream.h"
#include "s1_vocoder.h"
#include "s1_autotune.h"
#include "s1_choir.h"

#define S1_DAC_RATE      44100u
#define S1_RING_FRAMES   1024u   /* power of 2: ~23 ms @ 44.1 kHz, ~64 ms @ 16 kHz */
#define S1_RING_MASK     (S1_RING_FRAMES - 1u)
#define S1_ECHO_FRAMES   16384u  /* power of 2: ~371 ms max dub echo (32 KiB) */
#define S1_ECHO_MASK     (S1_ECHO_FRAMES - 1u)
#define S1_REV_PRE_LEN   1024u   /* power of 2: ~46 ms pre-delay @ 22.05 kHz */
#define S1_REV_PRE_MASK  (S1_REV_PRE_LEN - 1u)
#define S1_STUT_FRAMES   8192u   /* ~371 ms stutter capture @ 22.05 kHz (16 KiB) */
#define S1_FX_PARAMS     4u
#define S1_BPM_MIN       40u
#define S1_BPM_MAX       240u
#define S1_BPM_DEFAULT   120u

/* 16 white-key audio effects:
 *   0..12 (F3..D5): contiguous Master + Channel stackable FX
 *   13..15 (E5..G5): channel-only vocal/mic FX (contiguous at right end) */
typedef enum {
    S1_FX_LPF    = 0,  /* W1  (F3): Low-Pass Filter     (AMT / RES / DRV / MIX) */
    S1_FX_HPF    = 1,  /* W2  (G3): High-Pass Filter    (AMT / SLP / AIR / MIX) */
    S1_FX_CRUSH  = 2,  /* W3  (A3): Bitcrush & Decimate (AMT / BIT / DEC / TON) */
    S1_FX_DRIVE  = 3,  /* W4  (B3): Warm Overdrive      (AMT / TON / ASY / MIX) */
    S1_FX_GATE   = 4,  /* W5  (C4): BPM Rhythmic Gate   (AMT / DIV / DTY / SMH) */
    S1_FX_TREM   = 5,  /* W6  (D4): BPM Auto-Pan/Trem   (AMT / DIV / PAN / SHP) */
    S1_FX_MONO   = 6,  /* W7  (E4): Mono / Width        (AMT / BAS / BAL / SID) */
    S1_FX_KILL   = 7,  /* W8  (F4): Band Kill / DJ Cut  (AMT / MOD / FRQ / MIX) */
    S1_FX_ECHO   = 8,  /* W9  (G4): BPM Dub Echo Send   (SND / DIV / FBK / TON) */
    S1_FX_REVERB = 9,  /* W10 (A4): Reverb Send         (SND / DEC / DMP / PRE) */
    S1_FX_COMP   = 10, /* W11 (B4): Compressor / Pump   (AMT / THR / PMP / MUP) */
    S1_FX_PHASER = 11, /* W12 (C5): 4-Stage Phaser      (AMT / RAT / FBK / CLR) */
    S1_FX_STUT   = 12, /* W13 (D5): BPM Beat Stutter    (AMT / DIV / PIT / DEC) */
    S1_FX_MASTER_COUNT = 13,
    S1_FX_TUNE   = 13, /* W14 (E5): Auto-Tune (ch only) (MIX / SPD / HUM / FLX) */
    S1_FX_CHOIR  = 14, /* W15 (F5): Choir (ch only)     (MIX / VOI / SPR / MOD) */
    S1_FX_AFB    = 15, /* W16 (G5): Anti-FB (ch only)   (AMT / GAT / SHF / HPF) */
    S1_FX_COUNT  = 16
} s1_fx_id_t;

#define S1_FX_BIT(id) (1u << (uint32_t)(id))

/* 4-parameter block for one FX slot; p[0] == 0 means bypassed/disabled */
typedef struct {
    volatile uint8_t p[S1_FX_PARAMS];
} s1_fx_slot_t;

typedef enum {
    S1_IN_STEREO     = 0, /* ST  */
    S1_IN_LEFT       = 1, /* L   */
    S1_IN_RIGHT      = 2, /* R   */
    S1_IN_MONO       = 3, /* L+R */
    S1_IN_MODE_COUNT = 4
} s1_in_mode_t;

/* Per-channel Stage-0 Input Strip (configured via EDIT Page 2) */
typedef struct {
    volatile int8_t  pre_db;    /* -12..+18 dB (default 0) */
    volatile uint8_t in_mode;   /* s1_in_mode_t (default ST) */
    volatile uint8_t phase_inv; /* 0 = NRM, 1 = INV (default 0) */
    volatile uint8_t low_cut;   /* 0=OFF, 1=80Hz, 2=120Hz, 3=180Hz */
} s1_ch_in_t;

/* Per-bus 3-band parametric/shelving EQ (-12..+12 dB, flat = 0) */
typedef struct {
    volatile int8_t  low_db;   /* -12..+12 dB (160 Hz shelf) */
    volatile int8_t  mid_db;   /* -12..+12 dB (bell) */
    volatile int8_t  hi_db;    /* -12..+12 dB (3.5 kHz shelf) */
    volatile uint8_t mid_frq;  /* 0..255 -> 250 Hz..4.0 kHz (default 128 ~1.1 kHz) */
} s1_eq_cfg_t;

typedef struct {
    int32_t lo_l, lo_r;
    int32_t hi_l, hi_r;
    int32_t mbp_l, mbp_r;
    int32_t mlp_l, mlp_r;
} s1_eq_state_t;

/* Master talkover / sidechain ducker (audio on CH[src-1] ducks all other channels) */
typedef struct {
    volatile uint8_t src;     /* 0=OFF, 1..4=CH1..CH4 */
    volatile uint8_t depth;   /* 0..255 -> 0..-24 dB (default 128 ~-12 dB) */
    volatile uint8_t thresh;  /* 0..255 sensitivity (default 96) */
    volatile uint8_t rel;     /* 0..255 -> 50 ms..1.5 s (default 96) */
} s1_duck_cfg_t;

#define S1_SCENE_COUNT     2u
#define S1_SCENE_CH_FX_CNT (S1_FX_AFB) /* 15 creative FX (LP..CH); preserves Anti-FB & Input Strip */

typedef struct {
    uint8_t level;
    int8_t  pan;
    uint8_t mute;
    uint8_t solo;
    int8_t  low_db;
    int8_t  mid_db;
    int8_t  hi_db;
    uint8_t mid_frq;
    uint8_t fx[S1_SCENE_CH_FX_CNT][S1_FX_PARAMS];
} s1_scene_ch_t;

typedef struct {
    uint8_t       valid;
    uint8_t       master_trim;
    int8_t        master_pan;
    uint8_t       master_mute;
    uint8_t       master_lim;
    uint8_t       master_mono;
    uint8_t       song_root;
    uint8_t       song_scale;
    int8_t        low_db;
    int8_t        mid_db;
    int8_t        hi_db;
    uint8_t       mid_frq;
    uint8_t       master_fx[S1_FX_MASTER_COUNT][S1_FX_PARAMS];
    s1_scene_ch_t ch[S1_MAX_CH];
} s1_scene_t;

/* 2nd-order all-pass state for Hilbert 90-degree quadrature splitter */
typedef struct {
    int32_t x1, x2, y1, y2;
} s1_ap2_t;

typedef struct {
    int32_t  hpf_l, hpf_r;
    int32_t  env;             /* smoothed mono envelope (0..32767) */
    int32_t  gate_gain;       /* smoothed Q15 gate gain (0..32768) */
    s1_ap2_t a1, a2, b1, b2;  /* 4-stage Hilbert I/Q filter (mono sum for mic shift) */
    int32_t  a_dly;           /* 1-sample alignment delay on branch A */
    uint32_t osc_phase;       /* Q32 oscillator phase for +0..12 Hz shift */
} s1_afb_state_t;

typedef struct {
    int32_t  lp1_l, lp1_r, lp2_l, lp2_r;
    int32_t  hp1_l, hp1_r, hp2_l, hp2_r;
    int32_t  drv_lp_l, drv_lp_r;
    int32_t  crs_lp_l, crs_lp_r;
    int32_t  mono_lp_l, mono_lp_r;
    int32_t  kill_lp_l, kill_lp_r, kill_hp_l, kill_hp_r;
    int32_t  gate_env;         /* Q15 smooth gate gain */
    int32_t  comp_env;         /* compressor peak envelope */
    int32_t  comp_gain;        /* Q15 smooth compressor gain */
    int32_t  ph_ap_l[4];       /* 4-stage phaser allpass state (L) */
    int32_t  ph_ap_r[4];       /* 4-stage phaser allpass state (R) */
    int32_t  ph_fb_l, ph_fb_r;
    uint32_t ph_lfo;
    int16_t  hold_l, hold_r;
    uint8_t  hold_cnt;
} s1_dsp_state_t;

/* Shared half-rate (22.05 kHz) 4-comb + 2-allpass stereo Reverb send bus (~7.8 KiB) */
typedef struct {
    int16_t  pre[S1_REV_PRE_LEN];
    int16_t  c0[557];
    int16_t  c1[593];
    int16_t  c2[631];
    int16_t  c3[677];
    int16_t  ap0[113];
    int16_t  ap1[277];
    uint16_t pre_pos;
    uint16_t cp[4];
    uint16_t app[2];
    int32_t  clp[4];
    int32_t  prev_l, prev_r;
    int32_t  cur_l, cur_r;
    uint32_t tail_cnt;
    uint8_t  half_tick;
} s1_reverb_t;

/* Shared half-rate (22.05 kHz) BPM-synced Beat Stutter engine (~16.4 KiB) */
typedef struct {
    int16_t  buf[S1_STUT_FRAMES];
    uint16_t wr_pos;
    uint16_t cap_len;
    uint32_t rd_q16;
    uint32_t slice_len;
    int32_t  prev_out;
    int32_t  cur_out;
    int32_t  rep_gain;
    int8_t   owner_bus; /* -2=none, -1=Master, 0..3=CH */
    uint8_t  frozen;
    uint8_t  half_tick;
} s1_stut_t;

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
    int32_t           err_ema_q4;
    int16_t           prev_l, prev_r;
    uint32_t          underruns;
    uint32_t          overruns;

    /* Per-channel user strip parameters */
    volatile uint8_t  level;       /* 0..255 (default 200 ~0 dB) */
    volatile int8_t   pan;         /* -64 (L) .. 0 (C) .. +64 (R) */
    volatile uint8_t  mute;        /* 0/1 */
    volatile uint8_t  solo;        /* 0/1 */
    s1_ch_in_t        in_cfg;
    int32_t           in_lc_l;
    int32_t           in_lc_r;
    s1_eq_cfg_t       eq;
    s1_eq_state_t     eq_st;

    /* Per-channel Anti-Feedback DSP state (W12 AFB FX) */
    s1_afb_state_t    afb_st;

    /* Per-channel vocoder config (activated on one channel at a time via LFO),
     * Auto-Tune DSP state (W10 TUN FX), and Choir DSP state (W11 CHO FX) */
    s1_voc_cfg_t      voc;
    s1_at_state_t     at_st;
    s1_cho_state_t    cho_st;

    /* 16 per-channel FX slots (p[0] == 0 -> off) */
    s1_fx_slot_t      fx[S1_FX_COUNT];
    s1_dsp_state_t    dsp;
    volatile uint8_t  fx_bypass;

    /* Live post-fader L/R peak meters (0..32767, decayed by s1_mixer_meter_tick) */
    volatile uint16_t peak_l;
    volatile uint16_t peak_r;
    volatile uint16_t peak_hold_l;
    volatile uint16_t peak_hold_r;
    uint8_t           hold_cnt_l;
    uint8_t           hold_cnt_r;
    volatile uint8_t  clip;
    int32_t           cur_gl;
    int32_t           cur_gr;
    uint8_t           gain_init;
} s1_mix_ch_t;

typedef struct {
    s1_mix_ch_t       ch[S1_MAX_CH];

    /* Master bus controls */
    volatile uint8_t  master_vol;   /* 0..255 (from physical MASTER pot) */
    volatile uint8_t  master_trim;  /* 0..255 (default 200 ~0 dB, SELECT encoder) */
    volatile uint8_t  master_mute;  /* 0/1 */
    volatile uint8_t  dac_enabled;  /* 1 = output to CS4344, 0 = silence */
    volatile int8_t   master_pan;   /* -64..+64 balance (ALGORITHM encoder) */
    volatile uint8_t  song_root;    /* 0..11 C..B (Global Song Key root, EDIT Master K1) */
    volatile uint8_t  song_scale;   /* 0..S1_VOC_SCL_COUNT-1 (Global Song Scale, EDIT Master K2) */
    volatile uint8_t  master_lim;   /* 0..255 soft-limiter drive/glue (EDIT Master K3) */
    volatile uint8_t  master_mono;  /* 0=ST, 1=MONO sum (EDIT Master K4) */
    volatile uint8_t  master_fx_bypass;
    volatile uint8_t  master_fade_out;
    int32_t           master_fade_q20;
    s1_eq_cfg_t       master_eq;
    s1_eq_state_t     master_eq_st;
    s1_duck_cfg_t     duck;
    int32_t           duck_env;
    int32_t           duck_gain_q15;
    volatile uint8_t  duck_active;

    /* Master BPM clock (synced to USB-MIDI Clock + rhythmic FX) */
    volatile uint16_t bpm;          /* 40..240 BPM (default 120) */
    volatile uint8_t  bpm_running;  /* 0 = stopped (default), 1 = MIDI transport playing */
    uint32_t          beat_phase;   /* Q24 phase within one quarter note (wraps at 2^24) */

    /* 13 stackable Master FX slots (0..12 active; 13..15 unused on Master) */
    s1_fx_slot_t      master_fx[S1_FX_COUNT];
    s1_dsp_state_t    master_dsp;

    /* Master peak meters & clip indicator */
    volatile uint16_t master_peak_l;
    volatile uint16_t master_peak_r;
    volatile uint16_t master_hold_l;
    volatile uint16_t master_hold_r;
    uint8_t           master_hold_cnt_l;
    uint8_t           master_hold_cnt_r;
    volatile uint8_t  master_clip;
    int32_t           master_cur_gl;
    int32_t           master_cur_gr;
    uint8_t           master_gain_init;

    /* Shared BPM-synced dub echo delay bus (mono 16-bit -> stereo tape-damped return) */
    int16_t           echo_buf[S1_ECHO_FRAMES];
    uint32_t          echo_pos;
    int32_t           echo_lp;

    /* Shared stereo Reverb send bus & BPM Beat Stutter engine */
    s1_reverb_t       rev;
    s1_stut_t         stut;

    /* Shared polyphonic vocoder engine (assigned to one channel when voc_ch >= 0) */
    volatile int8_t   voc_ch;
    volatile int8_t   tuner_ch;
    volatile uint8_t  voc_notes[S1_VOC_VOICES];
    s1_voc_state_t    voc_st;

    /* Shared YIN analysis scratch for per-channel Auto-Tune (used inside ALNK0 ISR) */
    s1_at_scratch_t   at_scratch;

    /* Control-side RAM only: last nonzero amount when an incoming CC turns an
     * effect off (bus 0 = Master, 1..4 = inputs). No flash layout change. */
    uint8_t           remote_fx_amount[S1_MAX_CH + 1u][S1_FX_COUNT];
} s1_mixer_t;

void s1_mixer_init(s1_mixer_t *m);
void s1_mixer_reset_fx_slot(s1_fx_slot_t *slot, uint8_t fx_id);
void s1_mixer_reset_ch_in(s1_ch_in_t *in);
void s1_mixer_reset_eq(s1_eq_cfg_t *eq);
void s1_mixer_reset_duck(s1_duck_cfg_t *d);
void s1_mixer_reset_fx(s1_mixer_t *m, int8_t ch_or_master, uint8_t fx_id);
void s1_mixer_reset_channel(s1_mixer_t *m, uint8_t idx);
void s1_mixer_reset_master(s1_mixer_t *m);
s1_voc_cfg_t s1_mixer_eff_voc(const s1_mixer_t *m, uint8_t ch);

/* Configure/activate channel idx for a newly enumerated USB audio source (or active=0 to clear) */
void s1_mixer_set_channel_source(s1_mixer_t *m, uint8_t idx, bool active, uint32_t src_rate);

/* Returns pointer to the FX slot array for ch (0..3) or Master (ch < 0) */
s1_fx_slot_t *s1_mixer_bus_fx(s1_mixer_t *m, int8_t ch_or_master);

/* Bitmask of enabled FX (p[0] > 0) for ch (0..3) or Master (ch < 0) */
uint16_t s1_mixer_bus_fx_mask(const s1_mixer_t *m, int8_t ch_or_master);

/* Explicit FX ON/OFF: OFF remembers p[0]; ON restores it or 128 if never set.
 * Returns true only on a change. Does not change the other three parameters. */
bool s1_mixer_set_fx_enabled(s1_mixer_t *m, int8_t ch_or_master, uint8_t fx_id, bool enabled);

/* Producer (USB ISR): decode raw UAC1 PCM packet (16/24-bit LE, 1..8 ch) into channel ring */
void s1_mixer_push_pcm(s1_mixer_t *m, uint8_t idx, const uint8_t *p, uint32_t n,
                       uint8_t channels, uint8_t subframe);

/* Optional CPU1 parallel channel DSP hooks (installed by FM-1 platform at boot) */
typedef void (*s1_c1_job_fn)(uint32_t arg);
typedef int  (*s1_c1_run_fn)(s1_c1_job_fn fn, uint32_t arg);
typedef int  (*s1_c1_wait_fn)(void);
void s1_mixer_set_cpu1_hooks(s1_c1_run_fn run_fn, s1_c1_wait_fn wait_fn);

/* Consumer (ALNK0 DAC ISR): resample, Anti-FB, stackable FX, mix into stereo Q23 buffer */
S1_RAMFN void s1_mixer_render(s1_mixer_t *m, int32_t *out_q23_lr, uint32_t num_frames);

/* Call periodically from UI loop (~30 Hz) to smoothly decay peak meters */
void s1_mixer_meter_tick(s1_mixer_t *m);

/* Human-readable full name (LPF/ECHO), 2-letter row tag (LP/EC), and K1-K4 param names */
const char *s1_fx_name(uint8_t fx_id);
const char *s1_fx_tag(uint8_t fx_id);
const char *s1_fx_param_name(uint8_t fx_id, uint8_t param_idx);
void s1_fx_format_param(uint8_t fx_id, uint8_t param_idx, uint8_t val, char *out, size_t cap);
const char *s1_in_mode_name(uint8_t mode);
const char *s1_low_cut_name(uint8_t lc);
void s1_eq_format_frq(uint8_t frq, char *out, size_t cap);
void s1_duck_format_rel(uint8_t rel, char *out, size_t cap);

#endif /* S1_MIXER_H */
