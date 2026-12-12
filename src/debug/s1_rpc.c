/* SPDX-License-Identifier: MPL-2.0 */
#include "s1_rpc.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

uint32_t s1_crc32_update(uint32_t crc, const uint8_t *p, size_t n) {
    uint32_t c = ~crc;
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (uint32_t b = 0; b < 8u; b++) {
            c = (c & 1u) ? ((c >> 1) ^ 0xEDB88320u) : (c >> 1);
        }
    }
    return ~c;
}

uint32_t s1_crc32(const uint8_t *p, size_t n) {
    return s1_crc32_update(0u, p, n);
}

void s1_rpc_init(s1_rpc_t *rpc, s1_sched_t *sched, s1_diag_t *diag,
                 uint8_t *ota_sec_buf, uint32_t stage_lo, uint32_t stage_hi,
                 const s1_rpc_ops_t *ops, void *ctx) {
    if (!rpc) return;
    memset(rpc, 0, sizeof(*rpc));
    rpc->sched = sched;
    rpc->diag  = diag;
    rpc->ota.sec_buf  = ota_sec_buf;
    rpc->ota.stage_lo = stage_lo;
    rpc->ota.stage_hi = stage_hi;
    rpc->ota.cur_slot = 0xFFu;
    if (stage_hi > stage_lo) {
        uint32_t slots = (stage_hi - stage_lo) / S1_OTA_SECTOR_SIZE;
        if (slots > S1_OTA_MAX_SLOTS) slots = S1_OTA_MAX_SLOTS;
        rpc->ota.max_slots = (uint8_t)slots;
    }
    if (ops) rpc->ops = *ops;
    rpc->ctx = ctx;
}

static uint32_t ota_flash_sector_crc(const s1_rpc_t *rpc, uint32_t off, bool *ok) {
    uint8_t sbuf[512];
    uint32_t crc = 0u;
    if (ok) *ok = true;
    for (uint32_t sub = 0u; sub < S1_OTA_SECTOR_SIZE; sub += sizeof(sbuf)) {
        if (!rpc || !rpc->ops.flash_read ||
            rpc->ops.flash_read(rpc->ctx, off + sub, sbuf, sizeof(sbuf)) != 0) {
            if (ok) *ok = false;
            return 0u;
        }
        crc = s1_crc32_update(crc, sbuf, sizeof(sbuf));
    }
    return crc;
}

uint32_t s1_ota_stage_total_crc(const s1_rpc_t *rpc) {
    if (!rpc || !rpc->ops.flash_read) return 0u;
    const s1_ota_stage_t *o = &rpc->ota;
    uint32_t crc = 0u;
    uint8_t sbuf[512];
    for (uint8_t i = 0; i < o->num_slots && i < o->max_slots; i++) {
        uint32_t stage_off = o->stage_lo + (uint32_t)i * S1_OTA_SECTOR_SIZE;
        if (stage_off < o->stage_lo || stage_off + S1_OTA_SECTOR_SIZE > o->stage_hi) return 0u;
        uint8_t off_le[4] = {
            (uint8_t)(o->slot_off[i] & 0xFFu),
            (uint8_t)((o->slot_off[i] >> 8) & 0xFFu),
            (uint8_t)((o->slot_off[i] >> 16) & 0xFFu),
            (uint8_t)((o->slot_off[i] >> 24) & 0xFFu)
        };
        crc = s1_crc32_update(crc, off_le, 4u);
        for (uint32_t sub = 0u; sub < S1_OTA_SECTOR_SIZE; sub += sizeof(sbuf)) {
            if (rpc->ops.flash_read(rpc->ctx, stage_off + sub, sbuf, sizeof(sbuf)) != 0) {
                return 0u;
            }
            crc = s1_crc32_update(crc, sbuf, sizeof(sbuf));
        }
    }
    return crc;
}

/* ---- small parsing & formatting helpers (zero stdlib dependencies) ---- */
static bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static bool is_hex(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static uint32_t hex_val(char c) {
    if (c >= '0' && c <= '9') return (uint32_t)(c - '0');
    if (c >= 'a' && c <= 'f') return (uint32_t)(c - 'a' + 10);
    if (c >= 'A' && c <= 'F') return (uint32_t)(c - 'A' + 10);
    return 0u;
}

static const char *skip_ws(const char *p) {
    while (*p && is_space(*p)) p++;
    return p;
}

static size_t next_tok(const char **pp, char *dst, size_t cap) {
    const char *p = skip_ws(*pp);
    size_t n = 0u;
    while (*p && !is_space(*p)) {
        if (n + 1u < cap) dst[n] = *p;
        n++;
        p++;
    }
    if (cap) dst[(n < cap) ? n : (cap - 1u)] = '\0';
    *pp = p;
    return n;
}

static bool parse_u32(const char *s, uint32_t *out) {
    if (!s || !*s || !out) return false;
    uint32_t v = 0u;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s += 2;
        if (!*s) return false;
        while (*s) {
            if (!is_hex(*s)) return false;
            v = (v << 4) | hex_val(*s++);
        }
        *out = v;
        return true;
    }
    while (*s) {
        if (*s < '0' || *s > '9') return false;
        v = v * 10u + (uint32_t)(*s++ - '0');
    }
    *out = v;
    return true;
}

static bool parse_hex32(const char *s, uint32_t *out) {
    if (!s || !*s || !out) return false;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    if (!*s) return false;
    uint32_t v = 0u;
    while (*s) {
        if (!is_hex(*s)) return false;
        v = (v << 4) | hex_val(*s++);
    }
    *out = v;
    return true;
}

static uint32_t rd_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static size_t append_fmt(char *buf, size_t cap, size_t pos, const char *fmt, ...) {
    if (pos >= cap) return pos;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf + pos, cap - pos, fmt, ap);
    va_end(ap);
    if (n <= 0) return pos;
    size_t add = (size_t)n;
    return (pos + add < cap) ? (pos + add) : (cap - 1u);
}

static size_t append_json_str(char *buf, size_t cap, size_t pos, const char *s) {
    pos = append_fmt(buf, cap, pos, "\"");
    if (s) {
        while (*s && pos + 2u < cap) {
            char c = *s++;
            if (c == '"' || c == '\\') {
                buf[pos++] = '\\';
                buf[pos++] = c;
            } else if ((unsigned char)c >= 0x20u && (unsigned char)c < 0x7Fu) {
                buf[pos++] = c;
            } else {
                buf[pos++] = ' ';
            }
        }
    }
    if (pos + 1u < cap) buf[pos++] = '"';
    if (cap) buf[(pos < cap) ? pos : (cap - 1u)] = '\0';
    return pos;
}

static size_t append_hex(char *buf, size_t cap, size_t pos, const uint8_t *p, size_t n) {
    static const char hx[] = "0123456789abcdef";
    for (size_t i = 0; i < n && pos + 2u < cap; i++) {
        buf[pos++] = hx[p[i] >> 4];
        buf[pos++] = hx[p[i] & 0x0Fu];
    }
    if (cap) buf[(pos < cap) ? pos : (cap - 1u)] = '\0';
    return pos;
}

static bool ota_off_valid(uint32_t off) {
    return off >= S1_OTA_APP_LO && off < S1_OTA_APP_END &&
           (off & (S1_OTA_SECTOR_SIZE - 1u)) == 0u;
}

/* ---- Binary OTA chunk handler ---- */
static size_t handle_ota_chunk(s1_rpc_t *rpc, const uint8_t *in, size_t in_len,
                               char *out, size_t cap) {
    if (in_len != S1_OTA_CHUNK_PKT) {
        return append_fmt(out, cap, 0u, "0000 {\"ok\":0,\"err\":\"chunk_len\"}\n");
    }
    uint16_t seq = (uint16_t)((uint16_t)in[4] | ((uint16_t)in[5] << 8));
    uint8_t slot  = in[6];
    uint8_t chunk = in[7];
    uint32_t off  = rd_le32(in + 8);
    uint32_t want_crc = rd_le32(in + 12);
    const uint8_t *payload = in + S1_OTA_CHUNK_HDR;

    s1_ota_stage_t *o = &rpc->ota;
    if (!o->active || !o->sec_buf) {
        return append_fmt(out, cap, 0u, "%04x {\"ok\":0,\"err\":\"ota_inactive\"}\n", (unsigned)seq);
    }
    if (slot >= o->num_slots || slot >= o->max_slots || chunk >= S1_OTA_CHUNKS_PER_S) {
        return append_fmt(out, cap, 0u, "%04x {\"ok\":0,\"err\":\"bad_slot\"}\n", (unsigned)seq);
    }
    if (!ota_off_valid(off)) {
        return append_fmt(out, cap, 0u, "%04x {\"ok\":0,\"err\":\"bad_off\"}\n", (unsigned)seq);
    }
    uint32_t got_crc = s1_crc32(payload, S1_OTA_CHUNK_SIZE);
    if (got_crc != want_crc) {
        return append_fmt(out, cap, 0u, "%04x {\"ok\":0,\"err\":\"chunk_crc\",\"got\":\"%08x\"}\n",
                          (unsigned)seq, (unsigned)got_crc);
    }
    if (o->cur_slot != slot) {
        o->cur_slot = slot;
        o->cur_mask = 0u;
        o->slot_off[slot] = off;
        o->slot_mask[slot] = 0u;
    } else if (o->slot_off[slot] != off) {
        return append_fmt(out, cap, 0u, "%04x {\"ok\":0,\"err\":\"off_mismatch\"}\n", (unsigned)seq);
    }
    uint8_t *dst = o->sec_buf + (size_t)chunk * S1_OTA_CHUNK_SIZE;
    memcpy(dst, payload, S1_OTA_CHUNK_SIZE);
    o->cur_mask |= (uint8_t)(1u << chunk);
    o->slot_mask[slot] = (uint8_t)((o->slot_mask[slot] | (uint8_t)(1u << chunk)) & 0x0Fu);
    return append_fmt(out, cap, 0u, "%04x {\"ok\":1,\"slot\":%u,\"chunk\":%u,\"mask\":%u}\n",
                      (unsigned)seq, (unsigned)slot, (unsigned)chunk, (unsigned)o->slot_mask[slot]);
}

/* ---- Main RPC entry point ---- */
size_t s1_rpc_handle(s1_rpc_t *rpc, const uint8_t *in, size_t in_len,
                     uint8_t *out_u8, size_t out_cap) {
    if (!rpc || !in || in_len == 0u || !out_u8 || out_cap < 32u) return 0u;
    rpc->rx_pkts++;
    char *out = (char *)out_u8;
    size_t cap = (out_cap > S1_RPC_MAX_REPLY) ? S1_RPC_MAX_REPLY : out_cap;

    /* Binary OTA chunk? */
    if (in_len >= 4u && in[0] == 0x01u && in[1] == 'O' && in[2] == 'T' && in[3] == 'A') {
        size_t n = handle_ota_chunk(rpc, in, in_len, out, cap);
        if (n) rpc->tx_pkts++;
        return n;
    }

    /* Copy ASCII command into NUL-terminated buffer */
    char req[192];
    size_t rlen = (in_len < sizeof(req) - 1u) ? in_len : (sizeof(req) - 1u);
    memcpy(req, in, rlen);
    req[rlen] = '\0';

    const char *p = req;
    char tok0[32], cmd[32];
    uint16_t seq = 0u;
    if (next_tok(&p, tok0, sizeof(tok0)) == 0u) return 0u;

    /* Optional 4-hex-digit sequence prefix */
    if (strlen(tok0) == 4u && is_hex(tok0[0]) && is_hex(tok0[1]) &&
        is_hex(tok0[2]) && is_hex(tok0[3])) {
        uint32_t sv = 0u;
        parse_hex32(tok0, &sv);
        seq = (uint16_t)sv;
        if (next_tok(&p, cmd, sizeof(cmd)) == 0u) return 0u;
    } else {
        strncpy(cmd, tok0, sizeof(cmd) - 1u);
        cmd[sizeof(cmd) - 1u] = '\0';
    }

    s1_hw_info_t hw;
    memset(&hw, 0, sizeof(hw));
    hw.last_err   = "-";
    hw.wifi_state = "OFF";
    hw.version    = "0.2.0-dbg";
    if (rpc->ops.get_hw) rpc->ops.get_hw(rpc->ctx, &hw);
    uint32_t now = rpc->ops.now_ms ? rpc->ops.now_ms(rpc->ctx) : 0u;

    size_t pos = append_fmt(out, cap, 0u, "%04x ", (unsigned)seq);

    if (strcmp(cmd, "ping") == 0) {
        pos = append_fmt(out, cap, pos, "{\"ok\":1,\"ver\":");
        pos = append_json_str(out, cap, pos, hw.version);
        pos = append_fmt(out, cap, pos, ",\"up_ms\":%u,\"ip\":\"%u.%u.%u.%u\",\"rssi\":%d,\"wifi\":",
                         (unsigned)now,
                         (unsigned)((hw.wifi_ip >> 24) & 0xFFu), (unsigned)((hw.wifi_ip >> 16) & 0xFFu),
                         (unsigned)((hw.wifi_ip >> 8) & 0xFFu), (unsigned)(hw.wifi_ip & 0xFFu),
                         (int)hw.wifi_rssi);
        pos = append_json_str(out, cap, pos, hw.wifi_state);
        pos = append_fmt(out, cap, pos, ",\"host\":%u,\"run\":%u,\"mode\":\"%s\"}\n",
                         (unsigned)hw.host_on, (unsigned)hw.run,
                         rpc->sched ? s1_poll_mode_name(rpc->sched->mode) : "?");
    } else if (strcmp(cmd, "status") == 0) {
        const s1_sched_t *s = rpc->sched;
        const s1_diag_t  *d = rpc->diag;
        uint32_t imin = (d && d->isr_min_us != 0xFFFFFFFFu) ? d->isr_min_us : 0u;
        pos = append_fmt(out, cap, pos,
            "{\"ok\":1,\"up_ms\":%u,\"host\":%u,\"run\":%u,\"mode\":\"%s\","
            "\"hub\":%u,\"ports\":%u,\"probed\":%u,\"skipped\":%u,\"err\":",
            (unsigned)now, (unsigned)hw.host_on, (unsigned)hw.run,
            s ? s1_poll_mode_name(s->mode) : "?",
            (unsigned)hw.hub_found, (unsigned)hw.hub_ports,
            (unsigned)hw.probed, (unsigned)hw.rejected);
        pos = append_json_str(out, cap, pos, hw.last_err);
        pos = append_fmt(out, cap, pos,
            ",\"bus\":%u,\"txns_s\":%u,\"isr_min\":%u,\"isr_max\":%u,\"isr_ovr\":%u,"
            "\"rssi\":%d,\"cap\":%u,\"cap_s\":%u,\"cap_dur\":%u,\"ch\":[",
            s ? (unsigned)s1_bus_load_pct(s) : 0u,
            s ? (unsigned)s->txns_per_s : 0u,
            (unsigned)imin,
            d ? (unsigned)d->isr_max_us : 0u,
            d ? (unsigned)d->isr_overruns : 0u,
            (int)hw.wifi_rssi,
            d ? (unsigned)d->cap.state : 0u,
            d ? (unsigned)d->cap.recorded_s : 0u,
            d ? (unsigned)d->cap.duration_s : 0u);
        if (s) {
            uint8_t emitted = 0u;
            for (uint8_t i = 0; i < S1_MAX_CH; i++) {
                if (!s->occupied[i]) continue;
                const s1_ch_cfg_t *c = &s->cfg[i];
                const s1_ch_stats_t *st = &s->st[i];
                if (emitted++) pos = append_fmt(out, cap, pos, ",");
                pos = append_fmt(out, cap, pos,
                    "{\"ch\":%u,\"p\":%u,\"a\":%u,\"ep\":%u,\"r\":%u,\"c\":%u,\"b\":%u,\"mps\":%u,"
                    "\"dp\":%u,\"ps\":%u,\"es\":%u,\"zs\":%u,\"pk\":%u,\"er\":%u,"
                    "\"nr\":%u,\"de\":%u,\"st\":%u,\"to\":%u,\"pl\":%u,\"pr\":%u}",
                    (unsigned)(i + 1u), (unsigned)c->hub_port, (unsigned)c->addr, (unsigned)c->ep,
                    (unsigned)c->rate, (unsigned)c->channels, (unsigned)(c->subframe * 8u),
                    (unsigned)c->mps, (unsigned)s1_delivery_pct(s, i),
                    (unsigned)st->pkts_per_s, (unsigned)st->errs_per_s, (unsigned)st->empty_per_s,
                    (unsigned)st->pkts, (unsigned)st->errs,
                    (unsigned)st->noresp, (unsigned)st->data_errs,
                    (unsigned)st->stalls, (unsigned)st->timeouts,
                    (unsigned)st->peak_l, (unsigned)st->peak_r);
            }
        }
        pos = append_fmt(out, cap, pos, "]}\n");
    } else if (strcmp(cmd, "mode") == 0) {
        char arg[16];
        if (next_tok(&p, arg, sizeof(arg)) == 0u) {
            pos = append_fmt(out, cap, pos, "{\"ok\":0,\"err\":\"need_mode\"}\n");
        } else if (strcmp(arg, "bulk") == 0 || strcmp(arg, "bulk-emu") == 0) {
            if (rpc->ops.set_mode) rpc->ops.set_mode(rpc->ctx, S1_POLL_BULK_EMU);
            pos = append_fmt(out, cap, pos, "{\"ok\":1,\"mode\":\"BULK-EMU\"}\n");
        } else if (strcmp(arg, "iso") == 0) {
            if (rpc->ops.set_mode) rpc->ops.set_mode(rpc->ctx, S1_POLL_ISO);
            pos = append_fmt(out, cap, pos, "{\"ok\":1,\"mode\":\"ISO\"}\n");
        } else {
            pos = append_fmt(out, cap, pos, "{\"ok\":0,\"err\":\"bad_mode\"}\n");
        }
    } else if (strcmp(cmd, "rescan") == 0) {
        if (rpc->ops.rescan) rpc->ops.rescan(rpc->ctx);
        pos = append_fmt(out, cap, pos, "{\"ok\":1}\n");
    } else if (strcmp(cmd, "host") == 0) {
        if (rpc->ops.set_host) rpc->ops.set_host(rpc->ctx, 1u);
        pos = append_fmt(out, cap, pos, "{\"ok\":1,\"host\":1}\n");
    } else if (strcmp(cmd, "device") == 0) {
        if (rpc->ops.set_host) rpc->ops.set_host(rpc->ctx, 0u);
        pos = append_fmt(out, cap, pos, "{\"ok\":1,\"host\":0}\n");
    } else if (strcmp(cmd, "reset_stats") == 0) {
        if (rpc->ops.reset_stats) rpc->ops.reset_stats(rpc->ctx);
        if (rpc->diag) s1_diag_reset_isr(rpc->diag);
        pos = append_fmt(out, cap, pos, "{\"ok\":1}\n");
    } else if (strcmp(cmd, "run") == 0) {
        char mtok[16], dtok[16], qtok[16];
        s1_poll_mode_t m = rpc->sched ? rpc->sched->mode : S1_POLL_BULK_EMU;
        uint32_t dur = 120u, quiet = 0u;
        if (next_tok(&p, mtok, sizeof(mtok)) > 0u) {
            if (strcmp(mtok, "iso") == 0) m = S1_POLL_ISO;
            else if (strcmp(mtok, "bulk") == 0 || strcmp(mtok, "bulk-emu") == 0) m = S1_POLL_BULK_EMU;
        }
        if (next_tok(&p, dtok, sizeof(dtok)) > 0u) (void)parse_u32(dtok, &dur);
        if (next_tok(&p, qtok, sizeof(qtok)) > 0u) (void)parse_u32(qtok, &quiet);
        if (dur < 1u) dur = 1u;
        if (dur > S1_CAP_MAX_SECS) dur = S1_CAP_MAX_SECS;
        if (rpc->ops.start_cap) {
            rpc->ops.start_cap(rpc->ctx, m, (uint16_t)dur, (uint8_t)(quiet ? 1u : 0u));
        } else if (rpc->diag && rpc->sched) {
            if (rpc->ops.set_mode) rpc->ops.set_mode(rpc->ctx, m);
            s1_cap_start(rpc->diag, rpc->sched, m, (uint16_t)dur, (uint8_t)(quiet ? 1u : 0u), now);
        }
        pos = append_fmt(out, cap, pos, "{\"ok\":1,\"mode\":\"%s\",\"dur\":%u,\"quiet\":%u}\n",
                         s1_poll_mode_name(m), (unsigned)dur, (unsigned)(quiet ? 1u : 0u));
    } else if (strcmp(cmd, "cap") == 0) {
        const s1_capture_t *c = rpc->diag ? &rpc->diag->cap : NULL;
        if (!c) {
            pos = append_fmt(out, cap, pos, "{\"ok\":0,\"err\":\"no_diag\"}\n");
        } else {
            uint32_t el = (c->state == S1_CAP_DONE) ? (c->end_ms - c->start_ms)
                        : ((c->state == S1_CAP_RUNNING) ? (now - c->start_ms) : 0u);
            pos = append_fmt(out, cap, pos,
                "{\"ok\":1,\"state\":%u,\"mode\":\"%s\",\"quiet\":%u,\"dur\":%u,\"rec\":%u,"
                "\"el_ms\":%u,\"txns\":%u,\"isr_max\":%u,\"isr_ovr\":%u,\"ch\":[",
                (unsigned)c->state, s1_poll_mode_name(c->mode), (unsigned)c->quiet,
                (unsigned)c->duration_s, (unsigned)c->recorded_s, (unsigned)el,
                (unsigned)c->total_txns, (unsigned)c->max_isr_us, (unsigned)c->isr_overruns);
            for (uint8_t i = 0; i < c->n_ch && i < S1_MAX_CH; i++) {
                const s1_ch_cfg_t *cf = &c->cfg[i];
                const s1_cap_ch_sum_t *sm = &c->sum[i];
                if (i) pos = append_fmt(out, cap, pos, ",");
                pos = append_fmt(out, cap, pos,
                    "{\"p\":%u,\"a\":%u,\"r\":%u,\"c\":%u,\"b\":%u,\"avg\":%u,\"min\":%u,\"max\":%u,"
                    "\"pk\":%u,\"em\":%u,\"er\":%u,\"nr\":%u,\"de\":%u,\"st\":%u,\"to\":%u,\"pl\":%u,\"pr\":%u}",
                    (unsigned)cf->hub_port, (unsigned)cf->addr, (unsigned)cf->rate,
                    (unsigned)cf->channels, (unsigned)(cf->subframe * 8u),
                    (unsigned)sm->avg_deliv, (unsigned)(sm->min_deliv == 0xFFFFu ? 0u : sm->min_deliv),
                    (unsigned)sm->max_deliv, (unsigned)sm->pkts, (unsigned)sm->empty,
                    (unsigned)sm->errs, (unsigned)sm->noresp, (unsigned)sm->data_errs,
                    (unsigned)sm->stalls, (unsigned)sm->timeouts,
                    (unsigned)sm->max_peak_l, (unsigned)sm->max_peak_r);
            }
            pos = append_fmt(out, cap, pos, "]}\n");
        }
    } else if (strcmp(cmd, "cap_sec") == 0) {
        char stok[16], ctok[16];
        uint32_t start = 0u, cnt = 10u;
        if (next_tok(&p, stok, sizeof(stok)) > 0u) (void)parse_u32(stok, &start);
        if (next_tok(&p, ctok, sizeof(ctok)) > 0u) (void)parse_u32(ctok, &cnt);
        if (cnt > 12u) cnt = 12u;
        const s1_capture_t *c = rpc->diag ? &rpc->diag->cap : NULL;
        pos = append_fmt(out, cap, pos, "{\"ok\":1,\"rec\":%u,\"start\":%u,\"rows\":[",
                         c ? (unsigned)c->recorded_s : 0u, (unsigned)start);
        if (c) {
            for (uint32_t k = 0; k < cnt && (start + k) < c->recorded_s; k++) {
                const s1_cap_sec_t *b = &c->sec[start + k];
                if (k) pos = append_fmt(out, cap, pos, ",");
                pos = append_fmt(out, cap, pos, "{\"s\":%u,\"tx\":%u,\"im\":%u,\"d\":[",
                                 (unsigned)(start + k), (unsigned)b->txns, (unsigned)b->isr_max_us);
                for (uint8_t i = 0; i < c->n_ch && i < S1_MAX_CH; i++) {
                    if (i) pos = append_fmt(out, cap, pos, ",");
                    pos = append_fmt(out, cap, pos, "[%u,%u,%u]",
                                     (unsigned)b->deliv[i], (unsigned)b->pkts[i], (unsigned)b->errs[i]);
                }
                pos = append_fmt(out, cap, pos, "]}");
            }
        }
        pos = append_fmt(out, cap, pos, "]}\n");
    } else if (strcmp(cmd, "diag") == 0) {
        const s1_diag_t *d = rpc->diag;
        pos = append_fmt(out, cap, pos,
            "{\"ok\":1,\"jedec\":\"%06x\",\"flash_ok\":%u,\"devctl\":\"%02x\",\"power\":\"%02x\","
            "\"rxcsr1\":\"%02x\",\"last_csr\":\"%02x\",\"hub_desc\":\"",
            (unsigned)hw.flash_jedec, (unsigned)hw.flash_ok,
            (unsigned)hw.sie_devctl, (unsigned)hw.sie_power, (unsigned)hw.sie_rxcsr1,
            d ? (unsigned)d->isr_last_csr_err : 0u);
        if (d && d->hub_desc_len) pos = append_hex(out, cap, pos, d->hub_desc, d->hub_desc_len);
        pos = append_fmt(out, cap, pos, "\",\"ports\":[");
        for (uint8_t i = 0; i < S1_HUB_MAX_PORTS; i++) {
            if (i) pos = append_fmt(out, cap, pos, ",");
            pos = append_fmt(out, cap, pos, "\"%08x\"", d ? (unsigned)d->port_status[i] : 0u);
        }
        pos = append_fmt(out, cap, pos, "],\"devs\":[");
        if (d) {
            for (uint8_t i = 0; i < d->desc_count && i < S1_DESC_SLOTS; i++) {
                const s1_desc_snap_t *ds = &d->descs[i];
                if (i) pos = append_fmt(out, cap, pos, ",");
                pos = append_fmt(out, cap, pos, "{\"p\":%u,\"a\":%u,\"ok\":%u,\"len\":%u,\"tot\":%u,\"d8\":\"",
                                 (unsigned)ds->hub_port, (unsigned)ds->addr, (unsigned)ds->accepted,
                                 (unsigned)ds->cfg_len, (unsigned)ds->cfg_total);
                pos = append_hex(out, cap, pos, ds->dev8, 8u);
                pos = append_fmt(out, cap, pos, "\"}");
            }
        }
        pos = append_fmt(out, cap, pos, "],\"log_seq\":%u}\n", d ? (unsigned)d->log_seq : 0u);
    } else if (strcmp(cmd, "desc") == 0) {
        char itok[16], otok[16];
        uint32_t idx = 0u, off = 0u;
        if (next_tok(&p, itok, sizeof(itok)) > 0u) (void)parse_u32(itok, &idx);
        if (next_tok(&p, otok, sizeof(otok)) > 0u) (void)parse_u32(otok, &off);
        const s1_diag_t *d = rpc->diag;
        if (!d || idx >= d->desc_count) {
            pos = append_fmt(out, cap, pos, "{\"ok\":0,\"err\":\"bad_idx\"}\n");
        } else {
            const s1_desc_snap_t *ds = &d->descs[idx];
            uint32_t rem = (off < ds->cfg_len) ? (ds->cfg_len - off) : 0u;
            if (rem > 256u) rem = 256u;
            pos = append_fmt(out, cap, pos, "{\"ok\":1,\"idx\":%u,\"off\":%u,\"len\":%u,\"tot\":%u,\"hex\":\"",
                             (unsigned)idx, (unsigned)off, (unsigned)ds->cfg_len, (unsigned)ds->cfg_total);
            if (rem) pos = append_hex(out, cap, pos, ds->cfg + off, rem);
            pos = append_fmt(out, cap, pos, "\"}\n");
        }
    } else if (strcmp(cmd, "logs") == 0) {
        char ctok[16];
        uint32_t cursor = 0u;
        if (next_tok(&p, ctok, sizeof(ctok)) > 0u) (void)parse_u32(ctok, &cursor);
        const s1_diag_t *d = rpc->diag;
        uint32_t total = d ? d->log_seq : 0u;
        uint32_t oldest = (total > S1_LOG_CAP) ? (total - S1_LOG_CAP) : 0u;
        if (cursor < oldest) cursor = oldest;
        pos = append_fmt(out, cap, pos, "{\"ok\":1,\"seq\":%u,\"from\":%u,\"items\":[",
                         (unsigned)total, (unsigned)cursor);
        uint32_t emitted = 0u;
        while (d && cursor < total && emitted < 12u && pos + 80u < cap) {
            const s1_log_entry_t *e = &d->logs[cursor % S1_LOG_CAP];
            if (emitted) pos = append_fmt(out, cap, pos, ",");
            pos = append_fmt(out, cap, pos, "[%u,%u,", (unsigned)e->seq, (unsigned)e->ms);
            pos = append_json_str(out, cap, pos, e->msg);
            pos = append_fmt(out, cap, pos, "]");
            cursor++;
            emitted++;
        }
        pos = append_fmt(out, cap, pos, "],\"next\":%u}\n", (unsigned)cursor);
    } else if (strcmp(cmd, "ota_info") == 0) {
        pos = append_fmt(out, cap, pos,
            "{\"ok\":1,\"flash_ok\":%u,\"jedec\":\"%06x\",\"app_lo\":%u,\"app_end\":%u,"
            "\"sectors\":%u,\"max_slots\":%u,\"active\":%u,\"num_slots\":%u}\n",
            (unsigned)hw.flash_ok, (unsigned)hw.flash_jedec,
            (unsigned)S1_OTA_APP_LO, (unsigned)S1_OTA_APP_END,
            (unsigned)S1_OTA_TOTAL_SECTORS, (unsigned)rpc->ota.max_slots,
            (unsigned)rpc->ota.active, (unsigned)rpc->ota.num_slots);
    } else if (strcmp(cmd, "ota_crcs") == 0) {
        char ftok[16], ctok[16];
        uint32_t first = 0u, cnt = 48u;
        if (next_tok(&p, ftok, sizeof(ftok)) > 0u) (void)parse_u32(ftok, &first);
        if (next_tok(&p, ctok, sizeof(ctok)) > 0u) (void)parse_u32(ctok, &cnt);
        if (cnt > 48u) cnt = 48u;
        if (!rpc->ops.flash_read || !hw.flash_ok) {
            pos = append_fmt(out, cap, pos, "{\"ok\":0,\"err\":\"no_flash\"}\n");
        } else {
            static uint8_t sbuf[512];
            pos = append_fmt(out, cap, pos, "{\"ok\":1,\"first\":%u,\"crcs\":[", (unsigned)first);
            uint32_t done = 0u;
            bool rd_ok = true;
            for (uint32_t k = 0; k < cnt && (first + k) < S1_OTA_TOTAL_SECTORS; k++) {
                uint32_t off = S1_OTA_APP_LO + (first + k) * S1_OTA_SECTOR_SIZE;
                uint32_t crc = 0u;
                for (uint32_t sub = 0; sub < S1_OTA_SECTOR_SIZE; sub += sizeof(sbuf)) {
                    if (rpc->ops.flash_read(rpc->ctx, off + sub, sbuf, sizeof(sbuf)) != 0) {
                        rd_ok = false;
                        break;
                    }
                    crc = s1_crc32_update(crc, sbuf, sizeof(sbuf));
                }
                if (!rd_ok) {
                    pos = append_fmt(out, cap, 0u, "%04x {\"ok\":0,\"err\":\"flash_rd\"}\n", (unsigned)seq);
                    break;
                }
                if (done) pos = append_fmt(out, cap, pos, ",");
                pos = append_fmt(out, cap, pos, "\"%08x\"", (unsigned)crc);
                done++;
            }
            if (rd_ok) {
                pos = append_fmt(out, cap, pos, "]}\n");
            }
        }
    } else if (strcmp(cmd, "ota_begin") == 0) {
        char ntok[16], ctok[16];
        uint32_t nslots = 0u, tcrc = 0u;
        if (next_tok(&p, ntok, sizeof(ntok)) == 0u || !parse_u32(ntok, &nslots) ||
            next_tok(&p, ctok, sizeof(ctok)) == 0u || !parse_hex32(ctok, &tcrc)) {
            pos = append_fmt(out, cap, pos, "{\"ok\":0,\"err\":\"args\"}\n");
        } else if (!hw.flash_ok || !rpc->ota.sec_buf ||
                   !rpc->ops.flash_read || !rpc->ops.flash_erase4k || !rpc->ops.flash_write ||
                   nslots == 0u || nslots > rpc->ota.max_slots) {
            pos = append_fmt(out, cap, pos, "{\"ok\":0,\"err\":\"bad_slots\",\"max\":%u}\n",
                             (unsigned)rpc->ota.max_slots);
        } else {
            rpc->ota.active = 1u;
            rpc->ota.num_slots = (uint8_t)nslots;
            rpc->ota.cur_slot = 0xFFu;
            rpc->ota.cur_mask = 0u;
            rpc->ota.expected_total_crc = tcrc;
            memset(rpc->ota.slot_off, 0, sizeof(rpc->ota.slot_off));
            memset(rpc->ota.slot_crc, 0, sizeof(rpc->ota.slot_crc));
            memset(rpc->ota.slot_mask, 0, sizeof(rpc->ota.slot_mask));
            if (rpc->diag) s1_diag_log(rpc->diag, now, "OTA BEGIN %u SLOTS", (unsigned)nslots);
            pos = append_fmt(out, cap, pos, "{\"ok\":1,\"slots\":%u}\n", (unsigned)nslots);
        }
    } else if (strcmp(cmd, "ota_slot_check") == 0) {
        char stok[16], otok[16], ctok[16];
        uint32_t slot = 0u, off = 0u, want = 0u;
        s1_ota_stage_t *o = &rpc->ota;
        if (next_tok(&p, stok, sizeof(stok)) == 0u || !parse_u32(stok, &slot) ||
            next_tok(&p, otok, sizeof(otok)) == 0u || !parse_hex32(otok, &off) ||
            next_tok(&p, ctok, sizeof(ctok)) == 0u || !parse_hex32(ctok, &want)) {
            pos = append_fmt(out, cap, pos, "{\"ok\":0,\"err\":\"args\"}\n");
        } else if (!o->active || slot >= o->num_slots || slot >= o->max_slots) {
            pos = append_fmt(out, cap, pos, "{\"ok\":0,\"err\":\"bad_slot\"}\n");
        } else if ((o->slot_mask[slot] & 0x8Fu) == 0x8Fu &&
                   o->slot_off[slot] == off && o->slot_crc[slot] == want) {
            /* Idempotent UDP retry: slot already verified & staged in flash */
            pos = append_fmt(out, cap, pos, "{\"ok\":1,\"slot\":%u}\n", (unsigned)slot);
        } else if (o->cur_slot != slot || (o->cur_mask & 0x0Fu) != 0x0Fu || o->slot_off[slot] != off) {
            pos = append_fmt(out, cap, pos, "{\"ok\":0,\"err\":\"incomplete\",\"mask\":%u}\n",
                             (unsigned)o->slot_mask[slot]);
        } else {
            uint32_t got = s1_crc32(o->sec_buf, S1_OTA_SECTOR_SIZE);
            uint32_t stage_off = o->stage_lo + slot * S1_OTA_SECTOR_SIZE;
            if (got != want) {
                pos = append_fmt(out, cap, pos, "{\"ok\":0,\"err\":\"slot_crc\",\"got\":\"%08x\"}\n",
                                 (unsigned)got);
            } else if (stage_off < o->stage_lo || stage_off + S1_OTA_SECTOR_SIZE > o->stage_hi ||
                       !rpc->ops.flash_erase4k || !rpc->ops.flash_write || !rpc->ops.flash_read) {
                pos = append_fmt(out, cap, pos, "{\"ok\":0,\"err\":\"stage_range\"}\n");
            } else if (rpc->ops.flash_erase4k(rpc->ctx, stage_off) != 0 ||
                       rpc->ops.flash_write(rpc->ctx, stage_off, o->sec_buf, S1_OTA_SECTOR_SIZE) != 0) {
                pos = append_fmt(out, cap, pos, "{\"ok\":0,\"err\":\"flash_wr\"}\n");
            } else {
                bool rd_ok = false;
                uint32_t fl_crc = ota_flash_sector_crc(rpc, stage_off, &rd_ok);
                if (!rd_ok || fl_crc != want) {
                    pos = append_fmt(out, cap, pos, "{\"ok\":0,\"err\":\"flash_verify\",\"got\":\"%08x\"}\n",
                                     (unsigned)fl_crc);
                } else {
                    o->slot_crc[slot] = got;
                    o->slot_mask[slot] = 0x8Fu;
                    o->cur_slot = 0xFFu;
                    o->cur_mask = 0u;
                    pos = append_fmt(out, cap, pos, "{\"ok\":1,\"slot\":%u}\n", (unsigned)slot);
                }
            }
        }
    } else if (strcmp(cmd, "ota_commit") == 0) {
        char ctok[16];
        uint32_t want = 0u;
        s1_ota_stage_t *o = &rpc->ota;
        if (next_tok(&p, ctok, sizeof(ctok)) == 0u || !parse_hex32(ctok, &want)) {
            pos = append_fmt(out, cap, pos, "{\"ok\":0,\"err\":\"args\"}\n");
        } else if (!o->active || !hw.flash_ok || o->num_slots == 0u || want != o->expected_total_crc) {
            pos = append_fmt(out, cap, pos, "{\"ok\":0,\"err\":\"state_or_crc\"}\n");
        } else {
            bool all_ok = true;
            for (uint8_t i = 0; i < o->num_slots; i++) {
                if ((o->slot_mask[i] & 0x8Fu) != 0x8Fu || !ota_off_valid(o->slot_off[i])) {
                    all_ok = false;
                    break;
                }
            }
            if (!all_ok) {
                pos = append_fmt(out, cap, pos, "{\"ok\":0,\"err\":\"unverified_slots\"}\n");
            } else {
                uint32_t got = s1_ota_stage_total_crc(rpc);
                if (got != want) {
                    pos = append_fmt(out, cap, pos, "{\"ok\":0,\"err\":\"total_crc\",\"got\":\"%08x\"}\n",
                                     (unsigned)got);
                } else {
                    if (rpc->diag) s1_diag_log(rpc->diag, now, "OTA COMMIT %u SLOTS", (unsigned)o->num_slots);
                    if (rpc->ops.defer_act) rpc->ops.defer_act(rpc->ctx, S1_ACT_OTA_COMMIT);
                    pos = append_fmt(out, cap, pos, "{\"ok\":1,\"committing\":%u}\n", (unsigned)o->num_slots);
                }
            }
        }
    } else if (strcmp(cmd, "ota_abort") == 0) {
        rpc->ota.active = 0u;
        rpc->ota.num_slots = 0u;
        pos = append_fmt(out, cap, pos, "{\"ok\":1}\n");
    } else if (strcmp(cmd, "reboot") == 0) {
        if (rpc->ops.defer_act) rpc->ops.defer_act(rpc->ctx, S1_ACT_REBOOT);
        pos = append_fmt(out, cap, pos, "{\"ok\":1,\"reboot\":1}\n");
    } else if (strcmp(cmd, "uboot") == 0) {
        if (rpc->ops.defer_act) rpc->ops.defer_act(rpc->ctx, S1_ACT_UBOOT);
        pos = append_fmt(out, cap, pos, "{\"ok\":1,\"uboot\":1}\n");
    } else {
        pos = append_fmt(out, cap, pos, "{\"ok\":0,\"err\":\"unknown_cmd\"}\n");
    }

    rpc->tx_pkts++;
    return pos;
}
