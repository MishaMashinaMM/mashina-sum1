/* SPDX-License-Identifier: MPL-2.0
 * SUM-1 portable multi-input stream scheduler + stats (no hardware access).
 *
 * The FM-1 USB0 SIE (full-speed, MUSB-style) has ONE global function address
 * (FADDR), so polling several UAC1 devices behind a hub means time-multiplexing
 * a single host RX endpoint: point FADDR/RXTYPE at device N, request one ISO
 * packet, collect it, move to device N+1. This module holds the device table,
 * the round-robin order, per-channel statistics, and PCM peak metering, so the
 * logic is unit-testable on the host and the FM-1 driver stays thin.
 */
#ifndef S1_STREAM_H
#define S1_STREAM_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define S1_MAX_CH 4u

/* How each per-device IN transaction is issued on the shared host endpoint:
 *  - ISO:      RXTYPE = isochronous. Spec-correct, but the SIE may only issue
 *              one ISO IN per endpoint per 1 ms frame -> N devices would each
 *              get ~1000/N packets/s (audio gaps). The spike measures this.
 *  - BULK_EMU: RXTYPE = bulk + ClrDataTog before every request. The device
 *              still answers its ISO endpoint with DATA0, but the SIE issues the
 *              IN immediately, allowing several transactions per frame. */
typedef enum {
    S1_POLL_ISO = 0,
    S1_POLL_BULK_EMU = 1,
    S1_POLL_MODE_COUNT
} s1_poll_mode_t;

typedef enum {
    S1_ERR_NORESP = 0,   /* SIE "Error": no response after retries */
    S1_ERR_DATA,         /* ISO CRC/DataError or bulk NAK timeout */
    S1_ERR_STALL,
    S1_ERR_TIMEOUT       /* driver-side watchdog on a pending request */
} s1_err_t;

typedef struct {
    uint8_t  addr;       /* USB function address assigned during enumeration */
    uint8_t  ep;         /* ISO IN endpoint number (1..15) */
    uint8_t  interval;   /* bInterval (1 = every frame) */
    uint8_t  channels;   /* 1..8 */
    uint8_t  subframe;   /* 2 = 16-bit, 3 = 24-bit */
    uint16_t mps;        /* wMaxPacketSize */
    uint32_t rate;       /* Hz */
    uint8_t  hub_port;   /* 0 = root, 1..7 = hub port */
    uint64_t dev_id;     /* 64-bit USB fingerprint (+ port tiebreak on collision) */
} s1_ch_cfg_t;

typedef struct {
    uint32_t pkts;       /* packets with payload */
    uint32_t empty;      /* zero-length packets */
    uint32_t frames;     /* PCM frames decoded */
    uint32_t bytes;
    uint32_t errs;       /* all error kinds */
    uint32_t noresp;     /* S1_ERR_NORESP count */
    uint32_t data_errs;  /* S1_ERR_DATA count */
    uint32_t stalls;
    uint32_t timeouts;
    uint32_t pkts_per_s; /* last 1 s window */
    uint32_t empty_per_s;
    uint32_t frames_per_s;
    uint32_t errs_per_s;
    uint32_t win_pkts, win_empty, win_frames, win_errs;
    uint16_t peak_l, peak_r; /* 0..32767, decays in s1_stats_tick */
    uint16_t consec_errs;    /* consecutive error streak for fast unplug detection */
    uint32_t last_ok_ms;
} s1_ch_stats_t;

typedef struct {
    uint8_t        n;                   /* count of occupied slots (0..S1_MAX_CH) */
    uint8_t        cur;                 /* current occupied slot index (0..S1_MAX_CH-1) */
    uint8_t        occupied[S1_MAX_CH]; /* 1 = slot active (sparse 1:1 hub-port mapping) */
    s1_poll_mode_t mode;
    s1_ch_cfg_t    cfg[S1_MAX_CH];
    s1_ch_stats_t  st[S1_MAX_CH];
    uint32_t       win_start_ms;
    uint32_t       txns;
    uint32_t       txns_per_s;
    uint32_t       win_txns;
} s1_sched_t;

void     s1_sched_init(s1_sched_t *s, s1_poll_mode_t mode);
void     s1_sched_reset_stats(s1_sched_t *s, uint32_t now_ms);
/* Pick slot for hub_port: 1:1 for ports 1..4 (port-1), else first free slot (or -1 if full) */
int      s1_sched_pick_slot(const s1_sched_t *s, uint8_t hub_port);
bool     s1_sched_set_slot(s1_sched_t *s, uint8_t idx, const s1_ch_cfg_t *cfg);
void     s1_sched_remove(s1_sched_t *s, uint8_t idx);
int      s1_sched_find_port(const s1_sched_t *s, uint8_t hub_port);
bool     s1_sched_add(s1_sched_t *s, const s1_ch_cfg_t *cfg);
uint8_t  s1_sched_first(const s1_sched_t *s);
uint8_t  s1_sched_next(s1_sched_t *s);

void     s1_on_packet(s1_sched_t *s, uint8_t idx, const uint8_t *p, uint32_t n, uint32_t now_ms);
void     s1_on_error(s1_sched_t *s, uint8_t idx, s1_err_t kind);

/* Call a few times per second from the main loop: rolls 1 s windows, decays peaks */
void     s1_stats_tick(s1_sched_t *s, uint32_t now_ms);

/* Expected payload bytes in one 1 ms frame (rounded up, e.g. 44.1k -> 45 frames) */
uint32_t s1_frame_bytes_per_ms(const s1_ch_cfg_t *c);
/* Estimated full-speed bus load in % of a 1500-byte frame (ISO overhead + bit stuffing) */
uint32_t s1_bus_load_pct(const s1_sched_t *s);
/* Fraction of real-time audio delivered for channel idx, in percent (100 = gapless) */
uint32_t s1_delivery_pct(const s1_sched_t *s, uint8_t idx);

/* Peak-meter one interleaved PCM packet (16/24-bit LE, any channel count) */
void     s1_pcm_peak(const uint8_t *p, uint32_t n, uint8_t ch, uint8_t sub,
                     uint16_t *pl, uint16_t *pr, uint32_t *frames);

const char *s1_poll_mode_name(s1_poll_mode_t m);

#endif /* S1_STREAM_H */
