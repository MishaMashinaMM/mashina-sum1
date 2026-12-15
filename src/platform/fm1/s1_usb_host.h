/* SPDX-License-Identifier: MPL-2.0
 * SUM-1 bare-metal multi-device USB Host (UAC1 ISO IN) for the M-VAVE FM-1.
 *
 * Multi-device USB host architecture:
 *   - Enumerates EVERY audio device behind a 1..7 port hub (not just the first)
 *     and records each one in an s1_sched_t channel table.
 *   - Streams by time-multiplexing ONE host RX endpoint (EP4, large FIFO + DMA):
 *     USB0 has a single global FADDR, so for each transaction the TIMER5 ISR
 *     points FADDR/RXTYPE at the next device, requests one packet, and on
 *     completion immediately moves on (round-robin).
 *   - Two request styles (s1_poll_mode_t): spec ISO vs. "bulk-emulated" IN with
 *     ClrDataTog, to find out whether the SIE can issue >1 ISO IN per frame.
 *
 * Included by sum1_fm1.c right after felucca-bsp's chip/usb.c (FELUCCA_USB_HOST=0).
 * USB0 never drives VBUS: the hub must be self-powered (PD charger on the hub).
 */
#ifndef S1_USB_HOST_H
#define S1_USB_HOST_H

#include "../../usb/uac_host_desc.h"
#include "../../mix/s1_stream.h"
#include "../../mix/s1_mixer.h"
#include "../../midi/s1_midi_ctrl.h"
#include "../../ui/s1_ui.h"

extern s1_mixer_t g_s1_mixer;

enum {
    S1H_S_DEVCTL     = 15,
    S1H_S_TXTYPE     = 24,
    S1H_S_TXINTERVAL = 25,
    S1H_S_RXTYPE     = 26,
    S1H_S_RXINTERVAL = 27
};

#define S1H_FIRST_ADDR      1u
#define S1H_ROOT_TRIES      5u
#define S1H_TXN_TIMEOUT_TK  60u    /* ISO mode: 60 x 50 us TIMER5 ticks = 3 ms per pending request */
#define S1H_LINE_IDLE_TK    320u   /* 320 x 50 us = 16 ms of SE0: unplugged */
#define S1H_SOF_STALL_US    25000u /* ~25 ms with frozen S_FRAME1 -> babble/session recover */
#define S1H_FRAME_BUDGET_US 900u   /* Max (frame_us + est_us) to start BULK-EMU audio IN (leaves >=50 us before EOF1) */
#define S1H_FRAME_ABORT_US  880u   /* Abort any hung BULK-EMU RX before EOF1 */
#define S1H_AUX_START_US    720u   /* Latest frame_us to start MIDI TX or hub EP0 stage (>=160 us window) */
#define S1H_AUX_ABORT_US    880u   /* Abort hung MIDI TX or hub EP0 stage before EOF1 */
#define S1H_DEAD_ERR_THRESH 500u   /* ~500 ms of consecutive errors -> fast unplug remove */
#define S1H_HUB_SCAN_MS     500u  /* check 1 hub port via EP0 every 500 ms (full 4P scan = 2.0 s) */
#define S1H_RX_CAP          448u
#define S1H_MAX_MIDI_OUT    4u    /* host EP1..EP4 TX -> dedicated toggle per MIDI device */
#define S1H_MIDI_Q_N        16u
#define S1H_MIDI_Q_MASK     (S1H_MIDI_Q_N - 1u)
#define S1H_DRP_IDLE_MS     2500u /* idle Host interval before probing for a PC host */
#define S1H_DRP_PROBE_MS    400u  /* initial Device pull-up probe window */
#define S1H_DRP_EXTEND_MS   2000u /* max probe window if PC begins enumeration */
#define S1H_DEV_LOST_MS     2500u /* auto-return to Host after PC disconnects/suspends */

static uint8_t s1h_rx[S1H_RX_CAP] __attribute__((aligned(64)));
static uint8_t s1h_midi_tx[S1H_MAX_MIDI_OUT][64] __attribute__((aligned(64)));
static uint8_t s1h_cfg[2048];

static inline void s1h_ep_txbuf(uint8_t hep, void *p) {
    if (hep == 4u) fm1_usb_ep4_txbuf(p);
    else           fm1_usb_ep_txbuf(hep, p);
}

static inline void s1h_ep_send(uint8_t hep, void *p, uint32_t n) {
    if (hep == 4u) fm1_usb_ep4_send(p, n);
    else           fm1_usb_ep_send(hep, p, n);
}

typedef struct {
    uint8_t  used;
    uint8_t  ep_inited;
    uint8_t  hub_port;
    uint8_t  port_idx;  /* logical 0..3 slot (hub_port 1..4 -> 0..3) */
    uint8_t  addr;
    uint8_t  ep;        /* device MIDI OUT endpoint (1..15) */
    uint8_t  type;      /* 2 = bulk, 3 = interrupt */
    uint8_t  interval;
    uint16_t mps;       /* max packet size (4..64, multiple of 4) */
    uint8_t  host_ep;   /* local host TX endpoint (1..4) */
    uint8_t  clk_en;    /* 1 = receives BPM clock/transport */
    uint8_t  errs;      /* consecutive TX errors (>=3 -> auto-disabled/quarantined) */
    uint8_t  disabled;  /* 1 = safely quarantined so incompatible devices never stall audio */
    uint8_t  logged_ok;
    uint8_t  logged_err;
    uint8_t  last_csr;
    uint32_t sent;
    uint64_t dev_id;
    char     name[10];
    uint32_t q[S1H_MIDI_Q_N];
    volatile uint8_t q_w;
    volatile uint8_t q_r;
} s1h_midi_out_t;

static struct {
    s1_usb_role_t role;
    uint8_t  want, on;
    volatile uint8_t run;     /* TIMER5 owns the SIE while set */
    volatile uint8_t fault;
    uint8_t  drp_probing;     /* temporarily in Device mode probing for a PC host */
    uint8_t  auto_dev;        /* PC enumerated us while in S1_USB_ROLE_AUTO */
    uint8_t  next_addr, answered, tried, seen;
    uint16_t line_idle;
    uint8_t  hub_addr, hub_mps, hub_ports, hub_found;
    uint8_t  probed, rejected;   /* devices seen on hub ports / non-audio devices skipped */

    /* Hot-plug / hot-unplug state (clean EP0 idle-gap handshake, zero wedged INT EPs) */
    volatile uint8_t  pause_req;       /* main loop asks ISR to pause cleanly at end of 1 ms sweep */
    volatile uint8_t  hotplug_busy;    /* suppress dead_ch_mask during hot-plug VBUS/reset */
    volatile uint8_t  dead_ch_mask;    /* audio slots with >=500 consecutive errors */
    uint8_t           port_rej_mask;   /* ports with permanent non-audio / failed devices */
    uint8_t           hub_ctl_errs;    /* consecutive hub EP0 GET_PORT_STATUS failures */
    uint8_t           hub_soft_aborts; /* consecutive EOF1 frame-budget defers on hub EP0 poll */
    uint8_t           root_retries;    /* auto-retry counter on transient NO ANSWER */
    uint8_t           port_retry_cnt[8];
    uint32_t          port_retry_ms[8];
    uint32_t          idle_hub_ms;
    uint8_t           idle_hub_port;

    /* Non-blocking ISR EP0 hub port-status poller (1 EP0 stage per 1 ms idle gap) */
    volatile uint8_t  hp_req;
    volatile uint8_t  hp_port;
    volatile uint8_t  hp_done;         /* 0 = idle/busy, 1 = OK (hp_buf valid), 2 = hw error, 3 = EOF1 defer */
    volatile uint8_t  hp_buf[4];
    uint8_t           hp_stage;        /* 0=idle, 1=SETUP, 2=DATA_RDY, 3=DATA_IN, 4=STAT_RDY, 5=STAT_OUT */
    uint8_t           hp_ticks;
    uint8_t           hp_last_sof;

    /* ISR transaction state */
    volatile uint8_t  pending;
    volatile uint8_t  pend_idx;
    volatile uint8_t  sweep_rem;       /* remaining channels to poll in current 1 ms USB frame */
    volatile uint16_t pend_ticks;
    volatile uint32_t isr_ticks;
    volatile uint8_t  last_sof_lo;     /* S_FRAME1 low byte for 1 ms frame pacing */
    volatile uint8_t  sof_synced;      /* 1 once S_FRAME1 advanced after start/unlock */
    volatile uint32_t sof_t0;          /* fm1_ticks() captured when S_FRAME1 last advanced */
    volatile uint16_t sof_stall_ticks; /* legacy counter (kept for struct stability) */

    /* USB-MIDI OUT targets (BPM clock + generalized channel-voice TX) */
    s1h_midi_out_t    midi_out[S1H_MAX_MIDI_OUT];
    uint8_t           midi_out_n;
    volatile uint8_t  midi_clk_on;
    volatile uint8_t  midi_clk_mask;
    volatile uint8_t  rt_q[8];
    volatile uint8_t  rt_w, rt_r;
    uint32_t          clk_acc;
    uint8_t           midi_tx_pend;
    uint8_t           midi_tx_resume;
    uint8_t           midi_tx_mode;    /* 0 = idle, 1 = RT broadcast, 2 = channel-voice queue */
    uint8_t           midi_tx_idx;
    uint8_t           midi_tx_byte;
    uint8_t           midi_tx_cnt;     /* number of 4B events in-flight for mode 2 */
    uint8_t           midi_tx_rr;      /* round-robin cursor for channel-voice queues */
    uint8_t           midi_tx_ticks;

    /* First-8-packet SIE trace (dumped to diag log in main loop) */
    volatile uint8_t  tr_n;
    uint8_t           tr_logged;
    struct {
        uint32_t us;
        uint16_t cnt;
        uint8_t  csr_in;
        uint8_t  csr_fl;
        uint8_t  csr_z;
        uint8_t  csr_req;
        uint16_t s0;
    } tr[8];

    uint32_t t_ms, retry_ms;
    uint32_t drp_next_ms, drp_start_ms, drp_end_ms, drp_resets0, drp_setups0;
    uint32_t dev_lost_ms;
    char     last_err[24];
} s1h;

static s1_sched_t s1h_sched;

static void s1h_midi_clear_all(void) {
    for (uint8_t i = 0; i < S1H_MAX_MIDI_OUT; i++) {
        if (s1h.midi_out[i].used) {
            s1_on_usb_midi_removing(s1h.midi_out[i].port_idx, s1h.midi_out[i].dev_id);
            memset(&s1h.midi_out[i], 0, sizeof(s1h.midi_out[i]));
        }
    }
    s1h.midi_out_n     = 0u;
    s1h.midi_tx_pend   = 0u;
    s1h.midi_tx_resume = 0u;
    s1h.midi_tx_mode   = 0u;
    s1h.midi_tx_cnt    = 0u;
}

static void s1h_mixer_clear_all(void) {
    for (uint8_t i = 0; i < S1_MAX_CH; i++) {
        if (s1h_sched.occupied[i]) {
            s1_on_usb_ch_removing(i, s1h_sched.cfg[i].dev_id);
        }
        s1_mixer_set_channel_source(&g_s1_mixer, i, false, S1_DAC_RATE);
    }
    s1h_midi_clear_all();
}

static void s1h_wait(uint32_t ms) {
    uint32_t t = fm1_ms;
    while ((uint32_t)(fm1_ms - t) < ms) fm1_wdt_feed();
}

/* ---------------- main loop: EP0 control transfers ---------------- */
static int s1h_csr0(uint32_t want_set, uint32_t want_clr, uint32_t timeout_ms) {
    uint32_t t = fm1_ms;
    for (;;) {
        uint32_t v = sie_rd(S_CSR0);
        if (v & 0x04u) { sie_wr(S_CSR0, 0); return -2; }  /* RxStall */
        if (v & 0x10u) { sie_wr(S_CSR0, 0); return -1; }  /* Error */
        if ((v & want_set) == want_set && !(v & want_clr)) return (int)v;
        if ((uint32_t)(fm1_ms - t) > timeout_ms) { sie_wr(S_CSR0, 0); return -3; }
        fm1_wdt_feed();
    }
}

static int s1h_ctl_to(uint8_t addr, uint8_t rt, uint8_t rq, uint16_t val, uint16_t idx,
                      uint16_t len, uint8_t *buf, uint8_t mps, uint32_t timeout_ms) {
    uint32_t done = 0u;
    int r;
    sie_wr(S_FADDR, addr);
    sie_wr(S_INDEX, 0);
    if ((sie_rd(S_CSR0) & 0x15u) != 0u) sie_wr(S_CSR0, 0u); /* clear stale EP0 error/stall/rx */
    ep0buf[0] = rt;
    ep0buf[1] = rq;
    ep0buf[2] = (uint8_t)val;
    ep0buf[3] = (uint8_t)(val >> 8);
    ep0buf[4] = (uint8_t)idx;
    ep0buf[5] = (uint8_t)(idx >> 8);
    ep0buf[6] = (uint8_t)len;
    ep0buf[7] = (uint8_t)(len >> 8);
    fm1_usb_ep0_send(ep0buf, 8u);
    sie_wr(S_CSR0, 0x0Au);                    /* SetupPkt | TxPktRdy */
    r = s1h_csr0(0u, 0x02u, timeout_ms);
    if (r < 0) return r - 10;                 /* -11=err, -12=stall, -13=to during SETUP */

    if (len && (rt & 0x80u)) {
        while (done < len) {
            sie_wr(S_CSR0, 0x20u);            /* ReqPkt */
            r = s1h_csr0(0x01u, 0u, timeout_ms);
            if (r < 0) return r - 20;         /* -21=err, -22=stall, -23=to during DATA IN */
            uint32_t n = sie_rd(S_COUNT0);
            if (n > 64u) n = 64u;
            fm1_usb_rx_sync();
            for (uint32_t i = 0; i < n && done + i < len; i++) buf[done + i] = ep0buf[i];
            sie_wr(S_CSR0, 0u);
            done += n;
            if (n < mps) break;
        }
        if (done > len) done = len;
        sie_wr(S_CSR0, 0x42u);                /* StatusPkt | TxPktRdy */
        r = s1h_csr0(0u, 0x02u, timeout_ms);
    } else if (len) {
        while (done < len) {
            uint32_t chunk = (uint32_t)len - done;
            if (chunk > mps) chunk = mps;
            if (chunk > 64u) chunk = 64u;
            for (uint32_t i = 0; i < chunk; i++) ep0buf[i] = buf[done + i];
            fm1_usb_ep0_send(ep0buf, chunk);
            sie_wr(S_CSR0, 0x02u);
            r = s1h_csr0(0u, 0x02u, timeout_ms);
            if (r < 0) return r;
            done += chunk;
        }
        sie_wr(S_CSR0, 0x60u);                /* StatusPkt | ReqPkt */
        r = s1h_csr0(0x01u, 0u, timeout_ms);
        if (r >= 0) sie_wr(S_CSR0, 0u);
    } else {
        sie_wr(S_CSR0, 0x60u);
        r = s1h_csr0(0x01u, 0u, timeout_ms);
        if (r >= 0) sie_wr(S_CSR0, 0u);
    }
    return (r < 0) ? r : (int)done;
}

/* Abort any in-flight host EP4 / MIDI TX transactions safely while TIMER5 polling is stopped */
static void s1h_abort_active_eps(void) {
    if (s1h.pending) {
        sie_wr(S_INDEX, 4u);
        sie_wr(S_RXCSR1, 0u);   /* drop ReqPkt */
        sie_wr(S_RXCSR1, 0x90u); /* ClrDataTog | FlushFIFO */
        s1h.pending   = 0u;
        s1h.sweep_rem = 0u;
    }
    if (s1h.midi_tx_pend) {
        if (s1h.midi_tx_idx < S1H_MAX_MIDI_OUT) {
            uint8_t hep = s1h.midi_out[s1h.midi_tx_idx].host_ep;
            if (hep >= 1u && hep <= S1H_MAX_MIDI_OUT) {
                sie_wr(S_INDEX, hep);
                sie_wr(S_TXCSR1, 0x08u); /* FlushFIFO */
                sie_wr(S_TXCSR1, 0u);
            }
        }
        s1h.midi_tx_pend   = 0u;
        s1h.midi_tx_resume = 0u;
        s1h.midi_tx_mode   = 0u;
        s1h.midi_tx_cnt    = 0u;
    }
    if (s1h.hp_stage != 0u) {
        sie_wr(S_INDEX, 0u);
        sie_wr(S_CSR0, 0u);
    }
    s1h.hp_stage = 0u;
    s1h.hp_req   = 0u;
    s1h.hp_done  = 0u;
}

/* Pause TIMER5 audio polling at a clean idle boundary — GUARANTEED s1h.run == 0 on return! */
static bool s1h_bus_lock(void) {
    if (!s1h.run) return false;
    s1h.pause_req = 1u;
    RING_PUBLISH();
    uint32_t wt = fm1_ms;
    while (s1h.run && (uint32_t)(fm1_ms - wt) < 20u) fm1_wdt_feed();
    if (s1h.run) {
        /* Fallback: stop TIMER5 SIE ownership cleanly and abort active EPs */
        s1h.run = 0u;
        RING_PUBLISH();
        s1h_wait(1u);
        s1h_abort_active_eps();
        s1_diag_log(&g_s1_diag, fm1_ms, "BUS LOCK FALLBACK");
    }
    s1h.pause_req = 0u;
    RING_PUBLISH();
    return true;
}

static void s1h_bus_unlock(bool was_run) {
    if (was_run && s1h.on && !s1h.fault && (s1h_sched.n > 0u || s1h.midi_out_n > 0u)) {
        s1h.pending         = 0u;
        s1h.sweep_rem       = 0u;
        s1h.midi_tx_pend    = 0u;
        s1h.midi_tx_resume  = 0u;
        s1h.midi_tx_mode    = 0u;
        s1h.midi_tx_cnt     = 0u;
        s1h.hp_stage        = 0u;
        s1h.hp_req          = 0u;
        s1h.hp_done         = 0u;
        s1h.sof_stall_ticks = 0u;
        s1h.last_sof_lo     = (uint8_t)sie_rd(S_FRAME1); /* resync to SOF boundary (never start late near EOF2!) */
        s1h.sof_t0          = fm1_ticks();
        s1h.sof_synced      = 0u;
        s1h.hp_last_sof     = s1h.last_sof_lo;
        RING_PUBLISH();
        s1h.run = 1u;
    }
}

/* Gapless EP0 control transfer: when live audio is streaming, locks the SIE ONLY for this
 * single transaction while s1h_wait() delays run with live audio uninterrupted! */
static int s1h_ctl(uint8_t addr, uint8_t rt, uint8_t rq, uint16_t val, uint16_t idx,
                   uint16_t len, uint8_t *buf, uint8_t mps) {
    bool was_run = s1h_bus_lock();
    int r = s1h_ctl_to(addr, rt, rq, val, idx, len, buf, mps, was_run ? 20u : 500u);
    s1h_bus_unlock(was_run);
    return r;
}

static void s1h_midi_queue_rt(uint8_t rt_byte) {
    if (rt_byte == 0xFAu) {
        /* Align beat 1 downbeat: fire first 0xF8 clock tick immediately after Start */
        s1h.clk_acc = 49999u;
        g_s1_mixer.beat_phase = 0u;
    }
    uint8_t nxt = (uint8_t)((s1h.rt_w + 1u) & 7u);
    if (nxt != s1h.rt_r) {
        s1h.rt_q[s1h.rt_w] = rt_byte;
        RING_PUBLISH();
        s1h.rt_w = nxt;
    }
}

static uint8_t s1h_midi_active_count(void) {
    uint8_t cnt = 0u;
    for (uint8_t i = 0; i < S1H_MAX_MIDI_OUT; i++) {
        if (s1h.midi_out[i].used && !s1h.midi_out[i].disabled) cnt++;
    }
    return cnt;
}

static bool s1h_has_midi_port(uint8_t port) {
    for (uint8_t i = 0; i < S1H_MAX_MIDI_OUT; i++) {
        if (s1h.midi_out[i].used && s1h.midi_out[i].hub_port == port) return true;
    }
    return false;
}

static void s1h_remove_midi_port(uint8_t port) {
    for (uint8_t i = 0; i < S1H_MAX_MIDI_OUT; i++) {
        if (s1h.midi_out[i].used && s1h.midi_out[i].hub_port == port) {
            s1_on_usb_midi_removing(s1h.midi_out[i].port_idx, s1h.midi_out[i].dev_id);
            memset(&s1h.midi_out[i], 0, sizeof(s1h.midi_out[i]));
        }
    }
    s1h.midi_out_n     = s1h_midi_active_count();
    s1h.midi_tx_resume = 0u;
}

static void s1h_decode_usb_name(const uint8_t *utf16, uint8_t len, char out[10]) {
    memset(out, 0, 10u);
    if (!utf16 || len < 2u) return;
    uint8_t w = 0u;
    bool leading = true;
    for (uint8_t i = 0u; i + 1u < len && w < 8u; i += 2u) {
        uint8_t lo = utf16[i];
        uint8_t hi = utf16[i + 1u];
        if (hi != 0u || lo < 0x20u || lo > 0x7Eu) continue;
        if (leading && lo == ' ') continue;
        leading = false;
        if (lo >= 'a' && lo <= 'z') lo = (uint8_t)(lo - 'a' + 'A');
        out[w++] = (char)lo;
    }
    while (w > 0u && out[w - 1u] == ' ') out[--w] = '\0';
}

static void s1h_midi_set_clk_mask(uint8_t mask) {
    s1h.midi_clk_mask = mask & 0x0Fu;
    for (uint8_t i = 0u; i < S1H_MAX_MIDI_OUT; i++) {
        if (s1h.midi_out[i].used) {
            s1h.midi_out[i].clk_en = (s1h.midi_clk_mask & (1u << s1h.midi_out[i].port_idx)) ? 1u : 0u;
        }
    }
}

static void s1h_midi_send(uint8_t port_mask, uint32_t ump, bool coalesce) {
    if (!s1h.on || !port_mask) return;
    bool is_cc = coalesce && ((ump & 0x0Fu) == 0x0Bu);
    for (uint8_t i = 0u; i < S1H_MAX_MIDI_OUT; i++) {
        s1h_midi_out_t *m = &s1h.midi_out[i];
        if (!m->used || m->disabled || !m->ep_inited) continue;
        if (!(port_mask & (1u << m->port_idx))) continue;
        uint8_t r = m->q_r;
        uint8_t w = m->q_w;
        if (is_cc) {
            uint8_t skip = (s1h.midi_tx_pend && s1h.midi_tx_mode == 2u && s1h.midi_tx_idx == i)
                               ? s1h.midi_tx_cnt : 0u;
            uint8_t scan = (uint8_t)(r + skip);
            bool replaced = false;
            while ((int8_t)(w - scan) > 0) {
                if ((m->q[scan & S1H_MIDI_Q_MASK] & 0x00FFFFFFu) == (ump & 0x00FFFFFFu)) {
                    m->q[scan & S1H_MIDI_Q_MASK] = ump;
                    RING_PUBLISH();
                    replaced = true;
                    break;
                }
                scan++;
            }
            if (replaced) continue;
        }
        if ((uint8_t)(w - r) < S1H_MIDI_Q_N) {
            m->q[w & S1H_MIDI_Q_MASK] = ump;
            RING_PUBLISH();
            m->q_w = (uint8_t)(w + 1u);
        }
    }
}

static void s1h_fill_midi_ports(s1_midi_port_info_t out[S1_MAX_CH]) {
    memset(out, 0, sizeof(s1_midi_port_info_t) * S1_MAX_CH);
    for (uint8_t i = 0u; i < S1H_MAX_MIDI_OUT; i++) {
        const s1h_midi_out_t *m = &s1h.midi_out[i];
        if (!m->used || m->disabled) continue;
        uint8_t pi = m->port_idx;
        if (pi >= S1_MAX_CH) continue;
        out[pi].connected = 1u;
        out[pi].hub_port  = m->hub_port;
        out[pi].dev_id    = m->dev_id;
        memcpy(out[pi].name, m->name, sizeof(out[pi].name));
    }
}

static void s1h_add_midi_out(const vuh_dev_t *dev, uint8_t addr, uint8_t port,
                             uint64_t dev_id, const char *name) {
    if (!dev || !dev->midi_found || !dev->midi_out_ep) return;
    s1h_remove_midi_port(port);
    int free_i = -1;
    for (uint8_t i = 0; i < S1H_MAX_MIDI_OUT; i++) {
        if (!s1h.midi_out[i].used) { free_i = (int)i; break; }
    }
    if (free_i < 0) return;

    uint8_t pidx = (port >= 1u && port <= S1_MAX_CH) ? (uint8_t)(port - 1u) : 0u;
    if (port < 1u || port > S1_MAX_CH) {
        for (uint8_t cand = 0u; cand < S1_MAX_CH; cand++) {
            bool busy = false;
            for (uint8_t j = 0u; j < S1H_MAX_MIDI_OUT; j++) {
                if (s1h.midi_out[j].used && s1h.midi_out[j].port_idx == cand) { busy = true; break; }
            }
            if (!busy) { pidx = cand; break; }
        }
    }

    uint64_t eff_id = dev_id;
    if (eff_id != 0ULL) {
        bool coll;
        do {
            coll = false;
            for (uint8_t j = 0u; j < S1H_MAX_MIDI_OUT; j++) {
                if (s1h.midi_out[j].used && s1h.midi_out[j].dev_id == eff_id) {
                    coll = true;
                    break;
                }
            }
            if (coll) eff_id = s1_usb_dev_port_tiebreak(eff_id, port);
        } while (coll);
    }

    uint8_t i = (uint8_t)free_i;
    uint8_t hep = (port >= 1u && port <= S1H_MAX_MIDI_OUT) ? port : (uint8_t)(i + 1u);
    for (uint8_t j = 0u; j < S1H_MAX_MIDI_OUT; j++) {
        if (s1h.midi_out[j].used && s1h.midi_out[j].host_ep == hep) {
            hep = 0u;
            break;
        }
    }
    if (hep == 0u) {
        for (uint8_t cand = 1u; cand <= S1H_MAX_MIDI_OUT; cand++) {
            bool used_ep = false;
            for (uint8_t j = 0u; j < S1H_MAX_MIDI_OUT; j++) {
                if (s1h.midi_out[j].used && s1h.midi_out[j].host_ep == cand) { used_ep = true; break; }
            }
            if (!used_ep) { hep = cand; break; }
        }
    }

    uint16_t mps = (uint16_t)(dev->midi_out_mps & ~3u);
    if (mps < 4u) mps = 4u;
    if (mps > 64u) mps = 64u;

    s1h_midi_out_t *m = &s1h.midi_out[i];
    memset(m, 0, sizeof(*m));
    m->used     = 1u;
    m->hub_port = port;
    m->port_idx = pidx;
    m->addr     = addr;
    m->ep       = dev->midi_out_ep;
    m->type     = (dev->midi_out_type == 3u) ? 3u : 2u;
    m->interval = dev->midi_out_interval;
    m->mps      = mps;
    m->host_ep  = hep;
    m->clk_en   = (s1h.midi_clk_mask & (1u << pidx)) ? 1u : 0u;
    m->dev_id   = eff_id;
    if (name && name[0]) {
        snprintf(m->name, sizeof(m->name), "%s", name);
    } else {
        snprintf(m->name, sizeof(m->name), "MIDI P%u", (unsigned)(pidx + 1u));
    }
    s1h.midi_out_n = s1h_midi_active_count();
    s1_on_usb_midi_added(pidx, eff_id, m->name);
    s1_diag_log(&g_s1_diag, fm1_ms, "MIDI OUT P%u A%u EP%u -> HEP%u %s",
                (unsigned)port, (unsigned)addr, (unsigned)m->ep, (unsigned)m->host_ep, m->name);
}

static void s1h_remove_channel(uint8_t idx) {
    if (idx >= S1_MAX_CH || !s1h_sched.occupied[idx]) return;
    uint8_t  port   = s1h_sched.cfg[idx].hub_port;
    uint64_t dev_id = s1h_sched.cfg[idx].dev_id;
    s1_on_usb_ch_removing(idx, dev_id);
    s1_sched_remove(&s1h_sched, idx);
    /* Deactivate channel stream and resampler; user settings were saved/reset above */
    s1_mixer_set_channel_source(&g_s1_mixer, idx, false, S1_DAC_RATE);
    s1_on_usb_ch_removed();
    s1h_remove_midi_port(port);
    s1_diag_log(&g_s1_diag, fm1_ms, "CH%u REMOVED (P%u)", (unsigned)(idx + 1u), (unsigned)port);
}

static uint8_t s1h_get_str(uint8_t addr, uint8_t mps, uint8_t idx, uint8_t *out, uint8_t max_len) {
    if (!idx || !out || max_len == 0u) return 0u;
    uint8_t buf[64];
    int r = s1h_ctl(addr, 0x80u, 6u, (uint16_t)(0x0300u | idx), 0x0409u, sizeof(buf), buf, mps);
    if (r < 4 || buf[1] != 0x03u) {
        r = s1h_ctl(addr, 0x80u, 6u, (uint16_t)(0x0300u | idx), 0u, sizeof(buf), buf, mps);
    }
    if (r < 4 || buf[1] != 0x03u) return 0u;
    uint8_t blen = buf[0];
    if (blen > (uint8_t)r) blen = (uint8_t)r;
    if (blen <= 2u) return 0u;
    uint8_t plen = (uint8_t)(blen - 2u);
    if (plen > max_len) plen = max_len;
    memcpy(out, buf + 2, plen);
    return plen;
}

/* Enumerate one device at address 0 -> new address; returns 1 = audio ready, 2 = hub, 3 = midi-only, 0 = skip */
static int s1h_probe_one(uint8_t depth, uint8_t port, vuh_dev_t *dev,
                         uint8_t *addr_out, uint8_t *mps_out, uint8_t *cfgval_out,
                         uint64_t *dev_id_out) {
    if (dev_id_out) *dev_id_out = 0ULL;
    uint8_t d8[8];
    uint8_t addr = s1h.next_addr++;
    int r = s1h_ctl(0u, 0x80u, 6u, 0x0100u, 0u, 8u, d8, 8u);   /* GET_DESCRIPTOR(device, 8) */
    if (r < 8) {
        s1_diag_log(&g_s1_diag, fm1_ms, "P%u GET_DEV8 ERR %d ln=%u dev=%02x",
                    (unsigned)port, r, (unsigned)fm1_usb_line(), (unsigned)sie_rd(S1H_S_DEVCTL));
        return 0;
    }
    if (!depth) s1h.answered = 1u;
    uint8_t mps = (d8[7] == 16u || d8[7] == 32u || d8[7] == 64u) ? d8[7] : 8u;
    uint8_t cls = d8[4];

    if (s1h_ctl(0u, 0x00u, 5u, addr, 0u, 0u, NULL, mps) < 0) return 0;   /* SET_ADDRESS */
    s1h_wait(10u);
    r = s1h_ctl(addr, 0x80u, 6u, 0x0200u, 0u, 9u, s1h_cfg, mps);
    if (r < 9) return 0;
    uint32_t orig_total = (uint32_t)(s1h_cfg[2] | ((uint32_t)s1h_cfg[3] << 8));
    uint32_t total = (orig_total > sizeof(s1h_cfg)) ? (uint32_t)sizeof(s1h_cfg) : orig_total;
    if (total > 9u) {
        r = s1h_ctl(addr, 0x80u, 6u, 0x0200u, 0u, (uint16_t)total, s1h_cfg, mps);
        if (r < 9) return 0;
        total = (uint32_t)r;
    }
    *addr_out = addr;
    *mps_out = mps;
    *cfgval_out = s1h_cfg[5];
    if (cls == 9u) return 2;

    if (!vuh_parse_config(s1h_cfg, total, dev) || (!dev->uac_found && !(dev->midi_found && dev->midi_out_ep))) {
        s1h.rejected++;
        s1_diag_record_dev(&g_s1_diag, port, addr, 0u, d8, s1h_cfg, (uint16_t)total, (uint16_t)orig_total);
        s1_diag_log(&g_s1_diag, fm1_ms, "P%u A%u SKIP cls=%02x len=%u",
                    (unsigned)port, (unsigned)addr, (unsigned)cls, (unsigned)total);
        return -1; /* valid descriptors read, genuine non-audio device */
    }
    s1_diag_record_dev(&g_s1_diag, port, addr, dev->uac_found ? 1u : 2u, d8, s1h_cfg, (uint16_t)total, (uint16_t)orig_total);
    if (s1h_ctl(addr, 0x00u, 9u, dev->cfg, 0u, 0u, NULL, mps) < 0) return 0;                 /* SET_CONFIGURATION */

    uint64_t comp_id = 0ULL;
    char short_name[10];
    short_name[0] = '\0';
    if (dev_id_out || (dev->midi_found && dev->midi_out_ep)) {
        uint8_t d18[18];
        memset(d18, 0, sizeof(d18));
        int dr = s1h_ctl(addr, 0x80u, 6u, 0x0100u, 0u, 18u, d18, mps);
        uint16_t vid = 0u, pid = 0u, bcd = 0u;
        uint8_t prod_buf[62], ser_buf[62];
        uint8_t prod_len = 0u, ser_len = 0u;
        if (dr >= 18) {
            vid = (uint16_t)(d18[8]  | ((uint16_t)d18[9]  << 8));
            pid = (uint16_t)(d18[10] | ((uint16_t)d18[11] << 8));
            bcd = (uint16_t)(d18[12] | ((uint16_t)d18[13] << 8));
            prod_len = s1h_get_str(addr, mps, d18[15], prod_buf, sizeof(prod_buf));
            ser_len  = s1h_get_str(addr, mps, d18[16], ser_buf,  sizeof(ser_buf));
            s1h_decode_usb_name(prod_buf, prod_len, short_name);
        }
        uint32_t rate = dev->uac_found ? (dev->uac_rate ? dev->uac_rate : 44100u) : 0u;
        uint8_t  chs  = dev->uac_found ? (dev->uac_channels ? dev->uac_channels : 2u) : 0u;
        uint8_t  subf = dev->uac_found ? ((dev->uac_subframe == 3u) ? 3u : 2u) : 0u;
        comp_id = s1_usb_dev_fingerprint(vid, pid, bcd, rate, chs, subf,
                                         prod_buf, prod_len, ser_buf, ser_len);
        if (dev_id_out) *dev_id_out = comp_id;
        s1_diag_log(&g_s1_diag, fm1_ms, "P%u ID %04x:%04x %08lx%08lx",
                    (unsigned)port, (unsigned)vid, (unsigned)pid,
                    (unsigned long)(comp_id >> 32), (unsigned long)(comp_id & 0xFFFFFFFFu));
    }

    if (dev->midi_found && dev->midi_out_ep) {
        bool was_run = s1h_bus_lock();
        s1h_add_midi_out(dev, addr, port, comp_id, short_name);
        s1h_bus_unlock(was_run);
    }
    if (!dev->uac_found) return 3;
    if (s1h_ctl(addr, 0x01u, 11u, dev->uac_alt, dev->uac_iface, 0u, NULL, mps) < 0) return 0; /* SET_INTERFACE */
    if (dev->uac_sr_ctrl || dev->uac_num_rates > 1u) {
        uint8_t sr[3] = { (uint8_t)dev->uac_rate, (uint8_t)(dev->uac_rate >> 8), (uint8_t)(dev->uac_rate >> 16) };
        (void)s1h_ctl(addr, 0x22u, 0x01u, 0x0100u, (uint16_t)(0x80u | dev->uac_in_ep), 3u, sr, mps);
    }
    s1_diag_log(&g_s1_diag, fm1_ms, "P%u A%u UAC EP%u %uHz %ux%u",
                (unsigned)port, (unsigned)addr, (unsigned)dev->uac_in_ep,
                (unsigned)dev->uac_rate, (unsigned)dev->uac_channels, (unsigned)(dev->uac_subframe * 8u));
    return 1;
}

static int s1h_add_channel(const vuh_dev_t *dev, uint8_t addr, uint8_t port, uint64_t dev_id) {
    s1_ch_cfg_t c;
    c.addr     = addr;
    c.ep       = dev->uac_in_ep;
    c.interval = dev->uac_interval ? dev->uac_interval : 1u;
    c.channels = dev->uac_channels ? dev->uac_channels : 2u;
    c.subframe = (dev->uac_subframe == 3u) ? 3u : 2u;
    c.mps      = dev->uac_mps;
    c.rate     = dev->uac_rate ? dev->uac_rate : 44100u;
    c.hub_port = port;
    c.dev_id   = dev_id;
    /* Option 1: 1:1 hub-port mapping (Port 1..4 -> CH1..CH4), preserving existing FX/levels */
    bool was_run = s1h_bus_lock();
    int slot = s1_sched_pick_slot(&s1h_sched, port);
    if (slot >= 0) {
        uint64_t eff_id = dev_id;
        if (eff_id != 0ULL) {
            bool coll;
            do {
                coll = false;
                for (uint8_t i = 0; i < S1_MAX_CH; i++) {
                    if (i != (uint8_t)slot && s1h_sched.occupied[i] && s1h_sched.cfg[i].dev_id == eff_id) {
                        coll = true;
                        break;
                    }
                }
                if (coll) eff_id = s1_usb_dev_port_tiebreak(eff_id, port);
            } while (coll);
        }
        c.dev_id = eff_id;
        if (s1_sched_set_slot(&s1h_sched, (uint8_t)slot, &c)) {
            s1_on_usb_ch_added((uint8_t)slot, eff_id);
            s1_mixer_set_channel_source(&g_s1_mixer, (uint8_t)slot, true, c.rate);
        } else {
            slot = -1;
        }
    } else {
        slot = -1;
    }
    s1h_bus_unlock(was_run);
    return slot;
}

/* Initialize newly added MIDI host TX endpoints while s1h.run == 0 */
static void s1h_init_new_midi_eps_locked(void) {
    uint32_t ep_mask = (1u << 4);
    bool changed = false;
    for (uint8_t i = 0; i < S1H_MAX_MIDI_OUT; i++) {
        if (!s1h.midi_out[i].used || s1h.midi_out[i].disabled) continue;
        uint8_t hep = s1h.midi_out[i].host_ep;
        if (!s1h.midi_out[i].ep_inited) {
            sie_wr(S_INDEX, hep);
            s1h_ep_txbuf(hep, s1h_midi_tx[i]);
            sie_wr(S_TXMAXP, 0xFFu);
            sie_wr(S_TXCSR1, 0x48u);
            sie_wr(S_TXCSR2, 0x20u);
            s1h.midi_out[i].ep_inited = 1u;
            changed = true;
        }
        ep_mask |= (1u << hep);
    }
    if (changed) {
        fm1_usb_ep_enable(ep_mask);
    }
}

/* Reset + enumerate one hub port; returns slot index (0..3) if audio added, -1 otherwise */
static int s1h_hub_port(uint8_t p) {
    uint8_t b[4], addr = s1h.hub_addr, mps = s1h.hub_mps;
    for (uint8_t attempt = 0u; attempt < 2u; attempt++) {
        if (s1h_ctl(addr, 0xA3u, 0u, 0u, p, 4u, b, mps) < 4) break;          /* GET_PORT_STATUS */
        s1_diag_record_port(&g_s1_diag, p, b);
        uint32_t st = (uint32_t)(b[0] | ((uint32_t)b[1] << 8));
        if (!(st & 0x0001u) || (st & 0x0200u)) return -1;                    /* not connected, or low-speed */
        if (b[2] & 1u) (void)s1h_ctl(addr, 0x23u, 1u, 16u, p, 0u, NULL, mps); /* CLEAR C_PORT_CONNECTION */
        if (s1h_ctl(addr, 0x23u, 3u, 4u, p, 0u, NULL, mps) < 0) break;       /* SET PORT_RESET */
        uint32_t t = fm1_ms;
        bool rst_ok = false;
        for (;;) {
            if (s1h_ctl(addr, 0xA3u, 0u, 0u, p, 4u, b, mps) >= 4 && (b[2] & 0x10u)) {
                rst_ok = true;
                break;
            }
            if ((uint32_t)(fm1_ms - t) > 500u) break;
            s1h_wait(5u);
        }
        (void)s1h_ctl(addr, 0x23u, 1u, 20u, p, 0u, NULL, mps);               /* CLEAR C_PORT_RESET */
        if (!rst_ok) break;
        if (s1h_ctl(addr, 0xA3u, 0u, 0u, p, 4u, b, mps) < 4) break;
        s1_diag_record_port(&g_s1_diag, p, b);
        if (!(b[0] & 0x02u)) break;                                          /* not enabled */
        s1h_wait(attempt == 0u ? 15u : 60u);                                 /* reset recovery */
        s1h.probed++;
        s1h.next_addr = (uint8_t)(S1H_FIRST_ADDR + p);                       /* unique address per port */
        vuh_dev_t dev;
        uint8_t daddr = 0u, dmps = 8u, dcfg = 1u;
        uint64_t dev_id = 0ULL;
        int pr = s1h_probe_one(1u, p, &dev, &daddr, &dmps, &dcfg, &dev_id);
        if (pr == 1) {
            if (p < 8u) {
                s1h.port_rej_mask    &= (uint8_t)~(1u << p);
                s1h.port_retry_cnt[p] = 0u;
                s1h.port_retry_ms[p]  = 0u;
            }
            return s1h_add_channel(&dev, daddr, p, dev_id);
        }
        if (pr == 3) {
            if (p < 8u) {
                s1h.port_rej_mask    &= (uint8_t)~(1u << p);
                s1h.port_retry_cnt[p] = 0u;
                s1h.port_retry_ms[p]  = 0u;
            }
            return -1; /* MIDI-only device accepted */
        }
        if (pr < 0) {
            if (p < 8u) {
                s1h.port_rej_mask    |= (uint8_t)(1u << p);
                s1h.port_retry_cnt[p] = 0u;
            }
            return -1; /* genuine non-audio device */
        }
        if (attempt == 0u) s1h_wait(60u);
    }
    if (p < 8u) {
        if (s1h.port_retry_cnt[p] < 4u) s1h.port_retry_cnt[p]++;
        if (s1h.port_retry_cnt[p] >= 4u) {
            s1h.port_rej_mask |= (uint8_t)(1u << p);
        } else {
            s1h.port_retry_ms[p] = fm1_ms + 1500u;
            s1_diag_log(&g_s1_diag, fm1_ms, "P%u RETRY %u IN 1.5S",
                        (unsigned)p, (unsigned)s1h.port_retry_cnt[p]);
        }
    }
    return -1;
}

static void s1h_hub_enumerate(uint8_t addr, uint8_t mps, uint8_t cfgval) {
    uint8_t b[16];
    if (s1h_ctl(addr, 0x00u, 9u, cfgval, 0u, 0u, NULL, mps) < 0) return;   /* SET_CONFIGURATION */
    int hr = s1h_ctl(addr, 0xA0u, 6u, 0x2900u, 0u, 9u, b, mps);            /* hub descriptor */
    if (hr < 7) return;
    s1_diag_record_hub(&g_s1_diag, b, (uint8_t)hr);
    uint8_t ports = (b[2] > 7u) ? 7u : b[2];
    uint32_t good = (uint32_t)b[5] * 2u;
    s1_diag_log(&g_s1_diag, fm1_ms, "HUB A%u %uP PWR=%ums", (unsigned)addr, (unsigned)ports, (unsigned)good);
    for (uint8_t p = 1u; p <= ports; p++) (void)s1h_ctl(addr, 0x23u, 3u, 8u, p, 0u, NULL, mps); /* PORT_POWER */
    s1h_wait(((good < 100u) ? 100u : good) + 100u);
    s1h.hub_addr      = addr;
    s1h.hub_mps       = mps;
    s1h.hub_ports     = ports;
    s1h.hub_found     = 1u;
    s1h.port_rej_mask = 0u;
    s1h.idle_hub_port = 1u;
    s1h.idle_hub_ms   = fm1_ms;
    for (uint8_t p = 1u; p <= ports && s1h_sched.n < S1_MAX_CH; p++) (void)s1h_hub_port(p);
}

/* ---------------- ISR: USB frame budget helpers ---------------- */
static inline uint32_t s1h_frame_us(void) {
    return (uint32_t)(fm1_ticks() - s1h.sof_t0) / FM1_TICKS_PER_US;
}

static inline uint32_t s1h_ch_est_us(const s1_ch_cfg_t *c) {
    /* Full-speed 12 Mbps worst-case (~0.9 us/byte incl. bit stuffing) + token/turnaround/hub margin */
    return ((s1_frame_bytes_per_ms(c) + 12u) * 9u) / 10u + 35u;
}

static inline bool s1h_aux_can_start(void) {
    if (s1h_sched.mode != S1_POLL_BULK_EMU) return true;
    if (s1h_sched.n == 0u) return true; /* MIDI-only mode */
    if (!s1h.sof_synced || s1h.sweep_rem != 0u) return false;
    if ((uint8_t)sie_rd(S_FRAME1) != s1h.last_sof_lo) return false; /* new SOF arrived: audio sweep goes first */
    return s1h_frame_us() <= S1H_AUX_START_US;
}

static inline bool s1h_aux_must_abort(void) {
    if (s1h_sched.mode != S1_POLL_BULK_EMU || s1h_sched.n == 0u || !s1h.sof_synced) return false;
    return (s1h_frame_us() >= S1H_AUX_ABORT_US) || ((uint8_t)sie_rd(S_FRAME1) != s1h.last_sof_lo);
}

/* ---------------- ISR: round-robin ISO IN on shared host EP4 ---------------- */
static void s1h_issue(uint8_t idx) {
    const s1_ch_cfg_t *c = &s1h_sched.cfg[idx];
    sie_wr(S_FADDR, c->addr);
    sie_wr(S_INDEX, 4u);
    if (s1h_sched.mode == S1_POLL_BULK_EMU) {
        sie_wr(S1H_S_RXTYPE, (uint32_t)((2u << 4) | c->ep));     /* bulk protocol on the ISO endpoint */
        sie_wr(S1H_S_RXINTERVAL, 0u);                            /* no NAK limit */
        sie_wr(S_RXCSR1, 0xA0u);                                 /* ClrDataTog | ReqPkt in one write */
    } else {
        sie_wr(S1H_S_RXTYPE, (uint32_t)((1u << 4) | c->ep));     /* isochronous */
        sie_wr(S1H_S_RXINTERVAL, c->interval);
        sie_wr(S_RXCSR1, 0x20u);                                 /* ReqPkt */
    }
    s1h.pend_idx   = idx;
    s1h.pend_ticks = 0u;
    s1h.pending    = 1u;
}

static void s1h_finish_and_next(void) {
    s1h.pending = 0u;
    if (s1h_sched.n == 0u) return;
    uint8_t next = s1_sched_next(&s1h_sched);
    if (s1h_sched.mode == S1_POLL_BULK_EMU) {
        /* Poll each channel at most once per 1 ms USB SOF frame, and never cross EOF1 */
        if (s1h.sweep_rem > 0u) s1h.sweep_rem--;
        if (s1h.sweep_rem > 0u &&
            (uint8_t)sie_rd(S_FRAME1) == s1h.last_sof_lo &&
            s1h_frame_us() + s1h_ch_est_us(&s1h_sched.cfg[next]) <= S1H_FRAME_BUDGET_US) {
            s1h_issue(next);
        } else {
            s1h.sweep_rem = 0u;
        }
    } else {
        s1h_issue(next);
    }
}

/* Issue a 4-byte USB-MIDI 1.0 System Real-Time packet (0xF8/0xFA/0xFC) on host EP1..4 */
static void s1h_midi_tx_issue(uint8_t idx, uint8_t rt_byte) {
    s1h_midi_out_t *m = &s1h.midi_out[idx];
    uint8_t *buf = s1h_midi_tx[idx];
    buf[0] = 0x0Fu; /* CIN = 0xF (single-byte System Real-Time) */
    buf[1] = rt_byte;
    buf[2] = 0u;
    buf[3] = 0u;
    sie_wr(S_FADDR, m->addr);
    sie_wr(S_INDEX, m->host_ep);
    sie_wr(S1H_S_TXTYPE, (uint32_t)((m->type << 4) | m->ep));
    sie_wr(S1H_S_TXINTERVAL, (m->type == 3u) ? (m->interval ? m->interval : 1u) : 0u);
    s1h_ep_send(m->host_ep, buf, 4u);
    sie_wr(S_TXCSR1, 0x01u); /* TxPktRdy */
    s1h.midi_tx_idx   = idx;
    s1h.midi_tx_byte  = rt_byte;
    s1h.midi_tx_mode  = 1u;
    s1h.midi_tx_cnt   = 1u;
    s1h.midi_tx_ticks = 0u;
    s1h.midi_tx_pend  = 1u;
}

/* Pack up to min(queued, mps/4, 16) 4-byte UMP events into one USB-MIDI transaction */
static bool s1h_midi_tx_issue_q(uint8_t idx) {
    s1h_midi_out_t *m = &s1h.midi_out[idx];
    uint8_t r = m->q_r;
    uint8_t w = m->q_w;
    uint8_t avail = (uint8_t)(w - r);
    if (avail == 0u) return false;
    uint8_t max_ev = (uint8_t)(m->mps / 4u);
    if (max_ev < 1u) max_ev = 1u;
    if (max_ev > S1H_MIDI_Q_N) max_ev = S1H_MIDI_Q_N;
    uint8_t cnt = (avail < max_ev) ? avail : max_ev;
    uint8_t *buf = s1h_midi_tx[idx];
    for (uint8_t k = 0u; k < cnt; k++) {
        uint32_t ump = m->q[(uint8_t)(r + k) & S1H_MIDI_Q_MASK];
        buf[k * 4u + 0u] = (uint8_t)(ump & 0xFFu);
        buf[k * 4u + 1u] = (uint8_t)((ump >> 8) & 0xFFu);
        buf[k * 4u + 2u] = (uint8_t)((ump >> 16) & 0xFFu);
        buf[k * 4u + 3u] = (uint8_t)((ump >> 24) & 0xFFu);
    }
    sie_wr(S_FADDR, m->addr);
    sie_wr(S_INDEX, m->host_ep);
    sie_wr(S1H_S_TXTYPE, (uint32_t)((m->type << 4) | m->ep));
    sie_wr(S1H_S_TXINTERVAL, (m->type == 3u) ? (m->interval ? m->interval : 1u) : 0u);
    s1h_ep_send(m->host_ep, buf, (uint32_t)cnt * 4u);
    sie_wr(S_TXCSR1, 0x01u); /* TxPktRdy */
    s1h.midi_tx_idx   = idx;
    s1h.midi_tx_mode  = 2u;
    s1h.midi_tx_cnt   = cnt;
    s1h.midi_tx_ticks = 0u;
    s1h.midi_tx_pend  = 1u;
    return true;
}

static uint8_t s1h_midi_find_next_rt_target(uint8_t start_idx) {
    for (uint8_t i = start_idx; i < S1H_MAX_MIDI_OUT; i++) {
        if (s1h.midi_out[i].used && !s1h.midi_out[i].disabled &&
            s1h.midi_out[i].ep_inited && s1h.midi_out[i].clk_en) {
            return i;
        }
    }
    return S1H_MAX_MIDI_OUT;
}

static uint8_t s1h_midi_find_next_q_target(uint8_t start_idx) {
    for (uint8_t off = 0u; off < S1H_MAX_MIDI_OUT; off++) {
        uint8_t i = (uint8_t)((start_idx + off) % S1H_MAX_MIDI_OUT);
        const s1h_midi_out_t *m = &s1h.midi_out[i];
        if (m->used && !m->disabled && m->ep_inited && (m->q_r != m->q_w)) {
            return i;
        }
    }
    return S1H_MAX_MIDI_OUT;
}

static void s1h_midi_tx_next_target(uint8_t start_idx, uint8_t rt_byte) {
    uint8_t nxt = s1h_midi_find_next_rt_target(start_idx);
    if (nxt < S1H_MAX_MIDI_OUT) {
        s1h_midi_tx_issue(nxt, rt_byte);
        return;
    }
    s1h.midi_tx_pend   = 0u;
    s1h.midi_tx_resume = 0u;
    s1h.midi_tx_mode   = 0u;
}

/* Poll/advance safe USB-MIDI clock & channel-voice TX ONLY in idle bus gaps between audio sweeps */
static bool s1h_midi_isr_service(void) {
    /* 1. Generate continuous 24 PPQN MIDI Clock (0xF8) whenever MIDI CLK is ON,
     *    so connected synths/loopers track BPM live even while transport is stopped.
     *    At 20 kHz ISR rate: 20000 * bpm / 50000 = 24 * bpm / 60 Hz. */
    if (s1h.midi_clk_on && s1h.midi_out_n > 0u) {
        uint16_t bpm = g_s1_mixer.bpm;
        if (bpm < S1_BPM_MIN) bpm = S1_BPM_MIN;
        if (bpm > S1_BPM_MAX) bpm = S1_BPM_MAX;
        s1h.clk_acc += (uint32_t)bpm;
        if (s1h.clk_acc >= 50000u) {
            s1h.clk_acc -= 50000u;
            s1h_midi_queue_rt(0xF8u);
        }
    } else {
        s1h.clk_acc = 0u;
    }

    /* 2. Complete an in-flight MIDI OUT transfer (per felucca-bsp usb_host.c) */
    if (s1h.midi_tx_pend) {
        s1h_midi_out_t *m = &s1h.midi_out[s1h.midi_tx_idx];
        sie_wr(S_INDEX, m->host_ep);
        uint32_t csr = sie_rd(S_TXCSR1);
        m->last_csr = (uint8_t)csr;
        bool done_tx = false;
        bool ok_tx = false;
        bool hard_err = false;
        if (csr & 0x20u) { /* RxStall -> quarantine cleanly */
            sie_wr(S_TXCSR1, 0x08u);
            sie_wr(S_TXCSR1, 0u);
            m->errs = 3u;
            m->disabled = 1u;
            done_tx = true;
            hard_err = true;
        } else if (csr & 0x84u) { /* Error (0x04) / NAKTimeout (0x80) */
            sie_wr(S_TXCSR1, 0x08u);
            sie_wr(S_TXCSR1, 0u);
            if (++m->errs >= 3u) m->disabled = 1u;
            done_tx = true;
            hard_err = true;
        } else if (!(csr & 0x03u)) { /* TxPktRdy & FIFONotEmpty both clear -> ACKed! */
            m->errs = 0u;
            m->sent++;
            done_tx = true;
            ok_tx = true;
        } else {
            bool eof_abort = s1h_aux_must_abort();
            if (eof_abort || ++s1h.midi_tx_ticks >= 50u) {
                /* EOF1 guard or 2.5 ms timeout: abort cleanly; EOF1 retries queued events next SOF */
                sie_wr(S_TXCSR1, 0x08u);
                sie_wr(S_TXCSR1, 0u);
                if (!eof_abort) {
                    if (++m->errs >= 3u) m->disabled = 1u;
                    hard_err = true;
                }
                done_tx = true;
            }
        }
        if (done_tx) {
            if (s1h.midi_tx_mode == 2u) {
                if (ok_tx) {
                    m->q_r = (uint8_t)(m->q_r + s1h.midi_tx_cnt);
                    RING_PUBLISH();
                } else if (hard_err && m->disabled) {
                    m->q_r = m->q_w;
                }
                s1h.midi_tx_pend   = 0u;
                s1h.midi_tx_resume = 0u;
                s1h.midi_tx_mode   = 0u;
                s1h.midi_tx_rr     = (uint8_t)((s1h.midi_tx_idx + 1u) % S1H_MAX_MIDI_OUT);
                if (s1h_aux_can_start()) {
                    if (s1h.midi_clk_on && s1h.rt_r != s1h.rt_w) {
                        uint8_t rt = s1h.rt_q[s1h.rt_r];
                        s1h.rt_r = (uint8_t)((s1h.rt_r + 1u) & 7u);
                        s1h_midi_tx_next_target(0u, rt);
                        return s1h.midi_tx_pend != 0u;
                    }
                    uint8_t qnxt = s1h_midi_find_next_q_target(s1h.midi_tx_rr);
                    if (qnxt < S1H_MAX_MIDI_OUT) {
                        (void)s1h_midi_tx_issue_q(qnxt);
                        return true;
                    }
                }
                return false;
            }

            /* Mode 1: realtime broadcast across remaining clock-enabled targets */
            uint8_t nxt = s1h_midi_find_next_rt_target((uint8_t)(s1h.midi_tx_idx + 1u));
            if (nxt < S1H_MAX_MIDI_OUT) {
                if (s1h_aux_can_start()) {
                    s1h_midi_tx_issue(nxt, s1h.midi_tx_byte);
                    return true;
                }
                s1h.midi_tx_pend   = 0u;
                s1h.midi_tx_idx    = nxt;
                s1h.midi_tx_resume = 1u;
                return false; /* yield immediately so a new SOF audio sweep can start */
            }
            s1h.midi_tx_pend   = 0u;
            s1h.midi_tx_resume = 0u;
            s1h.midi_tx_mode   = 0u;
            if (s1h_aux_can_start()) {
                uint8_t qnxt = s1h_midi_find_next_q_target(s1h.midi_tx_rr);
                if (qnxt < S1H_MAX_MIDI_OUT) {
                    (void)s1h_midi_tx_issue_q(qnxt);
                    return true;
                }
            }
            return false;
        }
        return true;
    }

    /* 3. Start/resume MIDI TX only when audio RX & hub EP0 are idle, within frame budget, and not pausing */
    if (!s1h.pause_req && !s1h.pending && s1h.hp_stage == 0u && s1h_aux_can_start()) {
        if (s1h.midi_tx_resume) {
            s1h.midi_tx_resume = 0u;
            if (s1h.midi_clk_on && s1h.midi_out_n > 0u) {
                uint8_t nxt = s1h_midi_find_next_rt_target(s1h.midi_tx_idx);
                if (nxt < S1H_MAX_MIDI_OUT) {
                    s1h_midi_tx_issue(nxt, s1h.midi_tx_byte);
                    return true;
                }
            }
        } else if (s1h.rt_r != s1h.rt_w) {
            uint8_t rt = s1h.rt_q[s1h.rt_r];
            s1h.rt_r = (uint8_t)((s1h.rt_r + 1u) & 7u);
            if (s1h.midi_clk_on && s1h.midi_out_n > 0u) {
                s1h_midi_tx_next_target(0u, rt);
                if (s1h.midi_tx_pend != 0u) return true;
            }
        }
        if (s1h.midi_out_n > 0u) {
            uint8_t qnxt = s1h_midi_find_next_q_target(s1h.midi_tx_rr);
            if (qnxt < S1H_MAX_MIDI_OUT) {
                (void)s1h_midi_tx_issue_q(qnxt);
                return true;
            }
        }
    }
    return false;
}

/* Non-blocking 3-stage ISR EP0 hub GET_PORT_STATUS poller (1 stage per 1 ms idle gap) */
static bool s1h_hub_poll_isr_service(void) {
    if (s1h.hp_stage == 1u || s1h.hp_stage == 3u || s1h.hp_stage == 5u) {
        sie_wr(S_INDEX, 0u);
        uint32_t v = sie_rd(S_CSR0);
        if (v & 0x14u) {
            sie_wr(S_CSR0, 0u);
            s1h.hp_stage = 0u;
            s1h.hp_req   = 0u;
            RING_PUBLISH();
            s1h.hp_done  = 2u;
            return false;
        }
        if (s1h.hp_stage == 1u) {
            if (!(v & 0x02u)) {
                s1h.hp_stage = 2u;
                return false;
            }
        } else if (s1h.hp_stage == 3u) {
            if (v & 0x01u) {
                uint32_t n = sie_rd(S_COUNT0);
                fm1_usb_rx_sync();
                for (uint32_t i = 0u; i < 4u && i < n; i++) s1h.hp_buf[i] = ep0buf[i];
                sie_wr(S_CSR0, 0u);
                if (n < 4u) {
                    s1h.hp_stage = 0u;
                    s1h.hp_req   = 0u;
                    RING_PUBLISH();
                    s1h.hp_done  = 2u;
                } else {
                    s1h.hp_stage = 4u;
                }
                return false;
            }
        } else {
            /* hp_stage == 5: STATUS OUT */
            if (!(v & 0x02u)) {
                s1h.hp_stage = 0u;
                s1h.hp_req   = 0u;
                RING_PUBLISH();
                s1h.hp_done  = 1u;
                return false;
            }
        }
        bool eof_abort = s1h_aux_must_abort();
        if (eof_abort || ++s1h.hp_ticks >= 24u) {
            sie_wr(S_CSR0, 0u);
            s1h.hp_stage = 0u;
            s1h.hp_req   = 0u;
            RING_PUBLISH();
            s1h.hp_done  = eof_abort ? 3u : 2u;
            return false;
        }
        return true;
    }

    if (!s1h.pause_req && !s1h.pending && !s1h.midi_tx_pend && !s1h.midi_tx_resume &&
        (s1h.hp_req || s1h.hp_stage == 2u || s1h.hp_stage == 4u) && s1h_aux_can_start()) {
        uint8_t cur_sof = (s1h_sched.mode == S1_POLL_BULK_EMU) ? s1h.last_sof_lo : (uint8_t)sie_rd(S_FRAME1);
        if (s1h.hp_last_sof == cur_sof) return false;
        if (s1h.hp_req && s1h.hp_stage == 0u) {
            sie_wr(S_FADDR, s1h.hub_addr);
            sie_wr(S_INDEX, 0u);
            if ((sie_rd(S_CSR0) & 0x15u) != 0u) sie_wr(S_CSR0, 0u);
            ep0buf[0] = 0xA3u;
            ep0buf[1] = 0u;
            ep0buf[2] = 0u;
            ep0buf[3] = 0u;
            ep0buf[4] = s1h.hp_port;
            ep0buf[5] = 0u;
            ep0buf[6] = 4u;
            ep0buf[7] = 0u;
            fm1_usb_ep0_send(ep0buf, 8u);
            sie_wr(S_CSR0, 0x0Au); /* SetupPkt | TxPktRdy */
            s1h.hp_stage    = 1u;
            s1h.hp_ticks    = 0u;
            s1h.hp_last_sof = cur_sof;
            return true;
        }
        if (s1h.hp_stage == 2u) {
            sie_wr(S_FADDR, s1h.hub_addr);
            sie_wr(S_INDEX, 0u);
            sie_wr(S_CSR0, 0x20u); /* ReqPkt */
            s1h.hp_stage    = 3u;
            s1h.hp_ticks    = 0u;
            s1h.hp_last_sof = cur_sof;
            return true;
        }
        if (s1h.hp_stage == 4u) {
            sie_wr(S_FADDR, s1h.hub_addr);
            sie_wr(S_INDEX, 0u);
            sie_wr(S_CSR0, 0x42u); /* StatusPkt | TxPktRdy */
            s1h.hp_stage    = 5u;
            s1h.hp_ticks    = 0u;
            s1h.hp_last_sof = cur_sof;
            return true;
        }
    }
    return false;
}

/* TIMER5 (20 kHz) */
static void s1h_isr_poll(void) {
    if (!s1h.on || !s1h.run) return;

    /* Clean idle-gap handoff FIRST (even if schedule became empty while paused/stopping) */
    if (s1h.pause_req &&
        ((s1h_sched.n == 0u && s1h.midi_out_n == 0u) ||
         (!s1h.pending && !s1h.midi_tx_pend &&
          s1h.hp_stage != 1u && s1h.hp_stage != 3u && s1h.hp_stage != 5u &&
          (s1h_sched.mode != S1_POLL_BULK_EMU || s1h.sweep_rem == 0u)))) {
        if (s1h.hp_stage != 0u) {
            sie_wr(S_INDEX, 0u);
            sie_wr(S_CSR0, 0u);
            s1h.hp_stage = 0u;
            s1h.hp_req   = 0u;
            s1h.hp_done  = 0u;
        }
        s1h.run = 0u;
        RING_PUBLISH();
        return;
    }

    if (s1h_sched.n == 0u && s1h.midi_out_n == 0u) return;
    s1h.isr_ticks++;
    if (!fm1_usb_line()) {
        if (++s1h.line_idle >= S1H_LINE_IDLE_TK) { s1h.run = 0u; s1h.fault = 1u; }   /* ~16 ms of SE0: unplugged */
        return;
    }
    s1h.line_idle = 0u;

    /* Service in-flight MIDI TX / hub EP0 stage or advance BPM clock accumulator */
    if (s1h_midi_isr_service()) return;
    if (s1h_hub_poll_isr_service()) return;
    if (s1h_sched.n == 0u) return;

    /* In BULK-EMU mode, start a fresh round-robin sweep of all occupied slots on each 1 ms SOF */
    if (s1h_sched.mode == S1_POLL_BULK_EMU && !s1h.pending && s1h.sweep_rem == 0u) {
        uint8_t fno = (uint8_t)sie_rd(S_FRAME1);
        if (fno != s1h.last_sof_lo) {
            s1h.last_sof_lo     = fno;
            s1h.sof_t0          = fm1_ticks();
            s1h.sof_synced      = 1u;
            s1h.sof_stall_ticks = 0u;
            s1h_sched.cur       = s1_sched_first(&s1h_sched);
            s1h.sweep_rem       = s1h_sched.n;
        } else {
            if (s1h_frame_us() >= S1H_SOF_STALL_US) { /* ~25 ms with frozen S_FRAME1 -> babble/session drop */
                s1h.run   = 0u;
                s1h.fault = 2u;
                RING_PUBLISH();
            }
            return;
        }
    }

    /* Up to 4 completions per tick so multi-channel sweeps finish within one 1 ms frame */
    for (uint32_t guard = 0; guard < 4u; guard++) {
        if (!s1h.pending) {
            if (s1h_sched.mode == S1_POLL_BULK_EMU && s1h.sweep_rem == 0u) return;
            s1h_issue(s1h_sched.cur);
            return;
        }
        uint8_t idx = s1h.pend_idx;
        sie_wr(S_INDEX, 4u);
        uint32_t csr = sie_rd(S_RXCSR1);
        if (csr & 0x01u) {                                       /* RxPktRdy */
            uint32_t n = sie_rd(S_RXCOUNT1) | (sie_rd(S_RXCOUNT2) << 8);
            if (n > S1H_RX_CAP) n = S1H_RX_CAP;
            fm1_usb_rx_sync();
            s1_on_packet(&s1h_sched, idx, s1h_rx, n, fm1_ms);
            if (n > 0u) {
                const s1_ch_cfg_t *mc = &s1h_sched.cfg[idx];
                s1_mixer_push_pcm(&g_s1_mixer, idx, s1h_rx, n, mc->channels, mc->subframe);
            }
            sie_wr(S_RXCSR1, 0x10u);                             /* FlushFIFO */
            if (s1h.tr_n < 8u) {
                uint8_t c_fl = (uint8_t)sie_rd(S_RXCSR1);
                sie_wr(S_RXCSR1, 0x00u);                         /* explicit clear RxPktRdy */
                uint8_t c_z  = (uint8_t)sie_rd(S_RXCSR1);
                s1h_finish_and_next();
                sie_wr(S_INDEX, 4u);
                uint8_t c_rq = (uint8_t)sie_rd(S_RXCSR1);
                uint8_t ti = s1h.tr_n++;
                s1h.tr[ti].us      = fm1_ticks() / FM1_TICKS_PER_US;
                s1h.tr[ti].cnt     = (uint16_t)n;
                s1h.tr[ti].csr_in  = (uint8_t)csr;
                s1h.tr[ti].csr_fl  = c_fl;
                s1h.tr[ti].csr_z   = c_z;
                s1h.tr[ti].csr_req = c_rq;
                s1h.tr[ti].s0      = (n >= 2u) ? (uint16_t)((uint16_t)s1h_rx[0] | ((uint16_t)s1h_rx[1] << 8)) : 0u;
            } else {
                sie_wr(S_RXCSR1, 0x00u);                         /* explicit clear RxPktRdy */
                s1h_finish_and_next();
            }
            continue;
        }
        if (csr & 0x40u) {                                       /* RxStall */
            g_s1_diag.isr_last_csr_err = csr;
            s1_on_error(&s1h_sched, idx, S1_ERR_STALL);
            if (!s1h.hotplug_busy && s1h_sched.st[idx].consec_errs >= S1H_DEAD_ERR_THRESH) s1h.dead_ch_mask |= (uint8_t)(1u << idx);
            sie_wr(S_RXCSR1, 0u);
            s1h_finish_and_next();
            continue;
        }
        if (csr & 0x0Cu) {                                       /* Error / DataError(ISO) / NAK timeout(bulk) */
            g_s1_diag.isr_last_csr_err = csr;
            s1_on_error(&s1h_sched, idx, (csr & 0x04u) ? S1_ERR_NORESP : S1_ERR_DATA);
            if (!s1h.hotplug_busy && s1h_sched.st[idx].consec_errs >= S1H_DEAD_ERR_THRESH) s1h.dead_ch_mask |= (uint8_t)(1u << idx);
            sie_wr(S_RXCSR1, 0x10u);
            sie_wr(S_RXCSR1, 0u);
            s1h_finish_and_next();
            continue;
        }
        if (s1h_sched.mode == S1_POLL_BULK_EMU) {
            bool eof_hit = (s1h_frame_us() >= S1H_FRAME_ABORT_US) || ((uint8_t)sie_rd(S_FRAME1) != s1h.last_sof_lo);
            if (eof_hit || ++s1h.pend_ticks >= 16u) {
                s1_on_error(&s1h_sched, idx, S1_ERR_TIMEOUT);
                if (!s1h.hotplug_busy && s1h_sched.st[idx].consec_errs >= S1H_DEAD_ERR_THRESH) s1h.dead_ch_mask |= (uint8_t)(1u << idx);
                sie_wr(S_RXCSR1, 0u);                            /* drop ReqPkt */
                sie_wr(S_RXCSR1, 0x10u);
                if (eof_hit) {
                    s1h.pending   = 0u;
                    s1h.sweep_rem = 0u;
                    return;
                }
                s1h_finish_and_next();
                continue;
            }
        } else if (++s1h.pend_ticks >= S1H_TXN_TIMEOUT_TK) {
            s1_on_error(&s1h_sched, idx, S1_ERR_TIMEOUT);
            if (!s1h.hotplug_busy && s1h_sched.st[idx].consec_errs >= S1H_DEAD_ERR_THRESH) s1h.dead_ch_mask |= (uint8_t)(1u << idx);
            sie_wr(S_RXCSR1, 0u);                                /* drop ReqPkt */
            sie_wr(S_RXCSR1, 0x10u);
            s1h_finish_and_next();
            continue;
        }
        return;                                                  /* still in flight */
    }
}

/* ---------------- main loop: lifecycle ---------------- */
static void s1h_configure_streaming_eps(bool reset_stats) {
    uint32_t ep_mask = (1u << 4);
    for (uint8_t i = 0; i < S1H_MAX_MIDI_OUT; i++) {
        if (!s1h.midi_out[i].used || s1h.midi_out[i].disabled) continue;
        uint8_t hep = s1h.midi_out[i].host_ep;
        if (reset_stats || !s1h.midi_out[i].ep_inited) {
            sie_wr(S_INDEX, hep);
            s1h_ep_txbuf(hep, s1h_midi_tx[i]);
            sie_wr(S_TXMAXP, 0xFFu);
            sie_wr(S_TXCSR1, 0x48u); /* ClrDataTog | FlushFIFO (only on fresh EP start) */
            sie_wr(S_TXCSR2, 0x20u); /* MODE: TX half of bidirectional host endpoint! */
            s1h.midi_out[i].ep_inited = 1u;
        }
        ep_mask |= (1u << hep);
    }
    sie_wr(S_INDEX, 4u);
    fm1_usb_ep4_rxbuf(s1h_rx);
    sie_wr(S_RXMAXP, 0xFFu);
    sie_wr(S_RXCSR1, 0x90u);                                     /* ClrDataTog | FlushFIFO */
    sie_wr(S_RXCSR2, 0u);
    fm1_usb_ep_enable(ep_mask);
    if (reset_stats) {
        s1_sched_reset_stats(&s1h_sched, fm1_ms);
        s1h.tr_n      = 0u;
        s1h.tr_logged = 0u;
    }
    s1h_sched.cur     = s1_sched_first(&s1h_sched);
    s1h.pending       = 0u;
    s1h.sweep_rem     = 0u;
    s1h.midi_tx_pend  = 0u;
    s1h.midi_tx_resume = 0u;
    s1h.midi_tx_mode  = 0u;
    s1h.midi_tx_cnt   = 0u;
    s1h.hp_stage      = 0u;
    s1h.hp_req        = 0u;
    s1h.hp_done       = 0u;
    s1h.pause_req     = 0u;
    s1h.rt_r          = s1h.rt_w;
    s1h.clk_acc       = 0u;
    s1h.last_sof_lo     = (uint8_t)sie_rd(S_FRAME1);
    s1h.sof_t0          = fm1_ticks();
    s1h.sof_synced      = 0u;
    s1h.hp_last_sof     = s1h.last_sof_lo;
    s1h.sof_stall_ticks = 0u;
    s1h.line_idle       = 0u;
    s1h.fault           = 0u;
    RING_PUBLISH();
    s1h.run = 1u;
}

static void s1h_start_streaming(void) {
    s1h_configure_streaming_eps(true);
}

static void s1h_resume_streaming(void) {
    s1h_configure_streaming_eps(false);
}

/* Handle selective hub port plug/unplug GAPLESSLY while surviving channels keep streaming!
 * Individual EP0 transfers auto-lock the SIE for <1 ms inside s1h_ctl(), while all s1h_wait()
 * debounce/reset delays run with s1h.run == 1 so live audio stays 100% uninterrupted. */
static void s1h_handle_hub_change(uint8_t chg_bits) {
    if (!s1h.hub_found || !s1h.hub_ports) return;
    s1h.hotplug_busy = 1u;

    uint8_t b[4], addr = s1h.hub_addr, mps = s1h.hub_mps;
    for (uint8_t p = 1u; p <= s1h.hub_ports; p++) {
        if (!(chg_bits & (1u << p))) continue;
        int gr = s1h_ctl(addr, 0xA3u, 0u, 0u, p, 4u, b, mps);
        if (gr < 4) {
            s1h.hub_ctl_errs++;
            s1_diag_log(&g_s1_diag, fm1_ms, "HUB CTL ERR %d (%u)", gr, (unsigned)s1h.hub_ctl_errs);
            if (s1h.hub_ctl_errs >= 4u) {
                s1h.hub_ctl_errs    = 0u;
                s1h.hub_soft_aborts = 0u;
                s1h.run   = 0u;
                s1h.fault = 3u;
                RING_PUBLISH();
                s1_diag_log(&g_s1_diag, fm1_ms, "HUB AUTO-RECOVER");
                s1h.hotplug_busy = 0u;
                return;
            }
            continue;
        }
        s1h.hub_ctl_errs    = 0u;
        s1h.hub_soft_aborts = 0u;
        s1_diag_record_port(&g_s1_diag, p, b);
        if (b[2] & 1u) (void)s1h_ctl(addr, 0x23u, 1u, 16u, p, 0u, NULL, mps); /* C_PORT_CONNECTION */
        if (b[2] & 2u) (void)s1h_ctl(addr, 0x23u, 1u, 17u, p, 0u, NULL, mps); /* C_PORT_ENABLE */

        int existing = s1_sched_find_port(&s1h_sched, p);
        if (!(b[0] & 0x01u)) {
            /* Port disconnected: cleanly remove only this port's channel & MIDI slot */
            if (p < 8u) {
                s1h.port_rej_mask    &= (uint8_t)~(1u << p);
                s1h.port_retry_cnt[p] = 0u;
                s1h.port_retry_ms[p]  = 0u;
            }
            bool was_run = s1h_bus_lock();
            if (existing >= 0) s1h_remove_channel((uint8_t)existing);
            else s1h_remove_midi_port(p);
            s1h_bus_unlock(was_run);
            s1_diag_log(&g_s1_diag, fm1_ms, "HOT UNPLUG P%u (CH=%u)", (unsigned)p, (unsigned)s1h_sched.n);
        } else if (!(b[1] & 0x02u)) {
            if ((b[0] & 0x02u) && (existing >= 0 || s1h_has_midi_port(p))) {
                /* Already connected, enabled & streaming: ignore stray change flag */
                continue;
            }
            /* New full-speed device plugged into Port p:
             * 1. Keep audio playing cleanly during the 150 ms contact/power debounce.
             * 2. Hold the Full-Speed hub bus quiet ONLY across PORT_RESET + Address-0 enum
             *    (~60-80 ms total) so the hub's repeater never hangs on concurrent traffic! */
            if (existing >= 0 || s1h_has_midi_port(p)) {
                bool was_run = s1h_bus_lock();
                if (existing >= 0) s1h_remove_channel((uint8_t)existing);
                else s1h_remove_midi_port(p);
                s1h_bus_unlock(was_run);
            }
            s1h_wait(150u); /* audio keeps streaming during debounce! */
            bool was_run = s1h_bus_lock();
            int slot = s1h_hub_port(p);
            s1h_init_new_midi_eps_locked();
            s1h_bus_unlock(was_run);
            if (slot >= 0) {
                s1_diag_log(&g_s1_diag, fm1_ms, "HOT PLUG P%u -> CH%u", (unsigned)p, (unsigned)(slot + 1));
            } else {
                s1_diag_log(&g_s1_diag, fm1_ms, "HOT PLUG P%u (NO AUDIO)", (unsigned)p);
            }
        }
    }
    s1h.hotplug_busy = 0u;
    s1h.dead_ch_mask = 0u;

    if (s1h_sched.n > 0u || s1h_midi_active_count() > 0u) {
        snprintf(s1h.last_err, sizeof(s1h.last_err), "OK");
        if (!s1h.run) {
            s1h_resume_streaming();
        }
    } else {
        s1h.run = 0u;
        RING_PUBLISH();
        snprintf(s1h.last_err, sizeof(s1h.last_err), "HUB: NO AUDIO DEVS");
        s1h.idle_hub_ms   = fm1_ms;
        s1h.idle_hub_port = 1u;
    }
}

static void s1h_host_up(void) {
    usb.timeouts = 0u;
    fm1_usb_reset();
    s1h_wait(25u);
    fm1_usb_host_attach(ep0buf);
    s1h_wait(25u);
    sie_wr(S_INTRUSBE, 0u);
    sie_wr(S_INTRTX1E, 0u);
    sie_wr(S_INTRTX2E, 0u);
    sie_wr(S_INTRRX1E, 0u);
    sie_wr(S_INTRRX2E, 0u);
    fm1_usb_ep_enable(0x1Fu);
    sie_wr(S_FADDR, 0u);
    sie_wr(S1H_S_DEVCTL, 0x03u);                                 /* session + host request */
    s1h.seen = 0u;
    s1h.line_idle = 0u;
    s1h.hub_ctl_errs    = 0u;
    s1h.hub_soft_aborts = 0u;
    s1h.root_retries = 0u;
}

static void s1h_enumerate_all(void) {
    s1_poll_mode_t mode = s1h_sched.mode;
    s1h_mixer_clear_all();
    s1_sched_init(&s1h_sched, mode);
    s1_on_usb_ch_removed();
    s1_diag_clear_enum(&g_s1_diag);
    s1h.hub_found     = 0u;
    s1h.hub_ports     = 0u;
    s1h.pause_req     = 0u;
    s1h.dead_ch_mask  = 0u;
    s1h.port_rej_mask   = 0u;
    s1h.hub_ctl_errs    = 0u;
    s1h.hub_soft_aborts = 0u;
    memset(s1h.port_retry_cnt, 0, sizeof(s1h.port_retry_cnt));
    memset(s1h.port_retry_ms, 0, sizeof(s1h.port_retry_ms));
    s1h.probed        = 0u;
    s1h.rejected      = 0u;
    s1h.midi_out_n    = 0u;
    memset(s1h.midi_out, 0, sizeof(s1h.midi_out));
    if (sie_rd(S1H_S_DEVCTL) & 0x20u) {                          /* low-speed root device */
        snprintf(s1h.last_err, sizeof(s1h.last_err), "LOW-SPEED DEV");
        s1_diag_log(&g_s1_diag, fm1_ms, "ENUM: LOW-SPEED DEV");
        s1h.tried = 1u;
        return;
    }
    for (uint32_t t = 0u; t < S1H_ROOT_TRIES; t++) {
        sie_wr(S_POWER, 0x08u);                                  /* bus reset */
        s1h_wait(50u);
        sie_wr(S_POWER, 0u);
        s1h_wait(100u << t);
        s1h.next_addr = S1H_FIRST_ADDR;
        s1h.answered  = 0u;
        vuh_dev_t dev;
        uint8_t addr = 0u, mps = 8u, cfgval = 1u;
        uint64_t dev_id = 0ULL;
        int r = s1h_probe_one(0u, 0u, &dev, &addr, &mps, &cfgval, &dev_id);
        if (r == 2) {
            s1h_hub_enumerate(addr, mps, cfgval);
            break;
        }
        if (r == 1) {
            s1h_add_channel(&dev, addr, 0u, dev_id);
            break;
        }
        if (s1h.answered) break;
    }
    if (s1h_sched.n || s1h.midi_out_n) {
        s1h.tried        = 1u;
        s1h.root_retries = 0u;
        snprintf(s1h.last_err, sizeof(s1h.last_err), "OK");
        s1_diag_log(&g_s1_diag, fm1_ms, "ENUM OK CH=%u MIDI=%u PRB=%u SKIP=%u",
                    (unsigned)s1h_sched.n, (unsigned)s1h.midi_out_n,
                    (unsigned)s1h.probed, (unsigned)s1h.rejected);
        s1h_start_streaming();
    } else {
        if (s1h.hub_found) {
            s1h.root_retries = 0u;
            s1h.tried = 1u;
            snprintf(s1h.last_err, sizeof(s1h.last_err), "HUB: NO AUDIO DEVS");
        } else if (s1h.answered) {
            s1h.root_retries = 0u;
            s1h.tried = 1u;
            snprintf(s1h.last_err, sizeof(s1h.last_err), "NO UAC1 AUDIO");
        } else if (s1h.root_retries < 5u) {
            s1h.root_retries++;
            s1h.tried = 0u;
            s1h.retry_ms = fm1_ms + 2000u;
            snprintf(s1h.last_err, sizeof(s1h.last_err), "NO ANSWER (%u)", (unsigned)s1h.root_retries);
        } else {
            s1h.tried = 1u;
            snprintf(s1h.last_err, sizeof(s1h.last_err), "NO ANSWER");
        }
        s1_diag_log(&g_s1_diag, fm1_ms, "ENUM FAIL: %s", s1h.last_err);
    }
}

static void s1h_switch(uint32_t on) {
    if (!usb.detached) {
        s1h.want = on ? 1u : 0u;
        if (on) s1h.auto_dev = 0u;
    }
}

static void s1h_set_role(s1_usb_role_t role) {
    s1h.role = role;
    s1h.auto_dev = 0u;
    if (role == S1_USB_ROLE_DEVICE) {
        s1h_switch(0u);
    } else {
        s1h_switch(1u);
    }
}

static uint32_t s1h_active(void) { return s1h.on; }

static void s1h_detach(void) {
    s1h.run         = 0u;
    s1h.want        = 0u;
    s1h.on          = 0u;
    s1h.drp_probing = 0u;
    s1h.auto_dev    = 0u;
    s1h_mixer_clear_all();
    RING_PUBLISH();
}

static void s1h_drp_restore_host(void) {
    usb.up        = 0u;
    usb.config    = 0u;
    usb.suspended = 0u;
    RING_PUBLISH();
    fm1_usb_off();
    s1h.drp_probing = 0u;
    s1h.on          = 1u;
    RING_PUBLISH();
    s1h_host_up();
    uint32_t now_after = fm1_ms;
    s1h.t_ms        = now_after - 20u;
    s1h.retry_ms    = now_after;
    s1h.drp_next_ms = now_after + S1H_DRP_IDLE_MS;
}

/* Force a full bus reset + re-enumeration (GLO button or RPC) */
static void s1h_rescan(void) {
    if (!s1h.on) {
        if (s1h.role != S1_USB_ROLE_DEVICE) s1h_switch(1u);
        return;
    }
    s1h.run = 0u;
    s1h.pause_req = 0u;
    s1h.root_retries = 0u;
    RING_PUBLISH();
    s1h_mixer_clear_all();
    s1h_host_up();
    s1h.tried = 0u;
    s1h.retry_ms = fm1_ms + 300u;
    s1h.drp_next_ms = fm1_ms + S1H_DRP_IDLE_MS;
}

static void s1h_set_mode(s1_poll_mode_t m) {
    uint8_t was = s1h.run;
    s1h.run = 0u;
    RING_PUBLISH();
    s1h_sched.mode = m;
    if (was) {
        s1h.pending         = 0u;
        s1h.sweep_rem       = 0u;
        s1h.midi_tx_pend    = 0u;
        s1h.midi_tx_resume  = 0u;
        s1h.midi_tx_mode    = 0u;
        s1h.midi_tx_cnt     = 0u;
        s1h.sof_stall_ticks = 0u;
        s1h.last_sof_lo     = (uint8_t)sie_rd(S_FRAME1);
        s1h.sof_t0          = fm1_ticks();
        s1h.sof_synced      = 0u;
        s1h.tr_n        = 0u;
        s1h.tr_logged   = 0u;
        sie_wr(S_INDEX, 4u);
        sie_wr(S_RXCSR1, 0u);
        sie_wr(S_RXCSR1, 0x90u);
        s1_sched_reset_stats(&s1h_sched, fm1_ms);
        RING_PUBLISH();
        s1h.run = 1u;
    }
}

static void s1h_task(uint32_t now) {
    if (usb.detached) return;

    /* Active Idle-Host -> PC Device Dual-Role Auto-Probe window */
    if (s1h.drp_probing) {
        if (!s1h.want || s1h.role == S1_USB_ROLE_DEVICE) {
            s1h.drp_probing = 0u;
            s1h.on          = 0u;
            RING_PUBLISH();
            return;
        }
        if (s1h.role == S1_USB_ROLE_HOST) {
            s1h_drp_restore_host();
            return;
        }
        if (usb.config != 0u) {
            /* PC host enumerated SUM-1! Stay in Device mode so user can flash firmware over USB */
            s1h.drp_probing = 0u;
            s1h.want        = 0u;
            s1h.on          = 0u;
            s1h.auto_dev    = 1u;
            s1h.dev_lost_ms = 0u;
            RING_PUBLISH();
            snprintf(s1h.last_err, sizeof(s1h.last_err), "PC DEVICE");
            s1_diag_log(&g_s1_diag, now, "USB DRP -> PC DEVICE");
            return;
        }
        if (usb.resets != s1h.drp_resets0 || usb.setups != s1h.drp_setups0) {
            uint32_t max_end  = s1h.drp_start_ms + S1H_DRP_EXTEND_MS;
            uint32_t want_end = now + 500u;
            if ((int32_t)(want_end - max_end) > 0) want_end = max_end;
            if ((int32_t)(want_end - s1h.drp_end_ms) > 0) s1h.drp_end_ms = want_end;
        }
        if (!usb.up || (int32_t)(now - s1h.drp_end_ms) >= 0) {
            s1h_drp_restore_host();
        }
        return;
    }

    /* If we entered PC Device mode via AUTO, automatically return to Host when PC unplugs */
    if (s1h.auto_dev && s1h.role == S1_USB_ROLE_AUTO && !s1h.on) {
        if (usb.up && usb.config != 0u && !usb.suspended) {
            s1h.dev_lost_ms = 0u;
        } else {
            if (s1h.dev_lost_ms == 0u) {
                s1h.dev_lost_ms = now ? now : 1u;
            } else if ((uint32_t)(now - s1h.dev_lost_ms) >= S1H_DEV_LOST_MS) {
                s1h.auto_dev    = 0u;
                s1h.dev_lost_ms = 0u;
                s1h.want        = 1u;
                s1_diag_log(&g_s1_diag, now, "USB DRP -> BACK TO HOST");
            }
        }
    }

    if (s1h.want != s1h.on) {
        usb.up = 0u;
        RING_PUBLISH();
        usb.config = 0u;
        usb.suspended = 0u;
        s1h.run = 0u;
        s1h_mixer_clear_all();
        if (s1h.want) {
#if FELUCCA_OTA
            so_r = so_w;
            sx_collect = sx_busy = 0u;
            sx_taken = sx_made;
#endif
            usb.sx_on = 0u;
            fm1_usb_off();
            s1h.on = 1u;
            RING_PUBLISH();
            s1h_host_up();
            s1h.tried = 0u;
            uint32_t now_after = fm1_ms;
            s1h.retry_ms    = now_after;
            s1h.drp_next_ms = now_after + S1H_DRP_IDLE_MS;
        } else {
            s1h.on = 0u;
            RING_PUBLISH();
            fm1_usb_off();
            usb_retry_ms = now - 1000u;                          /* usb_retry re-attaches Device mode */
        }
        return;
    }
    if (!s1h.on) return;
    if (s1h.fault) {
        uint8_t fcode = s1h.fault;
        uint8_t dc = (uint8_t)sie_rd(S1H_S_DEVCTL);
        uint8_t ln = (uint8_t)fm1_usb_line();
        s1h.fault = 0u;
        s1h_mixer_clear_all();
        s1_sched_init(&s1h_sched, s1h_sched.mode);
        s1_on_usb_ch_removed();
        s1h_host_up();
        s1h.tried = 0u;
        uint32_t now_after = fm1_ms;
        s1h.retry_ms    = now_after + 500u;
        s1h.drp_next_ms = now_after + S1H_DRP_IDLE_MS;
        snprintf(s1h.last_err, sizeof(s1h.last_err),
                 (fcode == 2u) ? "SOF STALL" : (fcode == 3u) ? "HUB RECOVER" : "LINK LOST");
        s1_diag_log(&g_s1_diag, now, "USB FAULT=%u DEV=%02x LN=%u",
                    (unsigned)fcode, (unsigned)dc, (unsigned)ln);
        return;
    }
    if (s1h.run) {
        while (s1h.tr_logged < s1h.tr_n && s1h.tr_logged < 8u) {
            uint8_t ti = s1h.tr_logged++;
            s1_diag_log(&g_s1_diag, now, "TR%u n=%u %02x>%02x>%02x>%02x s=%04x",
                        (unsigned)ti, (unsigned)s1h.tr[ti].cnt,
                        (unsigned)s1h.tr[ti].csr_in, (unsigned)s1h.tr[ti].csr_fl,
                        (unsigned)s1h.tr[ti].csr_z, (unsigned)s1h.tr[ti].csr_req,
                        (unsigned)s1h.tr[ti].s0);
        }
        for (uint8_t i = 0; i < S1H_MAX_MIDI_OUT; i++) {
            s1h_midi_out_t *m = &s1h.midi_out[i];
            if (!m->used) continue;
            if (!m->logged_ok && m->sent >= 24u) {
                m->logged_ok = 1u;
                s1_diag_log(&g_s1_diag, now, "MIDI TX OK A%u EP%u sent=%u csr=%02x",
                            (unsigned)m->addr, (unsigned)m->ep,
                            (unsigned)m->sent, (unsigned)m->last_csr);
            } else if (!m->logged_err && m->disabled) {
                m->logged_err = 1u;
                s1_diag_log(&g_s1_diag, now, "MIDI TX QUAR A%u EP%u csr=%02x sent=%u",
                            (unsigned)m->addr, (unsigned)m->ep,
                            (unsigned)m->last_csr, (unsigned)m->sent);
            }
        }
        /* Fast unplug removal (only after ~500 ms of continuous consecutive errors) */
        if (s1h.dead_ch_mask) {
            uint8_t dead = s1h.dead_ch_mask;
            s1h.dead_ch_mask = 0u;
            (void)s1h_bus_lock();
            for (uint8_t idx = 0; idx < S1_MAX_CH; idx++) {
                if ((dead & (1u << idx)) && s1h_sched.occupied[idx]) {
                    uint8_t port = s1h_sched.cfg[idx].hub_port;
                    const s1_ch_stats_t *st = &s1h_sched.st[idx];
                    s1_diag_log(&g_s1_diag, now, "CH%u DEAD NR=%u D=%u T=%u",
                                (unsigned)(idx + 1u), (unsigned)st->noresp,
                                (unsigned)st->data_errs, (unsigned)st->timeouts);
                    if (port < 8u) {
                        s1h.port_retry_cnt[port] = 0u;
                        s1h.port_retry_ms[port]  = now + 500u;
                    }
                    s1h_remove_channel(idx);
                }
            }
            if (s1h_sched.n > 0u || s1h_midi_active_count() > 0u) {
                s1h_resume_streaming();
            } else {
                s1h.idle_hub_ms   = now;
                s1h.idle_hub_port = 1u;
            }
            return;
        }
        /* Zero-drop async ISR EP0 hub port check (1 stage per 1 ms idle gap, zero bus locks!) */
        if (s1h.hp_done != 0u) {
            uint8_t done = s1h.hp_done;
            uint8_t p    = s1h.hp_port;
            uint8_t b[4] = { s1h.hp_buf[0], s1h.hp_buf[1], s1h.hp_buf[2], s1h.hp_buf[3] };
            s1h.hp_done  = 0u;
            if (done == 1u) {
                s1h.hub_ctl_errs    = 0u;
                s1h.hub_soft_aborts = 0u;
                bool conn    = ((b[0] & 0x01u) != 0u) && ((b[1] & 0x02u) == 0u);
                bool enabled = ((b[0] & 0x02u) != 0u);
                bool had     = (s1_sched_find_port(&s1h_sched, p) >= 0) || s1h_has_midi_port(p);
                bool rej     = (p < 8u) && ((s1h.port_rej_mask & (1u << p)) != 0u);
                if (!conn && p < 8u) {
                    s1h.port_rej_mask    &= (uint8_t)~(1u << p);
                    s1h.port_retry_cnt[p] = 0u;
                    s1h.port_retry_ms[p]  = 0u;
                }
                if (had && conn && enabled) {
                    if (b[2] & 1u) (void)s1h_ctl(s1h.hub_addr, 0x23u, 1u, 16u, p, 0u, NULL, s1h.hub_mps);
                } else if ((b[2] & 0x01u) != 0u || (had && !conn) ||
                           (!had && conn && !rej && (p >= 8u || (int32_t)(now - s1h.port_retry_ms[p]) >= 0))) {
                    s1h_handle_hub_change((uint8_t)(1u << p));
                }
            } else if (done == 3u) {
                s1h.hub_soft_aborts++;
                if (s1h.hub_soft_aborts >= 16u) {
                    s1h.hub_soft_aborts = 0u;
                    s1h.hub_ctl_errs    = 0u;
                    s1h.run   = 0u;
                    s1h.fault = 3u;
                    RING_PUBLISH();
                    s1_diag_log(&g_s1_diag, now, "HUB POLL DEFER RECOVER");
                    return;
                }
            } else {
                s1h.hub_ctl_errs++;
                s1_diag_log(&g_s1_diag, now, "HUB CTL ERR -1 (%u)", (unsigned)s1h.hub_ctl_errs);
                if (s1h.hub_ctl_errs >= 4u) {
                    s1h.hub_ctl_errs    = 0u;
                    s1h.hub_soft_aborts = 0u;
                    s1h.run   = 0u;
                    s1h.fault = 3u;
                    RING_PUBLISH();
                    s1_diag_log(&g_s1_diag, now, "HUB AUTO-RECOVER");
                    return;
                }
            }
        } else if (s1h.hub_found && s1h.hub_ports && !s1h.hp_req &&
                   (uint32_t)(now - s1h.idle_hub_ms) >= S1H_HUB_SCAN_MS) {
            s1h.idle_hub_ms = now;
            uint8_t p = s1h.idle_hub_port;
            if (p < 1u || p > s1h.hub_ports) p = 1u;
            s1h.idle_hub_port = (p == s1h.hub_ports) ? 1u : (uint8_t)(p + 1u);
            s1h.hp_port       = p;
            s1h.hp_done       = 0u;
            RING_PUBLISH();
            s1h.hp_req        = 1u;
        }
        return;
    }
    if ((int32_t)(now - s1h.t_ms) < 20 || (int32_t)(now - s1h.retry_ms) < 0) return;
    s1h.t_ms = now;
    if (!fm1_usb_line()) {
        s1h.seen = 0u;
        if (s1h.line_idle < 5u) s1h.line_idle++;
        if (s1h.line_idle >= 5u) {
            s1h.tried        = 0u;                               /* unplugged: allow a fresh try */
            s1h.root_retries = 0u;
            if (s1h.role == S1_USB_ROLE_AUTO && (int32_t)(now - s1h.drp_next_ms) >= 0) {
                /* Idle Host bus: briefly present Device D+ pull-up so a PC host can enumerate us */
                usb.up        = 0u;
                usb.config    = 0u;
                usb.suspended = 0u;
                RING_PUBLISH();
                s1h.on = 0u;
                RING_PUBLISH();
                fm1_usb_off();
                s1h.drp_resets0 = usb.resets;
                s1h.drp_setups0 = usb.setups;
                s1h.drp_probing = 1u;
                RING_PUBLISH();
                usb_start();
                uint32_t now_after = fm1_ms;
                s1h.drp_start_ms = now_after;
                s1h.drp_end_ms   = now_after + S1H_DRP_PROBE_MS;
                if (!usb.up) {
                    s1h_drp_restore_host();
                }
            }
        }
        return;
    }
    s1h.line_idle   = 0u;
    s1h.drp_next_ms = now + S1H_DRP_IDLE_MS;
    if (s1h.tried) {
        /* Idle hub with 0 active devices: poll one hub port every 120 ms so the first
         * newly plugged-in device enumerates automatically without pressing GLO -> RESCAN! */
        if (s1h.hub_found && s1h.hub_ports && (uint32_t)(now - s1h.idle_hub_ms) >= 120u) {
            s1h.idle_hub_ms = now;
            uint8_t p = s1h.idle_hub_port;
            if (p < 1u || p > s1h.hub_ports) p = 1u;
            s1h.idle_hub_port = (p == s1h.hub_ports) ? 1u : (uint8_t)(p + 1u);
            uint8_t b[4];
            int gr = s1h_ctl(s1h.hub_addr, 0xA3u, 0u, 0u, p, 4u, b, s1h.hub_mps);
            if (gr >= 4) {
                s1h.hub_ctl_errs    = 0u;
                s1h.hub_soft_aborts = 0u;
                bool conn = ((b[0] & 0x01u) != 0u) && ((b[1] & 0x02u) == 0u);
                if (!conn) {
                    if (p < 8u) {
                        s1h.port_rej_mask    &= (uint8_t)~(1u << p);
                        s1h.port_retry_cnt[p] = 0u;
                        s1h.port_retry_ms[p]  = 0u;
                    }
                } else if (!(s1h.port_rej_mask & (1u << p)) &&
                           (p >= 8u || (int32_t)(now - s1h.port_retry_ms[p]) >= 0)) {
                    s1h_handle_hub_change((uint8_t)(1u << p));
                }
            } else {
                s1h.hub_ctl_errs++;
                s1_diag_log(&g_s1_diag, now, "HUB CTL ERR %d (%u)", gr, (unsigned)s1h.hub_ctl_errs);
                if (s1h.hub_ctl_errs >= 4u) {
                    s1h.hub_ctl_errs    = 0u;
                    s1h.hub_soft_aborts = 0u;
                    s1h.run   = 0u;
                    s1h.fault = 3u;
                    RING_PUBLISH();
                    s1_diag_log(&g_s1_diag, now, "HUB AUTO-RECOVER");
                    return;
                }
            }
        }
        return;
    }
    if (s1h.seen < 5u) { s1h.seen++; return; }                   /* ~100 ms debounce */
    s1h.seen = 0u;
    s1h_enumerate_all();
}

#endif /* S1_USB_HOST_H */
