/* SPDX-License-Identifier: MPL-2.0
 * SUM-1 Minimal Zero-Copy TCP + HTTP/1.1 + RFC 6455 WebSocket Server
 *
 * Adapted from VizardFM's mini_tcp for SUM-1 BBS self-hosting over bare-metal
 * wifi_ip (Wi-Fi SoftAP/STA) and s1_usb_ncm (USB CDC-NCM).
 */
#ifndef S1_MINI_TCP_H
#define S1_MINI_TCP_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define S1_MINI_TCP_MAX_CONNS   4u
#define S1_MINI_TCP_MSS         504u
#define S1_MINI_TCP_RX_CAP      1536u
#define S1_MINI_TCP_HDR_CAP     384u
#define S1_MINI_TCP_WS_TX_CAP   512u
#define S1_MINI_TCP_SOFTAP_IP   "192.168.4.1"

typedef enum {
    S1_TCP_CLOSED = 0,
    S1_TCP_SYN_RCVD,
    S1_TCP_ESTABLISHED,
    S1_TCP_FIN_WAIT_1,
    S1_TCP_FIN_WAIT_2,
    S1_TCP_LAST_ACK
} s1_tcp_state_t;

typedef struct {
    void (*on_ws_packet)(uint8_t conn_id, const uint8_t *data, size_t len, void *ctx);
    bool (*on_wifi_provision)(const char *ssid, const char *pass, void *ctx);
    void (*on_get_status_json)(char *buf, size_t cap, void *ctx);
    void *ctx;
} s1_net_cb_t;

typedef struct {
    s1_tcp_state_t   state;
    uint32_t         peer_ip;        /* host byte order */
    uint16_t         peer_port;      /* host byte order */
    uint8_t          peer_mac[6];

    uint32_t         snd_una;
    uint32_t         snd_nxt;
    uint32_t         rcv_nxt;
    uint16_t         peer_wnd;

    uint32_t         last_tx_ms;
    uint32_t         rto_start_ms;
    uint32_t         last_rx_ms;
    uint8_t          retries;
    uint8_t          dup_acks;

    bool             is_ws;
    bool             close_after_tx;
    bool             fin_sent;

    /* HTTP response streaming: hdr_buf[0..hdr_len) followed by body_ptr[0..body_len) (zero-copy XIP) */
    uint32_t         stream_base_seq;
    char             hdr_buf[S1_MINI_TCP_HDR_CAP];
    uint32_t         hdr_len;
    const uint8_t   *body_ptr;
    uint32_t         body_len;

    /* Outgoing WebSocket server frame buffer (unmasked frames waiting for ACK) */
    uint8_t          ws_tx[S1_MINI_TCP_WS_TX_CAP];
    uint16_t         ws_tx_len;
    uint32_t         ws_tx_base_seq;

    /* Incoming TCP/HTTP/WS payload reassembly */
    uint8_t          rx_buf[S1_MINI_TCP_RX_CAP];
    uint16_t         rx_len;
} s1_mini_tcp_conn_t;

typedef bool (*s1_mini_tcp_tx_fn)(void *ctx, uint32_t dst_ip, const uint8_t dst_mac[6],
                                  const uint8_t *tcp_seg, uint32_t tcp_len);

typedef struct {
    bool                 running;
    uint16_t             listen_port;
    uint32_t             local_ip;       /* host byte order */
    bool                 captive_portal;
    s1_net_cb_t          cb;
    s1_mini_tcp_tx_fn    tx_fn;
    void                *tx_ctx;
    s1_mini_tcp_conn_t   conns[S1_MINI_TCP_MAX_CONNS];
    uint32_t             iss_seed;
    uint32_t             rx_segs;
    uint32_t             tx_segs;
    uint32_t             http_reqs;
    uint32_t             bytes_acked;
} s1_mini_tcp_server_t;

/* RFC 6455 Sec-WebSocket-Accept helper */
void s1_ws_compute_accept_key(const char *client_key, char accept_out[32]);

void s1_mini_tcp_init(s1_mini_tcp_server_t *srv,
                      uint16_t listen_port,
                      uint32_t local_ip,
                      bool captive_portal,
                      const s1_net_cb_t *cb,
                      s1_mini_tcp_tx_fn tx_fn,
                      void *tx_ctx);

void s1_mini_tcp_set_local_ip(s1_mini_tcp_server_t *srv, uint32_t local_ip);
void s1_mini_tcp_stop(s1_mini_tcp_server_t *srv);

/* Feed an incoming IPv4 TCP segment (without IP header) addressed to local_ip */
void s1_mini_tcp_rx(s1_mini_tcp_server_t *srv,
                    uint32_t src_ip,
                    const uint8_t src_mac[6],
                    const uint8_t *tcp,
                    uint32_t tcp_len,
                    uint32_t now_ms);

/* Periodic retransmit / pacing / idle timeout tick */
void s1_mini_tcp_poll(s1_mini_tcp_server_t *srv, uint32_t now_ms);

/* Free bytes remaining in conn_id's ws_tx ring after compacting ACKed bytes */
uint16_t s1_mini_tcp_ws_tx_free(s1_mini_tcp_server_t *srv, uint8_t conn_id);

/* Queue and optionally send a binary WebSocket packet (<=125 B) to one WS client */
bool s1_mini_tcp_send_ws(s1_mini_tcp_server_t *srv, uint8_t conn_id,
                         const uint8_t *data, uint16_t len, uint32_t now_ms);

/* Broadcast a binary WebSocket packet (<=125 B) to all connected WS clients */
bool s1_mini_tcp_broadcast_bin(s1_mini_tcp_server_t *srv, const uint8_t *data,
                               uint16_t len, uint32_t now_ms);

/* Broadcast a binary WebSocket packet (<=125 B) to all WS clients except skip_conn_id */
bool s1_mini_tcp_broadcast_bin_except(s1_mini_tcp_server_t *srv, uint8_t skip_conn_id,
                                      const uint8_t *data, uint16_t len, uint32_t now_ms);

/* Count currently connected WebSocket clients */
uint8_t s1_mini_tcp_ws_client_count(const s1_mini_tcp_server_t *srv);

/* True while an HTTP response body > 1 KB is actively streaming */
bool s1_mini_tcp_is_streaming(const s1_mini_tcp_server_t *srv);

/* 802.11 power-save helpers: check pending TX bytes and poke on wakeup */
bool s1_mini_tcp_has_pending_mac(const s1_mini_tcp_server_t *srv, const uint8_t mac[6]);
void s1_mini_tcp_poke_mac(s1_mini_tcp_server_t *srv, const uint8_t mac[6], uint32_t now_ms);

#ifdef __cplusplus
}
#endif

#endif /* S1_MINI_TCP_H */
