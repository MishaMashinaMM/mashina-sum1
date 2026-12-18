/* SPDX-License-Identifier: MPL-2.0
 * Incoming MIDI channels 11..16 mixer remote. No USB/BLE/IRQ or UI dependencies.
 * TRS, USB-device MIDI and BLE each own their selected bus on channel 16.
 */
#ifndef S1_MIDI_REMOTE_H
#define S1_MIDI_REMOTE_H

#include "../mix/s1_mixer.h"

#define S1_REMOTE_DIRECT_FIRST_CH 10u /* MIDI channel 11 = Master, 12..15 = CH1..4 */
#define S1_REMOTE_MIDI_CH 15u /* MIDI channel 16, zero-based: selected bus */
#define S1_REMOTE_SELECT_FIRST 80u
#define S1_REMOTE_FX_FIRST 42u

typedef struct {
    uint8_t bus;      /* 0=Master, 1..4=CH1..4 */
    uint8_t tap_high; /* rising edge only */
} s1_midi_remote_t;

typedef enum {
    S1_REMOTE_NONE = 0,
    S1_REMOTE_SELECT,
    S1_REMOTE_FX,
    S1_REMOTE_TAP
} s1_remote_notice_t;

typedef struct {
    uint16_t dirty_mask;       /* bits 0..3 channel, bit 4 Master, same as BBS */
    s1_remote_notice_t notice;
    uint8_t bus;              /* scope of notification */
    uint8_t fx;               /* effect index for S1_REMOTE_FX */
    uint8_t amount;           /* effect amount 0..255 for S1_REMOTE_FX */
} s1_remote_result_t;

/* Accept only well-formed USB-MIDI-style Control Change event packets on Ch11..16.
 * Also used with the existing BLE decoder's identical event format.
 * True = a mapped CC was consumed, including ignored releases/idempotent sets.
 */
void s1_midi_remote_reset(s1_midi_remote_t *remote);

/* TRS MIDI byte-stream parser. Only emits complete CC packets; running status,
 * realtime interleaving, system common and discarded SysEx are handled. */
typedef struct {
    uint8_t status;
    uint8_t first;
    uint8_t have;
} s1_remote_uart_t;
void s1_remote_uart_reset(s1_remote_uart_t *parser);
bool s1_remote_uart_byte(s1_remote_uart_t *parser, uint8_t byte, uint32_t *pkt);
bool s1_midi_remote_apply(s1_midi_remote_t *remote, s1_mixer_t *mix,
                          uint32_t pkt, s1_remote_result_t *result);

#endif
