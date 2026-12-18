/* SPDX-License-Identifier: MPL-2.0
 * SUM-1 bare-metal M-VAVE FM-1 target: 4-channel standalone USB Audio Mixer
 * with CS4344 3.5 mm DAC output, per-channel/master FX, top-bar
 * connectivity icons & GLO settings screen, and bare-metal Wi-Fi debug/OTA.
 *
 * USB Dual-Role (AUTO default):
 *   - Boots with a brief 1.5 s PC Device check (M-UPGRADE over USB-MIDI works immediately).
 *   - Automatically enters USB Host mode and enumerates up to 4 UAC1 audio devices
 *     behind a self-powered USB hub using SOF-paced BULK-EMU polling.
 *   - While idle in Host mode, periodically probes for a PC host (USB DRP) so
 *     plugging into a PC automatically falls back to USB Device mode for reflashing.
 */
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdarg.h>
#include <stdio.h>

/* ---- felucca-bsp compile-time configuration ---- */
#define HALF_FRAMES              256u
#define S1_AUDIO_HALF_WORDS      (HALF_FRAMES * 2u)
#define FELUCCA_USB_MANUFACTURER "SUM-1"
#define FELUCCA_USB_PRODUCT      "SUM-1 FM-1"
#ifndef FELUCCA_ID
#define FELUCCA_ID               "FM-1_8915"   /* SUM-1 FM-1 firmware identity */
#endif
#define FELUCCA_OTA              1
#define FELUCCA_SX_IN            2048u
#define SXQ                      128u
#define FELUCCA_CDC              0
#define FELUCCA_NCM              1
#define FELUCCA_NCM_TX_MAX       1518u
#define FELUCCA_UAC              0
#define FELUCCA_UAC_OUT          0
#define FELUCCA_USB_HOST         0
#ifndef FM1_CPU1
#define FM1_CPU1                 1
#endif
#ifndef FM1_CPU1_FALLBACK
#define FM1_CPU1_FALLBACK        1
#endif
#ifndef FM1_CPU1_USTACK_BYTES
#define FM1_CPU1_USTACK_BYTES    3072
#endif
#define FM1_T5_PERIOD            300u   /* 6 MHz / 300 = 20 kHz (50 us USB poll; input scan stays /2 = 10 kHz) */
#define RING_PUBLISH()           __asm__ volatile("" ::: "memory")

/* Allow RAM-staged Wi-Fi OTA to write [0x4000, FL_APP_END) while keeping [0, 0x4000)
 * (SPL / UBOOT boot head) permanently write-protected. */
#define FM1_FLASH_WRITE_REGIONS(X) \
    X(0x00004000u, FL_APP_END) \
    X(FL_DATA_LO, FL_DATA_HI) X(FL_GLOB_LO, FL_GLOB_HI) \
    X(FL_AUTO_LO, FL_AUTO_HI) X(FL_XDATA0_LO, FL_XDATA0_HI) \
    X(FL_XDATA1_LO, FL_XDATA1_HI) X(FL_OTA_LO, FL_OTA_HI)

/* Raw USB-MIDI RX ring fed from TIMER5 usb_poll() ISR -> drained in main loop */
#define S1_MIDI_RX_RING_N 512u
static volatile uint32_t g_midi_rx_ring[S1_MIDI_RX_RING_N];
static volatile uint32_t g_midi_rx_w, g_midi_rx_r;

static void s1_midi_rx_pkt(uint32_t pkt) {
    if ((uint32_t)(g_midi_rx_w - g_midi_rx_r) < S1_MIDI_RX_RING_N) {
        g_midi_rx_ring[g_midi_rx_w & (S1_MIDI_RX_RING_N - 1u)] = pkt;
        RING_PUBLISH();
        g_midi_rx_w++;
    }
}
#define FELUCCA_MIDI_IN_RAW s1_midi_rx_pkt

static volatile uint32_t fm1_ms;
static uint32_t g_flash_jedec;

#include "fm1_time.h"
#include "fm1_sys.h"
#include "fm1_irq.h"
#include "fm1_guard.h"
#include "fm1_timer.h"
#include "fm1_input.h"
#include "fm1_uart.h"
#include "fm1_adc.h"
#include "fm1_lcd.h"
#include "fm1_audio.h"
#include "fm1_flash.h"
#include "fm1_clock.h"
#include "fm1_cpu1.h"
#include "fm1_ble.h"
#include "fm1_wifi.h"
#include "libc.c"
#include "usb.c"
#include "ota.c"

#define FM1B_WIFI_AP 1
#include "wifi/fm1_wifi_wlc.h"
#include "wifi/wifi_crypto.c"
#include "wifi/wifi_sta.c"
#include "wifi/wifi_ap.c"
#include "wifi/wifi_ap_dhcp.c"
#include "wifi/wifi_ip.c"

#include "../../core/s1_proto.h"
#include "../../mix/s1_mixer.h"
#include "../../midi/s1_midi_ctrl.h"
#include "../../midi/s1_midi_remote.h"
#include "../../store/s1_store.h"
#include "../../ui/s1_text.h"
#include "../../ui/s1_palette.h"
#include "../../ui/s1_splash.h"
#include "../../ui/s1_ui.h"
#include "../../debug/s1_diag.h"
#include "../../debug/s1_rpc.h"
#include "../../net/s1_mini_tcp.h"
#include "../../net/s1_usb_ncm.h"

s1_mixer_t       g_s1_mixer;
static s1_ui_t   g_s1_ui;
static s1_diag_t g_s1_diag;
static s1_rpc_t  g_s1_rpc;
static s1_store_t g_s1_store;
static uint8_t   g_ota_sec_buf[S1_OTA_SECTOR_SIZE] __attribute__((aligned(4)));
static int32_t   g_alnk_buf[2u * S1_AUDIO_HALF_WORDS] __attribute__((aligned(16)));

static void s1_on_usb_ch_added(uint8_t ch, uint64_t dev_id);
static void s1_on_usb_ch_removing(uint8_t ch, uint64_t dev_id);
static void s1_on_usb_ch_removed(void);
static void s1_on_usb_midi_added(uint8_t port_idx, uint64_t dev_id, const char *name);
static void s1_on_usb_midi_removing(uint8_t port_idx, uint64_t dev_id);

#include "s1_usb_host.h"

#ifndef S1_VERSION
#define S1_VERSION "0.4.0"
#endif

extern uint32_t _data_start[], _data_end[], _data_load[], _bss_start[], _bss_end[];
extern uint32_t _rt_start[], _rt_end[], _rt_load[];

static volatile struct {
    uint32_t magic;
    uint32_t pending;
    uint32_t failed;
} g_boot_guard __attribute__((section(".noinit")));

static uint8_t  g_flash_ok;
static uint8_t  g_boots_ok;
static bool     g_display_ready;
static bool     g_top_locked;
static uint16_t g_fb[S1_FB_W * S1_FB_H] __attribute__((aligned(4)));

static s1_deferred_act_t g_defer_act;
static uint32_t          g_defer_at_ms;
static uint32_t          g_quiet_arm_ms;
static uint16_t          g_hw_dirty_mask;
static uint8_t           g_diag_dirty;

/* Battery EMA + Master pot ADC cache */
static int32_t  g_batt_ema_x16;
static uint8_t  g_batt_pct = 85u;
static uint32_t g_last_batt_ms;
static int32_t  g_cached_pot = 800; /* ~200/255 (~0 dB) until first ADC read */
static uint8_t  g_pot_valid;

#include "s1_ble_fm1.h"
#include "s1_wifi_fm1.h"

/* ---------------- USB CDC-NCM + WebMIDI + Unified BBS Protocol Bridge ---------------- */
static s1_usb_ncm_t g_s1_ncm;

typedef enum {
    S1_BBS_SRC_WIFI = 0,
    S1_BBS_SRC_NCM  = 1,
    S1_BBS_SRC_MIDI = 2,
    S1_BBS_SRC_BLE  = 3
} s1_bbs_src_t;

typedef struct {
    uint8_t  buf[256];
    uint16_t len;
    uint8_t  in;
} s1_sx_rx_t;

static uint16_t g_wifi_sync_mask[S1_MINI_TCP_MAX_CONNS];
static uint16_t g_ncm_sync_mask[S1_MINI_TCP_MAX_CONNS];
static uint16_t g_midi_sync_mask;
static uint16_t g_ble_sync_mask;
static uint16_t g_bbs_meter_seq;
static uint32_t g_last_ble_meters_ms;
static uint8_t  g_ble_boot_started;
static uint8_t  g_midi_bbs_active;
static uint8_t  g_ble_bbs_active;
static s1_midi_remote_t g_usb_remote;
static s1_midi_remote_t g_ble_remote;
static s1_midi_remote_t g_trs_remote;
static s1_remote_uart_t g_trs_parser;
/* ~164 ms of DMA slack at 31250 baud; no additional IRQ. */
#define S1_TRS_DMA_N 512u
static volatile uint8_t g_trs_dma[S1_TRS_DMA_N] __attribute__((aligned(16)));
static uint32_t g_trs_rd;
static s1_sx_rx_t g_usb_sx_rx;
static s1_sx_rx_t g_ble_sx_rx;

typedef struct {
    uint8_t      active[S1_MAX_CH];
    uint8_t      level[S1_MAX_CH];
    int8_t       pan[S1_MAX_CH];
    uint8_t      mute[S1_MAX_CH];
    uint8_t      solo[S1_MAX_CH];
    uint8_t      fx_bypass[S1_MAX_CH];
    int8_t       pre_db[S1_MAX_CH];
    uint8_t      in_mode[S1_MAX_CH];
    uint8_t      phase_inv[S1_MAX_CH];
    uint8_t      low_cut[S1_MAX_CH];
    s1_voc_cfg_t voc[S1_MAX_CH];
    s1_eq_cfg_t  ch_eq[S1_MAX_CH];
    uint8_t      ch_fx[S1_MAX_CH][S1_FX_COUNT][S1_FX_PARAMS];
    uint8_t      master_vol;
    uint8_t      master_trim;
    int8_t       master_pan;
    uint8_t      master_mute;
    uint8_t      dac_enabled;
    uint8_t      master_mono;
    uint8_t      master_lim;
    uint8_t      master_fx_bypass;
    uint8_t      master_fade_out;
    uint8_t      song_root;
    uint8_t      song_scale;
    s1_eq_cfg_t  master_eq;
    s1_duck_cfg_t duck;
    uint16_t     bpm;
    uint8_t      bpm_running;
    uint8_t      master_fx[S1_FX_MASTER_COUNT][S1_FX_PARAMS];
    uint8_t      usb_role;
    uint8_t      poll_mode;
    uint8_t      wifi_mode;
    uint8_t             midi_clk_on;
    uint8_t             ble_enabled;
    uint8_t             save_dirty;
    s1_midi_ctrl_t      midi;
    s1_midi_port_info_t midi_ports[S1_MIDI_PORTS];
} s1_bbs_shadow_t;

static s1_bbs_shadow_t g_bbs_shadow;

static void s1_fill_sys_status(s1_sys_status_t *sys);
static int  s1_commit_store(uint32_t now_ms);

static bool s1_ncm_eth_tx(void *ctx, const uint8_t *eth, uint32_t len) {
    (void)ctx;
    if (s1h_active() || !usb_ncm_ready() || len > FELUCCA_NCM_TX_MAX) return false;
    uint32_t t0 = fm1_ms;
    uint8_t *dst = usb_ncm_tx_frame();
    while (!dst && (uint32_t)(fm1_ms - t0) < 5u) {
        fm1_wdt_feed();
        dst = usb_ncm_tx_frame();
    }
    if (!dst) return false;
    memcpy(dst, eth, len);
    return usb_ncm_tx_send(len) != 0;
}

static void s1_ncm_on_datagram(void *ctx, const uint8_t *eth, uint32_t len) {
    (void)ctx;
    s1_usb_ncm_rx_eth(&g_s1_ncm, eth, len, fm1_ms);
}

static void s1_usb_ncm_service(void) {
    if (s1h_active() || !g_s1_ncm.running || !usb_ncm_ready()) return;
    for (uint32_t i = 0; i < 4u; i++) {
        const uint8_t *ntb = NULL;
        uint32_t n = usb_ncm_rx(&ntb);
        if (!n) break;
        (void)ncm_ntb_each(ntb, n, s1_ncm_on_datagram, NULL);
        usb_ncm_rx_done();
    }
    s1_usb_ncm_poll(&g_s1_ncm, fm1_ms);
}

static uint16_t s1_usb_midi_tx_free_pkts(void) {
    return (uint16_t)(SXQ - (uint32_t)(so_w - so_r));
}

static bool s1_usb_midi_send_raw(const uint8_t *raw, size_t raw_len) {
    if (s1h_active() || !usb.config || usb.suspended || usb.ota_req || !usb_midi_out_ready() || sx_busy) {
        return false;
    }
    uint8_t sx[160];
    size_t sx_len = s1_sysex_encode(raw, raw_len, sx, sizeof(sx));
    if (sx_len == 0u) return false;
    uint32_t need = (uint32_t)((sx_len + 2u) / 3u);
    if ((uint32_t)(SXQ - (so_w - so_r)) < need) return false;

    sx_busy = 1u;
    size_t i = 0u;
    while (i < sx_len) {
        size_t rem = sx_len - i;
        uint8_t b0 = sx[i];
        uint8_t b1 = (rem > 1u) ? sx[i + 1u] : 0u;
        uint8_t b2 = (rem > 2u) ? sx[i + 2u] : 0u;
        uint8_t cin;
        if (rem > 3u)      { cin = 0x04u; i += 3u; }
        else if (rem == 3u){ cin = 0x07u; i += 3u; }
        else if (rem == 2u){ cin = 0x06u; i += 2u; }
        else               { cin = 0x05u; i += 1u; }
        sx_out_q[so_w % SXQ] = (uint32_t)cin | ((uint32_t)b0 << 8) |
                               ((uint32_t)b1 << 16) | ((uint32_t)b2 << 24);
        RING_PUBLISH();
        so_w++;
    }
    sx_busy = 0u;
    return true;
}

static bool s1_ble_send_raw(const uint8_t *raw, size_t raw_len) {
    if (!s1_ble_is_connected()) return false;
    uint8_t sx[160];
    size_t sx_len = s1_sysex_encode(raw, raw_len, sx, sizeof(sx));
    if (sx_len == 0u) return false;
    return s1_ble_midi_send(sx, sx_len);
}

static bool s1_bbs_has_clients(void) {
    if (s1_mini_tcp_ws_client_count(&g_s1w.tcp) > 0u) return true;
    if (!s1h_active() && usb_ncm_ready() && s1_usb_ncm_ws_client_count(&g_s1_ncm) > 0u) return true;
    if (!s1h_active() && g_midi_bbs_active && usb.config && !usb.suspended) return true;
    if (g_ble_bbs_active && s1_ble_is_connected()) return true;
    return false;
}

static void s1_bbs_broadcast_all(const uint8_t *pkt, uint16_t len, uint32_t now_ms) {
    if (g_s1w.tcp.running) {
        (void)s1_mini_tcp_broadcast_bin(&g_s1w.tcp, pkt, len, now_ms);
    }
    if (!s1h_active() && g_s1_ncm.running && usb_ncm_ready()) {
        (void)s1_usb_ncm_broadcast_bin(&g_s1_ncm, pkt, len, now_ms);
    }
    if (!s1h_active() && g_midi_bbs_active) {
        (void)s1_usb_midi_send_raw(pkt, len);
    }
    if (g_ble_bbs_active && s1_ble_is_connected()) {
        (void)s1_ble_send_raw(pkt, len);
    }
}

static void s1_bbs_broadcast_except(s1_bbs_src_t src, uint8_t conn_id,
                                      const uint8_t *pkt, uint16_t len, uint32_t now_ms) {
    if (g_s1w.tcp.running) {
        if (src == S1_BBS_SRC_WIFI) {
            (void)s1_mini_tcp_broadcast_bin_except(&g_s1w.tcp, conn_id, pkt, len, now_ms);
        } else {
            (void)s1_mini_tcp_broadcast_bin(&g_s1w.tcp, pkt, len, now_ms);
        }
    }
    if (!s1h_active() && g_s1_ncm.running && usb_ncm_ready()) {
        if (src == S1_BBS_SRC_NCM) {
            (void)s1_usb_ncm_broadcast_bin_except(&g_s1_ncm, conn_id, pkt, len, now_ms);
        } else {
            (void)s1_usb_ncm_broadcast_bin(&g_s1_ncm, pkt, len, now_ms);
        }
    }
    if (!s1h_active() && g_midi_bbs_active && src != S1_BBS_SRC_MIDI) {
        (void)s1_usb_midi_send_raw(pkt, len);
    }
    if (g_ble_bbs_active && s1_ble_is_connected() && src != S1_BBS_SRC_BLE) {
        (void)s1_ble_send_raw(pkt, len);
    }
}

static void s1_bbs_send_to(s1_bbs_src_t src, uint8_t conn_id,
                           const uint8_t *pkt, uint16_t len, uint32_t now_ms) {
    if (src == S1_BBS_SRC_WIFI) {
        (void)s1_mini_tcp_send_ws(&g_s1w.tcp, conn_id, pkt, len, now_ms);
    } else if (src == S1_BBS_SRC_NCM) {
        (void)s1_usb_ncm_send_ws(&g_s1_ncm, conn_id, pkt, len, now_ms);
    } else if (src == S1_BBS_SRC_MIDI) {
        (void)s1_usb_midi_send_raw(pkt, len);
    } else if (src == S1_BBS_SRC_BLE) {
        (void)s1_ble_send_raw(pkt, len);
    }
}

static size_t s1_bbs_pack_sync_bit(uint8_t bit, uint8_t out[S1_PKT_CH_SNAP_LEN]) {
    if (bit < S1_MAX_CH) {
        return s1_proto_pack_ch_snapshot(out, bit, &g_s1_mixer, &s1h_sched);
    }
    s1_sys_status_t sys;
    s1_fill_sys_status(&sys);
    if (bit == 4u) {
        return s1_proto_pack_master_snapshot(out, &g_s1_mixer, &s1h_sched,
                                             &sys, g_s1_ui.save_dirty, sys.ble_enabled);
    }
    if (bit == 5u) {
        return s1_proto_pack_sys_diag(out, &g_s1_mixer, &s1h_sched, &sys);
    }
    if (bit >= 6u && bit < 10u) {
        uint8_t mp = (uint8_t)(bit - 6u);
        return s1_proto_pack_midi_snapshot(out, mp, &g_s1_ui.midi, &sys.midi_ports[mp]);
    }
    return 0u;
}

static void s1_bbs_pump_sync(uint32_t now_ms) {
    uint8_t pkt[S1_PKT_CH_SNAP_LEN];
    for (uint8_t ci = 0u; ci < S1_MINI_TCP_MAX_CONNS; ci++) {
        uint16_t m = g_wifi_sync_mask[ci];
        if (m) {
            if (!g_s1w.tcp.running || s1_mini_tcp_ws_tx_free(&g_s1w.tcp, ci) == 0u) {
                if (g_s1w.tcp.conns[ci].state != S1_TCP_ESTABLISHED || !g_s1w.tcp.conns[ci].is_ws) {
                    g_wifi_sync_mask[ci] = 0u;
                }
            } else {
                for (uint8_t b = 0u; b < 10u; b++) {
                    if (!(m & (1u << b))) continue;
                    size_t plen = s1_bbs_pack_sync_bit(b, pkt);
                    if (plen > 0u && s1_mini_tcp_ws_tx_free(&g_s1w.tcp, ci) >= (uint16_t)(2u + plen)) {
                        if (s1_mini_tcp_send_ws(&g_s1w.tcp, ci, pkt, (uint16_t)plen, now_ms)) {
                            g_wifi_sync_mask[ci] &= (uint16_t)~(1u << b);
                        }
                    }
                    break;
                }
            }
        }
        m = g_ncm_sync_mask[ci];
        if (m) {
            if (s1h_active() || !g_s1_ncm.running || !usb_ncm_ready() ||
                g_s1_ncm.tcp.conns[ci].state != S1_TCP_ESTABLISHED || !g_s1_ncm.tcp.conns[ci].is_ws) {
                g_ncm_sync_mask[ci] = 0u;
            } else {
                for (uint8_t b = 0u; b < 10u; b++) {
                    if (!(m & (1u << b))) continue;
                    size_t plen = s1_bbs_pack_sync_bit(b, pkt);
                    if (plen > 0u && s1_usb_ncm_ws_tx_free(&g_s1_ncm, ci) >= (uint16_t)(2u + plen)) {
                        if (s1_usb_ncm_send_ws(&g_s1_ncm, ci, pkt, (uint16_t)plen, now_ms)) {
                            g_ncm_sync_mask[ci] &= (uint16_t)~(1u << b);
                        }
                    }
                    break;
                }
            }
        }
    }
    if (g_midi_sync_mask) {
        if (s1h_active() || !usb.config || usb.suspended || usb.ota_req) {
            g_midi_sync_mask = 0u;
        } else {
            for (uint8_t b = 0u; b < 10u; b++) {
                if (!(g_midi_sync_mask & (1u << b))) continue;
                size_t plen = s1_bbs_pack_sync_bit(b, pkt);
                size_t sx_need = (5u + plen + ((plen + 6u) / 7u) + 2u) / 3u;
                if (plen > 0u && s1_usb_midi_tx_free_pkts() >= sx_need) {
                    if (s1_usb_midi_send_raw(pkt, plen)) {
                        g_midi_sync_mask &= (uint16_t)~(1u << b);
                    }
                }
                break;
            }
        }
    }
    if (g_ble_sync_mask) {
        if (!g_ble_bbs_active || !s1_ble_is_connected()) {
            g_ble_sync_mask = 0u;
        } else if (s1_ble_tx_queued() <= 16u) {
            for (uint8_t b = 0u; b < 10u; b++) {
                if (!(g_ble_sync_mask & (1u << b))) continue;
                size_t plen = s1_bbs_pack_sync_bit(b, pkt);
                size_t sx_need = (5u + plen + ((plen + 6u) / 7u) + 2u) / 3u;
                if (plen > 0u && s1_ble_tx_free_slots() >= sx_need) {
                    if (s1_ble_send_raw(pkt, plen)) {
                        g_ble_sync_mask &= (uint16_t)~(1u << b);
                    }
                }
                break;
            }
        }
    }
}

static void s1_bbs_shadow_capture(s1_bbs_shadow_t *sh) {
    for (uint8_t ch = 0u; ch < S1_MAX_CH; ch++) {
        const s1_mix_ch_t *c = &g_s1_mixer.ch[ch];
        sh->active[ch]    = c->active;
        sh->level[ch]     = c->level;
        sh->pan[ch]       = c->pan;
        sh->mute[ch]      = c->mute;
        sh->solo[ch]      = c->solo;
        sh->fx_bypass[ch] = c->fx_bypass;
        sh->pre_db[ch]    = c->in_cfg.pre_db;
        sh->in_mode[ch]   = c->in_cfg.in_mode;
        sh->phase_inv[ch] = c->in_cfg.phase_inv;
        sh->low_cut[ch]   = c->in_cfg.low_cut;
        sh->voc[ch]       = c->voc;
        sh->ch_eq[ch].low_db  = c->eq.low_db;
        sh->ch_eq[ch].mid_db  = c->eq.mid_db;
        sh->ch_eq[ch].hi_db   = c->eq.hi_db;
        sh->ch_eq[ch].mid_frq = c->eq.mid_frq;
        for (uint8_t fx = 0u; fx < S1_FX_COUNT; fx++) {
            for (uint8_t p = 0u; p < S1_FX_PARAMS; p++) {
                sh->ch_fx[ch][fx][p] = c->fx[fx].p[p];
            }
        }
    }
    sh->master_vol  = g_s1_mixer.master_vol;
    sh->master_trim = g_s1_mixer.master_trim;
    sh->master_pan  = g_s1_mixer.master_pan;
    sh->master_mute = g_s1_mixer.master_mute;
    sh->dac_enabled = g_s1_mixer.dac_enabled;
    sh->master_mono = g_s1_mixer.master_mono;
    sh->master_lim  = g_s1_mixer.master_lim;
    sh->master_fx_bypass = g_s1_mixer.master_fx_bypass;
    sh->master_fade_out  = g_s1_mixer.master_fade_out;
    sh->song_root   = g_s1_mixer.song_root;
    sh->song_scale  = g_s1_mixer.song_scale;
    sh->master_eq.low_db  = g_s1_mixer.master_eq.low_db;
    sh->master_eq.mid_db  = g_s1_mixer.master_eq.mid_db;
    sh->master_eq.hi_db   = g_s1_mixer.master_eq.hi_db;
    sh->master_eq.mid_frq = g_s1_mixer.master_eq.mid_frq;
    sh->duck.src    = g_s1_mixer.duck.src;
    sh->duck.depth  = g_s1_mixer.duck.depth;
    sh->duck.thresh = g_s1_mixer.duck.thresh;
    sh->duck.rel    = g_s1_mixer.duck.rel;
    sh->bpm         = g_s1_mixer.bpm;
    sh->bpm_running = g_s1_mixer.bpm_running;
    for (uint8_t fx = 0u; fx < S1_FX_MASTER_COUNT; fx++) {
        for (uint8_t p = 0u; p < S1_FX_PARAMS; p++) {
            sh->master_fx[fx][p] = g_s1_mixer.master_fx[fx].p[p];
        }
    }
    sh->usb_role    = (uint8_t)s1h.role;
    sh->poll_mode   = (uint8_t)s1h_sched.mode;
    sh->wifi_mode   = (uint8_t)s1_wifi_get_mode();
    sh->midi_clk_on = s1h.midi_clk_on;
    sh->ble_enabled = g_s1_store.ble_enabled;
    sh->save_dirty  = g_s1_ui.save_dirty;
    sh->midi        = g_s1_ui.midi;
    s1h_fill_midi_ports(sh->midi_ports);
}

static uint16_t s1_bbs_shadow_diff(void) {
    uint16_t dirty = 0u;
    for (uint8_t ch = 0u; ch < S1_MAX_CH; ch++) {
        const s1_mix_ch_t *c = &g_s1_mixer.ch[ch];
        bool d = (g_bbs_shadow.active[ch] != c->active) ||
                 (g_bbs_shadow.level[ch] != c->level) ||
                 (g_bbs_shadow.pan[ch] != c->pan) ||
                 (g_bbs_shadow.mute[ch] != c->mute) ||
                 (g_bbs_shadow.solo[ch] != c->solo) ||
                 (g_bbs_shadow.fx_bypass[ch] != c->fx_bypass) ||
                 (g_bbs_shadow.pre_db[ch] != c->in_cfg.pre_db) ||
                 (g_bbs_shadow.in_mode[ch] != c->in_cfg.in_mode) ||
                 (g_bbs_shadow.phase_inv[ch] != c->in_cfg.phase_inv) ||
                 (g_bbs_shadow.low_cut[ch] != c->in_cfg.low_cut) ||
                 (g_bbs_shadow.ch_eq[ch].low_db != c->eq.low_db) ||
                 (g_bbs_shadow.ch_eq[ch].mid_db != c->eq.mid_db) ||
                 (g_bbs_shadow.ch_eq[ch].hi_db != c->eq.hi_db) ||
                 (g_bbs_shadow.ch_eq[ch].mid_frq != c->eq.mid_frq) ||
                 (memcmp(&g_bbs_shadow.voc[ch], &c->voc, sizeof(c->voc)) != 0);
        if (!d) {
            for (uint8_t fx = 0u; fx < S1_FX_COUNT && !d; fx++) {
                for (uint8_t p = 0u; p < S1_FX_PARAMS; p++) {
                    if (g_bbs_shadow.ch_fx[ch][fx][p] != c->fx[fx].p[p]) {
                        d = true;
                        break;
                    }
                }
            }
        }
        if (d) dirty |= (uint8_t)(1u << ch);
    }
    bool md = (g_bbs_shadow.master_vol != g_s1_mixer.master_vol) ||
              (g_bbs_shadow.master_trim != g_s1_mixer.master_trim) ||
              (g_bbs_shadow.master_pan != g_s1_mixer.master_pan) ||
              (g_bbs_shadow.master_mute != g_s1_mixer.master_mute) ||
              (g_bbs_shadow.dac_enabled != g_s1_mixer.dac_enabled) ||
              (g_bbs_shadow.master_mono != g_s1_mixer.master_mono) ||
              (g_bbs_shadow.master_lim != g_s1_mixer.master_lim) ||
              (g_bbs_shadow.master_fx_bypass != g_s1_mixer.master_fx_bypass) ||
              (g_bbs_shadow.master_fade_out != g_s1_mixer.master_fade_out) ||
              (g_bbs_shadow.song_root != g_s1_mixer.song_root) ||
              (g_bbs_shadow.song_scale != g_s1_mixer.song_scale) ||
              (g_bbs_shadow.master_eq.low_db != g_s1_mixer.master_eq.low_db) ||
              (g_bbs_shadow.master_eq.mid_db != g_s1_mixer.master_eq.mid_db) ||
              (g_bbs_shadow.master_eq.hi_db != g_s1_mixer.master_eq.hi_db) ||
              (g_bbs_shadow.master_eq.mid_frq != g_s1_mixer.master_eq.mid_frq) ||
              (g_bbs_shadow.duck.src != g_s1_mixer.duck.src) ||
              (g_bbs_shadow.duck.depth != g_s1_mixer.duck.depth) ||
              (g_bbs_shadow.duck.thresh != g_s1_mixer.duck.thresh) ||
              (g_bbs_shadow.duck.rel != g_s1_mixer.duck.rel) ||
              (g_bbs_shadow.bpm != g_s1_mixer.bpm) ||
              (g_bbs_shadow.bpm_running != g_s1_mixer.bpm_running) ||
              (g_bbs_shadow.usb_role != (uint8_t)s1h.role) ||
              (g_bbs_shadow.poll_mode != (uint8_t)s1h_sched.mode) ||
              (g_bbs_shadow.wifi_mode != (uint8_t)s1_wifi_get_mode()) ||
              (g_bbs_shadow.midi_clk_on != s1h.midi_clk_on) ||
              (g_bbs_shadow.ble_enabled != g_s1_store.ble_enabled) ||
              (g_bbs_shadow.save_dirty != g_s1_ui.save_dirty);
    if (!md) {
        for (uint8_t fx = 0u; fx < S1_FX_MASTER_COUNT && !md; fx++) {
            for (uint8_t p = 0u; p < S1_FX_PARAMS; p++) {
                if (g_bbs_shadow.master_fx[fx][p] != g_s1_mixer.master_fx[fx].p[p]) {
                    md = true;
                    break;
                }
            }
        }
    }
    if (md) dirty |= (1u << 4);

    s1_midi_port_info_t cur_mp[S1_MIDI_PORTS];
    s1h_fill_midi_ports(cur_mp);
    bool midi_glob_chg = (g_bbs_shadow.midi.active_port != g_s1_ui.midi.active_port) ||
                         (g_bbs_shadow.midi.target_mask != g_s1_ui.midi.target_mask) ||
                         (g_bbs_shadow.midi.layer_all != g_s1_ui.midi.layer_all) ||
                         (g_bbs_shadow.midi.bank != g_s1_ui.midi.bank);
    for (uint8_t p = 0u; p < S1_MIDI_PORTS; p++) {
        if (midi_glob_chg ||
            memcmp(&g_bbs_shadow.midi.port[p], &g_s1_ui.midi.port[p], sizeof(s1_midi_port_t)) != 0 ||
            memcmp(&g_bbs_shadow.midi_ports[p], &cur_mp[p], sizeof(s1_midi_port_info_t)) != 0) {
            dirty |= (uint16_t)(1u << (6u + p));
        }
    }
    return dirty;
}

static void s1_ble_apply_enable(bool on) {
    s1w_init_mac();
    g_s1_store.ble_enabled = on ? 1u : 0u;
    if (g_boots_ok) {
        s1_ble_set_enabled(on, g_s1w.mac);
        g_ble_boot_started = 1u;
    } else if (!on) {
        s1_ble_stop();
    }
}

static void s1_exec_ui_actions(const s1_ui_actions_t *act, uint32_t now) {
    if (!act) return;
    if (act->set_usb_role)     s1h_set_role(act->new_usb_role);
    if (act->set_poll_mode)    s1h_set_mode(act->new_poll_mode);
    if (act->trigger_rescan)   s1h_rescan();
    if (act->set_wifi_mode)    s1_wifi_set_mode(act->new_wifi_mode);
    if (act->toggle_midi_clk)  s1h.midi_clk_on = s1h.midi_clk_on ? 0u : 1u;
    if (act->set_midi_clk)     s1h.midi_clk_on = act->new_midi_clk ? 1u : 0u;
    if (act->set_ble_enable)   s1_ble_apply_enable(act->new_ble_enable != 0u);
    if (act->midi_transport == 1u)      s1h_midi_queue_rt(0xFAu); /* MIDI Start */
    else if (act->midi_transport == 2u) s1h_midi_queue_rt(0xFCu); /* MIDI Stop */
    if (act->set_midi_clk_mask) {
        s1h_midi_set_clk_mask(act->midi_clk_mask);
    }
    for (uint8_t i = 0u; i < act->midi_out.cnt && i < S1_MIDI_OUT_CAP; i++) {
        const s1_midi_tx_evt_t *e = &act->midi_out.evts[i];
        s1h_midi_send(e->port_mask, e->ump, e->coalesce != 0u);
    }

    if (act->trigger_save) {
        if (!g_flash_ok) {
            s1_ui_hud(&g_s1_ui, "NO FLASH!", now);
        } else if (s1_commit_store(now) != 0) {
            s1_ui_hud(&g_s1_ui, "SAVE ERR!", now);
        }
    } else {
        g_s1_store.scene_dirty = g_s1_ui.scenes_dirty;
        g_s1_store.midi_dirty  = g_s1_ui.midi.dirty;
        (void)s1_store_poll_dirty(&g_s1_store, &g_s1_mixer, &s1h_sched);
    }
    g_s1_ui.save_dirty = g_s1_store.dirty;
}

static void s1_bbs_on_packet(s1_bbs_src_t src, uint8_t conn_id,
                             const uint8_t *data, size_t len, uint32_t now_ms) {
    if (!s1_proto_verify_crc(data, len)) return;
    /* A standard MIDI controller should not receive BBS meter/SysEx traffic.
     * Enable it only once a real BBS protocol packet is received. */
    if (src == S1_BBS_SRC_MIDI) g_midi_bbs_active = 1u;
    if (src == S1_BBS_SRC_BLE) g_ble_bbs_active = 1u;
    uint8_t ptype = data[3];

    if (ptype == S1_PKT_PARAM_SET) {
        s1_param_evt_t evt;
        if (!s1_proto_parse_param(data, len, &evt)) return;
        s1_ui_actions_t act;
        if (!s1_proto_apply_param(&g_s1_mixer, &g_s1_ui, &evt, now_ms, &act)) return;
        s1_exec_ui_actions(&act, now_ms);
        s1_bbs_shadow_capture(&g_bbs_shadow);

        uint8_t pkt[S1_PKT_PARAM_LEN];
        if (s1_proto_pack_param(pkt, &evt) > 0u) {
            s1_bbs_broadcast_except(src, conn_id, pkt, S1_PKT_PARAM_LEN, now_ms);
        }
        /* Compound actions / GLO updates also refresh the affected BUS_SNAPSHOT */
        if (evt.group == S1_PG_GLO || evt.group == S1_PG_ACTION) {
            if (evt.group == S1_PG_ACTION &&
                (evt.param == S1_P_ACT_RESET_FX || evt.param == S1_P_ACT_RESET_BUS) &&
                evt.scope >= 0 && evt.scope < (int8_t)S1_MAX_CH) {
                uint8_t snap[S1_PKT_CH_SNAP_LEN];
                size_t slen = s1_proto_pack_ch_snapshot(snap, (uint8_t)evt.scope, &g_s1_mixer, &s1h_sched);
                if (slen > 0u) s1_bbs_broadcast_all(snap, (uint16_t)slen, now_ms);
            } else if (evt.group == S1_PG_GLO ||
                       (evt.group == S1_PG_ACTION && evt.param != S1_P_ACT_FOCUS &&
                        evt.param != S1_P_ACT_USB_RESCAN)) {
                uint8_t snap[S1_PKT_MST_SNAP_LEN];
                s1_sys_status_t sys;
                s1_fill_sys_status(&sys);
                size_t slen = s1_proto_pack_master_snapshot(snap, &g_s1_mixer, &s1h_sched,
                                                            &sys, g_s1_ui.save_dirty, sys.ble_enabled);
                if (slen > 0u) s1_bbs_broadcast_all(snap, (uint16_t)slen, now_ms);
            }
        } else if (evt.group == S1_PG_MIDI &&
                   (evt.param == S1_P_MIDI_PANIC || evt.param == S1_P_MIDI_RESET ||
                    evt.param == S1_P_MIDI_LAYER_ALL || evt.param == S1_P_MIDI_ACTIVE_PORT)) {
            s1_sys_status_t sys;
            s1_fill_sys_status(&sys);
            uint8_t msnap[S1_PKT_MIDI_SNAP_LEN];
            for (uint8_t mp = 0u; mp < S1_MIDI_PORTS; mp++) {
                if (evt.param == S1_P_MIDI_RESET && evt.scope != (int8_t)mp) continue;
                size_t slen = s1_proto_pack_midi_snapshot(msnap, mp, &g_s1_ui.midi, &sys.midi_ports[mp]);
                if (slen > 0u) s1_bbs_broadcast_all(msnap, (uint16_t)slen, now_ms);
            }
        }
    } else if (ptype == S1_PKT_MIDI_LABEL) {
        uint8_t mp = 0u;
        if (s1_proto_apply_midi_label(data, len, &g_s1_ui.midi, &mp)) {
            g_s1_store.midi_dirty = g_s1_ui.midi.dirty;
            (void)s1_store_poll_dirty(&g_s1_store, &g_s1_mixer, &s1h_sched);
            g_s1_ui.save_dirty = g_s1_store.dirty;
            s1_bbs_shadow_capture(&g_bbs_shadow);
            s1_bbs_broadcast_except(src, conn_id, data, (uint16_t)S1_PKT_MIDI_LBL_LEN, now_ms);
        }
    } else if (ptype == S1_PKT_SYNC_REQ) {
        if (src == S1_BBS_SRC_WIFI && conn_id < S1_MINI_TCP_MAX_CONNS) {
            g_wifi_sync_mask[conn_id] |= 0x03FFu;
        } else if (src == S1_BBS_SRC_NCM && conn_id < S1_MINI_TCP_MAX_CONNS) {
            g_ncm_sync_mask[conn_id] |= 0x03FFu;
        } else if (src == S1_BBS_SRC_MIDI) {
            g_midi_sync_mask |= 0x03FFu;
        } else if (src == S1_BBS_SRC_BLE) {
            g_ble_sync_mask |= 0x03FFu;
        }
        s1_bbs_pump_sync(now_ms);
    } else if (ptype == S1_PKT_PING) {
        uint8_t pong[S1_PKT_SIMPLE_LEN];
        size_t plen = s1_proto_pack_simple(pong, S1_PKT_PONG);
        if (plen > 0u) s1_bbs_send_to(src, conn_id, pong, (uint16_t)plen, now_ms);
    } else if (ptype == S1_PKT_WIFI_PROVISION) {
        char ssid[33], pass[65];
        if (s1_proto_parse_wifi_provision(data, len, ssid, pass)) {
            if (s1_wifi_provision(ssid, pass)) {
                char msg[40];
                snprintf(msg, sizeof(msg), "WIFI: %.30s", ssid);
                s1_ui_hud(&g_s1_ui, msg, now_ms);
                g_hw_dirty_mask |= (1u << 4);
                g_diag_dirty = 1u;
            }
        }
    }
}

static void s1_wifi_ws_cb(uint8_t conn_id, const uint8_t *data, size_t len, void *ctx) {
    (void)ctx;
    s1_bbs_on_packet(S1_BBS_SRC_WIFI, conn_id, data, len, fm1_ms);
}

static void s1_ncm_ws_cb(uint8_t conn_id, const uint8_t *data, size_t len, void *ctx) {
    (void)ctx;
    s1_bbs_on_packet(S1_BBS_SRC_NCM, conn_id, data, len, fm1_ms);
}

static bool s1_net_wifi_provision_cb(const char *ssid, const char *pass, void *ctx) {
    (void)ctx;
    bool ok = s1_wifi_provision(ssid, pass);
    if (ok) {
        char msg[40];
        snprintf(msg, sizeof(msg), "WIFI: %.30s", ssid);
        s1_ui_hud(&g_s1_ui, msg, fm1_ms);
        g_hw_dirty_mask |= (1u << 4);
        g_diag_dirty = 1u;
    }
    return ok;
}

static void s1_net_status_json_cb(char *buf, size_t cap, void *ctx) {
    (void)ctx;
    s1_sys_status_t sys;
    s1_fill_sys_status(&sys);
    uint8_t ws_cnt = (uint8_t)(s1_mini_tcp_ws_client_count(&g_s1w.tcp) +
                               ((!s1h_active() && usb_ncm_ready()) ? s1_usb_ncm_ws_client_count(&g_s1_ncm) : 0u));
    snprintf(buf, cap,
             "{\"product\":\"SUM-1\",\"version\":\"%s\",\"ip\":\"%s\","
             "\"wifi_mode\":%u,\"wifi_link\":%u,\"usb_host\":%u,"
             "\"ble_on\":%u,\"ble_conn\":%u,\"ble_name\":\"%s\","
             "\"bpm\":%u,\"ws_clients\":%u,\"isr_max_us\":%u,\"alnk_max_us\":%u}",
             S1_VERSION,
             sys.wifi_ip_str ? sys.wifi_ip_str : "0.0.0.0",
             (unsigned)sys.wifi_mode, (unsigned)sys.wifi_link, (unsigned)sys.usb_in_host,
             (unsigned)sys.ble_enabled, (unsigned)sys.ble_connected,
             sys.ble_name ? sys.ble_name : "SUM-1",
             (unsigned)g_s1_mixer.bpm, (unsigned)ws_cnt,
             (unsigned)sys.isr_max_us, (unsigned)sys.alnk_max_us);
}

static void s1_sx_rx_feed_pkt(s1_sx_rx_t *rx, uint32_t pkt, s1_bbs_src_t src, uint32_t now_ms) {
    uint8_t cin = (uint8_t)(pkt & 0x0Fu);
    uint8_t bytes[3] = {
        (uint8_t)((pkt >> 8) & 0xFFu),
        (uint8_t)((pkt >> 16) & 0xFFu),
        (uint8_t)((pkt >> 24) & 0xFFu)
    };
    size_t n = 0u;
    if (cin == 0x4u || cin == 0x7u) n = 3u;
    else if (cin == 0x6u)           n = 2u;
    else if (cin == 0x5u || cin == 0xFu) n = 1u;
    for (size_t i = 0u; i < n; i++) {
        uint8_t b = bytes[i];
        if (b == 0xF0u) {
            rx->in  = 1u;
            rx->len = 0u;
            rx->buf[rx->len++] = b;
        } else if (rx->in) {
            if (rx->len < sizeof(rx->buf)) {
                rx->buf[rx->len++] = b;
            } else {
                rx->in  = 0u;
                rx->len = 0u;
            }
            if (b == 0xF7u) {
                if (rx->in && rx->len >= 5u) {
                    uint8_t raw[128];
                    size_t rlen = s1_sysex_decode(rx->buf, rx->len, raw, sizeof(raw));
                    if (rlen > 0u) {
                        s1_bbs_on_packet(src, 0u, raw, rlen, now_ms);
                    }
                }
                rx->in  = 0u;
                rx->len = 0u;
            } else if (b & 0x80u) {
                /* Unexpected non-realtime status aborts SysEx */
                if (b < 0xF8u) {
                    rx->in  = 0u;
                    rx->len = 0u;
                }
            }
        }
    }
}

/* The transport IRQs only enqueue packets; mixer writes run in the same main
 * loop as hardware UI edits and BBS parameter writes. No audio ISR work. */
static void s1_apply_midi_remote(s1_midi_remote_t *remote, uint32_t pkt, uint32_t now_ms) {
    s1_remote_result_t res;
    if (!s1_midi_remote_apply(remote, &g_s1_mixer, pkt, &res)) return;
    g_hw_dirty_mask |= res.dirty_mask;
    char msg[40];
    if (res.notice == S1_REMOTE_SELECT) {
        if (res.bus == 0u) snprintf(msg, sizeof(msg), "MIDI SCOPE: MASTER");
        else snprintf(msg, sizeof(msg), "MIDI SCOPE: CH%u", (unsigned)res.bus);
        s1_ui_hud(&g_s1_ui, msg, now_ms);
    } else if (res.notice == S1_REMOTE_FX) {
        unsigned pct = ((unsigned)res.amount * 100u + 127u) / 255u;
        if (res.bus == 0u) snprintf(msg, sizeof(msg), "MIDI MST %s %u%%", s1_fx_tag(res.fx), pct);
        else snprintf(msg, sizeof(msg), "MIDI CH%u %s %u%%", (unsigned)res.bus, s1_fx_tag(res.fx), pct);
        s1_ui_hud(&g_s1_ui, msg, now_ms);
    } else if (res.notice == S1_REMOTE_TAP) {
        uint16_t prev = g_s1_mixer.bpm;
        s1_ui_tap_tempo(&g_s1_ui, &g_s1_mixer, now_ms);
        if (prev != g_s1_mixer.bpm) g_hw_dirty_mask |= (1u << 4);
    }
}

static void s1_receive_midi_pkt(s1_sx_rx_t *rx, s1_midi_remote_t *remote,
                               uint32_t pkt, s1_bbs_src_t src, uint32_t now_ms) {
    if ((pkt & 0x0Fu) == 0x0Bu) {
        /* A channel status aborts an unfinished SysEx message. */
        rx->in = 0u;
        rx->len = 0u;
        s1_apply_midi_remote(remote, pkt, now_ms);
        return; /* mixer-channel CCs are never forwarded to synths */
    }
    s1_sx_rx_feed_pkt(rx, pkt, src, now_ms);
}

/* UART1 is independent of USB host/USB-device mode. DMA is polled only from
 * the main loop. The older pinned BSP's count is valid only with a pending
 * RX/timeout event: do not replay an old HRXCNT when no bytes arrived. */
static void s1_drain_trs_midi(uint32_t now_ms) {
    if (!(FM1_UT1_CON0 & 0x4800u)) return;
    uint32_t n = fm1_uart1_rx_take();
    if (n > S1_TRS_DMA_N) {
        g_trs_rd = (g_trs_rd + n) & (S1_TRS_DMA_N - 1u);
        s1_remote_uart_reset(&g_trs_parser);
        return; /* DMA overrun: never interpret overwritten bytes as commands */
    }
    while (n--) {
        uint8_t b = g_trs_dma[g_trs_rd];
        g_trs_rd = (g_trs_rd + 1u) & (S1_TRS_DMA_N - 1u);
        uint32_t pkt;
        if (s1_remote_uart_byte(&g_trs_parser, b, &pkt))
            s1_apply_midi_remote(&g_trs_remote, pkt, now_ms);
    }
}

static void s1_drain_usb_midi(uint32_t now_ms) {
    while (g_midi_rx_r != g_midi_rx_w) {
        uint32_t pkt = g_midi_rx_ring[g_midi_rx_r & (S1_MIDI_RX_RING_N - 1u)];
        g_midi_rx_r++;
        s1_receive_midi_pkt(&g_usb_sx_rx, &g_usb_remote, pkt, S1_BBS_SRC_MIDI, now_ms);
    }
}

static void s1_reset_usb_midi_rx(void) {
    g_midi_rx_r = g_midi_rx_w;
    g_usb_sx_rx.in = 0u;
    g_usb_sx_rx.len = 0u;
    g_midi_bbs_active = 0u;
    g_midi_sync_mask = 0u;
    s1_midi_remote_reset(&g_usb_remote);
}

static void s1_drain_ble_midi(uint32_t now_ms) {
    /* Receiving MIDI writes does not require the peer to subscribe to outgoing
     * notifications. Distinguish a radio link from BBS transport readiness. */
    if (!s1_ble_has_link()) {
        while (s1_ble_poll_rx(NULL)) {} /* discard packets from a closed link */
        g_ble_sx_rx.in = 0u;
        g_ble_sx_rx.len = 0u;
        g_ble_sync_mask = 0u;
        g_ble_bbs_active = 0u;
        s1_midi_remote_reset(&g_ble_remote);
        return;
    }
    uint32_t pkt;
    while (s1_ble_poll_rx(&pkt)) {
        s1_receive_midi_pkt(&g_ble_sx_rx, &g_ble_remote, pkt, S1_BBS_SRC_BLE, now_ms);
    }
    if (!s1_ble_is_connected()) {
        g_ble_sync_mask = 0u;
        g_ble_bbs_active = 0u;
    }
}

/* ---------------- RAM-resident Wi-Fi OTA commit (zero XIP fetches) ---------------- */
static RAMFN void s1_ota_commit_ram(uint8_t *sec_buf, uint32_t stage_lo,
                                    const uint32_t *offs, uint32_t num_slots) {
    uint32_t took = 0u;
    __asm__ volatile("cli");
    for (uint32_t i = 0; i < num_slots; i++) {
        uint32_t off = offs[i];
        uint32_t src_off = stage_lo + i * 4096u;
        if (off < 0x00004000u || off >= FL_APP_END || (off & 0xFFFu)) continue;
        if (src_off < S1_OTA_STAGE_LO || (src_off + 4096u) > S1_OTA_STAGE_HI) continue;
        fm1_wdt_feed_inl();
        if (fl_read_ram(src_off, sec_buf, 4096u) != 0) fm1_core_reset();
        fm1_wdt_feed_inl();
        (void)fl_erase4k_ram(off, &took);
        fm1_wdt_feed_inl();
        for (uint32_t pg = 0; pg < 4096u; pg += 256u) {
            (void)fl_prog_ram(off + pg, sec_buf + pg, 256u, &took);
            fm1_wdt_feed_inl();
        }
    }
    fm1_core_reset();
}

/* ---------------- CPU1 parallel DSP hooks ---------------- */
static int s1_c1_run_hook(s1_c1_job_fn fn, uint32_t arg) {
    return fm1_cpu1_run((fm1_cpu1_fn)fn, arg);
}
static int s1_c1_wait_hook(void) {
    return fm1_cpu1_wait();
}

/* ---------------- ISRs ---------------- */
/* ALNK0 CS4344 I2S DAC ISR (prio 3, 44.1 kHz / 256 frames = ~5.8 ms) */
void fm1_alnk0_irq(void) {
    uint8_t p = fm1_audio_pending();
    fm1_audio_ack_aux(p);
    if (p & FM1_AUDIO_HALF) {
        uint32_t half = fm1_audio_free_half();
        int32_t *dst = g_alnk_buf + half * S1_AUDIO_HALF_WORDS;
        uint32_t t0 = fm1_ticks();
        S1_FAR(s1_mixer_render)(&g_s1_mixer, dst, HALF_FRAMES);
        s1_diag_alnk_sample(&g_s1_diag, (fm1_ticks() - t0) / FM1_TICKS_PER_US);
        fm1_audio_ack_half();
    }
}
extern void isr_alnk0(void);

/* TIMER5 20 kHz ISR (prio 4, preempts ALNK0; lock-free SPSC producer for USB audio) */
void fm1_timer5_irq(void) {
    static uint32_t sub, last, acc;
    static uint8_t  init, div;
    uint32_t t = fm1_ticks();
    fm1_timer5_ack();
    if ((++div & 1u) != 0u) fm1_input_tick();
    if (!init) {
        init = 1u;
        last = t;
    } else {
        uint32_t dt = t - last;
        last = t;
        acc += dt;
        while (acc >= 1000u * FM1_TICKS_PER_US) {
            acc -= 1000u * FM1_TICKS_PER_US;
            fm1_ms++;
        }
        if (s1h.run) {
            s1_diag_isr_sample(&g_s1_diag, dt / FM1_TICKS_PER_US);
        }
    }
    if (s1h_active()) {
        s1h_isr_poll();                 /* every tick (~50 us): multi-device ISO scheduler */
    } else if (++sub >= 10u) {
        sub = 0u;
        usb_poll();                     /* Device mode (2 kHz): MIDI + M-UPGRADE OTA */
    }
}
extern void isr_timer5(void);

/* ---------------- ADC (Battery % & Master Volume Pot) ---------------- */
static void s1_update_adc(uint32_t now_ms) {
    int32_t m = fm1_adc_read(FM1_ADC_MASTER);
    if (m >= 0) {
        g_cached_pot = m;
        g_pot_valid  = 1u;
    }

    if ((now_ms - g_last_batt_ms) < 100u && g_batt_ema_x16 != 0) return;
    g_last_batt_ms = now_ms;
    int32_t b = fm1_adc_read(FM1_ADC_BATT);
    if (b <= 0) return;
    int32_t b16 = b * 16;
    if (g_batt_ema_x16 == 0) {
        g_batt_ema_x16 = b16;
    } else {
        g_batt_ema_x16 += (b16 - g_batt_ema_x16) / 16;
    }
    /* Verified M-VAVE FM-1 battery divider ADC scale:
     * 500 (~3.35 V empty) .. 620 (~4.20 V full), +-2% hysteresis */
    int32_t raw = (g_batt_ema_x16 + 8) / 16;
    int32_t pct;
    if (raw <= 500)      pct = 0;
    else if (raw >= 620) pct = 100;
    else                 pct = ((raw - 500) * 100) / 120;

    int32_t diff = pct - (int32_t)g_batt_pct;
    if (g_batt_ema_x16 == b16 || pct == 0 || pct == 100 || diff >= 2 || diff <= -2) {
        g_batt_pct = (uint8_t)pct;
    }
}

/* ---------------- Matrix LEDs (FM1_KEYMAP) ---------------- */
static void s1_set_led_id(uint32_t id, uint8_t level) {
    for (uint32_t p = 0; p < FM1_NCOL; p++) {
        for (uint32_t r = 1; r < 5u; r++) {
            if (FM1_KEYMAP[r][p] == (int8_t)id) {
                uint8_t bit = (uint8_t)(1u << r);
                if (level >= 2u) {
                    fm1_led[p]     |= bit;
                    fm1_led_dim[p] &= (uint8_t)~bit;
                } else if (level == 1u) {
                    fm1_led[p]     &= (uint8_t)~bit;
                    fm1_led_dim[p] |= bit;
                } else {
                    fm1_led[p]     &= (uint8_t)~bit;
                    fm1_led_dim[p] &= (uint8_t)~bit;
                }
            }
        }
    }
}

static void s1_apply_leds(const s1_leds_t *leds) {
    for (uint32_t b = 0; b < S1_BTN_COUNT; b++) {
        s1_set_led_id(b, leds->btn[b]);
    }
    /* PLAY green LED sits at col 8, row PA5 (bit 1) */
    if (leds->play_green >= 2u) {
        fm1_led[8]     |= (1u << 1);
        fm1_led_dim[8] &= (uint8_t)~(1u << 1);
    } else if (leds->play_green == 1u) {
        fm1_led[8]     &= (uint8_t)~(1u << 1);
        fm1_led_dim[8] |= (1u << 1);
    } else {
        fm1_led[8]     &= (uint8_t)~(1u << 1);
        fm1_led_dim[8] &= (uint8_t)~(1u << 1);
    }
    for (uint32_t k = 0; k < S1_KEY_COUNT; k++) {
        s1_set_led_id(14u + k, leds->key[k]);
    }
}

/* ---------------- M-UPGRADE OTA hooks (keeps the FM-1 reflashable over USB) ---------------- */
static uint32_t ota_now_ms(void) { return fm1_ms; }
static void ota_idle(void) { fm1_wdt_feed(); }
static int ota_in_area(uint32_t off, uint32_t n) { return FL_IN(off, n, OTA_AREA, OTA_AREA + OTA_AREA_LEN); }
static int ota_erase(uint32_t off) {
    uint32_t took;
    if (!ota_in_area(off, 0x1000u) || (off & 0xFFFu)) return -8;
    return fl_erase4k(off, &took);
}
static int ota_prog(uint32_t off, const void *p, uint32_t n) {
    if (!ota_in_area(off, n)) return -8;
    return fl_write(off, p, n);
}
static int ota_fread(uint32_t off, void *p, uint32_t n) { return fl_read(off, p, n); }
static void ota_show(uint32_t step, int32_t code) {
    fm1_lcd_fill_rect(0, 212, 240, 20, 0x0000);
    if (step < 9u) {
        uint32_t w = (step > 6u ? 6u : step) * 40u;
        fm1_lcd_fill_rect(0, 212, w, 20, 0x07FF);
    } else {
        fm1_lcd_fill_rect(0, 212, 240, 20, code == 1 ? 0x07E0 : 0xF800);
    }
}
static void ota_commit(const uint8_t *parm) {
    s1_ble_stop();
    g_boot_guard.pending = 0;
    g_boot_guard.failed = 0;
    usb_detach();
    fm1_delay_ms(30);
    fm1_enter_update(parm);
}

static uint32_t s1_ota_service(void) {
    uint32_t d = ota_take();
    if (ota_hs(d)) ota_reply_identity(1);
    return d;
}

/* ---------------- UDP RPC callbacks ---------------- */
static uint32_t rpc_now_ms(void *ctx) { (void)ctx; return fm1_ms; }
static void rpc_set_mode(void *ctx, s1_poll_mode_t m) {
    (void)ctx;
    s1h_set_mode(m);
    s1_diag_log(&g_s1_diag, fm1_ms, "RPC MODE %s", s1_poll_mode_name(m));
}
static void rpc_rescan(void *ctx) {
    (void)ctx;
    s1h_rescan();
    s1_diag_log(&g_s1_diag, fm1_ms, "RPC RESCAN");
}
static void rpc_set_host(void *ctx, uint8_t on) {
    (void)ctx;
    s1h_set_role(on ? S1_USB_ROLE_AUTO : S1_USB_ROLE_DEVICE);
    s1_diag_log(&g_s1_diag, fm1_ms, "RPC HOST=%u", (unsigned)on);
}
static void rpc_reset_stats(void *ctx) {
    (void)ctx;
    s1_sched_reset_stats(&s1h_sched, fm1_ms);
}
static void rpc_start_cap(void *ctx, s1_poll_mode_t mode, uint16_t dur_s, uint8_t quiet) {
    (void)ctx;
    if (s1h_sched.mode != mode) s1h_set_mode(mode);
    s1_cap_start(&g_s1_diag, &s1h_sched, mode, dur_s, quiet, fm1_ms);
    if (quiet) {
        g_quiet_arm_ms = fm1_ms + 60u;
        if (!g_quiet_arm_ms) g_quiet_arm_ms = 1u;
    } else {
        g_quiet_arm_ms = 0u;
        s1_wifi_set_quiet(false);
    }
}
static int rpc_flash_read(void *ctx, uint32_t off, void *dst, uint32_t n) {
    (void)ctx;
    return fl_read(off, dst, n);
}
static int rpc_flash_erase4k(void *ctx, uint32_t off) {
    (void)ctx;
    if (!g_flash_ok || off < S1_OTA_STAGE_LO || (off + S1_OTA_SECTOR_SIZE) > S1_OTA_STAGE_HI ||
        (off & (S1_OTA_SECTOR_SIZE - 1u)) != 0u) {
        return -1;
    }
    uint32_t took = 0u;
    bool was_run = s1h_bus_lock();
    memset(g_alnk_buf, 0, sizeof(g_alnk_buf));
    __asm__ volatile("csync" ::: "memory");
    fm1_wdt_feed();
    int rc = fl_erase4k(off, &took);
    fm1_wdt_feed();
    s1h_bus_unlock(was_run);
    return rc;
}
static int rpc_flash_write(void *ctx, uint32_t off, const void *src, uint32_t n) {
    (void)ctx;
    if (!g_flash_ok || !src || n == 0u ||
        off < S1_OTA_STAGE_LO || off > S1_OTA_STAGE_HI || n > (S1_OTA_STAGE_HI - off)) {
        return -1;
    }
    bool was_run = s1h_bus_lock();
    fm1_wdt_feed();
    int rc = fl_write(off, src, n);
    fm1_wdt_feed();
    s1h_bus_unlock(was_run);
    return rc;
}

typedef struct {
    bool usb_was_run;
} s1_flash_ctx_t;
static s1_flash_ctx_t g_flash_ctx;

static int store_fl_read(uint32_t off, uint8_t *dst, uint32_t len, void *ctx) {
    (void)ctx;
    return g_flash_ok ? fl_read(off, dst, len) : -1;
}
static int store_fl_erase4k(uint32_t off, void *ctx) {
    (void)ctx;
    uint32_t took = 0u;
    return g_flash_ok ? fl_erase4k(off, &took) : -1;
}
static int store_fl_write(uint32_t off, const uint8_t *src, uint32_t len, void *ctx) {
    (void)ctx;
    return g_flash_ok ? fl_write(off, src, len) : -1;
}
static void store_before_write(void *ctx) {
    ((s1_flash_ctx_t *)ctx)->usb_was_run = s1h_bus_lock();
}
static void store_after_write(void *ctx) {
    s1h_bus_unlock(((s1_flash_ctx_t *)ctx)->usb_was_run);
}
static void store_before_erase(void *ctx) {
    (void)ctx;
    /* Silence DAC DMA ring before IRQ-off NOR sector erase (~8-17 ms) */
    memset(g_alnk_buf, 0, sizeof(g_alnk_buf));
    __asm__ volatile("csync" ::: "memory");
}

static void s1_on_usb_ch_added(uint8_t ch, uint64_t dev_id) {
    bool loaded = s1_store_apply_channel(&g_s1_store, &g_s1_mixer, ch, dev_id);
    s1_store_sync_clean(&g_s1_store, &g_s1_mixer, &s1h_sched);
    if (ch < S1_MAX_CH) g_hw_dirty_mask |= (uint8_t)(1u << ch);
    g_diag_dirty = 1u;
    if (loaded) {
        s1_diag_log(&g_s1_diag, fm1_ms, "CH%u RESTORED %08lx",
                    (unsigned)(ch + 1u), (unsigned long)(dev_id & 0xFFFFFFFFu));
    }
}

static void s1_on_usb_ch_removing(uint8_t ch, uint64_t dev_id) {
    if (dev_id != 0ULL && s1_store_capture_if_changed(&g_s1_store, &g_s1_mixer, ch, dev_id)) {
        g_s1_store.profile_dirty = 1u;
        g_s1_store.dirty         = 1u;
    }
    if (g_s1_mixer.voc_ch == (int8_t)ch) {
        for (uint8_t v = 0; v < S1_VOC_VOICES; v++) g_s1_mixer.voc_notes[v] = 0u;
        s1_voc_reset_state(&g_s1_mixer.voc_st);
    }
    s1_mixer_reset_channel(&g_s1_mixer, ch);
    if (ch < S1_MAX_CH) g_hw_dirty_mask |= (uint8_t)(1u << ch);
    g_diag_dirty = 1u;
}

static void s1_on_usb_ch_removed(void) {
    s1_store_sync_clean(&g_s1_store, &g_s1_mixer, &s1h_sched);
    g_diag_dirty = 1u;
}

static void s1_on_usb_midi_added(uint8_t port_idx, uint64_t dev_id, const char *name) {
    (void)name;
    if (port_idx >= S1_MIDI_PORTS) return;
    bool loaded = s1_store_apply_midi(&g_s1_store, &g_s1_ui.midi, port_idx, dev_id);
    s1h_midi_set_clk_mask(s1_midi_ctrl_clk_mask(&g_s1_ui.midi));
    g_hw_dirty_mask |= (uint16_t)(1u << (6u + port_idx));
    g_diag_dirty = 1u;
    if (loaded) {
        s1_diag_log(&g_s1_diag, fm1_ms, "MIDI P%u RESTORED %08lx",
                    (unsigned)(port_idx + 1u), (unsigned long)(dev_id & 0xFFFFFFFFu));
    }
}

static void s1_on_usb_midi_removing(uint8_t port_idx, uint64_t dev_id) {
    if (port_idx >= S1_MIDI_PORTS) return;
    if (dev_id != 0ULL && s1_store_capture_midi_if_changed(&g_s1_store, &g_s1_ui.midi, port_idx, dev_id)) {
        g_s1_store.midi_profile_dirty = 1u;
        g_s1_store.dirty              = 1u;
    }
    s1_midi_port_reset(&g_s1_ui.midi.port[port_idx]);
    s1h_midi_set_clk_mask(s1_midi_ctrl_clk_mask(&g_s1_ui.midi));
    g_hw_dirty_mask |= (uint16_t)(1u << (6u + port_idx));
    g_diag_dirty = 1u;
}

static int s1_commit_store(uint32_t now_ms) {
    if (!g_flash_ok) return -1;
    s1_store_capture_all(&g_s1_store, &g_s1_mixer, &s1h_sched);
    int rc = s1_store_save(&g_s1_store);
    if (rc == 0 && (g_s1_ui.scenes_dirty || !g_s1_store.scene_valid)) {
        rc = s1_store_save_scenes(&g_s1_store, g_s1_ui.scenes);
        if (rc == 0) g_s1_ui.scenes_dirty = 0u;
    }
    if (rc == 0) {
        s1_midi_port_info_t minfos[S1_MIDI_PORTS];
        s1h_fill_midi_ports(minfos);
        s1_store_capture_midi_all(&g_s1_store, &g_s1_ui.midi, minfos);
        if (g_s1_ui.midi.dirty || g_s1_store.midi_dirty ||
            g_s1_store.midi_profile_dirty || !g_s1_store.midi_valid) {
            rc = s1_store_save_midi(&g_s1_store);
            if (rc == 0) g_s1_ui.midi.dirty = 0u;
        }
    }
    if (rc == 0) {
        g_s1_store.last_save_ms = now_ms;
        s1_store_mark_clean(&g_s1_store, &g_s1_mixer, &s1h_sched);
        s1_diag_log(&g_s1_diag, now_ms, "FLASH SAVED #%lu S%u.%u",
                    (unsigned long)g_s1_store.blob.seq,
                    (unsigned)g_s1_store.active_sec,
                    (unsigned)g_s1_store.active_slot);
    } else {
        s1_diag_log(&g_s1_diag, now_ms, "FLASH SAVE ERR %d", rc);
    }
    return rc;
}
static void rpc_get_hw(void *ctx, s1_hw_info_t *out) {
    (void)ctx;
    out->host_on     = s1h.on;
    out->run         = s1h.run;
    out->hub_found   = s1h.hub_found;
    out->hub_ports   = s1h.hub_ports;
    out->probed      = s1h.probed;
    out->rejected    = s1h.rejected;
    out->flash_ok    = g_flash_ok;
    out->flash_jedec = g_flash_jedec;
    out->wifi_ip     = g_s1w.ip;
    out->wifi_rssi   = g_s1w.rssi;
    out->wifi_state  = s1_wifi_status_str();
    out->last_err    = s1h.last_err;
    out->version     = S1_VERSION;
    if (s1h.on && !s1h.run) {
        out->sie_devctl = (uint8_t)sie_rd(S1H_S_DEVCTL);
        out->sie_power  = (uint8_t)sie_rd(S_POWER);
        out->sie_rxcsr1 = (uint8_t)fm1_usb_line();
    }
}
static void rpc_defer_act(void *ctx, s1_deferred_act_t act) {
    (void)ctx;
    g_defer_act = act;
    g_defer_at_ms = fm1_ms + 80u;
    if (!g_defer_at_ms) g_defer_at_ms = 1u;
}

/* ---------------- Display ---------------- */
#define S1_TFT_BAND_H 20u
#define S1_TFT_BANDS  (S1_FB_H / S1_TFT_BAND_H)
static uint32_t g_band_h1[S1_TFT_BANDS];
static uint32_t g_band_h2[S1_TFT_BANDS];
static uint8_t  g_bands_valid;

static void s1_flush_bands(bool poll_wifi, bool force_all) {
    for (uint16_t b = 0u; b < S1_TFT_BANDS; b++) {
        uint16_t row = (uint16_t)(b * S1_TFT_BAND_H);
        const uint32_t *wp = (const uint32_t *)(const void *)(g_fb + (size_t)row * S1_FB_W);
        uint32_t words = ((uint32_t)S1_FB_W * S1_TFT_BAND_H) / 2u;
        uint32_t h1 = 2166136261u;
        uint32_t h2 = 0x9E3779B9u;
        for (uint32_t i = 0u; i < words; i++) {
            uint32_t v = wp[i];
            h1 = (h1 ^ v) * 16777619u;
            h2 = ((h2 << 5) | (h2 >> 27)) ^ (v + i);
        }
        if (force_all || !g_bands_valid || h1 != g_band_h1[b] || h2 != g_band_h2[b]) {
            g_band_h1[b] = h1;
            g_band_h2[b] = h2;
            if (fm1_lcd_blit(0, row, S1_FB_W, S1_TFT_BAND_H,
                             g_fb + (size_t)row * S1_FB_W,
                             (uint32_t)S1_FB_W * S1_TFT_BAND_H) != 0) {
                g_bands_valid = 0u;
                return;
            }
            if (poll_wifi) {
                s1_wifi_poll();
                s1_usb_ncm_service();
            }
        }
    }
    g_bands_valid = 1u;
}

static void s1_fault(const fm1_crash_t *c) {
    if (!g_display_ready) {
        fm1_lcd_init();
        fm1_lcd_backlight(1);
    }
    char line[40];
    s1_fill(g_fb, 0, 0, S1_FB_W, S1_FB_H, S1_COL_FAULT_BG);
    s1_text(g_fb, 12, 10, "SUM-1 FAULT", S1_COL_WHITE, 2);
    if (c) {
        snprintf(line, sizeof(line), "VEC %u", (unsigned)c->vec);         s1_text(g_fb, 12, 50, line, S1_COL_WHITE, 1);
        snprintf(line, sizeof(line), "PC  %08x", (unsigned)c->pc);        s1_text(g_fb, 12, 62, line, S1_COL_WHITE, 1);
        snprintf(line, sizeof(line), "UP  %u MS", (unsigned)c->uptime_ms); s1_text(g_fb, 12, 74, line, S1_COL_WHITE, 1);
    }
    s1_text(g_fb, 12, 210, "REBOOTING...", S1_COL_WHITE, 1);
    s1_flush_bands(false, true);
    for (uint32_t i = 0; i < 30u; i++) {
        fm1_wdt_feed();
        fm1_delay_ms(100);
    }
    fm1_reboot();
}
static void fm1_fault(const fm1_crash_t *c) { s1_fault(c); }

static void s1_fill_sys_status(s1_sys_status_t *sys) {
    memset(sys, 0, sizeof(*sys));
    sys->usb_role     = s1h.role;
    sys->usb_in_host  = s1h.on;
    sys->usb_dev_conn = (uint8_t)(!s1h.on && usb.config != 0u);
    sys->usb_vbus     = (uint8_t)(usb.config != 0u);
    sys->ncm_ready    = (uint8_t)(!s1h_active() && usb_ncm_ready() != 0);
    sys->hub_found    = s1h.hub_found;
    sys->hub_ports    = s1h.hub_ports;
    sys->probed       = s1h.probed;
    sys->usb_run      = s1h.run;
    sys->midi_clk_on  = s1h.midi_clk_on;
    sys->midi_out_cnt = s1h_midi_active_count();
    s1h_fill_midi_ports(sys->midi_ports);
    sys->usb_err      = s1h.last_err;

    sys->wifi_mode    = s1_wifi_get_mode();
    sys->wifi_link    = s1_wifi_get_link();
    sys->wifi_clients = s1_wifi_client_count();
    sys->wifi_rssi    = g_s1w.rssi;
    sys->wifi_ip_str  = s1_wifi_status_str();
    sys->wifi_err_str = s1_wifi_status_str();

    sys->ble_enabled   = g_ble_boot_started ? (uint8_t)(s1_ble_is_enabled() ? 1u : 0u)
                                            : g_s1_store.ble_enabled;
    sys->ble_connected = (uint8_t)(s1_ble_is_connected() ? 1u : 0u);
    sys->ble_name      = s1_ble_name();

    sys->battery_pct  = g_batt_pct;
    sys->isr_max_us   = g_s1_diag.isr_max_us;
    sys->isr_overruns = g_s1_diag.isr_overruns;
    sys->alnk_max_us  = g_s1_diag.alnk_max_us;
    sys->version      = S1_VERSION;
}

static void s1_run_deferred_action(void) {
    s1_deferred_act_t act = g_defer_act;
    g_defer_act = S1_ACT_NONE;
    g_defer_at_ms = 0u;
    if (act == S1_ACT_REBOOT) {
        s1_ble_stop();
        s1w_radio_gate_off();
        s1h_detach();
        fm1_usb_off();
        fm1_reboot();
    } else if (act == S1_ACT_UBOOT) {
        s1_ble_stop();
        s1w_radio_gate_off();
        s1h_detach();
        fm1_usb_off();
        g_boot_guard.pending = 0;
        g_boot_guard.failed = 0;
        fm1_enter_uboot();
    } else if (act == S1_ACT_OTA_COMMIT) {
        s1_fill(g_fb, 0, 0, S1_FB_W, S1_FB_H, S1_COL_BG);
        s1_text(g_fb, 12, 80, "WIFI OTA FLASHING", S1_COL_TEAL, 2);
        s1_text(g_fb, 12, 114, "DO NOT POWER OFF...", S1_COL_WHITE, 1);
        s1_flush_bands(false, true);
        s1_ble_stop();
        s1w_radio_gate_off();
        s1h_detach();
        fm1_usb_off();
        fm1_cpu1_stop();
        g_boot_guard.pending = 0;
        g_boot_guard.failed = 0;
        FL_FAR(s1_ota_commit_ram)(g_ota_sec_buf, g_s1_rpc.ota.stage_lo,
                                  g_s1_rpc.ota.slot_off, g_s1_rpc.ota.num_slots);
    }
}

/* ---------------- Main ---------------- */
static void s1_main(void) {
    fm1_vdc14_raise(7u);
    fm1_sysvdd_raise(15u);
    fm1_power_stock();
    fm1_clock_stock();

    g_flash_jedec = fl_jedec();
    g_flash_ok = (g_flash_jedec == 0x856014u || g_flash_jedec == 0xB36014u);
    if (g_flash_ok) {
        fl_plain_window_init();
        ota_boot_cleanup();
    }

    fm1_lcd_init();
    fm1_lcd_fill_rect(0, 0, 240, 240, 0x0000u);
    fm1_lcd_backlight(1);
    g_display_ready = true;
    fm1_input_init();
    fm1_adc_init();
    {
        static const uint8_t k_ncm_host_mac[6] = { 0x02u, 0x53u, 0x55u, 0x4Du, 0x31u, 0x02u };
        usb_ncm_set_mac(k_ncm_host_mac);
    }
    usb_start();

    s1_mixer_init(&g_s1_mixer);
    s1_ui_init(&g_s1_ui);
    s1_diag_init(&g_s1_diag);
    s1_sched_init(&s1h_sched, S1_POLL_BULK_EMU);

    static const s1_store_io_t k_store_io = {
        .read         = store_fl_read,
        .erase4k      = store_fl_erase4k,
        .write        = store_fl_write,
        .before_write = store_before_write,
        .after_write  = store_after_write,
        .before_erase = store_before_erase,
        .ctx          = &g_flash_ctx,
    };
    s1_store_init(&g_s1_store, &k_store_io);
    if (g_flash_ok && s1_store_load(&g_s1_store)) {
        s1_store_apply_master(&g_s1_store, &g_s1_mixer);
    }
    if (g_flash_ok) {
        (void)s1_store_load_scenes(&g_s1_store, g_s1_ui.scenes);
        (void)s1_store_load_midi(&g_s1_store);
    }
    s1_store_mark_clean(&g_s1_store, &g_s1_mixer, &s1h_sched);
    snprintf(s1h.last_err, sizeof(s1h.last_err), "-");

    /* Start CPU1 second core before audio & timer ISRs (while interrupts are off). */
    extern char _etext[];
    uint32_t build_id = (uint32_t)(uintptr_t)_etext ^ 0x53310000u;
    for (const char *vp = S1_VERSION; *vp; vp++) {
        build_id = (build_id * 33u) ^ (uint32_t)(uint8_t)*vp;
    }
    fm1_cpu1_bar_build(build_id);
    int c1_rc = fm1_cpu1_start();
    if (c1_rc == 0) {
        s1_mixer_set_cpu1_hooks(s1_c1_run_hook, s1_c1_wait_hook);
    }

    /* Start ALNK0 CS4344 44.1 kHz DAC DMA (prio 3) + TIMER5 20 kHz USB / 10 kHz Input ISR (prio 4)
     * BEFORE locking the top-of-RAM vector table. */
    (void)fm1_audio_init_checked(g_alnk_buf,
                                 (uint32_t)(sizeof(g_alnk_buf) / sizeof(g_alnk_buf[0])),
                                 S1_AUDIO_HALF_WORDS, FM1_AUDIO_RATE, isr_alnk0, 3);
    /* UART1 MIDI IN: set PH8 before TIMER5 can access the input GPIO bank.
     * RXCNT is the event threshold, RXEADR specifies the DMA wrap. */
    fm1_uart1_midi_init(g_trs_dma, S1_TRS_DMA_N);
    FM1_UT1_RXCNT = 32u;
    fm1_timer5_start(isr_timer5, 4);
    fm1_guard_lock_top();
    g_top_locked = true;
    fm1_irq_enable_all();

    static const s1_rpc_ops_t k_rpc_ops = {
        .now_ms        = rpc_now_ms,
        .set_mode      = rpc_set_mode,
        .rescan        = rpc_rescan,
        .set_host      = rpc_set_host,
        .reset_stats   = rpc_reset_stats,
        .start_cap     = rpc_start_cap,
        .flash_read    = rpc_flash_read,
        .flash_erase4k = rpc_flash_erase4k,
        .flash_write   = rpc_flash_write,
        .get_hw        = rpc_get_hw,
        .defer_act     = rpc_defer_act,
    };
    static const s1_net_cb_t k_wifi_net_cb = {
        .on_ws_packet       = s1_wifi_ws_cb,
        .on_wifi_provision  = s1_net_wifi_provision_cb,
        .on_get_status_json = s1_net_status_json_cb,
        .ctx                = NULL,
    };
    static const s1_net_cb_t k_ncm_net_cb = {
        .on_ws_packet       = s1_ncm_ws_cb,
        .on_wifi_provision  = s1_net_wifi_provision_cb,
        .on_get_status_json = s1_net_status_json_cb,
        .ctx                = NULL,
    };
    static const uint8_t k_ncm_dev_mac[6] = { 0x02u, 0x53u, 0x55u, 0x4Du, 0x31u, 0x01u };
    s1_usb_ncm_init(&g_s1_ncm, k_ncm_dev_mac, 80u, &k_ncm_net_cb, s1_ncm_eth_tx, NULL);

    s1_rpc_init(&g_s1_rpc, &s1h_sched, &g_s1_diag,
                g_ota_sec_buf, S1_OTA_STAGE_LO, S1_OTA_STAGE_HI, &k_rpc_ops, NULL);
    s1_wifi_init(&g_s1_rpc, &k_wifi_net_cb);
    s1_diag_log(&g_s1_diag, fm1_ms, "BOOT %s FL=%06x C1=%s(%u)", S1_VERSION,
                (unsigned)g_flash_jedec, fm1_cpu1_on ? "ON" : "OFF", (unsigned)fm1_cpu1_gave_up);
    if (g_s1_store.has_valid) {
        s1_diag_log(&g_s1_diag, fm1_ms, "STORE #%lu S%u.%u BPM=%u",
                    (unsigned long)g_s1_store.blob.seq,
                    (unsigned)g_s1_store.active_sec,
                    (unsigned)g_s1_store.active_slot,
                    (unsigned)g_s1_mixer.bpm);
    }

    /* Default to AUTO (USB Host with automatic PC Device fallback) and MIDI Clock ON */
    s1h.role          = S1_USB_ROLE_AUTO;
    s1h.midi_clk_on   = 1u;
    s1h.midi_clk_mask = 0x0Fu;
    s1_bbs_shadow_capture(&g_bbs_shadow);
    bool     splash_active    = true;
    uint32_t splash_start_ms  = fm1_ms;
    uint32_t splash_draw_ms   = splash_start_ms;
    uint16_t splash_prev_btns = (uint16_t)(fm1_in.buttons & 0x3FFFu);
    uint32_t splash_prev_keys = fm1_in.notes & 0x07FFFFFFu;
    (void)s1_splash_render(g_fb, 0u);
    s1_flush_bands(true, true);

    uint32_t t0 = fm1_ms;
    while ((uint32_t)(fm1_ms - t0) < 1500u) {
        uint32_t snow = fm1_ms;
        fm1_wdt_feed();
        usb_retry(snow);
        while (s1_ota_service()) {}
        if (splash_active) {
            uint16_t btns = (uint16_t)(fm1_in.buttons & 0x3FFFu);
            uint32_t keys = fm1_in.notes & 0x07FFFFFFu;
            uint16_t new_btns = (uint16_t)(btns & (uint16_t)(~splash_prev_btns));
            uint32_t new_keys = keys & (~splash_prev_keys);
            splash_prev_btns = btns;
            splash_prev_keys = keys;
            if (new_btns != 0u || new_keys != 0u) {
                splash_active = false;
                g_s1_ui.prev_buttons = btns;
                g_s1_ui.prev_keys    = keys;
            } else if ((uint32_t)(snow - splash_draw_ms) >= 33u) {
                splash_draw_ms = snow;
                if (!s1_splash_render(g_fb, (uint32_t)(snow - splash_start_ms))) {
                    splash_active = false;
                } else {
                    s1_flush_bands(true, false);
                }
            }
        }
        if (usb.config != 0u) break;
        fm1_delay_ms(5);
    }
    if (usb.config != 0u) {
        s1h.auto_dev = 1u;
        snprintf(s1h.last_err, sizeof(s1h.last_err), "PC DEVICE");
        s1_diag_log(&g_s1_diag, fm1_ms, "BOOT -> PC DEVICE");
    } else {
        s1h_switch(1u);
    }

    uint32_t last_ctrl_ms   = 0u;
    uint32_t last_draw_ms   = splash_active ? splash_draw_ms : (fm1_ms - 66u);
    uint32_t last_stats_ms  = 0u;
    uint32_t last_meters_ms = 0u;
    uint32_t last_diag_ms   = 0u;

    for (;;) {
        uint32_t now = fm1_ms;
        fm1_wdt_feed();
        s1h_task(now);

        if (!s1h_active()) {
            usb_retry(now);
            mi_r = mi_w;
            midi_in_overflow = 0u;
            while (s1_ota_service()) fm1_wdt_feed();
            if (!usb.config || usb.suspended || usb.ota_req) {
                s1_reset_usb_midi_rx();
            } else {
                s1_drain_usb_midi(now);
            }
            if (usb.uboot_req) {
                s1_ble_stop();
                usb_detach();
                fm1_delay_ms(30);
                fm1_enter_uboot();
            }
            if (usb.ota_req) {
                usb.ota_req = 0;
                s1_ble_stop();
                if (g_flash_ok) ota_session();
            }
        } else {
            s1_reset_usb_midi_rx();
        }

        if (!g_boots_ok && now > 2000u) {
            g_boots_ok = 1u;
            g_boot_guard.pending = 0;
            g_boot_guard.failed = 0;
            if (!g_ble_boot_started) {
                g_ble_boot_started = 1u;
                if (g_s1_store.ble_enabled) {
                    s1w_init_mac();
                    s1_ble_set_enabled(true, g_s1w.mac);
                }
            }
        }

        /* Timed Phase 0 capture tick & RF quiet-window management */
        if (g_quiet_arm_ms && (int32_t)(now - g_quiet_arm_ms) >= 0) {
            g_quiet_arm_ms = 0u;
            if (g_s1_diag.cap.state == S1_CAP_RUNNING && g_s1_diag.cap.quiet) {
                s1_wifi_set_quiet(true);
            }
        }
        if (s1_cap_tick(&g_s1_diag, &s1h_sched, now)) {
            g_quiet_arm_ms = 0u;
            s1_wifi_set_quiet(false);
        }

        /* Cooperative Wi-Fi + USB CDC-NCM + BLE-MIDI + paced BBS snapshot sync */
        s1_usb_ncm_service();
        s1_wifi_poll();
        s1_drain_ble_midi(now);
        s1_drain_trs_midi(now);
        s1_bbs_pump_sync(now);

        if (g_defer_act != S1_ACT_NONE && (int32_t)(now - g_defer_at_ms) >= 0) {
            s1_run_deferred_action();
        }

        /* 30 Hz control, ADC, meter decay, and matrix LED update */
        if ((uint32_t)(now - last_ctrl_ms) >= 33u) {
            last_ctrl_ms = now;
            s1_update_adc(now);
            s1_ble_set_fast_adv(now < 60000u || g_s1_ui.screen == S1_SCR_GLO);

            s1_input_t in;
            in.buttons          = (uint16_t)(fm1_in.buttons & 0x3FFFu);
            in.keys             = fm1_in.notes & 0x07FFFFFFu;
            in.master_pot       = (uint8_t)(g_cached_pot >> 2);
            in.master_pot_valid = g_pot_valid;
            for (uint32_t e = 0; e < S1_ENC_COUNT; e++) {
                int32_t d = fm1_enc_take(e);
                if (d > 127) d = 127;
                if (d < -127) d = -127;
                in.enc[e] = (int8_t)d;
            }

            s1_sys_status_t sys;
            s1_fill_sys_status(&sys);

            bool splash_consumed_press = false;
            if (splash_active) {
                uint16_t new_btns = (uint16_t)(in.buttons & (uint16_t)(~splash_prev_btns));
                uint32_t new_keys = in.keys & (~splash_prev_keys);
                splash_prev_btns = in.buttons;
                splash_prev_keys = in.keys;
                if (new_btns != 0u || new_keys != 0u) {
                    splash_active = false;
                    g_s1_ui.prev_buttons = in.buttons;
                    g_s1_ui.prev_keys    = in.keys;
                    splash_consumed_press = true;
                    last_draw_ms = now - 66u;
                } else if ((uint32_t)(now - splash_start_ms) >= S1_SPLASH_DURATION_MS) {
                    splash_active = false;
                    last_draw_ms = now - 66u;
                }
            }

            if (!splash_active && !splash_consumed_press) {
                s1_ui_actions_t act;
                uint8_t was_pot_init = g_s1_ui.master_pot_init;
                s1_ui_process_input(&g_s1_ui, &in, &g_s1_mixer, &s1h_sched, &sys, now, &act);
                if (!was_pot_init && g_s1_ui.master_pot_init) {
                    /* Initial sync to physical MASTER pot hardware position is not an edit */
                    s1_store_sync_clean(&g_s1_store, &g_s1_mixer, &s1h_sched);
                }

                s1_exec_ui_actions(&act, now);
                if (s1_bbs_has_clients()) {
                    g_hw_dirty_mask |= s1_bbs_shadow_diff();
                } else {
                    s1_bbs_shadow_capture(&g_bbs_shadow);
                }
            }

            s1_leds_t leds;
            s1_ui_compute_leds(&g_s1_ui, &g_s1_mixer, now, &leds);
            s1_apply_leds(&leds);

            s1_mixer_meter_tick(&g_s1_mixer);
        }

        /* ~16 Hz BBS hardware-edit flush + live meters + 1 Hz SYS_DIAG */
        if ((uint32_t)(now - last_meters_ms) >= 60u) {
            last_meters_ms = now;
            if (s1_bbs_has_clients()) {
                bool wifi_stream = s1_mini_tcp_is_streaming(&g_s1w.tcp);
                bool ncm_stream  = !s1h_active() && s1_usb_ncm_is_streaming(&g_s1_ncm);

                if (g_hw_dirty_mask) {
                    uint8_t snap[S1_PKT_CH_SNAP_LEN];
                    for (uint8_t b = 0u; b < 10u; b++) {
                        if (!(g_hw_dirty_mask & (1u << b))) continue;
                        size_t slen = s1_bbs_pack_sync_bit(b, snap);
                        if (slen > 0u) {
                            if (g_s1w.tcp.running && !wifi_stream) {
                                (void)s1_mini_tcp_broadcast_bin(&g_s1w.tcp, snap, (uint16_t)slen, now);
                            }
                            if (!s1h_active() && g_s1_ncm.running && usb_ncm_ready() && !ncm_stream) {
                                (void)s1_usb_ncm_broadcast_bin(&g_s1_ncm, snap, (uint16_t)slen, now);
                            }
                            if (!s1h_active() && g_midi_bbs_active && g_midi_sync_mask == 0u) {
                                (void)s1_usb_midi_send_raw(snap, slen);
                            }
                            if (g_ble_bbs_active && s1_ble_is_connected() && g_ble_sync_mask == 0u) {
                                (void)s1_ble_send_raw(snap, slen);
                            }
                        }
                    }
                    g_hw_dirty_mask = 0u;
                    s1_bbs_shadow_capture(&g_bbs_shadow);
                }

                uint8_t mpkt[S1_PKT_METERS_LEN];
                s1_sys_status_t sys;
                s1_fill_sys_status(&sys);
                if (s1_proto_pack_meters(mpkt, ++g_bbs_meter_seq, &g_s1_mixer, &g_s1_ui, &sys) > 0u) {
                    if (g_s1w.tcp.running && !wifi_stream) {
                        (void)s1_mini_tcp_broadcast_bin(&g_s1w.tcp, mpkt, S1_PKT_METERS_LEN, now);
                    }
                    if (!s1h_active() && g_s1_ncm.running && usb_ncm_ready() && !ncm_stream) {
                        (void)s1_usb_ncm_broadcast_bin(&g_s1_ncm, mpkt, S1_PKT_METERS_LEN, now);
                    }
                    if (!s1h_active() && g_midi_bbs_active && g_midi_sync_mask == 0u &&
                        s1_usb_midi_tx_free_pkts() >= 32u) {
                        (void)s1_usb_midi_send_raw(mpkt, S1_PKT_METERS_LEN);
                    }
                    if (g_ble_bbs_active && s1_ble_is_connected() && g_ble_sync_mask == 0u &&
                        (uint32_t)(now - g_last_ble_meters_ms) >= 90u &&
                        s1_ble_tx_queued() <= 24u) {
                        if (s1_ble_send_raw(mpkt, S1_PKT_METERS_LEN)) {
                            g_last_ble_meters_ms = now;
                        }
                    }
                }

                if (g_diag_dirty || (uint32_t)(now - last_diag_ms) >= 1000u) {
                    last_diag_ms = now;
                    g_diag_dirty = 0u;
                    uint8_t dpkt[S1_PKT_DIAG_LEN];
                    if (s1_proto_pack_sys_diag(dpkt, &g_s1_mixer, &s1h_sched, &sys) > 0u) {
                        if (g_s1w.tcp.running && !wifi_stream) {
                            (void)s1_mini_tcp_broadcast_bin(&g_s1w.tcp, dpkt, S1_PKT_DIAG_LEN, now);
                        }
                        if (!s1h_active() && g_s1_ncm.running && usb_ncm_ready() && !ncm_stream) {
                            (void)s1_usb_ncm_broadcast_bin(&g_s1_ncm, dpkt, S1_PKT_DIAG_LEN, now);
                        }
                        if (!s1h_active() && g_midi_bbs_active && g_midi_sync_mask == 0u &&
                            s1_usb_midi_tx_free_pkts() >= 48u) {
                            (void)s1_usb_midi_send_raw(dpkt, S1_PKT_DIAG_LEN);
                        }
                        if (g_ble_bbs_active && s1_ble_is_connected() && g_ble_sync_mask == 0u &&
                            s1_ble_tx_free_slots() >= 64u) {
                            (void)s1_ble_send_raw(dpkt, S1_PKT_DIAG_LEN);
                        }
                    }
                }
            } else {
                g_hw_dirty_mask = 0u;
                g_diag_dirty = 0u;
            }
        }

        /* 4 Hz USB scheduler stats window rollover */
        if ((uint32_t)(now - last_stats_ms) >= 250u) {
            last_stats_ms = now;
            if (s1h_active()) {
                s1_stats_tick(&s1h_sched, now);
            }
        }

        /* ~30 Hz boot splash / ~15 Hz (10 Hz heavy DSP, 4 Hz HTML stream) TFT render */
        bool http_streaming = s1_mini_tcp_is_streaming(&g_s1w.tcp) ||
                              (!s1h_active() && s1_usb_ncm_is_streaming(&g_s1_ncm));
        uint32_t draw_period = splash_active ? 33u :
                               (http_streaming ? 250u : (g_s1_diag.alnk_last_us > 3500u ? 100u : 66u));
        if ((uint32_t)(now - last_draw_ms) >= draw_period) {
            last_draw_ms = now;
            if (splash_active) {
                if (!s1_splash_render(g_fb, (uint32_t)(now - splash_start_ms))) {
                    splash_active = false;
                }
            }
            if (!splash_active) {
                s1_sys_status_t sys;
                s1_fill_sys_status(&sys);
                s1_ui_render(&g_s1_ui, g_fb, &g_s1_mixer, &s1h_sched, &sys, now);
            }
            s1_flush_bands(true, false);
        }
    }
}

void fm1_cstart(void) {
    uint32_t *s, *d;
    fm1_time_init();
    fm1_wdt_arm(0x0D);

    if (g_boot_guard.magic != 0x53554D31u || g_boot_guard.pending > 1u || g_boot_guard.failed > 1u) {
        g_boot_guard.magic = 0x53554D31u;   /* 'SUM1' */
        g_boot_guard.failed = 0;
        g_boot_guard.pending = 0;
    }
    if (g_boot_guard.pending) g_boot_guard.failed++;
    g_boot_guard.pending = 1;
    if (g_boot_guard.failed >= 2u) {
        g_boot_guard.failed = 0;
        g_boot_guard.pending = 0;
        fm1_enter_uboot();
    }

    fm1_irq_init();
    for (d = _bss_start; d < _bss_end; d++) *d = 0;
    for (s = _data_load, d = _data_start; d < _data_end; s++, d++) *d = *s;
    for (s = _rt_load, d = _rt_start; d < _rt_end; s++, d++) *d = *s;

    fm1_guard_enable(FM1_GUARD_STACK | FM1_GUARD_WRITE | FM1_GUARD_BUS | FM1_GUARD_PC);
    s1_main();
    for (;;) ;
}
