/* SPDX-License-Identifier: MPL-2.0 */
#include "s1_diag.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

void s1_diag_init(s1_diag_t *d) {
    if (!d) return;
    memset(d, 0, sizeof(*d));
    d->isr_min_us = 0xFFFFFFFFu;
}

void s1_diag_log(s1_diag_t *d, uint32_t ms, const char *fmt, ...) {
    if (!d || !fmt) return;
    uint32_t seq = d->log_seq++;
    s1_log_entry_t *e = &d->logs[seq % S1_LOG_CAP];
    e->ms = ms;
    e->seq = seq;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(e->msg, sizeof(e->msg), fmt, ap);
    va_end(ap);
}

void s1_diag_clear_enum(s1_diag_t *d) {
    if (!d) return;
    memset(d->hub_desc, 0, sizeof(d->hub_desc));
    d->hub_desc_len = 0u;
    memset(d->port_status, 0, sizeof(d->port_status));
    d->desc_count = 0u;
    memset(d->descs, 0, sizeof(d->descs));
}

void s1_diag_record_hub(s1_diag_t *d, const uint8_t *desc, uint8_t len) {
    if (!d || !desc) return;
    if (len > sizeof(d->hub_desc)) len = (uint8_t)sizeof(d->hub_desc);
    memcpy(d->hub_desc, desc, len);
    d->hub_desc_len = len;
}

void s1_diag_record_port(s1_diag_t *d, uint8_t port, const uint8_t st[4]) {
    if (!d || !st || port < 1u || port > S1_HUB_MAX_PORTS) return;
    d->port_status[port - 1u] = (uint32_t)st[0] | ((uint32_t)st[1] << 8) |
                                ((uint32_t)st[2] << 16) | ((uint32_t)st[3] << 24);
}

void s1_diag_record_dev(s1_diag_t *d, uint8_t port, uint8_t addr, uint8_t accepted,
                        const uint8_t dev8[8], const uint8_t *cfg, uint16_t cfg_len, uint16_t cfg_total) {
    if (!d || d->desc_count >= S1_DESC_SLOTS) return;
    s1_desc_snap_t *s = &d->descs[d->desc_count++];
    memset(s, 0, sizeof(*s));
    s->valid     = 1u;
    s->hub_port  = port;
    s->addr      = addr;
    s->accepted  = accepted;
    if (dev8) memcpy(s->dev8, dev8, 8u);
    uint16_t n = (cfg && cfg_len > S1_DESC_CAP) ? (uint16_t)S1_DESC_CAP : cfg_len;
    if (cfg && n) memcpy(s->cfg, cfg, n);
    s->cfg_len   = n;
    s->cfg_total = cfg_total;
}

void s1_diag_isr_sample(s1_diag_t *d, uint32_t dt_us) {
    if (!d) return;
    d->isr_samples++;
    if (dt_us < d->isr_min_us) d->isr_min_us = dt_us;
    if (dt_us > d->isr_max_us) d->isr_max_us = dt_us;
    if (dt_us > d->isr_sec_max_us) d->isr_sec_max_us = dt_us;
    if (dt_us > 150u) d->isr_overruns++;
}

void s1_diag_alnk_sample(s1_diag_t *d, uint32_t dur_us) {
    if (!d) return;
    d->alnk_last_us = dur_us;
    if (dur_us > d->alnk_max_us) d->alnk_max_us = dur_us;
    if (dur_us > 5000u) d->alnk_overruns++;
}

void s1_diag_reset_isr(s1_diag_t *d) {
    if (!d) return;
    d->isr_min_us = 0xFFFFFFFFu;
    d->isr_max_us = 0u;
    d->isr_sec_max_us = 0u;
    d->isr_overruns = 0u;
    d->isr_samples = 0u;
    d->alnk_last_us = 0u;
    d->alnk_max_us = 0u;
    d->alnk_overruns = 0u;
}

void s1_cap_start(s1_diag_t *d, const s1_sched_t *s, s1_poll_mode_t mode,
                  uint16_t duration_s, uint8_t quiet, uint32_t now_ms) {
    if (!d || !s) return;
    s1_capture_t *c = &d->cap;
    memset(c, 0, sizeof(*c));
    if (duration_s < 1u) duration_s = 1u;
    if (duration_s > S1_CAP_MAX_SECS) duration_s = S1_CAP_MAX_SECS;
    c->state      = S1_CAP_RUNNING;
    c->mode       = mode;
    c->quiet      = quiet ? 1u : 0u;
    c->n_ch       = 0u;
    c->duration_s = duration_s;
    c->start_ms   = now_ms;
    c->last_sec_ms = now_ms;
    c->start_txns = s->txns;
    c->prev_txns  = s->txns;
    for (uint8_t slot = 0; slot < S1_MAX_CH; slot++) {
        if (!s->occupied[slot]) continue;
        uint8_t i = c->n_ch++;
        c->slot_idx[i] = slot;
        c->cfg[i]  = s->cfg[slot];
        c->base[i] = s->st[slot];
        c->prev[i] = s->st[slot];
        c->sum[i].min_deliv = 0xFFFFu;
    }
    s1_diag_reset_isr(d);
    s1_diag_log(d, now_ms, "CAP START %s %us Q=%u CH=%u",
                s1_poll_mode_name(mode), (unsigned)duration_s, (unsigned)c->quiet, (unsigned)c->n_ch);
}

static void s1_cap_finalize(s1_diag_t *d, const s1_sched_t *s, uint32_t now_ms) {
    s1_capture_t *c = &d->cap;
    c->end_ms = now_ms;
    uint32_t elapsed_ms = now_ms - c->start_ms;
    if (elapsed_ms == 0u) elapsed_ms = 1u;
    c->total_txns = s->txns - c->start_txns;
    c->max_isr_us = d->isr_max_us;
    c->isr_overruns = d->isr_overruns;
    for (uint8_t i = 0; i < c->n_ch && i < S1_MAX_CH; i++) {
        uint8_t sl = c->slot_idx[i];
        const s1_ch_stats_t *cur = &s->st[sl];
        const s1_ch_stats_t *b   = &c->base[i];
        s1_cap_ch_sum_t *sm      = &c->sum[i];
        sm->pkts      = cur->pkts - b->pkts;
        sm->empty     = cur->empty - b->empty;
        sm->frames    = cur->frames - b->frames;
        sm->errs      = cur->errs - b->errs;
        sm->noresp    = cur->noresp - b->noresp;
        sm->data_errs = cur->data_errs - b->data_errs;
        sm->stalls    = cur->stalls - b->stalls;
        sm->timeouts  = cur->timeouts - b->timeouts;
        if (sm->min_deliv == 0xFFFFu) sm->min_deliv = 0u;
        uint32_t rate = c->cfg[i].rate;
        if (rate > 0u) {
            /* Pure 32-bit math: rate <= 96000, elapsed_ms <= 180000 */
            uint32_t expected = (rate / 100u) * (elapsed_ms / 10u);
            if (expected == 0u) expected = 1u;
            uint32_t pct = (sm->frames <= (0xFFFFFFFFu / 100u))
                               ? ((sm->frames * 100u) / expected)
                               : (sm->frames / ((expected + 99u) / 100u));
            sm->avg_deliv = (pct > 999u) ? 999u : pct;
        }
    }
    c->state = S1_CAP_DONE;
    s1_diag_log(d, now_ms, "CAP DONE %us TXN=%u ISRMAX=%uus",
                (unsigned)c->recorded_s, (unsigned)c->total_txns, (unsigned)c->max_isr_us);
}

bool s1_cap_tick(s1_diag_t *d, const s1_sched_t *s, uint32_t now_ms) {
    if (!d || !s) return false;
    s1_capture_t *c = &d->cap;
    if (c->state != S1_CAP_RUNNING) return false;

    /* Track max live peaks continuously between 1 s ticks */
    for (uint8_t i = 0; i < c->n_ch && i < S1_MAX_CH; i++) {
        uint8_t sl = c->slot_idx[i];
        if (s->st[sl].peak_l > c->sum[i].max_peak_l) c->sum[i].max_peak_l = s->st[sl].peak_l;
        if (s->st[sl].peak_r > c->sum[i].max_peak_r) c->sum[i].max_peak_r = s->st[sl].peak_r;
    }

    uint32_t dt = now_ms - c->last_sec_ms;
    if (dt < 1000u) return false;

    uint16_t slot = c->recorded_s;
    if (slot < S1_CAP_MAX_SECS) {
        s1_cap_sec_t *b = &c->sec[slot];
        memset(b, 0, sizeof(*b));
        uint32_t dtx = s->txns - c->prev_txns;
        b->txns = (dtx > 0xFFFFu) ? 0xFFFFu : (uint16_t)dtx;
        c->prev_txns = s->txns;
        uint32_t imax = d->isr_sec_max_us;
        d->isr_sec_max_us = 0u;
        b->isr_max_us = (imax > 0xFFFFu) ? 0xFFFFu : (uint16_t)imax;

        for (uint8_t i = 0; i < c->n_ch && i < S1_MAX_CH; i++) {
            uint8_t sl = c->slot_idx[i];
            uint32_t dp = s->st[sl].pkts - c->prev[i].pkts;
            uint32_t df = s->st[sl].frames - c->prev[i].frames;
            uint32_t de = s->st[sl].errs - c->prev[i].errs;
            c->prev[i] = s->st[sl];

            b->pkts[i]   = (dp > 0xFFFFu) ? 0xFFFFu : (uint16_t)dp;
            b->errs[i]   = (de > 0xFFFFu) ? 0xFFFFu : (uint16_t)de;
            b->peak_l[i] = s->st[sl].peak_l;
            b->peak_r[i] = s->st[sl].peak_r;

            uint32_t rate = c->cfg[i].rate;
            uint32_t deliv = 0u;
            if (rate > 0u) {
                uint32_t expected = (rate / 100u) * (dt / 10u);
                if (expected == 0u) expected = 1u;
                uint32_t pct = (df <= (0xFFFFFFFFu / 100u))
                                   ? ((df * 100u) / expected)
                                   : (df / ((expected + 99u) / 100u));
                deliv = (pct > 999u) ? 999u : pct;
            }
            b->deliv[i] = (uint16_t)deliv;
            if (deliv < c->sum[i].min_deliv) c->sum[i].min_deliv = (uint16_t)deliv;
            if (deliv > c->sum[i].max_deliv) c->sum[i].max_deliv = (uint16_t)deliv;
        }
        c->recorded_s++;
    }
    c->last_sec_ms = now_ms;

    if (c->recorded_s >= c->duration_s) {
        s1_cap_finalize(d, s, now_ms);
        return true;
    }
    return false;
}
