/* SPDX-License-Identifier: MPL-2.0
 * SUM-1 portable UI state machine, Home 4-ch Mixer screen (with per-bus
 * horizontal stereo meters, shared FX grid and live K1-K4 parameter HUD), top-bar connectivity
 * icons + GLO Settings screen, USB Tech screen, and LED matrix logic. */
#ifndef S1_UI_H
#define S1_UI_H

#include <stdint.h>
#include <stdbool.h>
#include "mix/s1_mixer.h"
#include "mix/s1_stream.h"
#include "midi/s1_midi_ctrl.h"

/* FM-1 physical button bit positions (matches felucca-bsp fm1_in.buttons) */
typedef enum {
    S1_KMODE_LEVELS = 0, /* ENV:  K1..K4 = CH1..CH4 volumes (default on boot) */
    S1_KMODE_FX     = 1, /* FX:   K1..K4 = focused FX params */
    S1_KMODE_EDIT   = 2, /* EDIT: K1..K4 = multi-page Song/Ch Key & Input Strip */
    S1_KMODE_VOC    = 3, /* LFO:  Polyphonic channel vocoder + white-key melody */
    S1_KMODE_EQ     = 4  /* F#5: direct EQ for the active mixer scope */
} s1_kmode_t;

enum {
    S1_BTN_OCT_M = 0,
    S1_BTN_OCT_P = 1,
    S1_BTN_FX    = 2,
    S1_BTN_SEL   = 3,
    S1_BTN_ENV   = 4,
    S1_BTN_LFO   = 5,
    S1_BTN_EDIT  = 6,
    S1_BTN_GLO   = 7,
    S1_BTN_HOME  = 8,
    S1_BTN_SAVE  = 9,
    S1_BTN_ARP   = 10,
    S1_BTN_SEQ   = 11,
    S1_BTN_PLAY  = 12,
    S1_BTN_REC   = 13,
    S1_BTN_COUNT = 14
};

/* FM-1 physical encoder indices (matches fm1_enc_take) */
enum {
    S1_ENC_SELECT  = 0,
    S1_ENC_ALGO    = 1,
    S1_ENC_K1      = 2,
    S1_ENC_K2      = 3,
    S1_ENC_K3      = 4,
    S1_ENC_K4      = 5,
    S1_ENC_PRESETS = 6,
    S1_ENC_COUNT   = 7
};

#define S1_KEY_COUNT        27u
#define S1_EQ_KEY           25u   /* F#5 in Mixer; HOLD in Vocoder/MIDI modes */
#define S1_BK_HOLD_MS       350u   /* black key held >= 350 ms -> momentary peek */
#define S1_LONG_PRESS_MS    550u   /* white key / EDIT / REC / SEL / scene held >= 550 ms */

/* First 4 black keys select inputs CH1..CH4; black keys 5..8 toggle CH1..CH4 mute;
 * black keys 9..10 hold/recall Quick Mix scenes; black key 11 = direct EQ;
 * white keys focus/reset FX 0..S1_FX_COUNT-1;
 * all 16 white keys play notes/chords when Vocoder mode (LFO) is active */
extern const uint8_t s1_ch_black_keys[S1_MAX_CH];
extern const uint8_t s1_mute_black_keys[S1_MAX_CH];
extern const uint8_t s1_scene_black_keys[S1_SCENE_COUNT];
extern const uint8_t s1_fx_white_keys[S1_FX_COUNT];
extern const uint8_t s1_voc_white_keys[S1_VOC_WHITE_KEYS];

typedef enum {
    S1_SCR_MIXER    = 0,  /* Home: Master + 4-ch mixer + FX matrix + K1-4 HUD */
    S1_SCR_USB_TECH = 1,  /* Phase 0 USB Host packet/delivery/ISR monitor */
    S1_SCR_GLO      = 2,  /* SUM-1 Settings & Connectivity screen */
    S1_SCR_MIDI     = 3   /* USB-MIDI Controller screen (SEQ button toggle) */
} s1_screen_t;

typedef enum {
    S1_USB_ROLE_AUTO   = 0, /* Host by default, auto-fallback to PC Device when plugged into PC */
    S1_USB_ROLE_HOST   = 1, /* Force USB Host mode */
    S1_USB_ROLE_DEVICE = 2  /* Force USB Device mode (PC flash / M-UPGRADE) */
} s1_usb_role_t;

typedef enum {
    S1_WIFI_OFF    = 0,
    S1_WIFI_SOFTAP = 1,
    S1_WIFI_STA    = 2
} s1_wifi_mode_t;

typedef enum {
    S1_WST_OFF        = 0,
    S1_WST_JOINING    = 1,
    S1_WST_CONNECTED  = 2,
    S1_WST_FAILED     = 3,
    S1_WST_AP_ACTIVE  = 4
} s1_wifi_link_t;

enum {
    S1_GLO_USB_ROLE   = 0,
    S1_GLO_USB_POLL   = 1,
    S1_GLO_USB_RESCAN = 2,
    S1_GLO_WIFI       = 3,
    S1_GLO_BLE        = 4,
    S1_GLO_DAC_OUT    = 5,
    S1_GLO_MIDI_CLK   = 6,
    S1_GLO_COUNT      = 7
};

/* Snapshot of hardware/system status passed into UI render & LED calculation */
typedef struct {
    s1_usb_role_t  usb_role;
    uint8_t        usb_in_host;      /* 1 = currently operating in USB Host mode, 0 = Device mode */
    uint8_t        usb_dev_conn;     /* 1 = PC host connected while in Device mode */
    uint8_t        usb_vbus;         /* 1 = external USB VBUS present */
    uint8_t        ncm_ready;        /* 1 = USB CDC-NCM network ready on 192.168.8.1 */
    uint8_t        hub_found;
    uint8_t        hub_ports;
    uint8_t        probed;
    uint8_t        usb_run;
    uint8_t             midi_clk_on;      /* 1 = USB-MIDI BPM clock enabled */
    uint8_t             midi_out_cnt;     /* number of MIDI-clock-capable devices attached */
    s1_midi_port_info_t midi_ports[S1_MAX_CH];
    const char         *usb_err;

    s1_wifi_mode_t wifi_mode;
    s1_wifi_link_t wifi_link;
    uint8_t        wifi_clients;
    int8_t         wifi_rssi;
    const char    *wifi_ip_str;
    const char    *wifi_err_str;

    uint8_t        ble_enabled;      /* 1 = BLE-MIDI radio/advertising enabled */
    uint8_t        ble_connected;    /* 1 = BLE-MIDI central subscribed & ready */
    const char    *ble_name;         /* e.g. "SUM-1 A1B2" */

    uint8_t        battery_pct;      /* 0..100 */
    uint32_t       isr_max_us;
    uint32_t       isr_overruns;
    uint32_t       alnk_max_us;
    const char    *version;
} s1_sys_status_t;

/* Hardware input event bundle for one UI tick */
typedef struct {
    uint16_t buttons;
    uint32_t keys;                   /* 27-bit piano key state */
    int8_t   enc[S1_ENC_COUNT];      /* relative encoder steps since last tick */
    uint8_t  master_pot;             /* 0..255 physical master knob */
    uint8_t  master_pot_valid;       /* 1 if master_pot should update mixer->master_vol */
} s1_input_t;

/* Actions emitted by UI to platform layer */
typedef struct {
    uint8_t        set_usb_role;
    s1_usb_role_t  new_usb_role;
    uint8_t        set_poll_mode;
    s1_poll_mode_t new_poll_mode;
    uint8_t        trigger_rescan;
    uint8_t        set_wifi_mode;
    s1_wifi_mode_t new_wifi_mode;
    uint8_t        toggle_midi_clk;
    uint8_t        set_midi_clk;
    uint8_t        new_midi_clk;
    uint8_t        set_ble_enable;
    uint8_t        new_ble_enable;
    uint8_t        midi_transport;   /* 0=none, 1=START (0xFA), 2=STOP (0xFC) */
    uint8_t        trigger_save;     /* 1 = manual flash save requested (SAVE button) */
    uint8_t        set_midi_clk_mask;
    uint8_t        midi_clk_mask;
    s1_midi_out_buf_t midi_out;
} s1_ui_actions_t;

/* LED brightness levels: 0=off, 1=faint dim, 2=full bright */
typedef struct {
    uint8_t btn[S1_BTN_COUNT];
    uint8_t play_green;
    uint8_t key[S1_KEY_COUNT];
} s1_leds_t;

typedef struct {
    s1_screen_t screen;
    uint8_t     glo_sel;             /* 0..S1_GLO_COUNT-1 */

    /* Hybrid Black Key selection:
     * - selected_ch: latched channel (-1 = Master, 0..3 = CH1..4)
     * - held_ch: physically held Black Key (-1 = none, 0..3 = CH1..4)
     * - active scope = (held_ch >= 0) ? held_ch : selected_ch */
    int8_t      selected_ch;
    int8_t      held_ch;
    uint32_t    bk_down_ms;
    uint8_t     bk_used_while_held;

    /* K1..K4 bank mode (ENV = 4-ch levels default, FX = focused FX, EDIT = Song/Ch setup, F#5 = EQ, LFO = Vocoder) */
    s1_kmode_t  k_mode;
    s1_kmode_t  env_prev_mode;
    uint8_t     env_held;
    uint8_t     env_used_while_held;
    uint32_t    env_down_ms;

    /* White Key FX focus + long-press reset & multi-page EDIT tracking */
    uint8_t     focused_fx;          /* 0..S1_FX_COUNT-1 */
    int8_t      wk_held;             /* -1 or 0..S1_FX_COUNT-1 currently held */
    uint32_t    wk_down_ms;
    uint8_t     wk_reset_fired;
    uint8_t     edit_page;           /* 0 = Key/Scale, 1 = Channel Input Strip / Master EQ, 2 = EQ / Ducker */
    s1_kmode_t  edit_prev_mode;
    uint8_t     edit_held;
    uint8_t     edit_just_entered;
    uint32_t    edit_down_ms;
    uint8_t     edit_reset_fired;

    /* Direct EQ focus; hold F#5 motionless to reset the same scope. */
    uint8_t     eq_held;
    int8_t      eq_scope;
    uint32_t    eq_down_ms;

    /* Vocoder mode state (LFO button + HOLD right-most black key + 16 white keys) */
    uint8_t     voc_hold;
    uint16_t    voc_latch_wmask;
    uint8_t     voc_last_wkey;
    s1_kmode_t  voc_prev_mode;

    /* Tap-tempo state (ARP button / BBS tap) */
    uint32_t    last_tap_ms;
    uint16_t    tap_dt[4];
    uint8_t     tap_cnt;
    uint8_t     tap_idx;

    /* REC long-press guard & SEL solo-clear long-press state */
    uint8_t     rec_held;
    uint32_t    rec_down_ms;
    uint8_t     rec_reset_fired;
    uint8_t     sel_held;
    uint32_t    sel_down_ms;
    uint8_t     sel_clear_fired;
    int8_t      sel_scope;

    /* OCT- FX bypass momentary/latch tracking */
    uint8_t     octm_held;
    uint32_t    octm_down_ms;
    uint8_t     octm_prev_byp;
    int8_t      octm_scope;

    /* Quick Mix/FX Scenes (flash-persisted snapshots on black keys 9..10) */
    s1_scene_t  scenes[S1_SCENE_COUNT];
    int8_t      active_scene;
    int8_t      sc_held;
    uint32_t    sc_down_ms;
    uint8_t     sc_store_fired;
    uint8_t     scenes_dirty;

    uint16_t    prev_buttons;
    uint32_t    prev_keys;
    uint8_t     last_master_pot;
    uint8_t     master_pot_init;

    /* Transient HUD banner (1.5 s) + persistence indicator */
    uint8_t     save_dirty;
    char        hud_msg[40];
    uint32_t    hud_until_ms;

    /* USB-MIDI Controller state (S1_SCR_MIDI) + ARP tap/hold tracking */
    s1_midi_ctrl_t midi;
    uint8_t        midi_conn_mask;
    uint8_t        arp_held;
    uint32_t       arp_down_ms;
    uint8_t        arp_clk_fired;
    uint8_t        midi_sel_held;
    uint32_t       midi_sel_down_ms;
    uint8_t        midi_sel_lyr_fired;
    uint8_t        midi_bk_used;
} s1_ui_t;

void       s1_ui_init(s1_ui_t *ui);
int8_t     s1_ui_active_scope(const s1_ui_t *ui);
s1_kmode_t s1_ui_active_kmode(const s1_ui_t *ui);
void       s1_ui_hud(s1_ui_t *ui, const char *msg, uint32_t now_ms);
void       s1_ui_tap_tempo(s1_ui_t *ui, s1_mixer_t *mix, uint32_t now_ms);

void s1_ui_process_input(s1_ui_t *ui,
                         const s1_input_t *in,
                         s1_mixer_t *mix,
                         const s1_sched_t *sched,
                         const s1_sys_status_t *sys,
                         uint32_t now_ms,
                         s1_ui_actions_t *act);

void s1_ui_compute_leds(const s1_ui_t *ui,
                        const s1_mixer_t *mix,
                        uint32_t now_ms,
                        s1_leds_t *leds);

void s1_ui_render(const s1_ui_t *ui,
                  uint16_t *fb,
                  const s1_mixer_t *mix,
                  const s1_sched_t *sched,
                  const s1_sys_status_t *sys,
                  uint32_t now_ms);

#endif /* S1_UI_H */
