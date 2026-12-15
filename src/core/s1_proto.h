/* SPDX-License-Identifier: MPL-2.0
 * SUM-1 portable binary control/meter/snapshot protocol & 7-bit SysEx codec.
 *
 * Wire format shared between FM-1 (Wi-Fi WS, USB CDC-NCM WS, USB WebMIDI,
 * BLE-MIDI) and the Browser-Based Sister (BBS).
 * Packet magic 'S','1' (0x53, 0x31) and SysEx header F0 7D 53 31 avoid any
 * collision with VizardFM ('F','1' / F0 7D 46 31). */
#ifndef S1_PROTO_H
#define S1_PROTO_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "../mix/s1_mixer.h"
#include "../mix/s1_stream.h"
#include "../ui/s1_ui.h"

#ifdef __cplusplus
extern "C" {
#endif

#define S1_PKT_MAGIC_0          0x53u /* 'S' */
#define S1_PKT_MAGIC_1          0x31u /* '1' */
#define S1_PKT_VERSION          0x01u

#define S1_SYSEX_MFR            0x7Du
#define S1_SYSEX_ID_0           0x53u /* 'S' */
#define S1_SYSEX_ID_1           0x31u /* '1' */

#define S1_SCOPE_SYS            (-2)
#define S1_SCOPE_MASTER         (-1)

#define S1_PKT_METERS_LEN       32u
#define S1_PKT_PARAM_LEN        12u
#define S1_PKT_CH_SNAP_LEN      96u
#define S1_PKT_MST_SNAP_LEN     80u
#define S1_PKT_MIDI_SNAP_LEN    96u
#define S1_PKT_MIDI_LBL_LEN     12u
#define S1_PKT_SIMPLE_LEN       6u
#define S1_PKT_DIAG_LEN         64u

typedef enum {
    S1_PKT_METERS         = 0x01u,
    S1_PKT_PARAM_SET      = 0x02u,
    S1_PKT_BUS_SNAPSHOT   = 0x03u,
    S1_PKT_SYNC_REQ       = 0x04u,
    S1_PKT_SYS_DIAG       = 0x05u,
    S1_PKT_WIFI_PROVISION = 0x06u,
    S1_PKT_PING           = 0x07u,
    S1_PKT_PONG           = 0x08u,
    S1_PKT_MIDI_SNAPSHOT  = 0x09u,
    S1_PKT_MIDI_LABEL     = 0x0Au
} s1_pkt_type_t;

typedef enum {
    S1_PG_STRIP  = 0u,
    S1_PG_IN     = 1u,
    S1_PG_FX     = 2u,
    S1_PG_VOC    = 3u,
    S1_PG_GLO    = 4u,
    S1_PG_ACTION = 5u,
    S1_PG_EQ     = 6u,
    S1_PG_DUCK   = 7u,
    S1_PG_MIDI   = 8u
} s1_param_group_t;

/* Strip parameter IDs */
enum {
    S1_P_STRIP_LEVEL = 0u,
    S1_P_STRIP_PAN   = 1u,
    S1_P_STRIP_MUTE  = 2u,
    S1_P_STRIP_SOLO  = 3u,
    /* Master-only strip parameters */
    S1_P_MST_TRIM    = 3u,
    S1_P_MST_LIM     = 4u,
    S1_P_MST_MONO    = 5u,
    S1_P_MST_DAC     = 6u,
    S1_P_MST_ROOT    = 7u,
    S1_P_MST_SCALE   = 8u,
    S1_P_MST_BPM     = 9u,
    S1_P_STRIP_FX_BYP = 10u,
    S1_P_MST_FADE    = 11u
};

/* Input strip parameter IDs (CH 0..3) */
enum {
    S1_P_IN_PRE_DB = 0u,
    S1_P_IN_MODE   = 1u,
    S1_P_IN_PHASE  = 2u,
    S1_P_IN_LOWCUT = 3u
};

/* 3-Band EQ parameter IDs (Master & CH 0..3) */
enum {
    S1_P_EQ_LOW = 0u,
    S1_P_EQ_MID = 1u,
    S1_P_EQ_FRQ = 2u,
    S1_P_EQ_HI  = 3u
};

/* Master Talkover Ducker parameter IDs (scope = S1_SCOPE_MASTER) */
enum {
    S1_P_DUCK_SRC = 0u,
    S1_P_DUCK_DEP = 1u,
    S1_P_DUCK_THR = 2u,
    S1_P_DUCK_REL = 3u
};

/* Vocoder parameter IDs (CH 0..3) */
enum {
    S1_P_VOC_ENABLE  = 0u,
    S1_P_VOC_MIX     = 1u,
    S1_P_VOC_CARRIER = 2u,
    S1_P_VOC_ROOT    = 3u,
    S1_P_VOC_SCALE   = 4u,
    S1_P_VOC_CHORD   = 5u,
    S1_P_VOC_OCTAVE  = 6u,
    S1_P_VOC_FORMANT = 7u,
    S1_P_VOC_RELEASE = 8u,
    S1_P_VOC_KEY_OVR = 9u,
    S1_P_VOC_HOLD    = 10u,
    S1_P_VOC_WKEYS   = 11u
};

/* GLO parameter IDs (scope = S1_SCOPE_SYS) */
enum {
    S1_P_GLO_USB_ROLE  = 0u,
    S1_P_GLO_POLL_MODE = 1u,
    S1_P_GLO_WIFI_MODE = 2u,
    S1_P_GLO_MIDI_CLK  = 3u,
    S1_P_GLO_BLE_EN    = 4u
};

/* Action IDs (S1_PG_ACTION) */
enum {
    S1_P_ACT_SAVE           = 0u,
    S1_P_ACT_USB_RESCAN     = 1u,
    S1_P_ACT_RESET_FX       = 2u,
    S1_P_ACT_RESET_BUS      = 3u,
    S1_P_ACT_TAP_TEMPO      = 4u,
    S1_P_ACT_MIDI_TRANSPORT = 5u,
    S1_P_ACT_FOCUS          = 6u
};

/* USB-MIDI Controller parameter IDs (S1_PG_MIDI) */
enum {
    S1_P_MIDI_CH          = 0u,
    S1_P_MIDI_CABLE       = 1u,
    S1_P_MIDI_VEL         = 2u,
    S1_P_MIDI_OCT         = 3u,
    S1_P_MIDI_KEY_MODE    = 4u,
    S1_P_MIDI_CLK_EN      = 5u,
    S1_P_MIDI_PGM         = 6u,
    S1_P_MIDI_HOLD        = 7u,
    S1_P_MIDI_LAYER_BIT   = 8u,
    S1_P_MIDI_LAYER_ALL   = 9u,
    S1_P_MIDI_ACTIVE_PORT = 10u,
    S1_P_MIDI_BANK        = 11u,
    S1_P_MIDI_MULTI_IDX   = 12u,
    S1_P_MIDI_CC_NUM      = 13u,
    S1_P_MIDI_CC_VAL      = 14u,
    S1_P_MIDI_NOTE        = 15u,
    S1_P_MIDI_PANIC       = 16u,
    S1_P_MIDI_RESET       = 17u
};

typedef struct {
    int8_t  scope;  /* -2 = SYS, -1 = MASTER, 0..3 = CH1..CH4 */
    uint8_t group;  /* s1_param_group_t */
    uint8_t slot;   /* fx_id (0..15) or last_wkey (0..15) */
    uint8_t param;  /* parameter index within group */
    int16_t val;    /* signed 16-bit parameter value */
} s1_param_evt_t;

uint16_t s1_crc16(const uint8_t *data, size_t len);
bool     s1_proto_verify_crc(const uint8_t *buf, size_t len);

/* 7-bit SysEx codec (F0 7D 53 31 [msbs + 7 data bytes]* F7); returns bytes written or 0 */
size_t   s1_sysex_encode(const uint8_t *raw, size_t raw_len, uint8_t *out, size_t out_cap);
size_t   s1_sysex_decode(const uint8_t *sx, size_t sx_len, uint8_t *out, size_t out_cap);

size_t   s1_proto_pack_meters(uint8_t out[S1_PKT_METERS_LEN],
                              uint16_t seq,
                              const s1_mixer_t *mix,
                              const s1_ui_t *ui,
                              const s1_sys_status_t *sys);

size_t   s1_proto_pack_param(uint8_t out[S1_PKT_PARAM_LEN], const s1_param_evt_t *evt);
bool     s1_proto_parse_param(const uint8_t *buf, size_t len, s1_param_evt_t *out);

size_t   s1_proto_pack_ch_snapshot(uint8_t out[S1_PKT_CH_SNAP_LEN],
                                   uint8_t ch,
                                   const s1_mixer_t *mix,
                                   const s1_sched_t *sched);

size_t   s1_proto_pack_master_snapshot(uint8_t out[S1_PKT_MST_SNAP_LEN],
                                       const s1_mixer_t *mix,
                                       const s1_sched_t *sched,
                                       const s1_sys_status_t *sys,
                                       uint8_t save_dirty,
                                       uint8_t ble_enabled);

size_t   s1_proto_pack_sys_diag(uint8_t out[S1_PKT_DIAG_LEN],
                                const s1_mixer_t *mix,
                                const s1_sched_t *sched,
                                const s1_sys_status_t *sys);

size_t   s1_proto_pack_midi_snapshot(uint8_t out[S1_PKT_MIDI_SNAP_LEN],
                                     uint8_t port,
                                     const s1_midi_ctrl_t *mc,
                                     const s1_midi_port_info_t *info);

size_t   s1_proto_pack_midi_label(uint8_t out[S1_PKT_MIDI_LBL_LEN],
                                  uint8_t port,
                                  uint8_t cc_idx,
                                  const char lbl[5]);

bool     s1_proto_apply_midi_label(const uint8_t *buf,
                                   size_t len,
                                   s1_midi_ctrl_t *mc,
                                   uint8_t *port_out);

size_t   s1_proto_pack_simple(uint8_t out[S1_PKT_SIMPLE_LEN], uint8_t pkt_type);

bool     s1_proto_parse_wifi_provision(const uint8_t *buf,
                                       size_t len,
                                       char ssid_out[33],
                                       char pass_out[65]);

bool     s1_proto_apply_param(s1_mixer_t *mix,
                              s1_ui_t *ui,
                              const s1_param_evt_t *evt,
                              uint32_t now_ms,
                              s1_ui_actions_t *act);

#ifdef __cplusplus
}
#endif

#endif /* S1_PROTO_H */
