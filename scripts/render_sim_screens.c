/* SPDX-License-Identifier: MPL-2.0
 * Renders authentic 240x240 RGB565 screenshots directly from SUM-1's C UI
 * state machine (`s1_ui_render`) for the static webpage. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mix/s1_stream.h"
#include "mix/s1_mixer.h"
#include "ui/s1_text.h"
#include "ui/s1_ui.h"

#ifndef S1_VERSION
#define S1_VERSION "0.8.10"
#endif

static void init_demo_state(s1_mixer_t *mix, s1_sched_t *sched, s1_ui_t *ui, s1_sys_status_t *sys) {
    s1_mixer_init(mix);
    s1_sched_init(sched, S1_POLL_BULK_EMU);
    s1_ui_init(ui);
    memset(sys, 0, sizeof(*sys));

    sys->usb_role     = S1_USB_ROLE_AUTO;
    sys->usb_in_host  = 1u;
    sys->usb_vbus     = 0u;
    sys->hub_found    = 1u;
    sys->hub_ports    = 4u;
    sys->probed       = 3u;
    sys->usb_run      = 1u;
    sys->midi_clk_on  = 1u;
    sys->midi_out_cnt = 3u;
    sys->midi_ports[0].connected = 1u; sys->midi_ports[0].hub_port = 1u; sys->midi_ports[0].dev_id = 0x1001u;
    memcpy(sys->midi_ports[0].name, "JUNO-D", 7u);
    sys->midi_ports[1].connected = 1u; sys->midi_ports[1].hub_port = 2u; sys->midi_ports[1].dev_id = 0x1002u;
    memcpy(sys->midi_ports[1].name, "S-1", 4u);
    sys->midi_ports[2].connected = 1u; sys->midi_ports[2].hub_port = 3u; sys->midi_ports[2].dev_id = 0x1003u;
    memcpy(sys->midi_ports[2].name, "DIGITA", 7u);
    sys->usb_err      = "OK";

    sys->wifi_mode    = S1_WIFI_STA;
    sys->wifi_link    = S1_WST_CONNECTED;
    sys->wifi_clients = 1u;
    sys->wifi_rssi    = -52;
    sys->wifi_ip_str  = "192.168.1.42";

    sys->ble_enabled   = 1u;
    sys->ble_connected = 1u;
    sys->ble_name      = "SUM-1 A1B2";

    sys->battery_pct = 86u;
    sys->isr_max_us  = 38u;
    sys->alnk_max_us = 112u;
    sys->version     = S1_VERSION;

    /* CH1: 48.0 kHz stereo (e.g. another FM-1 / USB synth) */
    s1_ch_cfg_t c1 = {
        .addr = 2u, .ep = 4u, .interval = 1u, .channels = 2u,
        .subframe = 2u, .mps = 196u, .rate = 48000u, .hub_port = 1u, .dev_id = 0x1001u
    };
    s1_sched_set_slot(sched, 0u, &c1);
    s1_mixer_set_channel_source(mix, 0u, true, 48000u);
    mix->ch[0].level       = 200u;
    mix->ch[0].pan         = -10;
    mix->ch[0].peak_l      = 21500u;
    mix->ch[0].peak_r      = 19800u;
    mix->ch[0].peak_hold_l = 25200u;
    mix->ch[0].peak_hold_r = 23800u;
    mix->ch[0].eq.low_db   = 2;
    mix->ch[0].eq.mid_db   = -1;
    mix->ch[0].eq.hi_db    = 3;
    mix->ch[0].eq.mid_frq  = 96u;
    mix->ch[0].fx[S1_FX_ECHO].p[0]   = 110u;
    mix->ch[0].fx[S1_FX_REVERB].p[0] = 95u;

    /* CH2: 44.1 kHz stereo (e.g. USB audio line / headset) */
    s1_ch_cfg_t c2 = {
        .addr = 3u, .ep = 1u, .interval = 1u, .channels = 2u,
        .subframe = 2u, .mps = 180u, .rate = 44100u, .hub_port = 2u, .dev_id = 0x1002u
    };
    s1_sched_set_slot(sched, 1u, &c2);
    s1_mixer_set_channel_source(mix, 1u, true, 44100u);
    mix->ch[1].level       = 176u;
    mix->ch[1].pan         = 12;
    mix->ch[1].peak_l      = 17200u;
    mix->ch[1].peak_r      = 18400u;
    mix->ch[1].peak_hold_l = 21000u;
    mix->ch[1].peak_hold_r = 21800u;
    mix->ch[1].fx[S1_FX_DRIVE].p[0] = 84u;
    mix->ch[1].fx[S1_FX_COMP].p[0]  = 120u;
    mix->ch[1].fx[S1_FX_COMP].p[2]  = 90u;

    /* CH3: 16.0 kHz mono USB mic with Anti-FB + Auto-Tune + Reverb */
    s1_ch_cfg_t c3 = {
        .addr = 4u, .ep = 2u, .interval = 1u, .channels = 1u,
        .subframe = 2u, .mps = 34u, .rate = 16000u, .hub_port = 3u, .dev_id = 0x1003u
    };
    s1_sched_set_slot(sched, 2u, &c3);
    s1_mixer_set_channel_source(mix, 2u, true, 16000u);
    mix->ch[2].level       = 192u;
    mix->ch[2].pan         = 0;
    mix->ch[2].peak_l      = 16400u;
    mix->ch[2].peak_r      = 16400u;
    mix->ch[2].peak_hold_l = 20400u;
    mix->ch[2].peak_hold_r = 20400u;
    mix->ch[2].in_cfg.in_mode  = S1_IN_MONO;
    mix->ch[2].in_cfg.low_cut  = 1u;
    mix->ch[2].in_cfg.pre_db   = 6;
    mix->ch[2].fx[S1_FX_AFB].p[0]    = 150u;
    mix->ch[2].fx[S1_FX_TUNE].p[0]   = 192u;
    mix->ch[2].fx[S1_FX_TUNE].p[1]   = 46u;
    mix->ch[2].fx[S1_FX_TUNE].p[2]   = 90u;
    mix->ch[2].fx[S1_FX_TUNE].p[3]   = 102u;
    mix->ch[2].fx[S1_FX_REVERB].p[0] = 72u;
    mix->ch[2].at_st.voiced           = 1u;
    mix->ch[2].at_st.last_target_midi = 67u; /* G4 */
    mix->ch[2].at_st.last_cents       = 2;

    /* CH4: unplugged */
    s1_mixer_set_channel_source(mix, 3u, false, 0u);

    /* Master */
    mix->bpm         = 124u;
    mix->bpm_running = 1u;
    mix->beat_phase  = 0u; /* beat blink lit */
    mix->song_root   = 0u; /* C */
    mix->song_scale  = 1u; /* MAJ */
    mix->master_vol  = 218u;
    mix->master_lim  = 90u;
    mix->master_peak_l = 24200u;
    mix->master_peak_r = 23100u;
    mix->master_hold_l = 27800u;
    mix->master_hold_r = 26900u;
    mix->master_fx[S1_FX_REVERB].p[0] = 110u;
    mix->master_fx[S1_FX_COMP].p[0]   = 96u;
}

static int write_rgb565(const char *dir, const char *name, const uint16_t *fb) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) {
        perror(path);
        return 1;
    }
    size_t n = fwrite(fb, sizeof(uint16_t), S1_FB_W * S1_FB_H, f);
    fclose(f);
    if (n != (size_t)(S1_FB_W * S1_FB_H)) {
        fprintf(stderr, "short write to %s\n", path);
        return 1;
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s <out_dir>\n", argv[0]);
        return 2;
    }
    const char *out_dir = argv[1];

    s1_mixer_t mix;
    s1_sched_t sched;
    s1_ui_t ui;
    s1_sys_status_t sys;
    uint16_t fb[S1_FB_W * S1_FB_H];

    /* 1. Home Mixer (Master scope, K1-K4 Mix Levels) */
    init_demo_state(&mix, &sched, &ui, &sys);
    ui.screen      = S1_SCR_MIXER;
    ui.selected_ch = -1;
    ui.k_mode      = S1_KMODE_LEVELS;
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 1000u);
    if (write_rgb565(out_dir, "sim-mixer.rgb565", fb) != 0) return 1;

    /* 2. Channel FX + Auto-Tune (CH3 vocal mic selected, K1-K4 FX mode on TUNE) */
    init_demo_state(&mix, &sched, &ui, &sys);
    ui.screen      = S1_SCR_MIXER;
    ui.selected_ch = 2;
    ui.k_mode      = S1_KMODE_FX;
    ui.focused_fx  = S1_FX_TUNE;
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 1000u);
    if (write_rgb565(out_dir, "sim-fx.rgb565", fb) != 0) return 1;

    /* 3. Polyphonic Vocoder (CH3 selected, LFO Vocoder mode) */
    init_demo_state(&mix, &sched, &ui, &sys);
    ui.screen      = S1_SCR_MIXER;
    ui.selected_ch = 2;
    ui.k_mode      = S1_KMODE_VOC;
    mix.voc_ch     = 2;
    mix.ch[2].voc.mix     = 255u;
    mix.ch[2].voc.carrier = S1_VOC_CAR_SUP;
    mix.ch[2].voc.root    = 0u;
    mix.ch[2].voc.scale   = S1_VOC_SCL_MAJ;
    mix.ch[2].voc.chord   = S1_VOC_CHD_TRI;
    mix.ch[2].voc.octave  = 0;
    mix.ch[2].voc.formant = 1;
    mix.ch[2].voc.release = 108u;
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 1000u);
    if (write_rgb565(out_dir, "sim-vocoder.rgb565", fb) != 0) return 1;

    /* FX amount heatmap: the DRIVE column across all five buses shows
     * CC values 1, 30, 64, 90 and 127, including the exact anchors. */
    init_demo_state(&mix, &sched, &ui, &sys);
    s1_ch_cfg_t c4 = { .addr = 5u, .ep = 2u, .interval = 1u, .channels = 2u,
        .subframe = 2u, .mps = 196u, .rate = 48000u, .hub_port = 4u, .dev_id = 0x1004u };
    s1_sched_set_slot(&sched, 3u, &c4);
    s1_mixer_set_channel_source(&mix, 3u, true, 48000u);
    mix.ch[3].peak_l = 11000u;
    mix.ch[3].peak_r = 13000u;
    const uint8_t amounts[] = { 2u, 60u, 128u, 180u, 255u };
    for (uint8_t bus = 0; bus <= S1_MAX_CH; bus++) {
        s1_mixer_set_fx_amount(&mix, (int8_t)bus - 1, S1_FX_DRIVE, amounts[bus]);
    }
    ui.screen = S1_SCR_MIXER;
    ui.selected_ch = 1;
    ui.k_mode = S1_KMODE_FX;
    ui.focused_fx = S1_FX_DRIVE;
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 1000u);
    if (write_rgb565(out_dir, "sim-fx-amounts.rgb565", fb) != 0) return 1;

    /* Master EQ: demonstrate both signed extremes, a kHz value and zero. */
    init_demo_state(&mix, &sched, &ui, &sys);
    ui.screen = S1_SCR_MIXER;
    ui.selected_ch = -1;
    ui.k_mode = S1_KMODE_EQ;
    mix.master_eq.low_db = -12;
    mix.master_eq.mid_db = 5;
    mix.master_eq.mid_frq = 160u;
    mix.master_eq.hi_db = 0;
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 1000u);
    if (write_rgb565(out_dir, "sim-master-eq.rgb565", fb) != 0) return 1;

    /* Channel EQ: different settings, Hz frequency and active HUD. */
    init_demo_state(&mix, &sched, &ui, &sys);
    ui.screen = S1_SCR_MIXER;
    ui.selected_ch = 0;
    ui.k_mode = S1_KMODE_EQ;
    mix.ch[1].eq.hi_db = -3; /* nonflat, unfocused EQ is green */
    mix.ch[0].eq.low_db = 3;
    mix.ch[0].eq.mid_db = -6;
    mix.ch[0].eq.mid_frq = 64u;
    mix.ch[0].eq.hi_db = 12;
    s1_ui_hud(&ui, "CH1 EQ HI:+12dB", 1000u);
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 1000u);
    if (write_rgb565(out_dir, "sim-channel-eq.rgb565", fb) != 0) return 1;

    /* 4. GLO Settings & Connectivity screen */
    init_demo_state(&mix, &sched, &ui, &sys);
    ui.screen  = S1_SCR_GLO;
    ui.glo_sel = S1_GLO_WIFI;
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 1000u);
    if (write_rgb565(out_dir, "sim-glo.rgb565", fb) != 0) return 1;

    /* USB Tech monitor uses the same panel, text and status palette. */
    init_demo_state(&mix, &sched, &ui, &sys);
    ui.screen = S1_SCR_USB_TECH;
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 1000u);
    if (write_rgb565(out_dir, "sim-usb-tech.rgb565", fb) != 0) return 1;

    /* 5. USB-MIDI Controller screen (SEQ mode) */
    init_demo_state(&mix, &sched, &ui, &sys);
    ui.screen = S1_SCR_MIDI;
    ui.midi_conn_mask = 0x07u;
    ui.midi.active_port = 0u;
    ui.midi.target_mask = 0x01u;
    ui.midi.bank = 0u;
    ui.midi.port[0].cfg.ch = 0u;
    ui.midi.port[0].cfg.pgm = 24u;
    ui.midi.port[0].hold_on = 1u;
    ui.midi.port[0].held_notes[0] = 60u;
    ui.midi.port[0].held_notes[1] = 64u;
    ui.midi.port[0].held_notes[2] = 67u;
    ui.midi.port[0].cc_val[0][0] = 96u;
    ui.midi.port[0].cc_val[0][1] = 48u;
    ui.midi.port[0].cc_val[0][2] = 24u;
    ui.midi.port[0].cc_val[0][3] = 72u;
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 1000u);
    if (write_rgb565(out_dir, "sim-midi.rgb565", fb) != 0) return 1;

    return 0;
}
