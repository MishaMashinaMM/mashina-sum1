/* SPDX-License-Identifier: MPL-2.0 */
#include "s1_mixer.h"
#include <string.h>

static inline int32_t clamp32(int32_t v, int32_t lo, int32_t hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

static inline uint16_t abs16(int32_t v) {
    if (v < 0) v = -v;
    return (uint16_t)(v > 32767 ? 32767 : v);
}

/* Soft saturation curve on Q15 [-32768..32767] -> smooth warm overdrive without harsh digital wrap */
static inline int32_t soft_clip_q15(int32_t x) {
    if (x > 49152)  return 32767;
    if (x < -49152) return -32768;
    if (x <= 16384 && x >= -16384) return x;
    /* Smooth quadratic knee between 16384 and 49152 -> asymptotically approaches +-32767 */
    int32_t ax = (x < 0) ? -x : x;
    int32_t d  = ax - 16384;                           /* 0..32768 */
    int32_t y  = 16384 + d - (int32_t)(((uint32_t)d * (uint32_t)d) >> 16);
    if (y > 32767) y = 32767;
    return (x < 0) ? -y : y;
}

/* Smooth soft limiter for final 24-bit Q23 DAC output [-8388608..+8388607] */
static inline int32_t soft_clip_q23(int32_t x, uint8_t *clipped) {
    /* Knee starts at 75% full scale (6,291,456), soft-saturates cleanly to +-8,388,607 */
    const int32_t knee = 6291456;
    const int32_t lim  = 8388607;
    int32_t ax = (x < 0) ? -x : x;
    if (ax <= knee) return x;
    if (clipped) *clipped = 1u;
    if (ax >= 24000000) return (x < 0) ? -lim : lim;
    int32_t over = ax - knee;
    /* Rational soft saturation: knee + (over * 2097151) / (over + 2097152) */
    uint32_t num = (uint32_t)over;
    uint32_t den = num + 2097152u;
    /* Pure 32-bit scaled division (shift by 10 to prevent overflow) */
    uint32_t add = ((num >> 4) * (2097151u >> 10)) / ((den >> 14) ? (den >> 14) : 1u);
    int32_t y = knee + (int32_t)add;
    if (y > lim) y = lim;
    return (x < 0) ? -y : y;
}

/* Quadratic gain taper: level 0..255 -> Q15 gain (200 ~= 0.78^2*1.64 ~= 1.0 unity, 255 ~= +4.3 dB) */
static inline int32_t level_to_gain_q15(uint8_t lvl) {
    uint32_t sq = (uint32_t)lvl * (uint32_t)lvl;
    /* At lvl=200 -> 40000 * 32768 / 40000 = 32768 (1.0x unity); lvl=255 -> ~53288 (+4.2 dB) */
    return (int32_t)((sq * 819u) >> 10);
}

/* Apply DJ filter, drive, and white-key FX to one stereo Q15 sample pair */
static void apply_fx_sample(s1_dsp_state_t *st, int32_t *pl, int32_t *pr,
                            int8_t dj_filter, uint8_t drive, uint16_t fx_mask,
                            uint32_t lfo_phase, int32_t *echo_send) {
    int32_t l = *pl, r = *pr;

    /* Instant DJ kill switch */
    if (fx_mask & S1_FX_BIT(S1_FX_KILL)) {
        *pl = 0;
        *pr = 0;
        return;
    }

    /* 1. Continuous DJ filter knob (-64 LPF .. 0 OFF .. +64 HPF) */
    if (dj_filter < 0) {
        /* 1-pole low-pass: alpha from ~0.5 (gentle) down to ~0.03 (deep bass) */
        int32_t amt = -dj_filter; /* 1..64 */
        int32_t a = 260 - amt * 4;
        if (a < 8) a = 8;
        st->dj_l += ((l - st->dj_l) * a) >> 8;
        st->dj_r += ((r - st->dj_r) * a) >> 8;
        l = st->dj_l;
        r = st->dj_r;
    } else if (dj_filter > 0) {
        /* 1-pole high-pass: subtract low-passed component */
        int32_t a = 6 + (int32_t)dj_filter * 3;
        if (a > 220) a = 220;
        st->dj_l += ((l - st->dj_l) * a) >> 8;
        st->dj_r += ((r - st->dj_r) * a) >> 8;
        l -= st->dj_l;
        r -= st->dj_r;
    } else {
        st->dj_l = l;
        st->dj_r = r;
    }

    /* 2. White-key LPF (~700 Hz warm cutoff) */
    if (fx_mask & S1_FX_BIT(S1_FX_LPF)) {
        st->lp_l += ((l - st->lp_l) * 24) >> 8;
        st->lp_r += ((r - st->lp_r) * 24) >> 8;
        l = st->lp_l;
        r = st->lp_r;
    } else {
        st->lp_l = l;
        st->lp_r = r;
    }

    /* 3. White-key HPF (~1.2 kHz bass kill) */
    if (fx_mask & S1_FX_BIT(S1_FX_HPF)) {
        st->hp_l += ((l - st->hp_l) * 44) >> 8;
        st->hp_r += ((r - st->hp_r) * 44) >> 8;
        l -= st->hp_l;
        r -= st->hp_r;
    } else {
        st->hp_l = l;
        st->hp_r = r;
    }

    /* 4. Drive knob + White-key DRIVE boost */
    uint32_t drv = (uint32_t)drive + ((fx_mask & S1_FX_BIT(S1_FX_DRIVE)) ? 180u : 0u);
    if (drv > 0u) {
        if (drv > 255u) drv = 255u;
        int32_t g = 256 + (int32_t)drv * 3; /* 1.0x .. 4.0x pre-gain */
        l = soft_clip_q15((l * g) >> 8);
        r = soft_clip_q15((r * g) >> 8);
    }

    /* 5. White-key CRUSH (sample-and-hold 6x + 6-bit quantization) */
    if (fx_mask & S1_FX_BIT(S1_FX_CRUSH)) {
        if (++st->hold_cnt >= 6u) {
            st->hold_cnt = 0u;
            st->hold_l = (int16_t)(clamp32(l, -32768, 32767) & ~0x03FF);
            st->hold_r = (int16_t)(clamp32(r, -32768, 32767) & ~0x03FF);
        }
        l = st->hold_l;
        r = st->hold_r;
    }

    /* 6. White-key GATE (8 Hz rhythmic chop @ 44.1 kHz -> period ~5512 samples) */
    if (fx_mask & S1_FX_BIT(S1_FX_GATE)) {
        uint32_t ph = (lfo_phase >> 4) & 255u; /* ~10.8 Hz */
        if (ph >= 140u) {
            l = 0;
            r = 0;
        }
    }

    /* 7. White-key TREM (stereo auto-pan ping-pong ~3.4 Hz) */
    if (fx_mask & S1_FX_BIT(S1_FX_TREM)) {
        uint32_t ph = (lfo_phase >> 6) & 255u;
        int32_t tri = (ph < 128u) ? (int32_t)(ph * 2u) : (int32_t)((255u - ph) * 2u); /* 0..255 */
        l = (l * (32 + ((tri * 224) >> 8))) >> 8;
        r = (r * (32 + (((255 - tri) * 224) >> 8))) >> 8;
    }

    /* 8. White-key MONO collapse */
    if (fx_mask & S1_FX_BIT(S1_FX_MONO)) {
        int32_t mid = (l + r) >> 1;
        l = mid;
        r = mid;
    }

    /* 9. White-key ECHO send */
    if (echo_send && (fx_mask & S1_FX_BIT(S1_FX_ECHO))) {
        *echo_send += (l + r) >> 1;
    }

    *pl = l;
    *pr = r;
}

void s1_mixer_reset_channel(s1_mixer_t *m, uint8_t idx) {
    if (!m || idx >= S1_MAX_CH) return;
    s1_mix_ch_t *c = &m->ch[idx];
    c->level        = 200u; /* ~0 dB unity */
    c->pan          = 0;
    c->filter       = 0;
    c->drive        = 0u;
    c->mute         = 0u;
    c->solo         = 0u;
    c->fx_latched   = 0u;
    c->fx_momentary = 0u;
    memset(&c->dsp, 0, sizeof(c->dsp));
}

void s1_mixer_reset_master(s1_mixer_t *m) {
    if (!m) return;
    m->master_vol          = 200u;
    m->master_mute         = 0u;
    m->dac_enabled         = 1u;
    m->master_filter       = 0;
    m->master_drive        = 0u;
    m->master_pan          = 0;
    m->master_fx_latched   = 0u;
    m->master_fx_momentary = 0u;
    memset(&m->master_dsp, 0, sizeof(m->master_dsp));
}

void s1_mixer_init(s1_mixer_t *m) {
    if (!m) return;
    memset(m, 0, sizeof(*m));
    for (uint8_t i = 0; i < S1_MAX_CH; i++) {
        s1_mixer_reset_channel(m, i);
    }
    s1_mixer_reset_master(m);
}

void s1_mixer_set_channel_source(s1_mixer_t *m, uint8_t idx, bool active, uint32_t src_rate) {
    if (!m || idx >= S1_MAX_CH) return;
    s1_mix_ch_t *c = &m->ch[idx];
    c->active   = 0u;
    c->src_rate = src_rate ? src_rate : S1_DAC_RATE;
    c->r_idx    = c->w_idx;
    c->primed   = 0u;
    c->pos_q16  = 0u;
    c->prev_l   = 0;
    c->prev_r   = 0;
    c->peak_l   = 0u;
    c->peak_r   = 0u;
    memset(&c->dsp, 0, sizeof(c->dsp));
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

void s1_mixer_render(s1_mixer_t *m, int32_t *out_q23_lr, uint32_t num_frames) {
    if (!m || !out_q23_lr || num_frames == 0u) return;

    /* Check if any active channel is soloed */
    uint8_t any_solo = 0u;
    for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
        if (m->ch[ch].active && m->ch[ch].solo) {
            any_solo = 1u;
            break;
        }
    }

    /* Per-channel resampler step & gain computed once per DMA half (~5.8 ms) */
    uint32_t step_q16[S1_MAX_CH];
    int32_t  gain_l[S1_MAX_CH], gain_r[S1_MAX_CH];
    uint16_t ch_fx[S1_MAX_CH];
    uint8_t  ch_audible[S1_MAX_CH];
    uint16_t ch_pl[S1_MAX_CH] = { 0 }, ch_pr[S1_MAX_CH] = { 0 };

    for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
        s1_mix_ch_t *c = &m->ch[ch];
        step_q16[ch] = 0u;
        gain_l[ch]   = 0;
        gain_r[ch]   = 0;
        ch_fx[ch]    = (uint16_t)(c->fx_latched | c->fx_momentary);
        ch_audible[ch] = 0u;

        if (!c->active) continue;

        uint32_t src_rate = c->src_rate ? c->src_rate : S1_DAC_RATE;
        /* Adaptive target fill (~11.6 ms of source audio, clamped to [192, 512] frames) */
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

        /* Drift-locked fractional step (same servo proven in VizardFM) */
        int32_t base_step = (int32_t)(((src_rate / 100u) << 16) / 441u);
        int32_t err = (int32_t)fill - (int32_t)target;
        int32_t pull = err * 2;
        if (pull > 512) pull = 512;
        else if (pull < -512) pull = -512;
        int32_t stp = base_step + pull;
        if (stp < 1024) stp = 1024;
        step_q16[ch] = (uint32_t)stp;

        uint8_t muted = c->mute || (any_solo && !c->solo);
        if (!muted && c->level > 0u) {
            int32_t g = level_to_gain_q15(c->level); /* Q15 */
            int32_t pan = c->pan;                    /* -64..+64 */
            int32_t gl = (pan > 0) ? ((g * (64 - pan)) >> 6) : g;
            int32_t gr = (pan < 0) ? ((g * (64 + pan)) >> 6) : g;
            gain_l[ch] = gl;
            gain_r[ch] = gr;
            ch_audible[ch] = 1u;
        }
    }

    uint16_t m_fx = (uint16_t)(m->master_fx_latched | m->master_fx_momentary);
    int32_t m_gain_base = (!m->dac_enabled || m->master_mute) ? 0 : level_to_gain_q15(m->master_vol);
    int32_t m_gl = (m->master_pan > 0) ? ((m_gain_base * (64 - m->master_pan)) >> 6) : m_gain_base;
    int32_t m_gr = (m->master_pan < 0) ? ((m_gain_base * (64 + m->master_pan)) >> 6) : m_gain_base;
    uint16_t mpl = 0u, mpr = 0u;
    uint8_t mclip = 0u;

    for (uint32_t i = 0; i < num_frames; i++) {
        uint32_t lfo = m->lfo_phase++;
        int32_t sum_l = 0, sum_r = 0;
        int32_t echo_in = 0;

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

            /* Per-channel DSP & FX */
            if (c->filter != 0 || c->drive != 0u || ch_fx[ch] != 0u) {
                apply_fx_sample(&c->dsp, &sl, &sr, c->filter, c->drive, ch_fx[ch], lfo, NULL);
            }

            /* Apply fader & pan (overflow-safe 32-bit math) */
            if (ch_audible[ch]) {
                sl = clamp32(sl, -65535, 65535);
                sr = clamp32(sr, -65535, 65535);
                sl = (sl * (gain_l[ch] >> 1)) >> 14;
                sr = (sr * (gain_r[ch] >> 1)) >> 14;
                if (ch_fx[ch] & S1_FX_BIT(S1_FX_ECHO)) {
                    echo_in += (sl + sr) >> 1;
                }
                uint16_t al = abs16(sl), ar = abs16(sr);
                if (al > ch_pl[ch]) ch_pl[ch] = al;
                if (ar > ch_pr[ch]) ch_pr[ch] = ar;
                sum_l += sl;
                sum_r += sr;
            }
        }

        /* Master FX chain on merged stereo sum */
        if (m->master_filter != 0 || m->master_drive != 0u || m_fx != 0u) {
            apply_fx_sample(&m->master_dsp, &sum_l, &sum_r,
                            m->master_filter, m->master_drive, m_fx, lfo, &echo_in);
        }

        /* Shared dub echo delay return (always decays naturally even after key release!) */
        int32_t delayed = m->echo_buf[m->echo_pos];
        int32_t next_echo = clamp32(echo_in + ((delayed * 140) >> 8), -32768, 32767);
        m->echo_buf[m->echo_pos] = (int16_t)next_echo;
        m->echo_pos = (m->echo_pos + 1u) & S1_ECHO_MASK;
        if (delayed != 0) {
            int32_t wet = (delayed * 140) >> 8;
            sum_l += wet;
            sum_r += wet;
        }

        /* Master volume + Q15 -> Q23 shift + smooth limiter (overflow-safe 32-bit math) */
        sum_l = clamp32(sum_l, -65535, 65535);
        sum_r = clamp32(sum_r, -65535, 65535);
        int32_t out_l = (sum_l * (m_gl >> 1)) >> 6; /* Q15 * Q15 >> 7 = Q23 */
        int32_t out_r = (sum_r * (m_gr >> 1)) >> 6;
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
        "LPF", "HPF", "CRUSH", "DRIVE", "GATE", "TREM", "MONO", "KILL", "ECHO"
    };
    return (fx_id < S1_FX_COUNT) ? k_names[fx_id] : "---";
}
