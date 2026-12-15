/* SPDX-License-Identifier: MPL-2.0 */
#include "s1_midi_ctrl.h"
#include "../mix/s1_vocoder.h"
#include <stdio.h>
#include <string.h>

static const uint8_t k_def_cc_num[S1_MIDI_CC_BANKS][S1_MIDI_CC_PER_BANK] = {
    { 74u, 71u, 73u, 72u }, /* 1/4 SYNTH */
    {  1u, 11u, 91u, 93u }, /* 2/4 MOD/FX */
    {  7u, 10u, 64u, 75u }  /* 3/4 MIX/USR */
};

static const char k_def_cc_lbl[S1_MIDI_CC_BANKS][S1_MIDI_CC_PER_BANK][5] = {
    { "CUT", "RES", "ATK", "REL" },
    { "MOD", "EXP", "REV", "CHO" },
    { "VOL", "PAN", "SUS", "BRT" }
};

static const uint8_t k_def_cc_val[S1_MIDI_CC_BANKS][S1_MIDI_CC_PER_BANK] = {
    {  96u,  24u, 16u, 48u },
    {   0u, 127u, 32u,  0u },
    { 100u,  64u,  0u, 64u }
};

static const uint8_t k_white_keys[S1_VOC_WHITE_KEYS] = {
    0u, 2u, 4u, 6u, 7u, 9u, 11u, 12u, 14u, 16u, 18u, 19u, 21u, 23u, 24u, 26u
};

typedef struct {
    uint8_t len;
    uint8_t iv[12];
} midi_scl_def_t;

static const midi_scl_def_t k_midi_scales[S1_VOC_SCL_COUNT] = {
    { 12u, { 0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u } },
    {  7u, { 0u, 2u, 4u, 5u, 7u, 9u, 11u } },
    {  7u, { 0u, 2u, 3u, 5u, 7u, 8u, 10u } },
    {  7u, { 0u, 2u, 3u, 5u, 7u, 9u, 10u } },
    {  7u, { 0u, 2u, 4u, 5u, 7u, 9u, 10u } },
    {  5u, { 0u, 2u, 4u, 7u, 9u } },
    {  5u, { 0u, 3u, 5u, 7u, 10u } },
    {  6u, { 0u, 3u, 5u, 6u, 7u, 10u } }
};

static inline int clamp_i(int v, int lo, int hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

static inline int wrap_i(int v, int mod) {
    int r = v % mod;
    return (r < 0) ? (r + mod) : r;
}

static void emit_evt(s1_midi_out_buf_t *out, uint8_t port_mask, uint32_t ump, bool coalesce) {
    if (!out || port_mask == 0u || out->cnt >= S1_MIDI_OUT_CAP) return;
    out->evts[out->cnt].port_mask = (uint8_t)(port_mask & 0x0Fu);
    out->evts[out->cnt].coalesce  = coalesce ? 1u : 0u;
    out->evts[out->cnt].ump       = ump;
    out->cnt++;
}

static int find_white_key_deg(uint8_t key_idx) {
    for (uint8_t w = 0u; w < S1_VOC_WHITE_KEYS; w++) {
        if (k_white_keys[w] == key_idx) return (int)w;
    }
    return -1;
}

static bool note_in_arr(const uint8_t arr[S1_MIDI_MAX_HOLD], uint8_t note) {
    for (uint8_t i = 0u; i < S1_MIDI_MAX_HOLD; i++) {
        if (arr[i] == note) return true;
    }
    return false;
}

static bool add_note_slot(uint8_t arr[S1_MIDI_MAX_HOLD], uint8_t note) {
    if (note_in_arr(arr, note)) return true;
    for (uint8_t i = 0u; i < S1_MIDI_MAX_HOLD; i++) {
        if (arr[i] == 0xFFu) {
            arr[i] = note;
            return true;
        }
    }
    return false;
}

static void remove_note_slot(uint8_t arr[S1_MIDI_MAX_HOLD], uint8_t note) {
    for (uint8_t i = 0u; i < S1_MIDI_MAX_HOLD; i++) {
        if (arr[i] == note) arr[i] = 0xFFu;
    }
}

static bool any_note_in_arr(const uint8_t arr[S1_MIDI_MAX_HOLD]) {
    for (uint8_t i = 0u; i < S1_MIDI_MAX_HOLD; i++) {
        if (arr[i] != 0xFFu) return true;
    }
    return false;
}

static void release_note_array(s1_midi_port_t *p, uint8_t port, uint8_t arr[S1_MIDI_MAX_HOLD],
                               const uint8_t skip_if_in[S1_MIDI_MAX_HOLD], s1_midi_out_buf_t *out) {
    uint8_t pmask = (uint8_t)(1u << port);
    for (uint8_t i = 0u; i < S1_MIDI_MAX_HOLD; i++) {
        uint8_t n = arr[i];
        if (n == 0xFFu) continue;
        arr[i] = 0xFFu;
        if (!skip_if_in || !note_in_arr(skip_if_in, n)) {
            emit_evt(out, pmask, s1_midi_ump_note_off(p->cfg.cable, p->cfg.ch, n), false);
        }
    }
}

void s1_midi_dev_cfg_default(s1_midi_dev_cfg_t *cfg) {
    if (!cfg) return;
    memset(cfg, 0, sizeof(*cfg));
    cfg->ch           = 0u;
    cfg->cable        = 0u;
    cfg->vel          = 100u;
    cfg->oct          = 0;
    cfg->key_mode     = S1_MIDI_KEY_CHR;
    cfg->clk_en       = 1u;
    cfg->pgm          = S1_MIDI_PGM_UNSET;
    cfg->multi_cc_idx = 0u;
    for (uint8_t b = 0u; b < S1_MIDI_CC_BANKS; b++) {
        for (uint8_t k = 0u; k < S1_MIDI_CC_PER_BANK; k++) {
            cfg->cc_num[b][k] = k_def_cc_num[b][k];
            memcpy(cfg->cc_lbl[b][k], k_def_cc_lbl[b][k], 5u);
        }
    }
}

void s1_midi_port_reset(s1_midi_port_t *p) {
    if (!p) return;
    memset(p, 0, sizeof(*p));
    s1_midi_dev_cfg_default(&p->cfg);
    for (uint8_t b = 0u; b < S1_MIDI_CC_BANKS; b++) {
        for (uint8_t k = 0u; k < S1_MIDI_CC_PER_BANK; k++) {
            p->cc_val[b][k] = k_def_cc_val[b][k];
        }
    }
    for (uint8_t i = 0u; i < S1_MIDI_MAX_HOLD; i++) {
        p->held_notes[i] = 0xFFu;
        p->live_notes[i] = 0xFFu;
        p->live_keys[i]  = 0xFFu;
    }
}

void s1_midi_ctrl_init(s1_midi_ctrl_t *mc) {
    if (!mc) return;
    memset(mc, 0, sizeof(*mc));
    for (uint8_t p = 0u; p < S1_MIDI_PORTS; p++) {
        s1_midi_port_reset(&mc->port[p]);
    }
    mc->active_port = 0u;
    mc->target_mask = 0x01u;
    mc->layer_all   = 0u;
    mc->bank        = 0u;
    mc->edit_open   = 0u;
    mc->edit_page   = 0u;
    mc->dirty       = 0u;
}

const char *s1_midi_bank_name(uint8_t bank) {
    static const char *const k_names[S1_MIDI_BANK_COUNT] = {
        "SYNTH", "MOD/FX", "MIX/USR", "MULTI"
    };
    return (bank < S1_MIDI_BANK_COUNT) ? k_names[bank] : "SYNTH";
}

void s1_midi_note_name(uint8_t midi_note, char out[6]) {
    static const char *const k_n[12] = {
        "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
    };
    if (!out) return;
    int oct = (int)(midi_note / 12u) - 1;
    snprintf(out, 6u, "%s%d", k_n[midi_note % 12u], oct);
}

uint8_t s1_midi_connected_mask(const s1_midi_port_info_t infos[S1_MIDI_PORTS]) {
    if (!infos) return 0u;
    uint8_t m = 0u;
    for (uint8_t i = 0u; i < S1_MIDI_PORTS; i++) {
        if (infos[i].connected) m |= (uint8_t)(1u << i);
    }
    return m;
}

uint8_t s1_midi_ctrl_clk_mask(const s1_midi_ctrl_t *mc) {
    if (!mc) return 0x0Fu;
    uint8_t m = 0u;
    for (uint8_t p = 0u; p < S1_MIDI_PORTS; p++) {
        if (mc->port[p].cfg.clk_en) m |= (uint8_t)(1u << p);
    }
    return m;
}

void s1_midi_ctrl_sync_ports(s1_midi_ctrl_t *mc, const s1_midi_port_info_t infos[S1_MIDI_PORTS]) {
    if (!mc || !infos) return;
    uint8_t cm = s1_midi_connected_mask(infos);
    if (cm == 0u) {
        mc->target_mask = (uint8_t)(1u << (mc->active_port & 3u));
        return;
    }
    if (!(cm & (1u << mc->active_port))) {
        for (uint8_t p = 0u; p < S1_MIDI_PORTS; p++) {
            if (cm & (1u << p)) {
                mc->active_port = p;
                break;
            }
        }
    }
    if (mc->layer_all) {
        mc->target_mask = cm;
    } else {
        mc->target_mask &= cm;
        mc->target_mask |= (uint8_t)(1u << mc->active_port);
    }
}

int s1_midi_ctrl_key_to_note(const s1_midi_ctrl_t *mc, uint8_t port, uint8_t key_idx,
                             uint8_t song_root, uint8_t song_scale) {
    if (!mc || port >= S1_MIDI_PORTS || key_idx >= S1_MIDI_KEY_COUNT) return -1;
    const s1_midi_dev_cfg_t *c = &mc->port[port].cfg;
    int oct = clamp_i((int)c->oct, -3, 3);
    if (c->key_mode == S1_MIDI_KEY_SCL) {
        int deg = find_white_key_deg(key_idx);
        if (deg < 0) return -1;
        uint8_t sidx = (song_scale < S1_VOC_SCL_COUNT) ? song_scale : (uint8_t)S1_VOC_SCL_MAJ;
        const midi_scl_def_t *sd = &k_midi_scales[sidx];
        uint8_t octs = (uint8_t)(deg / (int)sd->len);
        uint8_t step = (uint8_t)(deg % (int)sd->len);
        int note = 48 + (int)(song_root % 12u) + oct * 12 + (int)octs * 12 + (int)sd->iv[step];
        return clamp_i(note, 0, 127);
    }
    int note = 53 + (int)key_idx + oct * 12; /* key 0 = F3 (53), key 7 = C4 (60) */
    return clamp_i(note, 0, 127);
}

void s1_midi_ctrl_handle_keys(s1_midi_ctrl_t *mc, uint32_t keys_down, uint32_t prev_keys,
                              uint8_t song_root, uint8_t song_scale, s1_midi_out_buf_t *out) {
    if (!mc) return;
    uint32_t down = keys_down & ((1u << S1_MIDI_KEY_COUNT) - 1u);
    uint32_t prev = prev_keys & ((1u << S1_MIDI_KEY_COUNT) - 1u);
    uint32_t pressed  = down & ~prev;
    uint32_t released = prev & ~down;
    if (!pressed && !released) return;

    for (uint8_t p = 0u; p < S1_MIDI_PORTS; p++) {
        if (!(mc->target_mask & (1u << p))) continue;
        s1_midi_port_t *mp = &mc->port[p];
        uint8_t pmask = (uint8_t)(1u << p);

        if (released) {
            for (uint8_t i = 0u; i < S1_MIDI_MAX_HOLD; i++) {
                uint8_t k = mp->live_keys[i];
                uint8_t n = mp->live_notes[i];
                if (k >= S1_MIDI_KEY_COUNT || n == 0xFFu) continue;
                if (released & (1u << k)) {
                    mp->live_keys[i]  = 0xFFu;
                    mp->live_notes[i] = 0xFFu;
                    if (!mp->hold_on && !note_in_arr(mp->live_notes, n) && !note_in_arr(mp->held_notes, n)) {
                        emit_evt(out, pmask, s1_midi_ump_note_off(mp->cfg.cable, mp->cfg.ch, n), false);
                    }
                }
            }
        }

        if (pressed) {
            bool had_live = any_note_in_arr(mp->live_notes);
            bool cleared_old_latch = false;
            for (uint8_t k = 0u; k < S1_MIDI_KEY_COUNT; k++) {
                if (!(pressed & (1u << k))) continue;
                int note = s1_midi_ctrl_key_to_note(mc, p, k, song_root, song_scale);
                if (note < 0) continue;
                if (mp->hold_on && !had_live && !cleared_old_latch) {
                    cleared_old_latch = true;
                    release_note_array(mp, p, mp->held_notes, mp->live_notes, out);
                }
                uint8_t n = (uint8_t)note;
                for (uint8_t i = 0u; i < S1_MIDI_MAX_HOLD; i++) {
                    if (mp->live_keys[i] == 0xFFu) {
                        mp->live_keys[i]  = k;
                        mp->live_notes[i] = n;
                        break;
                    }
                }
                if (mp->hold_on) (void)add_note_slot(mp->held_notes, n);
                emit_evt(out, pmask, s1_midi_ump_note_on(mp->cfg.cable, mp->cfg.ch, n, mp->cfg.vel), false);
            }
        }
    }
}

void s1_midi_ctrl_release_live(s1_midi_ctrl_t *mc, s1_midi_out_buf_t *out) {
    if (!mc) return;
    for (uint8_t p = 0u; p < S1_MIDI_PORTS; p++) {
        s1_midi_port_t *mp = &mc->port[p];
        uint8_t pmask = (uint8_t)(1u << p);
        for (uint8_t i = 0u; i < S1_MIDI_MAX_HOLD; i++) {
            uint8_t n = mp->live_notes[i];
            mp->live_notes[i] = 0xFFu;
            mp->live_keys[i]  = 0xFFu;
            if (n != 0xFFu && !mp->hold_on && !note_in_arr(mp->held_notes, n)) {
                emit_evt(out, pmask, s1_midi_ump_note_off(mp->cfg.cable, mp->cfg.ch, n), false);
            }
        }
    }
}

void s1_midi_ctrl_release_port(s1_midi_ctrl_t *mc, uint8_t port, s1_midi_out_buf_t *out) {
    if (!mc || port >= S1_MIDI_PORTS) return;
    s1_midi_port_t *mp = &mc->port[port];
    for (uint8_t i = 0u; i < S1_MIDI_MAX_HOLD; i++) mp->live_keys[i] = 0xFFu;
    release_note_array(mp, port, mp->live_notes, mp->held_notes, out);
    release_note_array(mp, port, mp->held_notes, NULL, out);
    mp->hold_on = 0u;
}

void s1_midi_ctrl_toggle_hold(s1_midi_ctrl_t *mc, s1_midi_out_buf_t *out) {
    if (!mc) return;
    uint8_t ap = mc->active_port & 3u;
    uint8_t next_hold = mc->port[ap].hold_on ? 0u : 1u;
    for (uint8_t p = 0u; p < S1_MIDI_PORTS; p++) {
        if (!(mc->target_mask & (1u << p))) continue;
        s1_midi_port_t *mp = &mc->port[p];
        mp->hold_on = next_hold;
        if (next_hold) {
            for (uint8_t i = 0u; i < S1_MIDI_MAX_HOLD; i++) {
                if (mp->live_notes[i] != 0xFFu) (void)add_note_slot(mp->held_notes, mp->live_notes[i]);
            }
        } else {
            release_note_array(mp, p, mp->held_notes, mp->live_notes, out);
        }
    }
}

void s1_midi_ctrl_panic(s1_midi_ctrl_t *mc, s1_midi_out_buf_t *out) {
    if (!mc) return;
    for (uint8_t p = 0u; p < S1_MIDI_PORTS; p++) {
        s1_midi_port_t *mp = &mc->port[p];
        s1_midi_ctrl_release_port(mc, p, out);
        uint8_t pmask = (uint8_t)(1u << p);
        emit_evt(out, pmask, s1_midi_ump_cc(mp->cfg.cable, mp->cfg.ch, 123u, 0u), false);
        emit_evt(out, pmask, s1_midi_ump_cc(mp->cfg.cable, mp->cfg.ch, 120u, 0u), false);
    }
}

void s1_midi_ctrl_select_port(s1_midi_ctrl_t *mc, uint8_t port, s1_midi_out_buf_t *out) {
    if (!mc || port >= S1_MIDI_PORTS) return;
    s1_midi_ctrl_release_live(mc, out);
    mc->active_port = port;
    mc->layer_all   = 0u;
    mc->target_mask = (uint8_t)(1u << port);
}

void s1_midi_ctrl_cycle_port(s1_midi_ctrl_t *mc, uint8_t conn_mask, s1_midi_out_buf_t *out) {
    if (!mc || conn_mask == 0u) return;
    for (uint8_t off = 1u; off <= S1_MIDI_PORTS; off++) {
        uint8_t cand = (uint8_t)((mc->active_port + off) & 3u);
        if (conn_mask & (1u << cand)) {
            s1_midi_ctrl_select_port(mc, cand, out);
            return;
        }
    }
}

void s1_midi_ctrl_toggle_layer_all(s1_midi_ctrl_t *mc, uint8_t conn_mask) {
    if (!mc) return;
    mc->layer_all = mc->layer_all ? 0u : 1u;
    if (mc->layer_all && conn_mask != 0u) {
        mc->target_mask = conn_mask;
    } else {
        mc->target_mask = (uint8_t)(1u << (mc->active_port & 3u));
    }
}

void s1_midi_ctrl_toggle_port_layer(s1_midi_ctrl_t *mc, uint8_t port, s1_midi_out_buf_t *out) {
    if (!mc || port >= S1_MIDI_PORTS) return;
    if (port == mc->active_port) return;
    uint8_t bit = (uint8_t)(1u << port);
    if (mc->target_mask & bit) {
        s1_midi_port_t *mp = &mc->port[port];
        for (uint8_t i = 0u; i < S1_MIDI_MAX_HOLD; i++) mp->live_keys[i] = 0xFFu;
        release_note_array(mp, port, mp->live_notes, mp->held_notes, out);
        mc->target_mask &= (uint8_t)~bit;
        mc->layer_all = 0u;
    } else {
        mc->target_mask |= bit;
    }
}

static int cc_knob_delta(int8_t d) {
    int a = (d < 0) ? -(int)d : (int)d;
    int mult = (a >= 3) ? 6 : (a == 2 ? 3 : 1);
    return (int)d * mult;
}

void s1_midi_ctrl_turn_cc(s1_midi_ctrl_t *mc, uint8_t knob, int8_t delta,
                          uint8_t conn_mask, s1_midi_out_buf_t *out,
                          char *hud, size_t hud_cap) {
    if (!mc || knob >= S1_MIDI_CC_PER_BANK || delta == 0) return;
    int step = cc_knob_delta(delta);

    if (mc->bank == S1_MIDI_BANK_MULTI) {
        uint8_t port = knob;
        s1_midi_port_t *mp = &mc->port[port];
        uint8_t idx = (mp->cfg.multi_cc_idx < S1_MIDI_TOTAL_CCS) ? mp->cfg.multi_cc_idx : 0u;
        uint8_t b = (uint8_t)(idx / S1_MIDI_CC_PER_BANK);
        uint8_t k = (uint8_t)(idx % S1_MIDI_CC_PER_BANK);
        int nv = clamp_i((int)mp->cc_val[b][k] + step, 0, 127);
        mp->cc_val[b][k] = (uint8_t)nv;
        if (conn_mask == 0u || (conn_mask & (1u << port))) {
            emit_evt(out, (uint8_t)(1u << port),
                     s1_midi_ump_cc(mp->cfg.cable, mp->cfg.ch, mp->cfg.cc_num[b][k], (uint8_t)nv),
                     true);
        }
        if (hud && hud_cap > 0u) {
            snprintf(hud, hud_cap, "P%u %s:%d", (unsigned)(port + 1u), mp->cfg.cc_lbl[b][k], nv);
        }
        return;
    }

    uint8_t b  = mc->bank;
    uint8_t ap = mc->active_port & 3u;
    int nv = clamp_i((int)mc->port[ap].cc_val[b][knob] + step, 0, 127);
    for (uint8_t p = 0u; p < S1_MIDI_PORTS; p++) {
        if (!(mc->target_mask & (1u << p))) continue;
        s1_midi_port_t *mp = &mc->port[p];
        mp->cc_val[b][knob] = (uint8_t)nv;
        emit_evt(out, (uint8_t)(1u << p),
                 s1_midi_ump_cc(mp->cfg.cable, mp->cfg.ch, mp->cfg.cc_num[b][knob], (uint8_t)nv),
                 true);
    }
    if (hud && hud_cap > 0u) {
        snprintf(hud, hud_cap, "P%u %s(C%u):%d",
                 (unsigned)(ap + 1u), mc->port[ap].cfg.cc_lbl[b][knob],
                 (unsigned)mc->port[ap].cfg.cc_num[b][knob], nv);
    }
}

void s1_midi_ctrl_turn_pgm(s1_midi_ctrl_t *mc, int8_t delta, uint32_t now_ms,
                           char *hud, size_t hud_cap) {
    if (!mc || delta == 0) return;
    uint8_t ap = mc->active_port & 3u;
    s1_midi_port_t *mp = &mc->port[ap];
    int cur = (mp->cfg.pgm == S1_MIDI_PGM_UNSET) ? 0 : (int)mp->cfg.pgm;
    int nxt = wrap_i(cur + (int)delta, 128);
    mp->cfg.pgm     = (uint8_t)nxt;
    mp->pgm_pending = 1u;
    mp->pgm_due_ms  = now_ms + S1_MIDI_PGM_DEBOUNCE_MS;
    mc->dirty       = 1u;
    if (hud && hud_cap > 0u) {
        snprintf(hud, hud_cap, "P%u PGM:%03d*", (unsigned)(ap + 1u), nxt);
    }
}

void s1_midi_ctrl_turn_oct(s1_midi_ctrl_t *mc, int8_t delta, s1_midi_out_buf_t *out,
                           char *hud, size_t hud_cap) {
    if (!mc || delta == 0) return;
    s1_midi_ctrl_release_live(mc, out);
    uint8_t ap = mc->active_port & 3u;
    int8_t noct = (int8_t)clamp_i((int)mc->port[ap].cfg.oct + (int)delta, -3, 3);
    for (uint8_t p = 0u; p < S1_MIDI_PORTS; p++) {
        if (mc->target_mask & (1u << p)) {
            mc->port[p].cfg.oct = noct;
        }
    }
    mc->dirty = 1u;
    if (hud && hud_cap > 0u) {
        snprintf(hud, hud_cap, "P%u OCT:%+d", (unsigned)(ap + 1u), (int)noct);
    }
}

void s1_midi_ctrl_turn_edit(s1_midi_ctrl_t *mc, uint8_t knob, int8_t delta,
                            s1_midi_out_buf_t *out, uint8_t *clk_mask_changed,
                            char *hud, size_t hud_cap) {
    if (clk_mask_changed) *clk_mask_changed = 0u;
    if (!mc || knob >= S1_MIDI_CC_PER_BANK || delta == 0) return;
    uint8_t ap = mc->active_port & 3u;
    s1_midi_port_t *mp = &mc->port[ap];

    if (mc->edit_page == 0u) {
        if (knob == 0u) {
            s1_midi_ctrl_release_port(mc, ap, out);
            mp->cfg.ch = (uint8_t)wrap_i((int)mp->cfg.ch + (int)delta, 16);
            if (hud && hud_cap > 0u) snprintf(hud, hud_cap, "P%u CH:%02u", (unsigned)(ap + 1u), (unsigned)(mp->cfg.ch + 1u));
        } else if (knob == 1u) {
            int step = ((int)delta) * 4;
            mp->cfg.vel = (uint8_t)clamp_i((int)mp->cfg.vel + step, 1, 127);
            if (hud && hud_cap > 0u) snprintf(hud, hud_cap, "P%u VEL:%u", (unsigned)(ap + 1u), (unsigned)mp->cfg.vel);
        } else if (knob == 2u) {
            s1_midi_ctrl_release_port(mc, ap, out);
            mp->cfg.key_mode = mp->cfg.key_mode ? S1_MIDI_KEY_CHR : S1_MIDI_KEY_SCL;
            if (hud && hud_cap > 0u) snprintf(hud, hud_cap, "P%u KEY:%s", (unsigned)(ap + 1u), mp->cfg.key_mode ? "SCL" : "CHR");
        } else {
            mp->cfg.clk_en = mp->cfg.clk_en ? 0u : 1u;
            if (clk_mask_changed) *clk_mask_changed = 1u;
            if (hud && hud_cap > 0u) snprintf(hud, hud_cap, "P%u CLK:%s", (unsigned)(ap + 1u), mp->cfg.clk_en ? "ON" : "OFF");
        }
        mc->dirty = 1u;
        return;
    }

    if (mc->bank == S1_MIDI_BANK_MULTI) {
        uint8_t p = knob;
        s1_midi_port_t *tp = &mc->port[p];
        uint8_t nxt = (uint8_t)wrap_i((int)tp->cfg.multi_cc_idx + (int)delta, (int)S1_MIDI_TOTAL_CCS);
        tp->cfg.multi_cc_idx = nxt;
        mc->dirty = 1u;
        if (hud && hud_cap > 0u) {
            uint8_t b = (uint8_t)(nxt / S1_MIDI_CC_PER_BANK);
            uint8_t k = (uint8_t)(nxt % S1_MIDI_CC_PER_BANK);
            snprintf(hud, hud_cap, "P%u MLT:%s(C%u)", (unsigned)(p + 1u), tp->cfg.cc_lbl[b][k], (unsigned)tp->cfg.cc_num[b][k]);
        }
    } else {
        uint8_t b = mc->bank;
        uint8_t nxt = (uint8_t)wrap_i((int)mp->cfg.cc_num[b][knob] + (int)delta, 128);
        mp->cfg.cc_num[b][knob] = nxt;
        snprintf(mp->cfg.cc_lbl[b][knob], 5u, "C%03u", (unsigned)nxt);
        mc->dirty = 1u;
        if (hud && hud_cap > 0u) {
            snprintf(hud, hud_cap, "K%u CC:%03u", (unsigned)(knob + 1u), (unsigned)nxt);
        }
    }
}

void s1_midi_ctrl_tick(s1_midi_ctrl_t *mc, uint32_t now_ms, s1_midi_out_buf_t *out) {
    if (!mc) return;
    for (uint8_t p = 0u; p < S1_MIDI_PORTS; p++) {
        s1_midi_port_t *mp = &mc->port[p];
        if (mp->pgm_pending && (int32_t)(now_ms - mp->pgm_due_ms) >= 0) {
            mp->pgm_pending = 0u;
            if (mp->cfg.pgm < 128u) {
                emit_evt(out, (uint8_t)(1u << p),
                         s1_midi_ump_pgm(mp->cfg.cable, mp->cfg.ch, mp->cfg.pgm), false);
            }
        }
    }
}

void s1_midi_ctrl_set_cc_direct(s1_midi_ctrl_t *mc, uint8_t port, uint8_t cc_idx,
                                uint8_t val, s1_midi_out_buf_t *out) {
    if (!mc || port >= S1_MIDI_PORTS || cc_idx >= S1_MIDI_TOTAL_CCS) return;
    uint8_t b = (uint8_t)(cc_idx / S1_MIDI_CC_PER_BANK);
    uint8_t k = (uint8_t)(cc_idx % S1_MIDI_CC_PER_BANK);
    uint8_t v = (uint8_t)clamp_i((int)val, 0, 127);
    s1_midi_port_t *mp = &mc->port[port];
    mp->cc_val[b][k] = v;
    emit_evt(out, (uint8_t)(1u << port),
             s1_midi_ump_cc(mp->cfg.cable, mp->cfg.ch, mp->cfg.cc_num[b][k], v), true);
}

void s1_midi_ctrl_send_note_direct(s1_midi_ctrl_t *mc, uint8_t port, uint8_t note,
                                   uint8_t vel, s1_midi_out_buf_t *out) {
    if (!mc || port >= S1_MIDI_PORTS) return;
    s1_midi_port_t *mp = &mc->port[port];
    uint8_t n = (uint8_t)(note & 0x7Fu);
    uint8_t pmask = (uint8_t)(1u << port);
    if (vel > 0u) {
        (void)add_note_slot(mp->held_notes, n);
        emit_evt(out, pmask, s1_midi_ump_note_on(mp->cfg.cable, mp->cfg.ch, n, (uint8_t)(vel & 0x7Fu)), false);
    } else {
        remove_note_slot(mp->held_notes, n);
        if (!note_in_arr(mp->live_notes, n)) {
            emit_evt(out, pmask, s1_midi_ump_note_off(mp->cfg.cable, mp->cfg.ch, n), false);
        }
    }
}

uint32_t s1_midi_ctrl_active_key_mask(const s1_midi_ctrl_t *mc, uint32_t keys_down,
                                      uint8_t song_root, uint8_t song_scale) {
    if (!mc) return 0u;
    uint8_t ap = mc->active_port & 3u;
    const s1_midi_port_t *mp = &mc->port[ap];
    uint32_t mask = keys_down & ((1u << S1_MIDI_KEY_COUNT) - 1u);
    if (mp->cfg.key_mode == S1_MIDI_KEY_SCL) {
        mask &= 0x05AD5AD5u; /* white keys only */
    }
    if (mp->hold_on || any_note_in_arr(mp->held_notes)) {
        for (uint8_t k = 0u; k < S1_MIDI_KEY_COUNT; k++) {
            int note = s1_midi_ctrl_key_to_note(mc, ap, k, song_root, song_scale);
            if (note >= 0 && note_in_arr(mp->held_notes, (uint8_t)note)) {
                mask |= (1u << k);
            }
        }
    }
    return mask;
}
