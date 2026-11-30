/* SPDX-License-Identifier: MPL-2.0
 * SUM-1 bare-metal M-VAVE FM-1 target: multi-input USB Host spike.
 *
 * Phase 0 goal: prove the FM-1 can enumerate several UAC1 audio devices behind
 * a self-powered USB hub and pull gapless ISO audio from all of them at once.
 * The TFT shows per-channel packets/s, delivered-audio %, errors, and L/R peak
 * meters for each poll strategy (ISO vs bulk-emulated IN).
 *
 * Safety: boots in USB Device mode first (M-UPGRADE OTA over USB-MIDI stays
 * available). If a PC configures the FM-1 within 1.5 s it stays in Device/flash
 * mode; otherwise it switches to Host. HOME toggles Host <-> Device at any time,
 * and the 2-failed-boot guard drops to UBOOT rescue, as in VizardFM.
 *
 * Board bring-up and OTA hooks follow VizardFM's src/platform/fm1/vizard_fm1.c.
 */
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdarg.h>
#include <stdio.h>

/* ---- felucca-bsp compile-time configuration ---- */
#define HALF_FRAMES              256u
#define FELUCCA_USB_MANUFACTURER "SUM-1"
#define FELUCCA_USB_PRODUCT      "SUM-1 FM-1"
#ifndef FELUCCA_ID
#define FELUCCA_ID               "FM-1_5891"   /* same identity as stock/VizardFM so any FM-1 flasher works */
#endif
#define FELUCCA_OTA              1
#define FELUCCA_SX_IN            2048u
#define SXQ                      128u
#define FELUCCA_CDC              0
#define FELUCCA_NCM              0
#define FELUCCA_UAC              0
#define FELUCCA_UAC_OUT          0
#define FELUCCA_USB_HOST         0
#define RING_PUBLISH()           __asm__ volatile("" ::: "memory")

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
#include "fm1_lcd.h"
#include "fm1_audio.h"
#include "fm1_flash.h"
#include "fm1_clock.h"
#include "libc.c"
#include "usb.c"
#include "ota.c"

#include "s1_usb_host.h"
#include "../../ui/s1_text.h"

#define S1_VERSION "0.1.0-spike"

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
static uint16_t g_fb[S1_FB_W * S1_FB_H];

/* FM-1 physical button IDs (felucca-bsp PANEL_DEFAULT): 3 = SEL, 7 = GLO, 8 = HOME */
#define S1_BTN_SEL  (1u << 3)
#define S1_BTN_GLO  (1u << 7)
#define S1_BTN_HOME (1u << 8)

/* ---------------- ISRs ---------------- */
void fm1_alnk0_irq(void) { /* audio DMA unused in the spike */ }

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
        acc += t - last;
        last = t;
        while (acc >= 1000u * FM1_TICKS_PER_US) {
            acc -= 1000u * FM1_TICKS_PER_US;
            fm1_ms++;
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

/* ---------------- M-UPGRADE OTA hooks (keeps the FM-1 reflashable) ---------------- */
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

/* ---------------- Display ---------------- */
static void s1_flush(void) {
    for (uint16_t row = 0; row < S1_FB_H; row = (uint16_t)(row + 60u)) {
        fm1_lcd_blit(0, row, S1_FB_W, 60u, g_fb + (size_t)row * S1_FB_W, (uint32_t)S1_FB_W * 60u);
    }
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
        snprintf(line, sizeof(line), "VEC %u", (unsigned)c->vec);       s1_text(g_fb, 12, 50, line, 0xFFFFu, 1);
        snprintf(line, sizeof(line), "PC  %u", (unsigned)c->pc);        s1_text(g_fb, 12, 62, line, 0xFFFFu, 1);
        snprintf(line, sizeof(line), "UP  %u MS", (unsigned)c->uptime_ms); s1_text(g_fb, 12, 74, line, 0xFFFFu, 1);
    }
    s1_text(g_fb, 12, 210, "REBOOTING...", 0xFFFFu, 1);
    s1_flush();
    for (uint32_t i = 0; i < 30u; i++) {
        fm1_wdt_feed();
        fm1_delay_ms(100);
    }
    fm1_reboot();
}
static void fm1_fault(const fm1_crash_t *c) { s1_fault(c); }

static void fmt_rate(char *out, size_t cap, uint32_t hz) {
    snprintf(out, cap, "%u.%uK", (unsigned)(hz / 1000u), (unsigned)((hz % 1000u) / 100u));
}

static void s1_draw_device_screen(void) {
    uint16_t bg = s1_rgb(10, 14, 20), fg = 0xFFFFu, acc = s1_rgb(255, 184, 77), dim = s1_rgb(120, 140, 150);
    s1_fill(g_fb, 0, 0, S1_FB_W, S1_FB_H, bg);
    s1_text(g_fb, 12, 14, "SUM-1", acc, 4);
    s1_text(g_fb, 12, 54, "FM-1 USB MIXER  " S1_VERSION, dim, 1);
    s1_text(g_fb, 12, 80, "USB DEVICE / FLASH MODE", fg, 1);
    s1_text(g_fb, 12, 96, usb.config ? "PC CONNECTED" : "WAITING FOR PC...", usb.config ? s1_rgb(40, 220, 175) : dim, 1);
    s1_text(g_fb, 12, 120, "REFLASH ANY FM-1 FIRMWARE NOW\n(VIZARDFM.COM, FM1_INSTALL.PY)", dim, 1);
    s1_text(g_fb, 12, 214, "HOME: START USB HOST MODE", acc, 1);
}

static void s1_draw_host_screen(void) {
    uint16_t bg = s1_rgb(8, 12, 16), fg = s1_rgb(235, 248, 244), acc = s1_rgb(40, 220, 175);
    uint16_t amber = s1_rgb(255, 184, 77), dim = s1_rgb(120, 140, 150), red = s1_rgb(240, 70, 60);
    char line[48];
    s1_sched_t *s = &s1h_sched;

    s1_fill(g_fb, 0, 0, S1_FB_W, S1_FB_H, bg);
    s1_text(g_fb, 6, 4, "SUM-1 HOST SPIKE", amber, 2);
    snprintf(line, sizeof(line), "POLL: %s  HUB: %uP  CH: %u", s1_poll_mode_name(s->mode),
             (unsigned)(s1h.hub_found ? s1h.hub_ports : 0u), (unsigned)s->n);
    s1_text(g_fb, 6, 26, line, fg, 1);
    if (!s1h.run) {
        snprintf(line, sizeof(line), "STATUS: %s", s1h.tried ? s1h.last_err : (fm1_usb_line() ? "ENUMERATING..." : "WAITING HUB/DEV"));
    } else {
        snprintf(line, sizeof(line), "STATUS: STREAMING  (%u PROBED, %u SKIPPED)", (unsigned)s1h.probed, (unsigned)s1h.rejected);
    }
    s1_text(g_fb, 6, 38, line, s1h.run ? acc : amber, 1);
    snprintf(line, sizeof(line), "BUS LOAD %u%%   TXN/S %u", (unsigned)s1_bus_load_pct(s), (unsigned)s->txns_per_s);
    s1_text(g_fb, 6, 50, line, dim, 1);

    for (uint8_t i = 0; i < S1_MAX_CH; i++) {
        int y = 64 + (int)i * 36;
        if (i >= s->n) {
            snprintf(line, sizeof(line), "CH%u  ---", (unsigned)(i + 1u));
            s1_text(g_fb, 6, y, line, dim, 1);
            continue;
        }
        const s1_ch_cfg_t *c = &s->cfg[i];
        const s1_ch_stats_t *st = &s->st[i];
        char rate[12];
        fmt_rate(rate, sizeof(rate), c->rate);
        uint32_t dp = s1_delivery_pct(s, i);
        snprintf(line, sizeof(line), "CH%u P%u A%u %s %uX%u  %u%%", (unsigned)(i + 1u), (unsigned)c->hub_port,
                 (unsigned)c->addr, rate, (unsigned)c->channels, (unsigned)(c->subframe * 8u), (unsigned)dp);
        s1_text(g_fb, 6, y, line, (dp >= 98u) ? acc : ((dp >= 50u) ? amber : red), 1);
        snprintf(line, sizeof(line), "PKT/S %u  ERR/S %u  TO %u", (unsigned)st->pkts_per_s,
                 (unsigned)st->errs_per_s, (unsigned)st->timeouts);
        s1_text(g_fb, 6, y + 10, line, fg, 1);
        s1_bar(g_fb, 6, y + 21, 228, 4, st->peak_l, acc, s1_rgb(30, 40, 46));
        s1_bar(g_fb, 6, y + 27, 228, 4, st->peak_r, acc, s1_rgb(30, 40, 46));
    }
    s1_text(g_fb, 6, 214, "SEL:POLL MODE GLO:RESCAN HOME:PC", amber, 1);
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
    fm1_lcd_fill_rect(0, 0, 240, 240, 0x0882u);
    fm1_lcd_backlight(1);
    g_display_ready = true;
    fm1_input_init();
    usb_start();

    fm1_timer5_start(isr_timer5, 4);
    fm1_guard_lock_top();
    fm1_irq_enable_all();

    s1_sched_init(&s1h_sched, S1_POLL_BULK_EMU);
    snprintf(s1h.last_err, sizeof(s1h.last_err), "-");

    /* Give a PC up to 1.5 s to configure us; otherwise become the USB Host */
    uint32_t t0 = fm1_ms;
    while ((uint32_t)(fm1_ms - t0) < 1500u) {
        fm1_wdt_feed();
        usb_retry(fm1_ms);
        while (s1_ota_service()) {}
        if (usb.config != 0u) break;
        fm1_delay_ms(5);
    }
    if (usb.config == 0u) s1h_switch(1);

    uint32_t last_ui = 0u, last_btn = 0u;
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

        uint32_t btn = fm1_in.buttons;
        uint32_t pressed = btn & ~last_btn;
        last_btn = btn;
        if (pressed & S1_BTN_HOME) s1h_switch(s1h_active() ? 0u : 1u);
        if (s1h_active()) {
            if (pressed & S1_BTN_SEL) {
                s1h_set_mode((s1h_sched.mode == S1_POLL_ISO) ? S1_POLL_BULK_EMU : S1_POLL_ISO);
            }
            if (pressed & S1_BTN_GLO) s1h_rescan();
        }

        if ((uint32_t)(now - last_ui) >= 250u) {
            last_ui = now;
            if (s1h_active()) {
                s1_stats_tick(&s1h_sched, now);
                s1_draw_host_screen();
            } else {
                s1_draw_device_screen();
            }
            s1_flush();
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
