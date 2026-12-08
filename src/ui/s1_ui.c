/* SPDX-License-Identifier: MPL-2.0 */
#include "s1_ui.h"
#include "s1_text.h"
#include <stdio.h>
#include <string.h>

const uint8_t s1_ch_black_keys[S1_MAX_CH] = { 1u, 3u, 5u, 8u };
const uint8_t s1_fx_white_keys[S1_FX_COUNT] = { 0u, 2u, 4u, 6u, 7u, 9u, 11u, 12u, 14u };

static inline int clamp_i(int v, int lo, int hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

static void fmt_pan(int8_t pan, char *out, size_t cap) {
    if (pan == 0) {
        snprintf(out, cap, "C");
    } else if (pan < 0) {
        int pct = ((int)(-pan) * 100 + 32) / 64;
        snprintf(out, cap, "L%d", pct);
    } else {
        int pct = ((int)pan * 100 + 32) / 64;
        snprintf(out, cap, "R%d", pct);
    }
}

static void fmt_filter(int8_t flt, char *out, size_t cap) {
    if (flt == 0) {
        snprintf(out, cap, "OFF");
    } else if (flt < 0) {
        int pct = ((int)(-flt) * 100 + 32) / 64;
        snprintf(out, cap, "LPF %d%%", pct);
    } else {
        int pct = ((int)flt * 100 + 32) / 64;
        snprintf(out, cap, "HPF %d%%", pct);
    }
}

static void fmt_fx_summary(uint16_t mask, char *out, size_t cap) {
    if (mask == 0u) {
        snprintf(out, cap, "CLEAN");
        return;
    }
    int count = 0;
    int first = -1;
    for (int i = 0; i < S1_FX_COUNT; i++) {
        if (mask & S1_FX_BIT(i)) {
            if (first < 0) first = i;
            count++;
        }
    }
    if (count == 1) {
        snprintf(out, cap, "%s", s1_fx_name((uint8_t)first));
    } else {
        snprintf(out, cap, "%s+%d", s1_fx_name((uint8_t)first), count - 1);
    }
}

void s1_ui_init(s1_ui_t *ui) {
    if (!ui) return;
    memset(ui, 0, sizeof(*ui));
    ui->screen  = S1_SCR_MIXER;
    ui->held_ch = -1;
}

void s1_ui_hud(s1_ui_t *ui, const char *msg, uint32_t now_ms) {
    if (!ui || !msg) return;
    snprintf(ui->hud_msg, sizeof(ui->hud_msg), "%s", msg);
    ui->hud_until_ms = now_ms + 1500u;
}

static void adjust_level(s1_ui_t *ui, s1_mixer_t *mix, uint8_t ch, int delta, uint32_t now_ms) {
    if (delta == 0 || ch >= S1_MAX_CH) return;
    int v = clamp_i((int)mix->ch[ch].level + delta * 8, 0, 255);
    mix->ch[ch].level = (uint8_t)v;
    char msg[40];
    snprintf(msg, sizeof(msg), "CH%u LEVEL: %u%%", (unsigned)(ch + 1u), (unsigned)((v * 100 + 100) / 200));
    s1_ui_hud(ui, msg, now_ms);
}

static void glo_activate_item(s1_ui_t *ui, s1_mixer_t *mix, const s1_sched_t *sched,
                              const s1_sys_status_t *sys, int dir, uint32_t now_ms,
                              s1_ui_actions_t *act) {
    switch (ui->glo_sel) {
    case S1_GLO_USB_ROLE: {
        int cur = (int)sys->usb_role;
        int nxt = (cur + (dir >= 0 ? 1 : 2)) % 3;
        act->set_usb_role = 1u;
        act->new_usb_role = (s1_usb_role_t)nxt;
        const char *rn = (nxt == S1_USB_ROLE_AUTO) ? "AUTO (HOST)" :
                         (nxt == S1_USB_ROLE_HOST) ? "HOST ONLY" : "DEVICE (PC)";
        char msg[40];
        snprintf(msg, sizeof(msg), "USB ROLE: %s", rn);
        s1_ui_hud(ui, msg, now_ms);
        break;
    }
    case S1_GLO_USB_POLL: {
        s1_poll_mode_t nxt = (sched->mode == S1_POLL_BULK_EMU) ? S1_POLL_ISO : S1_POLL_BULK_EMU;
        act->set_poll_mode = 1u;
        act->new_poll_mode = nxt;
        s1_ui_hud(ui, nxt == S1_POLL_BULK_EMU ? "USB POLL: BULK-EMU" : "USB POLL: ISO", now_ms);
        break;
    }
    case S1_GLO_USB_RESCAN:
        act->trigger_rescan = 1u;
        s1_ui_hud(ui, "USB BUS RESCAN...", now_ms);
        break;
    case S1_GLO_WIFI: {
        int cur = (int)sys->wifi_mode;
        int nxt = (cur + (dir >= 0 ? 1 : 2)) % 3;
        act->set_wifi_mode = 1u;
        act->new_wifi_mode = (s1_wifi_mode_t)nxt;
        const char *wn = (nxt == S1_WIFI_OFF) ? "OFF" :
                         (nxt == S1_WIFI_SOFTAP) ? "SOFTAP" : "STA";
        char msg[40];
        snprintf(msg, sizeof(msg), "WIFI: %s", wn);
        s1_ui_hud(ui, msg, now_ms);
        break;
    }
    case S1_GLO_DAC_OUT:
        mix->dac_enabled = mix->dac_enabled ? 0u : 1u;
        s1_ui_hud(ui, mix->dac_enabled ? "DAC OUT: ON 3.5MM" : "DAC OUT: MUTED", now_ms);
        break;
    case S1_GLO_FX_MODE:
        ui->fx_latch = ui->fx_latch ? 0u : 1u;
        s1_ui_hud(ui, ui->fx_latch ? "FX MODE: LATCH" : "FX MODE: MOMENTARY", now_ms);
        break;
    default:
        break;
    }
}

void s1_ui_process_input(s1_ui_t *ui,
                         const s1_input_t *in,
                         s1_mixer_t *mix,
                         const s1_sched_t *sched,
                         const s1_sys_status_t *sys,
                         uint32_t now_ms,
                         s1_ui_actions_t *act) {
    if (!ui || !in || !mix || !sched || !sys || !act) return;
    memset(act, 0, sizeof(*act));

    uint16_t pressed = (uint16_t)(in->buttons & ~ui->prev_buttons);
    uint32_t k_down  = in->keys & 0x07FFFFFFu;
    uint32_t k_press = k_down & ~ui->prev_keys;
    ui->prev_buttons = in->buttons;
    ui->prev_keys    = k_down;

    /* Physical Master Volume potentiometer (always active across screens) */
    if (in->master_pot_valid) {
        if (!ui->master_pot_init) {
            ui->master_pot_init = 1u;
            ui->last_master_pot = in->master_pot;
            mix->master_vol     = in->master_pot;
        } else {
            int diff = (int)in->master_pot - (int)ui->last_master_pot;
            if (diff >= 3 || diff <= -3) {
                ui->last_master_pot = in->master_pot;
                mix->master_vol     = in->master_pot;
                if (ui->screen != S1_SCR_GLO) {
                    char msg[40];
                    snprintf(msg, sizeof(msg), "MASTER VOL: %u%%",
                             (unsigned)(((int)in->master_pot * 100 + 127) / 255));
                    s1_ui_hud(ui, msg, now_ms);
                }
            }
        }
    }

    /* Screen navigation buttons (minimal menu diving) */
    if (pressed & (1u << S1_BTN_HOME)) {
        ui->screen = S1_SCR_MIXER;
    } else if (pressed & (1u << S1_BTN_GLO)) {
        ui->screen = (ui->screen == S1_SCR_GLO) ? S1_SCR_MIXER : S1_SCR_GLO;
    }

    /* Detect currently held input black key (CH1..CH4 -> -1 if none held) */
    int8_t held = -1;
    for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
        if (k_down & (1u << s1_ch_black_keys[ch])) {
            held = (int8_t)ch;
            break;
        }
    }
    ui->held_ch = held;

    /* White-key FX handling works even on Tech/Mixer screens for live performance */
    uint16_t white_held = 0u;
    uint16_t white_edge = 0u;
    for (uint8_t fx = 0; fx < S1_FX_COUNT; fx++) {
        uint32_t bit = 1u << s1_fx_white_keys[fx];
        if (k_down  & bit) white_held |= (uint16_t)S1_FX_BIT(fx);
        if (k_press & bit) white_edge |= (uint16_t)S1_FX_BIT(fx);
    }

    if (pressed & (1u << S1_BTN_FX)) {
        ui->fx_latch = ui->fx_latch ? 0u : 1u;
        s1_ui_hud(ui, ui->fx_latch ? "FX MODE: LATCH" : "FX MODE: MOMENTARY", now_ms);
    }

    /* Clear all momentary masks first so releasing a Black Key never strands an FX */
    mix->master_fx_momentary = 0u;
    for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
        mix->ch[ch].fx_momentary = 0u;
    }

    if (!ui->fx_latch) {
        if (held >= 0) {
            mix->ch[held].fx_momentary = white_held;
        } else {
            mix->master_fx_momentary = white_held;
        }
        if (white_edge != 0u) {
            for (uint8_t fx = 0; fx < S1_FX_COUNT; fx++) {
                if (white_edge & S1_FX_BIT(fx)) {
                    char msg[40];
                    if (held >= 0) {
                        snprintf(msg, sizeof(msg), "CH%d FX: %s", (int)held + 1, s1_fx_name(fx));
                    } else {
                        snprintf(msg, sizeof(msg), "MASTER FX: %s", s1_fx_name(fx));
                    }
                    s1_ui_hud(ui, msg, now_ms);
                    break;
                }
            }
        }
    } else if (white_edge != 0u) {
        volatile uint16_t *dst = (held >= 0) ? &mix->ch[held].fx_latched : &mix->master_fx_latched;
        *dst ^= white_edge;
        for (uint8_t fx = 0; fx < S1_FX_COUNT; fx++) {
            if (white_edge & S1_FX_BIT(fx)) {
                bool on = ((*dst) & S1_FX_BIT(fx)) != 0u;
                char msg[40];
                if (held >= 0) {
                    snprintf(msg, sizeof(msg), "CH%d FX: %c%s", (int)held + 1, on ? '+' : '-', s1_fx_name(fx));
                } else {
                    snprintf(msg, sizeof(msg), "MASTER FX: %c%s", on ? '+' : '-', s1_fx_name(fx));
                }
                s1_ui_hud(ui, msg, now_ms);
                break;
            }
        }
    }

    /* ---- GLO Settings Screen Navigation (matches VizardFM: PRE/K1:NAV, SEL/OCT:SET) ---- */
    if (ui->screen == S1_SCR_GLO) {
        int nav = (int)in->enc[S1_ENC_PRESETS] + (int)in->enc[S1_ENC_K1];
        if (nav != 0) {
            int sel = ((int)ui->glo_sel + nav) % S1_GLO_COUNT;
            if (sel < 0) sel += S1_GLO_COUNT;
            ui->glo_sel = (uint8_t)sel;
        }
        int set_dir = 0;
        if (pressed & (1u << S1_BTN_SEL))   set_dir = +1;
        if (pressed & (1u << S1_BTN_OCT_P)) set_dir = +1;
        if (pressed & (1u << S1_BTN_OCT_M)) set_dir = -1;
        if (in->enc[S1_ENC_SELECT] != 0)    set_dir = (in->enc[S1_ENC_SELECT] > 0) ? +1 : -1;
        if (in->enc[S1_ENC_K2] != 0)        set_dir = (in->enc[S1_ENC_K2] > 0) ? +1 : -1;
        if (set_dir != 0) {
            glo_activate_item(ui, mix, sched, sys, set_dir, now_ms, act);
        }
        return;
    }

    /* ---- Mixer & USB Tech Screen Controls ---- */
    if ((pressed & (1u << S1_BTN_OCT_M)) || (pressed & (1u << S1_BTN_OCT_P))) {
        ui->screen = (ui->screen == S1_SCR_MIXER) ? S1_SCR_USB_TECH : S1_SCR_MIXER;
    }

    /* PLAY = Mute (held channel or Master); SEL = Solo (held channel) or clear solos; REC = Reset */
    if (pressed & (1u << S1_BTN_PLAY)) {
        if (held >= 0) {
            mix->ch[held].mute = mix->ch[held].mute ? 0u : 1u;
            char msg[40];
            snprintf(msg, sizeof(msg), "CH%d %s", (int)held + 1, mix->ch[held].mute ? "MUTED" : "UNMUTED");
            s1_ui_hud(ui, msg, now_ms);
        } else {
            mix->master_mute = mix->master_mute ? 0u : 1u;
            s1_ui_hud(ui, mix->master_mute ? "MASTER MUTED" : "MASTER ON", now_ms);
        }
    }
    if (pressed & (1u << S1_BTN_SEL)) {
        if (held >= 0) {
            mix->ch[held].solo = mix->ch[held].solo ? 0u : 1u;
            char msg[40];
            snprintf(msg, sizeof(msg), "CH%d %s", (int)held + 1, mix->ch[held].solo ? "SOLO ON" : "SOLO OFF");
            s1_ui_hud(ui, msg, now_ms);
        } else {
            /* Clear any active solos across all channels */
            bool had = false;
            for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
                if (mix->ch[ch].solo) { mix->ch[ch].solo = 0u; had = true; }
            }
            if (had) s1_ui_hud(ui, "ALL SOLOS CLEARED", now_ms);
        }
    }
    if (pressed & (1u << S1_BTN_REC)) {
        if (held >= 0) {
            s1_mixer_reset_channel(mix, (uint8_t)held);
            char msg[40];
            snprintf(msg, sizeof(msg), "CH%d RESET", (int)held + 1);
            s1_ui_hud(ui, msg, now_ms);
        } else {
            mix->master_filter       = 0;
            mix->master_drive        = 0u;
            mix->master_pan          = 0;
            mix->master_fx_latched   = 0u;
            mix->master_fx_momentary = 0u;
            s1_ui_hud(ui, "MASTER FX RESET", now_ms);
        }
    }

    /* Encoders: scope-aware!
     * - Holding Black Key N (0..3): K1=Level, K2=Pan, K3=DJ Filter, K4=Drive for CH N only
     * - Default (Master scope): K1..K4 = direct CH1..CH4 levels; PRESETS=Master Filter,
     *   ALGORITHM=Master Drive, SELECT=Master Balance/Pan */
    if (held >= 0) {
        s1_mix_ch_t *c = &mix->ch[held];
        if (in->enc[S1_ENC_K1] != 0) {
            adjust_level(ui, mix, (uint8_t)held, in->enc[S1_ENC_K1], now_ms);
        }
        if (in->enc[S1_ENC_K2] != 0) {
            c->pan = (int8_t)clamp_i((int)c->pan + (int)in->enc[S1_ENC_K2] * 4, -64, 64);
            char pbuf[12], msg[40];
            fmt_pan(c->pan, pbuf, sizeof(pbuf));
            snprintf(msg, sizeof(msg), "CH%d PAN: %s", (int)held + 1, pbuf);
            s1_ui_hud(ui, msg, now_ms);
        }
        if (in->enc[S1_ENC_K3] != 0) {
            c->filter = (int8_t)clamp_i((int)c->filter + (int)in->enc[S1_ENC_K3] * 4, -64, 64);
            char fbuf[16], msg[40];
            fmt_filter(c->filter, fbuf, sizeof(fbuf));
            snprintf(msg, sizeof(msg), "CH%d FLT: %s", (int)held + 1, fbuf);
            s1_ui_hud(ui, msg, now_ms);
        }
        if (in->enc[S1_ENC_K4] != 0) {
            c->drive = (uint8_t)clamp_i((int)c->drive + (int)in->enc[S1_ENC_K4] * 12, 0, 255);
            char msg[40];
            snprintf(msg, sizeof(msg), "CH%d DRIVE: %u%%", (int)held + 1,
                     (unsigned)(((int)c->drive * 100 + 127) / 255));
            s1_ui_hud(ui, msg, now_ms);
        }
    } else {
        adjust_level(ui, mix, 0u, in->enc[S1_ENC_K1], now_ms);
        adjust_level(ui, mix, 1u, in->enc[S1_ENC_K2], now_ms);
        adjust_level(ui, mix, 2u, in->enc[S1_ENC_K3], now_ms);
        adjust_level(ui, mix, 3u, in->enc[S1_ENC_K4], now_ms);

        if (in->enc[S1_ENC_PRESETS] != 0) {
            mix->master_filter = (int8_t)clamp_i((int)mix->master_filter + (int)in->enc[S1_ENC_PRESETS] * 4, -64, 64);
            char fbuf[16], msg[40];
            fmt_filter(mix->master_filter, fbuf, sizeof(fbuf));
            snprintf(msg, sizeof(msg), "MASTER FLT: %s", fbuf);
            s1_ui_hud(ui, msg, now_ms);
        }
        if (in->enc[S1_ENC_ALGO] != 0) {
            mix->master_drive = (uint8_t)clamp_i((int)mix->master_drive + (int)in->enc[S1_ENC_ALGO] * 12, 0, 255);
            char msg[40];
            snprintf(msg, sizeof(msg), "MASTER DRIVE: %u%%",
                     (unsigned)(((int)mix->master_drive * 100 + 127) / 255));
            s1_ui_hud(ui, msg, now_ms);
        }
        if (in->enc[S1_ENC_SELECT] != 0) {
            mix->master_pan = (int8_t)clamp_i((int)mix->master_pan + (int)in->enc[S1_ENC_SELECT] * 4, -64, 64);
            char pbuf[12], msg[40];
            fmt_pan(mix->master_pan, pbuf, sizeof(pbuf));
            snprintf(msg, sizeof(msg), "MASTER BAL: %s", pbuf);
            s1_ui_hud(ui, msg, now_ms);
        }
    }
}

void s1_ui_compute_leds(const s1_ui_t *ui, const s1_mixer_t *mix, s1_leds_t *leds) {
    if (!ui || !mix || !leds) return;
    memset(leds, 0, sizeof(*leds));

    /* Screen indicator buttons */
    leds->btn[S1_BTN_HOME]  = (ui->screen == S1_SCR_MIXER)    ? 2u : 1u;
    leds->btn[S1_BTN_GLO]   = (ui->screen == S1_SCR_GLO)      ? 2u : 1u;
    leds->btn[S1_BTN_OCT_M] = (ui->screen == S1_SCR_USB_TECH) ? 2u : 1u;
    leds->btn[S1_BTN_OCT_P] = (ui->screen == S1_SCR_USB_TECH) ? 2u : 1u;

    /* FX latch indicator */
    leds->btn[S1_BTN_FX] = ui->fx_latch ? 2u : 1u;

    /* Mute (PLAY: green=active, red=muted) and Solo (SEL) reflect active scope */
    bool scope_muted = (ui->held_ch >= 0)
                           ? (mix->ch[ui->held_ch].mute != 0u)
                           : (mix->master_mute != 0u || !mix->dac_enabled);
    if (scope_muted) {
        leds->btn[S1_BTN_PLAY] = 2u; /* red LED */
        leds->play_green       = 0u;
    } else {
        leds->btn[S1_BTN_PLAY] = 0u;
        leds->play_green       = 2u; /* green LED */
    }

    bool solo_lit = false;
    if (ui->held_ch >= 0) {
        solo_lit = (mix->ch[ui->held_ch].solo != 0u);
    } else {
        for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
            if (mix->ch[ch].solo) solo_lit = true;
        }
    }
    leds->btn[S1_BTN_SEL] = solo_lit ? 2u : 1u;
    leds->btn[S1_BTN_REC] = 1u;

    /* First 4 Black Keys = Inputs CH1..CH4:
     * - unplugged: 0 (no glow)
     * - plugged in: 1 (faint glow)
     * - held/pressed: 2 (full glow) */
    for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
        uint8_t k = s1_ch_black_keys[ch];
        if (ui->held_ch == (int8_t)ch) {
            leds->key[k] = 2u;
        } else if (mix->ch[ch].active) {
            leds->key[k] = 1u;
        } else {
            leds->key[k] = 0u;
        }
    }

    /* First 9 White Keys = Performance FX for current scope (Master or held Black Key) */
    uint16_t active_fx = (ui->held_ch >= 0)
                             ? (uint16_t)(mix->ch[ui->held_ch].fx_latched | mix->ch[ui->held_ch].fx_momentary)
                             : (uint16_t)(mix->master_fx_latched | mix->master_fx_momentary);
    for (uint8_t fx = 0; fx < S1_FX_COUNT; fx++) {
        uint8_t k = s1_fx_white_keys[fx];
        leds->key[k] = (active_fx & S1_FX_BIT(fx)) ? 2u : 1u;
    }
}

/* Shared VizardFM top status bar connectivity icons (USB, Wi-Fi, BLE, Battery, Page dots) */
static void render_top_status_bar(const s1_ui_t *ui, uint16_t *fb, const s1_sched_t *sched,
                                  const s1_sys_status_t *sys, uint32_t now_ms) {
    uint16_t bar_bg    = s1_rgb(12, 24, 28);
    uint16_t bar_line  = s1_rgb(28, 66, 66);
    uint16_t fg        = s1_rgb(235, 248, 244);
    uint16_t col_off   = s1_rgb(72, 86, 94);
    uint16_t col_green = s1_rgb(64, 245, 140);
    uint16_t col_cyan  = s1_rgb(64, 225, 255);
    uint16_t col_blue  = s1_rgb(82, 150, 255);
    uint16_t col_amber = s1_rgb(255, 184, 77);
    uint16_t col_red   = s1_rgb(255, 72, 72);

    s1_fill(fb, 0, 0, S1_FB_W, 22, bar_bg);
    s1_fill(fb, 0, 22, S1_FB_W, 1, bar_line);

    /* Left brand + active target scope pill */
    s1_text(fb, 6, 7, "SUM", fg, 1);
    s1_text(fb, 24, 7, "-1", col_amber, 1);

    if (ui->held_ch >= 0) {
        char pill[8];
        snprintf(pill, sizeof(pill), "CH%d", (int)ui->held_ch + 1);
        s1_fill(fb, 44, 4, 28, 13, col_amber);
        s1_text(fb, 49, 7, pill, s1_rgb(10, 14, 16), 1);
    } else {
        s1_fill(fb, 44, 4, 28, 13, s1_rgb(22, 62, 58));
        s1_text(fb, 49, 7, "MST", col_green, 1);
    }
    if (ui->fx_latch) {
        s1_fill(fb, 76, 4, 24, 13, s1_rgb(62, 44, 14));
        s1_text(fb, 79, 7, "LCH", col_amber, 1);
    }

    /* 1. USB icon (2x: x=112..125, y=4..17) — identical bitmaps to VizardFM */
    if (sys->usb_in_host) {
        static const uint8_t k_usb_host[7] = { 0x08u, 0x1Cu, 0x2Au, 0x08u, 0x1Cu, 0x1Cu, 0x08u };
        uint16_t uc = (sched->n > 0u) ? col_green : col_amber;
        s1_icon_2x(fb, 112, 4, k_usb_host, 7, 7, uc);
    } else {
        static const uint8_t k_usb_dev[7] = { 0x08u, 0x1Cu, 0x08u, 0x2Au, 0x2Au, 0x1Cu, 0x08u };
        uint16_t uc = sys->usb_dev_conn ? col_cyan : col_blue;
        s1_icon_2x(fb, 112, 4, k_usb_dev, 7, 7, uc);
    }

    /* 2. Wi-Fi icon (2x: x=132..145, y=6..15) — identical bitmaps to VizardFM */
    if (sys->wifi_mode == S1_WIFI_SOFTAP) {
        static const uint8_t k_softap[5] = { 0x22u, 0x49u, 0x5Du, 0x49u, 0x22u };
        s1_icon_2x(fb, 132, 6, k_softap, 7, 5, col_amber);
        if (sys->wifi_clients > 0u) {
            s1_fill(fb, 138, 10, 2, 2, s1_rgb(255, 240, 180));
        }
    } else {
        static const uint8_t k_wifi_outer[2] = { 0x3Eu, 0x41u };
        static const uint8_t k_wifi_mid[1]   = { 0x1Cu };
        static const uint8_t k_wifi_dot[1]   = { 0x08u };
        if (sys->wifi_mode == S1_WIFI_OFF || sys->wifi_link == S1_WST_OFF) {
            s1_icon_2x(fb, 132, 6,  k_wifi_outer, 7, 2, col_off);
            s1_icon_2x(fb, 132, 10, k_wifi_mid,   7, 1, col_off);
            s1_icon_2x(fb, 132, 14, k_wifi_dot,   7, 1, col_off);
        } else if (sys->wifi_link == S1_WST_CONNECTED) {
            s1_icon_2x(fb, 132, 6,  k_wifi_outer, 7, 2, col_green);
            s1_icon_2x(fb, 132, 10, k_wifi_mid,   7, 1, col_green);
            s1_icon_2x(fb, 132, 14, k_wifi_dot,   7, 1, col_green);
        } else if (sys->wifi_link == S1_WST_JOINING) {
            uint32_t phase = (now_ms / 250u) % 3u;
            s1_icon_2x(fb, 132, 6,  k_wifi_outer, 7, 2, (phase == 2u) ? col_amber : col_off);
            s1_icon_2x(fb, 132, 10, k_wifi_mid,   7, 1, (phase >= 1u) ? col_amber : col_off);
            s1_icon_2x(fb, 132, 14, k_wifi_dot,   7, 1, col_amber);
        } else {
            s1_icon_2x(fb, 132, 6,  k_wifi_outer, 7, 2, col_red);
            s1_icon_2x(fb, 132, 10, k_wifi_mid,   7, 1, col_red);
            s1_icon_2x(fb, 132, 14, k_wifi_dot,   7, 1, col_red);
            s1_fill(fb, 144, 4,  2, 8, s1_rgb(255, 220, 120));
            s1_fill(fb, 144, 14, 2, 2, s1_rgb(255, 220, 120));
        }
    }

    /* 3. Bluetooth icon (2x: x=153..162, y=4..17) — dim placeholder matching VizardFM bar */
    {
        static const uint8_t k_bt[7] = { 0x04u, 0x06u, 0x15u, 0x0Eu, 0x15u, 0x06u, 0x04u };
        s1_icon_2x(fb, 153, 4, k_bt, 5, 7, col_off);
    }

    /* 4. Battery indicator (x=172..191, y=5..16) — identical geometry to VizardFM */
    {
        uint8_t pct = (sys->battery_pct > 100u) ? 100u : sys->battery_pct;
        bool on_usb = (sys->usb_vbus != 0u);
        bool low_crit = (!on_usb && pct < 15u);
        uint16_t frame_col = on_usb   ? s1_rgb(135, 225, 250) :
                             low_crit ? col_red : s1_rgb(185, 205, 212);
        uint16_t fill_col  = (pct >= 50u) ? col_green : (pct >= 20u) ? col_amber : col_red;

        s1_rect(fb, 172, 5, 18, 12, frame_col);
        s1_fill(fb, 190, 8, 2, 6, frame_col);

        bool blink_hide = (low_crit && (((now_ms / 450u) & 1u) != 0u));
        int bw = (pct == 0u) ? 0 : (((int)pct * 14 + 50) / 100);
        if (pct > 0u && bw < 2) bw = 2;
        if (bw > 14) bw = 14;
        if (bw > 0 && !blink_hide) {
            s1_fill(fb, 174, 7, bw, 8, fill_col);
        }
    }

    /* Divider + active channel count badge (0/4 .. 4/4) */
    s1_fill(fb, 198, 4, 2, 14, s1_rgb(52, 70, 76));
    {
        char ccnt[8];
        uint8_t n = (sched->n > S1_MAX_CH) ? (uint8_t)S1_MAX_CH : sched->n;
        snprintf(ccnt, sizeof(ccnt), "%u/%u", (unsigned)n, (unsigned)S1_MAX_CH);
        s1_fill(fb, 204, 4, 31, 13, (n > 0u) ? s1_rgb(18, 52, 46) : s1_rgb(20, 28, 32));
        s1_text(fb, 211, 7, ccnt, (n > 0u) ? col_green : col_off, 1);
    }
}

static void render_mixer_screen(const s1_ui_t *ui, uint16_t *fb, const s1_mixer_t *mix,
                                const s1_sched_t *sched, const s1_sys_status_t *sys,
                                uint32_t now_ms) {
    uint16_t bg       = s1_rgb(8, 12, 16);
    uint16_t card_on  = s1_rgb(14, 25, 30);
    uint16_t card_off = s1_rgb(12, 15, 18);
    uint16_t brd_on   = s1_rgb(36, 96, 94);
    uint16_t brd_off  = s1_rgb(30, 38, 44);
    uint16_t fg       = s1_rgb(235, 248, 244);
    uint16_t dim      = s1_rgb(104, 122, 132);
    uint16_t grey     = s1_rgb(64, 76, 84);
    uint16_t acc      = s1_rgb(40, 220, 175);
    uint16_t amber    = s1_rgb(255, 184, 77);
    uint16_t cyan     = s1_rgb(80, 210, 255);
    uint16_t red      = s1_rgb(255, 76, 76);
    uint16_t m_bg     = s1_rgb(20, 30, 36);

    s1_fill(fb, 0, 0, S1_FB_W, S1_FB_H, bg);
    render_top_status_bar(ui, fb, sched, sys, now_ms);

    /* ---- 4 Input Channel Strips (y = 26, 62, 98, 134; each 32 px tall) ---- */
    for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
        int cy = 26 + (int)ch * 36;
        const s1_mix_ch_t *mc = &mix->ch[ch];
        bool active = (mc->active != 0u);
        bool held   = (ui->held_ch == (int8_t)ch);

        s1_fill(fb, 6, cy, 228, 32, active ? card_on : card_off);
        uint16_t brd = held ? amber : (active ? brd_on : brd_off);
        s1_rect(fb, 6, cy, 228, 32, brd);
        if (held) {
            s1_rect(fb, 7, cy + 1, 226, 30, amber);
        }

        /* Channel badge box 1..4 */
        uint16_t badge_bg = !active ? s1_rgb(28, 34, 40) :
                            held    ? amber :
                            mc->mute ? red :
                            mc->solo ? cyan : acc;
        uint16_t badge_fg = active ? s1_rgb(10, 14, 16) : grey;
        s1_fill(fb, 10, cy + 4, 14, 11, badge_bg);
        char cnum[4];
        snprintf(cnum, sizeof(cnum), "%u", (unsigned)(ch + 1u));
        s1_text(fb, 14, cy + 6, cnum, badge_fg, 1);

        if (!active) {
            s1_text(fb, 28, cy + 6, "UNPLUGGED", grey, 1);
            s1_text(fb, 11, cy + 17, "L", grey, 1);
            s1_text(fb, 11, cy + 24, "R", grey, 1);
            s1_fill(fb, 22, cy + 18, 206, 4, s1_rgb(20, 24, 28));
            s1_fill(fb, 22, cy + 25, 206, 4, s1_rgb(20, 24, 28));
            continue;
        }

        /* Active strip header: format + M/S/FX badges + pan + level % */
        char hdr[24];
        uint32_t rate = mc->src_rate;
        uint8_t nch = (ch < sched->n) ? sched->cfg[ch].channels : 2u;
        snprintf(hdr, sizeof(hdr), "%u.%uK %uCH",
                 (unsigned)(rate / 1000u), (unsigned)((rate % 1000u) / 100u), (unsigned)nch);
        s1_text(fb, 28, cy + 6, hdr, fg, 1);

        int bx = 88;
        if (mc->mute) {
            s1_fill(fb, bx, cy + 4, 11, 10, red);
            s1_text(fb, bx + 3, cy + 6, "M", bg, 1);
            bx += 14;
        }
        if (mc->solo) {
            s1_fill(fb, bx, cy + 4, 11, 10, cyan);
            s1_text(fb, bx + 3, cy + 6, "S", bg, 1);
            bx += 14;
        }
        uint16_t fxm = (uint16_t)(mc->fx_latched | mc->fx_momentary);
        if (fxm != 0u) {
            char fxs[16];
            fmt_fx_summary(fxm, fxs, sizeof(fxs));
            s1_text(fb, bx, cy + 6, fxs, amber, 1);
        } else if (mc->filter != 0) {
            s1_text(fb, bx, cy + 6, mc->filter < 0 ? "LPF" : "HPF", cyan, 1);
        }

        char pbuf[8], rbuf[16];
        fmt_pan(mc->pan, pbuf, sizeof(pbuf));
        unsigned pct = (unsigned)(((int)mc->level * 100 + 100) / 200);
        snprintf(rbuf, sizeof(rbuf), "%s %3u%%", pbuf, pct);
        s1_text(fb, 180, cy + 6, rbuf, held ? amber : fg, 1);

        /* Dual L/R stereo meters */
        s1_text(fb, 11, cy + 17, "L", dim, 1);
        s1_text(fb, 11, cy + 24, "R", dim, 1);
        s1_meter(fb, 22, cy + 18, 206, 4, mc->peak_l, m_bg);
        s1_meter(fb, 22, cy + 25, 206, 4, mc->peak_r, m_bg);
    }

    /* ---- Master Output Strip (y = 171..213, h = 42) ---- */
    {
        int my = 171;
        bool mst_scope = (ui->held_ch < 0);
        bool mst_muted = (mix->master_mute != 0u || !mix->dac_enabled);
        s1_fill(fb, 6, my, 228, 42, s1_rgb(13, 28, 30));
        s1_rect(fb, 6, my, 228, 42, mst_muted ? red : (mst_scope ? acc : brd_on));

        s1_text(fb, 12, my + 5, "MASTER", mst_scope ? acc : fg, 1);
        if (mst_muted) {
            s1_fill(fb, 54, my + 3, 36, 10, red);
            s1_text(fb, 57, my + 5, "MUTED", bg, 1);
        } else {
            uint16_t mfx = (uint16_t)(mix->master_fx_latched | mix->master_fx_momentary);
            char fxs[20];
            fmt_fx_summary(mfx, fxs, sizeof(fxs));
            s1_text(fb, 56, my + 5, fxs, mfx ? amber : dim, 1);
        }

        if (mix->master_clip) {
            s1_fill(fb, 152, my + 3, 28, 10, red);
            s1_text(fb, 155, my + 5, "CLIP", fg, 1);
        }
        char vbuf[16];
        snprintf(vbuf, sizeof(vbuf), "%3u%%", (unsigned)(((int)mix->master_vol * 100 + 127) / 255));
        s1_text(fb, 204, my + 5, vbuf, fg, 1);

        s1_text(fb, 12, my + 17, "L", acc, 1);
        s1_text(fb, 12, my + 28, "R", acc, 1);
        s1_meter(fb, 22, my + 18, 206, 7, mix->master_peak_l, m_bg);
        s1_meter(fb, 22, my + 29, 206, 7, mix->master_peak_r, m_bg);
    }

    /* ---- Bottom Contextual Hint / 1.5 s Transient HUD ---- */
    if (ui->hud_msg[0] && (int32_t)(ui->hud_until_ms - now_ms) > 0) {
        s1_fill(fb, 6, 217, 228, 19, s1_rgb(24, 62, 56));
        s1_rect(fb, 6, 217, 228, 19, acc);
        s1_text(fb, 14, 223, ui->hud_msg, fg, 1);
    } else {
        s1_fill(fb, 6, 217, 228, 19, s1_rgb(13, 22, 26));
        if (ui->held_ch >= 0) {
            char hint[44];
            snprintf(hint, sizeof(hint), "CH%d: K1:LV K2:PN K3:FL K4:DR", (int)ui->held_ch + 1);
            s1_text(fb, 12, 223, hint, amber, 1);
        } else if (!sys->usb_in_host) {
            s1_text(fb, 14, 223, "USB DEVICE MODE (PC FLASH)", cyan, 1);
        } else {
            s1_text(fb, 10, 223, "K1-4:LVL BK1-4:CH W:FX GLO:CFG", dim, 1);
        }
    }
}

static void render_usb_tech_screen(const s1_ui_t *ui, uint16_t *fb, const s1_mixer_t *mix,
                                   const s1_sched_t *sched, const s1_sys_status_t *sys,
                                   uint32_t now_ms) {
    uint16_t bg    = s1_rgb(8, 12, 16);
    uint16_t card  = s1_rgb(14, 24, 28);
    uint16_t fg    = s1_rgb(235, 248, 244);
    uint16_t acc   = s1_rgb(40, 220, 175);
    uint16_t amber = s1_rgb(255, 184, 77);
    uint16_t dim   = s1_rgb(120, 140, 150);
    uint16_t red   = s1_rgb(255, 76, 76);

    s1_fill(fb, 0, 0, S1_FB_W, S1_FB_H, bg);
    render_top_status_bar(ui, fb, sched, sys, now_ms);

    char line[48];
    const char *mname = (sched->mode == S1_POLL_BULK_EMU) ? "BULK-EMU" : "ISO";
    snprintf(line, sizeof(line), "USB %s  POLL:%s  CH:%u",
             sys->usb_in_host ? "HOST" : "DEV", mname, (unsigned)sched->n);
    s1_text(fb, 8, 28, line, acc, 1);

    snprintf(line, sizeof(line), "HUB:%uP PRB:%u TXN:%u/S LOAD:%u%%",
             (unsigned)sys->hub_ports, (unsigned)sys->probed,
             (unsigned)sched->txns_per_s, (unsigned)s1_bus_load_pct(sched));
    s1_text(fb, 8, 40, line, fg, 1);

    for (uint8_t i = 0; i < S1_MAX_CH; i++) {
        int y = 54 + (int)i * 34;
        s1_fill(fb, 6, y, 228, 30, card);
        s1_rect(fb, 6, y, 228, 30, (i < sched->n) ? s1_rgb(34, 82, 80) : s1_rgb(28, 36, 42));
        if (i < sched->n) {
            const s1_ch_cfg_t *c = &sched->cfg[i];
            const s1_ch_stats_t *st = &sched->st[i];
            uint32_t dpct = s1_delivery_pct(sched, i);
            snprintf(line, sizeof(line), "C%u P%u A%u %u.%uK %ux%u",
                     (unsigned)(i + 1u), (unsigned)c->hub_port, (unsigned)c->addr,
                     (unsigned)(c->rate / 1000u), (unsigned)((c->rate % 1000u) / 100u),
                     (unsigned)c->channels, (unsigned)(c->subframe * 8u));
            s1_text(fb, 10, y + 4, line, fg, 1);

            snprintf(line, sizeof(line), "%u%% E:%u U:%u O:%u",
                     (unsigned)dpct, (unsigned)st->errs,
                     (unsigned)mix->ch[i].underruns, (unsigned)mix->ch[i].overruns);
            s1_text(fb, 10, y + 16, line, (dpct >= 95u && st->errs == 0u) ? acc : amber, 1);
        } else {
            snprintf(line, sizeof(line), "C%u  -- EMPTY --", (unsigned)(i + 1u));
            s1_text(fb, 10, y + 11, line, dim, 1);
        }
    }

    snprintf(line, sizeof(line), "ISR MAX:%uUS OV:%u  ERR:%s",
             (unsigned)sys->isr_max_us, (unsigned)sys->isr_overruns,
             sys->usb_err ? sys->usb_err : "OK");
    s1_text(fb, 8, 194, line, (sys->isr_overruns > 0u) ? red : dim, 1);

    snprintf(line, sizeof(line), "WIFI:%s  FW:%s",
             sys->wifi_ip_str ? sys->wifi_ip_str : "OFF",
             sys->version ? sys->version : "SUM1");
    s1_text(fb, 8, 206, line, dim, 1);

    s1_fill(fb, 6, 219, 228, 17, s1_rgb(14, 34, 32));
    s1_text(fb, 14, 224, "OCT/HOME:MIXER   GLO:SETTINGS", acc, 1);
}

/* VizardFM-shared GLO Settings & Connectivity screen */
static void render_glo_screen(const s1_ui_t *ui, uint16_t *fb, const s1_mixer_t *mix,
                              const s1_sched_t *sched, const s1_sys_status_t *sys) {
    uint16_t bg    = s1_rgb(8, 12, 16);
    uint16_t card  = s1_rgb(13, 22, 27);
    uint16_t selbg = s1_rgb(22, 62, 58);
    uint16_t fg    = s1_rgb(235, 248, 244);
    uint16_t acc   = s1_rgb(40, 220, 175);
    uint16_t amber = s1_rgb(255, 184, 77);
    uint16_t cyan  = s1_rgb(80, 210, 255);
    uint16_t red   = s1_rgb(255, 84, 84);
    uint16_t dim   = s1_rgb(120, 140, 150);

    s1_fill(fb, 0, 0, S1_FB_W, S1_FB_H, bg);
    s1_rect(fb, 2, 2, 236, 236, acc);
    s1_fill(fb, 2, 2, 236, 20, s1_rgb(18, 48, 44));
    s1_text(fb, 10, 8, "SUM", fg, 1);
    s1_text(fb, 28, 8, "-1", amber, 1);
    s1_text(fb, 46, 8, "SETTINGS", acc, 1);

    char bat[16];
    snprintf(bat, sizeof(bat), "BAT %u%%", (unsigned)sys->battery_pct);
    s1_text(fb, 176, 8, bat, acc, 1);

    /* ---- Always-Visible Reachable Endpoints Strip ---- */
    s1_fill(fb, 7, 25, 226, 48, card);
    s1_rect(fb, 7, 25, 226, 48, s1_rgb(32, 68, 66));

    char line[48];
    /* Line 1: USB endpoint */
    if (sys->usb_in_host) {
        snprintf(line, sizeof(line), "USB:  HOST (%u AUDIO CH)", (unsigned)sched->n);
        s1_text(fb, 12, 30, line, (sched->n > 0u) ? acc : fg, 1);
        s1_text(fb, 194, 30, (sched->n > 0u) ? "[ON]" : "[--]", (sched->n > 0u) ? acc : dim, 1);
    } else {
        s1_text(fb, 12, 30, "USB:  DEVICE (PC FLASH)", sys->usb_dev_conn ? cyan : fg, 1);
        s1_text(fb, 194, 30, sys->usb_dev_conn ? "[PC]" : "[--]", sys->usb_dev_conn ? cyan : dim, 1);
    }

    /* Line 2: Wi-Fi endpoint */
    if (sys->wifi_mode == S1_WIFI_OFF) {
        s1_text(fb, 12, 44, "WIFI: OFF (RF SAVING)", dim, 1);
    } else if (sys->wifi_mode == S1_WIFI_STA && sys->wifi_link == S1_WST_FAILED) {
        snprintf(line, sizeof(line), "WIFI: ERR: %.22s",
                 (sys->wifi_err_str && sys->wifi_err_str[0]) ? sys->wifi_err_str : "CONNECT FAIL");
        s1_text(fb, 12, 44, line, red, 1);
    } else if (sys->wifi_mode == S1_WIFI_STA && sys->wifi_link == S1_WST_JOINING) {
        snprintf(line, sizeof(line), "WIFI: %.24s",
                 (sys->wifi_err_str && sys->wifi_err_str[0]) ? sys->wifi_err_str : "JOINING...");
        s1_text(fb, 12, 44, line, amber, 1);
    } else {
        snprintf(line, sizeof(line), "WIFI: %.24s",
                 (sys->wifi_ip_str && sys->wifi_ip_str[0]) ? sys->wifi_ip_str : "192.168.4.1");
        s1_text(fb, 12, 44, line, acc, 1);
    }

    /* Line 3: DAC Audio Output */
    s1_text(fb, 12, 58, "DAC:  CS4344 44.1K 3.5MM", mix->dac_enabled ? fg : dim, 1);
    s1_text(fb, 194, 58, mix->dac_enabled ? "[ON]" : "[MT]", mix->dac_enabled ? acc : amber, 1);

    /* ---- 6 Navigable Settings Rows (17 px pitch: y = 76..177) ---- */
    const char *role_val = (sys->usb_role == S1_USB_ROLE_AUTO) ? "AUTO (HOST)" :
                           (sys->usb_role == S1_USB_ROLE_HOST) ? "HOST ONLY" : "DEVICE (PC)";
    const char *poll_val = (sched->mode == S1_POLL_BULK_EMU) ? "BULK-EMU" : "ISO";
    const char *wifi_val =
        (sys->wifi_mode == S1_WIFI_OFF)    ? "OFF" :
        (sys->wifi_mode == S1_WIFI_SOFTAP) ? "SOFTAP" :
        (sys->wifi_link == S1_WST_FAILED)  ? "STA (ERR!)" :
        (sys->wifi_link == S1_WST_JOINING) ? "STA (JOIN...)" : "STA (OK)";
    const char *dac_val = mix->dac_enabled ? "ON (3.5MM)" : "MUTED";
    const char *fx_val  = ui->fx_latch ? "LATCH" : "MOMENTARY";

    const char *labels[S1_GLO_COUNT] = {
        "USB ROLE", "USB POLL", "USB RESCAN", "WIFI", "DAC OUT", "FX MODE"
    };
    const char *vals[S1_GLO_COUNT] = {
        role_val, poll_val, "PRESS SEL >", wifi_val, dac_val, fx_val
    };

    for (uint8_t i = 0; i < S1_GLO_COUNT; i++) {
        int ry = 76 + (int)i * 17;
        bool is_sel = (i == ui->glo_sel);
        if (is_sel) {
            s1_fill(fb, 7, ry, 226, 16, selbg);
            s1_fill(fb, 7, ry, 3, 16, acc);
            s1_text(fb, 13, ry + 4, ">", amber, 1);
        }
        s1_text(fb, 22, ry + 4, labels[i], is_sel ? fg : dim, 1);
        uint16_t vc = is_sel ? amber : fg;
        if (i == S1_GLO_WIFI && sys->wifi_mode == S1_WIFI_STA && sys->wifi_link == S1_WST_FAILED) {
            vc = red;
        } else if (!is_sel && i == S1_GLO_WIFI && sys->wifi_mode == S1_WIFI_STA && sys->wifi_link == S1_WST_CONNECTED) {
            vc = acc;
        } else if (!is_sel && ((i == S1_GLO_WIFI && sys->wifi_mode == S1_WIFI_OFF) ||
                               (i == S1_GLO_DAC_OUT && !mix->dac_enabled))) {
            vc = dim;
        }
        s1_text(fb, 108, ry + 4, vals[i], vc, 1);
    }

    /* ---- Live Diagnostic Footer ---- */
    snprintf(line, sizeof(line), "HUB:%uP CH:%u TXN:%u/S ISR:%uUS",
             (unsigned)sys->hub_ports, (unsigned)sched->n,
             (unsigned)sched->txns_per_s, (unsigned)sys->isr_max_us);
    s1_text(fb, 10, 183, line, fg, 1);

    snprintf(line, sizeof(line), "FW:%s  RSSI:%ddBm",
             sys->version ? sys->version : "SUM1", (int)sys->wifi_rssi);
    s1_text(fb, 10, 195, line, dim, 1);

    /* ---- Bottom Control Hint Bar (same as VizardFM) ---- */
    s1_fill(fb, 3, 214, 234, 22, s1_rgb(14, 34, 32));
    s1_text(fb, 14, 221, "PRE/K1:NAV SEL/OCT:SET GLO:EX", acc, 1);
}

void s1_ui_render(const s1_ui_t *ui, uint16_t *fb, const s1_mixer_t *mix,
                  const s1_sched_t *sched, const s1_sys_status_t *sys, uint32_t now_ms) {
    if (!ui || !fb || !mix || !sched || !sys) return;
    if (ui->screen == S1_SCR_GLO) {
        render_glo_screen(ui, fb, mix, sched, sys);
    } else if (ui->screen == S1_SCR_USB_TECH) {
        render_usb_tech_screen(ui, fb, mix, sched, sys, now_ms);
    } else {
        render_mixer_screen(ui, fb, mix, sched, sys, now_ms);
    }
}
