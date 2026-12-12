/* SPDX-License-Identifier: MPL-2.0
 * SUM-1 portable diagnostics, event log ring, USB descriptor snapshots,
 * TIMER5 ISR jitter stats, and timed Phase 0 capture recorder. */
#ifndef S1_DIAG_H
#define S1_DIAG_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "../mix/s1_stream.h"

#define S1_LOG_CAP        64u
#define S1_LOG_MSG_MAX    44u
#define S1_DESC_CAP       256u
#define S1_DESC_SLOTS     4u
#define S1_HUB_MAX_PORTS  7u
#define S1_CAP_MAX_SECS   180u

typedef struct {
    uint32_t ms;
    uint32_t seq;
    char     msg[S1_LOG_MSG_MAX];
} s1_log_entry_t;

typedef struct {
    uint8_t  valid;
    uint8_t  hub_port;
    uint8_t  addr;
    uint8_t  accepted;      /* 1 = UAC1 audio channel, 0 = skipped/rejected */
    uint8_t  dev8[8];       /* first 8 bytes of device descriptor */
    uint16_t cfg_len;       /* bytes captured in cfg[] (<= S1_DESC_CAP) */
    uint16_t cfg_total;     /* wTotalLength reported by device */
    uint8_t  cfg[S1_DESC_CAP];
} s1_desc_snap_t;

typedef enum {
    S1_CAP_IDLE = 0,
    S1_CAP_RUNNING = 1,
    S1_CAP_DONE = 2
} s1_cap_state_t;

typedef struct {
    uint16_t pkts[S1_MAX_CH];
    uint16_t errs[S1_MAX_CH];
    uint16_t deliv[S1_MAX_CH];
    uint16_t peak_l[S1_MAX_CH];
    uint16_t peak_r[S1_MAX_CH];
    uint16_t txns;
    uint16_t isr_max_us;
} s1_cap_sec_t;

typedef struct {
    uint32_t pkts;
    uint32_t empty;
    uint32_t frames;
    uint32_t errs;
    uint32_t noresp;
    uint32_t data_errs;
    uint32_t stalls;
    uint32_t timeouts;
    uint16_t max_peak_l;
    uint16_t max_peak_r;
    uint16_t min_deliv;
    uint16_t max_deliv;
    uint32_t avg_deliv;
} s1_cap_ch_sum_t;

typedef struct {
    s1_cap_state_t  state;
    s1_poll_mode_t  mode;
    uint8_t         quiet;
    uint8_t         n_ch;
    uint8_t         slot_idx[S1_MAX_CH]; /* scheduler slot index for capture entry 0..n_ch-1 */
    uint16_t        duration_s;
    uint16_t        recorded_s;
    uint32_t        start_ms;
    uint32_t        last_sec_ms;
    uint32_t        end_ms;
    uint32_t        start_txns;
    uint32_t        total_txns;
    uint32_t        max_isr_us;
    uint32_t        isr_overruns;
    s1_ch_cfg_t     cfg[S1_MAX_CH];
    s1_ch_stats_t   base[S1_MAX_CH];
    s1_ch_stats_t   prev[S1_MAX_CH];
    uint32_t        prev_txns;
    s1_cap_ch_sum_t sum[S1_MAX_CH];
    s1_cap_sec_t    sec[S1_CAP_MAX_SECS];
} s1_capture_t;

typedef struct {
    /* Event log ring */
    s1_log_entry_t logs[S1_LOG_CAP];
    uint32_t       log_seq;

    /* Last enumeration snapshot */
    uint8_t        hub_desc[16];
    uint8_t        hub_desc_len;
    uint32_t       port_status[S1_HUB_MAX_PORTS]; /* raw 4-byte GET_PORT_STATUS per port */
    uint8_t        desc_count;
    s1_desc_snap_t descs[S1_DESC_SLOTS];

    /* TIMER5 ISR jitter (updated from ISR, read/reset from main loop) */
    volatile uint32_t isr_min_us;
    volatile uint32_t isr_max_us;
    volatile uint32_t isr_sec_max_us;
    volatile uint32_t isr_overruns;
    volatile uint32_t isr_samples;
    volatile uint32_t isr_last_csr_err;
    volatile uint32_t alnk_last_us;
    volatile uint32_t alnk_max_us;
    volatile uint32_t alnk_overruns;

    /* Timed Phase 0 capture */
    s1_capture_t   cap;
} s1_diag_t;

void s1_diag_init(s1_diag_t *d);
void s1_diag_log(s1_diag_t *d, uint32_t ms, const char *fmt, ...);
void s1_diag_clear_enum(s1_diag_t *d);
void s1_diag_record_hub(s1_diag_t *d, const uint8_t *desc, uint8_t len);
void s1_diag_record_port(s1_diag_t *d, uint8_t port, const uint8_t st[4]);
void s1_diag_record_dev(s1_diag_t *d, uint8_t port, uint8_t addr, uint8_t accepted,
                        const uint8_t dev8[8], const uint8_t *cfg, uint16_t cfg_len, uint16_t cfg_total);

void s1_diag_isr_sample(s1_diag_t *d, uint32_t dt_us);
void s1_diag_alnk_sample(s1_diag_t *d, uint32_t dur_us);
void s1_diag_reset_isr(s1_diag_t *d);

void s1_cap_start(s1_diag_t *d, const s1_sched_t *s, s1_poll_mode_t mode,
                  uint16_t duration_s, uint8_t quiet, uint32_t now_ms);
/* Call periodically from main loop; returns true on the tick when capture finishes. */
bool s1_cap_tick(s1_diag_t *d, const s1_sched_t *s, uint32_t now_ms);

#endif /* S1_DIAG_H */
