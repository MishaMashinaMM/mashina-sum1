/* SPDX-License-Identifier: MPL-2.0
 * SUM-1 portable USB-MIDI Controller engine (no hardware access).
 *
 * Manages up to 4 independent MIDI targets (mapped 1:1 to hub ports P1..P4),
 * per-port routing (channel, cable, velocity, octave, CHR/SCL key mode, clock
 * filter), 3x4 customizable CC banks + 4th simultaneous MULTI bank, latched
 * Hold notes across target hops, multi-target Layer bitmask, Program Change
 * settle debounce, and MIDI Panic.
 */
#ifndef S1_MIDI_CTRL_H
#define S1_MIDI_CTRL_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define S1_MIDI_PORTS          4u
#define S1_MIDI_CC_BANKS       3u
#define S1_MIDI_BANK_MULTI     3u
#define S1_MIDI_BANK_COUNT     4u
#define S1_MIDI_CC_PER_BANK    4u
#define S1_MIDI_TOTAL_CCS      (S1_MIDI_CC_BANKS * S1_MIDI_CC_PER_BANK)
#define S1_MIDI_MAX_HOLD       6u
#define S1_MIDI_OUT_CAP        32u
#define S1_MIDI_PGM_DEBOUNCE_MS 120u
#define S1_MIDI_PGM_UNSET      0xFFu
#define S1_MIDI_KEY_COUNT      27u

typedef enum {
    S1_MIDI_KEY_CHR = 0,
    S1_MIDI_KEY_SCL = 1
} s1_midi_key_mode_t;

/* 4-byte USB-MIDI 1.0 Event Packet (little-endian uint32_t) */
static inline uint32_t s1_midi_ump3(uint8_t cable, uint8_t cin, uint8_t b0, uint8_t b1, uint8_t b2) {
    return (uint32_t)(((cable & 0x0Fu) << 4) | (cin & 0x0Fu)) |
           ((uint32_t)b0 << 8) |
           ((uint32_t)b1 << 16) |
           ((uint32_t)b2 << 24);
}

static inline uint32_t s1_midi_ump_note_on(uint8_t cable, uint8_t ch, uint8_t note, uint8_t vel) {
    return s1_midi_ump3(cable, 0x09u, (uint8_t)(0x90u | (ch & 0x0Fu)), note & 0x7Fu, vel & 0x7Fu);
}

static inline uint32_t s1_midi_ump_note_off(uint8_t cable, uint8_t ch, uint8_t note) {
    return s1_midi_ump3(cable, 0x08u, (uint8_t)(0x80u | (ch & 0x0Fu)), note & 0x7Fu, 0u);
}

static inline uint32_t s1_midi_ump_cc(uint8_t cable, uint8_t ch, uint8_t cc, uint8_t val) {
    return s1_midi_ump3(cable, 0x0Bu, (uint8_t)(0xB0u | (ch & 0x0Fu)), cc & 0x7Fu, val & 0x7Fu);
}

static inline uint32_t s1_midi_ump_pgm(uint8_t cable, uint8_t ch, uint8_t pgm) {
    return s1_midi_ump3(cable, 0x0Cu, (uint8_t)(0xC0u | (ch & 0x0Fu)), pgm & 0x7Fu, 0u);
}

typedef struct {
    uint8_t  port_mask; /* bits 0..3 -> P1..P4 */
    uint8_t  coalesce;  /* 1 = coalesce matching CC in USB TX queue */
    uint32_t ump;       /* 4-byte USB-MIDI event packet */
} s1_midi_tx_evt_t;

typedef struct {
    s1_midi_tx_evt_t evts[S1_MIDI_OUT_CAP];
    uint8_t          cnt;
} s1_midi_out_buf_t;

/* Live connected USB-MIDI device info passed from platform host driver */
typedef struct {
    uint8_t  connected;
    uint8_t  hub_port;
    uint64_t dev_id;
    char     name[10];
} s1_midi_port_info_t;

/* Persistable per-device MIDI controller configuration */
typedef struct {
    uint8_t ch;           /* 0..15 -> MIDI Ch 1..16 */
    uint8_t cable;        /* 0..15 -> USB-MIDI cable number */
    uint8_t vel;          /* 1..127 */
    int8_t  oct;          /* -3..+3 */
    uint8_t key_mode;     /* 0 = CHR, 1 = SCL */
    uint8_t clk_en;       /* 0/1: receive BPM clock & transport */
    uint8_t pgm;          /* 0..127, or S1_MIDI_PGM_UNSET (0xFF) */
    uint8_t multi_cc_idx; /* 0..11: which CC of this port appears in 4/4 MULTI bank */
    uint8_t cc_num[S1_MIDI_CC_BANKS][S1_MIDI_CC_PER_BANK];
    char    cc_lbl[S1_MIDI_CC_BANKS][S1_MIDI_CC_PER_BANK][5];
} s1_midi_dev_cfg_t;

/* Runtime state per hub port slot (0..3) */
typedef struct {
    s1_midi_dev_cfg_t cfg;
    uint8_t  cc_val[S1_MIDI_CC_BANKS][S1_MIDI_CC_PER_BANK];
    uint8_t  hold_on;
    uint8_t  held_notes[S1_MIDI_MAX_HOLD]; /* 0xFF = empty */
    uint8_t  live_notes[S1_MIDI_MAX_HOLD]; /* 0xFF = empty */
    uint8_t  live_keys[S1_MIDI_MAX_HOLD];  /* physical key index 0..26, 0xFF = empty */
    uint8_t  pgm_pending;
    uint32_t pgm_due_ms;
} s1_midi_port_t;

typedef struct {
    s1_midi_port_t port[S1_MIDI_PORTS];
    uint8_t        active_port; /* 0..3 */
    uint8_t        target_mask; /* bits 0..3 */
    uint8_t        layer_all;   /* 0/1 */
    uint8_t        bank;        /* 0..2 = CC banks, 3 = MULTI */
    uint8_t        edit_open;   /* 0/1 */
    uint8_t        edit_page;   /* 0 = 1/2 ROUT, 1 = 2/2 MAP */
    uint8_t        dirty;       /* 1 if any persistable cfg edited since last save */
} s1_midi_ctrl_t;

void s1_midi_dev_cfg_default(s1_midi_dev_cfg_t *cfg);
void s1_midi_port_reset(s1_midi_port_t *p);
void s1_midi_ctrl_init(s1_midi_ctrl_t *mc);

const char *s1_midi_bank_name(uint8_t bank);
void        s1_midi_note_name(uint8_t midi_note, char out[6]);
uint8_t     s1_midi_connected_mask(const s1_midi_port_info_t infos[S1_MIDI_PORTS]);
uint8_t     s1_midi_ctrl_clk_mask(const s1_midi_ctrl_t *mc);

/* Keep active_port / target_mask coherent with currently connected USB-MIDI ports */
void s1_midi_ctrl_sync_ports(s1_midi_ctrl_t *mc, const s1_midi_port_info_t infos[S1_MIDI_PORTS]);

/* Map FM-1 key index (0..26) to MIDI note (0..127), or -1 if unmapped (black key in SCL mode) */
int  s1_midi_ctrl_key_to_note(const s1_midi_ctrl_t *mc, uint8_t port, uint8_t key_idx,
                              uint8_t song_root, uint8_t song_scale);

/* Process 27-key transitions (CHR or SCL mode) across all armed target ports */
void s1_midi_ctrl_handle_keys(s1_midi_ctrl_t *mc, uint32_t keys_down, uint32_t prev_keys,
                              uint8_t song_root, uint8_t song_scale, s1_midi_out_buf_t *out);

/* Release only unlatched live fingers (preserves held_notes on latched ports) */
void s1_midi_ctrl_release_live(s1_midi_ctrl_t *mc, s1_midi_out_buf_t *out);
/* Release all live + held notes on a specific port (e.g. before changing CH/cable or unplug) */
void s1_midi_ctrl_release_port(s1_midi_ctrl_t *mc, uint8_t port, s1_midi_out_buf_t *out);

/* Toggle Hold/Latch on active port(s); turning OFF releases latched notes */
void s1_midi_ctrl_toggle_hold(s1_midi_ctrl_t *mc, s1_midi_out_buf_t *out);

/* MIDI Panic across all 4 ports (All Notes Off + All Sound Off + clear Hold/live) */
void s1_midi_ctrl_panic(s1_midi_ctrl_t *mc, s1_midi_out_buf_t *out);

/* Switch active port (cycle or direct), toggle Layer All, or toggle a port bit */
void s1_midi_ctrl_select_port(s1_midi_ctrl_t *mc, uint8_t port, s1_midi_out_buf_t *out);
void s1_midi_ctrl_cycle_port(s1_midi_ctrl_t *mc, uint8_t conn_mask, s1_midi_out_buf_t *out);
void s1_midi_ctrl_toggle_layer_all(s1_midi_ctrl_t *mc, uint8_t conn_mask);
void s1_midi_ctrl_toggle_port_layer(s1_midi_ctrl_t *mc, uint8_t port, s1_midi_out_buf_t *out);

/* Knob & encoder handlers */
void s1_midi_ctrl_turn_cc(s1_midi_ctrl_t *mc, uint8_t knob, int8_t delta,
                          uint8_t conn_mask, s1_midi_out_buf_t *out,
                          char *hud, size_t hud_cap);
void s1_midi_ctrl_turn_pgm(s1_midi_ctrl_t *mc, int8_t delta, uint32_t now_ms,
                           char *hud, size_t hud_cap);
void s1_midi_ctrl_turn_oct(s1_midi_ctrl_t *mc, int8_t delta, s1_midi_out_buf_t *out,
                           char *hud, size_t hud_cap);
void s1_midi_ctrl_turn_edit(s1_midi_ctrl_t *mc, uint8_t knob, int8_t delta,
                            s1_midi_out_buf_t *out, uint8_t *clk_mask_changed,
                            char *hud, size_t hud_cap);

/* Flush debounced Program Change when 120 ms settle window expires */
void s1_midi_ctrl_tick(s1_midi_ctrl_t *mc, uint32_t now_ms, s1_midi_out_buf_t *out);

/* Direct helpers used by BBS / s1_proto */
void s1_midi_ctrl_set_cc_direct(s1_midi_ctrl_t *mc, uint8_t port, uint8_t cc_idx,
                                uint8_t val, s1_midi_out_buf_t *out);
void s1_midi_ctrl_send_note_direct(s1_midi_ctrl_t *mc, uint8_t port, uint8_t note,
                                   uint8_t vel, s1_midi_out_buf_t *out);

/* Active visual key mask (0..26) for mini-keyboard & FM-1 key LEDs */
uint32_t s1_midi_ctrl_active_key_mask(const s1_midi_ctrl_t *mc, uint32_t keys_down,
                                      uint8_t song_root, uint8_t song_scale);

#ifdef __cplusplus
}
#endif

#endif /* S1_MIDI_CTRL_H */
