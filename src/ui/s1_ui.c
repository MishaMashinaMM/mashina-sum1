/* SPDX-License-Identifier: MPL-2.0 */
#include "s1_ui.h"
#include "s1_text.h"
#include <stdio.h>
#include <string.h>

const uint8_t s1_ch_black_keys[S1_MAX_CH] = { 1u, 3u, 5u, 8u };
const uint8_t s1_mute_black_keys[S1_MAX_CH] = { 10u, 13u, 15u, 17u };
const uint8_t s1_scene_black_keys[S1_SCENE_COUNT] = { 20u, 22u };
const uint8_t s1_fx_white_keys[S1_FX_COUNT] = {
    0u, 2u, 4u, 6u, 7u, 9u, 11u, 12u, 14u, 16u, 18u, 19u, 21u, 23u, 24u, 26u
};
const uint8_t s1_voc_white_keys[S1_VOC_WHITE_KEYS] = {
    0u, 2u, 4u, 6u, 7u, 9u, 11u, 12u, 14u, 16u, 18u, 19u, 21u, 23u, 24u, 26u
};

static void s1_scene_capture(s1_scene_t *sc, const s1_mixer_t *mix) {
    if (!sc || !mix) return;
    sc->master_trim = mix->master_trim;
    sc->master_pan  = mix->master_pan;
    sc->master_mute = mix->master_mute;
    sc->master_lim  = mix->master_lim;
    sc->master_mono = mix->master_mono;
    sc->song_root   = mix->song_root;
    sc->song_scale  = mix->song_scale;
    sc->low_db      = mix->master_eq.low_db;
    sc->mid_db      = mix->master_eq.mid_db;
    sc->hi_db       = mix->master_eq.hi_db;
    sc->mid_frq     = mix->master_eq.mid_frq;
    for (uint8_t fx = 0u; fx < S1_FX_MASTER_COUNT; fx++) {
        for (uint8_t p = 0u; p < S1_FX_PARAMS; p++) {
            sc->master_fx[fx][p] = mix->master_fx[fx].p[p];
        }
    }
    for (uint8_t ch = 0u; ch < S1_MAX_CH; ch++) {
        const s1_mix_ch_t *mc = &mix->ch[ch];
        s1_scene_ch_t *dst    = &sc->ch[ch];
        dst->level   = mc->level;
        dst->pan     = mc->pan;
        dst->mute    = mc->mute;
        dst->solo    = mc->solo;
        dst->low_db  = mc->eq.low_db;
        dst->mid_db  = mc->eq.mid_db;
        dst->hi_db   = mc->eq.hi_db;
        dst->mid_frq = mc->eq.mid_frq;
        for (uint8_t fx = 0u; fx < S1_SCENE_CH_FX_CNT; fx++) {
            for (uint8_t p = 0u; p < S1_FX_PARAMS; p++) {
                dst->fx[fx][p] = mc->fx[fx].p[p];
            }
        }
    }
    sc->valid = 1u;
}

static void s1_scene_recall(const s1_scene_t *sc, s1_mixer_t *mix) {
    if (!sc || !sc->valid || !mix) return;
    mix->master_trim = sc->master_trim;
    mix->master_pan  = sc->master_pan;
    mix->master_mute = sc->master_mute;
    mix->master_lim  = sc->master_lim;
    mix->master_mono = sc->master_mono;
    mix->song_root         = sc->song_root;
    mix->song_scale        = sc->song_scale;
    mix->master_eq.low_db  = sc->low_db;
    mix->master_eq.mid_db  = sc->mid_db;
    mix->master_eq.hi_db   = sc->hi_db;
    mix->master_eq.mid_frq = sc->mid_frq;
    for (uint8_t fx = 0u; fx < S1_FX_MASTER_COUNT; fx++) {
        for (uint8_t p = 0u; p < S1_FX_PARAMS; p++) {
            mix->master_fx[fx].p[p] = sc->master_fx[fx][p];
        }
    }
    for (uint8_t ch = 0u; ch < S1_MAX_CH; ch++) {
        s1_mix_ch_t *mc        = &mix->ch[ch];
        const s1_scene_ch_t *s = &sc->ch[ch];
        mc->level      = s->level;
        mc->pan        = s->pan;
        mc->mute       = s->mute;
        mc->solo       = s->solo;
        mc->eq.low_db  = s->low_db;
        mc->eq.mid_db  = s->mid_db;
        mc->eq.hi_db   = s->hi_db;
        mc->eq.mid_frq = s->mid_frq;
        for (uint8_t fx = 0u; fx < S1_SCENE_CH_FX_CNT; fx++) {
            for (uint8_t p = 0u; p < S1_FX_PARAMS; p++) {
                mc->fx[fx].p[p] = s->fx[fx][p];
            }
        }
    }
}

static bool s1_scene_matches(const s1_scene_t *sc, const s1_mixer_t *mix) {
    if (!sc || !sc->valid || !mix) return false;
    if (mix->master_trim != sc->master_trim ||
        mix->master_pan  != sc->master_pan  ||
        mix->master_mute != sc->master_mute ||
        mix->master_lim  != sc->master_lim  ||
        mix->master_mono != sc->master_mono ||
        mix->song_root   != sc->song_root   ||
        mix->song_scale  != sc->song_scale  ||
        mix->master_eq.low_db  != sc->low_db  ||
        mix->master_eq.mid_db  != sc->mid_db  ||
        mix->master_eq.hi_db   != sc->hi_db   ||
        mix->master_eq.mid_frq != sc->mid_frq) {
        return false;
    }
    for (uint8_t fx = 0u; fx < S1_FX_MASTER_COUNT; fx++) {
        for (uint8_t p = 0u; p < S1_FX_PARAMS; p++) {
            if (mix->master_fx[fx].p[p] != sc->master_fx[fx][p]) return false;
        }
    }
    for (uint8_t ch = 0u; ch < S1_MAX_CH; ch++) {
        const s1_mix_ch_t *mc  = &mix->ch[ch];
        const s1_scene_ch_t *s = &sc->ch[ch];
        if (mc->level != s->level || mc->pan != s->pan ||
            mc->mute != s->mute || mc->solo != s->solo ||
            mc->eq.low_db != s->low_db || mc->eq.mid_db != s->mid_db ||
            mc->eq.hi_db != s->hi_db || mc->eq.mid_frq != s->mid_frq) {
            return false;
        }
        for (uint8_t fx = 0u; fx < S1_SCENE_CH_FX_CNT; fx++) {
            for (uint8_t p = 0u; p < S1_FX_PARAMS; p++) {
                if (mc->fx[fx].p[p] != s->fx[fx][p]) return false;
            }
        }
    }
    return true;
}

static inline int clamp_i(int v, int lo, int hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

static void ui_edit_eq_knob(s1_eq_cfg_t *eq, uint8_t p, int8_t d,
                            int8_t scope, char *msg, size_t cap) {
    char bus[8];
    if (scope >= 0) snprintf(bus, sizeof(bus), "CH%d", (int)scope + 1);
    else            snprintf(bus, sizeof(bus), "MST");
    if (p == 0u) {
        eq->low_db = (int8_t)clamp_i((int)eq->low_db + (int)d, -12, 12);
        snprintf(msg, cap, "%s EQ LO:%+ddB", bus, (int)eq->low_db);
    } else if (p == 1u) {
        eq->mid_db = (int8_t)clamp_i((int)eq->mid_db + (int)d, -12, 12);
        snprintf(msg, cap, "%s EQ MD:%+ddB", bus, (int)eq->mid_db);
    } else if (p == 2u) {
        eq->mid_frq = (uint8_t)clamp_i((int)eq->mid_frq + (int)d * 16, 0, 255);
        char fbuf[10];
        s1_eq_format_frq(eq->mid_frq, fbuf, sizeof(fbuf));
        snprintf(msg, cap, "%s EQ FQ:%s", bus, fbuf);
    } else {
        eq->hi_db = (int8_t)clamp_i((int)eq->hi_db + (int)d, -12, 12);
        snprintf(msg, cap, "%s EQ HI:%+ddB", bus, (int)eq->hi_db);
    }
}

static inline bool fx_is_ch_only(uint8_t fx) {
    return fx >= S1_FX_MASTER_COUNT;
}

static int wrap_i(int v, int mod) {
    int r = v % mod;
    return (r < 0) ? (r + mod) : r;
}

static uint16_t extract_wkey_mask(uint32_t keys) {
    uint16_t m = 0u;
    for (uint8_t w = 0u; w < S1_VOC_WHITE_KEYS; w++) {
        if (keys & (1u << s1_voc_white_keys[w])) m |= (uint16_t)(1u << w);
    }
    return m;
}

static void voc_sync_notes(const s1_ui_t *ui, s1_mixer_t *mix, uint32_t keys_down) {
    if (!ui || !mix || mix->voc_ch < 0 || mix->voc_ch >= (int8_t)S1_MAX_CH) return;
    uint16_t held_w = extract_wkey_mask(keys_down);
    uint16_t act_w  = ui->voc_hold ? (ui->voc_latch_wmask | held_w) : held_w;
    uint8_t notes[S1_VOC_VOICES];
    s1_voc_cfg_t eff = s1_mixer_eff_voc(mix, (uint8_t)mix->voc_ch);
    s1_voc_build_notes(&eff, act_w, ui->voc_last_wkey, notes);
    for (uint8_t v = 0u; v < S1_VOC_VOICES; v++) mix->voc_notes[v] = notes[v];
}

static void voc_exit(s1_ui_t *ui, s1_mixer_t *mix, s1_kmode_t next_mode) {
    ui->k_mode          = next_mode;
    ui->voc_hold        = 0u;
    ui->voc_latch_wmask = 0u;
    mix->voc_ch         = -1;
    for (uint8_t v = 0u; v < S1_VOC_VOICES; v++) mix->voc_notes[v] = 0u;
}

static int s1_fader_delta(int8_t d) {
    int a = (d < 0) ? -(int)d : (int)d;
    int mult = (a >= 3) ? 16 : (a == 2 ? 12 : 8);
    return (int)d * mult;
}

static int s1_pan_delta(int8_t d) {
    int a = (d < 0) ? -(int)d : (int)d;
    int mult = (a >= 3) ? 8 : (a == 2 ? 6 : 4);
    return (int)d * mult;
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

void s1_ui_init(s1_ui_t *ui) {
    if (!ui) return;
    memset(ui, 0, sizeof(*ui));
    ui->screen        = S1_SCR_MIXER;
    ui->selected_ch   = -1;
    ui->held_ch       = -1;
    ui->wk_held       = -1;
    ui->sel_scope     = -1;
    ui->octm_scope    = -1;
    ui->active_scene  = -1;
    ui->sc_held       = -1;
    ui->focused_fx    = S1_FX_LPF;
    ui->k_mode         = S1_KMODE_LEVELS;
    ui->env_prev_mode  = S1_KMODE_LEVELS;
    ui->edit_prev_mode = S1_KMODE_LEVELS;
    ui->voc_prev_mode  = S1_KMODE_LEVELS;
    s1_midi_ctrl_init(&ui->midi);
}

int8_t s1_ui_active_scope(const s1_ui_t *ui) {
    if (!ui) return -1;
    return (ui->held_ch >= 0) ? ui->held_ch : ui->selected_ch;
}

s1_kmode_t s1_ui_active_kmode(const s1_ui_t *ui) {
    if (!ui) return S1_KMODE_LEVELS;
    return ui->env_held ? S1_KMODE_LEVELS : ui->k_mode;
}

void s1_ui_hud(s1_ui_t *ui, const char *msg, uint32_t now_ms) {
    if (!ui || !msg) return;
    snprintf(ui->hud_msg, sizeof(ui->hud_msg), "%s", msg);
    ui->hud_until_ms = now_ms + 1500u;
}

void s1_ui_tap_tempo(s1_ui_t *ui, s1_mixer_t *mix, uint32_t now_ms) {
    if (!ui || !mix) return;
    uint32_t dt = ui->last_tap_ms ? (now_ms - ui->last_tap_ms) : 0u;
    ui->last_tap_ms = now_ms;
    if (dt >= 250u && dt <= 1500u) {
        ui->tap_dt[ui->tap_idx] = (uint16_t)dt;
        ui->tap_idx = (uint8_t)((ui->tap_idx + 1u) & 3u);
        if (ui->tap_cnt < 4u) ui->tap_cnt++;
        uint32_t sum = 0u;
        for (uint8_t i = 0u; i < ui->tap_cnt; i++) sum += ui->tap_dt[i];
        uint32_t avg_dt = (sum + ui->tap_cnt / 2u) / ui->tap_cnt;
        uint32_t nbpm = (60000u + avg_dt / 2u) / avg_dt;
        if (nbpm < S1_BPM_MIN) nbpm = S1_BPM_MIN;
        if (nbpm > S1_BPM_MAX) nbpm = S1_BPM_MAX;
        mix->bpm = (uint16_t)nbpm;
        char msg[40];
        snprintf(msg, sizeof(msg), "TAP BPM: %u", (unsigned)mix->bpm);
        s1_ui_hud(ui, msg, now_ms);
    } else {
        ui->tap_cnt = 0u;
        ui->tap_idx = 0u;
        s1_ui_hud(ui, "TAP AGAIN FOR BPM", now_ms);
    }
}

static int8_t pick_first_active_ch(const s1_mixer_t *mix) {
    for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
        if (mix->ch[ch].active) return (int8_t)ch;
    }
    return 0;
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
        snprintf(msg, sizeof(msg), "USB: %s", rn);
        s1_ui_hud(ui, msg, now_ms);
        break;
    }
    case S1_GLO_USB_POLL: {
        s1_poll_mode_t nxt = (sched->mode == S1_POLL_BULK_EMU) ? S1_POLL_ISO : S1_POLL_BULK_EMU;
        act->set_poll_mode = 1u;
        act->new_poll_mode = nxt;
        s1_ui_hud(ui, nxt == S1_POLL_BULK_EMU ? "POLL: BULK-EMU" : "POLL: ISO", now_ms);
        break;
    }
    case S1_GLO_USB_RESCAN:
        act->trigger_rescan = 1u;
        s1_ui_hud(ui, "USB RESCAN...", now_ms);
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
    case S1_GLO_BLE: {
        uint8_t next = sys->ble_enabled ? 0u : 1u;
        act->set_ble_enable = 1u;
        act->new_ble_enable = next;
        s1_ui_hud(ui, next ? "BLE MIDI: ON" : "BLE MIDI: OFF", now_ms);
        break;
    }
    case S1_GLO_DAC_OUT:
        mix->dac_enabled = mix->dac_enabled ? 0u : 1u;
        s1_ui_hud(ui, mix->dac_enabled ? "DAC: ON 3.5MM" : "DAC: MUTED", now_ms);
        break;
    case S1_GLO_MIDI_CLK:
        act->toggle_midi_clk = 1u;
        s1_ui_hud(ui, sys->midi_clk_on ? "MIDI CLK: OFF" : "MIDI CLK: ON", now_ms);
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
    uint32_t prev_k  = ui->prev_keys & 0x07FFFFFFu;
    uint32_t k_press = k_down & ~prev_k;
    ui->prev_buttons = in->buttons;
    ui->prev_keys    = k_down;

    ui->midi_conn_mask = s1_midi_connected_mask(sys->midi_ports);
    s1_midi_ctrl_sync_ports(&ui->midi, sys->midi_ports);
    s1_midi_ctrl_tick(&ui->midi, now_ms, &act->midi_out);

    /* Dedicated physical Master Volume potentiometer (always true hardware position) */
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
                    snprintf(msg, sizeof(msg), "MASTER VOL %u%%",
                             (unsigned)(((int)in->master_pot * 100 + 127) / 255));
                    s1_ui_hud(ui, msg, now_ms);
                }
            }
        }
    }

    /* A shortcut held across navigation must never reset EQ on return. */
    if (pressed & ((1u << S1_BTN_HOME) | (1u << S1_BTN_GLO) | (1u << S1_BTN_SEQ)))
        ui->eq_held = 0u;

    /* Screen navigation */
    if (pressed & (1u << S1_BTN_HOME)) {
        if (ui->screen == S1_SCR_MIDI) {
            s1_midi_ctrl_release_live(&ui->midi, &act->midi_out);
            ui->midi.edit_open = 0u;
            ui->midi_sel_held  = 0u;
            ui->env_held       = 0u;
            ui->rec_held       = 0u;
            ui->edit_held      = 0u;
            ui->screen         = S1_SCR_MIXER;
            s1_ui_hud(ui, "MIXER", now_ms);
        } else if (ui->screen != S1_SCR_MIXER) {
            ui->screen = S1_SCR_MIXER;
        } else {
            /* Pressing HOME on Mixer returns scope cleanly to Master and K1-4 to Mix Levels */
            if (ui->k_mode == S1_KMODE_VOC) voc_exit(ui, mix, S1_KMODE_LEVELS);
            ui->selected_ch = -1;
            if (fx_is_ch_only(ui->focused_fx)) ui->focused_fx = S1_FX_LPF;
            ui->k_mode            = S1_KMODE_LEVELS;
            ui->edit_page         = 0u;
            ui->edit_held         = 0u;
            ui->edit_just_entered = 0u;
            ui->env_held          = 0u;
            s1_ui_hud(ui, "SCOPE: MASTER", now_ms);
        }
    } else if (pressed & (1u << S1_BTN_GLO)) {
        if (ui->screen == S1_SCR_MIDI) {
            s1_midi_ctrl_release_live(&ui->midi, &act->midi_out);
            ui->midi.edit_open = 0u;
            ui->midi_sel_held  = 0u;
        }
        if (ui->screen == S1_SCR_MIXER || ui->screen == S1_SCR_MIDI) {
            ui->screen = S1_SCR_GLO;
        } else if (ui->screen == S1_SCR_GLO) {
            ui->screen = S1_SCR_USB_TECH;
        } else {
            ui->screen = S1_SCR_MIXER;
        }
        ui->env_held          = 0u;
        ui->edit_held         = 0u;
        ui->edit_just_entered = 0u;
        ui->rec_held          = 0u;
        ui->sel_held          = 0u;
        ui->octm_held         = 0u;
        ui->sc_held           = -1;
        ui->sc_store_fired    = 0u;
    } else if (pressed & (1u << S1_BTN_SEQ)) {
        ui->env_held          = 0u;
        ui->edit_held         = 0u;
        ui->edit_just_entered = 0u;
        ui->rec_held          = 0u;
        ui->sel_held          = 0u;
        ui->octm_held         = 0u;
        ui->sc_held           = -1;
        ui->sc_store_fired    = 0u;
        ui->midi_sel_held     = 0u;
        if (ui->screen == S1_SCR_MIDI) {
            s1_midi_ctrl_release_live(&ui->midi, &act->midi_out);
            ui->midi.edit_open = 0u;
            ui->screen         = S1_SCR_MIXER;
            s1_ui_hud(ui, "MIXER", now_ms);
        } else {
            if (ui->k_mode == S1_KMODE_VOC) voc_exit(ui, mix, S1_KMODE_LEVELS);
            ui->screen         = S1_SCR_MIDI;
            ui->midi.edit_open = 0u;
            if (ui->midi_conn_mask == 0u) {
                s1_ui_hud(ui, "MIDI: NO DEVS", now_ms);
            } else {
                uint8_t ap = ui->midi.active_port & 3u;
                const char *nm = sys->midi_ports[ap].name[0] ? sys->midi_ports[ap].name : "READY";
                char msg[40];
                snprintf(msg, sizeof(msg), "MIDI P%u: %s", (unsigned)(ap + 1u), nm);
                s1_ui_hud(ui, msg, now_ms);
            }
            return;
        }
    }

    if (pressed & (1u << S1_BTN_SAVE)) {
        act->trigger_save = 1u;
        s1_ui_hud(ui, "SAVED", now_ms);
    }

    /* ---- GLO Settings Screen Navigation (PRE/K1:NAV, SEL/OCT:SET) ---- */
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

    /* ---- Global Tempo Clock & Tap Tempo (ARP tap = Tap Tempo, ARP hold >= 350ms = Start/Stop) ---- */
    if (pressed & (1u << S1_BTN_ARP)) {
        ui->arp_held      = 1u;
        ui->arp_down_ms   = now_ms;
        ui->arp_clk_fired = 0u;
    } else if (ui->arp_held && (in->buttons & (1u << S1_BTN_ARP))) {
        if (!ui->arp_clk_fired && (uint32_t)(now_ms - ui->arp_down_ms) >= S1_BK_HOLD_MS) {
            ui->arp_clk_fired   = 1u;
            ui->tap_cnt         = 0u;
            ui->tap_idx         = 0u;
            mix->bpm_running    = mix->bpm_running ? 0u : 1u;
            act->midi_transport = mix->bpm_running ? 1u : 2u;
            char msg[40];
            snprintf(msg, sizeof(msg), "CLK %s %uBPM",
                     mix->bpm_running ? "PLAY" : "STOP", (unsigned)mix->bpm);
            s1_ui_hud(ui, msg, now_ms);
        }
    } else if (ui->arp_held && !(in->buttons & (1u << S1_BTN_ARP))) {
        ui->arp_held = 0u;
        if (!ui->arp_clk_fired) {
            s1_ui_tap_tempo(ui, mix, ui->arp_down_ms);
            ui->hud_until_ms = now_ms + 1500u;
        }
    }

    /* ---- Dedicated USB-MIDI Controller Screen (S1_SCR_MIDI) ---- */
    if (ui->screen == S1_SCR_MIDI) {
        ui->env_held = (in->buttons & (1u << S1_BTN_ENV)) ? 1u : 0u;

        if (pressed & (1u << S1_BTN_FX)) {
            if (ui->midi.edit_open) {
                ui->midi.edit_open = 0u;
                char msg[40];
                snprintf(msg, sizeof(msg), "BANK %u/4 %s",
                         (unsigned)(ui->midi.bank + 1u), s1_midi_bank_name(ui->midi.bank));
                s1_ui_hud(ui, msg, now_ms);
            } else {
                ui->midi.bank = (uint8_t)((ui->midi.bank + 1u) % S1_MIDI_BANK_COUNT);
                char msg[40];
                snprintf(msg, sizeof(msg), "BANK %u/4 %s",
                         (unsigned)(ui->midi.bank + 1u), s1_midi_bank_name(ui->midi.bank));
                s1_ui_hud(ui, msg, now_ms);
            }
        }

        if (pressed & (1u << S1_BTN_EDIT)) {
            ui->edit_held        = 1u;
            ui->edit_down_ms     = now_ms;
            ui->edit_reset_fired = 0u;
            if (!ui->midi.edit_open) {
                ui->midi.edit_open    = 1u;
                ui->midi.edit_page    = 0u;
                ui->edit_just_entered = 1u;
                s1_ui_hud(ui, "MIDI EDIT 1/2 ROUT", now_ms);
            } else {
                ui->edit_just_entered = 0u;
            }
        } else if (ui->edit_held && (in->buttons & (1u << S1_BTN_EDIT))) {
            if (!ui->edit_reset_fired && (uint32_t)(now_ms - ui->edit_down_ms) >= S1_LONG_PRESS_MS) {
                ui->edit_reset_fired = 1u;
                uint8_t ap = ui->midi.active_port & 3u;
                s1_midi_ctrl_release_port(&ui->midi, ap, &act->midi_out);
                s1_midi_port_reset(&ui->midi.port[ap]);
                ui->midi.dirty         = 1u;
                act->set_midi_clk_mask = 1u;
                act->midi_clk_mask     = s1_midi_ctrl_clk_mask(&ui->midi);
                char msg[40];
                snprintf(msg, sizeof(msg), "P%u MIDI RESET", (unsigned)(ap + 1u));
                s1_ui_hud(ui, msg, now_ms);
            }
        } else if (ui->edit_held && !(in->buttons & (1u << S1_BTN_EDIT))) {
            ui->edit_held = 0u;
            if (!ui->edit_reset_fired && !ui->edit_just_entered) {
                if (ui->midi.edit_page == 0u) {
                    ui->midi.edit_page = 1u;
                    s1_ui_hud(ui, "MIDI EDIT 2/2 MAP", now_ms);
                } else {
                    ui->midi.edit_open = 0u;
                    ui->midi.edit_page = 0u;
                    s1_ui_hud(ui, "MIDI EDIT EXIT", now_ms);
                }
            }
            ui->edit_just_entered = 0u;
        }

        if (pressed & (1u << S1_BTN_SEL)) {
            ui->midi_sel_held      = 1u;
            ui->midi_sel_down_ms   = now_ms;
            ui->midi_sel_lyr_fired = 0u;
        } else if (ui->midi_sel_held && (in->buttons & (1u << S1_BTN_SEL))) {
            if (!ui->midi_sel_lyr_fired && (uint32_t)(now_ms - ui->midi_sel_down_ms) >= 450u) {
                ui->midi_sel_lyr_fired = 1u;
                s1_midi_ctrl_toggle_layer_all(&ui->midi, ui->midi_conn_mask);
                s1_ui_hud(ui, ui->midi.layer_all ? "LAYER: ALL PORTS" : "LAYER: SINGLE", now_ms);
            }
        } else if (ui->midi_sel_held && !(in->buttons & (1u << S1_BTN_SEL))) {
            ui->midi_sel_held = 0u;
            if (!ui->midi_sel_lyr_fired) {
                if (ui->midi_conn_mask != 0u) {
                    s1_midi_ctrl_cycle_port(&ui->midi, ui->midi_conn_mask, &act->midi_out);
                } else {
                    uint8_t nxt = (uint8_t)((ui->midi.active_port + 1u) & 3u);
                    s1_midi_ctrl_select_port(&ui->midi, nxt, &act->midi_out);
                }
                uint8_t ap = ui->midi.active_port & 3u;
                const char *nm = sys->midi_ports[ap].name[0] ? sys->midi_ports[ap].name : "EMPTY";
                char msg[40];
                snprintf(msg, sizeof(msg), "TARGET P%u: %s", (unsigned)(ap + 1u), nm);
                s1_ui_hud(ui, msg, now_ms);
            }
        }

        if (pressed & (1u << S1_BTN_PLAY)) {
            s1_midi_ctrl_toggle_hold(&ui->midi, &act->midi_out);
            uint8_t ap = ui->midi.active_port & 3u;
            s1_ui_hud(ui, ui->midi.port[ap].hold_on ? "MIDI HOLD ON" : "MIDI HOLD OFF", now_ms);
        }

        if (pressed & (1u << S1_BTN_REC)) {
            ui->rec_held        = 1u;
            ui->rec_down_ms     = now_ms;
            ui->rec_reset_fired = 0u;
            s1_ui_hud(ui, "HOLD REC: PANIC...", now_ms);
        } else if (ui->rec_held && (in->buttons & (1u << S1_BTN_REC))) {
            if (!ui->rec_reset_fired && (uint32_t)(now_ms - ui->rec_down_ms) >= S1_LONG_PRESS_MS) {
                ui->rec_reset_fired = 1u;
                s1_midi_ctrl_panic(&ui->midi, &act->midi_out);
                s1_ui_hud(ui, "MIDI PANIC SENT", now_ms);
            }
        } else if (ui->rec_held && !(in->buttons & (1u << S1_BTN_REC))) {
            ui->rec_held = 0u;
            if (!ui->rec_reset_fired) {
                s1_ui_hud(ui, "HOLD REC FOR PANIC", now_ms);
            }
        }

        if (pressed & ((1u << S1_BTN_OCT_M) | (1u << S1_BTN_OCT_P))) {
            int8_t d = (pressed & (1u << S1_BTN_OCT_P)) ? 1 : -1;
            char msg[40];
            s1_midi_ctrl_turn_oct(&ui->midi, d, &act->midi_out, msg, sizeof(msg));
            s1_ui_hud(ui, msg, now_ms);
        }

        /* 27-Key Keyboard input: CHR (full 27 keys) or SCL (white keys + BK1..4 port + F#5 hold) */
        uint8_t ap = ui->midi.active_port & 3u;
        if (ui->midi.port[ap].cfg.key_mode == S1_MIDI_KEY_SCL) {
            if (k_press & (1u << S1_VOC_HOLD_KEY)) {
                s1_midi_ctrl_toggle_hold(&ui->midi, &act->midi_out);
                s1_ui_hud(ui, ui->midi.port[ap].hold_on ? "MIDI HOLD ON" : "MIDI HOLD OFF", now_ms);
            }
            uint8_t held_bk_cnt = 0u;
            for (uint8_t p = 0u; p < S1_MAX_CH; p++) {
                if (k_down & (1u << s1_ch_black_keys[p])) held_bk_cnt++;
            }
            if (held_bk_cnt == 0u) ui->midi_bk_used = 0u;
            for (uint8_t p = 0u; p < S1_MAX_CH; p++) {
                if (k_press & (1u << s1_ch_black_keys[p])) {
                    if (held_bk_cnt > 1u) {
                        s1_midi_ctrl_toggle_port_layer(&ui->midi, p, &act->midi_out);
                        ui->midi_bk_used = 1u;
                        char msg[40];
                        snprintf(msg, sizeof(msg), "P%u LAYER %s", (unsigned)(p + 1u),
                                 (ui->midi.target_mask & (1u << p)) ? "ON" : "OFF");
                        s1_ui_hud(ui, msg, now_ms);
                    } else if (!ui->midi_bk_used) {
                        s1_midi_ctrl_select_port(&ui->midi, p, &act->midi_out);
                        const char *nm = sys->midi_ports[p].name[0] ? sys->midi_ports[p].name : "EMPTY";
                        char msg[40];
                        snprintf(msg, sizeof(msg), "TARGET P%u: %s", (unsigned)(p + 1u), nm);
                        s1_ui_hud(ui, msg, now_ms);
                    }
                    break;
                }
            }
            s1_midi_ctrl_handle_keys(&ui->midi, k_down & 0x05AD5AD5u, prev_k & 0x05AD5AD5u,
                                     mix->song_root, mix->song_scale, &act->midi_out);
        } else {
            s1_midi_ctrl_handle_keys(&ui->midi, k_down, prev_k,
                                     mix->song_root, mix->song_scale, &act->midi_out);
        }

        /* Encoders in MIDI Mode: PRESETS=BPM, SELECT=Port Audio Vol, ALGO=Program Change, K1..4=CC/EDIT/ENV */
        if (in->enc[S1_ENC_PRESETS] != 0) {
            int d = (int)in->enc[S1_ENC_PRESETS];
            int step = (d >= 2 || d <= -2) ? (d * 2) : d;
            int nb = clamp_i((int)mix->bpm + step, (int)S1_BPM_MIN, (int)S1_BPM_MAX);
            mix->bpm = (uint16_t)nb;
            char msg[40];
            snprintf(msg, sizeof(msg), "BPM: %d", nb);
            s1_ui_hud(ui, msg, now_ms);
        }
        if (in->enc[S1_ENC_SELECT] != 0) {
            ap = ui->midi.active_port & 3u;
            if (mix->ch[ap].active) {
                int v = clamp_i((int)mix->ch[ap].level + s1_fader_delta(in->enc[S1_ENC_SELECT]), 0, 255);
                mix->ch[ap].level = (uint8_t)v;
                char msg[40];
                snprintf(msg, sizeof(msg), "CH%u LVL %u%%", (unsigned)(ap + 1u), (unsigned)((v * 100 + 100) / 200));
                s1_ui_hud(ui, msg, now_ms);
            } else {
                int v = clamp_i((int)mix->master_trim + s1_fader_delta(in->enc[S1_ENC_SELECT]), 0, 255);
                mix->master_trim = (uint8_t)v;
                char msg[40];
                snprintf(msg, sizeof(msg), "MST TRIM %u%%", (unsigned)((v * 100 + 100) / 200));
                s1_ui_hud(ui, msg, now_ms);
            }
        }
        if (in->enc[S1_ENC_ALGO] != 0) {
            char msg[40];
            s1_midi_ctrl_turn_pgm(&ui->midi, in->enc[S1_ENC_ALGO], now_ms, msg, sizeof(msg));
            s1_ui_hud(ui, msg, now_ms);
        }
        const uint8_t k_enc[S1_FX_PARAMS] = { S1_ENC_K1, S1_ENC_K2, S1_ENC_K3, S1_ENC_K4 };
        for (uint8_t p = 0u; p < S1_FX_PARAMS; p++) {
            int8_t d = in->enc[k_enc[p]];
            if (d == 0) continue;
            char msg[40];
            msg[0] = '\0';
            if (ui->env_held) {
                int v = clamp_i((int)mix->ch[p].level + s1_fader_delta(d), 0, 255);
                mix->ch[p].level = (uint8_t)v;
                snprintf(msg, sizeof(msg), "CH%u LVL %u%%", (unsigned)(p + 1u), (unsigned)((v * 100 + 100) / 200));
            } else if (ui->midi.edit_open) {
                uint8_t clk_chg = 0u;
                s1_midi_ctrl_turn_edit(&ui->midi, p, d, &act->midi_out, &clk_chg, msg, sizeof(msg));
                if (clk_chg) {
                    act->set_midi_clk_mask = 1u;
                    act->midi_clk_mask     = s1_midi_ctrl_clk_mask(&ui->midi);
                }
            } else {
                s1_midi_ctrl_turn_cc(&ui->midi, p, d, ui->midi_conn_mask, &act->midi_out, msg, sizeof(msg));
            }
            if (msg[0]) s1_ui_hud(ui, msg, now_ms);
        }
        return;
    }

    /* ---- Keyboard Input: Vocoder Mode (LFO) vs Normal Mixer/FX Mode ---- */
    if (ui->k_mode == S1_KMODE_VOC) {
        ui->eq_held = 0u;
        /* Black keys 1..4 select target input channel directly (never Master) */
        for (uint8_t ch = 0u; ch < S1_MAX_CH; ch++) {
            if (k_press & (1u << s1_ch_black_keys[ch])) {
                ui->selected_ch = (int8_t)ch;
                ui->held_ch     = -1;
                if (mix->voc_ch != (int8_t)ch) {
                    mix->voc_ch = (int8_t)ch;
                    s1_voc_reset_state(&mix->voc_st);
                }
                voc_sync_notes(ui, mix, k_down);
                char msg[40];
                snprintf(msg, sizeof(msg), "VOC -> CH%u", (unsigned)(ch + 1u));
                s1_ui_hud(ui, msg, now_ms);
                break;
            }
        }
        /* Rightmost black key toggles HOLD latch */
        if (k_press & (1u << S1_VOC_HOLD_KEY)) {
            ui->voc_hold = ui->voc_hold ? 0u : 1u;
            ui->voc_latch_wmask = ui->voc_hold ? extract_wkey_mask(k_down) : 0u;
            s1_ui_hud(ui, ui->voc_hold ? "VOC HOLD ON" : "VOC HOLD OFF", now_ms);
        }
        /* All 16 white keys play melody / chords */
        uint16_t press_w = extract_wkey_mask(k_press);
        uint16_t held_w  = extract_wkey_mask(k_down);
        if (press_w != 0u) {
            for (uint8_t w = 0u; w < S1_VOC_WHITE_KEYS; w++) {
                if (press_w & (uint16_t)(1u << w)) ui->voc_last_wkey = w;
            }
            if (ui->voc_hold) ui->voc_latch_wmask = held_w;
        }
        voc_sync_notes(ui, mix, k_down);
        ui->wk_held        = -1;
        ui->wk_reset_fired = 0u;
        ui->sc_held        = -1;
        ui->sc_store_fired = 0u;
    } else {
        /* ---- Hybrid Black Keys (Tap-to-Lock CH1..4 + Hold-to-Peek) ---- */
        int8_t cur_bk = -1;
        for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
            if (k_down & (1u << s1_ch_black_keys[ch])) {
                cur_bk = (int8_t)ch;
                break;
            }
        }

        if (cur_bk >= 0 && ui->held_ch != cur_bk) {
            /* Newly pressed Black Key */
            ui->held_ch            = cur_bk;
            ui->bk_down_ms         = now_ms;
            ui->bk_used_while_held = 0u;
        } else if (cur_bk < 0 && ui->held_ch >= 0) {
            /* Black Key released: short tap toggles latched channel; hold snaps back */
            int8_t released = ui->held_ch;
            uint32_t dur    = now_ms - ui->bk_down_ms;
            ui->held_ch = -1;
            if (!ui->bk_used_while_held && dur < S1_BK_HOLD_MS) {
                if (ui->selected_ch == released) {
                    ui->selected_ch = -1;
                    if (fx_is_ch_only(ui->focused_fx)) ui->focused_fx = S1_FX_LPF;
                    if (ui->k_mode == S1_KMODE_EDIT) ui->edit_page = 0u;
                    s1_ui_hud(ui, "SCOPE: MASTER", now_ms);
                } else {
                    ui->selected_ch = released;
                    char msg[40];
                    snprintf(msg, sizeof(msg), "SELECTED CH%d", (int)released + 1);
                    s1_ui_hud(ui, msg, now_ms);
                }
            }
        }
    }

    int8_t scope = s1_ui_active_scope(ui);
    bool rec_used_for_scene = false;

    if (ui->k_mode != S1_KMODE_VOC) {
        /* Track whether user interacted while holding a Black Key (turns it into momentary peek) */
        bool any_activity = (k_press != 0u) || (pressed != 0u);
        for (uint32_t e = 0; e < S1_ENC_COUNT; e++) {
            if (in->enc[e] != 0) any_activity = true;
        }
        if (ui->held_ch >= 0 && any_activity) {
            /* Don't count the Black Key's own initial press as activity */
            uint32_t bk_bit = 1u << s1_ch_black_keys[ui->held_ch];
            if ((k_press & ~bk_bit) != 0u || pressed != 0u ||
                in->enc[S1_ENC_K1] || in->enc[S1_ENC_K2] || in->enc[S1_ENC_K3] || in->enc[S1_ENC_K4] ||
                in->enc[S1_ENC_SELECT] || in->enc[S1_ENC_ALGO] || in->enc[S1_ENC_PRESETS]) {
                ui->bk_used_while_held = 1u;
            }
        }

        /* ---- White Keys (Focus FX for K1-K4 editing; Long-press >= 550 ms resets FX to 0%) ---- */
        int8_t cur_wk = -1;
        for (uint8_t fx = 0; fx < S1_FX_COUNT; fx++) {
            uint32_t bit = 1u << s1_fx_white_keys[fx];
            if (k_press & bit) {
                if (fx_is_ch_only(fx) && scope < 0) {
                    ui->selected_ch = pick_first_active_ch(mix);
                    scope = s1_ui_active_scope(ui);
                }
                ui->focused_fx     = fx;
                ui->k_mode         = S1_KMODE_FX;
                ui->env_held       = 0u;
                ui->wk_held        = (int8_t)fx;
                ui->wk_down_ms     = now_ms;
                ui->wk_reset_fired = 0u;
                char msg[40];
                if (scope >= 0) {
                    snprintf(msg, sizeof(msg), "CH%d FX: %s", (int)scope + 1, s1_fx_name(fx));
                } else {
                    snprintf(msg, sizeof(msg), "MST FX: %s", s1_fx_name(fx));
                }
                s1_ui_hud(ui, msg, now_ms);
                cur_wk = (int8_t)fx;
                break;
            }
        }
        if (cur_wk < 0 && ui->wk_held >= 0) {
            uint32_t bit = 1u << s1_fx_white_keys[ui->wk_held];
            if (k_down & bit) {
                if (!ui->wk_reset_fired && (uint32_t)(now_ms - ui->wk_down_ms) >= S1_LONG_PRESS_MS) {
                    ui->wk_reset_fired = 1u;
                    s1_mixer_reset_fx(mix, scope, (uint8_t)ui->wk_held);
                    char msg[40];
                    if (scope >= 0) {
                        snprintf(msg, sizeof(msg), "CH%d %s RESET", (int)scope + 1, s1_fx_tag((uint8_t)ui->wk_held));
                    } else {
                        snprintf(msg, sizeof(msg), "MST %s RESET", s1_fx_tag((uint8_t)ui->wk_held));
                    }
                    s1_ui_hud(ui, msg, now_ms);
                }
            } else {
                ui->wk_held        = -1;
                ui->wk_reset_fired = 0u;
            }
        }

        /* ---- F#5: direct three-band EQ for the current scope ----
         * Use a distinct knob mode, not EDIT page numbers: Master/CH pages
         * differ, and tap/hold scope changes must keep working in EQ mode.
         * A motionless long hold resets EQ like a white FX key; touching
         * another control cancels that reset gesture (never reset mid-edit).
         */
        const uint32_t eq_bit = 1u << S1_EQ_KEY;
        if (ui->screen == S1_SCR_MIXER && (k_press & eq_bit)) {
            ui->k_mode = S1_KMODE_EQ;
            ui->env_held = 0u;
            ui->edit_held = 0u;
            ui->wk_held = -1;
            ui->wk_reset_fired = 0u;
            ui->eq_held = 1u;
            ui->eq_scope = scope;
            ui->eq_down_ms = now_ms;
            char msg[40];
            if (scope < 0) snprintf(msg, sizeof(msg), "MST EQ");
            else snprintf(msg, sizeof(msg), "CH%d EQ", (int)scope + 1);
            s1_ui_hud(ui, msg, now_ms);
            if (pressed || (k_press & ~eq_bit)) ui->eq_held = 0u;
            for (uint8_t e = 0u; e < S1_ENC_COUNT; e++)
                if (in->enc[e]) ui->eq_held = 0u;
        } else if (ui->eq_held) {
            if (!(k_down & eq_bit) || ui->screen != S1_SCR_MIXER ||
                ui->k_mode != S1_KMODE_EQ || scope != ui->eq_scope || any_activity) {
                ui->eq_held = 0u;
            } else if ((uint32_t)(now_ms - ui->eq_down_ms) >= S1_LONG_PRESS_MS) {
                ui->eq_held = 0u;
                s1_mixer_reset_eq(scope < 0 ? &mix->master_eq : &mix->ch[scope].eq);
                char msg[40];
                if (scope < 0) snprintf(msg, sizeof(msg), "MST EQ RESET");
                else snprintf(msg, sizeof(msg), "CH%d EQ RESET", (int)scope + 1);
                s1_ui_hud(ui, msg, now_ms);
            }
        }

        /* ---- Black Keys 5..8: Direct CH1..CH4 Mute Toggles (without changing scope) ---- */
        for (uint8_t ch = 0u; ch < S1_MAX_CH; ch++) {
            if (k_press & (1u << s1_mute_black_keys[ch])) {
                mix->ch[ch].mute = mix->ch[ch].mute ? 0u : 1u;
                char msg[40];
                snprintf(msg, sizeof(msg), "CH%u %s",
                         (unsigned)(ch + 1u), mix->ch[ch].mute ? "MUTED" : "UNMUTED");
                s1_ui_hud(ui, msg, now_ms);
            }
        }

        /* ---- Black Keys 9..10: Quick Mix/FX Scenes (hold >= 550ms save, tap recall, REC+tap clear) ---- */
        int8_t cur_sc = -1;
        for (uint8_t s = 0u; s < S1_SCENE_COUNT; s++) {
            if (k_press & (1u << s1_scene_black_keys[s])) {
                if (in->buttons & (1u << S1_BTN_REC)) {
                    rec_used_for_scene    = true;
                    ui->rec_reset_fired   = 1u;
                    ui->scenes[s].valid   = 0u;
                    ui->scenes_dirty      = 1u;
                    if (ui->active_scene == (int8_t)s) ui->active_scene = -1;
                    char msg[40];
                    snprintf(msg, sizeof(msg), "SCENE %u CLEARED", (unsigned)(s + 1u));
                    s1_ui_hud(ui, msg, now_ms);
                    ui->sc_held        = -1;
                    ui->sc_store_fired = 0u;
                } else {
                    ui->sc_held        = (int8_t)s;
                    ui->sc_down_ms     = now_ms;
                    ui->sc_store_fired = 0u;
                }
                cur_sc = (int8_t)s;
                break;
            }
        }
        if (cur_sc < 0 && ui->sc_held >= 0) {
            uint8_t s = (uint8_t)ui->sc_held;
            uint32_t bit = 1u << s1_scene_black_keys[s];
            if (k_down & bit) {
                if (!ui->sc_store_fired && (uint32_t)(now_ms - ui->sc_down_ms) >= S1_LONG_PRESS_MS) {
                    ui->sc_store_fired = 1u;
                    s1_scene_capture(&ui->scenes[s], mix);
                    ui->scenes_dirty = 1u;
                    ui->active_scene = (int8_t)s;
                    char msg[40];
                    snprintf(msg, sizeof(msg), "SCENE %u SAVED", (unsigned)(s + 1u));
                    s1_ui_hud(ui, msg, now_ms);
                }
            } else {
                if (!ui->sc_store_fired) {
                    if (ui->scenes[s].valid) {
                        s1_scene_recall(&ui->scenes[s], mix);
                        ui->active_scene = (int8_t)s;
                        char msg[40];
                        snprintf(msg, sizeof(msg), "SCENE %u RECALLED", (unsigned)(s + 1u));
                        s1_ui_hud(ui, msg, now_ms);
                    } else {
                        char msg[40];
                        snprintf(msg, sizeof(msg), "HOLD TO SAVE S%u", (unsigned)(s + 1u));
                        s1_ui_hud(ui, msg, now_ms);
                    }
                }
                ui->sc_held        = -1;
                ui->sc_store_fired = 0u;
            }
        }
    }

    /* ---- ENV (4-Channel Levels: tap to toggle/latch, hold for momentary peek) ---- */
    if (pressed & (1u << S1_BTN_ENV)) {
        ui->env_held            = 1u;
        ui->env_down_ms         = now_ms;
        ui->env_used_while_held = 0u;
        ui->env_prev_mode       = ui->k_mode;
    } else if (ui->env_held && !(in->buttons & (1u << S1_BTN_ENV))) {
        uint32_t dur = now_ms - ui->env_down_ms;
        ui->env_held = 0u;
        if (!ui->env_used_while_held && dur < S1_BK_HOLD_MS) {
            if (ui->env_prev_mode == S1_KMODE_LEVELS) {
                ui->k_mode   = S1_KMODE_FX;
                s1_ui_hud(ui, "K1-4: FX EDIT", now_ms);
            } else {
                if (ui->env_prev_mode == S1_KMODE_VOC) voc_exit(ui, mix, S1_KMODE_LEVELS);
                ui->k_mode   = S1_KMODE_LEVELS;
                s1_ui_hud(ui, "K1-4: MIX LEVELS", now_ms);
            }
        } else {
            ui->k_mode   = ui->env_prev_mode;
        }
    }

    /* ---- FX Button (Return K1-K4 directly to last focused FX) ---- */
    if (pressed & (1u << S1_BTN_FX)) {
        if (ui->k_mode == S1_KMODE_VOC) voc_exit(ui, mix, S1_KMODE_FX);
        if (scope < 0 && fx_is_ch_only(ui->focused_fx)) ui->focused_fx = S1_FX_LPF;
        ui->k_mode   = S1_KMODE_FX;
        ui->env_held = 0u;
        char msg[40];
        if (scope >= 0) {
            snprintf(msg, sizeof(msg), "CH%d FX: %s", (int)scope + 1, s1_fx_name(ui->focused_fx));
        } else {
            snprintf(msg, sizeof(msg), "MST FX: %s", s1_fx_name(ui->focused_fx));
        }
        s1_ui_hud(ui, msg, now_ms);
    }

    /* ---- LFO Button = Toggle Channel Vocoder Mode ---- */
    if (pressed & (1u << S1_BTN_LFO)) {
        ui->env_held = 0u;
        if (ui->k_mode == S1_KMODE_VOC) {
            voc_exit(ui, mix, ui->voc_prev_mode);
            s1_ui_hud(ui, "VOCODER OFF", now_ms);
        } else {
            int8_t vch = (scope >= 0) ? scope : pick_first_active_ch(mix);
            ui->selected_ch     = vch;
            ui->held_ch         = -1;
            ui->wk_held         = -1;
            ui->voc_prev_mode   = ui->k_mode;
            ui->k_mode          = S1_KMODE_VOC;
            ui->voc_hold        = 0u;
            ui->voc_latch_wmask = 0u;
            ui->voc_last_wkey   = 0u;
            mix->voc_ch         = vch;
            s1_voc_reset_state(&mix->voc_st);
            voc_sync_notes(ui, mix, k_down);
            char msg[40];
            snprintf(msg, sizeof(msg), "CH%d VOCODER", (int)vch + 1);
            s1_ui_hud(ui, msg, now_ms);
        }
    }

    /* ---- Multi-Page EDIT Button (3 pages on Master & Channel; release advances, long-press resets current page) ---- */
    if (pressed & (1u << S1_BTN_EDIT)) {
        ui->edit_held        = 1u;
        ui->edit_down_ms     = now_ms;
        ui->edit_reset_fired = 0u;
        ui->env_held         = 0u;
        if (ui->k_mode != S1_KMODE_EDIT) {
            if (ui->k_mode == S1_KMODE_VOC) {
                voc_exit(ui, mix, S1_KMODE_LEVELS);
                ui->edit_prev_mode = S1_KMODE_LEVELS;
            } else {
                ui->edit_prev_mode = ui->k_mode;
            }
            ui->k_mode            = S1_KMODE_EDIT;
            ui->edit_page         = 0u;
            ui->edit_just_entered = 1u;
            if (scope >= 0) {
                char msg[40];
                snprintf(msg, sizeof(msg), "CH%d EDIT 1/3 KEY", (int)scope + 1);
                s1_ui_hud(ui, msg, now_ms);
            } else {
                s1_ui_hud(ui, "MST EDIT 1/3 KEY", now_ms);
            }
        } else {
            ui->edit_just_entered = 0u;
        }
    } else if (ui->edit_held && (in->buttons & (1u << S1_BTN_EDIT))) {
        if (!ui->edit_reset_fired && (uint32_t)(now_ms - ui->edit_down_ms) >= S1_LONG_PRESS_MS) {
            ui->edit_reset_fired = 1u;
            if (scope < 0) {
                if (ui->edit_page == 0u) {
                    mix->song_root   = 0u;
                    mix->song_scale  = S1_VOC_SCL_MAJ;
                    mix->master_lim  = 0u;
                    mix->master_mono = 0u;
                    s1_ui_hud(ui, "MST KEY RESET", now_ms);
                } else if (ui->edit_page == 1u) {
                    s1_mixer_reset_eq(&mix->master_eq);
                    s1_ui_hud(ui, "MST EQ RESET", now_ms);
                } else {
                    s1_mixer_reset_duck(&mix->duck);
                    s1_ui_hud(ui, "DUCKER RESET", now_ms);
                }
            } else if (ui->edit_page == 0u) {
                mix->ch[scope].voc.key_ovr = 0u;
                mix->ch[scope].voc.root    = 0u;
                mix->ch[scope].voc.scale   = S1_VOC_SCL_MAJ;
                mix->ch[scope].voc.octave  = 0;
                char msg[40];
                snprintf(msg, sizeof(msg), "CH%d KEY RESET", (int)scope + 1);
                s1_ui_hud(ui, msg, now_ms);
            } else if (ui->edit_page == 1u) {
                s1_mixer_reset_ch_in(&mix->ch[scope].in_cfg);
                char msg[40];
                snprintf(msg, sizeof(msg), "CH%d IN RESET", (int)scope + 1);
                s1_ui_hud(ui, msg, now_ms);
            } else {
                s1_mixer_reset_eq(&mix->ch[scope].eq);
                char msg[40];
                snprintf(msg, sizeof(msg), "CH%d EQ RESET", (int)scope + 1);
                s1_ui_hud(ui, msg, now_ms);
            }
        }
    } else if (ui->edit_held && !(in->buttons & (1u << S1_BTN_EDIT))) {
        ui->edit_held = 0u;
        if (!ui->edit_reset_fired && !ui->edit_just_entered) {
            if (ui->edit_page < 2u) {
                ui->edit_page++;
                char msg[40];
                if (scope >= 0) {
                    snprintf(msg, sizeof(msg), "CH%d EDIT %u/3 %s",
                             (int)scope + 1, (unsigned)(ui->edit_page + 1u),
                             (ui->edit_page == 1u) ? "IN" : "EQ");
                } else {
                    snprintf(msg, sizeof(msg), "MST EDIT %u/3 %s",
                             (unsigned)(ui->edit_page + 1u),
                             (ui->edit_page == 1u) ? "EQ" : "DUCK");
                }
                s1_ui_hud(ui, msg, now_ms);
            } else {
                ui->k_mode    = ui->edit_prev_mode;
                ui->edit_page = 0u;
                s1_ui_hud(ui, "EDIT EXIT", now_ms);
            }
        }
        ui->edit_just_entered = 0u;
    }

    /* ---- OCT- / OCT+: Vocoder Octave (in LFO) or FX Bypass & Smooth Master Fade ---- */
    if (ui->k_mode == S1_KMODE_VOC) {
        ui->octm_held = 0u;
        if (pressed & ((1u << S1_BTN_OCT_M) | (1u << S1_BTN_OCT_P))) {
            int8_t vch = (mix->voc_ch >= 0 && mix->voc_ch < (int8_t)S1_MAX_CH) ? mix->voc_ch : scope;
            if (vch >= 0) {
                int delta = (pressed & (1u << S1_BTN_OCT_P)) ? +1 : -1;
                int8_t oct = (int8_t)clamp_i((int)mix->ch[vch].voc.octave + delta, -1, 1);
                mix->ch[vch].voc.octave = oct;
                voc_sync_notes(ui, mix, k_down);
                char msg[40];
                snprintf(msg, sizeof(msg), "VOC OCT %+d", (int)oct);
                s1_ui_hud(ui, msg, now_ms);
            }
        }
    } else {
        if (pressed & (1u << S1_BTN_OCT_M)) {
            ui->octm_held    = 1u;
            ui->octm_down_ms = now_ms;
            ui->octm_scope   = scope;
            uint8_t prev     = (scope >= 0) ? mix->ch[scope].fx_bypass : mix->master_fx_bypass;
            uint8_t next     = prev ? 0u : 1u;
            ui->octm_prev_byp = prev;
            if (scope >= 0) mix->ch[scope].fx_bypass = next;
            else            mix->master_fx_bypass   = next;
            char msg[40];
            if (scope >= 0) snprintf(msg, sizeof(msg), "CH%d FX %s", (int)scope + 1, next ? "BYPASS" : "ON");
            else            snprintf(msg, sizeof(msg), "MST FX %s", next ? "BYPASS" : "ON");
            s1_ui_hud(ui, msg, now_ms);
        } else if (ui->octm_held && !(in->buttons & (1u << S1_BTN_OCT_M))) {
            ui->octm_held = 0u;
            if ((uint32_t)(now_ms - ui->octm_down_ms) >= S1_BK_HOLD_MS) {
                int8_t bsc = ui->octm_scope;
                if (bsc >= 0 && bsc < (int8_t)S1_MAX_CH) mix->ch[bsc].fx_bypass = ui->octm_prev_byp;
                else if (bsc < 0)                        mix->master_fx_bypass  = ui->octm_prev_byp;
                char msg[40];
                if (bsc >= 0) snprintf(msg, sizeof(msg), "CH%d FX %s", (int)bsc + 1, ui->octm_prev_byp ? "BYPASS" : "ON");
                else          snprintf(msg, sizeof(msg), "MST FX %s", ui->octm_prev_byp ? "BYPASS" : "ON");
                s1_ui_hud(ui, msg, now_ms);
            }
        }
        if (pressed & (1u << S1_BTN_OCT_P)) {
            mix->master_fade_out = mix->master_fade_out ? 0u : 1u;
            s1_ui_hud(ui, mix->master_fade_out ? "FADING OUT..." : "FADING IN...", now_ms);
        }
    }

    /* BPM Transport moved to global ARP hold above */

    /* ---- PLAY = Mute, SEL = Solo, REC = Reset active scope ---- */
    if (pressed & (1u << S1_BTN_PLAY)) {
        if (scope >= 0) {
            mix->ch[scope].mute = mix->ch[scope].mute ? 0u : 1u;
            char msg[40];
            snprintf(msg, sizeof(msg), "CH%d %s", (int)scope + 1, mix->ch[scope].mute ? "MUTED" : "UNMUTED");
            s1_ui_hud(ui, msg, now_ms);
        } else {
            mix->master_mute = mix->master_mute ? 0u : 1u;
            s1_ui_hud(ui, mix->master_mute ? "MASTER MUTED" : "MASTER ON", now_ms);
        }
    }
    /* ---- SEL: Master clears all solos; Channel tap toggles solo, hold clears all solos ---- */
    if (pressed & (1u << S1_BTN_SEL)) {
        if (scope < 0) {
            bool had = false;
            for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
                if (mix->ch[ch].solo) { mix->ch[ch].solo = 0u; had = true; }
            }
            if (had) s1_ui_hud(ui, "SOLOS CLEARED", now_ms);
            ui->sel_held = 0u;
        } else {
            ui->sel_held        = 1u;
            ui->sel_down_ms     = now_ms;
            ui->sel_clear_fired = 0u;
            ui->sel_scope       = scope;
        }
    } else if (ui->sel_held && (in->buttons & (1u << S1_BTN_SEL))) {
        if (!ui->sel_clear_fired && (uint32_t)(now_ms - ui->sel_down_ms) >= S1_LONG_PRESS_MS) {
            ui->sel_clear_fired = 1u;
            bool had = false;
            for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
                if (mix->ch[ch].solo) { mix->ch[ch].solo = 0u; had = true; }
            }
            s1_ui_hud(ui, had ? "SOLOS CLEARED" : "NO SOLOS", now_ms);
        }
    } else if (ui->sel_held && !(in->buttons & (1u << S1_BTN_SEL))) {
        ui->sel_held = 0u;
        if (!ui->sel_clear_fired && ui->sel_scope >= 0 && ui->sel_scope < (int8_t)S1_MAX_CH) {
            mix->ch[ui->sel_scope].solo = mix->ch[ui->sel_scope].solo ? 0u : 1u;
            char msg[40];
            snprintf(msg, sizeof(msg), "CH%d %s", (int)ui->sel_scope + 1,
                     mix->ch[ui->sel_scope].solo ? "SOLO ON" : "SOLO OFF");
            s1_ui_hud(ui, msg, now_ms);
        }
    }

    /* ---- REC: Hold >= 550 ms resets active scope (guards against accidental live taps) ---- */
    if (pressed & (1u << S1_BTN_REC)) {
        ui->rec_held        = 1u;
        ui->rec_down_ms     = now_ms;
        ui->rec_reset_fired = rec_used_for_scene ? 1u : 0u;
        if (!rec_used_for_scene) {
            s1_ui_hud(ui, "HOLD REC: RST...", now_ms);
        }
    } else if (ui->rec_held && (in->buttons & (1u << S1_BTN_REC))) {
        if (!ui->rec_reset_fired && (uint32_t)(now_ms - ui->rec_down_ms) >= S1_LONG_PRESS_MS) {
            ui->rec_reset_fired = 1u;
            if (scope >= 0) {
                s1_mixer_reset_channel(mix, (uint8_t)scope);
                if (ui->k_mode == S1_KMODE_VOC) voc_sync_notes(ui, mix, k_down);
                char msg[40];
                snprintf(msg, sizeof(msg), "CH%d RESET", (int)scope + 1);
                s1_ui_hud(ui, msg, now_ms);
            } else {
                for (uint8_t i = 0; i < S1_FX_COUNT; i++) {
                    s1_mixer_reset_fx(mix, -1, i);
                }
                mix->master_pan  = 0;
                mix->master_trim = 200u;
                mix->master_lim  = 0u;
                mix->master_mono = 0u;
                s1_mixer_reset_eq(&mix->master_eq);
                s1_mixer_reset_duck(&mix->duck);
                s1_ui_hud(ui, "MASTER RESET", now_ms);
            }
        }
    } else if (ui->rec_held && !(in->buttons & (1u << S1_BTN_REC))) {
        ui->rec_held = 0u;
        if (!ui->rec_reset_fired) {
            s1_ui_hud(ui, "HOLD REC TO RST", now_ms);
        }
    }

    /* ---- Encoders ----
     *   PRESETS   = Master BPM (40..240, accelerated on fast turns)
     *   SELECT    = Active scope Level (CH N level or Master Trim)
     *   ALGORITHM = Active scope Pan / Master Balance
     *   K1..K4    = 4 parameters of focused FX (or Anti-FB when EDIT active) */
    if (in->enc[S1_ENC_PRESETS] != 0) {
        int d = (int)in->enc[S1_ENC_PRESETS];
        int step = (d >= 2 || d <= -2) ? (d * 2) : d;
        int nb = clamp_i((int)mix->bpm + step, (int)S1_BPM_MIN, (int)S1_BPM_MAX);
        mix->bpm = (uint16_t)nb;
        char msg[40];
        snprintf(msg, sizeof(msg), "BPM: %d", nb);
        s1_ui_hud(ui, msg, now_ms);
    }

    s1_kmode_t km = s1_ui_active_kmode(ui);
    int8_t vch = (mix->voc_ch >= 0 && mix->voc_ch < (int8_t)S1_MAX_CH) ? mix->voc_ch : scope;

    if (in->enc[S1_ENC_SELECT] != 0) {
        if (km == S1_KMODE_VOC && vch >= 0) {
            int v = clamp_i((int)mix->ch[vch].voc.mix + (int)in->enc[S1_ENC_SELECT] * 16, 0, 255);
            mix->ch[vch].voc.mix = (uint8_t)v;
            char msg[40];
            snprintf(msg, sizeof(msg), "VOC MIX %u%%", (unsigned)((v * 100 + 127) / 255));
            s1_ui_hud(ui, msg, now_ms);
        } else if (scope >= 0) {
            int v = clamp_i((int)mix->ch[scope].level + s1_fader_delta(in->enc[S1_ENC_SELECT]), 0, 255);
            mix->ch[scope].level = (uint8_t)v;
            char msg[40];
            snprintf(msg, sizeof(msg), "CH%d LVL %u%%", (int)scope + 1, (unsigned)((v * 100 + 100) / 200));
            s1_ui_hud(ui, msg, now_ms);
        } else {
            int v = clamp_i((int)mix->master_trim + s1_fader_delta(in->enc[S1_ENC_SELECT]), 0, 255);
            mix->master_trim = (uint8_t)v;
            char msg[40];
            snprintf(msg, sizeof(msg), "MST TRIM %u%%", (unsigned)((v * 100 + 100) / 200));
            s1_ui_hud(ui, msg, now_ms);
        }
    }

    if (in->enc[S1_ENC_ALGO] != 0) {
        if (scope >= 0) {
            mix->ch[scope].pan = (int8_t)clamp_i((int)mix->ch[scope].pan + s1_pan_delta(in->enc[S1_ENC_ALGO]), -64, 64);
            char pbuf[12], msg[40];
            fmt_pan(mix->ch[scope].pan, pbuf, sizeof(pbuf));
            snprintf(msg, sizeof(msg), "CH%d PAN %s", (int)scope + 1, pbuf);
            s1_ui_hud(ui, msg, now_ms);
        } else {
            mix->master_pan = (int8_t)clamp_i((int)mix->master_pan + s1_pan_delta(in->enc[S1_ENC_ALGO]), -64, 64);
            char pbuf[12], msg[40];
            fmt_pan(mix->master_pan, pbuf, sizeof(pbuf));
            snprintf(msg, sizeof(msg), "MST BAL %s", pbuf);
            s1_ui_hud(ui, msg, now_ms);
        }
    }

    /* K1..K4 -> 4-ch Mix Levels (ENV), focused FX params (FX), direct EQ (F#5), EDIT pages, or Vocoder (LFO) */
    const uint8_t k_enc[S1_FX_PARAMS] = { S1_ENC_K1, S1_ENC_K2, S1_ENC_K3, S1_ENC_K4 };
    for (uint8_t p = 0; p < S1_FX_PARAMS; p++) {
        int8_t d = in->enc[k_enc[p]];
        if (d == 0) continue;
        if (ui->env_held) ui->env_used_while_held = 1u;
        if (km == S1_KMODE_VOC && vch >= 0) {
            s1_voc_cfg_t *vc = &mix->ch[vch].voc;
            char msg[40];
            if (p == 0u) {
                vc->carrier = (uint8_t)wrap_i((int)vc->carrier + (int)d, (int)S1_VOC_CAR_COUNT);
                snprintf(msg, sizeof(msg), "VOC CAR: %s", s1_voc_carrier_name(vc->carrier));
            } else if (p == 1u) {
                vc->formant = (int8_t)clamp_i((int)vc->formant + (int)d, -3, 3);
                snprintf(msg, sizeof(msg), "VOC FMT: %+d", (int)vc->formant);
            } else if (p == 2u) {
                vc->release = (uint8_t)clamp_i((int)vc->release + (int)d * 16, 0, 255);
                snprintf(msg, sizeof(msg), "VOC REL: %u%%",
                         (unsigned)(((int)vc->release * 100 + 127) / 255));
            } else {
                vc->chord = (uint8_t)wrap_i((int)vc->chord + (int)d, (int)S1_VOC_CHD_COUNT);
                snprintf(msg, sizeof(msg), "VOC CHD: %s", s1_voc_chord_name(vc->chord));
            }
            voc_sync_notes(ui, mix, k_down);
            s1_ui_hud(ui, msg, now_ms);
        } else if (km == S1_KMODE_EQ) {
            char msg[40];
            ui_edit_eq_knob(scope < 0 ? &mix->master_eq : &mix->ch[scope].eq,
                            p, d, scope, msg, sizeof(msg));
            s1_ui_hud(ui, msg, now_ms);
        } else if (km == S1_KMODE_EDIT) {
            char msg[40];
            if (scope < 0) {
                if (ui->edit_page == 0u) {
                    if (p == 0u) {
                        mix->song_root = (uint8_t)wrap_i((int)mix->song_root + (int)d, 12);
                        snprintf(msg, sizeof(msg), "SONG ROOT: %s", s1_voc_root_name(mix->song_root));
                    } else if (p == 1u) {
                        mix->song_scale = (uint8_t)wrap_i((int)mix->song_scale + (int)d, (int)S1_VOC_SCL_COUNT);
                        snprintf(msg, sizeof(msg), "SONG SCL: %s", s1_voc_scale_name(mix->song_scale));
                    } else if (p == 2u) {
                        mix->master_lim = (uint8_t)clamp_i((int)mix->master_lim + (int)d * 8, 0, 255);
                        snprintf(msg, sizeof(msg), "MST LIM: %u%%",
                                 (unsigned)(((int)mix->master_lim * 100 + 127) / 255));
                    } else {
                        mix->master_mono = mix->master_mono ? 0u : 1u;
                        snprintf(msg, sizeof(msg), "MST OUT: %s", mix->master_mono ? "MONO" : "ST");
                    }
                } else if (ui->edit_page == 1u) {
                    ui_edit_eq_knob(&mix->master_eq, p, d, scope, msg, sizeof(msg));
                } else {
                    if (p == 0u) {
                        mix->duck.src = (uint8_t)wrap_i((int)mix->duck.src + (int)d, (int)S1_MAX_CH + 1);
                        if (mix->duck.src == 0u) snprintf(msg, sizeof(msg), "DUCK SRC: OFF");
                        else snprintf(msg, sizeof(msg), "DUCK SRC: CH%u", (unsigned)mix->duck.src);
                    } else if (p == 1u) {
                        mix->duck.depth = (uint8_t)clamp_i((int)mix->duck.depth + (int)d * 8, 0, 255);
                        unsigned db = ((uint32_t)mix->duck.depth * 24u + 127u) / 255u;
                        snprintf(msg, sizeof(msg), db ? "DUCK DEP: -%udB" : "DUCK DEP: 0dB", db);
                    } else if (p == 2u) {
                        mix->duck.thresh = (uint8_t)clamp_i((int)mix->duck.thresh + (int)d * 8, 0, 255);
                        snprintf(msg, sizeof(msg), "DUCK THR: %u%%",
                                 (unsigned)(((int)mix->duck.thresh * 100 + 127) / 255));
                    } else {
                        mix->duck.rel = (uint8_t)clamp_i((int)mix->duck.rel + (int)d * 8, 0, 255);
                        char rbuf[10];
                        s1_duck_format_rel(mix->duck.rel, rbuf, sizeof(rbuf));
                        snprintf(msg, sizeof(msg), "DUCK REL: %s", rbuf);
                    }
                }
            } else if (ui->edit_page == 0u) {
                s1_voc_cfg_t *vc = &mix->ch[scope].voc;
                if (p == 0u) {
                    if (!vc->key_ovr) {
                        vc->root    = mix->song_root;
                        vc->scale   = mix->song_scale;
                        vc->key_ovr = 1u;
                    } else {
                        vc->key_ovr = 0u;
                    }
                    snprintf(msg, sizeof(msg), "CH%d KEY: %s", (int)scope + 1, vc->key_ovr ? "CH" : "GLB");
                } else if (p == 1u) {
                    if (!vc->key_ovr) {
                        vc->root    = mix->song_root;
                        vc->scale   = mix->song_scale;
                        vc->key_ovr = 1u;
                    }
                    vc->root = (uint8_t)wrap_i((int)vc->root + (int)d, 12);
                    snprintf(msg, sizeof(msg), "CH%d ROOT: %s", (int)scope + 1, s1_voc_root_name(vc->root));
                } else if (p == 2u) {
                    if (!vc->key_ovr) {
                        vc->root    = mix->song_root;
                        vc->scale   = mix->song_scale;
                        vc->key_ovr = 1u;
                    }
                    vc->scale = (uint8_t)wrap_i((int)vc->scale + (int)d, (int)S1_VOC_SCL_COUNT);
                    snprintf(msg, sizeof(msg), "CH%d SCL: %s", (int)scope + 1, s1_voc_scale_name(vc->scale));
                } else {
                    vc->octave = (int8_t)clamp_i((int)vc->octave + (int)d, -1, 1);
                    snprintf(msg, sizeof(msg), "CH%d RNG: %s", (int)scope + 1, s1_at_range_name(vc->octave));
                }
            } else if (ui->edit_page == 1u) {
                s1_ch_in_t *ic = &mix->ch[scope].in_cfg;
                if (p == 0u) {
                    ic->pre_db = (int8_t)clamp_i((int)ic->pre_db + (int)d, -12, 18);
                    snprintf(msg, sizeof(msg), "CH%d PRE: %+ddB", (int)scope + 1, (int)ic->pre_db);
                } else if (p == 1u) {
                    ic->in_mode = (uint8_t)wrap_i((int)ic->in_mode + (int)d, (int)S1_IN_MODE_COUNT);
                    snprintf(msg, sizeof(msg), "CH%d IN: %s", (int)scope + 1, s1_in_mode_name(ic->in_mode));
                } else if (p == 2u) {
                    ic->phase_inv = ic->phase_inv ? 0u : 1u;
                    snprintf(msg, sizeof(msg), "CH%d PHS: %s", (int)scope + 1, ic->phase_inv ? "INV" : "NRM");
                } else {
                    ic->low_cut = (uint8_t)wrap_i((int)ic->low_cut + (int)d, 4);
                    snprintf(msg, sizeof(msg), "CH%d LC: %s", (int)scope + 1, s1_low_cut_name(ic->low_cut));
                }
            } else {
                ui_edit_eq_knob(&mix->ch[scope].eq, p, d, scope, msg, sizeof(msg));
            }
            s1_ui_hud(ui, msg, now_ms);
        } else if (km == S1_KMODE_LEVELS) {
            int v = clamp_i((int)mix->ch[p].level + s1_fader_delta(d), 0, 255);
            mix->ch[p].level = (uint8_t)v;
            char msg[40];
            snprintf(msg, sizeof(msg), "CH%u LVL %u%%", (unsigned)(p + 1u), (unsigned)((v * 100 + 100) / 200));
            s1_ui_hud(ui, msg, now_ms);
        } else {
            if (scope < 0 && fx_is_ch_only(ui->focused_fx)) ui->focused_fx = S1_FX_LPF;
            s1_fx_slot_t *arr = s1_mixer_bus_fx(mix, scope);
            if (!arr) continue;
            bool discrete = (p == 1u && (ui->focused_fx == S1_FX_GATE || ui->focused_fx == S1_FX_TREM ||
                                         ui->focused_fx == S1_FX_KILL || ui->focused_fx == S1_FX_ECHO ||
                                         ui->focused_fx == S1_FX_STUT || ui->focused_fx == S1_FX_CHOIR));
            int delta = discrete ? ((int)d * 32) : s1_fader_delta(d);
            int v = clamp_i((int)arr[ui->focused_fx].p[p] + delta, 0, 255);
            arr[ui->focused_fx].p[p] = (uint8_t)v;
            char vbuf[16], msg[40];
            s1_fx_format_param(ui->focused_fx, p, (uint8_t)v, vbuf, sizeof(vbuf));
            if (scope >= 0) {
                snprintf(msg, sizeof(msg), "CH%d %s %s:%s",
                         (int)scope + 1, s1_fx_tag(ui->focused_fx), s1_fx_param_name(ui->focused_fx, p), vbuf);
            } else {
                snprintf(msg, sizeof(msg), "MST %s %s:%s",
                         s1_fx_tag(ui->focused_fx), s1_fx_param_name(ui->focused_fx, p), vbuf);
            }
            s1_ui_hud(ui, msg, now_ms);
        }
    }

    int8_t  final_scope = s1_ui_active_scope(ui);
    s1_kmode_t final_km = s1_ui_active_kmode(ui);
    mix->tuner_ch = (ui->screen == S1_SCR_MIXER &&
                     final_km == S1_KMODE_FX &&
                     ui->focused_fx == S1_FX_TUNE &&
                     final_scope >= 0)
                        ? final_scope
                        : -1;
}

void s1_ui_compute_leds(const s1_ui_t *ui, const s1_mixer_t *mix, uint32_t now_ms, s1_leds_t *leds) {
    if (!ui || !mix || !leds) return;
    memset(leds, 0, sizeof(*leds));

    int8_t scope = s1_ui_active_scope(ui);

    /* Screen indicator buttons */
    leds->btn[S1_BTN_HOME] = (ui->screen == S1_SCR_MIXER) ? 2u : 1u;
    if (ui->screen == S1_SCR_GLO) {
        leds->btn[S1_BTN_GLO] = 2u;
    } else if (ui->screen == S1_SCR_USB_TECH) {
        leds->btn[S1_BTN_GLO] = ((now_ms % 600u) < 350u) ? 2u : 1u;
    } else {
        leds->btn[S1_BTN_GLO] = 1u;
    }

    /* SEQ = MIDI Control screen toggle (0=no MIDI devs, 1=ready, 2=active);
     * ARP = Tap Tempo / Hold Clock Start-Stop (pulses on beat while running) */
    if (ui->screen == S1_SCR_MIDI) {
        leds->btn[S1_BTN_SEQ] = 2u;
    } else {
        leds->btn[S1_BTN_SEQ] = ui->midi_conn_mask ? 1u : 0u;
    }
    if (mix->bpm_running) {
        leds->btn[S1_BTN_ARP] = ((mix->beat_phase >> 22) == 0u) ? 2u : 1u;
    } else {
        leds->btn[S1_BTN_ARP] = 1u;
    }
    leds->btn[S1_BTN_SAVE] = ui->save_dirty ? 2u : 1u;

    if (ui->screen == S1_SCR_MIDI) {
        uint8_t ap = ui->midi.active_port & 3u;
        const s1_midi_port_t *mp = &ui->midi.port[ap];
        leds->btn[S1_BTN_OCT_M] = (mp->cfg.oct < 0) ? 2u : 1u;
        leds->btn[S1_BTN_OCT_P] = (mp->cfg.oct > 0) ? 2u : 1u;
        leds->btn[S1_BTN_ENV]   = ui->env_held ? 2u : 1u;
        leds->btn[S1_BTN_EDIT]  = ui->midi.edit_open ? 2u : 1u;
        leds->btn[S1_BTN_FX]    = (!ui->midi.edit_open && !ui->env_held) ? 2u : 1u;
        leds->btn[S1_BTN_LFO]   = 0u;
        leds->btn[S1_BTN_PLAY]  = 0u;
        leds->play_green        = mp->hold_on ? 2u : 1u;
        leds->btn[S1_BTN_SEL]   = ui->midi.layer_all ? 2u : 1u;
        leds->btn[S1_BTN_REC]   = (ui->rec_held && !ui->rec_reset_fired) ? 2u : 1u;

        uint32_t act_k = s1_midi_ctrl_active_key_mask(&ui->midi, ui->prev_keys,
                                                      mix->song_root, mix->song_scale);
        if (mp->cfg.key_mode == S1_MIDI_KEY_SCL) {
            for (uint8_t p = 0u; p < S1_MAX_CH; p++) {
                uint8_t k = s1_ch_black_keys[p];
                if (ui->midi.target_mask & (1u << p))      leds->key[k] = 2u;
                else if (ui->midi_conn_mask & (1u << p))   leds->key[k] = 1u;
                else                                       leds->key[k] = 0u;
            }
            leds->key[S1_VOC_HOLD_KEY] = mp->hold_on ? 2u : 1u;
            s1_voc_cfg_t tmp_v;
            s1_voc_cfg_default(&tmp_v);
            tmp_v.root  = mix->song_root;
            tmp_v.scale = mix->song_scale;
            for (uint8_t w = 0u; w < S1_VOC_WHITE_KEYS; w++) {
                uint8_t k = s1_voc_white_keys[w];
                if (act_k & (1u << k))              leds->key[k] = 2u;
                else if (s1_voc_is_root_wkey(&tmp_v, w)) leds->key[k] = 1u;
                else                                leds->key[k] = 0u;
            }
        } else {
            leds->key[7]  = 1u; /* C4 landmark */
            leds->key[19] = 1u; /* C5 landmark */
            for (uint8_t k = 0u; k < S1_KEY_COUNT; k++) {
                if (act_k & (1u << k)) leds->key[k] = 2u;
            }
        }
        return;
    }

    if (ui->screen == S1_SCR_GLO) {
        leds->btn[S1_BTN_OCT_M] = 1u;
        leds->btn[S1_BTN_OCT_P] = 1u;
    } else if (ui->k_mode == S1_KMODE_VOC) {
        int8_t vch = (mix->voc_ch >= 0 && mix->voc_ch < (int8_t)S1_MAX_CH) ? mix->voc_ch : scope;
        int8_t oct = (vch >= 0) ? mix->ch[vch].voc.octave : 0;
        leds->btn[S1_BTN_OCT_M] = (oct < 0) ? 2u : 1u;
        leds->btn[S1_BTN_OCT_P] = (oct > 0) ? 2u : 1u;
    } else {
        bool sc_byp = (scope >= 0) ? (mix->ch[scope].fx_bypass != 0u) : (mix->master_fx_bypass != 0u);
        leds->btn[S1_BTN_OCT_M] = sc_byp ? 2u : 1u;
        bool fading = (mix->master_fade_q20 > 0 && mix->master_fade_q20 < (1 << 20));
        if (fading) {
            leds->btn[S1_BTN_OCT_P] = ((now_ms % 400u) < 200u) ? 2u : 1u;
        } else {
            leds->btn[S1_BTN_OCT_P] = (mix->master_fade_out || mix->master_fade_q20 == 0) ? 2u : 1u;
        }
    }

    /* K1..K4 mode indicator buttons (ENV = Levels, FX = Focused FX, EDIT = Song/Ch setup, LFO = Vocoder) */
    s1_kmode_t km = s1_ui_active_kmode(ui);
    leds->btn[S1_BTN_ENV]  = (km == S1_KMODE_LEVELS) ? 2u : 1u;
    leds->btn[S1_BTN_FX]   = (km == S1_KMODE_FX)     ? 2u : 1u;
    leds->btn[S1_BTN_EDIT] = (km == S1_KMODE_EDIT)   ? 2u : 1u;
    leds->btn[S1_BTN_LFO]  = (ui->k_mode == S1_KMODE_VOC) ? 2u : 1u;

    /* Mute (PLAY: green=active, red=muted) and Solo (SEL) reflect active scope */
    bool scope_muted = (scope >= 0)
                           ? (mix->ch[scope].mute != 0u)
                           : (mix->master_mute != 0u || !mix->dac_enabled);
    if (scope_muted) {
        leds->btn[S1_BTN_PLAY] = 2u; /* red LED */
        leds->play_green       = 0u;
    } else {
        leds->btn[S1_BTN_PLAY] = 0u;
        leds->play_green       = 2u; /* green LED */
    }

    bool solo_lit = false;
    if (scope >= 0) {
        solo_lit = (mix->ch[scope].solo != 0u);
    } else {
        for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
            if (mix->ch[ch].solo) solo_lit = true;
        }
    }
    leds->btn[S1_BTN_SEL] = solo_lit ? 2u : 1u;
    leds->btn[S1_BTN_REC] = (ui->rec_held && !ui->rec_reset_fired) ? 2u : 1u;

    /* First 4 Black Keys = Inputs CH1..CH4:
     * - unplugged: 0 (no glow)
     * - plugged in idle: 1 (faint glow)
     * - active scope (held or tap-selected): 2 (full bright glow) */
    for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
        uint8_t k = s1_ch_black_keys[ch];
        if (scope == (int8_t)ch) {
            leds->key[k] = 2u;
        } else if (mix->ch[ch].active) {
            leds->key[k] = 1u;
        } else {
            leds->key[k] = 0u;
        }
    }

    if (ui->k_mode == S1_KMODE_VOC) {
        /* Vocoder Keyboard: rightmost black key = HOLD (1 dim / 2 latched);
         * 16 white keys = root hints (1 dim) + playing notes/chords (2 bright) */
        leds->key[S1_VOC_HOLD_KEY] = ui->voc_hold ? 2u : 1u;
        uint16_t held_w = extract_wkey_mask(ui->prev_keys);
        uint16_t act_w  = ui->voc_hold ? (ui->voc_latch_wmask | held_w) : held_w;
        uint8_t vch = (mix->voc_ch >= 0 && mix->voc_ch < (int8_t)S1_MAX_CH)
                          ? (uint8_t)mix->voc_ch : 0u;
        s1_voc_cfg_t eff_v = s1_mixer_eff_voc(mix, vch);
        for (uint8_t w = 0u; w < S1_VOC_WHITE_KEYS; w++) {
            uint8_t k = s1_voc_white_keys[w];
            if (act_w & (uint16_t)(1u << w)) {
                leds->key[k] = 2u;
            } else if (s1_voc_is_root_wkey(&eff_v, w)) {
                leds->key[k] = 1u;
            } else {
                leds->key[k] = 0u;
            }
        }
    } else {
        /* All 16 White Keys = FX status & K1..K4 focus on active scope (selected/held CH or Master):
         * - enabled (p[0] > 0) & focused in FX mode: pulse 2 <-> 1 (400 ms bright, 200 ms dim)
         * - enabled (p[0] > 0) & unfocused: solid 2 (full bright)
         * - disabled (0%) & focused in FX mode: blink 1 <-> 0 (300 ms dim, 300 ms off)
         * - off otherwise: 0 */
        uint16_t active_fx = s1_mixer_bus_fx_mask(mix, scope);
        uint8_t eff_focus = (scope < 0 && fx_is_ch_only(ui->focused_fx))
                                ? (uint8_t)S1_FX_LPF : ui->focused_fx;
        uint32_t phase = now_ms % 600u;
        for (uint8_t fx = 0; fx < S1_FX_COUNT; fx++) {
            uint8_t k = s1_fx_white_keys[fx];
            if (scope < 0 && fx_is_ch_only(fx)) {
                leds->key[k] = 0u;
            } else if (km == S1_KMODE_FX && fx == eff_focus) {
                if (active_fx & S1_FX_BIT(fx)) {
                    leds->key[k] = (phase < 400u) ? 2u : 1u;
                } else {
                    leds->key[k] = (phase < 300u) ? 1u : 0u;
                }
            } else if (active_fx & S1_FX_BIT(fx)) {
                leds->key[k] = 2u;
            } else {
                leds->key[k] = 0u;
            }
        }

        /* Rightmost black key is available on Mixer; bright while EQ is focused.
         * Vocoder and MIDI branches retain their original HOLD/note behavior. */
        if (ui->screen == S1_SCR_MIXER)
            leds->key[S1_EQ_KEY] = (km == S1_KMODE_EQ) ? 2u : 1u;

        /* Black keys 5..8 = Direct CH1..CH4 Mute toggles (2=muted, 1=active unmuted, 0=unplugged) */
        for (uint8_t ch = 0u; ch < S1_MAX_CH; ch++) {
            uint8_t k = s1_mute_black_keys[ch];
            if (mix->ch[ch].mute) {
                leds->key[k] = 2u;
            } else if (mix->ch[ch].active) {
                leds->key[k] = 1u;
            } else {
                leds->key[k] = 0u;
            }
        }

        /* Black keys 9..10 = Quick Mix/FX Scenes (0=empty, 1=stored/modified, 2=active match) */
        for (uint8_t s = 0u; s < S1_SCENE_COUNT; s++) {
            uint8_t k = s1_scene_black_keys[s];
            if (!ui->scenes[s].valid) {
                leds->key[k] = 0u;
            } else if (ui->active_scene == (int8_t)s && s1_scene_matches(&ui->scenes[s], mix)) {
                leds->key[k] = 2u;
            } else {
                leds->key[k] = 1u;
            }
        }
    }
}

/* Vertical counterpart of s1_meter: retain the original quasi-log response,
 * green/yellow/red gradient and peak-hold threshold. Low levels grow upwards. */
static void render_vertical_meter(uint16_t *fb, int x, int y, int w, int h,
                                  uint16_t value, uint16_t hold, uint16_t bg) {
    uint32_t v = value;
    uint32_t lifted = (v < 8192u) ? (v * 2u) : (16384u + ((v - 8192u) * 2u) / 3u);
    if (lifted > 32767u) lifted = 32767u;
    int fill = (int)((lifted * (uint32_t)h) / 32767u);
    if (v > 96u && fill < 2) fill = 2;
    int mid = (h * 65) / 100;
    int hi_span = h - mid;
    /* One-pixel frame outside the full meter range, including at silence.
     * Keep the existing interior dimensions, gradient and peak mapping. */
    s1_rect(fb, x - 1, y - 1, w + 2, h + 2, s1_rgb(104, 122, 132));
    s1_fill(fb, x, y, w, h, bg);
    for (int dy = 0; dy < fill; dy++) {
        uint8_t r, g, b;
        if (dy <= mid) {
            int t = (dy * 255) / mid;
            r = (uint8_t)(40 + ((215 * t) >> 8));
            g = (uint8_t)(232 - ((8 * t) >> 8));
            b = (uint8_t)(120 - ((72 * t) >> 8));
        } else {
            int t = ((dy - mid) * 255) / hi_span;
            r = 255u;
            g = (uint8_t)(224 - ((168 * t) >> 8));
            b = (uint8_t)(48 + ((8 * t) >> 8));
        }
        s1_fill(fb, x, y + h - 1 - dy, w, 1, s1_rgb(r, g, b));
    }
    if (hold > 512u) {
        v = hold;
        lifted = (v < 8192u) ? (v * 2u) : (16384u + ((v - 8192u) * 2u) / 3u);
        if (lifted > 32767u) lifted = 32767u;
        int py = (int)((lifted * (uint32_t)h) / 32767u);
        if (py < 2) py = 2;
        uint16_t col = (v >= 28000u) ? s1_rgb(255, 76, 76) : s1_rgb(245, 250, 248);
        s1_fill(fb, x, y + h - py, w, 2, col);
    }
}

/* Two columns of eight tags, in the original FX order. */
static void render_fx_tag_columns(uint16_t *fb, int x, int y, uint16_t fx_mask,
                                  bool bus_active, bool is_focused_bus, uint8_t focused_fx,
                                  bool hide_fx_focus, bool is_master, bool fx_bypass) {
    uint16_t c_on   = fx_bypass ? s1_rgb(152, 112, 55) : s1_rgb(64, 255, 72);
    uint16_t c_off  = bus_active ? s1_rgb(108, 132, 142) : s1_rgb(68, 82, 90);
    uint16_t c_na   = s1_rgb(48, 58, 64);
    uint16_t c_line = s1_rgb(100, 210, 210);
    for (uint8_t fx = 0; fx < S1_FX_COUNT; fx++) {
        int tx = x + (int)(fx / 8u) * 13;
        int ty = y + (int)(fx % 8u) * 9;
        if (is_master && fx_is_ch_only(fx)) {
            s1_text(fb, tx, ty, s1_fx_tag(fx), c_na, 1);
            continue;
        }
        bool on = bus_active && ((fx_mask & S1_FX_BIT(fx)) != 0u);
        bool foc = is_focused_bus && !hide_fx_focus && (focused_fx == fx);
        s1_text(fb, tx, ty, s1_fx_tag(fx), on ? c_on : c_off, 1);
        if (foc) s1_fill(fb, tx, ty + 7, 11, 1, on ? c_on : c_line);
    }
}

/* Center text within a strip/cell without changing the original bitmap font. */
static void mixer_center_text(uint16_t *fb, int x, int y, int w,
                              const char *str, uint16_t col, int scale) {
    size_t len = strlen(str);
    if (len == 0u) return;
    int tw = ((int)len * 6 - 1) * scale;
    if (tw > w) {
        scale = 1;
        tw = (int)len * 6 - 1;
    }
    /* All current callers supply bounded strings; avoid spilling into the next strip. */
    char clipped[40];
    if (tw > w) {
        size_t n = (size_t)((w + 1) / 6);
        if (n >= sizeof(clipped)) n = sizeof(clipped) - 1u;
        memcpy(clipped, str, n);
        clipped[n] = '\0';
        str = clipped;
        tw = (int)n * 6 - 1;
    }
    s1_text(fb, x + (w - tw) / 2, y, str, col, scale);
}

/* Three columns of two-character status badges; at most nine fit. */
static void mixer_status_badge(uint16_t *fb, int x, int y, unsigned *index,
                               const char *tag, uint16_t bg, uint16_t fg) {
    unsigned i = (*index)++;
    if (i >= 9u) return;
    int bx = x + (int)(i % 3u) * 14;
    int by = y + (int)(i / 3u) * 8;
    s1_fill(fb, bx, by, 13, 7, bg);
    mixer_center_text(fb, bx, by, 13, tag, fg, 1);
}

/* Dedicated EQ tag below the meters, never competing with dynamic status
 * badges. Flat = muted text; nonflat = green; focused = cyan background. */
static void mixer_eq_tag(uint16_t *fb, int x, const s1_eq_cfg_t *eq,
                         bool focused, bool bus_active) {
    bool active = eq->low_db != 0 || eq->mid_db != 0 || eq->hi_db != 0;
    uint16_t dark = s1_rgb(8, 12, 16);
    uint16_t col = focused ? s1_rgb(80, 210, 255) :
                   active && bus_active ? s1_rgb(40, 220, 175) :
                   s1_rgb(104, 122, 132);
    if (focused) {
        s1_fill(fb, x + 3, 153, 14, 8, col);
        mixer_center_text(fb, x + 3, 153, 14, "EQ", dark, 1);
    } else {
        mixer_center_text(fb, x + 3, 153, 14, "EQ", col, 1);
    }
}

/* Separate knob ID, parameter name and value. White text is used throughout;
 * a tiny color marker preserves the existing semantic state cues. */
static void mixer_param_cell(uint16_t *fb, int x, int y, unsigned knob,
                             const char *cell, uint16_t col) {
    char label[16], kid[8];
    const char *sep = strchr(cell, ':');
    const char *val = sep ? sep + 1 : cell;
    while (*val == ' ') val++;
    int n = sep ? (int)(sep - cell) : 0;
    if (n > 8) n = 8;
    snprintf(label, sizeof(label), "%.*s", n, cell);
    snprintf(kid, sizeof(kid), "K%u", knob);
    uint16_t white = s1_rgb(255, 255, 255);
    if (col != s1_rgb(235, 248, 244)) s1_fill(fb, x + 5, y + 2, 3, 3, col);
    mixer_center_text(fb, x, y, 54, kid, white, 1);
    int ls = (strlen(label) <= 4u) ? 2 : 1;
    mixer_center_text(fb, x, y + (ls == 2 ? 10 : 13), 54, label, white, ls);
    int vs = (strlen(val) <= 4u) ? 2 : 1;
    mixer_center_text(fb, x, y + (vs == 2 ? 28 : 31), 54, val, white, vs);
}

/* EQ controls retain full-size numbers even at +/-12 dB, with explicit
 * units next to the number in a smaller font. All four live values are
 * read from the selected bus every frame, independent of the HUD. */
static void mixer_eq_cell(uint16_t *fb, int x, int y, uint8_t p,
                          const s1_eq_cfg_t *eq, uint16_t fg, uint16_t acc) {
    static const char *const names[4] = { "LOW", "MID", "FREQ", "HIGH" };
    char kid[8], value[10];
    const char *unit = "dB";
    int gain = 0;
    if (p == 2u) {
        s1_eq_format_frq(eq->mid_frq, value, sizeof(value));
        size_t n = strlen(value);
        if (n > 0u) {
            unit = (value[n - 1u] == 'K') ? "kHz" : "Hz";
            value[n - 1u] = '\0';
        }
    } else {
        gain = (p == 0u) ? eq->low_db : (p == 1u) ? eq->mid_db : eq->hi_db;
        snprintf(value, sizeof(value), "%+d", gain);
    }
    snprintf(kid, sizeof(kid), "K%u", (unsigned)p + 1u);
    const uint16_t white = s1_rgb(255, 255, 255);
    if (p != 2u && gain != 0) s1_fill(fb, x + 5, y + 2, 3, 3, acc);
    mixer_center_text(fb, x, y, 54, kid, white, 1);
    mixer_center_text(fb, x, y + 10, 54, names[p], white, 2);
    int vw = ((int)strlen(value) * 6 - 1) * 2;
    int uw = (int)strlen(unit) * 6 - 1;
    int vx = x + (54 - vw - 2 - uw) / 2;
    s1_text(fb, vx, y + 28, value, white, 2);
    s1_text(fb, vx + vw + 2, y + 35, unit, fg, 1);
}

/* Top status bar connectivity icons + BPM + active channel count */
static void render_top_status_bar(const s1_ui_t *ui, uint16_t *fb, const s1_mixer_t *mix,
                                  const s1_sched_t *sched, const s1_sys_status_t *sys,
                                  uint32_t now_ms) {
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

    /* Brand */
    s1_text(fb, 4, 7, "SUM", fg, 1);
    s1_text(fb, 22, 7, "-1", col_amber, 1);
    if (ui->save_dirty) {
        s1_fill(fb, 35, 6, 2, 2, col_amber);
    }

    /* Active scope pill (MID, MST, or CH1..4) */
    int8_t scope = s1_ui_active_scope(ui);
    if (ui->screen == S1_SCR_MIDI) {
        s1_fill(fb, 38, 4, 24, 13, col_cyan);
        s1_text(fb, 41, 7, "MID", s1_rgb(10, 14, 16), 1);
    } else if (scope >= 0) {
        char pill[8];
        snprintf(pill, sizeof(pill), "CH%d", (int)scope + 1);
        s1_fill(fb, 38, 4, 24, 13, col_amber);
        s1_text(fb, 41, 7, pill, s1_rgb(10, 14, 16), 1);
    } else {
        s1_fill(fb, 38, 4, 24, 13, s1_rgb(22, 62, 58));
        s1_text(fb, 41, 7, "MST", col_green, 1);
    }

    /* Compact BPM badge (x=66..104) */
    {
        char bbuf[10];
        snprintf(bbuf, sizeof(bbuf), "%3uB", (unsigned)mix->bpm);
        uint16_t bc = mix->bpm_running ? col_green : col_off;
        s1_text(fb, 66, 7, bbuf, bc, 1);
        if (mix->bpm_running && (mix->beat_phase >> 22) == 0u) {
            s1_fill(fb, 92, 8, 4, 4, col_amber);
        }
    }

    /* 1. USB icon (2x: x=112..125, y=4..17) */
    if (sys->usb_in_host) {
        static const uint8_t k_usb_host[7] = { 0x08u, 0x1Cu, 0x2Au, 0x08u, 0x1Cu, 0x1Cu, 0x08u };
        uint16_t uc = (sched->n > 0u) ? col_green : col_amber;
        s1_icon_2x(fb, 112, 4, k_usb_host, 7, 7, uc);
    } else {
        static const uint8_t k_usb_dev[7] = { 0x08u, 0x1Cu, 0x08u, 0x2Au, 0x2Au, 0x1Cu, 0x08u };
        uint16_t uc = sys->usb_dev_conn ? col_cyan : col_blue;
        s1_icon_2x(fb, 112, 4, k_usb_dev, 7, 7, uc);
    }

    /* 2. Wi-Fi icon (2x: x=132..145, y=6..15) */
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

    /* 3. Bluetooth icon (2x: x=153..162, y=4..17) */
    {
        static const uint8_t k_bt[7] = { 0x04u, 0x06u, 0x15u, 0x0Eu, 0x15u, 0x06u, 0x04u };
        uint16_t bc = !sys->ble_enabled ? col_off :
                      sys->ble_connected ? col_cyan : col_blue;
        s1_icon_2x(fb, 153, 4, k_bt, 5, 7, bc);
    }

    /* 4. Battery indicator (x=172..191, y=5..16) */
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

    int8_t scope = s1_ui_active_scope(ui);
    s1_kmode_t km = s1_ui_active_kmode(ui);
    bool hide_fx_focus = (km != S1_KMODE_FX);
    bool eq_focus = (km == S1_KMODE_EQ ||
                     (km == S1_KMODE_EDIT && ui->edit_page == (scope < 0 ? 1u : 2u)));

    s1_fill(fb, 0, 0, S1_FB_W, S1_FB_H, bg);
    render_top_status_bar(ui, fb, mix, sched, sys, now_ms);

    /* Five 46px vertical strips, Master first. Header remains unchanged.
     * Meter/FX body: y=57..128, status area: y=130..160. */
    bool any_solo = false;
    for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
        if (mix->ch[ch].active && mix->ch[ch].solo) any_solo = true;
    }
    {
        int x = 2;
        bool sel = (scope < 0);
        bool muted = (mix->master_mute != 0u || !mix->dac_enabled);
        s1_fill(fb, x, 24, 46, 139, s1_rgb(13, 28, 30));
        s1_rect(fb, x, 24, 46, 139, muted ? red : (sel ? acc : brd_on));
        mixer_center_text(fb, x + 2, 29, 42, "MASTER", sel ? acc : fg, 1);
        char vbuf[12];
        snprintf(vbuf, sizeof(vbuf), "%u%%", (unsigned)(((int)mix->master_vol * 100 + 127) / 255));
        mixer_center_text(fb, x + 2, 40, 42, vbuf, fg, 1);
        s1_text(fb, x + 4, 49, "L", acc, 1);
        s1_text(fb, x + 11, 49, "R", acc, 1);
        render_vertical_meter(fb, x + 4, 57, 5, 71, mix->master_peak_l, mix->master_hold_l, m_bg);
        render_vertical_meter(fb, x + 11, 57, 5, 71, mix->master_peak_r, mix->master_hold_r, m_bg);
        uint8_t mst_foc = fx_is_ch_only(ui->focused_fx) ? (uint8_t)S1_FX_LPF : ui->focused_fx;
        render_fx_tag_columns(fb, x + 19, 57, s1_mixer_bus_fx_mask(mix, -1), true, sel,
                              mst_foc, hide_fx_focus, true, mix->master_fx_bypass != 0u);
        unsigned n = 0u;
        if (muted) mixer_status_badge(fb, x + 3, 130, &n, "MU", red, bg);
        else if (!sys->usb_in_host) mixer_status_badge(fb, x + 3, 130, &n, "PC", cyan, bg);
        if (mix->master_fx_bypass) mixer_status_badge(fb, x + 3, 130, &n, "BP", amber, bg);
        if (mix->duck.src > 0u && mix->duck_active) mixer_status_badge(fb, x + 3, 130, &n, "DK", amber, bg);
        if (mix->master_fade_out || mix->master_fade_q20 < (1 << 20))
            mixer_status_badge(fb, x + 3, 130, &n, "FD", cyan, bg);
        if (mix->master_clip) mixer_status_badge(fb, x + 3, 130, &n, "CL", red, fg);
        if (mix->master_mono) mixer_status_badge(fb, x + 3, 130, &n, "MO", cyan, bg);
        if (mix->master_lim > 0u) mixer_status_badge(fb, x + 3, 130, &n, "LM", acc, bg);
        mixer_eq_tag(fb, x, &mix->master_eq, sel && eq_focus, true);
        if (ui->active_scene >= 0 && ui->active_scene < (int8_t)S1_SCENE_COUNT &&
            s1_scene_matches(&ui->scenes[ui->active_scene], mix)) {
            char stag[4];
            snprintf(stag, sizeof(stag), "S%d", (int)ui->active_scene + 1);
            mixer_status_badge(fb, x + 3, 130, &n, stag, amber, bg);
        }
    }
    for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
        int x = 2 + ((int)ch + 1) * 47;
        const s1_mix_ch_t *mc = &mix->ch[ch];
        bool active = (mc->active != 0u);
        bool sel = (scope == (int8_t)ch);
        bool solo_dimmed = (active && any_solo && !mc->solo);
        uint16_t brd = sel ? amber : (active ? (solo_dimmed ? brd_off : brd_on) : brd_off);
        s1_fill(fb, x, 24, 46, 139, active ? card_on : card_off);
        s1_rect(fb, x, 24, 46, 139, brd);
        if (sel) s1_rect(fb, x + 1, 25, 44, 137, amber);
        uint16_t badge_bg = !active ? s1_rgb(28, 34, 40) :
                            sel ? amber : mc->mute ? red : mc->solo ? cyan :
                            solo_dimmed ? s1_rgb(44, 58, 66) : acc;
        uint16_t badge_fg = !active ? grey : (solo_dimmed && !sel && !mc->mute ? dim : s1_rgb(10, 14, 16));
        char cnum[8];
        snprintf(cnum, sizeof(cnum), "CH%u", (unsigned)(ch + 1u));
        s1_fill(fb, x + 11, 27, 24, 10, badge_bg);
        mixer_center_text(fb, x + 11, 29, 24, cnum, badge_fg, 1);
        uint16_t text_col = sel ? amber : (solo_dimmed ? dim : fg);
        if (active) {
            char vbuf[12], pbuf[8], hdr[16];
            unsigned pct = (unsigned)(((int)mc->level * 100 + 100) / 200);
            snprintf(vbuf, sizeof(vbuf), "%u%%", pct);
            mixer_center_text(fb, x + 2, 40, 42, vbuf, text_col, 1);
            fmt_pan(mc->pan, pbuf, sizeof(pbuf));
            mixer_center_text(fb, x + 19, 49, 25, pbuf, text_col, 1);
            s1_text(fb, x + 4, 49, "L", dim, 1);
            s1_text(fb, x + 11, 49, "R", dim, 1);
            render_vertical_meter(fb, x + 4, 57, 5, 71, mc->peak_l, mc->peak_hold_l, m_bg);
            render_vertical_meter(fb, x + 11, 57, 5, 71, mc->peak_r, mc->peak_hold_r, m_bg);
            uint32_t rate = mc->src_rate;
            uint8_t nch = sched->occupied[ch] ? sched->cfg[ch].channels : 2u;
            if (rate < 100000u)
                snprintf(hdr, sizeof(hdr), "%u.%uK%uC", (unsigned)(rate / 1000u),
                         (unsigned)((rate % 1000u) / 100u), (unsigned)nch);
            else
                snprintf(hdr, sizeof(hdr), "%uK%uC", (unsigned)(rate / 1000u), (unsigned)nch);
            mixer_center_text(fb, x + 2, 129, 42, hdr, solo_dimmed ? dim : fg, 1);
            unsigned n = 0u;
            if (mc->mute) mixer_status_badge(fb, x + 3, 137, &n, "M", red, bg);
            if (mc->solo) mixer_status_badge(fb, x + 3, 137, &n, "S", cyan, bg);
            if (mix->voc_ch == (int8_t)ch)
                mixer_status_badge(fb, x + 3, 137, &n, "VC", s1_rgb(120, 46, 175), fg);
            if (mc->clip > 0u) mixer_status_badge(fb, x + 3, 137, &n, "C", red, fg);
            if (mc->fx_bypass) mixer_status_badge(fb, x + 3, 137, &n, "BP", amber, bg);

            if (mc->in_cfg.pre_db != 0 || mc->in_cfg.in_mode != 0u ||
                mc->in_cfg.phase_inv != 0u || mc->in_cfg.low_cut != 0u)
                mixer_status_badge(fb, x + 3, 137, &n, "IN", cyan, bg);
        } else {
            render_vertical_meter(fb, x + 4, 57, 5, 71, 0u, 0u, s1_rgb(20, 24, 28));
            render_vertical_meter(fb, x + 11, 57, 5, 71, 0u, 0u, s1_rgb(20, 24, 28));
            if (sys->midi_ports[ch].connected) {
                const char *nm = sys->midi_ports[ch].name[0] ? sys->midi_ports[ch].name : "DEV";
                char line[8];
                mixer_center_text(fb, x + 2, 129, 42, "MIDI", cyan, 1);
                snprintf(line, sizeof(line), "%.7s", nm);
                mixer_center_text(fb, x + 2, 137, 42, line, cyan, 1);
                if (strlen(nm) > 7u) {
                    snprintf(line, sizeof(line), "%.3s", nm + 7);
                    mixer_center_text(fb, x + 2, 145, 42, line, cyan, 1);
                }
                if (!(sel && eq_focus))
                    mixer_center_text(fb, x + 2, 153, 42, "SEQ:CTL", dim, 1);
            } else {
                mixer_center_text(fb, x + 2, 129, 42, "UNPLUG", grey, 1);
            }
        }
        if (active || !sys->midi_ports[ch].connected || (sel && eq_focus))
            mixer_eq_tag(fb, x, &mc->eq, sel && eq_focus, active);
        render_fx_tag_columns(fb, x + 19, 57, s1_mixer_bus_fx_mask(mix, (int8_t)ch),
                              active, sel, ui->focused_fx, hide_fx_focus, false,
                              active && mc->fx_bypass != 0u);
    }

    /* ---- Bottom Live K1-K4 Parameter Panel (y=164..237, h=74) ---- */
    {
        int py = 164;
        bool hud_on = (ui->hud_msg[0] != '\0' && (int32_t)(ui->hud_until_ms - now_ms) > 0);
        uint16_t mag = s1_rgb(210, 120, 255);
        uint16_t strip_brd = (km == S1_KMODE_VOC) ? mag :
                             (km == S1_KMODE_EDIT || km == S1_KMODE_EQ) ? cyan :
                             (km == S1_KMODE_LEVELS || hud_on) ? acc : brd_on;
        s1_fill(fb, 6, py, 228, 74, s1_rgb(13, 24, 28));
        s1_rect(fb, 6, py, 228, 74, strip_brd);

        int8_t vch = (mix->voc_ch >= 0 && mix->voc_ch < (int8_t)S1_MAX_CH) ? mix->voc_ch : 0;
        uint8_t disp_fx = (scope < 0 && fx_is_ch_only(ui->focused_fx))
                              ? (uint8_t)S1_FX_LPF : ui->focused_fx;
        char title[24];
        uint16_t title_col = amber;
        if (km == S1_KMODE_VOC) {
            snprintf(title, sizeof(title), "CH%d VOC", (int)vch + 1);
            title_col = mag;
        } else if (km == S1_KMODE_LEVELS) {
            snprintf(title, sizeof(title),
                     (ui->env_held && ui->k_mode != S1_KMODE_LEVELS) ? "LEVELS (HOLD)" : "MIX LEVELS");
            title_col = acc;
        } else if (km == S1_KMODE_EQ) {
            if (scope < 0) snprintf(title, sizeof(title), "MASTER EQ");
            else snprintf(title, sizeof(title), "CH%d EQ", (int)scope + 1);
            title_col = cyan;
        } else if (km == S1_KMODE_EDIT) {
            bool eq_page = (scope < 0) ? (ui->edit_page == 1u) : (ui->edit_page == 2u);
            if (scope < 0) {
                snprintf(title, sizeof(title), eq_page ? "MST EQ %u/3" : "MST EDIT %u/3",
                         (unsigned)(ui->edit_page + 1u));
            } else {
                snprintf(title, sizeof(title), eq_page ? "CH%d EQ %u/3" : "CH%d EDIT %u/3",
                         (int)scope + 1, (unsigned)(ui->edit_page + 1u));
            }
            title_col = cyan;
        } else if (scope >= 0) {
            snprintf(title, sizeof(title), "CH%d %s", (int)scope + 1, s1_fx_name(disp_fx));
        } else {
            snprintf(title, sizeof(title), "MST %s", s1_fx_name(disp_fx));
        }
        s1_text(fb, 10, py + 3, title, title_col, strlen(title) <= 18u ? 2 : 1);

        if (hud_on) {
            mixer_center_text(fb, 10, py + 19, 220, ui->hud_msg, fg, 1);
        } else if (km == S1_KMODE_VOC) {
            s1_voc_cfg_t eff = s1_mixer_eff_voc(mix, (uint8_t)vch);
            char vinfo[28];
            unsigned mpct = (unsigned)(((int)eff.mix * 100 + 127) / 255);
            if (eff.octave != 0) {
                snprintf(vinfo, sizeof(vinfo), "%s %s %+d %s:%u%%",
                         s1_voc_root_name(eff.root), s1_voc_scale_name(eff.scale),
                         (int)eff.octave, ui->voc_hold ? "HLD" : "MIX", mpct);
            } else {
                snprintf(vinfo, sizeof(vinfo), "%s %s %s:%u%%",
                         s1_voc_root_name(eff.root), s1_voc_scale_name(eff.scale),
                         ui->voc_hold ? "HLD" : "MIX", mpct);
            }
            s1_text(fb, 10, py + 19, vinfo, ui->voc_hold ? amber : dim, 1);
        } else if (km == S1_KMODE_FX && scope >= 0 && disp_fx == S1_FX_TUNE) {
            const s1_mix_ch_t *mc = &mix->ch[scope];
            s1_voc_cfg_t eff = s1_mixer_eff_voc(mix, (uint8_t)scope);
            const char *rname = s1_voc_root_name(eff.root);
            const char *sname = s1_voc_scale_name(eff.scale);
            char tinfo[28];
            uint16_t tcol = dim;
            bool voiced = (mc->at_st.voiced && mc->at_st.last_target_midi > 0u);
            int tx = 10;
            if (voiced) {
                int cents = clamp_i((int)mc->at_st.last_cents, -50, 50);
                s1_fill(fb, 10, py + 20, 44, 5, s1_rgb(20, 32, 38));
                s1_fill(fb, 32, py + 19, 1, 7, dim);
                int nx = 10 + ((cents + 50) * 41) / 100;
                uint16_t ncol = (cents >= -5 && cents <= 5) ? acc : amber;
                s1_fill(fb, nx, py + 20, 3, 5, ncol);
                tx = 60;
            }
            if (mc->fx[S1_FX_TUNE].p[0] > 0u) {
                if (voiced) {
                    char nbuf[8];
                    s1_at_format_note(mc->at_st.last_target_midi, nbuf, sizeof(nbuf));
                    int cents = (int)mc->at_st.last_cents;
                    snprintf(tinfo, sizeof(tinfo), "%s %s %s%+dc", rname, sname, nbuf, cents);
                    tcol = (cents >= -10 && cents <= 10) ? acc : amber;
                } else {
                    snprintf(tinfo, sizeof(tinfo), "%s %s %s (EDT)",
                             rname, sname, s1_at_range_name(eff.octave));
                }
            } else if (voiced) {
                char nbuf[8];
                s1_at_format_note(mc->at_st.last_target_midi, nbuf, sizeof(nbuf));
                int cents = (int)mc->at_st.last_cents;
                snprintf(tinfo, sizeof(tinfo), "TUNER %s %+dc", nbuf, cents);
                tcol = (cents >= -5 && cents <= 5) ? acc : amber;
            } else {
                snprintf(tinfo, sizeof(tinfo), "TUNER READY (%s)", s1_at_range_name(eff.octave));
            }
            s1_text(fb, tx, py + 19, tinfo, tcol, 1);
        } else if (km == S1_KMODE_FX && scope >= 0 && disp_fx == S1_FX_CHOIR) {
            const s1_mix_ch_t *mc = &mix->ch[scope];
            s1_voc_cfg_t eff = s1_mixer_eff_voc(mix, (uint8_t)scope);
            const char *rname = s1_voc_root_name(eff.root);
            const char *sname = s1_voc_scale_name(eff.scale);
            const char *vname = s1_cho_voicing_name((uint8_t)(mc->fx[S1_FX_CHOIR].p[1] >> 5));
            char cinfo[28];
            snprintf(cinfo, sizeof(cinfo), "%s %s %s (EDT)", rname, sname, vname);
            s1_text(fb, 10, py + 19, cinfo, (mc->fx[S1_FX_CHOIR].p[0] > 0u) ? acc : dim, 1);
        } else if (km == S1_KMODE_EQ) {
            s1_text(fb, 10, py + 19, "F#5:EQ HOLD:RST", dim, 1);
        } else if (km == S1_KMODE_EDIT) {
            s1_text(fb, 10, py + 19, "EDIT:PG HOLD:RST", dim, 1);
        } else {
            const char *hint = (km == S1_KMODE_LEVELS) ? "FX/KEY:FX EDIT" : "HOLD KEY:RST";
            s1_text(fb, 10, py + 19, hint, dim, 1);
        }

        /* Four live K1..K4 cells with separate large labels and values. */
        for (uint8_t p = 0; p < S1_FX_PARAMS; p++) {
            int kx = 8 + (int)p * 56;
            if (p > 0u) s1_fill(fb, kx - 1, py + 29, 1, 43, brd_off);
            char vbuf[12], cell[16];
            if (km == S1_KMODE_VOC) {
                const s1_voc_cfg_t *vc = &mix->ch[vch].voc;
                if (p == 0u)      snprintf(cell, sizeof(cell), "CAR:%s", s1_voc_carrier_name(vc->carrier));
                else if (p == 1u) snprintf(cell, sizeof(cell), "FMT:%+d", (int)vc->formant);
                else if (p == 2u) snprintf(cell, sizeof(cell), "REL:%u%%",
                                           (unsigned)(((int)vc->release * 100 + 127) / 255));
                else              snprintf(cell, sizeof(cell), "CH:%s",  s1_voc_chord_name(vc->chord));
                mixer_param_cell(fb, kx, py + 29, (unsigned)p + 1u, cell, (p == 0u) ? mag : fg);
                continue;
            }
            if (km == S1_KMODE_EQ) {
                mixer_eq_cell(fb, kx, py + 29, p,
                              scope < 0 ? &mix->master_eq : &mix->ch[scope].eq, fg, acc);
                continue;
            }
            if (km == S1_KMODE_EDIT) {
                if (scope < 0) {
                    if (ui->edit_page == 0u) {
                        if (p == 0u)      snprintf(cell, sizeof(cell), "RT:%s", s1_voc_root_name(mix->song_root));
                        else if (p == 1u) snprintf(cell, sizeof(cell), "SC:%s", s1_voc_scale_name(mix->song_scale));
                        else if (p == 2u) snprintf(cell, sizeof(cell), "LIM:%u%%",
                                                   (unsigned)(((int)mix->master_lim * 100 + 127) / 255));
                        else              snprintf(cell, sizeof(cell), "OUT:%s", mix->master_mono ? "MNO" : "ST");
                        mixer_param_cell(fb, kx, py + 29, (unsigned)p + 1u, cell, (p < 2u) ? cyan : fg);
                    } else if (ui->edit_page == 1u) {
                        mixer_eq_cell(fb, kx, py + 29, p, &mix->master_eq, fg, acc);
                    } else {
                        uint16_t dcol = fg;
                        if (p == 0u) {
                            if (mix->duck.src == 0u) snprintf(cell, sizeof(cell), "SRC:OFF");
                            else { snprintf(cell, sizeof(cell), "SRC:CH%u", (unsigned)mix->duck.src); dcol = acc; }
                        } else if (p == 1u) {
                            unsigned db = ((uint32_t)mix->duck.depth * 24u + 127u) / 255u;
                            if (db == 0u) snprintf(cell, sizeof(cell), "DEP:0dB");
                            else          snprintf(cell, sizeof(cell), "DEP:-%ud", db);
                        } else if (p == 2u) {
                            snprintf(cell, sizeof(cell), "THR:%u%%",
                                     (unsigned)(((int)mix->duck.thresh * 100 + 127) / 255));
                        } else {
                            char rbuf[10];
                            s1_duck_format_rel(mix->duck.rel, rbuf, sizeof(rbuf));
                            snprintf(cell, sizeof(cell), "REL:%s", rbuf);
                        }
                        mixer_param_cell(fb, kx, py + 29, (unsigned)p + 1u, cell, dcol);
                    }
                } else if (ui->edit_page == 0u) {
                    s1_voc_cfg_t eff = s1_mixer_eff_voc(mix, (uint8_t)scope);
                    if (p == 0u)      snprintf(cell, sizeof(cell), "LNK:%s", eff.key_ovr ? "CH" : "GLB");
                    else if (p == 1u) snprintf(cell, sizeof(cell), "RT:%s",  s1_voc_root_name(eff.root));
                    else if (p == 2u) snprintf(cell, sizeof(cell), "SC:%s",  s1_voc_scale_name(eff.scale));
                    else              snprintf(cell, sizeof(cell), "RNG:%s", s1_at_range_name(eff.octave));
                    mixer_param_cell(fb, kx, py + 29, (unsigned)p + 1u, cell, (p == 0u) ? cyan : fg);
                } else if (ui->edit_page == 1u) {
                    const s1_ch_in_t *ic = &mix->ch[scope].in_cfg;
                    if (p == 0u)      snprintf(cell, sizeof(cell), "PRE:%+d", (int)ic->pre_db);
                    else if (p == 1u) snprintf(cell, sizeof(cell), "IN:%s",   s1_in_mode_name(ic->in_mode));
                    else if (p == 2u) snprintf(cell, sizeof(cell), "PHS:%s",  ic->phase_inv ? "INV" : "NRM");
                    else              snprintf(cell, sizeof(cell), "LC:%s",   s1_low_cut_name(ic->low_cut));
                    mixer_param_cell(fb, kx, py + 29, (unsigned)p + 1u, cell, (p == 0u && ic->pre_db != 0) ? acc : fg);
                } else {
                    mixer_eq_cell(fb, kx, py + 29, p, &mix->ch[scope].eq, fg, acc);
                }
                continue;
            }
            if (km == S1_KMODE_LEVELS) {
                unsigned pct = (unsigned)(((int)mix->ch[p].level * 100 + 100) / 200);
                snprintf(cell, sizeof(cell), "C%u:%3u%%", (unsigned)(p + 1u), pct);
                uint16_t lc = mix->ch[p].mute ? red : (mix->ch[p].active ? acc : grey);
                mixer_param_cell(fb, kx, py + 29, (unsigned)p + 1u, cell, lc);
                continue;
            }
            uint8_t val = 0u;
            const char *pname = "---";
            {
                const s1_fx_slot_t *arr = (scope >= 0) ? mix->ch[scope].fx : mix->master_fx;
                val   = arr[disp_fx].p[p];
                pname = s1_fx_param_name(disp_fx, p);
                s1_fx_format_param(disp_fx, p, val, vbuf, sizeof(vbuf));
            }
            snprintf(cell, sizeof(cell), "%s:%s", pname, vbuf);
            uint16_t kc = (p == 0u) ? ((val > 0u) ? acc : amber) : fg;
            mixer_param_cell(fb, kx, py + 29, (unsigned)p + 1u, cell, kc);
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
    render_top_status_bar(ui, fb, mix, sched, sys, now_ms);

    char line[48];
    const char *mname = (sched->mode == S1_POLL_BULK_EMU) ? "BULK-EMU" : "ISO";
    snprintf(line, sizeof(line), "USB %s  POLL:%s  MIDI:%u",
             sys->usb_in_host ? "HOST" : "DEV", mname, (unsigned)sys->midi_out_cnt);
    s1_text(fb, 8, 28, line, acc, 1);

    snprintf(line, sizeof(line), "HUB:%uP PRB:%u TXN:%u/S LOAD:%u%%",
             (unsigned)sys->hub_ports, (unsigned)sys->probed,
             (unsigned)sched->txns_per_s, (unsigned)s1_bus_load_pct(sched));
    s1_text(fb, 8, 40, line, fg, 1);

    for (uint8_t i = 0; i < S1_MAX_CH; i++) {
        int y = 54 + (int)i * 34;
        s1_fill(fb, 6, y, 228, 30, card);
        s1_rect(fb, 6, y, 228, 30, sched->occupied[i] ? s1_rgb(34, 82, 80) : s1_rgb(28, 36, 42));
        if (sched->occupied[i]) {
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

    snprintf(line, sizeof(line), "ISR:%uUS AUD:%uUS ERR:%s",
             (unsigned)sys->isr_max_us, (unsigned)sys->alnk_max_us,
             sys->usb_err ? sys->usb_err : "OK");
    s1_text(fb, 8, 194, line, (sys->isr_overruns > 0u) ? red : dim, 1);

    snprintf(line, sizeof(line), "WIFI:%s  FW:%s",
             sys->wifi_ip_str ? sys->wifi_ip_str : "OFF",
             sys->version ? sys->version : "SUM1");
    s1_text(fb, 8, 206, line, dim, 1);

    bool hud_on = (ui->hud_msg[0] != '\0' && (int32_t)(ui->hud_until_ms - now_ms) > 0);
    s1_fill(fb, 6, 219, 228, 17, s1_rgb(14, 34, 32));
    if (hud_on) {
        int hx = (S1_FB_W - (int)strlen(ui->hud_msg) * 6) / 2;
        if (hx < 10) hx = 10;
        s1_text(fb, hx, 224, ui->hud_msg, amber, 1);
    } else {
        s1_text(fb, 36, 224, "GLO / HOME: RETURN TO MIXER", acc, 1);
    }
}

/* SUM-1 GLO Settings & Connectivity screen */
static void render_glo_screen(const s1_ui_t *ui, uint16_t *fb, const s1_mixer_t *mix,
                              const s1_sched_t *sched, const s1_sys_status_t *sys,
                              uint32_t now_ms) {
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
    {
        const char *ver = (sys->version && sys->version[0]) ? sys->version : "0.4.0";
        char vtag[16];
        snprintf(vtag, sizeof(vtag), (ver[0] == 'v' || ver[0] == 'V') ? "%.12s" : "v%.12s", ver);
        s1_text(fb, 44, 8, vtag, acc, 1);
        int hdr_x = 44 + (int)(strlen(vtag) + 1u) * 6;
        if (hdr_x > 118) hdr_x = 118;
        s1_text(fb, hdr_x, 8, "SETTINGS", cyan, 1);
    }

    char bat[16];
    snprintf(bat, sizeof(bat), "BAT %u%%", (unsigned)sys->battery_pct);
    s1_text(fb, 176, 8, bat, acc, 1);

    /* ---- Always-Visible Reachable Endpoints Strip ---- */
    s1_fill(fb, 7, 25, 226, 48, card);
    s1_rect(fb, 7, 25, 226, 48, s1_rgb(32, 68, 66));

    char line[48];
    if (sys->usb_in_host) {
        snprintf(line, sizeof(line), "USB:  HOST (%uCH %uMIDI)",
                 (unsigned)sched->n, (unsigned)sys->midi_out_cnt);
        s1_text(fb, 12, 30, line, (sched->n > 0u) ? acc : fg, 1);
        s1_text(fb, 194, 30, (sched->n > 0u) ? "[ON]" : "[--]", (sched->n > 0u) ? acc : dim, 1);
    } else if (sys->ncm_ready) {
        s1_text(fb, 12, 30, "USB:  192.168.8.1 (NCM)", cyan, 1);
        s1_text(fb, 194, 30, "[PC]", cyan, 1);
    } else {
        s1_text(fb, 12, 30, "USB:  DEVICE (PC/MIDI)", sys->usb_dev_conn ? cyan : fg, 1);
        s1_text(fb, 194, 30, sys->usb_dev_conn ? "[PC]" : "[--]", sys->usb_dev_conn ? cyan : dim, 1);
    }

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
    } else if (sys->wifi_link == S1_WST_AP_ACTIVE || sys->wifi_link == S1_WST_CONNECTED) {
        snprintf(line, sizeof(line), "WIFI: %.16s sum1.local",
                 (sys->wifi_ip_str && sys->wifi_ip_str[0]) ? sys->wifi_ip_str : "192.168.4.1");
        s1_text(fb, 12, 44, line, acc, 1);
    } else {
        snprintf(line, sizeof(line), "WIFI: %.24s",
                 (sys->wifi_ip_str && sys->wifi_ip_str[0]) ? sys->wifi_ip_str : "STARTING...");
        s1_text(fb, 12, 44, line, amber, 1);
    }

    if (!sys->ble_enabled) {
        s1_text(fb, 12, 58, "BLE:  OFF (RF SAVING)", dim, 1);
        s1_text(fb, 194, 58, "[--]", dim, 1);
    } else {
        const char *bname = (sys->ble_name && sys->ble_name[0]) ? sys->ble_name : "SUM-1";
        snprintf(line, sizeof(line), "BLE:  %.18s", bname);
        s1_text(fb, 12, 58, line, sys->ble_connected ? cyan : fg, 1);
        s1_text(fb, 194, 58, sys->ble_connected ? "[ON]" : "[ADV]", sys->ble_connected ? cyan : acc, 1);
    }

    /* ---- 7 Navigable Settings Rows ---- */
    const char *role_val = (sys->usb_role == S1_USB_ROLE_AUTO) ? "AUTO (HOST)" :
                           (sys->usb_role == S1_USB_ROLE_HOST) ? "HOST ONLY" : "DEVICE (PC)";
    const char *poll_val = (sched->mode == S1_POLL_BULK_EMU) ? "BULK-EMU" : "ISO";
    const char *wifi_val =
        (sys->wifi_mode == S1_WIFI_OFF)    ? "OFF" :
        (sys->wifi_mode == S1_WIFI_SOFTAP) ? "SOFTAP" :
        (sys->wifi_link == S1_WST_FAILED)  ? "STA (ERR!)" :
        (sys->wifi_link == S1_WST_JOINING) ? "STA (JOIN...)" : "STA (OK)";
    const char *ble_val  = !sys->ble_enabled ? "OFF" :
                           sys->ble_connected ? "CONNECTED" : "ADV";
    const char *dac_val  = mix->dac_enabled ? "ON (3.5MM)" : "MUTED";
    const char *mclk_val = sys->midi_clk_on ? "ON (24PPQN)" : "OFF";

    const char *labels[S1_GLO_COUNT] = {
        "USB ROLE", "USB POLL", "USB RESCAN", "WIFI", "BLE MIDI", "DAC OUT", "MIDI CLK"
    };
    const char *vals[S1_GLO_COUNT] = {
        role_val, poll_val, "PRESS SEL >", wifi_val, ble_val, dac_val, mclk_val
    };

    for (uint8_t i = 0; i < S1_GLO_COUNT; i++) {
        int ry = 75 + (int)i * 15;
        bool is_sel = (i == ui->glo_sel);
        if (is_sel) {
            s1_fill(fb, 7, ry, 226, 14, selbg);
            s1_fill(fb, 7, ry, 3, 14, acc);
            s1_text(fb, 13, ry + 3, ">", amber, 1);
        }
        s1_text(fb, 22, ry + 3, labels[i], is_sel ? fg : dim, 1);
        uint16_t vc = is_sel ? amber : fg;
        if (i == S1_GLO_WIFI && sys->wifi_mode == S1_WIFI_STA && sys->wifi_link == S1_WST_FAILED) {
            vc = red;
        } else if (!is_sel && i == S1_GLO_WIFI && sys->wifi_mode == S1_WIFI_STA && sys->wifi_link == S1_WST_CONNECTED) {
            vc = acc;
        } else if (!is_sel && i == S1_GLO_BLE) {
            vc = !sys->ble_enabled ? dim : (sys->ble_connected ? cyan : acc);
        } else if (!is_sel && ((i == S1_GLO_WIFI && sys->wifi_mode == S1_WIFI_OFF) ||
                               (i == S1_GLO_DAC_OUT && !mix->dac_enabled) ||
                               (i == S1_GLO_MIDI_CLK && !sys->midi_clk_on))) {
            vc = dim;
        }
        s1_text(fb, 108, ry + 3, vals[i], vc, 1);
    }

    /* ---- Live Diagnostic Footer ---- */
    snprintf(line, sizeof(line), "HUB:%uP CH:%u BPM:%u ISR:%uUS",
             (unsigned)sys->hub_ports, (unsigned)sched->n,
             (unsigned)mix->bpm, (unsigned)sys->isr_max_us);
    s1_text(fb, 10, 183, line, fg, 1);

    snprintf(line, sizeof(line), "FW:%s  RSSI:%ddBm",
             sys->version ? sys->version : "SUM1", (int)sys->wifi_rssi);
    s1_text(fb, 10, 195, line, dim, 1);

    /* ---- Bottom Control Hint Bar (or active HUD banner) ---- */
    bool hud_on = (ui->hud_msg[0] != '\0' && (int32_t)(ui->hud_until_ms - now_ms) > 0);
    s1_fill(fb, 3, 214, 234, 22, s1_rgb(14, 34, 32));
    if (hud_on) {
        int hx = (S1_FB_W - (int)strlen(ui->hud_msg) * 6) / 2;
        if (hx < 8) hx = 8;
        s1_text(fb, hx, 221, ui->hud_msg, amber, 1);
    } else {
        s1_text(fb, 12, 221, "PRE/K1:NAV SEL/OCT:SET GLO:USB", acc, 1);
    }
}

static void render_midi_screen(const s1_ui_t *ui, uint16_t *fb, const s1_mixer_t *mix,
                               const s1_sched_t *sched, const s1_sys_status_t *sys,
                               uint32_t now_ms) {
    uint16_t bg     = s1_rgb(8, 12, 16);
    uint16_t card   = s1_rgb(13, 22, 28);
    uint16_t brd    = s1_rgb(34, 78, 86);
    uint16_t fg     = s1_rgb(235, 248, 244);
    uint16_t dim    = s1_rgb(104, 124, 134);
    uint16_t grey   = s1_rgb(56, 68, 76);
    uint16_t acc    = s1_rgb(40, 220, 175);
    uint16_t cyan   = s1_rgb(70, 215, 255);
    uint16_t amber  = s1_rgb(255, 184, 77);
    uint16_t violet = s1_rgb(185, 120, 255);
    uint16_t green  = s1_rgb(64, 245, 140);

    s1_fill(fb, 0, 0, S1_FB_W, S1_FB_H, bg);
    render_top_status_bar(ui, fb, mix, sched, sys, now_ms);

    const s1_midi_ctrl_t *mc = &ui->midi;
    uint8_t ap = mc->active_port & 3u;
    const s1_midi_port_t *mp = &mc->port[ap];

    /* ---- 1. 4 Hub Port Tabs (y=24..38) ---- */
    for (uint8_t p = 0u; p < S1_MIDI_PORTS; p++) {
        int tx = 6 + (int)p * 58;
        bool conn = (sys->midi_ports[p].connected != 0u);
        bool is_ap = (p == ap);
        bool is_lyr = (!is_ap && (mc->target_mask & (1u << p)) != 0u);
        uint16_t tbg = is_ap ? cyan : (is_lyr ? s1_rgb(46, 26, 72) : (conn ? s1_rgb(15, 36, 42) : s1_rgb(12, 16, 20)));
        uint16_t tbd = is_ap ? cyan : (is_lyr ? violet : (conn ? brd : s1_rgb(28, 36, 42)));
        uint16_t tfg = is_ap ? s1_rgb(10, 14, 16) : (is_lyr ? fg : (conn ? cyan : grey));
        s1_fill(fb, tx, 24, 54, 14, tbg);
        s1_rect(fb, tx, 24, 54, 14, tbd);

        char tlbl[12];
        if (conn) {
            const char *nm = sys->midi_ports[p].name[0] ? sys->midi_ports[p].name : "MIDI";
            snprintf(tlbl, sizeof(tlbl), "%u%c%.6s", (unsigned)(p + 1u), is_lyr ? '*' : ':', nm);
        } else {
            snprintf(tlbl, sizeof(tlbl), "%u:---", (unsigned)(p + 1u));
        }
        s1_text(fb, tx + 3, 28, tlbl, tfg, 1);
    }

    /* ---- 2. Target Summary Strip (y=40..53) ---- */
    s1_fill(fb, 6, 40, 228, 13, card);
    s1_rect(fb, 6, 40, 228, 13, s1_rgb(28, 56, 64));
    {
        char pgb[8], sum[36];
        if (mp->cfg.pgm >= 128u) snprintf(pgb, sizeof(pgb), "---");
        else snprintf(pgb, sizeof(pgb), "%03u%c", (unsigned)mp->cfg.pgm, mp->pgm_pending ? '*' : ' ');
        snprintf(sum, sizeof(sum), "CH%02u P:%s O:%+d V:%u",
                 (unsigned)(mp->cfg.ch + 1u), pgb, (int)mp->cfg.oct, (unsigned)mp->cfg.vel);
        s1_text(fb, 10, 43, sum, fg, 1);

        int bx = 231;
        if (!mp->cfg.clk_en) {
            bx -= 17;
            s1_fill(fb, bx, 42, 15, 9, s1_rgb(76, 30, 30));
            s1_text(fb, bx + 2, 43, "NC", amber, 1);
        }
        bx -= 23;
        s1_fill(fb, bx, 42, 21, 9, mp->cfg.key_mode ? s1_rgb(56, 42, 16) : s1_rgb(20, 32, 38));
        s1_text(fb, bx + 2, 43, mp->cfg.key_mode ? "SCL" : "CHR", mp->cfg.key_mode ? amber : dim, 1);
        if (mc->layer_all || ((mc->target_mask & (uint8_t)~(1u << ap)) != 0u)) {
            bx -= 23;
            s1_fill(fb, bx, 42, 21, 9, violet);
            s1_text(fb, bx + 2, 43, "LYR", s1_rgb(10, 14, 16), 1);
        }
        if (mp->hold_on) {
            bx -= 23;
            s1_fill(fb, bx, 42, 21, 9, green);
            s1_text(fb, bx + 2, 43, "HLD", s1_rgb(10, 14, 16), 1);
        }
    }

    /* ---- 3. 2x2 Control Cards (y=56..160) ---- */
    for (uint8_t k = 0u; k < S1_MIDI_CC_PER_BANK; k++) {
        int cx = 6 + (int)(k & 1u) * 116;
        int cy = 56 + (int)(k >> 1) * 53;
        uint16_t cbrd = ui->env_held ? acc : (mc->edit_open ? amber : brd);
        s1_fill(fb, cx, cy, 112, 50, card);
        s1_rect(fb, cx, cy, 112, 50, cbrd);

        char top_l[14], top_r[10], big[12];
        uint16_t bar_val = 0u;
        uint16_t bar_col = cyan;

        if (ui->env_held) {
            snprintf(top_l, sizeof(top_l), "K%u CH%u", (unsigned)(k + 1u), (unsigned)(k + 1u));
            snprintf(top_r, sizeof(top_r), mix->ch[k].active ? "LIVE" : "OFF");
            unsigned pct = (unsigned)(((int)mix->ch[k].level * 100 + 100) / 200);
            snprintf(big, sizeof(big), "%3u%%", pct);
            bar_val = (uint16_t)(((uint32_t)mix->ch[k].level * 32767u) / 255u);
            bar_col = mix->ch[k].mute ? s1_rgb(255, 76, 76) : acc;
        } else if (mc->edit_open) {
            bar_col = amber;
            if (mc->edit_page == 0u) {
                if (k == 0u) {
                    snprintf(top_l, sizeof(top_l), "K1 CHANNEL");
                    snprintf(top_r, sizeof(top_r), "1..16");
                    snprintf(big, sizeof(big), "CH%02u", (unsigned)(mp->cfg.ch + 1u));
                    bar_val = (uint16_t)(((uint32_t)mp->cfg.ch * 32767u) / 15u);
                } else if (k == 1u) {
                    snprintf(top_l, sizeof(top_l), "K2 VELOCITY");
                    snprintf(top_r, sizeof(top_r), "1..127");
                    snprintf(big, sizeof(big), "%3u", (unsigned)mp->cfg.vel);
                    bar_val = (uint16_t)(((uint32_t)mp->cfg.vel * 32767u) / 127u);
                } else if (k == 2u) {
                    snprintf(top_l, sizeof(top_l), "K3 KEYMAP");
                    snprintf(top_r, sizeof(top_r), "MODE");
                    snprintf(big, sizeof(big), "%s", mp->cfg.key_mode ? "SCL" : "CHR");
                    bar_val = mp->cfg.key_mode ? 32767u : 0u;
                } else {
                    snprintf(top_l, sizeof(top_l), "K4 MIDI CLK");
                    snprintf(top_r, sizeof(top_r), "SYNC");
                    snprintf(big, sizeof(big), "%s", mp->cfg.clk_en ? "ON" : "OFF");
                    bar_val = mp->cfg.clk_en ? 32767u : 0u;
                }
            } else if (mc->bank == S1_MIDI_BANK_MULTI) {
                uint8_t idx = (mc->port[k].cfg.multi_cc_idx < S1_MIDI_TOTAL_CCS) ? mc->port[k].cfg.multi_cc_idx : 0u;
                uint8_t b = (uint8_t)(idx / S1_MIDI_CC_PER_BANK);
                uint8_t s = (uint8_t)(idx % S1_MIDI_CC_PER_BANK);
                snprintf(top_l, sizeof(top_l), "K%u P%u:%s", (unsigned)(k + 1u), (unsigned)(k + 1u), mc->port[k].cfg.cc_lbl[b][s]);
                snprintf(top_r, sizeof(top_r), "MLT");
                snprintf(big, sizeof(big), "C%03u", (unsigned)mc->port[k].cfg.cc_num[b][s]);
                bar_val = (uint16_t)(((uint32_t)mc->port[k].cfg.cc_num[b][s] * 32767u) / 127u);
            } else {
                uint8_t b = mc->bank;
                snprintf(top_l, sizeof(top_l), "K%u %s", (unsigned)(k + 1u), mp->cfg.cc_lbl[b][k]);
                snprintf(top_r, sizeof(top_r), "MAP");
                snprintf(big, sizeof(big), "C%03u", (unsigned)mp->cfg.cc_num[b][k]);
                bar_val = (uint16_t)(((uint32_t)mp->cfg.cc_num[b][k] * 32767u) / 127u);
            }
        } else if (mc->bank == S1_MIDI_BANK_MULTI) {
            const s1_midi_port_t *tp = &mc->port[k];
            uint8_t idx = (tp->cfg.multi_cc_idx < S1_MIDI_TOTAL_CCS) ? tp->cfg.multi_cc_idx : 0u;
            uint8_t b = (uint8_t)(idx / S1_MIDI_CC_PER_BANK);
            uint8_t s = (uint8_t)(idx % S1_MIDI_CC_PER_BANK);
            uint8_t val = tp->cc_val[b][s];
            snprintf(top_l, sizeof(top_l), "P%u %s", (unsigned)(k + 1u), tp->cfg.cc_lbl[b][s]);
            snprintf(top_r, sizeof(top_r), "C%03u", (unsigned)tp->cfg.cc_num[b][s]);
            snprintf(big, sizeof(big), "%3u", (unsigned)val);
            bar_val = (uint16_t)(((uint32_t)val * 32767u) / 127u);
            bar_col = sys->midi_ports[k].connected ? violet : grey;
        } else {
            uint8_t b = mc->bank;
            uint8_t val = mp->cc_val[b][k];
            snprintf(top_l, sizeof(top_l), "K%u %s", (unsigned)(k + 1u), mp->cfg.cc_lbl[b][k]);
            snprintf(top_r, sizeof(top_r), "C%03u", (unsigned)mp->cfg.cc_num[b][k]);
            snprintf(big, sizeof(big), "%3u", (unsigned)val);
            bar_val = (uint16_t)(((uint32_t)val * 32767u) / 127u);
            bar_col = (k == 0u) ? cyan : acc;
        }

        s1_text(fb, cx + 5, cy + 4, top_l, ui->env_held ? acc : (mc->edit_open ? amber : cyan), 1);
        int rx = cx + 107 - (int)strlen(top_r) * 6;
        s1_text(fb, rx, cy + 4, top_r, dim, 1);
        s1_text(fb, cx + 6, cy + 16, big, fg, 2);
        s1_bar(fb, cx + 6, cy + 38, 100, 7, bar_val, bar_col, s1_rgb(20, 30, 36));
    }

    /* ---- 4. Mini 27-Key Strip + Active Notes + Master Mini Meter (y=163..206) ---- */
    s1_fill(fb, 6, 163, 228, 43, card);
    s1_rect(fb, 6, 163, 228, 43, s1_rgb(28, 56, 64));
    {
        uint32_t act_k = s1_midi_ctrl_active_key_mask(mc, ui->prev_keys, mix->song_root, mix->song_scale);
        s1_voc_cfg_t tmp_v;
        s1_voc_cfg_default(&tmp_v);
        tmp_v.root  = mix->song_root;
        tmp_v.scale = mix->song_scale;

        /* 16 white keys (x=8..231, 14px pitch) */
        for (uint8_t w = 0u; w < S1_VOC_WHITE_KEYS; w++) {
            uint8_t k = s1_voc_white_keys[w];
            int kx = 8 + (int)w * 14;
            bool down = ((act_k & (1u << k)) != 0u);
            bool mark = (mp->cfg.key_mode == S1_MIDI_KEY_SCL)
                            ? s1_voc_is_root_wkey(&tmp_v, w)
                            : (k == 7u || k == 19u);
            uint16_t kwc = down ? cyan : (mark ? s1_rgb(46, 98, 106) : s1_rgb(168, 186, 190));
            s1_fill(fb, kx, 165, 13, 22, kwc);
        }
        /* 11 black keys drawn over white key gaps */
        static const uint8_t k_bk_idx[11]  = { 1u, 3u, 5u, 8u, 10u, 13u, 15u, 17u, 20u, 22u, 25u };
        static const uint8_t k_bk_wpos[11] = { 0u, 1u, 2u, 4u,  5u,  7u,  8u,  9u, 11u, 12u, 14u };
        for (uint8_t b = 0u; b < 11u; b++) {
            uint8_t k = k_bk_idx[b];
            int bx = 8 + (int)k_bk_wpos[b] * 14 + 10;
            bool down = ((act_k & (1u << k)) != 0u);
            uint16_t bkc = down ? amber : (mp->cfg.key_mode == S1_MIDI_KEY_SCL ? s1_rgb(26, 32, 36) : s1_rgb(12, 18, 22));
            s1_fill(fb, bx, 165, 8, 13, bkc);
            s1_rect(fb, bx, 165, 8, 13, down ? fg : s1_rgb(30, 44, 52));
        }

        /* Active note readout + compact Master L/R meter */
        char notes_str[28];
        notes_str[0] = '\0';
        size_t pos = 0u;
        uint8_t seen_notes[4];
        uint8_t shown = 0u;
        for (uint8_t pass = 0u; pass < 2u && shown < 4u; pass++) {
            const uint8_t *src = (pass == 0u) ? mp->live_notes : mp->held_notes;
            for (uint8_t i = 0u; i < S1_MIDI_MAX_HOLD && shown < 4u; i++) {
                uint8_t n = src[i];
                if (n == 0xFFu) continue;
                bool dup = false;
                for (uint8_t j = 0u; j < shown; j++) {
                    if (seen_notes[j] == n) { dup = true; break; }
                }
                if (dup) continue;
                seen_notes[shown] = n;
                char nb[6];
                s1_midi_note_name(n, nb);
                int w = snprintf(notes_str + pos, sizeof(notes_str) - pos, "%s%s", shown ? " " : "", nb);
                if (w > 0 && pos + (size_t)w < sizeof(notes_str)) {
                    pos += (size_t)w;
                    shown++;
                }
            }
        }
        s1_text(fb, 10, 193, shown ? notes_str : "READY", shown ? cyan : dim, 1);

        s1_text(fb, 118, 193, "MST", dim, 1);
        s1_meter(fb, 140, 192, 90, 3, mix->master_peak_l, s1_rgb(16, 26, 30));
        s1_meter(fb, 140, 197, 90, 3, mix->master_peak_r, s1_rgb(16, 26, 30));
    }

    /* ---- 5. Bottom Status Strip (y=209..238) ---- */
    {
        int py = 209;
        bool hud_on = (ui->hud_msg[0] != '\0' && (int32_t)(ui->hud_until_ms - now_ms) > 0);
        uint16_t sbrd = ui->env_held ? acc : (mc->edit_open ? amber : cyan);
        s1_fill(fb, 6, py, 228, 29, s1_rgb(13, 24, 28));
        s1_rect(fb, 6, py, 228, 29, sbrd);

        char title[24];
        if (ui->env_held) {
            snprintf(title, sizeof(title), "LEVELS (HOLD)");
        } else if (mc->edit_open) {
            snprintf(title, sizeof(title), "MIDI EDIT %u/2", (unsigned)(mc->edit_page + 1u));
        } else {
            snprintf(title, sizeof(title), "%u/4 %s", (unsigned)(mc->bank + 1u), s1_midi_bank_name(mc->bank));
        }
        s1_text(fb, 10, py + 4, title, sbrd, 1);

        if (hud_on) {
            int hx = 230 - (int)strlen(ui->hud_msg) * 6;
            if (hx < 96) hx = 96;
            s1_text(fb, hx, py + 4, ui->hud_msg, fg, 1);
        } else {
            s1_text(fb, 96, py + 4, "FX:BNK SEL:TGT EDT:MAP", dim, 1);
        }

        char foot[40];
        if (mix->ch[ap].active) {
            unsigned pct = (unsigned)(((int)mix->ch[ap].level * 100 + 100) / 200);
            snprintf(foot, sizeof(foot), "SEL:CH%u %u%%  ALG:PGM  PLAY:HLD", (unsigned)(ap + 1u), pct);
        } else {
            snprintf(foot, sizeof(foot), "SEL:MST TRIM  ALG:PGM  PLAY:HLD");
        }
        s1_text(fb, 10, py + 17, foot, dim, 1);
    }
}

void s1_ui_render(const s1_ui_t *ui, uint16_t *fb, const s1_mixer_t *mix,
                  const s1_sched_t *sched, const s1_sys_status_t *sys, uint32_t now_ms) {
    if (!ui || !fb || !mix || !sched || !sys) return;
    if (ui->screen == S1_SCR_GLO) {
        render_glo_screen(ui, fb, mix, sched, sys, now_ms);
    } else if (ui->screen == S1_SCR_USB_TECH) {
        render_usb_tech_screen(ui, fb, mix, sched, sys, now_ms);
    } else if (ui->screen == S1_SCR_MIDI) {
        render_midi_screen(ui, fb, mix, sched, sys, now_ms);
    } else {
        render_mixer_screen(ui, fb, mix, sched, sys, now_ms);
    }
}
