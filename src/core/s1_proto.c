/* SPDX-License-Identifier: MPL-2.0 */
#include "s1_proto.h"
#include <stdio.h>
#include <string.h>

static inline void put_u16_le(uint8_t *dst, uint16_t v) {
    dst[0] = (uint8_t)(v & 0xFFu);
    dst[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static inline void put_u32_le(uint8_t *dst, uint32_t v) {
    dst[0] = (uint8_t)(v & 0xFFu);
    dst[1] = (uint8_t)((v >> 8) & 0xFFu);
    dst[2] = (uint8_t)((v >> 16) & 0xFFu);
    dst[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static inline uint16_t get_u16_le(const uint8_t *src) {
    return (uint16_t)src[0] | ((uint16_t)src[1] << 8);
}

static inline int clamp_i(int v, int lo, int hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

static inline void put_hdr(uint8_t *dst, uint8_t pkt_type) {
    dst[0] = S1_PKT_MAGIC_0;
    dst[1] = S1_PKT_MAGIC_1;
    dst[2] = S1_PKT_VERSION;
    dst[3] = pkt_type;
}

static void copy_str_pad(uint8_t *dst, size_t cap, const char *s) {
    memset(dst, 0, cap);
    if (!s || cap == 0u) return;
    size_t i = 0u;
    while (i + 1u < cap && s[i] != '\0') {
        dst[i] = (uint8_t)s[i];
        i++;
    }
}

uint16_t s1_crc16(const uint8_t *data, size_t len) {
    uint16_t crc = 0xFFFFu;
    if (!data) return crc;
    for (size_t i = 0u; i < len; i++) {
        crc ^= (uint16_t)data[i] << 8;
        for (int b = 0; b < 8; b++) {
            crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u) : (uint16_t)(crc << 1);
        }
    }
    return crc;
}

bool s1_proto_verify_crc(const uint8_t *buf, size_t len) {
    if (!buf || len < 6u) return false;
    if (buf[0] != S1_PKT_MAGIC_0 || buf[1] != S1_PKT_MAGIC_1 || buf[2] != S1_PKT_VERSION) {
        return false;
    }
    return s1_crc16(buf, len - 2u) == get_u16_le(buf + len - 2u);
}

size_t s1_sysex_encode(const uint8_t *raw, size_t raw_len, uint8_t *out, size_t out_cap) {
    if (!out || out_cap < 5u) return 0u;
    if (!raw && raw_len > 0u) return 0u;

    size_t groups = (raw_len + 6u) / 7u;
    size_t needed = 5u + raw_len + groups;
    if (out_cap < needed) return 0u;

    size_t w = 0u;
    out[w++] = 0xF0u;
    out[w++] = S1_SYSEX_MFR;
    out[w++] = S1_SYSEX_ID_0;
    out[w++] = S1_SYSEX_ID_1;

    for (size_t i = 0u; i < raw_len; i += 7u) {
        size_t chunk = (raw_len - i < 7u) ? (raw_len - i) : 7u;
        uint8_t msbs = 0u;
        for (size_t j = 0u; j < chunk; j++) {
            if (raw[i + j] & 0x80u) msbs |= (uint8_t)(1u << j);
        }
        out[w++] = msbs;
        for (size_t j = 0u; j < chunk; j++) {
            out[w++] = (uint8_t)(raw[i + j] & 0x7Fu);
        }
    }
    out[w++] = 0xF7u;
    return w;
}

size_t s1_sysex_decode(const uint8_t *sx, size_t sx_len, uint8_t *out, size_t out_cap) {
    if (!sx || !out || sx_len < 5u) return 0u;
    if (sx[0] != 0xF0u || sx[1] != S1_SYSEX_MFR ||
        sx[2] != S1_SYSEX_ID_0 || sx[3] != S1_SYSEX_ID_1 ||
        sx[sx_len - 1u] != 0xF7u) {
        return 0u;
    }

    size_t r = 4u;
    size_t end = sx_len - 1u;
    size_t w = 0u;
    while (r < end) {
        uint8_t msbs = sx[r++];
        size_t chunk = (end - r < 7u) ? (end - r) : 7u;
        if (w + chunk > out_cap) return 0u;
        for (size_t j = 0u; j < chunk; j++) {
            uint8_t b = sx[r++];
            if (msbs & (1u << j)) b |= 0x80u;
            out[w++] = b;
        }
    }
    return w;
}

size_t s1_proto_pack_meters(uint8_t out[S1_PKT_METERS_LEN],
                            uint16_t seq,
                            const s1_mixer_t *mix,
                            const s1_ui_t *ui,
                            const s1_sys_status_t *sys) {
    if (!out || !mix) return 0u;
    memset(out, 0, S1_PKT_METERS_LEN);
    put_hdr(out, S1_PKT_METERS);
    put_u16_le(out + 4, seq);

    uint8_t active_mask = 0u;
    uint8_t mute_solo = 0u;
    for (uint8_t i = 0u; i < S1_MAX_CH; i++) {
        uint16_t pl = mix->ch[i].peak_l;
        uint16_t pr = mix->ch[i].peak_r;
        out[6 + i]  = (uint8_t)((pl >> 7) > 255u ? 255u : (pl >> 7));
        out[10 + i] = (uint8_t)((pr >> 7) > 255u ? 255u : (pr >> 7));
        if (mix->ch[i].active) active_mask |= (uint8_t)(1u << i);
        if (mix->ch[i].mute)   mute_solo   |= (uint8_t)(1u << i);
        if (mix->ch[i].solo)   mute_solo   |= (uint8_t)(1u << (4u + i));
    }

    uint16_t mpl = mix->master_peak_l;
    uint16_t mpr = mix->master_peak_r;
    out[14] = (uint8_t)((mpl >> 7) > 255u ? 255u : (mpl >> 7));
    out[15] = (uint8_t)((mpr >> 7) > 255u ? 255u : (mpr >> 7));

    if (mix->master_clip) active_mask |= (1u << 4);
    if (mix->bpm_running) active_mask |= (1u << 5);
    if (ui && ui->save_dirty) active_mask |= (1u << 6);
    if (mix->dac_enabled) active_mask |= (1u << 7);
    out[16] = active_mask;
    out[17] = mute_solo;

    int8_t vch = mix->voc_ch;
    uint8_t vcode = (vch >= 0 && vch < (int8_t)S1_MAX_CH) ? (uint8_t)(vch + 1) : 0u;
    int8_t sch = ui ? s1_ui_active_scope(ui) : S1_SCOPE_MASTER;
    uint8_t scode = (sch >= 0 && sch < (int8_t)S1_MAX_CH) ? (uint8_t)(sch + 1) : 0u;
    out[18] = (uint8_t)((mix->master_mute ? 1u : 0u) |
                        ((mix->master_mono ? 1u : 0u) << 1) |
                        ((vcode & 0x07u) << 2) |
                        ((scode & 0x07u) << 5));

    uint8_t ffx = ui ? (uint8_t)(ui->focused_fx & 0x0Fu) : 0u;
    /* Direct EQ is an additional local knob mode. The legacy snapshot has
     * two bits for K mode; report it as EDIT to preserve BBS compatibility. */
    uint8_t km  = ui ? (uint8_t)s1_ui_active_kmode(ui) : 0u;
    if (km == S1_KMODE_EQ) km = S1_KMODE_EDIT;
    km &= 0x03u;
    uint8_t vh  = (ui && ui->voc_hold) ? 1u : 0u;
    uint8_t uih = (sys && sys->usb_in_host) ? 1u : 0u;
    out[19] = (uint8_t)(ffx | (km << 4) | (vh << 6) | (uih << 7));

    put_u16_le(out + 20, mix->bpm);
    out[22] = (uint8_t)(mix->beat_phase >> 16);
    out[23] = sys ? (sys->battery_pct > 100u ? 100u : sys->battery_pct) : 0u;

    if (sys) {
        out[24] = (uint8_t)(((uint8_t)sys->usb_role & 0x03u) |
                            (((uint8_t)sys->wifi_mode & 0x03u) << 2) |
                            (((uint8_t)sys->wifi_link & 0x07u) << 4) |
                            ((sys->midi_clk_on ? 1u : 0u) << 7));
        out[25] = (uint8_t)sys->wifi_rssi;
    }

    if (mix->voc_ch < 0 && mix->tuner_ch >= 0 && mix->tuner_ch < (int8_t)S1_MAX_CH) {
        const s1_at_state_t *at = &mix->ch[mix->tuner_ch].at_st;
        out[26] = (uint8_t)(mix->tuner_ch + 1);
        out[27] = at->voiced ? 1u : 0u;
        out[28] = at->last_target_midi;
        out[29] = (uint8_t)at->last_cents;
    } else {
        for (uint8_t v = 0u; v < S1_VOC_VOICES; v++) {
            out[26 + v] = mix->voc_notes[v];
        }
    }

    put_u16_le(out + 30, s1_crc16(out, 30u));
    return S1_PKT_METERS_LEN;
}

size_t s1_proto_pack_param(uint8_t out[S1_PKT_PARAM_LEN], const s1_param_evt_t *evt) {
    if (!out || !evt) return 0u;
    put_hdr(out, S1_PKT_PARAM_SET);
    out[4] = (uint8_t)evt->scope;
    out[5] = evt->group;
    out[6] = evt->slot;
    out[7] = evt->param;
    put_u16_le(out + 8, (uint16_t)evt->val);
    put_u16_le(out + 10, s1_crc16(out, 10u));
    return S1_PKT_PARAM_LEN;
}

bool s1_proto_parse_param(const uint8_t *buf, size_t len, s1_param_evt_t *out) {
    if (!buf || !out || len < S1_PKT_PARAM_LEN) return false;
    if (buf[3] != S1_PKT_PARAM_SET || !s1_proto_verify_crc(buf, S1_PKT_PARAM_LEN)) return false;
    out->scope = (int8_t)buf[4];
    out->group = buf[5];
    out->slot  = buf[6];
    out->param = buf[7];
    out->val   = (int16_t)get_u16_le(buf + 8);
    return true;
}

size_t s1_proto_pack_ch_snapshot(uint8_t out[S1_PKT_CH_SNAP_LEN],
                                 uint8_t ch,
                                 const s1_mixer_t *mix,
                                 const s1_sched_t *sched) {
    if (!out || !mix || ch >= S1_MAX_CH) return 0u;
    memset(out, 0, S1_PKT_CH_SNAP_LEN);
    put_hdr(out, S1_PKT_BUS_SNAPSHOT);
    out[4] = ch;

    const s1_mix_ch_t *c = &mix->ch[ch];
    uint8_t active   = c->active ? 1u : 0u;
    uint8_t mute     = c->mute ? 1u : 0u;
    uint8_t solo     = c->solo ? 1u : 0u;
    uint8_t phase    = c->in_cfg.phase_inv ? 1u : 0u;
    uint8_t lc       = (uint8_t)(c->in_cfg.low_cut & 0x03u);
    uint8_t in_mode  = (uint8_t)(c->in_cfg.in_mode & 0x03u);
    out[5] = (uint8_t)(active | (mute << 1) | (solo << 2) | (phase << 3) | (lc << 4) | (in_mode << 6));
    out[6] = c->level;
    out[7] = (uint8_t)c->pan;
    out[8] = (uint8_t)c->in_cfg.pre_db;

    uint32_t rate = c->src_rate;
    if (sched && sched->occupied[ch]) {
        out[9]  = sched->cfg[ch].channels;
        out[10] = sched->cfg[ch].subframe;
        out[11] = sched->cfg[ch].hub_port;
        if (sched->cfg[ch].rate) rate = sched->cfg[ch].rate;
    }
    put_u32_le(out + 12, rate);

    out[16] = c->voc.mix;
    out[17] = c->voc.carrier;
    out[18] = c->voc.root;
    out[19] = c->voc.scale;
    out[20] = c->voc.chord;
    out[21] = (uint8_t)c->voc.octave;
    out[22] = (uint8_t)c->voc.formant;
    out[23] = c->voc.release;
    out[24] = c->voc.key_ovr ? 1u : 0u;
    out[25] = c->fx_bypass ? 1u : 0u;

    for (uint8_t fx = 0u; fx < S1_FX_COUNT; fx++) {
        for (uint8_t p = 0u; p < S1_FX_PARAMS; p++) {
            out[26u + (size_t)fx * S1_FX_PARAMS + p] = c->fx[fx].p[p];
        }
    }
    out[90] = (uint8_t)c->eq.low_db;
    out[91] = (uint8_t)c->eq.mid_db;
    out[92] = c->eq.mid_frq;
    out[93] = (uint8_t)c->eq.hi_db;

    put_u16_le(out + 94, s1_crc16(out, 94u));
    return S1_PKT_CH_SNAP_LEN;
}

size_t s1_proto_pack_master_snapshot(uint8_t out[S1_PKT_MST_SNAP_LEN],
                                     const s1_mixer_t *mix,
                                     const s1_sched_t *sched,
                                     const s1_sys_status_t *sys,
                                     uint8_t save_dirty,
                                     uint8_t ble_enabled) {
    if (!out || !mix) return 0u;
    memset(out, 0, S1_PKT_MST_SNAP_LEN);
    put_hdr(out, S1_PKT_BUS_SNAPSHOT);
    out[4] = 0xFFu;

    uint8_t flags = (uint8_t)((mix->master_mute ? 1u : 0u) |
                              ((mix->dac_enabled ? 1u : 0u) << 1) |
                              ((mix->master_mono ? 1u : 0u) << 2) |
                              ((mix->bpm_running ? 1u : 0u) << 3) |
                              (((sys && sys->midi_clk_on) ? 1u : 0u) << 4) |
                              ((save_dirty ? 1u : 0u) << 5) |
                              ((mix->master_fx_bypass ? 1u : 0u) << 6) |
                              ((mix->master_fade_out ? 1u : 0u) << 7));
    out[5]  = flags;
    out[6]  = mix->master_vol;
    out[7]  = mix->master_trim;
    out[8]  = (uint8_t)mix->master_pan;
    out[9]  = mix->master_lim;
    out[10] = mix->song_root;
    out[11] = mix->song_scale;
    put_u16_le(out + 12, mix->bpm);
    out[14] = sys ? (uint8_t)sys->usb_role : 0u;
    out[15] = sched ? (uint8_t)sched->mode : 0u;
    out[16] = sys ? (uint8_t)sys->wifi_mode : 0u;
    out[17] = ble_enabled ? 1u : 0u;
    out[18] = (uint8_t)mix->master_eq.low_db;
    out[19] = (uint8_t)mix->master_eq.mid_db;
    out[20] = mix->master_eq.mid_frq;
    out[21] = (uint8_t)mix->master_eq.hi_db;
    out[22] = mix->duck.src;
    out[23] = mix->duck.depth;
    out[24] = mix->duck.thresh;
    out[25] = mix->duck.rel;

    for (uint8_t fx = 0u; fx < S1_FX_MASTER_COUNT; fx++) {
        for (uint8_t p = 0u; p < S1_FX_PARAMS; p++) {
            out[26u + (size_t)fx * S1_FX_PARAMS + p] = mix->master_fx[fx].p[p];
        }
    }

    put_u16_le(out + 78, s1_crc16(out, 78u));
    return S1_PKT_MST_SNAP_LEN;
}

size_t s1_proto_pack_sys_diag(uint8_t out[S1_PKT_DIAG_LEN],
                              const s1_mixer_t *mix,
                              const s1_sched_t *sched,
                              const s1_sys_status_t *sys) {
    if (!out) return 0u;
    memset(out, 0, S1_PKT_DIAG_LEN);
    put_hdr(out, S1_PKT_SYS_DIAG);

    if (sys) {
        put_u32_le(out + 4, sys->isr_max_us);
        put_u32_le(out + 8, sys->isr_overruns);
        put_u32_le(out + 12, sys->alnk_max_us);
        uint8_t hf = sys->hub_found ? 1u : 0u;
        uint8_t hp = (uint8_t)(sys->hub_ports & 0x0Fu);
        uint8_t ur = sys->usb_run ? 1u : 0u;
        uint8_t uh = sys->usb_in_host ? 1u : 0u;
        uint8_t ud = sys->usb_dev_conn ? 1u : 0u;
        out[21] = (uint8_t)(hf | (hp << 1) | (ur << 5) | (uh << 6) | (ud << 7));
        out[22] = sys->wifi_clients;
        out[23] = sys->probed;
        copy_str_pad(out + 40, 16u, sys->wifi_ip_str);
        copy_str_pad(out + 56, 6u, sys->version);
    }

    if (sched) {
        put_u32_le(out + 16, sched->txns_per_s);
        uint32_t load = s1_bus_load_pct(sched);
        out[20] = (uint8_t)(load > 255u ? 255u : load);
        for (uint8_t ch = 0u; ch < S1_MAX_CH; ch++) {
            size_t base = 24u + (size_t)ch * 4u;
            uint32_t del = s1_delivery_pct(sched, ch);
            uint32_t eps = sched->st[ch].errs_per_s;
            uint32_t und = mix ? mix->ch[ch].underruns : 0u;
            out[base + 0u] = (uint8_t)(del > 255u ? 255u : del);
            out[base + 1u] = (uint8_t)(eps > 255u ? 255u : eps);
            put_u16_le(out + base + 2u, (uint16_t)(und > 65535u ? 65535u : und));
        }
    }

    put_u16_le(out + 62, s1_crc16(out, 62u));
    return S1_PKT_DIAG_LEN;
}

size_t s1_proto_pack_midi_snapshot(uint8_t out[S1_PKT_MIDI_SNAP_LEN],
                                   uint8_t port,
                                   const s1_midi_ctrl_t *mc,
                                   const s1_midi_port_info_t *info) {
    if (!out || !mc || port >= S1_MIDI_PORTS) return 0u;
    memset(out, 0, S1_PKT_MIDI_SNAP_LEN);
    put_hdr(out, S1_PKT_MIDI_SNAPSHOT);
    out[4] = port;

    const s1_midi_port_t *mp = &mc->port[port];
    uint8_t conn = (info && info->connected) ? 1u : 0u;
    uint8_t armed = (mc->target_mask & (1u << port)) ? 1u : 0u;
    out[5] = (uint8_t)(conn |
                       ((mp->cfg.key_mode ? 1u : 0u) << 1) |
                       ((mp->cfg.clk_en ? 1u : 0u) << 2) |
                       ((mp->hold_on ? 1u : 0u) << 3) |
                       ((mc->layer_all ? 1u : 0u) << 4) |
                       (armed << 5));
    out[6]  = (uint8_t)((mc->active_port & 0x03u) | ((mc->bank & 0x03u) << 4));
    out[7]  = mp->cfg.ch & 0x0Fu;
    out[8]  = mp->cfg.cable & 0x0Fu;
    out[9]  = mp->cfg.vel;
    out[10] = (uint8_t)mp->cfg.oct;
    out[11] = mp->cfg.pgm;
    out[12] = mp->cfg.multi_cc_idx;
    if (info && info->name[0]) {
        for (uint8_t i = 0u; i < 8u && info->name[i] != '\0'; i++) {
            out[13u + i] = (uint8_t)info->name[i];
        }
    }
    for (uint8_t i = 0u; i < S1_MIDI_TOTAL_CCS; i++) {
        uint8_t b = (uint8_t)(i / S1_MIDI_CC_PER_BANK);
        uint8_t k = (uint8_t)(i % S1_MIDI_CC_PER_BANK);
        out[21u + i] = mp->cfg.cc_num[b][k] & 0x7Fu;
        out[33u + i] = mp->cc_val[b][k] & 0x7Fu;
        for (uint8_t j = 0u; j < 4u; j++) {
            char c = mp->cfg.cc_lbl[b][k][j];
            if (c == '\0') break;
            out[45u + (size_t)i * 4u + j] = (uint8_t)c;
        }
    }
    put_u16_le(out + 94, s1_crc16(out, 94u));
    return S1_PKT_MIDI_SNAP_LEN;
}

size_t s1_proto_pack_midi_label(uint8_t out[S1_PKT_MIDI_LBL_LEN],
                                uint8_t port,
                                uint8_t cc_idx,
                                const char lbl[5]) {
    if (!out || port >= S1_MIDI_PORTS || cc_idx >= S1_MIDI_TOTAL_CCS) return 0u;
    memset(out, 0, S1_PKT_MIDI_LBL_LEN);
    put_hdr(out, S1_PKT_MIDI_LABEL);
    out[4] = port;
    out[5] = cc_idx;
    if (lbl) {
        for (uint8_t j = 0u; j < 4u && lbl[j] != '\0'; j++) {
            out[6u + j] = (uint8_t)lbl[j];
        }
    }
    put_u16_le(out + 10, s1_crc16(out, 10u));
    return S1_PKT_MIDI_LBL_LEN;
}

bool s1_proto_apply_midi_label(const uint8_t *buf,
                                 size_t len,
                                 s1_midi_ctrl_t *mc,
                                 uint8_t *port_out) {
    if (!buf || !mc || len < S1_PKT_MIDI_LBL_LEN) return false;
    if (buf[3] != S1_PKT_MIDI_LABEL || !s1_proto_verify_crc(buf, S1_PKT_MIDI_LBL_LEN)) return false;
    uint8_t port   = buf[4];
    uint8_t cc_idx = buf[5];
    if (port >= S1_MIDI_PORTS || cc_idx >= S1_MIDI_TOTAL_CCS) return false;
    uint8_t b = (uint8_t)(cc_idx / S1_MIDI_CC_PER_BANK);
    uint8_t k = (uint8_t)(cc_idx % S1_MIDI_CC_PER_BANK);
    for (uint8_t j = 0u; j < 4u; j++) {
        uint8_t ch = buf[6u + j];
        mc->port[port].cfg.cc_lbl[b][k][j] = (ch >= 0x20u && ch <= 0x7Eu) ? (char)ch : '\0';
    }
    mc->port[port].cfg.cc_lbl[b][k][4] = '\0';
    mc->dirty = 1u;
    if (port_out) *port_out = port;
    return true;
}

size_t s1_proto_pack_simple(uint8_t out[S1_PKT_SIMPLE_LEN], uint8_t pkt_type) {
    if (!out) return 0u;
    put_hdr(out, pkt_type);
    put_u16_le(out + 4, s1_crc16(out, 4u));
    return S1_PKT_SIMPLE_LEN;
}

bool s1_proto_parse_wifi_provision(const uint8_t *buf,
                                   size_t len,
                                   char ssid_out[33],
                                   char pass_out[65]) {
    if (!buf || !ssid_out || !pass_out || len < 8u) return false;
    if (buf[3] != S1_PKT_WIFI_PROVISION) return false;
    uint8_t ssid_len = buf[4];
    uint8_t pass_len = buf[5];
    if (ssid_len == 0u || ssid_len > 32u || pass_len > 63u) return false;
    size_t total = 8u + (size_t)ssid_len + (size_t)pass_len;
    if (len < total || !s1_proto_verify_crc(buf, total)) return false;

    memcpy(ssid_out, buf + 6, ssid_len);
    ssid_out[ssid_len] = '\0';
    if (pass_len > 0u) memcpy(pass_out, buf + 6u + ssid_len, pass_len);
    pass_out[pass_len] = '\0';
    return true;
}

static void sync_voc_notes_from_mask(s1_mixer_t *mix, const s1_ui_t *ui, uint8_t ch,
                                     uint16_t mask, uint8_t last_wk) {
    uint8_t notes[S1_VOC_VOICES];
    s1_voc_cfg_t eff = s1_mixer_eff_voc(mix, ch);
    s1_voc_build_notes(&eff, mask, last_wk, notes);
    (void)ui;
    for (uint8_t v = 0u; v < S1_VOC_VOICES; v++) {
        mix->voc_notes[v] = notes[v];
    }
}

bool s1_proto_apply_param(s1_mixer_t *mix,
                          s1_ui_t *ui,
                          const s1_param_evt_t *evt,
                          uint32_t now_ms,
                          s1_ui_actions_t *act) {
    if (act) memset(act, 0, sizeof(*act));
    if (!mix || !evt) return false;

    int8_t sc = evt->scope;
    int v = (int)evt->val;

    switch (evt->group) {
    case S1_PG_STRIP:
        if (sc >= 0 && sc < (int8_t)S1_MAX_CH) {
            s1_mix_ch_t *c = &mix->ch[sc];
            switch (evt->param) {
            case S1_P_STRIP_LEVEL: c->level = (uint8_t)clamp_i(v, 0, 255); return true;
            case S1_P_STRIP_PAN:   c->pan   = (int8_t)clamp_i(v, -64, 64); return true;
            case S1_P_STRIP_MUTE:  c->mute  = v ? 1u : 0u; return true;
            case S1_P_STRIP_SOLO:  c->solo  = v ? 1u : 0u; return true;
            case S1_P_STRIP_FX_BYP: c->fx_bypass = v ? 1u : 0u; return true;
            default: return false;
            }
        } else if (sc == S1_SCOPE_MASTER) {
            switch (evt->param) {
            case S1_P_STRIP_LEVEL: mix->master_vol  = (uint8_t)clamp_i(v, 0, 255); return true;
            case S1_P_STRIP_PAN:   mix->master_pan  = (int8_t)clamp_i(v, -64, 64); return true;
            case S1_P_STRIP_MUTE:  mix->master_mute = v ? 1u : 0u; return true;
            case S1_P_MST_TRIM:    mix->master_trim = (uint8_t)clamp_i(v, 0, 255); return true;
            case S1_P_MST_LIM:     mix->master_lim  = (uint8_t)clamp_i(v, 0, 255); return true;
            case S1_P_MST_MONO:    mix->master_mono = v ? 1u : 0u; return true;
            case S1_P_MST_DAC:     mix->dac_enabled = v ? 1u : 0u; return true;
            case S1_P_MST_ROOT:    mix->song_root   = (uint8_t)clamp_i(v, 0, 11); return true;
            case S1_P_MST_SCALE:   mix->song_scale  = (uint8_t)clamp_i(v, 0, (int)S1_VOC_SCL_COUNT - 1); return true;
            case S1_P_MST_BPM:     mix->bpm         = (uint16_t)clamp_i(v, S1_BPM_MIN, S1_BPM_MAX); return true;
            case S1_P_STRIP_FX_BYP: mix->master_fx_bypass = v ? 1u : 0u; return true;
            case S1_P_MST_FADE:    mix->master_fade_out  = v ? 1u : 0u; return true;
            default: return false;
            }
        }
        return false;

    case S1_PG_IN:
        if (sc < 0 || sc >= (int8_t)S1_MAX_CH) return false;
        switch (evt->param) {
        case S1_P_IN_PRE_DB: mix->ch[sc].in_cfg.pre_db    = (int8_t)clamp_i(v, -12, 18); return true;
        case S1_P_IN_MODE:   mix->ch[sc].in_cfg.in_mode   = (uint8_t)clamp_i(v, 0, (int)S1_IN_MODE_COUNT - 1); return true;
        case S1_P_IN_PHASE:  mix->ch[sc].in_cfg.phase_inv = v ? 1u : 0u; return true;
        case S1_P_IN_LOWCUT: mix->ch[sc].in_cfg.low_cut   = (uint8_t)clamp_i(v, 0, 3); return true;
        default: return false;
        }

    case S1_PG_FX: {
        if (evt->param >= S1_FX_PARAMS) return false;
        uint8_t uv = (uint8_t)clamp_i(v, 0, 255);
        if (sc == S1_SCOPE_MASTER) {
            if (evt->slot >= S1_FX_MASTER_COUNT) return false;
            mix->master_fx[evt->slot].p[evt->param] = uv;
            if (ui) {
                ui->selected_ch = S1_SCOPE_MASTER;
                ui->focused_fx  = evt->slot;
            }
            return true;
        }
        if (sc >= 0 && sc < (int8_t)S1_MAX_CH) {
            if (evt->slot >= S1_FX_COUNT) return false;
            mix->ch[sc].fx[evt->slot].p[evt->param] = uv;
            if (ui) {
                ui->selected_ch = sc;
                ui->focused_fx  = evt->slot;
            }
            return true;
        }
        return false;
    }

    case S1_PG_VOC: {
        if (sc < 0 || sc >= (int8_t)S1_MAX_CH) return false;
        s1_voc_cfg_t *vc = &mix->ch[sc].voc;
        switch (evt->param) {
        case S1_P_VOC_ENABLE:
            if (v) {
                mix->voc_ch = sc;
                if (ui) ui->selected_ch = sc;
            } else if (mix->voc_ch == sc) {
                mix->voc_ch = -1;
                for (uint8_t i = 0u; i < S1_VOC_VOICES; i++) mix->voc_notes[i] = 0u;
                if (ui) {
                    ui->voc_hold = 0u;
                    ui->voc_latch_wmask = 0u;
                }
            }
            return true;
        case S1_P_VOC_MIX:     vc->mix     = (uint8_t)clamp_i(v, 0, 255); return true;
        case S1_P_VOC_CARRIER: vc->carrier = (uint8_t)clamp_i(v, 0, (int)S1_VOC_CAR_COUNT - 1); return true;
        case S1_P_VOC_ROOT:    vc->root    = (uint8_t)clamp_i(v, 0, 11); return true;
        case S1_P_VOC_SCALE:   vc->scale   = (uint8_t)clamp_i(v, 0, (int)S1_VOC_SCL_COUNT - 1); return true;
        case S1_P_VOC_CHORD:   vc->chord   = (uint8_t)clamp_i(v, 0, (int)S1_VOC_CHD_COUNT - 1); return true;
        case S1_P_VOC_OCTAVE:  vc->octave  = (int8_t)clamp_i(v, -1, 1); return true;
        case S1_P_VOC_FORMANT: vc->formant = (int8_t)clamp_i(v, -3, 3); return true;
        case S1_P_VOC_RELEASE: vc->release = (uint8_t)clamp_i(v, 0, 255); return true;
        case S1_P_VOC_KEY_OVR: vc->key_ovr = v ? 1u : 0u; return true;
        case S1_P_VOC_HOLD:
            if (ui) {
                ui->voc_hold = v ? 1u : 0u;
                if (!ui->voc_hold) {
                    ui->voc_latch_wmask = 0u;
                    if (mix->voc_ch == sc) {
                        for (uint8_t i = 0u; i < S1_VOC_VOICES; i++) mix->voc_notes[i] = 0u;
                    }
                }
            }
            return true;
        case S1_P_VOC_WKEYS: {
            uint16_t wmask = (uint16_t)evt->val;
            uint8_t last_wk = (evt->slot < S1_VOC_WHITE_KEYS) ? evt->slot : 0u;
            if (mix->voc_ch != sc) mix->voc_ch = sc;
            if (ui) {
                ui->voc_last_wkey = last_wk;
                if (ui->voc_hold && wmask != 0u) ui->voc_latch_wmask |= wmask;
            }
            uint16_t eff_mask = (ui && ui->voc_hold) ? (uint16_t)(ui->voc_latch_wmask | wmask) : wmask;
            sync_voc_notes_from_mask(mix, ui, (uint8_t)sc, eff_mask, last_wk);
            return true;
        }
        default:
            return false;
        }
    }

    case S1_PG_GLO:
        if (sc != S1_SCOPE_SYS || !act) return false;
        switch (evt->param) {
        case S1_P_GLO_USB_ROLE:
            act->set_usb_role = 1u;
            act->new_usb_role = (s1_usb_role_t)clamp_i(v, 0, 2);
            return true;
        case S1_P_GLO_POLL_MODE:
            act->set_poll_mode = 1u;
            act->new_poll_mode = (s1_poll_mode_t)clamp_i(v, 0, 1);
            return true;
        case S1_P_GLO_WIFI_MODE:
            act->set_wifi_mode = 1u;
            act->new_wifi_mode = (s1_wifi_mode_t)clamp_i(v, 0, 2);
            return true;
        case S1_P_GLO_MIDI_CLK:
            act->set_midi_clk = 1u;
            act->new_midi_clk = v ? 1u : 0u;
            return true;
        case S1_P_GLO_BLE_EN:
            act->set_ble_enable = 1u;
            act->new_ble_enable = v ? 1u : 0u;
            return true;
        default:
            return false;
        }

    case S1_PG_ACTION:
        switch (evt->param) {
        case S1_P_ACT_SAVE:
            if (act) act->trigger_save = 1u;
            if (ui) s1_ui_hud(ui, "SAVED", now_ms);
            return true;
        case S1_P_ACT_USB_RESCAN:
            if (act) act->trigger_rescan = 1u;
            if (ui) s1_ui_hud(ui, "USB RESCAN...", now_ms);
            return true;
        case S1_P_ACT_RESET_FX:
            if (sc == S1_SCOPE_MASTER && evt->slot < S1_FX_MASTER_COUNT) {
                s1_mixer_reset_fx(mix, S1_SCOPE_MASTER, evt->slot);
                return true;
            }
            if (sc >= 0 && sc < (int8_t)S1_MAX_CH && evt->slot < S1_FX_COUNT) {
                s1_mixer_reset_fx(mix, sc, evt->slot);
                return true;
            }
            return false;
        case S1_P_ACT_RESET_BUS:
            if (sc == S1_SCOPE_MASTER) {
                s1_mixer_reset_master(mix);
                if (ui) s1_ui_hud(ui, "MST RESET", now_ms);
                return true;
            }
            if (sc >= 0 && sc < (int8_t)S1_MAX_CH) {
                s1_mixer_reset_channel(mix, (uint8_t)sc);
                if (ui) {
                    char msg[40];
                    snprintf(msg, sizeof(msg), "CH%d RESET", (int)sc + 1);
                    s1_ui_hud(ui, msg, now_ms);
                }
                return true;
            }
            return false;
        case S1_P_ACT_TAP_TEMPO:
            if (!ui) return false;
            s1_ui_tap_tempo(ui, mix, now_ms);
            return true;
        case S1_P_ACT_MIDI_TRANSPORT:
            mix->bpm_running = v ? 1u : 0u;
            if (act) act->midi_transport = mix->bpm_running ? 1u : 2u;
            if (ui) {
                char msg[40];
                snprintf(msg, sizeof(msg), "CLK %s %uBPM",
                         mix->bpm_running ? "PLAY" : "STOP", (unsigned)mix->bpm);
                s1_ui_hud(ui, msg, now_ms);
            }
            return true;
        case S1_P_ACT_FOCUS:
            if (!ui) return false;
            if (sc >= S1_SCOPE_MASTER && sc < (int8_t)S1_MAX_CH) {
                ui->selected_ch = sc;
                ui->held_ch = -1;
            }
            if (evt->slot < S1_FX_COUNT) {
                ui->focused_fx = (ui->selected_ch < 0 && evt->slot >= S1_FX_MASTER_COUNT)
                                     ? (uint8_t)S1_FX_LPF : evt->slot;
            }
            if (v >= 0 && v <= (int)S1_KMODE_VOC) {
                ui->k_mode = (s1_kmode_t)v;
            }
            mix->tuner_ch = (ui->k_mode == S1_KMODE_FX &&
                             ui->focused_fx == S1_FX_TUNE &&
                             ui->selected_ch >= 0)
                                ? ui->selected_ch
                                : -1;
            return true;
        default:
            return false;
        }

    case S1_PG_EQ: {
        s1_eq_cfg_t *eq = (sc == S1_SCOPE_MASTER) ? &mix->master_eq :
                          (sc >= 0 && sc < (int8_t)S1_MAX_CH) ? &mix->ch[sc].eq : NULL;
        if (!eq) return false;
        switch (evt->param) {
        case S1_P_EQ_LOW: eq->low_db  = (int8_t)clamp_i(v, -12, 12); return true;
        case S1_P_EQ_MID: eq->mid_db  = (int8_t)clamp_i(v, -12, 12); return true;
        case S1_P_EQ_FRQ: eq->mid_frq = (uint8_t)clamp_i(v, 0, 255); return true;
        case S1_P_EQ_HI:  eq->hi_db   = (int8_t)clamp_i(v, -12, 12); return true;
        default: return false;
        }
    }

    case S1_PG_DUCK:
        if (sc != S1_SCOPE_MASTER) return false;
        switch (evt->param) {
        case S1_P_DUCK_SRC: mix->duck.src    = (uint8_t)clamp_i(v, 0, (int)S1_MAX_CH); return true;
        case S1_P_DUCK_DEP: mix->duck.depth  = (uint8_t)clamp_i(v, 0, 255); return true;
        case S1_P_DUCK_THR: mix->duck.thresh = (uint8_t)clamp_i(v, 0, 255); return true;
        case S1_P_DUCK_REL: mix->duck.rel    = (uint8_t)clamp_i(v, 0, 255); return true;
        default: return false;
        }

    case S1_PG_MIDI: {
        if (!ui) return false;
        s1_midi_ctrl_t *mc = &ui->midi;
        s1_midi_out_buf_t *mout = act ? &act->midi_out : NULL;
        if (evt->param == S1_P_MIDI_LAYER_ALL) {
            mc->layer_all = v ? 1u : 0u;
            if (mc->layer_all && ui->midi_conn_mask != 0u) {
                mc->target_mask = ui->midi_conn_mask;
            } else {
                mc->target_mask = (uint8_t)(1u << (mc->active_port & 3u));
            }
            return true;
        }
        if (evt->param == S1_P_MIDI_ACTIVE_PORT) {
            uint8_t ap = (uint8_t)clamp_i(v, 0, (int)S1_MIDI_PORTS - 1);
            s1_midi_ctrl_select_port(mc, ap, mout);
            return true;
        }
        if (evt->param == S1_P_MIDI_BANK) {
            mc->bank = (uint8_t)clamp_i(v, 0, (int)S1_MIDI_BANK_COUNT - 1);
            return true;
        }
        if (evt->param == S1_P_MIDI_PANIC) {
            s1_midi_ctrl_panic(mc, mout);
            return true;
        }
        if (sc < 0 || sc >= (int8_t)S1_MIDI_PORTS) return false;
        uint8_t p = (uint8_t)sc;
        s1_midi_port_t *mp = &mc->port[p];
        switch (evt->param) {
        case S1_P_MIDI_CH:
            s1_midi_ctrl_release_port(mc, p, mout);
            mp->cfg.ch = (uint8_t)clamp_i(v, 0, 15);
            mc->dirty  = 1u;
            return true;
        case S1_P_MIDI_CABLE:
            s1_midi_ctrl_release_port(mc, p, mout);
            mp->cfg.cable = (uint8_t)clamp_i(v, 0, 15);
            mc->dirty     = 1u;
            return true;
        case S1_P_MIDI_VEL:
            mp->cfg.vel = (uint8_t)clamp_i(v, 1, 127);
            mc->dirty   = 1u;
            return true;
        case S1_P_MIDI_OCT:
            s1_midi_ctrl_release_port(mc, p, mout);
            mp->cfg.oct = (int8_t)clamp_i(v, -3, 3);
            mc->dirty   = 1u;
            return true;
        case S1_P_MIDI_KEY_MODE:
            s1_midi_ctrl_release_port(mc, p, mout);
            mp->cfg.key_mode = v ? S1_MIDI_KEY_SCL : S1_MIDI_KEY_CHR;
            mc->dirty        = 1u;
            return true;
        case S1_P_MIDI_CLK_EN:
            mp->cfg.clk_en = v ? 1u : 0u;
            mc->dirty      = 1u;
            if (act) {
                act->set_midi_clk_mask = 1u;
                act->midi_clk_mask     = s1_midi_ctrl_clk_mask(mc);
            }
            return true;
        case S1_P_MIDI_PGM: {
            uint8_t pgm = (uint8_t)clamp_i(v, 0, 127);
            mp->cfg.pgm     = pgm;
            mp->pgm_pending = 0u;
            mc->dirty       = 1u;
            if (mout && mout->cnt < S1_MIDI_OUT_CAP) {
                mout->evts[mout->cnt].port_mask = (uint8_t)(1u << p);
                mout->evts[mout->cnt].coalesce  = 0u;
                mout->evts[mout->cnt].ump       = s1_midi_ump_pgm(mp->cfg.cable, mp->cfg.ch, pgm);
                mout->cnt++;
            }
            return true;
        }
        case S1_P_MIDI_HOLD:
            if (v) {
                mp->hold_on = 1u;
            } else {
                uint8_t prev_mask = mc->target_mask;
                uint8_t prev_ap   = mc->active_port;
                mc->active_port   = p;
                mc->target_mask   = (uint8_t)(1u << p);
                if (mp->hold_on) s1_midi_ctrl_toggle_hold(mc, mout);
                mc->target_mask   = prev_mask;
                mc->active_port   = prev_ap;
            }
            return true;
        case S1_P_MIDI_LAYER_BIT:
            if (v) {
                mc->target_mask |= (uint8_t)(1u << p);
            } else if (p != mc->active_port) {
                mc->target_mask &= (uint8_t)~(1u << p);
                mc->layer_all    = 0u;
            }
            return true;
        case S1_P_MIDI_MULTI_IDX:
            mp->cfg.multi_cc_idx = (uint8_t)clamp_i(v, 0, (int)S1_MIDI_TOTAL_CCS - 1);
            mc->dirty            = 1u;
            return true;
        case S1_P_MIDI_CC_NUM:
            if (evt->slot >= S1_MIDI_TOTAL_CCS) return false;
            mp->cfg.cc_num[evt->slot / S1_MIDI_CC_PER_BANK][evt->slot % S1_MIDI_CC_PER_BANK] =
                (uint8_t)clamp_i(v, 0, 127);
            mc->dirty = 1u;
            return true;
        case S1_P_MIDI_CC_VAL:
            if (evt->slot >= S1_MIDI_TOTAL_CCS) return false;
            s1_midi_ctrl_set_cc_direct(mc, p, evt->slot, (uint8_t)clamp_i(v, 0, 127), mout);
            return true;
        case S1_P_MIDI_NOTE:
            if (evt->slot > 127u) return false;
            s1_midi_ctrl_send_note_direct(mc, p, evt->slot, (uint8_t)clamp_i(v, 0, 127), mout);
            return true;
        case S1_P_MIDI_RESET:
            s1_midi_ctrl_release_port(mc, p, mout);
            s1_midi_port_reset(mp);
            mc->dirty = 1u;
            if (act) {
                act->set_midi_clk_mask = 1u;
                act->midi_clk_mask     = s1_midi_ctrl_clk_mask(mc);
            }
            return true;
        default:
            return false;
        }
    }

    default:
        return false;
    }
}
