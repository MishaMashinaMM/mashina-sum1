/* SPDX-License-Identifier: MPL-2.0 */
#include "s1_midi_remote.h"

static uint8_t cc_u8(uint8_t v) {
    return v == 127u ? 255u : (uint8_t)(v * 2u);
}

static int8_t cc_pan(uint8_t v) {
    return v == 127u ? 64 : (int8_t)((int)v - 64);
}

static int8_t cc_eq(uint8_t v) {
    return (int8_t)(((int)v * 24 + 63) / 127 - 12);
}

static uint16_t dirty_bit(uint8_t bus) {
    return (uint16_t)(1u << (bus == 0u ? S1_MAX_CH : bus - 1u));
}

void s1_midi_remote_reset(s1_midi_remote_t *remote) {
    if (!remote) return;
    remote->bus = 0u;
    remote->tap_high = 0u;
}

void s1_remote_uart_reset(s1_remote_uart_t *parser) {
    if (parser) *parser = (s1_remote_uart_t){0};
}

bool s1_remote_uart_byte(s1_remote_uart_t *p, uint8_t byte, uint32_t *pkt) {
    if (!p || !pkt) return false;
    if (byte >= 0xF8u) return false; /* realtime never interrupts running status */
    if (byte & 0x80u) {
        p->status = (byte < 0xF0u) ? byte : 0u; /* ignore SysEx/system common */
        p->have = 0u;
        return false;
    }
    if (p->status == 0u) return false;
    uint8_t kind = p->status & 0xF0u;
    if (kind == 0xC0u || kind == 0xD0u) return false; /* one-data-byte messages */
    if (!p->have) {
        p->first = byte;
        p->have = 1u;
        return false;
    }
    p->have = 0u;
    if (kind != 0xB0u) return false;
    *pkt = 0x0Bu | ((uint32_t)p->status << 8) | ((uint32_t)p->first << 16) |
           ((uint32_t)byte << 24);
    return true;
}

bool s1_midi_remote_apply(s1_midi_remote_t *remote, s1_mixer_t *mix,
                         uint32_t pkt, s1_remote_result_t *result) {
    if (!result) return false;
    *result = (s1_remote_result_t){0};
    if (!remote || !mix || (pkt & 0x0Fu) != 0x0Bu) return false;
    uint8_t status = (uint8_t)(pkt >> 8);
    uint8_t cc = (uint8_t)(pkt >> 16);
    uint8_t val = (uint8_t)(pkt >> 24);
    uint8_t midi_ch = status & 0x0Fu;
    if ((status & 0xF0u) != 0xB0u || midi_ch < S1_REMOTE_DIRECT_FIRST_CH ||
        cc > 127u || val > 127u) return false;
    bool direct = midi_ch != S1_REMOTE_MIDI_CH;
    uint8_t on = val >= 64u ? 1u : 0u;
    uint8_t bus = direct ? (uint8_t)(midi_ch - S1_REMOTE_DIRECT_FIRST_CH)
                         : (remote->bus <= S1_MAX_CH ? remote->bus : 0u);

    if (cc >= S1_REMOTE_SELECT_FIRST && cc <= S1_REMOTE_SELECT_FIRST + S1_MAX_CH) {
        if (direct) return false; /* selection only on Ch16 */
        if (on) {
            remote->bus = (uint8_t)(cc - S1_REMOTE_SELECT_FIRST);
            result->bus = remote->bus;
            result->notice = S1_REMOTE_SELECT;
        }
        return true; /* release does not deselect */
    }

    if (cc >= S1_REMOTE_FX_FIRST && cc < S1_REMOTE_FX_FIRST + S1_FX_COUNT) {
        uint8_t fx = (uint8_t)(cc - S1_REMOTE_FX_FIRST);
        if (bus == 0u && fx >= S1_FX_MASTER_COUNT) return true;
        uint8_t amount = cc_u8(val);
        if (s1_mixer_set_fx_amount(mix, (int8_t)bus - 1, fx, amount)) {
            result->dirty_mask = dirty_bit(bus);
            result->notice = S1_REMOTE_FX;
            result->bus = bus;
            result->fx = fx;
            result->amount = amount;
        }
        return true;
    }

    /* Ch11..15 accept FX and scope-dependent mixer controls only. Fixed
     * factory-compatible CCs and tap tempo stay on Ch16.
     * CC85..93 address the selected bus or the direct channel's bus.
     * Master selected volume adjusts trim (not the physical MASTER pot level).
     */
    if (direct && (cc < 85u || cc > 93u)) return false;
    enum { LEVEL, PAN, MUTE, SOLO, BYPASS, EQ_LOW, EQ_MID, EQ_HIGH, EQ_FREQ, VOLUME, FADE } control;
    if (cc >= 20u && cc <= 23u) { bus = (uint8_t)(cc - 19u); control = LEVEL; }
    else if (cc >= 24u && cc <= 27u) { bus = (uint8_t)(cc - 23u); control = PAN; }
    else if (cc >= 28u && cc <= 31u) { bus = (uint8_t)(cc - 27u); control = MUTE; }
    else if (cc >= 102u && cc <= 105u) { bus = (uint8_t)(cc - 101u); control = SOLO; }
    else if (cc >= 106u && cc <= 109u) { bus = (uint8_t)(cc - 105u); control = BYPASS; }
    else if (cc == 7u) { bus = 0u; control = VOLUME; }
    else if (cc == 10u) { bus = 0u; control = PAN; }
    else if (cc == 11u) { bus = 0u; control = LEVEL; }
    else if (cc == 12u) { bus = 0u; control = BYPASS; }
    else if (cc == 14u) { bus = 0u; control = MUTE; }
    else if (cc == 15u) { bus = 0u; control = FADE; }
    else if (cc >= 85u && cc <= 93u) {
        /* Explicit enum order matches this compact contiguous range. */
        control = (int)(cc - 85u);
    } else if (cc == 9u) {
        if (on && !remote->tap_high) {
            result->notice = S1_REMOTE_TAP;
        }
        remote->tap_high = on;
        return true;
    } else return false;

    s1_mix_ch_t *ch = bus ? &mix->ch[bus - 1u] : NULL;
    s1_eq_cfg_t *eq = ch ? &ch->eq : &mix->master_eq;
    result->bus = bus;
    /* Never mark an idempotent command as dirty. Do only atomic byte writes. */
#define SET_FIELD(field, value) do { \
    if ((field) != (value)) { (field) = (value); result->dirty_mask = dirty_bit(bus); } \
} while (0)
    switch (control) {
    case LEVEL: if (ch) SET_FIELD(ch->level, cc_u8(val)); else SET_FIELD(mix->master_trim, cc_u8(val)); break;
    case PAN: if (ch) SET_FIELD(ch->pan, cc_pan(val)); else SET_FIELD(mix->master_pan, cc_pan(val)); break;
    case MUTE: if (ch) SET_FIELD(ch->mute, on); else SET_FIELD(mix->master_mute, on); break;
    case SOLO: if (ch) SET_FIELD(ch->solo, on); break; /* Master has no solo */
    case BYPASS: if (ch) SET_FIELD(ch->fx_bypass, on); else SET_FIELD(mix->master_fx_bypass, on); break;
    case EQ_LOW: SET_FIELD(eq->low_db, cc_eq(val)); break;
    case EQ_MID: SET_FIELD(eq->mid_db, cc_eq(val)); break;
    case EQ_HIGH: SET_FIELD(eq->hi_db, cc_eq(val)); break;
    case EQ_FREQ: SET_FIELD(eq->mid_frq, cc_u8(val)); break;
    case VOLUME: SET_FIELD(mix->master_vol, cc_u8(val)); break;
    case FADE: SET_FIELD(mix->master_fade_out, on); break;
    }
#undef SET_FIELD
    return true;
}
