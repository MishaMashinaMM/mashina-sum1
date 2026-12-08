/* SPDX-License-Identifier: MPL-2.0 */
#include "s1_stream.h"
#include <string.h>

void s1_sched_init(s1_sched_t *s, s1_poll_mode_t mode) {
    memset(s, 0, sizeof(*s));
    s->mode = (mode < S1_POLL_MODE_COUNT) ? mode : S1_POLL_ISO;
}

void s1_sched_reset_stats(s1_sched_t *s, uint32_t now_ms) {
    memset(s->st, 0, sizeof(s->st));
    s->txns = 0u;
    s->txns_per_s = 0u;
    s->win_txns = 0u;
    s->win_start_ms = now_ms;
}

bool s1_sched_add(s1_sched_t *s, const s1_ch_cfg_t *cfg) {
    if (!s || !cfg || s->n >= S1_MAX_CH) return false;
    if (cfg->ep == 0u || cfg->ep > 15u || cfg->channels == 0u) return false;
    if (cfg->subframe != 2u && cfg->subframe != 3u) return false;
    s->cfg[s->n] = *cfg;
    memset(&s->st[s->n], 0, sizeof(s->st[s->n]));
    s->n++;
    return true;
}

uint8_t s1_sched_next(s1_sched_t *s) {
    if (s->n == 0u) return 0u;
    s->cur = (uint8_t)((s->cur + 1u) % s->n);
    return s->cur;
}

static uint16_t abs16(int32_t v) {
    if (v < 0) v = -v;
    return (uint16_t)(v > 32767 ? 32767 : v);
}

void s1_pcm_peak(const uint8_t *p, uint32_t n, uint8_t ch, uint8_t sub,
                 uint16_t *pl, uint16_t *pr, uint32_t *frames) {
    uint16_t ml = 0u, mr = 0u;
    uint32_t nf = 0u;
    if (p && ch >= 1u && (sub == 2u || sub == 3u)) {
        uint32_t step = (uint32_t)ch * sub;
        nf = n / step;
        for (uint32_t f = 0; f < nf; f++, p += step) {
            int16_t l, r;
            if (sub == 3u) {
                l = (int16_t)((uint16_t)p[1] | ((uint16_t)p[2] << 8));
                r = (ch >= 2u) ? (int16_t)((uint16_t)p[4] | ((uint16_t)p[5] << 8)) : l;
            } else {
                l = (int16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
                r = (ch >= 2u) ? (int16_t)((uint16_t)p[2] | ((uint16_t)p[3] << 8)) : l;
            }
            uint16_t al = abs16(l), ar = abs16(r);
            if (al > ml) ml = al;
            if (ar > mr) mr = ar;
        }
    }
    if (pl) *pl = ml;
    if (pr) *pr = mr;
    if (frames) *frames = nf;
}

void s1_on_packet(s1_sched_t *s, uint8_t idx, const uint8_t *p, uint32_t n, uint32_t now_ms) {
    if (idx >= s->n) return;
    s1_ch_stats_t *st = &s->st[idx];
    const s1_ch_cfg_t *c = &s->cfg[idx];
    s->txns++;
    if (n == 0u) {
        st->empty++;
        return;
    }
    uint16_t pl, pr;
    uint32_t nf;
    s1_pcm_peak(p, n, c->channels, c->subframe, &pl, &pr, &nf);
    st->pkts++;
    st->bytes += n;
    st->frames += nf;
    if (pl > st->peak_l) st->peak_l = pl;
    if (pr > st->peak_r) st->peak_r = pr;
    st->last_ok_ms = now_ms ? now_ms : 1u;
}

void s1_on_error(s1_sched_t *s, uint8_t idx, s1_err_t kind) {
    if (idx >= s->n) return;
    s1_ch_stats_t *st = &s->st[idx];
    s->txns++;
    st->errs++;
    if (kind == S1_ERR_NORESP)       st->noresp++;
    else if (kind == S1_ERR_DATA)    st->data_errs++;
    else if (kind == S1_ERR_STALL)   st->stalls++;
    else if (kind == S1_ERR_TIMEOUT) st->timeouts++;
}

void s1_stats_tick(s1_sched_t *s, uint32_t now_ms) {
    uint32_t el = now_ms - s->win_start_ms;
    if (el >= 1000u) {
        for (uint8_t i = 0; i < s->n; i++) {
            s1_ch_stats_t *st = &s->st[i];
            st->pkts_per_s   = (uint32_t)(((uint32_t)(st->pkts - st->win_pkts) * 1000u) / el);
            st->empty_per_s  = (uint32_t)(((uint32_t)(st->empty - st->win_empty) * 1000u) / el);
            st->frames_per_s = (uint32_t)(((uint32_t)(st->frames - st->win_frames) * 1000u) / el);
            st->errs_per_s   = (uint32_t)(((uint32_t)(st->errs - st->win_errs) * 1000u) / el);
            st->win_pkts   = st->pkts;
            st->win_empty  = st->empty;
            st->win_frames = st->frames;
            st->win_errs   = st->errs;
        }
        s->txns_per_s = (uint32_t)(((uint32_t)(s->txns - s->win_txns) * 1000u) / el);
        s->win_txns = s->txns;
        s->win_start_ms = now_ms;
    }
    for (uint8_t i = 0; i < s->n; i++) {
        s->st[i].peak_l = (uint16_t)((s->st[i].peak_l * 7u) / 8u);
        s->st[i].peak_r = (uint16_t)((s->st[i].peak_r * 7u) / 8u);
    }
}

uint32_t s1_frame_bytes_per_ms(const s1_ch_cfg_t *c) {
    if (!c) return 0u;
    uint32_t frames = (c->rate + 999u) / 1000u;
    return frames * c->channels * c->subframe;
}

uint32_t s1_bus_load_pct(const s1_sched_t *s) {
    /* USB 2.0 Table 5-4: full-speed ISO protocol overhead = 9 bytes per transaction;
     * worst-case bit stuffing adds 1/6. A 1 ms full-speed frame carries 1500 bytes,
     * of which at most 90% may be allocated to periodic (ISO/interrupt) transfers. */
    uint32_t bytes = 0u;
    for (uint8_t i = 0; i < s->n; i++) {
        uint32_t ival = s->cfg[i].interval ? s->cfg[i].interval : 1u;
        bytes += ((s1_frame_bytes_per_ms(&s->cfg[i]) + 9u) * 7u / 6u) / ival;
    }
    return (bytes * 100u) / 1500u;
}

uint32_t s1_delivery_pct(const s1_sched_t *s, uint8_t idx) {
    if (idx >= s->n || s->cfg[idx].rate == 0u) return 0u;
    uint32_t pct = (uint32_t)(((uint32_t)s->st[idx].frames_per_s * 100u) / s->cfg[idx].rate);
    return pct > 999u ? 999u : pct;
}

const char *s1_poll_mode_name(s1_poll_mode_t m) {
    return (m == S1_POLL_BULK_EMU) ? "BULK-EMU" : "ISO";
}
