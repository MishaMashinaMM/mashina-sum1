/* SPDX-License-Identifier: MPL-2.0
 * SUM-1 portable 12-band half-rate (22.05 kHz) fixed-point polyphonic channel vocoder.
 */
#include "s1_vocoder.h"
#include <string.h>

/* Q14 constant-0dB-peak-gain bandpass coefficients @ Fs = 22050 Hz, Q = 4.5
 * 12 log-spaced center frequencies: 150..6100 Hz */
static const int16_t k_voc_b0[S1_VOC_BANDS] = {
    77, 108, 151, 212, 294, 406, 557, 756, 1006, 1296, 1556, 1618
};
static const int16_t k_voc_a1[S1_VOC_BANDS] = {
    -32583, -32493, -32350, -32118, -31741, -31108, -30028, -28142, -24856, -19149, -9725, 4921
};
static const int16_t k_voc_a2[S1_VOC_BANDS] = {
    16229, 16168, 16081, 15960, 15796, 15572, 15271, 14873, 14371, 13793, 13271, 13148
};

/* Q32 phase increments for MIDI notes 24..96 (C1..C7) @ 22050 Hz */
static const uint32_t k_midi_inc_24_96[73] = {
    6370030u, 6748811u, 7150117u, 7575285u, 8025735u, 8502970u,
    9008582u, 9544261u, 10111792u, 10713070u, 11350103u, 12025015u,
    12740059u, 13497623u, 14300233u, 15150569u, 16051469u, 17005939u,
    18017165u, 19088521u, 20223584u, 21426141u, 22700205u, 24050030u,
    25480119u, 26995246u, 28600467u, 30301139u, 32102938u, 34011878u,
    36034330u, 38177043u, 40447168u, 42852281u, 45400411u, 48100060u,
    50960238u, 53990491u, 57200933u, 60602278u, 64205876u, 68023757u,
    72068660u, 76354085u, 80894335u, 85704563u, 90800821u, 96200119u,
    101920476u, 107980983u, 114401866u, 121204555u, 128411753u, 136047513u,
    144137319u, 152708170u, 161788671u, 171409126u, 181601643u, 192400238u,
    203840952u, 215961966u, 228803732u, 242409110u, 256823506u, 272095026u,
    288274639u, 305416341u, 323577341u, 342818251u, 363203285u, 384800477u,
    407681904u
};

/* Equal-power Q14 summing scales for 1..4 active carrier voices */
static const int32_t k_voice_norm_q14[S1_VOC_VOICES + 1u] = {
    16384, 16384, 11585, 9460, 8192
};

typedef struct {
    uint8_t len;
    uint8_t iv[12];
} s1_voc_scl_def_t;

static const s1_voc_scl_def_t k_scales[S1_VOC_SCL_COUNT] = {
    { 12u, { 0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u } }, /* CHR */
    {  7u, { 0u, 2u, 4u, 5u, 7u, 9u, 11u } },                        /* MAJ */
    {  7u, { 0u, 2u, 3u, 5u, 7u, 8u, 10u } },                        /* MIN */
    {  7u, { 0u, 2u, 3u, 5u, 7u, 9u, 10u } },                        /* DOR */
    {  7u, { 0u, 2u, 4u, 5u, 7u, 9u, 10u } },                        /* MIX */
    {  5u, { 0u, 2u, 4u, 7u, 9u } },                                 /* PMJ */
    {  5u, { 0u, 3u, 5u, 7u, 10u } },                                /* PMN */
    {  6u, { 0u, 3u, 5u, 6u, 7u, 10u } }                             /* BLU */
};

S1_INL int32_t vclamp32(int32_t x, int32_t lo, int32_t hi) {
    if (x < lo) return lo;
    if (x > hi) return hi;
    return x;
}

S1_INL int32_t bq_bp_q14(s1_voc_bq_t *bq, uint8_t band, int32_t x) {
    /* Hold feedback state in Q8 with symmetric rounding to prevent low-band limit cycles */
    int64_t acc = (int64_t)k_voc_b0[band] * (int64_t)((x - bq->x2) << 8)
                - (int64_t)k_voc_a1[band] * (int64_t)bq->y1
                - (int64_t)k_voc_a2[band] * (int64_t)bq->y2;
    int32_t y_q8 = vclamp32((int32_t)((acc + 8192) >> 14),
                            -(28000 << 8), 28000 << 8);
    bq->x2 = bq->x1;
    bq->x1 = x;
    bq->y2 = bq->y1;
    bq->y1 = y_q8;
    return y_q8 >> 8;
}

S1_INL uint32_t lfsr_next(uint32_t s) {
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s ? s : 0x13579BDFu;
}

static uint8_t clamp_midi(int32_t m) {
    while (m < 24) m += 12;
    while (m > 96) m -= 12;
    return (uint8_t)m;
}

static uint8_t deg_to_midi(const s1_voc_cfg_t *cfg, uint8_t deg) {
    uint8_t sidx = (cfg->scale < S1_VOC_SCL_COUNT) ? cfg->scale : (uint8_t)S1_VOC_SCL_MAJ;
    const s1_voc_scl_def_t *sd = &k_scales[sidx];
    uint8_t octs = deg / sd->len;
    uint8_t step = deg % sd->len;
    int32_t root = (int32_t)(cfg->root % 12u);
    int32_t oct  = (int32_t)vclamp32(cfg->octave, -1, 1);
    int32_t midi = 48 + root + oct * 12 + (int32_t)octs * 12 + (int32_t)sd->iv[step];
    return clamp_midi(midi);
}

void s1_voc_cfg_default(s1_voc_cfg_t *cfg) {
    if (!cfg) return;
    cfg->mix     = 255u;
    cfg->carrier = S1_VOC_CAR_SAW;
    cfg->root    = 0u;
    cfg->scale   = S1_VOC_SCL_MAJ;
    cfg->chord   = S1_VOC_CHD_OFF;
    cfg->octave  = 0;
    cfg->formant = 0;
    cfg->release = 64u;
    cfg->key_ovr = 0u;
}

void s1_voc_reset_state(s1_voc_state_t *st) {
    if (!st) return;
    memset(st, 0, sizeof(*st));
    st->lfsr = 0xACE1u;
}

void s1_voc_build_notes(const s1_voc_cfg_t *cfg, uint16_t wkey_mask,
                        uint8_t last_wkey, uint8_t out_notes[S1_VOC_VOICES]) {
    if (!out_notes) return;
    for (uint8_t i = 0; i < S1_VOC_VOICES; i++) out_notes[i] = 0u;
    if (!cfg || wkey_mask == 0u) return;

    uint8_t chord = (cfg->chord < S1_VOC_CHD_COUNT) ? cfg->chord : (uint8_t)S1_VOC_CHD_OFF;
    if (chord == S1_VOC_CHD_OFF) {
        uint8_t cnt = 0u;
        if (last_wkey < S1_VOC_WHITE_KEYS && (wkey_mask & (uint16_t)(1u << last_wkey))) {
            out_notes[cnt++] = deg_to_midi(cfg, last_wkey);
        }
        for (uint8_t w = 0u; w < S1_VOC_WHITE_KEYS && cnt < S1_VOC_VOICES; w++) {
            if ((wkey_mask & (uint16_t)(1u << w)) && w != last_wkey) {
                out_notes[cnt++] = deg_to_midi(cfg, w);
            }
        }
        return;
    }

    uint8_t lead_w = 0u;
    if (last_wkey < S1_VOC_WHITE_KEYS && (wkey_mask & (uint16_t)(1u << last_wkey))) {
        lead_w = last_wkey;
    } else {
        for (uint8_t w = 0u; w < S1_VOC_WHITE_KEYS; w++) {
            if (wkey_mask & (uint16_t)(1u << w)) { lead_w = w; break; }
        }
    }

    uint8_t base = deg_to_midi(cfg, lead_w);
    uint8_t sidx = (cfg->scale < S1_VOC_SCL_COUNT) ? cfg->scale : (uint8_t)S1_VOC_SCL_MAJ;
    bool diatonic7 = (k_scales[sidx].len == 7u);
    bool minor_ish = (sidx == S1_VOC_SCL_PMN || sidx == S1_VOC_SCL_BLU);

    out_notes[0] = base;
    switch (chord) {
    case S1_VOC_CHD_OCT:
        out_notes[1] = clamp_midi((int32_t)base + 12);
        break;
    case S1_VOC_CHD_5TH:
        out_notes[1] = clamp_midi((int32_t)base + 7);
        out_notes[2] = clamp_midi((int32_t)base + 12);
        break;
    case S1_VOC_CHD_TRI:
        if (diatonic7) {
            out_notes[1] = deg_to_midi(cfg, (uint8_t)(lead_w + 2u));
            out_notes[2] = deg_to_midi(cfg, (uint8_t)(lead_w + 4u));
        } else {
            out_notes[1] = clamp_midi((int32_t)base + (minor_ish ? 3 : 4));
            out_notes[2] = clamp_midi((int32_t)base + 7);
        }
        break;
    case S1_VOC_CHD_7TH:
        if (diatonic7) {
            out_notes[1] = deg_to_midi(cfg, (uint8_t)(lead_w + 2u));
            out_notes[2] = deg_to_midi(cfg, (uint8_t)(lead_w + 4u));
            out_notes[3] = deg_to_midi(cfg, (uint8_t)(lead_w + 6u));
        } else {
            out_notes[1] = clamp_midi((int32_t)base + (minor_ish ? 3 : 4));
            out_notes[2] = clamp_midi((int32_t)base + 7);
            out_notes[3] = clamp_midi((int32_t)base + (minor_ish ? 10 : 11));
        }
        break;
    case S1_VOC_CHD_SUS2:
        out_notes[1] = clamp_midi((int32_t)base + 2);
        out_notes[2] = clamp_midi((int32_t)base + 7);
        break;
    case S1_VOC_CHD_SUS4:
        out_notes[1] = clamp_midi((int32_t)base + 5);
        out_notes[2] = clamp_midi((int32_t)base + 7);
        break;
    default:
        break;
    }
}

bool s1_voc_is_root_wkey(const s1_voc_cfg_t *cfg, uint8_t wkey_idx) {
    if (!cfg || wkey_idx >= S1_VOC_WHITE_KEYS) return false;
    uint8_t sidx = (cfg->scale < S1_VOC_SCL_COUNT) ? cfg->scale : (uint8_t)S1_VOC_SCL_MAJ;
    return (wkey_idx % k_scales[sidx].len) == 0u;
}

S1_RAMFN uint16_t s1_voc_scale_mask(uint8_t root, uint8_t scale) {
    uint8_t sidx = (scale < S1_VOC_SCL_COUNT) ? scale : (uint8_t)S1_VOC_SCL_MAJ;
    const s1_voc_scl_def_t *sd = &k_scales[sidx];
    uint8_t r = (uint8_t)(root % 12u);
    uint16_t mask = 0u;
    for (uint8_t i = 0u; i < sd->len; i++) {
        uint8_t pc = (uint8_t)((r + sd->iv[i]) % 12u);
        mask |= (uint16_t)(1u << pc);
    }
    return mask;
}

S1_RAMFN int8_t s1_voc_diatonic_shift(uint8_t base_midi, int8_t steps, uint8_t root, uint8_t scale) {
    if (steps == 0) return 0;
    uint8_t sidx = (scale < S1_VOC_SCL_COUNT) ? scale : (uint8_t)S1_VOC_SCL_MAJ;
    const s1_voc_scl_def_t *sd = &k_scales[sidx];
    if (sd->len == 7u) {
        int32_t rel = ((int32_t)base_midi - (int32_t)(root % 12u)) % 12;
        if (rel < 0) rel += 12;
        uint8_t best_deg = 0u;
        int32_t best_d = 99;
        for (uint8_t i = 0u; i < 7u; i++) {
            int32_t d = (int32_t)sd->iv[i] - rel;
            if (d < 0) d = -d;
            if (d > 6) d = 12 - d;
            if (d < best_d) {
                best_d = d;
                best_deg = i;
            }
        }
        int32_t idx = (int32_t)best_deg + (int32_t)steps;
        int32_t oct_delta = 0;
        while (idx < 0)  { idx += 7; oct_delta--; }
        while (idx >= 7) { idx -= 7; oct_delta++; }
        int32_t sh = oct_delta * 12 + (int32_t)sd->iv[idx] - (int32_t)sd->iv[best_deg];
        return (int8_t)vclamp32(sh, -12, 12);
    }

    bool minor_ish = (sidx == S1_VOC_SCL_PMN || sidx == S1_VOC_SCL_BLU);
    int32_t sh;
    switch (steps) {
    case  2: sh = minor_ish ? 3 : 4;  break;
    case -2: sh = minor_ish ? -4 : -3; break;
    case  4: sh = 7;                  break;
    case -4: sh = -7;                 break;
    case  6: sh = minor_ish ? 10 : 11; break;
    case -6: sh = -10;                break;
    default: sh = (int32_t)steps * 2; break;
    }
    return (int8_t)vclamp32(sh, -12, 12);
}

static S1_RAMFN int32_t synth_carrier_22k(s1_voc_state_t *st, uint8_t carrier,
                                          const uint8_t notes[S1_VOC_VOICES],
                                          uint8_t v_rel_sh, int32_t *max_env_out) {
    uint32_t noise_u = lfsr_next(st->lfsr);
    st->lfsr = noise_u;
    int32_t noise = (int32_t)(int16_t)(noise_u & 0xFFFFu) >> 1; /* -16384..16383 */

    int32_t sum = 0;
    int32_t max_e = 0;
    uint8_t active_v = 0u;

    for (uint8_t v = 0; v < S1_VOC_VOICES; v++) {
        uint8_t req = notes[v];
        int32_t tgt = (req >= 24u && req <= 96u) ? 32768 : 0;
        if (tgt > 0) st->v_note[v] = req;

        /* ~4 ms attack (>> 6 @ 22 kHz), variable release (>> 9..11 @ 22 kHz) */
        int32_t e = st->v_env[v];
        if (tgt > e) {
            e += ((tgt - e) >> 6) + 1;
            if (e > 32768) e = 32768;
        } else if (e > 0) {
            e -= (e >> v_rel_sh) + 1;
            if (e < 0) e = 0;
        }
        st->v_env[v] = e;
        if (e == 0) continue;

        active_v++;
        if (e > max_e) max_e = e;

        uint8_t note = st->v_note[v];
        if (note < 24u || note > 96u) continue;
        uint32_t inc = k_midi_inc_24_96[note - 24u];
        uint32_t p1  = st->phase[v] + inc;
        bool wrapped = (p1 < st->phase[v]);
        st->phase[v] = p1;

        int32_t w = 0;
        switch (carrier) {
        case S1_VOC_CAR_SUB: {
            st->phase2[v] += (inc >> 1);
            int32_t saw = (int32_t)(p1 >> 17) - 16384;
            int32_t sub = (st->phase2[v] & 0x80000000u) ? -14000 : 14000;
            w = ((saw * 2 + sub) * 21845) >> 16;
            break;
        }
        case S1_VOC_CAR_SUP: {
            st->phase2[v] += inc + (inc >> 7); /* ~ +13.5 cents detune */
            int32_t s1 = (int32_t)(p1 >> 17) - 16384;
            int32_t s2 = (int32_t)(st->phase2[v] >> 17) - 16384;
            w = (s1 + s2) >> 1;
            break;
        }
        case S1_VOC_CAR_PLS:
            w = (p1 < 0x40000000u) ? 16384 : -16384;
            break;
        case S1_VOC_CAR_SQR: {
            st->phase2[v] += (inc >> 1);
            int32_t sq  = (p1 & 0x80000000u) ? -12000 : 12000;
            int32_t sub = (st->phase2[v] & 0x80000000u) ? -8000 : 8000;
            w = sq + sub;
            break;
        }
        case S1_VOC_CAR_SYN: {
            if (wrapped) st->phase2[v] = 0u;
            else st->phase2[v] += (inc * 3u) + (inc >> 1);
            w = (int32_t)(st->phase2[v] >> 17) - 16384;
            break;
        }
        case S1_VOC_CAR_WHS:
            w = noise;
            break;
        case S1_VOC_CAR_SAW:
        default:
            w = (int32_t)(p1 >> 17) - 16384;
            break;
        }
        sum += (w * e) >> 15;
    }

    *max_env_out = max_e;
    if (active_v == 0u) return 0;
    return vclamp32((sum * k_voice_norm_q14[active_v]) >> 14, -24000, 24000);
}

static S1_RAMFN int32_t voc_step_22k(s1_voc_state_t *st, uint8_t carrier,
                                     uint8_t rel_sh, uint8_t v_rel_sh, int32_t fmt,
                                     const uint8_t notes[S1_VOC_VOICES],
                                     int32_t mod_in) {
    int32_t mod = vclamp32(mod_in, -28000, 28000);

    /* Remove DC/hum and gate out idle mic room-noise floor */
    st->mod_dc += (mod - st->mod_dc) >> 7;
    int32_t mod_ac = mod - st->mod_dc;
    int32_t amod = (mod_ac < 0) ? -mod_ac : mod_ac;
    int32_t amod_q8 = amod << 8;
    if (amod_q8 > st->mod_env) {
        st->mod_env += (amod_q8 - st->mod_env) >> 5;
    } else if (st->mod_env > amod_q8) {
        st->mod_env -= ((st->mod_env - amod_q8) >> 9) + 1;
        if (st->mod_env < amod_q8) st->mod_env = amod_q8;
    }
    int32_t mod_env = st->mod_env >> 8;

    int32_t gate_tgt;
    if (mod_env <= 380) {
        gate_tgt = 0;
    } else if (mod_env >= 880) {
        gate_tgt = 32768;
    } else {
        gate_tgt = vclamp32(((mod_env - 380) * 16777) >> 8, 0, 32768);
    }
    if (gate_tgt > st->gate_q15) {
        st->gate_q15 += ((gate_tgt - st->gate_q15) >> 6) + 1;
        if (st->gate_q15 > gate_tgt) st->gate_q15 = gate_tgt;
    } else if (gate_tgt < st->gate_q15) {
        st->gate_q15 -= ((st->gate_q15 - gate_tgt) >> 10) + 1;
        if (st->gate_q15 < gate_tgt) st->gate_q15 = gate_tgt;
    }

    /* +6 dB/oct speech pre-emphasis boosts F2/F3 formants for intelligibility */
    int32_t mod_pre = mod_ac - ((st->mod_pre_x1 * 216) >> 8);
    st->mod_pre_x1  = mod_ac;
    int32_t mod_fb  = vclamp32(mod_pre << 1, -28000, 28000);

    /* Real >3 kHz consonant articulation (>21 dB attenuation below 1 kHz) */
    st->mod_lp += (mod_pre - st->mod_lp) >> 1;
    int32_t sib = mod_pre - st->mod_lp;

    int32_t max_venv = 0;
    int32_t car = synth_carrier_22k(st, carrier, notes, v_rel_sh, &max_venv);
    int32_t car_fb = vclamp32((car - ((st->car_pre_x1 * 216) >> 8)) << 1, -28000, 28000);
    st->car_pre_x1 = car;

    for (uint8_t b = 0; b < S1_VOC_BANDS; b++) {
        int32_t ym = bq_bp_q14(&st->mod_bq[b], b, mod_fb);
        int32_t am_q8 = ((ym < 0) ? -ym : ym) << 8;
        int32_t eb = st->env[b];
        if (am_q8 > eb) {
            eb += (am_q8 - eb) >> 4;
        } else if (eb > am_q8) {
            eb -= ((eb - am_q8) >> rel_sh) + 1;
            if (eb < am_q8) eb = am_q8;
        }
        st->env[b] = eb;
    }

    int32_t acc = 0;
    for (uint8_t b = 0; b < S1_VOC_BANDS; b++) {
        int32_t src = (int32_t)b - fmt;
        int32_t eb  = (src >= 0 && src < (int32_t)S1_VOC_BANDS) ? (st->env[src] >> 8) : 0;
        int32_t eb_eff = (eb > 24) ? (eb - 24) : 0;
        int32_t yc = bq_bp_q14(&st->car_bq[b], b, car_fb);
        int32_t term = (yc * eb_eff) >> 9;
        /* Alternate adjacent band signs to prevent 180-deg crossover phase cancellation */
        acc += (b & 1u) ? -term : term;
    }

    /* Pass articulated high-frequency voice consonants ONLY while gate & carrier are active */
    if (max_venv > 0) {
        acc += (((sib * 3) >> 2) * max_venv) >> 15;
    }

    acc = (acc * st->gate_q15) >> 15;
    return vclamp32(acc, -32767, 32767);
}

S1_RAMFN void s1_voc_process_block(s1_voc_state_t *st, const s1_voc_snap_t *cfg,
                                   const uint8_t notes[S1_VOC_VOICES],
                                   int32_t *bl, int32_t *br, uint32_t n) {
    if (!st || !cfg || !notes || !bl || !br || n == 0u) return;
    uint8_t mix = cfg->mix;
    if (mix == 0u) return;

    uint8_t rel_p    = cfg->release;
    uint8_t rel_sh   = (rel_p < 48u) ? 7u : (rel_p < 112u) ? 8u :
                       (rel_p < 176u) ? 9u : (rel_p < 224u) ? 10u : 11u;
    uint8_t v_rel_sh = (rel_p >= 192u) ? 11u : (rel_p >= 112u) ? 10u : 9u;
    int32_t fmt      = vclamp32((int32_t)cfg->formant, -3, 3);
    uint8_t carrier  = cfg->carrier;
    int32_t mix_w    = (int32_t)mix + ((int32_t)mix >> 7);
    int32_t dry_w    = 256 - mix_w;

    for (uint32_t i = 0u; i < n; i++) {
        int32_t dry_l = bl[i];
        int32_t dry_r = br[i];
        int32_t mono  = (dry_l + dry_r) >> 1;
        int32_t wet;

        st->half_tick ^= 1u;
        if (st->half_tick) {
            st->prev_out = st->cur_out;
            st->cur_out  = voc_step_22k(st, carrier, rel_sh, v_rel_sh, fmt, notes,
                                        (st->prev_in + mono) >> 1);
            wet = (st->prev_out + st->cur_out) >> 1;
        } else {
            st->prev_in = mono;
            wet = st->cur_out;
        }

        if (mix == 255u) {
            bl[i] = wet;
            br[i] = wet;
        } else {
            bl[i] = (dry_l * dry_w + wet * mix_w) >> 8;
            br[i] = (dry_r * dry_w + wet * mix_w) >> 8;
        }
    }
}

void s1_voc_process_sample(s1_voc_state_t *st, const s1_voc_cfg_t *cfg,
                           const volatile uint8_t notes[S1_VOC_VOICES],
                           int32_t *sl, int32_t *sr) {
    if (!st || !cfg || !notes || !sl || !sr) return;
    s1_voc_snap_t snap;
    s1_voc_snap_from_cfg(&snap, cfg);
    uint8_t nbuf[S1_VOC_VOICES];
    for (uint8_t v = 0u; v < S1_VOC_VOICES; v++) nbuf[v] = notes[v];
    S1_FAR(s1_voc_process_block)(st, &snap, nbuf, sl, sr, 1u);
}

const char *s1_voc_carrier_name(uint8_t id) {
    static const char *const k_names[S1_VOC_CAR_COUNT] = {
        "SAW", "SUB", "SUP", "PLS", "SQR", "SYN", "WHS"
    };
    return (id < S1_VOC_CAR_COUNT) ? k_names[id] : "SAW";
}

const char *s1_voc_root_name(uint8_t id) {
    static const char *const k_names[12] = {
        "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
    };
    return k_names[id % 12u];
}

const char *s1_voc_scale_name(uint8_t id) {
    static const char *const k_names[S1_VOC_SCL_COUNT] = {
        "CHR", "MAJ", "MIN", "DOR", "MIX", "PMJ", "PMN", "BLU"
    };
    return (id < S1_VOC_SCL_COUNT) ? k_names[id] : "MAJ";
}

const char *s1_voc_chord_name(uint8_t id) {
    static const char *const k_names[S1_VOC_CHD_COUNT] = {
        "OFF", "OCT", "5TH", "TRI", "7TH", "SS2", "SS4"
    };
    return (id < S1_VOC_CHD_COUNT) ? k_names[id] : "OFF";
}
