/* SPDX-License-Identifier: MPL-2.0 */
#include "s1_usb_ncm.h"
#include <string.h>

static inline uint16_t rd16be(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}
static inline uint32_t rd32be(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
static inline void wr16be(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)(v & 0xFFu);
}
static inline void wr32be(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)(v & 0xFFu);
}

static uint16_t ipv4_csum(const uint8_t *p, uint32_t len) {
    uint32_t sum = 0u;
    for (uint32_t i = 0; i + 1u < len; i += 2u) {
        sum += rd16be(p + i);
    }
    if (len & 1u) {
        sum += (uint32_t)p[len - 1u] << 8;
    }
    while (sum >> 16) {
        sum = (sum & 0xFFFFu) + (sum >> 16);
    }
    return (uint16_t)(~sum & 0xFFFFu);
}

static bool ncm_send_eth(s1_usb_ncm_t *ncm, const uint8_t *eth, uint32_t len) {
    if (!ncm || !ncm->tx_fn || len < 14u || len > S1_USB_NCM_ETH_MAX) return false;
    if (ncm->tx_fn(ncm->tx_ctx, eth, len)) {
        ncm->tx_frames++;
        return true;
    }
    return false;
}

static bool ncm_send_ipv4(s1_usb_ncm_t *ncm,
                          const uint8_t dst_mac[6],
                          uint32_t dst_ip,
                          uint8_t proto,
                          const uint8_t *payload,
                          uint32_t plen) {
    uint8_t frame[S1_USB_NCM_ETH_MAX];
    if (14u + 20u + plen > sizeof(frame)) return false;

    memcpy(frame, dst_mac, 6u);
    memcpy(frame + 6u, ncm->dev_mac, 6u);
    wr16be(frame + 12u, 0x0800u);

    uint8_t *ip = frame + 14u;
    ip[0] = 0x45u;
    ip[1] = 0x00u;
    wr16be(ip + 2u, (uint16_t)(20u + plen));
    wr16be(ip + 4u, ++ncm->ip_id);
    wr16be(ip + 6u, 0x4000u);
    ip[8] = 64u;
    ip[9] = proto;
    wr16be(ip + 10u, 0u);
    wr32be(ip + 12u, ncm->local_ip);
    wr32be(ip + 16u, dst_ip);
    wr16be(ip + 10u, ipv4_csum(ip, 20u));

    memcpy(ip + 20u, payload, plen);
    return ncm_send_eth(ncm, frame, 14u + 20u + plen);
}

static bool ncm_send_udp(s1_usb_ncm_t *ncm,
                         const uint8_t dst_mac[6],
                         uint32_t dst_ip,
                         uint16_t src_port,
                         uint16_t dst_port,
                         const uint8_t *data,
                         uint32_t dlen) {
    uint8_t udp[1480];
    if (8u + dlen > sizeof(udp)) return false;
    wr16be(udp + 0u, src_port);
    wr16be(udp + 2u, dst_port);
    wr16be(udp + 4u, (uint16_t)(8u + dlen));
    wr16be(udp + 6u, 0u);
    memcpy(udp + 8u, data, dlen);
    return ncm_send_ipv4(ncm, dst_mac, dst_ip, 17u, udp, 8u + dlen);
}

static bool ncm_tcp_tx_cb(void *ctx, uint32_t dst_ip, const uint8_t dst_mac[6],
                          const uint8_t *tcp_seg, uint32_t tcp_len) {
    return ncm_send_ipv4((s1_usb_ncm_t *)ctx, dst_mac, dst_ip, 6u, tcp_seg, tcp_len);
}

static void handle_arp(s1_usb_ncm_t *ncm, const uint8_t *arp, uint32_t len) {
    if (len < 28u) return;
    if (rd16be(arp + 0u) != 1u || rd16be(arp + 2u) != 0x0800u) return;
    if (arp[4] != 6u || arp[5] != 4u || rd16be(arp + 6u) != 1u) return;
    uint32_t target_ip = rd32be(arp + 24u);
    if (target_ip != ncm->local_ip) return;

    uint8_t reply[42];
    memcpy(reply + 0u, arp + 8u, 6u);
    memcpy(reply + 6u, ncm->dev_mac, 6u);
    wr16be(reply + 12u, 0x0806u);
    wr16be(reply + 14u, 1u);
    wr16be(reply + 16u, 0x0800u);
    reply[18] = 6u;
    reply[19] = 4u;
    wr16be(reply + 20u, 2u);
    memcpy(reply + 22u, ncm->dev_mac, 6u);
    wr32be(reply + 28u, ncm->local_ip);
    memcpy(reply + 32u, arp + 8u, 6u);
    memcpy(reply + 38u, arp + 14u, 4u);
    if (ncm_send_eth(ncm, reply, sizeof(reply))) {
        ncm->arp_replies++;
    }
}

static void handle_icmp(s1_usb_ncm_t *ncm, const uint8_t src_mac[6], uint32_t src_ip,
                        const uint8_t *icmp, uint32_t len) {
    if (len < 8u || icmp[0] != 8u || icmp[1] != 0u || len > 1472u) return;
    uint8_t out[1472];
    memcpy(out, icmp, len);
    out[0] = 0u;
    out[2] = 0u;
    out[3] = 0u;
    wr16be(out + 2u, ipv4_csum(out, len));
    if (ncm_send_ipv4(ncm, src_mac, src_ip, 1u, out, len)) {
        ncm->icmp_replies++;
    }
}

static void handle_dhcp(s1_usb_ncm_t *ncm, const uint8_t *req, uint32_t len) {
    if (len < 244u || req[0] != 1u || req[1] != 1u || req[2] != 6u) return;
    if (rd32be(req + 236u) != 0x63825363u) return;

    uint8_t msg_type = 0u;
    uint32_t pos = 240u;
    while (pos < len) {
        uint8_t opt = req[pos++];
        if (opt == 0u) continue;
        if (opt == 255u) break;
        if (pos >= len) break;
        uint8_t olen = req[pos++];
        if (pos + olen > len) break;
        if (opt == 53u && olen >= 1u) msg_type = req[pos];
        pos += olen;
    }
    if (msg_type != 1u && msg_type != 3u) return;

    uint8_t rep[300];
    memset(rep, 0, sizeof(rep));
    rep[0] = 2u;                         /* BOOTREPLY */
    rep[1] = 1u;                         /* Ethernet */
    rep[2] = 6u;                         /* MAC len */
    memcpy(rep + 4u, req + 4u, 4u);      /* xid */
    memcpy(rep + 10u, req + 10u, 2u);    /* flags */
    wr32be(rep + 16u, ncm->peer_ip);     /* yiaddr = 192.168.8.2 */
    wr32be(rep + 20u, ncm->local_ip);    /* siaddr = 192.168.8.1 */
    memcpy(rep + 28u, req + 28u, 16u);   /* chaddr */
    wr32be(rep + 236u, 0x63825363u);     /* DHCP magic cookie */

    uint32_t o = 240u;
    rep[o++] = 53u; rep[o++] = 1u; rep[o++] = (msg_type == 1u) ? 2u : 5u;
    rep[o++] = 54u; rep[o++] = 4u; wr32be(rep + o, ncm->local_ip); o += 4u;
    rep[o++] = 51u; rep[o++] = 4u; wr32be(rep + o, 86400u); o += 4u;
    /* Subnet Mask 255.255.255.0 — intentionally omit Option 3 (Router) so host keeps internet */
    rep[o++] = 1u;  rep[o++] = 4u; wr32be(rep + o, S1_USB_NCM_SUBNET_MASK); o += 4u;
    rep[o++] = 255u;

    static const uint8_t bcast_mac[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
    bool bcast = (rd16be(req + 10u) & 0x8000u) != 0u;
    const uint8_t *dst_mac = bcast ? bcast_mac : (req + 28u);
    uint32_t dst_ip = bcast ? 0xFFFFFFFFu : ncm->peer_ip;
    if (ncm_send_udp(ncm, dst_mac, dst_ip, 67u, 68u, rep, o)) {
        ncm->dhcp_replies++;
    }
}

static bool mdns_matches_sum1_local(const uint8_t *dns, uint32_t len, uint32_t qoff) {
    /* Expected DNS labels: "\x04sum1\x05local\x00" (12 bytes, case-insensitive) */
    static const char k_l1[] = "sum1";
    static const char k_l2[] = "local";
    if (qoff + 12u > len) return false;
    if (dns[qoff] != 4u || dns[qoff + 5u] != 5u || dns[qoff + 11u] != 0u) return false;
    for (uint32_t i = 0; i < 4u; i++) {
        uint8_t c = dns[qoff + 1u + i];
        if (c >= 'A' && c <= 'Z') c = (uint8_t)(c + 32u);
        if (c != (uint8_t)k_l1[i]) return false;
    }
    for (uint32_t i = 0; i < 5u; i++) {
        uint8_t c = dns[qoff + 6u + i];
        if (c >= 'A' && c <= 'Z') c = (uint8_t)(c + 32u);
        if (c != (uint8_t)k_l2[i]) return false;
    }
    return true;
}

static void handle_mdns(s1_usb_ncm_t *ncm, const uint8_t *dns, uint32_t len) {
    if (len < 12u) return;
    if ((dns[2] & 0x80u) != 0u) return;
    uint16_t qdcount = rd16be(dns + 4u);
    if (qdcount == 0u || !mdns_matches_sum1_local(dns, len, 12u)) return;
    if (12u + 12u + 4u > len) return;
    uint16_t qtype = rd16be(dns + 12u + 12u);
    if (qtype != 1u && qtype != 255u) return;

    uint8_t resp[40];
    memset(resp, 0, sizeof(resp));
    resp[2] = 0x84u;
    wr16be(resp + 6u, 1u);
    uint32_t o = 12u;
    resp[o++] = 4u; memcpy(resp + o, "sum1", 4u);  o += 4u;
    resp[o++] = 5u; memcpy(resp + o, "local", 5u); o += 5u;
    resp[o++] = 0u;
    wr16be(resp + o, 1u); o += 2u;
    wr16be(resp + o, 0x8001u); o += 2u;
    wr32be(resp + o, 120u); o += 4u;
    wr16be(resp + o, 4u); o += 2u;
    wr32be(resp + o, ncm->local_ip); o += 4u;

    static const uint8_t mdns_mac[6] = { 0x01, 0x00, 0x5E, 0x00, 0x00, 0xFB };
    if (ncm_send_udp(ncm, mdns_mac, 0xE00000FBu, 5353u, 5353u, resp, o)) {
        ncm->mdns_replies++;
    }
}

void s1_usb_ncm_init(s1_usb_ncm_t *ncm,
                     const uint8_t dev_mac[6],
                     uint16_t http_port,
                     const s1_net_cb_t *cb,
                     s1_usb_ncm_eth_tx_fn tx_fn,
                     void *tx_ctx) {
    if (!ncm) return;
    memset(ncm, 0, sizeof(*ncm));
    if (dev_mac) memcpy(ncm->dev_mac, dev_mac, 6u);
    ncm->local_ip = S1_USB_NCM_LOCAL_IP;
    ncm->peer_ip  = S1_USB_NCM_PEER_IP;
    ncm->tx_fn    = tx_fn;
    ncm->tx_ctx   = tx_ctx;
    ncm->running  = true;
    s1_mini_tcp_init(&ncm->tcp, http_port ? http_port : 80u, ncm->local_ip, false,
                     cb, ncm_tcp_tx_cb, ncm);
}

void s1_usb_ncm_stop(s1_usb_ncm_t *ncm) {
    if (!ncm) return;
    s1_mini_tcp_stop(&ncm->tcp);
    ncm->running = false;
}

void s1_usb_ncm_rx_eth(s1_usb_ncm_t *ncm, const uint8_t *eth, uint32_t len, uint32_t now_ms) {
    if (!ncm || !ncm->running || !eth || len < 14u) return;
    ncm->rx_frames++;
    const uint8_t *src_mac = eth + 6u;
    uint16_t etype = rd16be(eth + 12u);
    const uint8_t *body = eth + 14u;
    uint32_t blen = len - 14u;

    if (etype == 0x0806u) {
        handle_arp(ncm, body, blen);
        return;
    }
    if (etype != 0x0800u || blen < 20u) return;
    if ((body[0] >> 4) != 4u) return;
    uint32_t ihl = (uint32_t)(body[0] & 0x0Fu) * 4u;
    uint32_t tot = rd16be(body + 2u);
    if (ihl < 20u || tot < ihl || tot > blen) return;
    if (ipv4_csum(body, ihl) != 0u) return;

    uint8_t  proto  = body[9];
    uint32_t src_ip = rd32be(body + 12u);
    uint32_t dst_ip = rd32be(body + 16u);
    const uint8_t *l4 = body + ihl;
    uint32_t l4_len = tot - ihl;

    if (proto == 1u && dst_ip == ncm->local_ip) {
        handle_icmp(ncm, src_mac, src_ip, l4, l4_len);
    } else if (proto == 17u && l4_len >= 8u) {
        uint16_t dport = rd16be(l4 + 2u);
        uint16_t ulen  = rd16be(l4 + 4u);
        if (ulen >= 8u && ulen <= l4_len) {
            if (dport == 67u) {
                handle_dhcp(ncm, l4 + 8u, ulen - 8u);
            } else if (dport == 5353u && (dst_ip == 0xE00000FBu || dst_ip == ncm->local_ip)) {
                handle_mdns(ncm, l4 + 8u, ulen - 8u);
            }
        }
    } else if (proto == 6u && dst_ip == ncm->local_ip) {
        s1_mini_tcp_rx(&ncm->tcp, src_ip, src_mac, l4, l4_len, now_ms);
    }
}

void s1_usb_ncm_poll(s1_usb_ncm_t *ncm, uint32_t now_ms) {
    if (!ncm || !ncm->running) return;
    s1_mini_tcp_poll(&ncm->tcp, now_ms);
}

uint16_t s1_usb_ncm_ws_tx_free(s1_usb_ncm_t *ncm, uint8_t conn_id) {
    if (!ncm || !ncm->running) return 0u;
    return s1_mini_tcp_ws_tx_free(&ncm->tcp, conn_id);
}

bool s1_usb_ncm_send_ws(s1_usb_ncm_t *ncm, uint8_t conn_id, const uint8_t *data,
                        uint16_t len, uint32_t now_ms) {
    if (!ncm || !ncm->running) return false;
    return s1_mini_tcp_send_ws(&ncm->tcp, conn_id, data, len, now_ms);
}

bool s1_usb_ncm_broadcast_bin(s1_usb_ncm_t *ncm, const uint8_t *data, uint16_t len, uint32_t now_ms) {
    if (!ncm || !ncm->running) return false;
    return s1_mini_tcp_broadcast_bin(&ncm->tcp, data, len, now_ms);
}

bool s1_usb_ncm_broadcast_bin_except(s1_usb_ncm_t *ncm, uint8_t skip_conn_id,
                                     const uint8_t *data, uint16_t len, uint32_t now_ms) {
    if (!ncm || !ncm->running) return false;
    return s1_mini_tcp_broadcast_bin_except(&ncm->tcp, skip_conn_id, data, len, now_ms);
}

uint8_t s1_usb_ncm_ws_client_count(const s1_usb_ncm_t *ncm) {
    if (!ncm || !ncm->running) return 0u;
    return s1_mini_tcp_ws_client_count(&ncm->tcp);
}

bool s1_usb_ncm_is_streaming(const s1_usb_ncm_t *ncm) {
    return ncm && ncm->running && s1_mini_tcp_is_streaming(&ncm->tcp);
}
