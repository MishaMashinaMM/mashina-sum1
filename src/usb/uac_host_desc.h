/* SPDX-License-Identifier: MPL-2.0
 * VizardFM USB Host Composite Descriptor Parser (UAC1 AudioStreaming IN + USB-MIDI 1.0)
 *
 * Portable, register-free parser shared between the bare-metal FM-1 USB0 host
 * driver (src/platform/fm1/vizard_usb_host.h) and host unit tests.
 */
#ifndef FM1_UAC_HOST_DESC_H
#define FM1_UAC_HOST_DESC_H

#include <stdint.h>
#include <string.h>

typedef struct {
    uint8_t  cfg;               /* bConfigurationValue */

    /* USB-MIDI 1.0 Streaming interface (Audio class 1, subclass 3) */
    uint8_t  midi_found;
    uint8_t  midi_iface;
    uint8_t  midi_alt;
    uint8_t  midi_in_ep;        /* 1..15 (without 0x80 dir bit), 0 = none */
    uint8_t  midi_in_type;      /* 2 = bulk, 3 = interrupt */
    uint8_t  midi_in_interval;
    uint16_t midi_in_mps;
    uint8_t  midi_out_ep;       /* 1..15, 0 = none */
    uint8_t  midi_out_type;
    uint8_t  midi_out_interval;
    uint16_t midi_out_mps;

    /* UAC1 AudioStreaming IN interface (Audio class 1, subclass 2, ISO IN) */
    uint8_t  uac_found;
    uint8_t  uac_ac_iface;      /* AudioControl interface number */
    uint8_t  uac_iface;         /* AudioStreaming IN interface number */
    uint8_t  uac_alt;           /* Selected non-zero bAlternateSetting */
    uint8_t  uac_in_ep;         /* 1..15 (without 0x80 dir bit) */
    uint8_t  uac_interval;      /* bInterval (typically 1 = 1 ms SOF) */
    uint16_t uac_mps;           /* wMaxPacketSize (bytes per 1 ms USB frame) */
    uint8_t  uac_channels;      /* 1..8 (stereo = 2 preferred) */
    uint8_t  uac_subframe;      /* 2 = 16-bit PCM, 3 = 24-bit PCM */
    uint8_t  uac_bit_res;       /* 16 or 24 */
    uint8_t  uac_sr_ctrl;       /* 1 if CS_ENDPOINT advertises Sampling Freq Control */
    uint8_t  uac_num_rates;     /* Number of discrete rates (or 0 for continuous) */
    uint32_t uac_rate;          /* Selected sample rate in Hz (44100 preferred) */
} vuh_dev_t;

/* Pick the best sample rate from a UAC1 Type I FORMAT_TYPE descriptor.
 * Strongly prefers 44100 Hz (matches FM-1 CS4344 I2S DAC 1:1), then 48000 Hz,
 * then closest supported rate in [8000..48000]. */
static inline uint32_t vuh_pick_sample_rate(const uint8_t *fmt, uint32_t flen, uint8_t *num_rates_out) {
    if (flen < 11u) {
        if (num_rates_out) *num_rates_out = 0u;
        return 44100u;
    }
    uint8_t nfreq = fmt[7];
    if (num_rates_out) *num_rates_out = nfreq;

    if (nfreq == 0u) {
        /* Continuous range: tLowerSamFreq (3B), tUpperSamFreq (3B) */
        if (flen < 14u) return 44100u;
        uint32_t lo = (uint32_t)fmt[8]  | ((uint32_t)fmt[9]  << 8) | ((uint32_t)fmt[10] << 16);
        uint32_t hi = (uint32_t)fmt[11] | ((uint32_t)fmt[12] << 8) | ((uint32_t)fmt[13] << 16);
        if (lo <= 44100u && hi >= 44100u) return 44100u;
        if (lo <= 48000u && hi >= 48000u) return 48000u;
        return (hi > 0u && hi <= 48000u) ? hi : ((lo > 0u) ? lo : 44100u);
    }

    uint32_t best = 0u;
    uint32_t best_dist = 0xFFFFFFFFu;
    for (uint8_t k = 0u; k < nfreq; k++) {
        uint32_t off = 8u + (uint32_t)k * 3u;
        if (off + 3u > flen) break;
        uint32_t r = (uint32_t)fmt[off] | ((uint32_t)fmt[off + 1u] << 8) | ((uint32_t)fmt[off + 2u] << 16);
        if (r < 8000u || r > 48000u) continue;
        if (r == 44100u) return 44100u;
        uint32_t dist = (r == 48000u) ? 1u : ((r > 44100u) ? (r - 44100u) : (44100u - r));
        if (dist < best_dist) {
            best_dist = dist;
            best = r;
        }
    }
    return best ? best : 44100u;
}

/* Score candidate UAC1 AudioStreaming IN alt settings so 16-bit stereo 44.1 kHz
 * beats 48 kHz, 24-bit, mono, or multi-channel alt settings on composite synths. */
static inline int vuh_score_uac_alt(uint8_t ch, uint8_t sub, uint32_t rate, uint16_t mps) {
    if (ch < 1u || ch > 8u || (sub != 2u && sub != 3u) || mps < 4u || mps > 384u) return -1;
    int score = 0;
    if (ch == 2u) score += 400;
    else if (ch == 1u) score += 200;
    else score += 100;
    if (sub == 2u) score += 200;         /* 16-bit PCM directly feeds Q15 FFT & DAC */
    else           score += 120;         /* 24-bit PCM truncated cleanly to top 16 bits */
    if (rate == 44100u) score += 100;    /* Native FM-1 I2S rate */
    else if (rate == 48000u) score += 70;
    else score += 30;
    return score;
}

/* Parse a full (or truncated) USB Configuration Descriptor for BOTH:
 *   1. UAC1 AudioStreaming IN (Isochronous IN PCM capture, e.g. another FM-1 or synth)
 *   2. USB-MIDI 1.0 Streaming (Bulk/Interrupt IN and/or OUT)
 * Returns 1 if at least one of UAC1 IN or USB-MIDI was found, 0 otherwise. */
static inline int vuh_parse_config(const uint8_t *d, uint32_t len, vuh_dev_t *out) {
    memset(out, 0, sizeof(*out));
    if (!d || len < 9u) return 0;

    uint8_t cfg = 0u;
    uint8_t ac_iface = 0u;

    /* Current interface tracking */
    uint8_t cur_iface = 0u, cur_alt = 0u;
    uint8_t cur_kind = 0u; /* 0 = other, 1 = MIDI streaming, 2 = UAC AudioStreaming */

    /* Pending AudioStreaming candidate for the current alt setting */
    uint8_t  as_pcm_ok = 0u;
    uint8_t  as_fmt_ok = 0u;
    uint8_t  as_ch = 2u, as_sub = 2u, as_bits = 16u, as_nfreq = 0u;
    uint32_t as_rate = 44100u;
    uint8_t  as_ep = 0u, as_interval = 1u, as_sr_ctrl = 0u;
    uint16_t as_mps = 0u;
    int      best_uac_score = -1;

    uint8_t midi_locked = 0u;

    uint32_t i = 0u;
    while (i + 2u <= len) {
        uint32_t l = d[i];
        uint8_t dtype = d[i + 1u];
        if (l < 2u || i + l > len) break;

        if (dtype == 2u && l >= 9u) {
            /* CONFIGURATION descriptor */
            cfg = d[i + 5u];
            out->cfg = cfg;
        } else if (dtype == 4u && l >= 9u) {
            /* Commit previous AudioStreaming candidate before switching interface/alt */
            if (cur_kind == 2u && cur_alt != 0u && as_ep != 0u && as_pcm_ok && as_fmt_ok) {
                int sc = vuh_score_uac_alt(as_ch, as_sub, as_rate, as_mps);
                if (sc > best_uac_score) {
                    best_uac_score    = sc;
                    out->uac_found    = 1u;
                    out->uac_ac_iface = ac_iface;
                    out->uac_iface    = cur_iface;
                    out->uac_alt      = cur_alt;
                    out->uac_in_ep    = as_ep;
                    out->uac_interval = as_interval;
                    out->uac_mps      = as_mps;
                    out->uac_channels = as_ch;
                    out->uac_subframe = as_sub;
                    out->uac_bit_res  = as_bits;
                    out->uac_sr_ctrl  = as_sr_ctrl;
                    out->uac_num_rates = as_nfreq;
                    out->uac_rate     = as_rate;
                }
            }
            if (cur_kind == 1u && out->midi_found) {
                midi_locked = 1u;
            }

            cur_iface = d[i + 2u];
            cur_alt   = d[i + 3u];
            uint8_t cls = d[i + 5u], sub = d[i + 6u], proto = d[i + 7u];
            cur_kind = 0u;

            if (cls == 1u && sub == 1u && proto == 0u) {
                ac_iface = cur_iface;
            } else if (cls == 1u && sub == 3u && proto == 0u && !midi_locked) {
                cur_kind = 1u;
                out->midi_iface = cur_iface;
                out->midi_alt   = cur_alt;
            } else if (cls == 1u && sub == 2u && proto == 0u) {
                cur_kind    = 2u;
                as_pcm_ok   = 1u; /* Assume PCM unless AS_GENERAL specifies non-PCM */
                as_fmt_ok   = 0u;
                as_ch       = 2u;
                as_sub      = 2u;
                as_bits     = 16u;
                as_nfreq    = 0u;
                as_rate     = 44100u;
                as_ep       = 0u;
                as_interval = 1u;
                as_sr_ctrl  = 0u;
                as_mps      = 0u;
            }
        } else if (dtype == 0x24u && cur_kind == 2u && l >= 4u) {
            /* CS_INTERFACE inside AudioStreaming */
            uint8_t sub = d[i + 2u];
            if (sub == 1u && l >= 7u) {
                /* AS_GENERAL: wFormatTag == 0x0001 (PCM) */
                uint16_t fmt_tag = (uint16_t)(d[i + 5u] | ((uint16_t)d[i + 6u] << 8));
                as_pcm_ok = (fmt_tag == 0x0001u) ? 1u : 0u;
            } else if (sub == 2u && l >= 11u && d[i + 3u] == 1u) {
                /* FORMAT_TYPE: Type I PCM */
                as_ch   = d[i + 4u];
                as_sub  = d[i + 5u];
                as_bits = d[i + 6u];
                as_rate = vuh_pick_sample_rate(d + i, l, &as_nfreq);
                as_fmt_ok = 1u;
            }
        } else if (dtype == 5u && l >= 7u) {
            /* ENDPOINT descriptor */
            uint8_t  ea   = d[i + 2u];
            uint8_t  type = d[i + 3u] & 3u;
            uint16_t mps  = (uint16_t)(d[i + 4u] | ((uint16_t)d[i + 5u] << 8));
            uint8_t  iv   = d[i + 6u];

            if (cur_kind == 1u && !midi_locked) {
                if (type == 2u && (mps == 128u || mps == 256u || mps == 512u)) {
                    mps = 64u;
                }
                if ((ea & 15u) && !(ea & 0x70u) && mps >= 4u && mps <= 64u &&
                    ((type == 2u && (mps == 8u || mps == 16u || mps == 32u || mps == 64u)) ||
                     (type == 3u && iv))) {
                    if ((ea & 0x80u) && !out->midi_in_ep) {
                        out->midi_found       = 1u;
                        out->midi_in_ep       = ea & 0x0Fu;
                        out->midi_in_type     = type;
                        out->midi_in_interval = iv;
                        out->midi_in_mps      = mps;
                    } else if (!(ea & 0x80u) && !out->midi_out_ep) {
                        out->midi_found        = 1u;
                        out->midi_out_ep       = ea & 0x0Fu;
                        out->midi_out_type     = type;
                        out->midi_out_interval = iv;
                        out->midi_out_mps      = (uint16_t)(mps & ~3u);
                    }
                }
            } else if (cur_kind == 2u && cur_alt != 0u) {
                /* Isochronous IN audio endpoint (0x81..0x8F, type == 1, non-feedback) */
                uint8_t usage = (uint8_t)((d[i + 3u] >> 4) & 3u);
                if ((ea & 0x80u) && (ea & 0x0Fu) != 0u && !(ea & 0x70u) &&
                    type == 1u && usage == 0u && mps >= 4u && mps <= 384u && !as_ep) {
                    as_ep       = ea & 0x0Fu;
                    as_mps      = mps;
                    as_interval = iv ? iv : 1u;
                }
            }
        } else if (dtype == 0x25u && cur_kind == 2u && as_ep != 0u && l >= 4u) {
            /* CS_ENDPOINT (EP_GENERAL): bit 0 = Sampling Frequency Control */
            if (d[i + 2u] == 1u) {
                as_sr_ctrl = (d[i + 3u] & 0x01u) ? 1u : 0u;
            }
        }

        i += l;
    }

    /* Commit final AudioStreaming candidate if descriptor ended in an AS alt setting */
    if (cur_kind == 2u && cur_alt != 0u && as_ep != 0u && as_pcm_ok && as_fmt_ok) {
        int sc = vuh_score_uac_alt(as_ch, as_sub, as_rate, as_mps);
        if (sc > best_uac_score) {
            out->uac_found     = 1u;
            out->uac_ac_iface  = ac_iface;
            out->uac_iface     = cur_iface;
            out->uac_alt       = cur_alt;
            out->uac_in_ep     = as_ep;
            out->uac_interval  = as_interval;
            out->uac_mps       = as_mps;
            out->uac_channels  = as_ch;
            out->uac_subframe  = as_sub;
            out->uac_bit_res   = as_bits;
            out->uac_sr_ctrl   = as_sr_ctrl;
            out->uac_num_rates = as_nfreq;
            out->uac_rate      = as_rate;
        }
    }

    return (out->uac_found || out->midi_found) ? 1 : 0;
}

/* Filter incoming USB-MIDI 1.0 packets from an attached synth/controller
 * (channel messages + realtime clock/transport; drops cable number and SysEx). */
static inline uint32_t vuh_midi_ok(uint32_t pkt) {
    uint32_t cin = pkt & 15u;
    uint32_t st  = (pkt >> 8) & 0xFFu;
    pkt &= ~0xF0u;
    if (cin == 0xFu) {
        return (st == 0xF8u || st == 0xFAu || st == 0xFBu || st == 0xFCu) ? pkt : 0u;
    }
    if (cin >= 8u && cin <= 0xEu && (st >> 4) == cin && !((pkt >> 16) & 0x80u) &&
        ((cin == 0xCu || cin == 0xDu) || !(pkt & 0x80000000u))) {
        return pkt;
    }
    return 0u;
}

#endif /* FM1_UAC_HOST_DESC_H */
