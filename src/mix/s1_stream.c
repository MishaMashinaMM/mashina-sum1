/* SPDX-License-Identifier: MPL-2.0 */
#include "s1_stream.h"
#include <string.h>

static void sched_recount(s1_sched_t *s) {
    uint8_t cnt = 0u;
    for (uint8_t i = 0; i < S1_MAX_CH; i++) {
        if (s->occupied[i]) cnt++;
    }
    s->n = cnt;
}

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

int s1_sched_pick_slot(const s1_sched_t *s, uint8_t hub_port) {
    if (!s) return -1;
    /* Option 1: Direct 1:1 mapping for hub ports 1..4 -> CH1..CH4 */
    if (hub_port >= 1u && hub_port <= S1_MAX_CH) {
        return (int)(hub_port - 1u);
    }
    /* Direct root device (port 0) or ports > 4 on larger hubs -> first free slot */
    for (uint8_t i = 0; i < S1_MAX_CH; i++) {
        if (!s->occupied[i]) return (int)i;
    }
    return -1;
}

bool s1_sched_set_slot(s1_sched_t *s, uint8_t idx, const s1_ch_cfg_t *cfg) {
    if (!s || !cfg || idx >= S1_MAX_CH) return false;
    if (cfg->ep == 0u || cfg->ep > 15u || cfg->channels == 0u) return false;
    if (cfg->subframe != 2u && cfg->subframe != 3u) return false;
    s->cfg[idx] = *cfg;
    memset(&s->st[idx], 0, sizeof(s->st[idx]));
    s->occupied[idx] = 1u;
    sched_recount(s);
    if (s->n == 1u || !s->occupied[s->cur]) {
        s->cur = idx;
    }
    return true;
}

void s1_sched_remove(s1_sched_t *s, uint8_t idx) {
    if (!s || idx >= S1_MAX_CH || !s->occupied[idx]) return;
    s->occupied[idx] = 0u;
    memset(&s->cfg[idx], 0, sizeof(s->cfg[idx]));
    memset(&s->st[idx], 0, sizeof(s->st[idx]));
    sched_recount(s);
    if (s->n == 0u) {
        s->cur = 0u;
    } else if (!s->occupied[s->cur]) {
        s->cur = s1_sched_first(s);
    }
}

int s1_sched_find_port(const s1_sched_t *s, uint8_t hub_port) {
    if (!s) return -1;
    for (uint8_t i = 0; i < S1_MAX_CH; i++) {
        if (s->occupied[i] && s->cfg[i].hub_port == hub_port) return (int)i;
    }
    return -1;
}

bool s1_sched_add(s1_sched_t *s, const s1_ch_cfg_t *cfg) {
    if (!s || !cfg) return false;
    for (uint8_t i = 0; i < S1_MAX_CH; i++) {
        if (!s->occupied[i]) {
            return s1_sched_set_slot(s, i, cfg);
        }
    }
    return false;
}

uint8_t s1_sched_first(const s1_sched_t *s) {
    if (!s) return 0u;
    for (uint8_t i = 0; i < S1_MAX_CH; i++) {
        if (s->occupied[i]) return i;
    }
    return 0u;
}

uint8_t s1_sched_next(s1_sched_t *s) {
    if (!s || s->n == 0u) return 0u;
    for (uint8_t step = 1u; step <= S1_MAX_CH; step++) {
        uint8_t cand = (uint8_t)((s->cur + step) % S1_MAX_CH);
        if (s->occupied[cand]) {
            s->cur = cand;
            return cand;
        }
    }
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
    if (!s || idx >= S1_MAX_CH || !s->occupied[idx]) return;
    s1_ch_stats_t *st = &s->st[idx];
    const s1_ch_cfg_t *c = &s->cfg[idx];
    s->txns++;
    st->consec_errs = 0u;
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
    if (!s || idx >= S1_MAX_CH || !s->occupied[idx]) return;
    s1_ch_stats_t *st = &s->st[idx];
    s->txns++;
    st->errs++;
    if (st->consec_errs < 0xFFFFu) st->consec_errs++;
    if (kind == S1_ERR_NORESP)       st->noresp++;
    else if (kind == S1_ERR_DATA)    st->data_errs++;
    else if (kind == S1_ERR_STALL)   st->stalls++;
    else if (kind == S1_ERR_TIMEOUT) st->timeouts++;
}

void s1_stats_tick(s1_sched_t *s, uint32_t now_ms) {
    uint32_t el = now_ms - s->win_start_ms;
    if (el >= 1000u) {
        for (uint8_t i = 0; i < S1_MAX_CH; i++) {
            if (!s->occupied[i]) continue;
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
    for (uint8_t i = 0; i < S1_MAX_CH; i++) {
        if (!s->occupied[i]) continue;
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
    uint32_t bytes = 0u;
    for (uint8_t i = 0; i < S1_MAX_CH; i++) {
        if (!s->occupied[i]) continue;
        uint32_t ival = s->cfg[i].interval ? s->cfg[i].interval : 1u;
        bytes += ((s1_frame_bytes_per_ms(&s->cfg[i]) + 9u) * 7u / 6u) / ival;
    }
    return (bytes * 100u) / 1500u;
}

uint32_t s1_delivery_pct(const s1_sched_t *s, uint8_t idx) {
    if (!s || idx >= S1_MAX_CH || !s->occupied[idx] || s->cfg[idx].rate == 0u) return 0u;
    uint32_t pct = (uint32_t)(((uint32_t)s->st[idx].frames_per_s * 100u) / s->cfg[idx].rate);
    return pct > 999u ? 999u : pct;
}

const char *s1_poll_mode_name(s1_poll_mode_t m) {
    return (m == S1_POLL_BULK_EMU) ? "BULK-EMU" : "ISO";
}
