/* SPDX-License-Identifier: MPL-2.0
 * SUM-1 Bare-Metal M-VAVE FM-1 Wi-Fi Debug Transport (STA + SoftAP + DHCP + mDNS + UDP RPC).
 *
 * Built directly over felucca-bsp's fm1_wifi.h and the MPL-2.0 Wi-Fi protocol
 * core (wifi_crypto, wifi_sta, wifi_ap, wifi_ap_dhcp, wifi_ip). Zero OS, zero
 * Wi-Fi IRQs (100% main-loop cooperative so TIMER5's 10 kHz USB ISO scheduler
 * always preempts it).
 *
 * Credentials priority:
 *   1. Compile-time S1_WIFI_SSID / S1_WIFI_PASS (if non-empty)
 *   2. Saved FM-1 STA credentials in SPI NOR flash at 0x097000 ('FM1C')
 *   3. SoftAP fallback ("SUM1-DBG" / "SUM1DEBUG", 192.168.4.1)
 */
#ifndef S1_WIFI_FM1_H
#define S1_WIFI_FM1_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "../../debug/s1_wifi_cfg.h"
#include "../../debug/s1_rpc.h"
#include "../../net/s1_mini_tcp.h"
#include "../../ui/s1_ui.h"

#define S1_WIFI_TX_MAX        1536u
#define S1_WIFI_RX_MAX        1536u
#define S1_WA_PLAIN           8u
#define S1_WA_BEACON_MS       102u
#define S1_WA_M1_DELAY_MS     20u
#define S1_WA_HS_RETRY_MS     1000u
#define S1_WA_HS_TRIES        4u
#define S1_WA_STRAY_MS        1000u
#define S1_WA_CH              6u
#define S1_WA_IP              0xC0A80401u /* 192.168.4.1 */
#define S1_WIFI_AP_SSID       "SUM-1"
#define S1_WIFI_AP_PASS       "SUM1DEBUG"
#define S1_WIFI_MDNS_HOST     "sum1"
#define S1_WIFI_STA_TIMEOUT   25000u
#define S1_WIFI_RETRY_MS      10000u

/* Wi-Fi DMA buffers pinned to .wifi_dma right at 0x01C08000 (< FM1_WIFI_DMA_TOP 0x01C20000) */
static uint32_t g_s1_wifi_txb[(FM1_WIFI_TX_HDR + S1_WIFI_TX_MAX + 16u) / 4u]
    __attribute__((section(".wifi_dma"), aligned(4)));
static uint32_t g_s1_wifi_rxb[(S1_WIFI_RX_MAX + 16u) / 4u]
    __attribute__((section(".wifi_dma"), aligned(4)));

/* Scratch buffer for UDP RPC replies */
static uint8_t g_s1_rpc_tx[S1_RPC_MAX_REPLY];

typedef enum {
    S1W_STA_NONE = 0,
    S1W_STA_KEYGEN,
    S1W_STA_SCAN,
    S1W_STA_DEAUTH_WAIT,
    S1W_STA_HANDSHAKE,
    S1W_STA_KEY_WAIT,
    S1W_STA_DHCP,
    S1W_STA_CONNECTED,
    S1W_STA_FAILED
} s1w_sta_phase_t;

static struct {
    s1_wifi_mode_t      mode;
    bool                rf_up;
    bool                radio_up;
    bool                mac_ready;
    bool                quiet;
    uint8_t             mac[6];

    bool                ap_want;
    bool                ap_up;
    bool                sta_want;
    bool                sta_up;
    int8_t              rssi;
    uint32_t            ip;

    /* SoftAP */
    bool                ap_pmk_ready;
    bool                ap_pmk_busy;
    struct wc_pmk_job   ap_pmk_job;
    uint8_t             ap_pmk[32];
    struct wifi_ap      ap;
    struct wifi_ap      hs[WIFI_AP_CLIENTS];
    struct wifi_ap_dhcp dhcp;
    uint8_t             keyed[WIFI_AP_CLIENTS];
    uint8_t             tries[WIFI_AP_CLIENTS];
    uint32_t            t_due[WIFI_AP_CLIENTS];
    uint32_t            t_beacon;
    uint32_t            t_stray;

    /* STA */
    struct wifi_sta     sta;
    s1w_sta_phase_t     sta_phase;
    char                sta_ssid[S1_WIFI_SSID_MAX];
    char                sta_pass[S1_WIFI_PASS_MAX];
    bool                has_sta_creds;
    bool                sta_pmk_ready;
    uint8_t             sta_pmk[32];
    struct wc_pmk_job   sta_pmk_job;
    uint8_t             sta_bssid[6];
    uint8_t             sta_grp_cipher[4];
    uint16_t            sta_rsn_cap;
    uint8_t             sta_ch;
    uint8_t             sta_scan_idx;
    uint8_t             sta_scan_pass;
    bool                sta_probe2_sent;
    uint16_t            sta_probe_seq;
    uint32_t            sta_deadline;
    uint32_t            sta_t_step;
    uint32_t            sta_last_tx;
    uint32_t            sta_retry_at;
    uint16_t            sta_beacons_seen;
    bool                sta_saw_open;
    bool                sta_saw_wpa3_only;
    bool                sta_sent_m2;

    /* IP + RPC + HTTP/WS */
    struct wifi_ip      wip;
    s1_mini_tcp_server_t tcp;
    s1_net_cb_t         net_cb;
    s1_rpc_t           *rpc;

    /* Diagnostics */
    uint32_t            tx_err;
    uint32_t            mac_tx_fail;
    uint32_t            t_stat;
    uint32_t            slow_until_ms;
    uint32_t            rejoin_sta_at_ms;
    char                status[28];
} g_s1w;

static inline uint8_t *s1w_frame(void) {
    return (uint8_t *)g_s1_wifi_txb + FM1_WIFI_TX_HDR;
}

static int64_t s1w_now_us(void) {
    return (int64_t)fm1_ms * 1000LL;
}

static void s1w_rand(uint8_t *out, uint8_t n) {
    for (uint8_t i = 0; i < n; i++) {
        uint32_t r = fm1_ble_rng32() ^ (fm1_ticks() * 2654435761u) ^ ((uint32_t)i << 8);
        out[i] = (uint8_t)(r ^ (r >> 16));
    }
}

static void s1w_init_mac(void) {
    if (g_s1w.mac_ready) return;
    uint8_t vm[10];
    int have_vm = g_flash_ok && (fl_read(0x0E9000u, vm, sizeof(vm)) == 0);
    if (!wifi_sta_get_mac(have_vm ? vm : NULL, g_s1w.mac)) {
        g_s1w.mac[0] = 0x02u; g_s1w.mac[1] = 0x53u; g_s1w.mac[2] = 0x55u;
        g_s1w.mac[3] = 0x4Du; g_s1w.mac[4] = 0x31u; g_s1w.mac[5] = 0x01u;
    }
    g_s1w.mac_ready = true;
}

static bool s1w_bring_radio_up(void) {
    if (g_s1w.radio_up) return true;
    s1w_init_mac();
    if (!g_s1w.rf_up) {
        static const uint8_t k_x106[2] = { 0x0Bu, 0x0Bu };
        static const uint8_t k_x107[7] = { 1u, 7u, 4u, 7u, 11u, 1u, 7u };
        static const uint8_t k_x108[1] = { 0u };
        static const uint8_t k_x187[1] = { 0u };
        fm1_wdt_feed();
        fm1_rf_cal_on = 1u;
        fm1_ble_rf_init(k_x106, k_x107, k_x108, k_x187);
        fm1_wdt_feed();
        g_s1w.rf_up = true;
    }
    fm1_wifi_up(fm1_wlc_hi, fm1_wlc_c, FM1_WLC_N);
    fm1_wifi_fallback_sdk();
    fm1_wifi_mac_wr(0x1004u, fm1_wifi_mac_rd(0x1004u) | 0x0Cu);
    for (uint32_t i = 0; i < 16u; i++) {
        if (fm1_wifi_rx(g_s1_wifi_rxb, S1_WIFI_RX_MAX) <= 0) break;
    }
    fm1_wdt_feed();
    g_s1w.radio_up = (fm1_wifi_is_up() != 0);
    return g_s1w.radio_up;
}

static void s1w_radio_gate_off(void) {
    if (g_s1w.radio_up) {
        fm1_wifi_mac_wr(0x1004u, fm1_wifi_mac_rd(0x1004u) & ~0x0Cu);
        fm1_wifi_wr(FM1_WL_EN, fm1_wifi_rd(FM1_WL_EN) & ~FM1_WL_EN_WIFI);
        g_s1w.radio_up = false;
    }
}

/* ---- MAC key-table helpers ---- */
static void s1w_key_clear(uint32_t w) {
    fm1_wifi_mac_wr(FM1_WIFI_WCID_ATTR(w), 0u);
    fm1_wifi_mac_wr(FM1_WIFI_IVEIV(w), 0u);
    fm1_wifi_mac_wr(FM1_WIFI_IVEIV(w) + 4u, 0u);
    fm1_wifi_key_wr(FM1_WIFI_PKEY(w), NULL);
    fm1_wifi_mac_wr(FM1_WIFI_WCID_ADDR(w), 0u);
    fm1_wifi_mac_wr(FM1_WIFI_WCID_ADDR(w) + 4u, 0u);
}

static void s1w_key_install(uint32_t w, const uint8_t mac[6], const uint8_t tk[16]) {
    fm1_wifi_addr_wr(FM1_WIFI_WCID_ADDR(w), mac, 0u);
    fm1_wifi_key_wr(FM1_WIFI_PKEY(w), tk);
    fm1_wifi_mac_wr(FM1_WIFI_WCID_ATTR(w), (FM1_WIFI_CIPHER_CCMP << 1) | 1u);
    fm1_wifi_mac_wr(FM1_WIFI_IVEIV(w), 0x20000001u);
    fm1_wifi_mac_wr(FM1_WIFI_IVEIV(w) + 4u, 0u);
}

static void s1w_group_install(void) {
    uint32_t id = g_s1w.ap.gtk_id & 3u;
    fm1_wifi_key_wr(FM1_WIFI_SKEY(id), g_s1w.ap.gtk);
    fm1_wifi_mac_wr(FM1_WIFI_SKEY_MODE, FM1_WIFI_CIPHER_CCMP << (id * 4u));
}

static int s1w_ap_slot_of(const uint8_t mac[6]) {
    const struct wifi_ap_client *cl = wifi_ap_find_client(&g_s1w.ap, mac);
    return cl ? (int)(cl - g_s1w.ap.clients) : -1;
}

static bool s1w_tx_raw(uint32_t len, uint32_t wcid, uint32_t ack, uint32_t rate) {
    if (len == 0u || len > S1_WIFI_TX_MAX) return false;
    fm1_wifi_tx_prepare_rate(g_s1_wifi_txb, len, wcid, ack, rate);
    if (fm1_wifi_tx(g_s1_wifi_txb) != 0) {
        g_s1w.tx_err++;
        return false;
    }
    return true;
}

static bool s1w_send_frame(uint32_t len) {
    uint8_t *f = s1w_frame();
    if (len == 0u || len > S1_WIFI_TX_MAX) return false;

    if (g_s1w.ap_up) {
        if (!(f[0] == 0x08u && (f[1] & 0x40u))) {
            return s1w_tx_raw(len, S1_WA_PLAIN, (f[4] & 1u) ? 0u : 1u, FM1_WIFI_RATE_CCK1);
        }
        if (f[4] & 1u) {
            bool ok = false;
            for (uint32_t i = 0; i < WIFI_AP_CLIENTS; i++) {
                if (!g_s1w.keyed[i]) continue;
                memcpy(f + 4, g_s1w.ap.clients[i].mac, 6u);
                if (s1w_tx_raw(len, i + 1u, 1u, FM1_WIFI_RATE_CCK1)) ok = true;
            }
            return ok;
        }
        int s = s1w_ap_slot_of(f + 4);
        if (s >= 0 && g_s1w.keyed[s]) {
            uint32_t rate = (g_s1w.slow_until_ms && (int32_t)(fm1_ms - g_s1w.slow_until_ms) < 0)
                                ? FM1_WIFI_RATE_CCK1 : FM1_WIFI_RATE_CCK2;
            return s1w_tx_raw(len, (uint32_t)s + 1u, 1u, rate);
        }
        return false;
    }

    if (g_s1w.sta_up || g_s1w.sta_phase == S1W_STA_DHCP) {
        bool prot = (f[0] == 0x08u && (f[1] & 0x40u));
        uint32_t wcid = prot ? 1u : S1_WA_PLAIN;
        uint32_t rate = (prot && !(g_s1w.slow_until_ms && (int32_t)(fm1_ms - g_s1w.slow_until_ms) < 0))
                            ? FM1_WIFI_RATE_CCK2 : FM1_WIFI_RATE_CCK1;
        return s1w_tx_raw(len, wcid, 1u, rate);
    }
    return false;
}

/* ---- mini_tcp TX/RX callbacks ---- */
static bool s1w_tcp_tx_cb(void *ctx, uint32_t dst_ip, const uint8_t dst_mac[6],
                          const uint8_t *tcp_seg, uint32_t tcp_len) {
    (void)ctx;
    uint32_t flen = wifi_ip_send_tcp(&g_s1w.wip, dst_ip, dst_mac, tcp_seg, tcp_len, s1w_frame());
    if (flen == 0u) return false;
    return s1w_send_frame(flen);
}

static void s1w_on_tcp_rx(void *ctx, int64_t now_us, uint32_t src_ip, const uint8_t src_mac[6],
                          const uint8_t *tcp, uint32_t tcp_len) {
    (void)ctx; (void)now_us;
    if (g_s1w.tcp.running) {
        s1_mini_tcp_rx(&g_s1w.tcp, src_ip, src_mac, tcp, tcp_len, fm1_ms);
    }
}

/* ---- UDP RX callback: RPC port 5891 + Captive DNS 53 + mDNS port 5353 ---- */
static void s1w_on_udp_rx(void *ctx, int64_t now_us, uint32_t src_ip, uint16_t src_port,
                          uint32_t dst_ip, uint16_t dst_port, const uint8_t *p, uint32_t n) {
    (void)ctx; (void)now_us; (void)dst_ip;
    if (dst_port == S1_DBG_UDP_PORT && g_s1w.rpc) {
        size_t rlen = s1_rpc_handle(g_s1w.rpc, p, n, g_s1_rpc_tx, sizeof(g_s1_rpc_tx));
        if (rlen > 0u) {
            uint32_t flen = wifi_ip_send_udp(&g_s1w.wip, S1_DBG_UDP_PORT, src_ip, src_port,
                                             g_s1_rpc_tx, (uint32_t)rlen, s1w_frame());
            if (flen > 0u) s1w_send_frame(flen);
        }
    } else if (dst_port == 53u && g_s1w.ap_up && n >= 17u && g_s1w.wip.ip != 0u) {
        uint8_t ip4[4] = {
            (uint8_t)(g_s1w.wip.ip >> 24), (uint8_t)(g_s1w.wip.ip >> 16),
            (uint8_t)(g_s1w.wip.ip >> 8),  (uint8_t)(g_s1w.wip.ip)
        };
        uint8_t rep[256];
        size_t rlen = s1_dns_build_captive_reply(p, n, ip4, rep, sizeof(rep));
        if (rlen > 0u) {
            uint32_t flen = wifi_ip_send_udp(&g_s1w.wip, 53u, src_ip, src_port,
                                             rep, (uint32_t)rlen, s1w_frame());
            if (flen > 0u) s1w_send_frame(flen);
        }
    } else if (dst_port == 5353u && n >= 12u && (p[2] & 0x80u) == 0u && g_s1w.wip.ip != 0u) {
        uint8_t ip4[4] = {
            (uint8_t)(g_s1w.wip.ip >> 24), (uint8_t)(g_s1w.wip.ip >> 16),
            (uint8_t)(g_s1w.wip.ip >> 8),  (uint8_t)(g_s1w.wip.ip)
        };
        uint8_t rep[128];
        size_t rlen = s1_mdns_build_a_response(S1_WIFI_MDNS_HOST, ip4, rep, sizeof(rep));
        if (rlen > 0u) {
            uint32_t flen = wifi_ip_send_udp(&g_s1w.wip, 5353u, 0xE00000FBu, 5353u,
                                             rep, (uint32_t)rlen, s1w_frame());
            if (flen > 0u) s1w_send_frame(flen);
        }
    }
}

static uint32_t s1w_ap_dhcp_srv(struct wifi_ip *wip, const uint8_t *src_mac,
                                const uint8_t *msg, uint32_t n, uint8_t *tx_buf) {
    (void)src_mac;
    uint8_t rep[WIFI_AP_DHCP_MSG_MAX];
    uint32_t rl = wifi_ap_dhcp_reply(&g_s1w.dhcp, msg, n, rep);
    if (!rl) return 0u;
    uint32_t yi = ((uint32_t)rep[16] << 24) | ((uint32_t)rep[17] << 16) |
                  ((uint32_t)rep[18] << 8)  | (uint32_t)rep[19];
    if (yi) wifi_ip_arp_learn(wip, yi, rep + 28);
    return wifi_ip_reply_udp(wip, rep + 28, 0xFFFFFFFFu,
                             WIFI_IP_DHCP_PORT_SERVER, WIFI_IP_DHCP_PORT_CLIENT,
                             rep, rl, tx_buf);
}

static void s1w_attach_services(void) {
    g_s1w.wip.protect = 1u;
    g_s1w.wip.udp_rx  = s1w_on_udp_rx;
    g_s1w.wip.tcp_rx  = s1w_on_tcp_rx;
    g_s1w.wip.ctx     = NULL;
    wifi_ip_bind(&g_s1w.wip, S1_DBG_UDP_PORT);
    wifi_ip_bind(&g_s1w.wip, 5353u);
    wifi_ip_bind(&g_s1w.wip, 53u);
    wifi_ip_join(&g_s1w.wip, 0xE00000FBu);
    s1_mini_tcp_init(&g_s1w.tcp, 80u, g_s1w.wip.ip, g_s1w.ap_up,
                     &g_s1w.net_cb, s1w_tcp_tx_cb, NULL);
}

/* ---- SoftAP ---- */
static void s1w_ap_client_drop(uint32_t i) {
    g_s1w.keyed[i] = 0u;
    g_s1w.t_due[i] = 0u;
    g_s1w.tries[i] = 0u;
    s1w_key_clear(i + 1u);
}

static void s1w_ap_deauth(const uint8_t mac[6], uint16_t reason) {
    uint32_t len = wifi_ap_build_deauth(&g_s1w.ap, mac, reason, s1w_frame());
    s1w_tx_raw(len, S1_WA_PLAIN, 1u, FM1_WIFI_RATE_CCK1);
}

static void s1w_ap_send_eapol(uint32_t i, const uint8_t *eapol, uint32_t n) {
    uint32_t len = wifi_ap_encap_eapol(&g_s1w.ap, g_s1w.ap.clients[i].mac, eapol, n, s1w_frame());
    s1w_send_frame(len);
}

static void s1w_ap_start_hs(uint32_t i, const uint8_t mac[6]) {
    if (g_s1w.keyed[i]) s1w_ap_client_drop(i);
    g_s1w.hs[i] = g_s1w.ap;
    wifi_ap_start_client(&g_s1w.hs[i], mac);
    g_s1w.tries[i] = 0u;
    g_s1w.t_due[i] = fm1_ms + S1_WA_M1_DELAY_MS;
    if (!g_s1w.t_due[i]) g_s1w.t_due[i] = 1u;
}

static void s1w_ap_hs_step(uint32_t i, uint32_t now) {
    if (!g_s1w.t_due[i] || (int32_t)(now - g_s1w.t_due[i]) < 0) return;
    if (g_s1w.keyed[i] || g_s1w.ap.clients[i].state != WIFI_AP_CL_ASSOC) {
        g_s1w.t_due[i] = 0u;
        return;
    }
    if (++g_s1w.tries[i] > S1_WA_HS_TRIES) {
        s1w_ap_deauth(g_s1w.ap.clients[i].mac, 15u);
        memset(&g_s1w.ap.clients[i], 0, sizeof(g_s1w.ap.clients[i]));
        s1w_ap_client_drop(i);
        return;
    }
    uint8_t eb[WIFI_AP_FRAME_MAX];
    struct wifi_ap *h = &g_s1w.hs[i];
    uint32_t elen = (h->state == WIFI_AP_STATE_WAIT_M4 || h->state == WIFI_AP_STATE_PTK)
                        ? wifi_ap_build_m3(h, eb) : wifi_ap_build_m1(h, eb);
    s1w_ap_send_eapol(i, eb, elen);
    g_s1w.t_due[i] = now + S1_WA_HS_RETRY_MS;
}

static void s1w_ap_on_eapol(uint32_t i, const uint8_t *pkt, uint32_t n) {
    uint8_t eb[WIFI_AP_FRAME_MAX];
    struct wifi_ap *h = &g_s1w.hs[i];
    if (h->state == WIFI_AP_STATE_WAIT_M2) {
        if (wifi_ap_rx_m2(h, pkt, n) != 0) return;
        s1w_ap_send_eapol(i, eb, wifi_ap_build_m3(h, eb));
        g_s1w.tries[i] = 1u;
        g_s1w.t_due[i] = fm1_ms + S1_WA_HS_RETRY_MS;
    } else if (h->state == WIFI_AP_STATE_WAIT_M4) {
        if (wifi_ap_rx_m4(h, pkt, n) != 0) return;
        s1w_key_install(i + 1u, g_s1w.ap.clients[i].mac, h->ptk.tk);
        g_s1w.keyed[i] = 1u;
        g_s1w.t_due[i] = 0u;
    }
}

static void s1w_ap_rx(const uint8_t *f, uint32_t len, int8_t rssi, int64_t now_us) {
    if (len >= 16u && (f[0] & 0xFCu) == 0xA4u && memcmp(f + 4, g_s1w.ap.mac, 6u) == 0) {
        int s = s1w_ap_slot_of(f + 10);
        if (s >= 0 && g_s1w.keyed[s]) {
            s1_mini_tcp_poke_mac(&g_s1w.tcp, f + 10, fm1_ms);
        }
        return;
    }
    if (len < 24u) return;
    if ((f[0] & 0x0Cu) == 0u) {
        uint8_t sub = f[0] & 0xFCu;
        if (sub == 0x80u || sub == 0x50u) return;
        int s = s1w_ap_slot_of(f + 10);
        if (s >= 0 && g_s1w.keyed[s] && (sub == 0xB0u || sub == 0x00u)) {
            s1w_ap_client_drop((uint32_t)s);
        }
        uint32_t tx_len = 0u;
        int r = wifi_ap_rx_mgmt(&g_s1w.ap, f, len, (uint64_t)now_us, s1w_frame(), &tx_len);
        if (sub == 0xA0u || sub == 0xC0u) {
            if (s >= 0) s1w_ap_client_drop((uint32_t)s);
            return;
        }
        if (r != 1 || tx_len == 0u) return;
        uint8_t *txf = s1w_frame();
        bool assoc_ok = (sub == 0x00u && txf[0] == 0x10u && txf[26] == 0u && txf[27] == 0u);
        s1w_send_frame(tx_len);
        if (assoc_ok) {
            s = s1w_ap_slot_of(f + 10);
            if (s >= 0) s1w_ap_start_hs((uint32_t)s, f + 10);
        }
        return;
    }
    if ((f[0] & 0x0Cu) != 0x08u || (f[1] & 0x03u) != 0x01u ||
        memcmp(f + 4, g_s1w.ap.mac, 6u) != 0) return;
    uint32_t hl = (f[0] & 0x80u) ? 26u : 24u;
    int s = s1w_ap_slot_of(f + 10);
    if (s >= 0) g_s1w.rssi = rssi;
    uint32_t el = 0u;
    const uint8_t *e = wifi_ap_unwrap_eapol(&g_s1w.ap, f, len, &el);
    if (e) {
        if (s >= 0) s1w_ap_on_eapol((uint32_t)s, e, el);
        return;
    }
    if (s < 0) {
        if ((fm1_ms - g_s1w.t_stray) >= S1_WA_STRAY_MS && !(f[10] & 1u)) {
            g_s1w.t_stray = fm1_ms;
            s1w_ap_deauth(f + 10, 7u);
        }
        return;
    }
    if (!g_s1w.keyed[s]) return;
    if ((f[0] & 0x7Cu) == 0x48u) {
        if ((f[1] & 0x10u) == 0u) {
            s1_mini_tcp_poke_mac(&g_s1w.tcp, f + 10, fm1_ms);
        }
        return;
    }
    if (len < hl + 8u) return;
    if (memcmp(f + 16, g_s1w.ap.mac, 6u) != 0 && !(f[16] & 1u)) return;
    if (!wifi_ip_early_filter(&g_s1w.wip, f, len)) return;
    uint32_t tx_len = 0u;
    if (wifi_ip_rx_frame(&g_s1w.wip, f, len, now_us, s1w_frame(), &tx_len) == 1 && tx_len > 0u) {
        s1w_send_frame(tx_len);
    }
}

static void s1w_ap_bring_up(void) {
    static const uint8_t k_srv_ip[4] = { 192u, 168u, 4u, 1u };
    s1w_init_mac();
    wifi_sta_set_mac_regs(g_s1w.mac, g_s1w.mac, S1_WA_CH);
    wifi_sta_clear_hw_keys();
    for (uint32_t i = 1u; i <= WIFI_AP_CLIENTS; i++) s1w_key_clear(i);
    s1w_key_clear(S1_WA_PLAIN);

    wifi_ap_init(&g_s1w.ap, g_s1w.mac, g_s1w.ap_pmk, s1w_rand);
    wifi_ap_set_net(&g_s1w.ap, (const uint8_t *)S1_WIFI_AP_SSID,
                    (uint32_t)strlen(S1_WIFI_AP_SSID), S1_WA_CH);
    s1w_group_install();
    wifi_ap_dhcp_init(&g_s1w.dhcp, k_srv_ip);
    memset(g_s1w.keyed, 0, sizeof(g_s1w.keyed));
    memset(g_s1w.tries, 0, sizeof(g_s1w.tries));
    memset(g_s1w.t_due, 0, sizeof(g_s1w.t_due));

    wifi_ip_ap_init(&g_s1w.wip, g_s1w.mac, S1_WA_IP, s1w_rand);
    g_s1w.wip.udp_srv = s1w_ap_dhcp_srv;
    g_s1w.ip = S1_WA_IP;
    s1w_attach_services();
    g_s1w.t_beacon = fm1_ms;
    g_s1w.ap_up = true;
    snprintf(g_s1w.status, sizeof(g_s1w.status), "AP 192.168.4.1");
}

/* ---- STA ---- */
static void s1w_sta_fail(const char *reason) {
    if (g_s1w.radio_up) wifi_sta_clear_hw_keys();
    s1_mini_tcp_stop(&g_s1w.tcp);
    s1w_radio_gate_off();
    g_s1w.sta_up = false;
    g_s1w.sta_want = false;
    g_s1w.sta_phase = S1W_STA_FAILED;
    g_s1w.ip = 0u;
    g_s1w.sta_retry_at = fm1_ms + S1_WIFI_RETRY_MS;
    snprintf(g_s1w.status, sizeof(g_s1w.status), "ERR: %.20s", (reason && reason[0]) ? reason : "FAIL");
    if (g_s1w.rpc && g_s1w.rpc->diag) {
        s1_diag_log(g_s1w.rpc->diag, fm1_ms, "WIFI STA FAIL: %s", reason ? reason : "FAIL");
    }
}

static void s1w_sta_start(void) {
    if (!g_s1w.has_sta_creds) return;
    g_s1w.sta_deadline = 0u;
    g_s1w.sta_beacons_seen = 0u;
    g_s1w.sta_saw_open = false;
    g_s1w.sta_saw_wpa3_only = false;
    g_s1w.sta_sent_m2 = false;
    g_s1w.sta_grp_cipher[0] = 0x00u; g_s1w.sta_grp_cipher[1] = 0x0Fu;
    g_s1w.sta_grp_cipher[2] = 0xACu; g_s1w.sta_grp_cipher[3] = 0x04u;
    if (!g_s1w.sta_pmk_ready) {
        wc_pmk_begin(&g_s1w.sta_pmk_job, g_s1w.sta_pass,
                     (const uint8_t *)g_s1w.sta_ssid, (uint32_t)strlen(g_s1w.sta_ssid));
        g_s1w.sta_phase = S1W_STA_KEYGEN;
    } else {
        g_s1w.sta_phase = S1W_STA_KEYGEN; /* skips straight to scan */
    }
    g_s1w.sta_want = true;
    g_s1w.sta_up = false;
    snprintf(g_s1w.status, sizeof(g_s1w.status), "JOIN %.18s", g_s1w.sta_ssid);
}

static void s1w_send_probe_req(void) {
    static const uint8_t k_rates[10] = { 0x01u, 0x08u, 0x82u, 0x84u, 0x8Bu, 0x96u, 0x0Cu, 0x12u, 0x18u, 0x24u };
    static const uint8_t k_ext[6]    = { 0x32u, 0x04u, 0x30u, 0x48u, 0x60u, 0x6Cu };
    uint8_t *f = s1w_frame();
    uint32_t slen = (uint32_t)strlen(g_s1w.sta_ssid);
    if (slen > 32u) slen = 32u;
    uint16_t seq = g_s1w.sta_probe_seq++;
    memset(f, 0, 24u);
    f[0] = 0x40u;
    memset(f + 4, 0xFF, 6u);
    memcpy(f + 10, g_s1w.mac, 6u);
    memset(f + 16, 0xFF, 6u);
    f[22] = (uint8_t)(seq << 4);
    f[23] = (uint8_t)(seq >> 4);
    uint32_t off = 24u;
    f[off++] = 0x00u;
    f[off++] = (uint8_t)slen;
    memcpy(f + off, g_s1w.sta_ssid, slen);
    off += slen;
    memcpy(f + off, k_rates, sizeof(k_rates)); off += sizeof(k_rates);
    memcpy(f + off, k_ext, sizeof(k_ext));     off += sizeof(k_ext);
    s1w_tx_raw(off, S1_WA_PLAIN, 0u, FM1_WIFI_RATE_CCK1);
}

static bool s1w_parse_beacon_ssid(const uint8_t *f, uint32_t len, const char *want,
                                  uint32_t want_len, uint8_t bssid_out[6], uint8_t *ch_out) {
    uint8_t sub = f[0] & 0xFCu;
    if (len < 36u || (sub != 0x80u && sub != 0x50u)) return false;
    if (g_s1w.sta_beacons_seen < 0xFFFFu) g_s1w.sta_beacons_seen++;
    uint32_t pos = 36u;
    bool ssid_ok = false, rsn_ok = false, rsn_has_psk = false, rsn_parsed_akm = false;
    uint8_t ds_ch = 0u;
    uint8_t grp[4] = { 0x00u, 0x0Fu, 0xACu, 0x04u };
    uint16_t rsn_cap = 0u;
    while (pos + 2u <= len) {
        uint8_t tag = f[pos], tlen = f[pos + 1u];
        pos += 2u;
        if (pos + tlen > len) break;
        if (tag == 0u && tlen == want_len && memcmp(f + pos, want, want_len) == 0) {
            ssid_ok = true;
        } else if (tag == 3u && tlen == 1u) {
            ds_ch = f[pos];
        } else if (tag == 48u && tlen >= 10u) {
            rsn_ok = true;
            const uint8_t *r = f + pos;
            memcpy(grp, r + 2u, 4u);
            uint16_t pc = (uint16_t)r[6] | ((uint16_t)r[7] << 8);
            uint32_t aoff = 8u + (uint32_t)pc * 4u;
            if (aoff + 2u <= tlen) {
                uint16_t ac = (uint16_t)r[aoff] | ((uint16_t)r[aoff + 1u] << 8);
                aoff += 2u;
                if (ac > 0u && aoff + (uint32_t)ac * 4u <= tlen) {
                    rsn_parsed_akm = true;
                    for (uint16_t ai = 0; ai < ac; ai++) {
                        const uint8_t *s = r + aoff + (uint32_t)ai * 4u;
                        if (s[0] == 0x00u && s[1] == 0x0Fu && s[2] == 0xACu && s[3] == 0x02u) {
                            rsn_has_psk = true;
                        }
                    }
                    uint32_t coff = aoff + (uint32_t)ac * 4u;
                    if (coff + 2u <= tlen) {
                        rsn_cap = (uint16_t)r[coff] | ((uint16_t)r[coff + 1u] << 8);
                    }
                }
            }
        }
        pos += tlen;
    }
    if (!ssid_ok) return false;
    memcpy(g_s1w.sta_grp_cipher, grp, 4u);
    g_s1w.sta_rsn_cap = rsn_cap;
    if (!rsn_ok) { g_s1w.sta_saw_open = true; return false; }
    if (rsn_parsed_akm && !rsn_has_psk) { g_s1w.sta_saw_wpa3_only = true; return false; }
    memcpy(bssid_out, f + 16, 6u);
    *ch_out = ds_ch;
    return true;
}

static void s1w_sta_rx(const uint8_t *f, uint32_t len, int8_t rssi, int64_t now_us) {
    if (len < 24u) return;
    if ((f[0] & 0x0Cu) == 0u) {
        uint8_t sub = f[0] & 0xFCu;
        if ((sub == 0xC0u || sub == 0xA0u) &&
            memcmp(f + 4, g_s1w.mac, 6u) == 0 &&
            memcmp(f + 10, g_s1w.sta.bssid, 6u) == 0) {
            s1w_sta_fail("DEAUTH");
        }
        return;
    }
    if ((f[0] & 0x0Cu) != 0x08u || (f[1] & 0x03u) != 0x02u) return;
    if (memcmp(f + 10, g_s1w.sta.bssid, 6u) != 0) return;
    g_s1w.rssi = rssi;
    uint32_t hl = (f[0] & 0x80u) ? 26u : 24u;
    if (len < hl + 8u) return;
    if (!wifi_ip_early_filter(&g_s1w.wip, f, len)) return;
    uint32_t tx_len = 0u;
    if (f[hl + 6u] == 0x88u && f[hl + 7u] == 0x8Eu) {
        if (wifi_sta_rx_frame(&g_s1w.sta, f, len, s1w_frame(), &tx_len) == 1 && tx_len > 0u) {
            s1w_send_frame(tx_len);
        }
        return;
    }
    if (wifi_ip_rx_frame(&g_s1w.wip, f, len, now_us, s1w_frame(), &tx_len) == 1 && tx_len > 0u) {
        s1w_send_frame(tx_len);
    }
}

static void s1w_drain_rx(uint32_t max_frames) {
    for (uint32_t i = 0; i < max_frames; i++) {
        int32_t n = fm1_wifi_rx(g_s1_wifi_rxb, S1_WIFI_RX_MAX);
        if (n <= 0) break;
        const uint8_t *fr = (const uint8_t *)g_s1_wifi_rxb + 4u;
        uint32_t mpdu = fm1_wifi_rx_mpdu_len(fr);
        if (mpdu + FM1_WIFI_RXWI <= (uint32_t)n) {
            int8_t rssi = (int8_t)fm1_wifi_rx_rssi(fr);
            if (g_s1w.ap_up) s1w_ap_rx(fr + FM1_WIFI_RXWI, mpdu, rssi, s1w_now_us());
            else if (g_s1w.sta_up || g_s1w.sta_phase == S1W_STA_DHCP) {
                s1w_sta_rx(fr + FM1_WIFI_RXWI, mpdu, rssi, s1w_now_us());
                if (g_s1w.sta_phase == S1W_STA_FAILED) break;
            }
        }
    }
}

static const uint8_t k_s1w_scan_order[13] = {
    1u, 6u, 11u, 2u, 3u, 4u, 5u, 7u, 8u, 9u, 10u, 12u, 13u
};

static void s1w_sta_poll_connect(uint32_t now) {
    if (g_s1w.sta_deadline == 0u) {
        s1w_init_mac();
        g_s1w.sta_deadline = now + S1_WIFI_STA_TIMEOUT;
        if (!g_s1w.sta_deadline) g_s1w.sta_deadline = 1u;
    }
    if ((int32_t)(now - g_s1w.sta_deadline) >= 0) {
        s1w_sta_fail("TIMEOUT");
        return;
    }

    if (g_s1w.sta_phase == S1W_STA_KEYGEN) {
        if (!g_s1w.sta_pmk_ready) {
            snprintf(g_s1w.status, sizeof(g_s1w.status), "KEYGEN...");
            if (!wc_pmk_step(&g_s1w.sta_pmk_job, 256u, g_s1w.sta_pmk)) return;
            g_s1w.sta_pmk_ready = true;
        }
        fm1_wifi_mac_wr(FM1_WIFI_RX_FILTER, FM1_WIFI_RX_FILTER_ALL);
        g_s1w.sta_scan_idx = 0u;
        g_s1w.sta_scan_pass = 0u;
        g_s1w.sta_probe2_sent = false;
        uint8_t ch = k_s1w_scan_order[0];
        fm1_wifi_set_channel(ch);
        s1w_send_probe_req();
        g_s1w.sta_t_step = now + 260u;
        g_s1w.sta_phase = S1W_STA_SCAN;
        snprintf(g_s1w.status, sizeof(g_s1w.status), "SCAN CH %u...", (unsigned)ch);
        return;
    }

    if (g_s1w.sta_phase == S1W_STA_SCAN) {
        uint8_t cur_ch = k_s1w_scan_order[g_s1w.sta_scan_idx];
        if (!g_s1w.sta_probe2_sent && (int32_t)(now - (g_s1w.sta_t_step - 130u)) >= 0) {
            g_s1w.sta_probe2_sent = true;
            s1w_send_probe_req();
        }
        uint32_t slen = (uint32_t)strlen(g_s1w.sta_ssid);
        for (uint32_t i = 0; i < 32u; i++) {
            int32_t n = fm1_wifi_rx(g_s1_wifi_rxb, S1_WIFI_RX_MAX);
            if (n <= 0) break;
            const uint8_t *fr = (const uint8_t *)g_s1_wifi_rxb + 4u;
            uint32_t mpdu = fm1_wifi_rx_mpdu_len(fr);
            if (mpdu + FM1_WIFI_RXWI <= (uint32_t)n) {
                uint8_t ds_ch = 0u;
                if (s1w_parse_beacon_ssid(fr + FM1_WIFI_RXWI, mpdu, g_s1w.sta_ssid, slen,
                                          g_s1w.sta_bssid, &ds_ch)) {
                    if (g_s1w.sta_rsn_cap & 0x0040u) { s1w_sta_fail("PMF REQ"); return; }
                    g_s1w.sta_ch = (ds_ch >= 1u && ds_ch <= 13u) ? ds_ch : cur_ch;
                    wifi_sta_clear_hw_keys();
                    s1w_key_clear(S1_WA_PLAIN);
                    (void)fm1_wifi_mac_rd(0x170Cu);
                    wifi_sta_set_mac_regs(g_s1w.mac, g_s1w.sta_bssid, g_s1w.sta_ch);
                    wifi_sta_init(&g_s1w.sta, g_s1w.mac, s1w_rand);
                    memcpy(g_s1w.sta.group_cipher, g_s1w.sta_grp_cipher, 4u);
                    wifi_sta_set_pmk(&g_s1w.sta, g_s1w.sta_pmk, (const uint8_t *)g_s1w.sta_ssid, slen);
                    wifi_sta_set_ap(&g_s1w.sta, g_s1w.sta_bssid);
                    g_s1w.sta.state = WIFI_STA_STATE_AUTH;
                    s1w_tx_raw(wifi_sta_build_deauth(&g_s1w.sta, s1w_frame()),
                               S1_WA_PLAIN, 1u, FM1_WIFI_RATE_CCK1);
                    g_s1w.sta_t_step = now + 60u;
                    g_s1w.sta_last_tx = 0u;
                    g_s1w.sta_phase = S1W_STA_DEAUTH_WAIT;
                    snprintf(g_s1w.status, sizeof(g_s1w.status), "AUTH CH%u...", (unsigned)g_s1w.sta_ch);
                    return;
                }
            }
        }
        if ((int32_t)(now - g_s1w.sta_t_step) >= 0) {
            g_s1w.sta_scan_idx++;
            if (g_s1w.sta_scan_idx >= 13u) {
                if (g_s1w.sta_scan_pass == 0u && !g_s1w.sta_saw_wpa3_only && !g_s1w.sta_saw_open) {
                    g_s1w.sta_scan_pass = 1u;
                    g_s1w.sta_scan_idx = 0u;
                } else {
                    if (g_s1w.sta_saw_wpa3_only)      s1w_sta_fail("WPA3 ONLY");
                    else if (g_s1w.sta_saw_open)      s1w_sta_fail("OPEN AP");
                    else if (g_s1w.sta_beacons_seen == 0u) s1w_sta_fail("NO 2.4G");
                    else                              s1w_sta_fail("NOT FOUND");
                    return;
                }
            }
            uint8_t next_ch = k_s1w_scan_order[g_s1w.sta_scan_idx];
            g_s1w.sta_probe2_sent = false;
            fm1_wifi_set_channel(next_ch);
            s1w_send_probe_req();
            g_s1w.sta_t_step = now + 260u;
            snprintf(g_s1w.status, sizeof(g_s1w.status), "SCAN CH %u...", (unsigned)next_ch);
        }
        return;
    }

    if (g_s1w.sta_phase == S1W_STA_DEAUTH_WAIT) {
        if ((int32_t)(now - g_s1w.sta_t_step) >= 0) {
            g_s1w.sta_phase = S1W_STA_HANDSHAKE;
            g_s1w.sta_last_tx = 0u;
        }
        return;
    }

    if (g_s1w.sta_phase == S1W_STA_HANDSHAKE) {
        if (g_s1w.sta_last_tx == 0u || (now - g_s1w.sta_last_tx) >= 350u) {
            if (g_s1w.sta.state == WIFI_STA_STATE_IDLE || g_s1w.sta.state == WIFI_STA_STATE_AUTH) {
                g_s1w.sta.state = WIFI_STA_STATE_AUTH;
                s1w_tx_raw(wifi_sta_build_auth(&g_s1w.sta, s1w_frame()),
                           S1_WA_PLAIN, 1u, FM1_WIFI_RATE_CCK1);
                g_s1w.sta_last_tx = now;
            } else if (g_s1w.sta.state == WIFI_STA_STATE_ASSOC) {
                s1w_tx_raw(wifi_sta_build_assoc_req(&g_s1w.sta, s1w_frame()),
                           S1_WA_PLAIN, 1u, FM1_WIFI_RATE_CCK1);
                g_s1w.sta_last_tx = now;
            }
        }
        for (uint32_t i = 0; i < 24u; i++) {
            int32_t n = fm1_wifi_rx(g_s1_wifi_rxb, S1_WIFI_RX_MAX);
            if (n <= 0) break;
            const uint8_t *fr = (const uint8_t *)g_s1_wifi_rxb + 4u;
            uint32_t mpdu = fm1_wifi_rx_mpdu_len(fr);
            if (mpdu + FM1_WIFI_RXWI > (uint32_t)n) continue;
            const uint8_t *f = fr + FM1_WIFI_RXWI;
            uint32_t tx_len = 0u;
            int rc = wifi_sta_rx_frame(&g_s1w.sta, f, mpdu, s1w_frame(), &tx_len);
            if (rc == 1 && tx_len > 0u) {
                s1w_tx_raw(tx_len, S1_WA_PLAIN, 1u, FM1_WIFI_RATE_CCK1);
                g_s1w.sta_last_tx = now;
                if (g_s1w.sta.state == WIFI_STA_STATE_WAIT_M3) {
                    g_s1w.sta_sent_m2 = true;
                    snprintf(g_s1w.status, sizeof(g_s1w.status), "4WAY M2/M3...");
                }
            } else if (rc == 0 && g_s1w.sta.state == WIFI_STA_STATE_ASSOC) {
                s1w_tx_raw(wifi_sta_build_assoc_req(&g_s1w.sta, s1w_frame()),
                           S1_WA_PLAIN, 1u, FM1_WIFI_RATE_CCK1);
                g_s1w.sta_last_tx = now;
                snprintf(g_s1w.status, sizeof(g_s1w.status), "ASSOC CH%u...", (unsigned)g_s1w.sta_ch);
            }
            if (g_s1w.sta.state == WIFI_STA_STATE_CONNECTED) {
                wifi_sta_install_hw_keys(&g_s1w.sta);
                fm1_wifi_mac_wr(FM1_WIFI_RX_FILTER, FM1_WIFI_RX_FILTER_STA);
                g_s1w.sta_t_step = now + 200u;
                g_s1w.sta_phase = S1W_STA_KEY_WAIT;
                snprintf(g_s1w.status, sizeof(g_s1w.status), "DHCP CH%u...", (unsigned)g_s1w.sta_ch);
                return;
            }
            if (g_s1w.sta.state == WIFI_STA_STATE_FAILED) {
                s1w_sta_fail("BAD PASS");
                return;
            }
        }
        return;
    }

    if (g_s1w.sta_phase == S1W_STA_KEY_WAIT) {
        if ((int32_t)(now - g_s1w.sta_t_step) >= 0) {
            wifi_ip_init(&g_s1w.wip, g_s1w.mac, g_s1w.sta_bssid, s1w_rand);
            g_s1w.wip.protect = 1u;
            g_s1w.sta_phase = S1W_STA_DHCP;
            uint32_t dlen = wifi_ip_dhcp_start(&g_s1w.wip, s1w_frame());
            if (dlen > 0u) s1w_send_frame(dlen);
            g_s1w.wip.dhcp_t0 = s1w_now_us();
        }
        return;
    }

    if (g_s1w.sta_phase == S1W_STA_DHCP) {
        s1w_drain_rx(16u);
        if (g_s1w.sta_phase != S1W_STA_DHCP) return;
        uint32_t plen = wifi_ip_poll(&g_s1w.wip, s1w_now_us(), s1w_frame());
        if (plen > 0u) s1w_send_frame(plen);
        if (g_s1w.wip.dhcp_state == WIFI_IP_DHCP_BOUND && g_s1w.wip.ip != 0u) {
            g_s1w.ip = g_s1w.wip.ip;
            g_s1w.sta_up = true;
            g_s1w.sta_phase = S1W_STA_CONNECTED;
            s1w_attach_services();
            snprintf(g_s1w.status, sizeof(g_s1w.status), "%u.%u.%u.%u",
                     (unsigned)((g_s1w.ip >> 24) & 0xFFu), (unsigned)((g_s1w.ip >> 16) & 0xFFu),
                     (unsigned)((g_s1w.ip >> 8) & 0xFFu), (unsigned)(g_s1w.ip & 0xFFu));
            if (g_s1w.rpc && g_s1w.rpc->diag) {
                s1_diag_log(g_s1w.rpc->diag, now, "WIFI STA UP %s CH%u",
                            g_s1w.status, (unsigned)g_s1w.sta_ch);
            }
        }
    }
}

/* ---- Public API ---- */
static void s1_wifi_init(s1_rpc_t *rpc, const s1_net_cb_t *net_cb) {
    memset(&g_s1w, 0, sizeof(g_s1w));
    g_s1w.rpc = rpc;
    if (net_cb) g_s1w.net_cb = *net_cb;
    snprintf(g_s1w.status, sizeof(g_s1w.status), "BOOT WAIT");

    /* 1. Optional compile-time override */
#ifdef S1_WIFI_SSID
    if (S1_WIFI_SSID[0] != '\0') {
        snprintf(g_s1w.sta_ssid, sizeof(g_s1w.sta_ssid), "%s", S1_WIFI_SSID);
#ifdef S1_WIFI_PASS
        snprintf(g_s1w.sta_pass, sizeof(g_s1w.sta_pass), "%s", S1_WIFI_PASS);
#endif
        g_s1w.has_sta_creds = true;
    }
#endif

    /* 2. Read saved FM-1 STA credentials from flash 0x097000 ('FM1C') */
    if (!g_s1w.has_sta_creds && g_flash_ok) {
        uint8_t raw[S1_WIFI_CFG_HDR_BYTES];
        s1_wifi_creds_t creds;
        if (fl_read(S1_WIFI_CFG_FLASH_OFF, raw, sizeof(raw)) == 0 &&
            s1_parse_wifi_cfg(raw, sizeof(raw), &creds)) {
            snprintf(g_s1w.sta_ssid, sizeof(g_s1w.sta_ssid), "%s", creds.ssid);
            snprintf(g_s1w.sta_pass, sizeof(g_s1w.sta_pass), "%s", creds.pass);
            g_s1w.has_sta_creds = true;
        }
    }

    if (g_s1w.has_sta_creds) {
        g_s1w.mode = S1_WIFI_STA;
        s1w_sta_start();
    } else {
        g_s1w.mode = S1_WIFI_SOFTAP;
        g_s1w.ap_want = true;
        snprintf(g_s1w.status, sizeof(g_s1w.status), "AP STARTING");
    }
}

static void s1_wifi_set_mode(s1_wifi_mode_t m) {
    if (g_s1w.mode == m) return;
    /* Tear down current AP / STA cleanly */
    if (g_s1w.radio_up) wifi_sta_clear_hw_keys();
    s1_mini_tcp_stop(&g_s1w.tcp);
    g_s1w.ap_want      = false;
    g_s1w.ap_up        = false;
    g_s1w.sta_want     = false;
    g_s1w.sta_up       = false;
    g_s1w.sta_phase    = S1W_STA_NONE;
    g_s1w.sta_retry_at = 0u;
    g_s1w.ip           = 0u;
    g_s1w.mode         = m;

    if (m == S1_WIFI_OFF) {
        s1w_radio_gate_off();
        snprintf(g_s1w.status, sizeof(g_s1w.status), "OFF");
    } else if (m == S1_WIFI_SOFTAP) {
        g_s1w.ap_want = true;
        snprintf(g_s1w.status, sizeof(g_s1w.status), "AP STARTING");
    } else {
        if (g_s1w.has_sta_creds) {
            s1w_sta_start();
        } else {
            s1w_radio_gate_off();
            g_s1w.sta_phase = S1W_STA_FAILED;
            snprintf(g_s1w.status, sizeof(g_s1w.status), "ERR: NO STA CREDS");
        }
    }
}

static s1_wifi_mode_t s1_wifi_get_mode(void) { return g_s1w.mode; }

static s1_wifi_link_t s1_wifi_get_link(void) {
    if (g_s1w.mode == S1_WIFI_OFF) return S1_WST_OFF;
    if (g_s1w.mode == S1_WIFI_SOFTAP) return g_s1w.ap_up ? S1_WST_AP_ACTIVE : S1_WST_JOINING;
    if (g_s1w.sta_up || g_s1w.sta_phase == S1W_STA_CONNECTED) return S1_WST_CONNECTED;
    if (g_s1w.sta_phase == S1W_STA_FAILED) return S1_WST_FAILED;
    return S1_WST_JOINING;
}

static uint8_t s1_wifi_client_count(void) {
    uint8_t n = 0u;
    for (uint32_t i = 0; i < WIFI_AP_CLIENTS; i++) {
        if (g_s1w.keyed[i]) n++;
    }
    return n;
}

static void s1_wifi_set_quiet(bool quiet) {
    if (g_s1w.quiet == quiet) return;
    g_s1w.quiet = quiet;
    if (!g_s1w.radio_up) return;
    if (quiet) {
        /* Pause wl30 MAC TX/RX completely so zero RF/DMA activity occurs during capture */
        fm1_wifi_mac_wr(0x1004u, fm1_wifi_mac_rd(0x1004u) & ~0x0Cu);
    } else {
        fm1_wifi_mac_wr(0x1004u, fm1_wifi_mac_rd(0x1004u) | 0x0Cu);
        for (uint32_t i = 0; i < 16u; i++) {
            if (fm1_wifi_rx(g_s1_wifi_rxb, S1_WIFI_RX_MAX) <= 0) break;
        }
    }
}

static void s1_wifi_poll(void) {
    if (g_s1w.quiet) return;
    if (!g_boots_ok) return; /* Wait until 2-boot guard clears at t > 2 s */

    uint32_t now = fm1_ms;

    if (g_s1w.rejoin_sta_at_ms && (int32_t)(now - g_s1w.rejoin_sta_at_ms) >= 0) {
        g_s1w.rejoin_sta_at_ms = 0u;
        if (g_s1w.radio_up) wifi_sta_clear_hw_keys();
        s1_mini_tcp_stop(&g_s1w.tcp);
        g_s1w.ap_want      = false;
        g_s1w.ap_up        = false;
        g_s1w.sta_want     = false;
        g_s1w.sta_up       = false;
        g_s1w.sta_phase    = S1W_STA_NONE;
        g_s1w.sta_retry_at = 0u;
        g_s1w.ip           = 0u;
        g_s1w.mode         = S1_WIFI_STA;
        s1w_sta_start();
    }

    /* Retry STA periodically if it dropped or failed */
    if (g_s1w.mode == S1_WIFI_STA && g_s1w.has_sta_creds && g_s1w.sta_phase == S1W_STA_FAILED &&
        g_s1w.sta_retry_at && (int32_t)(now - g_s1w.sta_retry_at) >= 0) {
        g_s1w.sta_retry_at = 0u;
        s1w_sta_start();
    }

    if ((g_s1w.ap_want || g_s1w.sta_want) && !g_s1w.radio_up) {
        if (!s1w_bring_radio_up()) {
            if (g_s1w.sta_want) s1w_sta_fail("RADIO FAIL");
            return;
        }
    }

    if (g_s1w.ap_want && !g_s1w.ap_up && g_s1w.radio_up) {
        if (!g_s1w.ap_pmk_ready) {
            if (!g_s1w.ap_pmk_busy) {
                wc_pmk_begin(&g_s1w.ap_pmk_job, S1_WIFI_AP_PASS,
                             (const uint8_t *)S1_WIFI_AP_SSID,
                             (uint32_t)strlen(S1_WIFI_AP_SSID));
                g_s1w.ap_pmk_busy = true;
            }
            if (wc_pmk_step(&g_s1w.ap_pmk_job, 256u, g_s1w.ap_pmk)) {
                g_s1w.ap_pmk_busy = false;
                g_s1w.ap_pmk_ready = true;
            }
            return;
        }
        s1w_ap_bring_up();
    }

    if (g_s1w.sta_want && !g_s1w.sta_up && g_s1w.radio_up) {
        s1w_sta_poll_connect(now);
        return;
    }

    if (g_s1w.ap_up || g_s1w.sta_up) {
        if ((now - g_s1w.t_stat) >= 1000u) {
            g_s1w.t_stat = now;
            uint32_t fails = fm1_wifi_mac_rd(0x170Cu) & 0xFFFFu;
            g_s1w.mac_tx_fail += fails;
            if (fails >= 3u) {
                g_s1w.slow_until_ms = now + 10000u;
                if (!g_s1w.slow_until_ms) g_s1w.slow_until_ms = 1u;
            }
        }
    }

    if (g_s1w.ap_up) {
        s1w_drain_rx(32u);
        uint32_t tnow = fm1_ms;
        if ((int32_t)(tnow - g_s1w.t_beacon) >= (int32_t)S1_WA_BEACON_MS) {
            g_s1w.t_beacon = tnow;
            uint32_t blen = wifi_ap_build_beacon(&g_s1w.ap, (uint64_t)s1w_now_us(), s1w_frame());
            s1w_tx_raw(blen, S1_WA_PLAIN, 0u, FM1_WIFI_RATE_CCK1);
        }
        for (uint32_t i = 0; i < WIFI_AP_CLIENTS; i++) s1w_ap_hs_step(i, tnow);
        s1_mini_tcp_poll(&g_s1w.tcp, fm1_ms);
    } else if (g_s1w.sta_up) {
        s1w_drain_rx(32u);
        if (!g_s1w.sta_up) return;
        uint32_t tx_len = wifi_ip_poll(&g_s1w.wip, s1w_now_us(), s1w_frame());
        if (tx_len > 0u) s1w_send_frame(tx_len);
        s1_mini_tcp_poll(&g_s1w.tcp, fm1_ms);
    }
}

static const char *s1_wifi_status_str(void) {
    if (g_s1w.quiet) return "QUIET (CAP)";
    return g_s1w.status;
}

static bool s1_wifi_provision(const char *ssid, const char *pass) {
    if (!ssid || ssid[0] == '\0') return false;
    if (g_flash_ok) {
        uint8_t buf[256];
        memset(buf, 0, sizeof(buf));
        if (!s1_pack_wifi_cfg(ssid, pass, buf)) return false;
        uint32_t took = 0u;
        bool was_run = s1h_bus_lock();
        memset(g_alnk_buf, 0, sizeof(g_alnk_buf));
        __asm__ volatile("csync" ::: "memory");
        fm1_wdt_feed();
        int rc = fl_erase4k(S1_WIFI_CFG_FLASH_OFF, &took);
        if (rc == 0) {
            rc = fl_write(S1_WIFI_CFG_FLASH_OFF, buf, sizeof(buf));
        }
        fm1_wdt_feed();
        s1h_bus_unlock(was_run);
        if (rc != 0) return false;
    }

    snprintf(g_s1w.sta_ssid, sizeof(g_s1w.sta_ssid), "%s", ssid);
    snprintf(g_s1w.sta_pass, sizeof(g_s1w.sta_pass), "%s", pass ? pass : "");
    g_s1w.has_sta_creds    = true;
    g_s1w.sta_pmk_ready    = false;
    g_s1w.rejoin_sta_at_ms = fm1_ms + 150u;
    if (!g_s1w.rejoin_sta_at_ms) g_s1w.rejoin_sta_at_ms = 1u;
    return true;
}

#endif /* S1_WIFI_FM1_H */
