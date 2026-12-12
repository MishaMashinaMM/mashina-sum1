/* SPDX-License-Identifier: MPL-2.0 */
#include "s1_mini_tcp.h"
#include "bbs_assets.h"
#include <stdio.h>
#include <string.h>

#define TCP_FLAG_FIN 0x01u
#define TCP_FLAG_SYN 0x02u
#define TCP_FLAG_RST 0x04u
#define TCP_FLAG_PSH 0x08u
#define TCP_FLAG_ACK 0x10u

#define S1_TCP_RTO_MS         320u
#define S1_TCP_WS_RTO_MS      150u
#define S1_TCP_PACE_MS        3u
#define S1_TCP_MAX_RETRIES    10u
#define S1_TCP_WS_MAX_RETRIES 16u
#define S1_TCP_HTTP_IDLE      15000u
#define S1_TCP_WS_IDLE        60000u

/* ---------- Minimal RFC 3174 SHA-1 + Base64 for RFC 6455 WebSocket Handshake ---------- */
static inline uint32_t rol32(uint32_t v, int bits) {
    return (v << bits) | (v >> (32 - bits));
}

static void sha1_hash(const uint8_t *msg, size_t len, uint8_t digest[20]) {
    uint32_t h0 = 0x67452301u, h1 = 0xEFCDAB89u, h2 = 0x98BADCFEu, h3 = 0x10325476u, h4 = 0xC3D2E1F0u;
    uint8_t buf[128];
    memset(buf, 0, sizeof(buf));
    if (len > 119u) len = 119u; /* WebSocket key + GUID is 60 bytes */
    memcpy(buf, msg, len);
    buf[len] = 0x80u;
    size_t blocks = (len + 9u <= 64u) ? 1u : 2u;
    uint64_t bitlen = (uint64_t)len * 8u;
    size_t end = blocks * 64u;
    for (int i = 0; i < 8; i++) buf[end - 1u - (size_t)i] = (uint8_t)(bitlen >> (i * 8));

    for (size_t b = 0; b < blocks; b++) {
        uint32_t w[80];
        const uint8_t *p = buf + b * 64u;
        for (int i = 0; i < 16; i++) {
            w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) |
                   ((uint32_t)p[i * 4 + 2] << 8) | (uint32_t)p[i * 4 + 3];
        }
        for (int i = 16; i < 80; i++) {
            w[i] = rol32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        }
        uint32_t a = h0, bb = h1, c = h2, d = h3, e = h4;
        for (int i = 0; i < 80; i++) {
            uint32_t f, k;
            if (i < 20)      { f = (bb & c) | ((~bb) & d); k = 0x5A827999u; }
            else if (i < 40) { f = bb ^ c ^ d;             k = 0x6ED9EBA1u; }
            else if (i < 60) { f = (bb & c) | (bb & d) | (c & d); k = 0x8F1BBCDCu; }
            else             { f = bb ^ c ^ d;             k = 0xCA62C1D6u; }
            uint32_t tmp = rol32(a, 5) + f + e + k + w[i];
            e = d; d = c; c = rol32(bb, 30); bb = a; a = tmp;
        }
        h0 += a; h1 += bb; h2 += c; h3 += d; h4 += e;
    }

    uint32_t hs[5] = { h0, h1, h2, h3, h4 };
    for (int i = 0; i < 5; i++) {
        digest[i * 4 + 0] = (uint8_t)(hs[i] >> 24);
        digest[i * 4 + 1] = (uint8_t)(hs[i] >> 16);
        digest[i * 4 + 2] = (uint8_t)(hs[i] >> 8);
        digest[i * 4 + 3] = (uint8_t)(hs[i]);
    }
}

static void base64_encode20(const uint8_t in[20], char out[32]) {
    static const char k_b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t o = 0;
    for (size_t i = 0; i < 20u; i += 3u) {
        uint32_t v = ((uint32_t)in[i] << 16) |
                     ((i + 1u < 20u ? (uint32_t)in[i + 1u] : 0u) << 8) |
                     (i + 2u < 20u ? (uint32_t)in[i + 2u] : 0u);
        out[o++] = k_b64[(v >> 18) & 63u];
        out[o++] = k_b64[(v >> 12) & 63u];
        out[o++] = (i + 1u < 20u) ? k_b64[(v >> 6) & 63u] : '=';
        out[o++] = (i + 2u < 20u) ? k_b64[v & 63u] : '=';
    }
    out[o] = '\0';
}

void s1_ws_compute_accept_key(const char *client_key, char accept_out[32]) {
    static const char k_guid[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    char combo[96];
    snprintf(combo, sizeof(combo), "%s%s", client_key ? client_key : "", k_guid);
    uint8_t sha[20];
    sha1_hash((const uint8_t *)combo, strlen(combo), sha);
    base64_encode20(sha, accept_out);
}

/* ---------- TCP Wire Helpers ---------- */
static inline uint32_t tcp_elapsed_ms(uint32_t now_ms, uint32_t ts_ms) {
    int32_t d = (int32_t)(now_ms - ts_ms);
    return (d > 0) ? (uint32_t)d : 0u;
}

static inline uint16_t rd_be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}
static inline uint32_t rd_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}
static inline void wr_be16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}
static inline void wr_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static uint16_t tcp_checksum(uint32_t src_ip, uint32_t dst_ip, const uint8_t *seg, uint32_t len) {
    uint32_t sum = 0;
    sum += (src_ip >> 16) & 0xFFFFu;
    sum += src_ip & 0xFFFFu;
    sum += (dst_ip >> 16) & 0xFFFFu;
    sum += dst_ip & 0xFFFFu;
    sum += 6u; /* IPPROTO_TCP */
    sum += len;

    uint32_t i = 0;
    while (i + 1u < len) {
        sum += ((uint32_t)seg[i] << 8) | seg[i + 1u];
        i += 2u;
    }
    if (i < len) {
        sum += (uint32_t)seg[i] << 8;
    }
    while (sum >> 16) {
        sum = (sum & 0xFFFFu) + (sum >> 16);
    }
    return (uint16_t)(~sum);
}

static uint16_t calc_rx_window(const s1_mini_tcp_conn_t *c) {
    if (c->rx_len >= S1_MINI_TCP_RX_CAP) return 0u;
    uint32_t avail = S1_MINI_TCP_RX_CAP - c->rx_len;
    return (uint16_t)(avail > 4096u ? 4096u : avail);
}

static bool send_segment(s1_mini_tcp_server_t *srv,
                         s1_mini_tcp_conn_t *c,
                         uint32_t seq,
                         uint32_t ack,
                         uint8_t flags,
                         const uint8_t *payload,
                         uint32_t payload_len,
                         bool add_mss_opt) {
    if (!srv || !srv->tx_fn || !c) return false;
    uint8_t seg[24u + S1_MINI_TCP_MSS];
    uint32_t hlen = add_mss_opt ? 24u : 20u;
    if (payload_len > S1_MINI_TCP_MSS) payload_len = S1_MINI_TCP_MSS;

    memset(seg, 0, hlen);
    wr_be16(seg + 0, srv->listen_port);
    wr_be16(seg + 2, c->peer_port);
    wr_be32(seg + 4, seq);
    wr_be32(seg + 8, ack);
    seg[12] = (uint8_t)((hlen / 4u) << 4);
    seg[13] = flags;
    wr_be16(seg + 14, calc_rx_window(c));
    if (add_mss_opt) {
        seg[20] = 2u; /* Kind: MSS */
        seg[21] = 4u; /* Length: 4 */
        wr_be16(seg + 22, S1_MINI_TCP_MSS);
    }
    if (payload && payload_len > 0) {
        memcpy(seg + hlen, payload, payload_len);
    }
    wr_be16(seg + 16, tcp_checksum(srv->local_ip, c->peer_ip, seg, hlen + payload_len));
    bool ok = srv->tx_fn(srv->tx_ctx, c->peer_ip, c->peer_mac, seg, hlen + payload_len);
    if (ok) srv->tx_segs++;
    return ok;
}

static void send_rst_direct(s1_mini_tcp_server_t *srv,
                            uint32_t peer_ip,
                            const uint8_t peer_mac[6],
                            uint16_t src_port,
                            uint16_t peer_port,
                            uint32_t seq,
                            uint32_t ack,
                            uint8_t flags) {
    if (!srv || !srv->tx_fn) return;
    uint8_t seg[20];
    memset(seg, 0, sizeof(seg));
    wr_be16(seg + 0, src_port);
    wr_be16(seg + 2, peer_port);
    wr_be32(seg + 4, seq);
    wr_be32(seg + 8, ack);
    seg[12] = 0x50u;
    seg[13] = flags;
    wr_be16(seg + 16, tcp_checksum(srv->local_ip, peer_ip, seg, 20u));
    (void)srv->tx_fn(srv->tx_ctx, peer_ip, peer_mac, seg, 20u);
}

static void conn_reset(s1_mini_tcp_conn_t *c) {
    memset(c, 0, sizeof(*c));
    c->state = S1_TCP_CLOSED;
}

static uint32_t stream_read_chunk(const s1_mini_tcp_conn_t *c, uint32_t offset, uint8_t *out, uint32_t max_len) {
    uint32_t total = c->hdr_len + c->body_len;
    if (offset >= total) return 0u;
    uint32_t rem = total - offset;
    if (rem > max_len) rem = max_len;
    uint32_t copied = 0;

    if (offset < c->hdr_len) {
        uint32_t hn = c->hdr_len - offset;
        if (hn > rem) hn = rem;
        memcpy(out, c->hdr_buf + offset, hn);
        copied += hn;
        offset += hn;
    }
    if (copied < rem && c->body_ptr) {
        uint32_t boff = offset - c->hdr_len;
        uint32_t bn = rem - copied;
        memcpy(out + copied, c->body_ptr + boff, bn);
        copied += bn;
    }
    return copied;
}

static void pump_tx(s1_mini_tcp_server_t *srv, s1_mini_tcp_conn_t *c, uint32_t now_ms) {
    if (c->state != S1_TCP_ESTABLISHED) return;

    if (c->is_ws) {
        uint32_t total = c->ws_tx_len;
        uint32_t sent = c->snd_nxt - c->ws_tx_base_seq;
        if (sent < total) {
            uint32_t n = total - sent;
            if (n > S1_MINI_TCP_MSS) n = S1_MINI_TCP_MSS;
            bool was_idle = (c->snd_nxt == c->snd_una);
            if (send_segment(srv, c, c->snd_nxt, c->rcv_nxt, TCP_FLAG_ACK | TCP_FLAG_PSH,
                             c->ws_tx + sent, n, false)) {
                c->snd_nxt += n;
                c->last_tx_ms = now_ms;
                if (was_idle) c->rto_start_ms = now_ms;
            }
        }
        return;
    }

    uint32_t total = c->hdr_len + c->body_len;
    if (total == 0u) return;

    uint32_t wnd_cap = c->peer_wnd ? c->peer_wnd : S1_MINI_TCP_MSS;
    if (wnd_cap < S1_MINI_TCP_MSS) wnd_cap = S1_MINI_TCP_MSS;
    if (wnd_cap > 3u * S1_MINI_TCP_MSS) wnd_cap = 3u * S1_MINI_TCP_MSS;

    uint32_t inflight = c->snd_nxt - c->snd_una;
    uint32_t sent = c->snd_nxt - c->stream_base_seq;
    if (inflight < wnd_cap && sent < total) {
        uint32_t room = wnd_cap - inflight;
        uint32_t want = total - sent;
        if (want > S1_MINI_TCP_MSS) want = S1_MINI_TCP_MSS;
        if (want > room) want = room;

        uint8_t chunk[S1_MINI_TCP_MSS];
        uint32_t n = stream_read_chunk(c, sent, chunk, want);
        if (n > 0u) {
            bool is_last = (sent + n >= total);
            bool was_idle = (c->snd_nxt == c->snd_una);
            uint8_t fl = TCP_FLAG_ACK | (is_last ? TCP_FLAG_PSH : 0u);
            if (send_segment(srv, c, c->snd_nxt, c->rcv_nxt, fl, chunk, n, false)) {
                c->snd_nxt += n;
                c->last_tx_ms = now_ms;
                if (was_idle) c->rto_start_ms = now_ms;
            }
        }
    }

    uint32_t acked = c->snd_una - c->stream_base_seq;
    if (c->close_after_tx && acked >= total && !c->fin_sent) {
        if (send_segment(srv, c, c->snd_nxt, c->rcv_nxt, TCP_FLAG_FIN | TCP_FLAG_ACK, NULL, 0, false)) {
            c->snd_nxt += 1u;
            c->fin_sent = true;
            c->state = S1_TCP_FIN_WAIT_1;
            c->last_tx_ms = now_ms;
            c->retries = 0u;
        }
    }
}

/* ---------- Case-insensitive header / JSON helpers ---------- */
static const char *find_header_val(const char *req, size_t req_len, const char *name) {
    size_t nlen = strlen(name);
    for (size_t i = 0; i + nlen + 1u < req_len; i++) {
        if (i == 0 || req[i - 1] == '\n') {
            bool match = true;
            for (size_t j = 0; j < nlen; j++) {
                char a = req[i + j];
                char b = name[j];
                if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
                if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
                if (a != b) { match = false; break; }
            }
            if (match && req[i + nlen] == ':') {
                const char *v = req + i + nlen + 1u;
                while (*v == ' ' || *v == '\t') v++;
                return v;
            }
        }
    }
    return NULL;
}

static bool extract_json_str(const char *json, const char *key, char *out, size_t cap) {
    char pat[32];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return false;
    p += strlen(pat);
    while (*p == ' ' || *p == ':' || *p == '\t') p++;
    if (*p != '"') return false;
    p++;
    size_t i = 0;
    while (*p && *p != '"' && i + 1u < cap) {
        if (*p == '\\' && p[1]) p++;
        out[i++] = *p++;
    }
    out[i] = '\0';
    return true;
}

static void start_http_reply(s1_mini_tcp_server_t *srv,
                             s1_mini_tcp_conn_t *c,
                             const char *hdr,
                             const uint8_t *body,
                             uint32_t body_len,
                             bool close_after,
                             uint32_t now_ms) {
    size_t hlen = strlen(hdr);
    if (hlen >= S1_MINI_TCP_HDR_CAP) hlen = S1_MINI_TCP_HDR_CAP - 1u;
    memcpy(c->hdr_buf, hdr, hlen);
    c->hdr_buf[hlen] = '\0';
    c->hdr_len = (uint32_t)hlen;
    c->body_ptr = body;
    c->body_len = body_len;
    c->stream_base_seq = c->snd_nxt;
    c->close_after_tx = close_after;
    c->fin_sent = false;
    c->retries = 0u;
    pump_tx(srv, c, now_ms);
}

static void handle_http_request(s1_mini_tcp_server_t *srv, s1_mini_tcp_conn_t *c, uint32_t now_ms) {
    const char *buf = (const char *)c->rx_buf;
    size_t hdr_end = 0;
    for (size_t i = 0; i + 3u < c->rx_len; i++) {
        if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n') {
            hdr_end = i + 4u;
            break;
        }
    }
    if (hdr_end == 0u) return;

    bool is_post = (c->rx_len >= 5u && memcmp(buf, "POST ", 5u) == 0);
    uint32_t content_len = 0u;
    if (is_post) {
        const char *cl = find_header_val(buf, hdr_end, "Content-Length");
        if (cl) {
            while (*cl >= '0' && *cl <= '9') {
                content_len = content_len * 10u + (uint32_t)(*cl - '0');
                cl++;
            }
        }
        if (c->rx_len < hdr_end + content_len && c->rx_len < S1_MINI_TCP_RX_CAP) {
            return;
        }
    }

    bool is_head = (c->rx_len >= 5u && memcmp(buf, "HEAD ", 5u) == 0);
    srv->http_reqs++;
    char path[96];
    path[0] = '\0';
    const char *sp1 = NULL;
    for (size_t i = 0; i < hdr_end; i++) {
        if (buf[i] == ' ') { sp1 = buf + i; break; }
    }
    if (sp1) {
        sp1++;
        if (strncmp(sp1, "http://", 7u) == 0) {
            sp1 += 7;
            while ((size_t)(sp1 - buf) < hdr_end && *sp1 != '/' && *sp1 != ' ' && *sp1 != '\r' && *sp1 != '\n') {
                sp1++;
            }
        }
        size_t pi = 0;
        while ((size_t)(sp1 - buf) < hdr_end && *sp1 != ' ' && *sp1 != '\r' && *sp1 != '\n' && pi + 1u < sizeof(path)) {
            path[pi++] = *sp1++;
        }
        if (pi == 0u) path[pi++] = '/';
        path[pi] = '\0';
    }

    /* 1. WebSocket Upgrade: GET /ws */
    const char *ws_key_p = find_header_val(buf, hdr_end, "Sec-WebSocket-Key");
    if (strncmp(path, "/ws", 3) == 0 && ws_key_p) {
        char key[64];
        size_t ki = 0;
        while (ki + 1u < sizeof(key) && ws_key_p[ki] && ws_key_p[ki] != '\r' && ws_key_p[ki] != '\n') {
            key[ki] = ws_key_p[ki];
            ki++;
        }
        key[ki] = '\0';
        char accept[32];
        s1_ws_compute_accept_key(key, accept);

        char resp[256];
        snprintf(resp, sizeof(resp),
                 "HTTP/1.1 101 Switching Protocols\r\n"
                 "Upgrade: websocket\r\n"
                 "Connection: Upgrade\r\n"
                 "Sec-WebSocket-Accept: %s\r\n\r\n", accept);
        size_t rlen = strlen(resp);
        if (rlen > S1_MINI_TCP_WS_TX_CAP) rlen = S1_MINI_TCP_WS_TX_CAP;
        memcpy(c->ws_tx, resp, rlen);
        c->ws_tx_len = (uint16_t)rlen;
        c->ws_tx_base_seq = c->snd_nxt;
        c->is_ws = true;
        c->close_after_tx = false;
        c->retries = 0u;
        if (c->rx_len > hdr_end) {
            memmove(c->rx_buf, c->rx_buf + hdr_end, c->rx_len - hdr_end);
            c->rx_len = (uint16_t)(c->rx_len - hdr_end);
        } else {
            c->rx_len = 0u;
        }
        pump_tx(srv, c, now_ms);
        return;
    }

    /* 2. POST /api/wifi — save STA credentials to flash */
    if (is_post && strncmp(path, "/api/wifi", 9) == 0) {
        char body_str[256];
        size_t blen = c->rx_len - hdr_end;
        if (blen >= sizeof(body_str)) blen = sizeof(body_str) - 1u;
        memcpy(body_str, buf + hdr_end, blen);
        body_str[blen] = '\0';

        char ssid[64] = {0}, pass[64] = {0};
        bool ok = false;
        if (extract_json_str(body_str, "ssid", ssid, sizeof(ssid))) {
            extract_json_str(body_str, "pass", pass, sizeof(pass));
            if (srv->cb.on_wifi_provision) {
                ok = srv->cb.on_wifi_provision(ssid, pass, srv->cb.ctx);
            }
        }
        static const char k_ok[]  = "{\"ok\":true}";
        static const char k_err[] = "{\"ok\":false}";
        const char *jb = ok ? k_ok : k_err;
        char hdr[192];
        snprintf(hdr, sizeof(hdr),
                 "HTTP/1.1 %s\r\n"
                 "Content-Type: application/json\r\n"
                 "Content-Length: %u\r\n"
                 "Connection: close\r\n\r\n",
                 ok ? "200 OK" : "400 Bad Request", (unsigned)strlen(jb));
        c->rx_len = 0u;
        start_http_reply(srv, c, hdr, (const uint8_t *)jb, (uint32_t)strlen(jb), true, now_ms);
        return;
    }

    /* 3. GET /api/status */
    if (strcmp(path, "/api/status") == 0) {
        static char s_status_json[384];
        s_status_json[0] = '\0';
        if (srv->cb.on_get_status_json) {
            srv->cb.on_get_status_json(s_status_json, sizeof(s_status_json), srv->cb.ctx);
        } else {
            snprintf(s_status_json, sizeof(s_status_json),
                     "{\"product\":\"SUM-1\",\"status\":\"ok\"}");
        }
        char hdr[192];
        snprintf(hdr, sizeof(hdr),
                 "HTTP/1.1 200 OK\r\n"
                 "Content-Type: application/json\r\n"
                 "Content-Length: %u\r\n"
                 "Connection: close\r\n\r\n",
                 (unsigned)strlen(s_status_json));
        c->rx_len = 0u;
        start_http_reply(srv, c, hdr, (const uint8_t *)s_status_json,
                         (uint32_t)strlen(s_status_json), true, now_ms);
        return;
    }

    /* 4. GET /docs -> redirect into BBS User Guide */
    if (strcmp(path, "/docs") == 0 || strcmp(path, "/docs/") == 0) {
        const char *hdr =
            "HTTP/1.1 302 Found\r\n"
            "Location: /?docs=1\r\n"
            "Content-Length: 0\r\n"
            "Connection: close\r\n\r\n";
        c->rx_len = 0u;
        start_http_reply(srv, c, hdr, NULL, 0u, true, now_ms);
        return;
    }

    /* 4b. GET /favicon.ico -> fast 204 */
    if (strcmp(path, "/favicon.ico") == 0) {
        const char *hdr =
            "HTTP/1.1 204 No Content\r\n"
            "Content-Length: 0\r\n"
            "Connection: close\r\n\r\n";
        c->rx_len = 0u;
        start_http_reply(srv, c, hdr, NULL, 0u, true, now_ms);
        return;
    }

    /* 5. GET/HEAD / or /index.html or /?... -> serve gzipped self-hosted BBS from XIP flash */
    if (strcmp(path, "/") == 0 || strcmp(path, "/index.html") == 0 || strncmp(path, "/?", 2) == 0) {
        char etag[32];
        snprintf(etag, sizeof(etag), "\"sum1-%u\"", (unsigned)g_bbs_html_gz_len);
        const char *inm = find_header_val(buf, hdr_end, "If-None-Match");
        if (inm && strncmp(inm, etag, strlen(etag)) == 0) {
            char hdr[192];
            snprintf(hdr, sizeof(hdr),
                     "HTTP/1.1 304 Not Modified\r\n"
                     "ETag: %s\r\n"
                     "Connection: close\r\n\r\n",
                     etag);
            c->rx_len = 0u;
            start_http_reply(srv, c, hdr, NULL, 0u, true, now_ms);
            return;
        }
        char hdr[288];
        snprintf(hdr, sizeof(hdr),
                 "HTTP/1.1 200 OK\r\n"
                 "Content-Type: text/html; charset=utf-8\r\n"
                 "Content-Encoding: gzip\r\n"
                 "Content-Length: %u\r\n"
                 "ETag: %s\r\n"
                 "Cache-Control: no-cache\r\n"
                 "Connection: close\r\n\r\n",
                 (unsigned)g_bbs_html_gz_len, etag);
        c->rx_len = 0u;
        start_http_reply(srv, c, hdr,
                         is_head ? NULL : g_bbs_html_gz,
                         is_head ? 0u : (uint32_t)g_bbs_html_gz_len,
                         true, now_ms);
        return;
    }

    /* 6. Captive portal probe redirect (SoftAP) or 404 */
    c->rx_len = 0u;
    if (srv->captive_portal) {
        char hdr[192];
        snprintf(hdr, sizeof(hdr),
                 "HTTP/1.1 302 Found\r\n"
                 "Location: http://%s/\r\n"
                 "Content-Length: 0\r\n"
                 "Connection: close\r\n\r\n",
                 S1_MINI_TCP_SOFTAP_IP);
        start_http_reply(srv, c, hdr, NULL, 0u, true, now_ms);
    } else {
        const char *hdr =
            "HTTP/1.1 404 Not Found\r\n"
            "Content-Length: 0\r\n"
            "Connection: close\r\n\r\n";
        start_http_reply(srv, c, hdr, NULL, 0u, true, now_ms);
    }
}

static void compact_ws_tx(s1_mini_tcp_conn_t *c) {
    if (!c->is_ws) return;
    uint32_t acked = c->snd_una - c->ws_tx_base_seq;
    if (acked > 0u) {
        if (acked >= c->ws_tx_len) {
            c->ws_tx_len = 0u;
            c->ws_tx_base_seq = c->snd_una;
        } else {
            memmove(c->ws_tx, c->ws_tx + acked, c->ws_tx_len - acked);
            c->ws_tx_len = (uint16_t)(c->ws_tx_len - acked);
            c->ws_tx_base_seq = c->snd_una;
        }
    }
}

static bool queue_ws_frame(s1_mini_tcp_server_t *srv, s1_mini_tcp_conn_t *c, uint8_t opcode,
                           const uint8_t *payload, uint16_t len, uint32_t now_ms) {
    if (!c->is_ws || c->state != S1_TCP_ESTABLISHED) return false;
    if (len > 125u) return false;

    compact_ws_tx(c);

    if ((uint32_t)c->ws_tx_len + 2u + len > S1_MINI_TCP_WS_TX_CAP) {
        return false;
    }
    c->ws_tx[c->ws_tx_len++] = (uint8_t)(0x80u | (opcode & 0x0Fu));
    c->ws_tx[c->ws_tx_len++] = (uint8_t)len;
    if (len > 0 && payload) {
        memcpy(c->ws_tx + c->ws_tx_len, payload, len);
        c->ws_tx_len = (uint16_t)(c->ws_tx_len + len);
    }
    if (c->snd_nxt == c->snd_una) {
        pump_tx(srv, c, now_ms);
    }
    return true;
}

static void handle_ws_rx(s1_mini_tcp_server_t *srv, s1_mini_tcp_conn_t *c, uint32_t now_ms) {
    uint8_t conn_id = (uint8_t)(c - srv->conns);
    while (c->rx_len >= 2u) {
        uint8_t b0 = c->rx_buf[0];
        uint8_t b1 = c->rx_buf[1];
        uint8_t opcode = b0 & 0x0Fu;
        bool masked = (b1 & 0x80u) != 0u;
        uint32_t plen = b1 & 0x7Fu;
        uint32_t off = 2u;

        if (plen == 126u) {
            if (c->rx_len < 4u) return;
            plen = rd_be16(c->rx_buf + 2);
            off = 4u;
        } else if (plen == 127u) {
            send_segment(srv, c, c->snd_nxt, c->rcv_nxt, TCP_FLAG_FIN | TCP_FLAG_ACK, NULL, 0, false);
            c->state = S1_TCP_FIN_WAIT_1;
            c->snd_nxt++;
            return;
        }
        uint32_t total = off + (masked ? 4u : 0u) + plen;
        if (total > S1_MINI_TCP_RX_CAP) {
            conn_reset(c);
            return;
        }
        if (c->rx_len < total) return;

        uint8_t mask[4] = {0, 0, 0, 0};
        if (masked) {
            memcpy(mask, c->rx_buf + off, 4u);
            off += 4u;
        }
        uint8_t *payload = c->rx_buf + off;
        if (masked) {
            for (uint32_t i = 0; i < plen; i++) {
                payload[i] ^= mask[i & 3u];
            }
        }

        if (opcode == 0x8u) {
            (void)queue_ws_frame(srv, c, 0x8u, NULL, 0u, now_ms);
            send_segment(srv, c, c->snd_nxt, c->rcv_nxt, TCP_FLAG_FIN | TCP_FLAG_ACK, NULL, 0, false);
            c->snd_nxt++;
            c->state = S1_TCP_FIN_WAIT_1;
            c->rx_len = 0u;
            return;
        } else if (opcode == 0x9u) {
            (void)queue_ws_frame(srv, c, 0xAu, payload, (uint16_t)(plen > 125u ? 125u : plen), now_ms);
        } else if (opcode == 0x2u && srv->cb.on_ws_packet) {
            srv->cb.on_ws_packet(conn_id, payload, plen, srv->cb.ctx);
        }

        if (c->rx_len > total) {
            memmove(c->rx_buf, c->rx_buf + total, c->rx_len - total);
            c->rx_len = (uint16_t)(c->rx_len - total);
        } else {
            c->rx_len = 0u;
        }
    }
}

/* ================= Public API ================= */

void s1_mini_tcp_init(s1_mini_tcp_server_t *srv,
                      uint16_t listen_port,
                      uint32_t local_ip,
                      bool captive_portal,
                      const s1_net_cb_t *cb,
                      s1_mini_tcp_tx_fn tx_fn,
                      void *tx_ctx) {
    if (!srv) return;
    memset(srv, 0, sizeof(*srv));
    srv->running = true;
    srv->listen_port = listen_port ? listen_port : 80u;
    srv->local_ip = local_ip;
    srv->captive_portal = captive_portal;
    if (cb) srv->cb = *cb;
    srv->tx_fn = tx_fn;
    srv->tx_ctx = tx_ctx;
    srv->iss_seed = 0x13572468u;
}

void s1_mini_tcp_set_local_ip(s1_mini_tcp_server_t *srv, uint32_t local_ip) {
    if (srv) srv->local_ip = local_ip;
}

void s1_mini_tcp_stop(s1_mini_tcp_server_t *srv) {
    if (!srv) return;
    srv->running = false;
    for (uint32_t i = 0; i < S1_MINI_TCP_MAX_CONNS; i++) {
        conn_reset(&srv->conns[i]);
    }
}

static s1_mini_tcp_conn_t *find_conn(s1_mini_tcp_server_t *srv, uint32_t peer_ip, uint16_t peer_port) {
    for (uint32_t i = 0; i < S1_MINI_TCP_MAX_CONNS; i++) {
        if (srv->conns[i].state != S1_TCP_CLOSED &&
            srv->conns[i].peer_ip == peer_ip &&
            srv->conns[i].peer_port == peer_port) {
            return &srv->conns[i];
        }
    }
    return NULL;
}

static s1_mini_tcp_conn_t *alloc_conn(s1_mini_tcp_server_t *srv, uint32_t now_ms) {
    for (uint32_t i = 0; i < S1_MINI_TCP_MAX_CONNS; i++) {
        if (srv->conns[i].state == S1_TCP_CLOSED) return &srv->conns[i];
    }
    int victim = -1;
    uint32_t oldest = 0;
    for (uint32_t i = 0; i < S1_MINI_TCP_MAX_CONNS; i++) {
        const s1_mini_tcp_conn_t *c = &srv->conns[i];
        bool closing = (c->state == S1_TCP_FIN_WAIT_2 || c->state == S1_TCP_FIN_WAIT_1 ||
                        c->state == S1_TCP_LAST_ACK);
        uint32_t age = tcp_elapsed_ms(now_ms, c->last_rx_ms);
        if (closing && (victim < 0 || age > oldest)) {
            victim = (int)i;
            oldest = age;
        }
    }
    if (victim >= 0) {
        conn_reset(&srv->conns[victim]);
        return &srv->conns[victim];
    }
    for (uint32_t i = 0; i < S1_MINI_TCP_MAX_CONNS; i++) {
        const s1_mini_tcp_conn_t *c = &srv->conns[i];
        bool active_stream = (c->state == S1_TCP_ESTABLISHED && (c->hdr_len + c->body_len) > 0u);
        uint32_t age = tcp_elapsed_ms(now_ms, c->last_rx_ms);
        if (!c->is_ws && !active_stream && (victim < 0 || age > oldest)) {
            victim = (int)i;
            oldest = age;
        }
    }
    if (victim < 0) {
        for (uint32_t i = 0; i < S1_MINI_TCP_MAX_CONNS; i++) {
            uint32_t age = tcp_elapsed_ms(now_ms, srv->conns[i].last_rx_ms);
            if (!srv->conns[i].is_ws && (victim < 0 || age > oldest)) {
                victim = (int)i;
                oldest = age;
            }
        }
    }
    if (victim < 0) victim = 0;
    conn_reset(&srv->conns[victim]);
    return &srv->conns[victim];
}

void s1_mini_tcp_rx(s1_mini_tcp_server_t *srv,
                    uint32_t src_ip,
                    const uint8_t src_mac[6],
                    const uint8_t *tcp,
                    uint32_t tcp_len,
                    uint32_t now_ms) {
    if (!srv || !srv->running || !tcp || tcp_len < 20u) return;

    uint16_t src_port = rd_be16(tcp + 0);
    uint16_t dst_port = rd_be16(tcp + 2);
    uint32_t seq      = rd_be32(tcp + 4);
    uint32_t ack      = rd_be32(tcp + 8);
    uint32_t data_off = ((uint32_t)(tcp[12] >> 4)) * 4u;
    uint8_t  flags    = tcp[13];
    uint16_t wnd      = rd_be16(tcp + 14);

    if (data_off < 20u || data_off > tcp_len) return;
    if (dst_port != srv->listen_port) {
        if (!(flags & TCP_FLAG_RST)) {
            send_rst_direct(srv, src_ip, src_mac, dst_port, src_port,
                            (flags & TCP_FLAG_ACK) ? ack : 0u,
                            seq + (tcp_len - data_off) + ((flags & TCP_FLAG_SYN) ? 1u : 0u),
                            TCP_FLAG_RST | TCP_FLAG_ACK);
        }
        return;
    }
    srv->rx_segs++;

    const uint8_t *payload = tcp + data_off;
    uint32_t payload_len = tcp_len - data_off;

    s1_mini_tcp_conn_t *c = find_conn(srv, src_ip, src_port);

    if (flags & TCP_FLAG_RST) {
        if (c) conn_reset(c);
        return;
    }

    if ((flags & TCP_FLAG_SYN) && !(flags & TCP_FLAG_ACK)) {
        if (c && c->state == S1_TCP_SYN_RCVD) {
            send_segment(srv, c, c->snd_una, c->rcv_nxt, TCP_FLAG_SYN | TCP_FLAG_ACK, NULL, 0, true);
            c->last_tx_ms = now_ms;
            return;
        }
        if (c) conn_reset(c);
        c = alloc_conn(srv, now_ms);
        conn_reset(c);
        c->state = S1_TCP_SYN_RCVD;
        c->peer_ip = src_ip;
        c->peer_port = src_port;
        if (src_mac) memcpy(c->peer_mac, src_mac, 6u);
        c->peer_wnd = wnd ? wnd : S1_MINI_TCP_MSS;
        c->rcv_nxt = seq + 1u;
        srv->iss_seed = srv->iss_seed * 1664525u + 1013904223u + now_ms;
        c->snd_una = srv->iss_seed;
        c->snd_nxt = c->snd_una + 1u;
        c->last_rx_ms = now_ms;
        c->last_tx_ms = now_ms;
        send_segment(srv, c, c->snd_una, c->rcv_nxt, TCP_FLAG_SYN | TCP_FLAG_ACK, NULL, 0, true);
        return;
    }

    if (!c) {
        if (flags & TCP_FLAG_FIN) {
            send_rst_direct(srv, src_ip, src_mac, dst_port, src_port,
                            (flags & TCP_FLAG_ACK) ? ack : 0u,
                            seq + payload_len + 1u, TCP_FLAG_ACK);
            return;
        }
        if (payload_len == 0u) return;
        send_rst_direct(srv, src_ip, src_mac, dst_port, src_port, ack, seq, TCP_FLAG_RST);
        return;
    }

    c->last_rx_ms = now_ms;
    if (src_mac) memcpy(c->peer_mac, src_mac, 6u);
    c->peer_wnd = wnd ? wnd : S1_MINI_TCP_MSS;

    if (flags & TCP_FLAG_ACK) {
        int32_t adv = (int32_t)(ack - c->snd_una);
        int32_t max_adv = (int32_t)(c->snd_nxt - c->snd_una);
        if (adv > 0 && adv <= max_adv) {
            if (c->state == S1_TCP_ESTABLISHED) {
                srv->bytes_acked += (uint32_t)adv;
            }
            c->snd_una = ack;
            c->retries = 0u;
            c->dup_acks = 0u;
            c->rto_start_ms = now_ms;
            if (c->is_ws) compact_ws_tx(c);
            if (c->state == S1_TCP_SYN_RCVD && c->snd_una == c->snd_nxt) {
                c->state = S1_TCP_ESTABLISHED;
            } else if (c->state == S1_TCP_FIN_WAIT_1 && c->snd_una == c->snd_nxt) {
                if (flags & TCP_FLAG_FIN) {
                    c->rcv_nxt = seq + payload_len + 1u;
                    send_segment(srv, c, c->snd_nxt, c->rcv_nxt, TCP_FLAG_ACK, NULL, 0, false);
                    conn_reset(c);
                } else {
                    c->state = S1_TCP_FIN_WAIT_2;
                    c->last_rx_ms = now_ms;
                }
                return;
            } else if (c->state == S1_TCP_LAST_ACK && c->snd_una == c->snd_nxt) {
                conn_reset(c);
                return;
            }
        } else if (adv == 0 && max_adv > 0 && payload_len == 0u && c->state == S1_TCP_ESTABLISHED) {
            uint8_t thresh = c->is_ws ? 2u : 3u;
            if (++c->dup_acks >= thresh) {
                c->dup_acks = 0u;
                c->snd_nxt = c->snd_una;
                c->rto_start_ms = now_ms;
                pump_tx(srv, c, now_ms);
                return;
            }
        }
    }

    if (c->state == S1_TCP_FIN_WAIT_1 || c->state == S1_TCP_FIN_WAIT_2) {
        if (flags & TCP_FLAG_FIN) {
            c->rcv_nxt = seq + payload_len + 1u;
            send_segment(srv, c, c->snd_nxt, c->rcv_nxt, TCP_FLAG_ACK, NULL, 0, false);
            conn_reset(c);
        }
        return;
    }

    if (c->state != S1_TCP_ESTABLISHED) return;

    bool need_ack = false;
    if (payload_len > 0u) {
        if (seq == c->rcv_nxt) {
            uint32_t room = S1_MINI_TCP_RX_CAP - c->rx_len;
            uint32_t take = (payload_len < room) ? payload_len : room;
            if (take > 0u) {
                memcpy(c->rx_buf + c->rx_len, payload, take);
                c->rx_len = (uint16_t)(c->rx_len + take);
                c->rcv_nxt += take;
            }
            need_ack = true;
        } else {
            send_segment(srv, c, c->snd_nxt, c->rcv_nxt, TCP_FLAG_ACK, NULL, 0, false);
            return;
        }
    }

    uint32_t snd_before = c->snd_nxt;
    if (c->rx_len > 0u) {
        if (c->is_ws) handle_ws_rx(srv, c, now_ms);
        else          handle_http_request(srv, c, now_ms);
    }

    if ((flags & TCP_FLAG_FIN) && c->state == S1_TCP_ESTABLISHED && seq + payload_len == c->rcv_nxt) {
        c->rcv_nxt += 1u;
        send_segment(srv, c, c->snd_nxt, c->rcv_nxt, TCP_FLAG_FIN | TCP_FLAG_ACK, NULL, 0, false);
        c->snd_nxt += 1u;
        c->state = S1_TCP_LAST_ACK;
        c->last_tx_ms = now_ms;
        c->retries = 0u;
        return;
    }

    pump_tx(srv, c, now_ms);

    if (need_ack && c->state == S1_TCP_ESTABLISHED && c->snd_nxt == snd_before) {
        send_segment(srv, c, c->snd_nxt, c->rcv_nxt, TCP_FLAG_ACK, NULL, 0, false);
    }
}

void s1_mini_tcp_poll(s1_mini_tcp_server_t *srv, uint32_t now_ms) {
    if (!srv || !srv->running) return;
    for (uint32_t i = 0; i < S1_MINI_TCP_MAX_CONNS; i++) {
        s1_mini_tcp_conn_t *c = &srv->conns[i];
        if (c->state == S1_TCP_CLOSED) continue;

        uint32_t idle_limit = (c->state == S1_TCP_FIN_WAIT_2) ? 2000u :
                              (c->is_ws ? S1_TCP_WS_IDLE : S1_TCP_HTTP_IDLE);
        if (tcp_elapsed_ms(now_ms, c->last_rx_ms) > idle_limit) {
            conn_reset(c);
            continue;
        }

        if (c->state == S1_TCP_SYN_RCVD) {
            if (tcp_elapsed_ms(now_ms, c->last_tx_ms) >= S1_TCP_RTO_MS) {
                if (++c->retries > S1_TCP_MAX_RETRIES) { conn_reset(c); continue; }
                send_segment(srv, c, c->snd_una, c->rcv_nxt, TCP_FLAG_SYN | TCP_FLAG_ACK, NULL, 0, true);
                c->last_tx_ms = now_ms;
            }
        } else if (c->state == S1_TCP_FIN_WAIT_1 || c->state == S1_TCP_LAST_ACK) {
            if (tcp_elapsed_ms(now_ms, c->last_tx_ms) >= S1_TCP_RTO_MS) {
                if (++c->retries > 4u) { conn_reset(c); continue; }
                send_segment(srv, c, c->snd_una, c->rcv_nxt, TCP_FLAG_FIN | TCP_FLAG_ACK, NULL, 0, false);
                c->last_tx_ms = now_ms;
            }
        } else if (c->state == S1_TCP_ESTABLISHED) {
            uint32_t total = c->is_ws ? (uint32_t)c->ws_tx_len : (c->hdr_len + c->body_len);
            uint32_t base  = c->is_ws ? c->ws_tx_base_seq : c->stream_base_seq;
            uint32_t sent  = c->snd_nxt - base;
            uint32_t inflight = c->snd_nxt - c->snd_una;
            uint32_t wnd_cap = c->peer_wnd ? c->peer_wnd : S1_MINI_TCP_MSS;
            if (wnd_cap < S1_MINI_TCP_MSS) wnd_cap = S1_MINI_TCP_MSS;
            uint32_t max_w = c->is_ws ? S1_MINI_TCP_WS_TX_CAP : (3u * S1_MINI_TCP_MSS);
            if (wnd_cap > max_w) wnd_cap = max_w;

            uint32_t base_rto = c->is_ws ? S1_TCP_WS_RTO_MS : S1_TCP_RTO_MS;
            uint32_t shift = (c->retries < 4u) ? (uint32_t)c->retries : 4u;
            uint32_t rto_ms = base_rto << shift;
            if (rto_ms > 1500u) rto_ms = 1500u;
            uint8_t max_r = c->is_ws ? S1_TCP_WS_MAX_RETRIES : S1_TCP_MAX_RETRIES;
            if (c->snd_nxt != c->snd_una && tcp_elapsed_ms(now_ms, c->rto_start_ms) >= rto_ms) {
                if (++c->retries > max_r) { conn_reset(c); continue; }
                c->snd_nxt = c->snd_una;
                c->rto_start_ms = now_ms;
                pump_tx(srv, c, now_ms);
            } else if (total > 0u && sent < total && inflight < wnd_cap &&
                       tcp_elapsed_ms(now_ms, c->last_tx_ms) >= S1_TCP_PACE_MS) {
                pump_tx(srv, c, now_ms);
            }
        }
    }
}

uint16_t s1_mini_tcp_ws_tx_free(s1_mini_tcp_server_t *srv, uint8_t conn_id) {
    if (!srv || !srv->running || conn_id >= S1_MINI_TCP_MAX_CONNS) return 0u;
    s1_mini_tcp_conn_t *c = &srv->conns[conn_id];
    if (c->state != S1_TCP_ESTABLISHED || !c->is_ws) return 0u;
    compact_ws_tx(c);
    return (c->ws_tx_len < S1_MINI_TCP_WS_TX_CAP) ? (uint16_t)(S1_MINI_TCP_WS_TX_CAP - c->ws_tx_len) : 0u;
}

bool s1_mini_tcp_send_ws(s1_mini_tcp_server_t *srv, uint8_t conn_id,
                         const uint8_t *data, uint16_t len, uint32_t now_ms) {
    if (!srv || !srv->running || conn_id >= S1_MINI_TCP_MAX_CONNS || !data || len == 0u || len > 125u) {
        return false;
    }
    return queue_ws_frame(srv, &srv->conns[conn_id], 0x2u, data, len, now_ms);
}

bool s1_mini_tcp_broadcast_bin(s1_mini_tcp_server_t *srv, const uint8_t *data,
                               uint16_t len, uint32_t now_ms) {
    return s1_mini_tcp_broadcast_bin_except(srv, 0xFFu, data, len, now_ms);
}

bool s1_mini_tcp_broadcast_bin_except(s1_mini_tcp_server_t *srv, uint8_t skip_conn_id,
                                      const uint8_t *data, uint16_t len, uint32_t now_ms) {
    if (!srv || !srv->running || !data || len == 0u || len > 125u) return false;
    bool sent = false;
    for (uint32_t i = 0; i < S1_MINI_TCP_MAX_CONNS; i++) {
        if (i == skip_conn_id) continue;
        s1_mini_tcp_conn_t *c = &srv->conns[i];
        if (c->state == S1_TCP_ESTABLISHED && c->is_ws) {
            if (queue_ws_frame(srv, c, 0x2u, data, len, now_ms)) sent = true;
        }
    }
    return sent;
}

uint8_t s1_mini_tcp_ws_client_count(const s1_mini_tcp_server_t *srv) {
    if (!srv || !srv->running) return 0u;
    uint8_t n = 0u;
    for (uint32_t i = 0; i < S1_MINI_TCP_MAX_CONNS; i++) {
        if (srv->conns[i].state == S1_TCP_ESTABLISHED && srv->conns[i].is_ws) n++;
    }
    return n;
}

bool s1_mini_tcp_is_streaming(const s1_mini_tcp_server_t *srv) {
    if (!srv || !srv->running) return false;
    for (uint32_t i = 0; i < S1_MINI_TCP_MAX_CONNS; i++) {
        const s1_mini_tcp_conn_t *c = &srv->conns[i];
        if (c->state == S1_TCP_ESTABLISHED && !c->is_ws && c->body_len > 1024u) {
            return true;
        }
    }
    return false;
}

bool s1_mini_tcp_has_pending_mac(const s1_mini_tcp_server_t *srv, const uint8_t mac[6]) {
    if (!srv || !srv->running || !mac) return false;
    for (uint32_t i = 0; i < S1_MINI_TCP_MAX_CONNS; i++) {
        const s1_mini_tcp_conn_t *c = &srv->conns[i];
        if (c->state == S1_TCP_CLOSED || memcmp(c->peer_mac, mac, 6u) != 0) continue;
        if (c->snd_nxt != c->snd_una) return true;
        if (c->state == S1_TCP_ESTABLISHED) {
            uint32_t total = c->is_ws ? (uint32_t)c->ws_tx_len : (c->hdr_len + c->body_len);
            uint32_t base  = c->is_ws ? c->ws_tx_base_seq : c->stream_base_seq;
            if ((c->snd_nxt - base) < total) return true;
        }
    }
    return false;
}

void s1_mini_tcp_poke_mac(s1_mini_tcp_server_t *srv, const uint8_t mac[6], uint32_t now_ms) {
    if (!srv || !srv->running || !mac) return;
    for (uint32_t i = 0; i < S1_MINI_TCP_MAX_CONNS; i++) {
        s1_mini_tcp_conn_t *c = &srv->conns[i];
        if (c->state != S1_TCP_ESTABLISHED || !c->is_ws) continue;
        if (memcmp(c->peer_mac, mac, 6u) != 0) continue;
        if (c->snd_nxt != c->snd_una && tcp_elapsed_ms(now_ms, c->last_tx_ms) >= 25u) {
            c->snd_nxt = c->snd_una;
            c->rto_start_ms = now_ms;
            pump_tx(srv, c, now_ms);
        }
    }
}
