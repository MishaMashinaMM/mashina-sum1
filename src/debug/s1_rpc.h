/* SPDX-License-Identifier: MPL-2.0
 * SUM-1 portable UDP debug RPC & RAM-staged Wi-Fi OTA protocol.
 *
 * Designed to run on UDP port 5891 directly over wifi_ip (zero TCP overhead)
 * and be 100% unit-testable on the host. */
#ifndef S1_RPC_H
#define S1_RPC_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "../mix/s1_stream.h"
#include "s1_diag.h"

#define S1_DBG_UDP_PORT      5891u
#define S1_RPC_MAX_REPLY     1280u

#define S1_OTA_SECTOR_SIZE   4096u
#define S1_OTA_CHUNK_SIZE    1024u
#define S1_OTA_CHUNKS_PER_S  4u
#define S1_OTA_CHUNK_HDR     16u
#define S1_OTA_CHUNK_PKT     (S1_OTA_CHUNK_HDR + S1_OTA_CHUNK_SIZE) /* 1040 B */
#define S1_OTA_MAX_SLOTS     46u
#define S1_OTA_APP_LO        0x00004000u
#define S1_OTA_APP_END       0x00093000u
#define S1_OTA_TOTAL_SECTORS ((S1_OTA_APP_END - S1_OTA_APP_LO) / S1_OTA_SECTOR_SIZE) /* 143 */

typedef enum {
    S1_ACT_NONE = 0,
    S1_ACT_REBOOT,
    S1_ACT_UBOOT,
    S1_ACT_OTA_COMMIT
} s1_deferred_act_t;

typedef struct {
    uint8_t     host_on;
    uint8_t     run;
    uint8_t     hub_found;
    uint8_t     hub_ports;
    uint8_t     probed;
    uint8_t     rejected;
    uint8_t     flash_ok;
    uint8_t     sie_devctl;
    uint8_t     sie_power;
    uint8_t     sie_rxcsr1;
    int8_t      wifi_rssi;
    uint32_t    wifi_ip;
    uint32_t    flash_jedec;
    const char *last_err;
    const char *wifi_state;
    const char *version;
} s1_hw_info_t;

typedef struct {
    uint8_t  *buf;             /* caller RAM buffer: max_slots * 4096 bytes */
    uint8_t   max_slots;
    uint8_t   active;
    uint8_t   num_slots;
    uint32_t  expected_total_crc;
    uint32_t  slot_off[S1_OTA_MAX_SLOTS];
    uint32_t  slot_crc[S1_OTA_MAX_SLOTS];
    uint8_t   slot_mask[S1_OTA_MAX_SLOTS]; /* bits 0..3 = chunks, bit 7 = verified */
} s1_ota_stage_t;

typedef struct {
    uint32_t (*now_ms)(void *ctx);
    void     (*set_mode)(void *ctx, s1_poll_mode_t mode);
    void     (*rescan)(void *ctx);
    void     (*set_host)(void *ctx, uint8_t on);
    void     (*reset_stats)(void *ctx);
    void     (*start_cap)(void *ctx, s1_poll_mode_t mode, uint16_t dur_s, uint8_t quiet);
    int      (*flash_read)(void *ctx, uint32_t off, void *dst, uint32_t n);
    void     (*get_hw)(void *ctx, s1_hw_info_t *out);
    void     (*defer_act)(void *ctx, s1_deferred_act_t act);
} s1_rpc_ops_t;

typedef struct {
    s1_sched_t      *sched;
    s1_diag_t       *diag;
    s1_ota_stage_t   ota;
    s1_rpc_ops_t     ops;
    void            *ctx;
    uint32_t         rx_pkts;
    uint32_t         tx_pkts;
} s1_rpc_t;

uint32_t s1_crc32_update(uint32_t crc, const uint8_t *p, size_t n);
uint32_t s1_crc32(const uint8_t *p, size_t n);

void s1_rpc_init(s1_rpc_t *rpc, s1_sched_t *sched, s1_diag_t *diag,
                 uint8_t *ota_buf, uint8_t ota_max_slots,
                 const s1_rpc_ops_t *ops, void *ctx);

/* Compute combined CRC32 over all staged (flash_off LE32 + 4096 B sector) entries. */
uint32_t s1_ota_stage_total_crc(const s1_ota_stage_t *o);

/* Handle one incoming UDP datagram. Writes reply into out (up to out_cap).
 * Returns reply length in bytes (0 = no reply). */
size_t s1_rpc_handle(s1_rpc_t *rpc, const uint8_t *in, size_t in_len,
                     uint8_t *out, size_t out_cap);

#endif /* S1_RPC_H */
