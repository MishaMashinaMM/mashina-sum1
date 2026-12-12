/* SPDX-License-Identifier: MPL-2.0
 * SUM-1 USB CDC-NCM Wired Ethernet Bridge (ARP + ICMP + DHCP + mDNS + s1_mini_tcp HTTP/WS)
 *
 * Exposes the FM-1 over USB-C as a driverless CDC-NCM Ethernet adapter on 192.168.8.1/24
 * (leasing 192.168.8.2 to the attached PC/phone without overriding its default gateway),
 * serving the self-hosted BBS web UI and bidirectional WebSockets over USB-C.
 */
#ifndef S1_USB_NCM_H
#define S1_USB_NCM_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "s1_mini_tcp.h"

#ifdef __cplusplus
extern "C" {
#endif

#define S1_USB_NCM_LOCAL_IP    0xC0A80801u /* 192.168.8.1 (FM-1) */
#define S1_USB_NCM_PEER_IP     0xC0A80802u /* 192.168.8.2 (USB host PC/phone) */
#define S1_USB_NCM_SUBNET_MASK 0xFFFFFF00u /* 255.255.255.0 */
#define S1_USB_NCM_ETH_MAX     1518u

typedef bool (*s1_usb_ncm_eth_tx_fn)(void *ctx, const uint8_t *eth_frame, uint32_t eth_len);

typedef struct {
    bool                  running;
    uint8_t               dev_mac[6];
    uint32_t              local_ip;
    uint32_t              peer_ip;
    uint16_t              ip_id;
    s1_usb_ncm_eth_tx_fn  tx_fn;
    void                 *tx_ctx;
    s1_mini_tcp_server_t  tcp;

    /* Diagnostics */
    uint32_t              rx_frames;
    uint32_t              tx_frames;
    uint32_t              arp_replies;
    uint32_t              icmp_replies;
    uint32_t              dhcp_replies;
    uint32_t              mdns_replies;
} s1_usb_ncm_t;

void s1_usb_ncm_init(s1_usb_ncm_t *ncm,
                     const uint8_t dev_mac[6],
                     uint16_t http_port,
                     const s1_net_cb_t *cb,
                     s1_usb_ncm_eth_tx_fn tx_fn,
                     void *tx_ctx);

void s1_usb_ncm_stop(s1_usb_ncm_t *ncm);
void s1_usb_ncm_rx_eth(s1_usb_ncm_t *ncm, const uint8_t *eth, uint32_t len, uint32_t now_ms);
void s1_usb_ncm_poll(s1_usb_ncm_t *ncm, uint32_t now_ms);
uint16_t s1_usb_ncm_ws_tx_free(s1_usb_ncm_t *ncm, uint8_t conn_id);
bool s1_usb_ncm_send_ws(s1_usb_ncm_t *ncm, uint8_t conn_id, const uint8_t *data,
                        uint16_t len, uint32_t now_ms);
bool s1_usb_ncm_broadcast_bin(s1_usb_ncm_t *ncm, const uint8_t *data, uint16_t len, uint32_t now_ms);
bool s1_usb_ncm_broadcast_bin_except(s1_usb_ncm_t *ncm, uint8_t skip_conn_id,
                                     const uint8_t *data, uint16_t len, uint32_t now_ms);
uint8_t s1_usb_ncm_ws_client_count(const s1_usb_ncm_t *ncm);
bool s1_usb_ncm_is_streaming(const s1_usb_ncm_t *ncm);

#ifdef __cplusplus
}
#endif

#endif /* S1_USB_NCM_H */
