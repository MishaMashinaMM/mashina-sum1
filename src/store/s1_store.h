/* SPDX-License-Identifier: MPL-2.0
 * SUM-1 persistent settings store (SPI NOR flash ping-pong slots + 64-bit USB profiles).
 *
 * Uses two 4 KiB sectors in the FM-1 FL_GLOB region (0x0FD000 and 0x0FE000),
 * far from Wi-Fi config (0x097000), MAC (0x0E9000), and code slots (0x004000..).
 * Append-only 2048-byte slots (2 per sector, 4 total) avoid erasing on 1 of 2 saves;
 * CRC-32 validation + monotonic sequence numbers protect against power loss mid-write.
 * Automatically migrates legacy v1 (1024-byte) records on load.
 */
#ifndef S1_STORE_H
#define S1_STORE_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "../mix/s1_mixer.h"
#include "../midi/s1_midi_ctrl.h"

#define S1_STORE_MAGIC          0x46433153u  /* "S1CF" LE */
#define S1_STORE_VERSION_V1     1u
#define S1_STORE_VERSION_V2     2u
#define S1_STORE_VERSION        3u
#define S1_STORE_SLOT_SIZE_V1   1024u
#define S1_STORE_SLOT_SIZE      2048u
#define S1_STORE_SECTOR_SIZE    4096u
#define S1_STORE_SLOTS_PER_SEC  (S1_STORE_SECTOR_SIZE / S1_STORE_SLOT_SIZE)
#define S1_STORE_SEC0           0x0FD000u
#define S1_STORE_SEC1           0x0FE000u
#define S1_STORE_MAX_PROFILES   16u
#define S1_STORE_FX_V2          11u

#define S1_SCENE_MAGIC          0x43533153u  /* "S1SC" LE */
#define S1_SCENE_VERSION        1u
#define S1_SCENE_SEC            0x0FC000u
#define S1_SCENE_SLOT_SIZE      1024u
#define S1_SCENE_SLOTS_PER_SEC  (S1_STORE_SECTOR_SIZE / S1_SCENE_SLOT_SIZE)

/* Dedicated ping-pong USB-MIDI device profile store in FL_AUTO (0x0E5000..0x0E7000) */
#define S1_MIDI_STORE_MAGIC     0x444D3153u  /* "S1MD" LE */
#define S1_MIDI_STORE_VERSION   1u
#define S1_MIDI_STORE_SEC0      0x0E5000u
#define S1_MIDI_STORE_SEC1      0x0E6000u
#define S1_MIDI_STORE_SLOT_SIZE 2048u
#define S1_MIDI_STORE_SLOTS_SEC (S1_STORE_SECTOR_SIZE / S1_MIDI_STORE_SLOT_SIZE)

/* 104-byte per-USB-MIDI-device profile record (zero padding, 8-byte aligned) */
typedef struct {
    uint64_t dev_id;
    uint32_t seq;
    uint8_t  ch;
    uint8_t  cable;
    uint8_t  vel;
    uint8_t  flags;        /* bit 0: key_mode (1=SCL), bit 1: clk_en, bit 7: valid */
    int8_t   oct;
    uint8_t  pgm;
    uint8_t  multi_cc_idx;
    uint8_t  pad0;
    uint8_t  cc_num[S1_MIDI_TOTAL_CCS];
    uint8_t  cc_lbl[S1_MIDI_TOTAL_CCS][4];
    uint8_t  pad1[24];
} s1_midi_store_profile_t;

/* 2048-byte flash commit slot (fits 2 per 4 KiB sector in FL_AUTO) */
typedef struct {
    uint32_t                magic;
    uint16_t                version;
    uint16_t                size;
    uint32_t                seq;
    uint32_t                reserved_hdr;
    s1_midi_store_profile_t profiles[S1_STORE_MAX_PROFILES];
    uint8_t                 reserved[S1_MIDI_STORE_SLOT_SIZE - 20u -
                                     S1_STORE_MAX_PROFILES * sizeof(s1_midi_store_profile_t)];
    uint32_t                crc32;
} s1_midi_store_blob_t;

/* 1024-byte append-only flash slot for S1_SCENE_COUNT Quick Mix/FX scenes */
typedef struct {
    uint32_t   magic;
    uint16_t   version;
    uint16_t   size;
    uint32_t   seq;
    s1_scene_t scenes[S1_SCENE_COUNT];
    uint8_t    pad[S1_SCENE_SLOT_SIZE - 16u - S1_SCENE_COUNT * sizeof(s1_scene_t)];
    uint32_t   crc32;
} s1_scene_blob_t;

/* 88-byte per-USB-device channel settings record (zero padding, 8-byte aligned) */
typedef struct {
    uint64_t dev_id;                         /* 64-bit device fingerprint (0 = empty) */
    uint32_t seq;                            /* LRU recency counter (higher = newer) */
    uint8_t  level;                          /* 0..255 */
    int8_t   pan;                            /* -64..+64 */
    uint8_t  mute;                           /* 0/1 */
    uint8_t  solo;                           /* 0/1 */
    int8_t   pre_db;                         /* -12..+18 dB */
    uint8_t  in_cfg;                         /* bits 0..1: in_mode, bit 2: phase, bits 3..4: low_cut, bit 7: valid */
    uint8_t  voc_ext[2];                     /* [0]: formant+3 (0..3) | key_ovr (bit 7) | valid (bit 6); [1]: release */
    uint8_t  fx[S1_FX_COUNT][S1_FX_PARAMS];  /* 16 FX slots K1..K4 */
    uint8_t  pad[4];
} s1_store_profile_t;

/* 4-byte packed per-device vocoder config (backwards-compatible in reserved1) */
typedef struct {
    uint8_t mix;         /* 0..255 */
    uint8_t carrier_oct; /* bits 0..3: carrier (0..6), bits 4..5: oct + 1 (0..2) */
    uint8_t root_scale;  /* bits 0..3: root (0..11), bits 4..7: scale (0..7) */
    uint8_t chord_flags; /* bits 0..3: chord (0..6), bit 7 (0x80): valid */
} s1_store_voc_t;

/* 2048-byte flash commit slot (fits 2 per 4 KiB sector) */
typedef struct {
    uint32_t           magic;           /* S1_STORE_MAGIC */
    uint16_t           version;         /* S1_STORE_VERSION */
    uint16_t           size;            /* sizeof(s1_store_blob_t) == 2048 */
    uint32_t           seq;             /* monotonic save sequence number */
    uint16_t           bpm;             /* 40..240 */
    uint8_t            master_vol;      /* 0..255 */
    uint8_t            master_trim;     /* 0..255 */
    uint8_t            master_mute;     /* 0/1 */
    int8_t             master_pan;      /* -64..+64 */
    uint8_t            song_root_scale; /* bits 0..3: song_root, bits 4..7: song_scale */
    uint8_t            master_flags;    /* bit 0: master_mono, bit 1: ble_disabled (0=BLE ON), bit 7: valid */
    uint8_t            master_lim;      /* 0..255 */
    uint8_t            reserved0[3];
    uint8_t            master_fx[S1_FX_COUNT][S1_FX_PARAMS];
    s1_store_profile_t profiles[S1_STORE_MAX_PROFILES];     /* offset 88, 1408 bytes */
    s1_store_voc_t     voc_profiles[S1_STORE_MAX_PROFILES]; /* offset 1496, 64 bytes */
    uint8_t            reserved1[484];
    uint32_t           crc32;           /* IEEE CRC-32 of bytes [0..2043] */
} s1_store_blob_t;

typedef struct {
    int  (*read)(uint32_t off, uint8_t *dst, uint32_t len, void *ctx);
    int  (*erase4k)(uint32_t off, void *ctx);
    int  (*write)(uint32_t off, const uint8_t *src, uint32_t len, void *ctx);
    void (*before_write)(void *ctx);
    void (*after_write)(void *ctx);
    void (*before_erase)(void *ctx);
    void *ctx;
} s1_store_io_t;

typedef struct {
    s1_store_io_t   io;
    s1_store_blob_t blob;
    uint8_t         has_valid;         /* 1 if blob holds loaded or saved state */
    uint8_t         active_sec;        /* 0 or 1 */
    uint8_t         active_slot;       /* 0..3 within active_sec */
    uint32_t        profile_lru_clock; /* monotonic LRU counter for profiles[] */
    uint8_t         dirty;             /* 1 if live state differs from saved flash */
    uint8_t         profile_dirty;     /* 1 if unplugged profile changed in RAM */
    uint8_t         ble_enabled;       /* 1 = BLE-MIDI enabled (default ON) */
    uint32_t        clean_sig;         /* CRC-32 signature of last saved live state */
    uint32_t        save_count;        /* commits performed in this boot */
    uint32_t        last_save_ms;      /* timestamp of last save */
    uint32_t        scene_seq;         /* monotonic scene flash sequence number */
    uint8_t              scene_valid;       /* 1 if S1_SCENE_SEC holds valid saved scenes */
    uint8_t              scene_slot;        /* 0..3 slot index in S1_SCENE_SEC */
    uint8_t              scene_dirty;       /* 1 if live UI scenes differ from flash */
    s1_midi_store_blob_t midi_blob;
    uint8_t              midi_valid;        /* 1 if FL_AUTO holds valid MIDI profiles */
    uint8_t              midi_active_sec;   /* 0 or 1 */
    uint8_t              midi_active_slot;  /* 0 or 1 */
    uint32_t             midi_lru_clock;
    uint8_t              midi_dirty;        /* 1 if live MIDI ctrl config changed */
    uint8_t              midi_profile_dirty;/* 1 if unplugged MIDI profile changed in RAM */
} s1_store_t;

/* Compute a stable 64-bit FNV-1a fingerprint (never returns 0) from USB descriptors
 * and optional iProduct / iSerialNumber UTF-16LE or ASCII bytes. */
uint64_t s1_usb_dev_fingerprint(uint16_t vid, uint16_t pid, uint16_t bcd_dev,
                                uint32_t rate, uint8_t channels, uint8_t subframe,
                                const uint8_t *prod_bytes, uint8_t prod_len,
                                const uint8_t *ser_bytes, uint8_t ser_len);

/* Derive a deterministic secondary 64-bit ID when two identical serial-less
 * USB devices are attached at the same time on different hub ports. */
uint64_t s1_usb_dev_port_tiebreak(uint64_t base_id, uint8_t hub_port);

void     s1_store_init(s1_store_t *st, const s1_store_io_t *io);
bool     s1_store_load(s1_store_t *st);

void     s1_store_apply_master(const s1_store_t *st, s1_mixer_t *m);
bool     s1_store_apply_channel(s1_store_t *st, s1_mixer_t *m, uint8_t ch, uint64_t dev_id);
void     s1_store_capture_channel(s1_store_t *st, const s1_mixer_t *m, uint8_t ch, uint64_t dev_id);
bool     s1_store_capture_if_changed(s1_store_t *st, const s1_mixer_t *m, uint8_t ch, uint64_t dev_id);
void     s1_store_capture_all(s1_store_t *st, const s1_mixer_t *m, const s1_sched_t *sched);

void     s1_store_mark_clean(s1_store_t *st, const s1_mixer_t *m, const s1_sched_t *sched);
void     s1_store_sync_clean(s1_store_t *st, const s1_mixer_t *m, const s1_sched_t *sched);

/* Poll live mixer + scheduler state for unsaved edits and update st->dirty. */
bool     s1_store_poll_dirty(s1_store_t *st, const s1_mixer_t *m, const s1_sched_t *sched);

/* Commit st->blob to the next ping-pong flash slot (erasing the alternate sector
 * when needed). Returns 0 on success, < 0 on I/O or verify error. */
int      s1_store_save(s1_store_t *st);

/* Load / append-save Quick Mix/FX scenes in dedicated FL_GLOB sector 0x0FC000 */
bool     s1_store_load_scenes(s1_store_t *st, s1_scene_t out[S1_SCENE_COUNT]);
int      s1_store_save_scenes(s1_store_t *st, const s1_scene_t scenes[S1_SCENE_COUNT]);

/* Load / apply / capture / save USB-MIDI device profiles in FL_AUTO (0x0E5000..0x0E7000) */
bool     s1_store_load_midi(s1_store_t *st);
bool     s1_store_apply_midi(s1_store_t *st, s1_midi_ctrl_t *mc, uint8_t port, uint64_t dev_id);
void     s1_store_capture_midi(s1_store_t *st, const s1_midi_ctrl_t *mc, uint8_t port, uint64_t dev_id);
bool     s1_store_capture_midi_if_changed(s1_store_t *st, const s1_midi_ctrl_t *mc, uint8_t port, uint64_t dev_id);
void     s1_store_capture_midi_all(s1_store_t *st, const s1_midi_ctrl_t *mc,
                                   const s1_midi_port_info_t infos[S1_MIDI_PORTS]);
int      s1_store_save_midi(s1_store_t *st);

#endif /* S1_STORE_H */
