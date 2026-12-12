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
#define FELUCCA_NCM              0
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
#define RING_PUBLISH()           __asm__ volatile("" ::: "memory")

/* Allow RAM-staged Wi-Fi OTA to write [0x4000, FL_APP_END) while keeping [0, 0x4000)
 * (SPL / UBOOT boot head) permanently write-protected. */
#define FM1_FLASH_WRITE_REGIONS(X) \
    X(0x00004000u, FL_APP_END) \
    X(FL_DATA_LO, FL_DATA_HI) X(FL_GLOB_LO, FL_GLOB_HI) \
    X(FL_AUTO_LO, FL_AUTO_HI) X(FL_XDATA0_LO, FL_XDATA0_HI) \
    X(FL_XDATA1_LO, FL_XDATA1_HI) X(FL_OTA_LO, FL_OTA_HI)

static void s1_midi_rx_pkt(uint32_t pkt) { (void)pkt; }
#define FELUCCA_MIDI_IN_RAW s1_midi_rx_pkt

static volatile uint32_t fm1_ms;
static uint32_t g_flash_jedec;

#include "fm1_time.h"
#include "fm1_sys.h"
#include "fm1_irq.h"
#include "fm1_guard.h"
#include "fm1_timer.h"
#include "fm1_input.h"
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

#include "../../mix/s1_mixer.h"
#include "../../store/s1_store.h"
#include "../../ui/s1_text.h"
#include "../../ui/s1_splash.h"
#include "../../ui/s1_ui.h"
#include "../../debug/s1_diag.h"
#include "../../debug/s1_rpc.h"

s1_mixer_t       g_s1_mixer;
static s1_ui_t   g_s1_ui;
static s1_diag_t g_s1_diag;
static s1_rpc_t  g_s1_rpc;
static s1_store_t g_s1_store;
static uint8_t   g_ota_ram_buf[S1_OTA_MAX_SLOTS * S1_OTA_SECTOR_SIZE] __attribute__((aligned(4)));
static int32_t   g_alnk_buf[2u * S1_AUDIO_HALF_WORDS] __attribute__((aligned(16)));

static void s1_on_usb_ch_added(uint8_t ch, uint64_t dev_id);
static void s1_on_usb_ch_removing(uint8_t ch, uint64_t dev_id);
static void s1_on_usb_ch_removed(void);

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
static uint16_t g_fb[S1_FB_W * S1_FB_H] __attribute__((aligned(4)));

static s1_deferred_act_t g_defer_act;
static uint32_t          g_defer_at_ms;
static uint32_t          g_quiet_arm_ms;

/* Battery EMA + Master pot ADC cache */
static int32_t  g_batt_ema_x16;
static uint8_t  g_batt_pct = 85u;
static uint32_t g_last_batt_ms;
static int32_t  g_cached_pot = 800; /* ~200/255 (~0 dB) until first ADC read */
static uint8_t  g_pot_valid;

#include "s1_wifi_fm1.h"

/* ---------------- RAM-resident Wi-Fi OTA commit (zero XIP fetches) ---------------- */
static RAMFN void s1_ota_commit_ram(const uint8_t *buf, const uint32_t *offs, uint32_t num_slots) {
    uint32_t took = 0u;
    __asm__ volatile("cli");
    for (uint32_t i = 0; i < num_slots; i++) {
        uint32_t off = offs[i];
        if (off < 0x00004000u || off >= FL_APP_END || (off & 0xFFFu)) continue;
        fm1_wdt_feed_inl();
        (void)fl_erase4k_ram(off, &took);
        fm1_wdt_feed_inl();
        const uint8_t *src = buf + i * 4096u;
        for (uint32_t pg = 0; pg < 4096u; pg += 256u) {
            (void)fl_prog_ram(off + pg, src + pg, 256u, &took);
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

/* TIMER5 10 kHz ISR (prio 4, preempts ALNK0; lock-free SPSC producer for USB audio) */
void fm1_timer5_irq(void) {
    static uint32_t sub, last, acc;
    static uint8_t  init;
    uint32_t t = fm1_ticks();
    fm1_timer5_ack();
    fm1_input_tick();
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
        s1h_isr_poll();                 /* every tick (~100 us): multi-device ISO scheduler */
    } else if (++sub >= 5u) {
        sub = 0u;
        usb_poll();                     /* Device mode: MIDI + M-UPGRADE OTA */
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
}

static void s1_on_usb_ch_removed(void) {
    s1_store_sync_clean(&g_s1_store, &g_s1_mixer, &s1h_sched);
}

static int s1_commit_store(uint32_t now_ms) {
    if (!g_flash_ok) return -1;
    s1_store_capture_all(&g_s1_store, &g_s1_mixer, &s1h_sched);
    int rc = s1_store_save(&g_s1_store);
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
            if (poll_wifi) s1_wifi_poll();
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
    s1_fill(g_fb, 0, 0, S1_FB_W, S1_FB_H, s1_rgb(128, 0, 0));
    s1_text(g_fb, 12, 10, "SUM-1 FAULT", 0xFFFFu, 2);
    if (c) {
        snprintf(line, sizeof(line), "VEC %u", (unsigned)c->vec);         s1_text(g_fb, 12, 50, line, 0xFFFFu, 1);
        snprintf(line, sizeof(line), "PC  %08x", (unsigned)c->pc);        s1_text(g_fb, 12, 62, line, 0xFFFFu, 1);
        snprintf(line, sizeof(line), "UP  %u MS", (unsigned)c->uptime_ms); s1_text(g_fb, 12, 74, line, 0xFFFFu, 1);
    }
    s1_text(g_fb, 12, 210, "REBOOTING...", 0xFFFFu, 1);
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
    sys->hub_found    = s1h.hub_found;
    sys->hub_ports    = s1h.hub_ports;
    sys->probed       = s1h.probed;
    sys->usb_run      = s1h.run;
    sys->midi_clk_on  = s1h.midi_clk_on;
    sys->midi_out_cnt = s1h_midi_active_count();
    sys->usb_err      = s1h.last_err;

    sys->wifi_mode    = s1_wifi_get_mode();
    sys->wifi_link    = s1_wifi_get_link();
    sys->wifi_clients = s1_wifi_client_count();
    sys->wifi_rssi    = g_s1w.rssi;
    sys->wifi_ip_str  = s1_wifi_status_str();
    sys->wifi_err_str = s1_wifi_status_str();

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
        s1w_radio_gate_off();
        s1h_detach();
        fm1_usb_off();
        fm1_reboot();
    } else if (act == S1_ACT_UBOOT) {
        s1w_radio_gate_off();
        s1h_detach();
        fm1_usb_off();
        g_boot_guard.pending = 0;
        g_boot_guard.failed = 0;
        fm1_enter_uboot();
    } else if (act == S1_ACT_OTA_COMMIT) {
        s1_fill(g_fb, 0, 0, S1_FB_W, S1_FB_H, s1_rgb(8, 24, 32));
        s1_text(g_fb, 12, 80, "WIFI OTA FLASHING", s1_rgb(40, 220, 175), 2);
        s1_text(g_fb, 12, 114, "DO NOT POWER OFF...", 0xFFFFu, 1);
        s1_flush_bands(false, true);
        s1w_radio_gate_off();
        s1h_detach();
        fm1_usb_off();
        fm1_cpu1_stop();
        g_boot_guard.pending = 0;
        g_boot_guard.failed = 0;
        FL_FAR(s1_ota_commit_ram)(g_ota_ram_buf, g_s1_rpc.ota.slot_off, g_s1_rpc.ota.num_slots);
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

    /* Start ALNK0 CS4344 44.1 kHz DAC DMA (prio 3) + TIMER5 10 kHz USB/Input ISR (prio 4)
     * BEFORE locking the top-of-RAM vector table. */
    (void)fm1_audio_init_checked(g_alnk_buf,
                                 (uint32_t)(sizeof(g_alnk_buf) / sizeof(g_alnk_buf[0])),
                                 S1_AUDIO_HALF_WORDS, FM1_AUDIO_RATE, isr_alnk0, 3);
    fm1_timer5_start(isr_timer5, 4);
    fm1_guard_lock_top();
    fm1_irq_enable_all();

    static const s1_rpc_ops_t k_rpc_ops = {
        .now_ms      = rpc_now_ms,
        .set_mode    = rpc_set_mode,
        .rescan      = rpc_rescan,
        .set_host    = rpc_set_host,
        .reset_stats = rpc_reset_stats,
        .start_cap   = rpc_start_cap,
        .flash_read  = rpc_flash_read,
        .get_hw      = rpc_get_hw,
        .defer_act   = rpc_defer_act,
    };
    s1_rpc_init(&g_s1_rpc, &s1h_sched, &g_s1_diag,
                g_ota_ram_buf, S1_OTA_MAX_SLOTS, &k_rpc_ops, NULL);
    s1_wifi_init(&g_s1_rpc);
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
    s1h.role        = S1_USB_ROLE_AUTO;
    s1h.midi_clk_on = 1u;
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

    uint32_t last_ctrl_ms  = 0u;
    uint32_t last_draw_ms  = splash_active ? splash_draw_ms : (fm1_ms - 66u);
    uint32_t last_stats_ms = 0u;

    for (;;) {
        uint32_t now = fm1_ms;
        fm1_wdt_feed();
        s1h_task(now);

        if (!s1h_active()) {
            usb_retry(now);
            mi_r = mi_w;
            midi_in_overflow = 0u;
            while (s1_ota_service()) fm1_wdt_feed();
            if (usb.uboot_req) {
                usb_detach();
                fm1_delay_ms(30);
                fm1_enter_uboot();
            }
            if (usb.ota_req) {
                usb.ota_req = 0;
                if (g_flash_ok) ota_session();
            }
        }

        if (!g_boots_ok && now > 2000u) {
            g_boots_ok = 1u;
            g_boot_guard.pending = 0;
            g_boot_guard.failed = 0;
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

        /* Cooperative Wi-Fi debug + OTA transport (zero Wi-Fi IRQs) */
        s1_wifi_poll();

        if (g_defer_act != S1_ACT_NONE && (int32_t)(now - g_defer_at_ms) >= 0) {
            s1_run_deferred_action();
        }

        /* 30 Hz control, ADC, meter decay, and matrix LED update */
        if ((uint32_t)(now - last_ctrl_ms) >= 33u) {
            last_ctrl_ms = now;
            s1_update_adc(now);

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

                if (act.set_usb_role)     s1h_set_role(act.new_usb_role);
                if (act.set_poll_mode)    s1h_set_mode(act.new_poll_mode);
                if (act.trigger_rescan)   s1h_rescan();
                if (act.set_wifi_mode)    s1_wifi_set_mode(act.new_wifi_mode);
                if (act.toggle_midi_clk)  s1h.midi_clk_on = s1h.midi_clk_on ? 0u : 1u;
                if (act.midi_transport == 1u)      s1h_midi_queue_rt(0xFAu); /* MIDI Start */
                else if (act.midi_transport == 2u) s1h_midi_queue_rt(0xFCu); /* MIDI Stop */

                if (act.trigger_save) {
                    if (!g_flash_ok) {
                        s1_ui_hud(&g_s1_ui, "NO FLASH!", now);
                    } else if (s1_commit_store(now) != 0) {
                        s1_ui_hud(&g_s1_ui, "SAVE ERR!", now);
                    }
                } else {
                    (void)s1_store_poll_dirty(&g_s1_store, &g_s1_mixer, &s1h_sched);
                }
                g_s1_ui.save_dirty = g_s1_store.dirty;
            }

            s1_leds_t leds;
            s1_ui_compute_leds(&g_s1_ui, &g_s1_mixer, now, &leds);
            s1_apply_leds(&leds);

            s1_mixer_meter_tick(&g_s1_mixer);
        }

        /* 4 Hz USB scheduler stats window rollover */
        if ((uint32_t)(now - last_stats_ms) >= 250u) {
            last_stats_ms = now;
            if (s1h_active()) {
                s1_stats_tick(&s1h_sched, now);
            }
        }

        /* ~30 Hz boot splash / ~15 Hz (10 Hz under heavy DSP) TFT render & dirty-band flush */
        uint32_t draw_period = splash_active ? 33u : (g_s1_diag.alnk_last_us > 3500u ? 100u : 66u);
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
