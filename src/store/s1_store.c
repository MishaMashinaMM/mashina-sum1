/* SPDX-License-Identifier: MPL-2.0
 * SUM-1 persistent settings store (SPI NOR flash ping-pong slots + 64-bit USB profiles).
 */
#include "s1_store.h"
#include <string.h>

#define S1_STORE_FX_V1 9u

typedef struct {
    uint64_t dev_id;
    uint32_t seq;
    uint8_t  level;
    int8_t   pan;
    uint8_t  mute;
    uint8_t  solo;
    uint8_t  afb[S1_FX_PARAMS];
    uint8_t  fx[S1_STORE_FX_V1][S1_FX_PARAMS];
} s1_store_profile_v1_t;

typedef struct {
    uint32_t              magic;
    uint16_t              version;
    uint16_t              size;
    uint32_t              seq;
    uint16_t              bpm;
    uint8_t               master_vol;
    uint8_t               master_trim;
    uint8_t               master_mute;
    int8_t                master_pan;
    uint8_t               reserved0[2];
    uint8_t               master_fx[S1_STORE_FX_V1][S1_FX_PARAMS];
    s1_store_profile_v1_t profiles[S1_STORE_MAX_PROFILES];
    s1_store_voc_t        voc_profiles[S1_STORE_MAX_PROFILES];
    uint8_t               reserved1[4];
    uint32_t              crc32;
} s1_store_blob_v1_t;

typedef struct {
    uint64_t dev_id;
    uint32_t seq;
    uint8_t  level;
    int8_t   pan;
    uint8_t  mute;
    uint8_t  solo;
    uint8_t  afb[S1_FX_PARAMS];
    uint8_t  fx[S1_STORE_FX_V2][S1_FX_PARAMS];
} s1_store_profile_v2_t;

typedef struct {
    uint32_t              magic;
    uint16_t              version;
    uint16_t              size;
    uint32_t              seq;
    uint16_t              bpm;
    uint8_t               master_vol;
    uint8_t               master_trim;
    uint8_t               master_mute;
    int8_t                master_pan;
    uint8_t               reserved0[2];
    uint8_t               master_fx[S1_STORE_FX_V2][S1_FX_PARAMS];
    s1_store_profile_v2_t profiles[S1_STORE_MAX_PROFILES];
    s1_store_voc_t        voc_profiles[S1_STORE_MAX_PROFILES];
    uint8_t               reserved1[892];
    uint32_t              crc32;
} s1_store_blob_v2_t;

_Static_assert(sizeof(s1_store_profile_v1_t) == 56u, "v1 profile size must be 56B");
_Static_assert(sizeof(s1_store_blob_v1_t) == S1_STORE_SLOT_SIZE_V1, "v1 store blob must be 1024B");
_Static_assert(sizeof(s1_store_profile_v2_t) == 64u, "v2 profile size must be 64B");
_Static_assert(sizeof(s1_store_blob_v2_t) == S1_STORE_SLOT_SIZE, "v2 store blob must be 2048B");
_Static_assert(sizeof(s1_store_profile_t) == 88u, "profile size must be 88B");
_Static_assert(sizeof(s1_store_voc_t) == 4u, "voc profile must be 4B");
_Static_assert(sizeof(s1_store_blob_t) == S1_STORE_SLOT_SIZE, "store blob must be 2048B");
_Static_assert(sizeof(s1_scene_blob_t) == S1_SCENE_SLOT_SIZE, "scene blob must be 1024B");
_Static_assert(sizeof(s1_midi_store_profile_t) == 104u, "MIDI profile size must be 104B");
_Static_assert(sizeof(s1_midi_store_blob_t) == S1_MIDI_STORE_SLOT_SIZE, "MIDI store blob must be 2048B");

static uint32_t s1_store_crc32(const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= p[i];
        for (uint8_t b = 0; b < 8u; b++) {
            uint32_t mask = -(crc & 1u);
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

static uint32_t s1_store_crc32_cont(uint32_t crc, const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    for (size_t i = 0; i < len; i++) {
        crc ^= p[i];
        for (uint8_t b = 0; b < 8u; b++) {
            uint32_t mask = -(crc & 1u);
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return crc;
}

static uint32_t s1_store_sec_addr(uint8_t sec) {
    return (sec == 0u) ? S1_STORE_SEC0 : S1_STORE_SEC1;
}

static bool s1_store_range_is_erased(const s1_store_io_t *io, uint32_t off, uint32_t len) {
    if (!io || !io->read) return false;
    uint8_t buf[64];
    for (uint32_t pos = 0; pos < len; pos += sizeof(buf)) {
        uint32_t chunk = (len - pos < sizeof(buf)) ? (len - pos) : (uint32_t)sizeof(buf);
        if (io->read(off + pos, buf, chunk, io->ctx) != 0) return false;
        for (uint32_t i = 0; i < chunk; i++) {
            if (buf[i] != 0xFFu) return false;
        }
    }
    return true;
}

static bool s1_store_slot_is_erased(const s1_store_io_t *io, uint32_t off) {
    return s1_store_range_is_erased(io, off, S1_STORE_SLOT_SIZE);
}

static bool s1_store_blob_valid(const s1_store_blob_t *b) {
    if (b->magic != S1_STORE_MAGIC) return false;
    if (b->version != S1_STORE_VERSION) return false;
    if (b->size != S1_STORE_SLOT_SIZE) return false;
    uint32_t want = s1_store_crc32(b, offsetof(s1_store_blob_t, crc32));
    return b->crc32 == want;
}

static bool s1_store_blob_v1_valid(const s1_store_blob_v1_t *b) {
    if (b->magic != S1_STORE_MAGIC) return false;
    if (b->version != S1_STORE_VERSION_V1) return false;
    if (b->size != S1_STORE_SLOT_SIZE_V1) return false;
    uint32_t want = s1_store_crc32(b, offsetof(s1_store_blob_v1_t, crc32));
    return b->crc32 == want;
}

static bool s1_store_blob_v2_valid(const s1_store_blob_v2_t *b) {
    if (b->magic != S1_STORE_MAGIC) return false;
    if (b->version != S1_STORE_VERSION_V2) return false;
    if (b->size != S1_STORE_SLOT_SIZE) return false;
    uint32_t want = s1_store_crc32(b, offsetof(s1_store_blob_v2_t, crc32));
    return b->crc32 == want;
}

static bool slot_is_all_zero(const uint8_t p[S1_FX_PARAMS]) {
    return (p[0] | p[1] | p[2] | p[3]) == 0u;
}

static void s1_store_migrate_v1(const s1_store_blob_v1_t *v1, s1_store_blob_t *out) {
    memset(out, 0, sizeof(*out));
    out->magic           = S1_STORE_MAGIC;
    out->version         = S1_STORE_VERSION;
    out->size            = S1_STORE_SLOT_SIZE;
    out->seq             = v1->seq;
    out->bpm             = v1->bpm;
    out->master_vol      = v1->master_vol;
    out->master_trim     = v1->master_trim;
    out->master_mute     = v1->master_mute;
    out->master_pan      = v1->master_pan;
    out->song_root_scale = (uint8_t)(0u | ((uint8_t)S1_VOC_SCL_MAJ << 4));
    out->master_flags    = 0x80u;

    for (uint8_t f = 0u; f < S1_STORE_FX_V1; f++) {
        for (uint8_t k = 0u; k < S1_FX_PARAMS; k++) {
            out->master_fx[f][k] = v1->master_fx[f][k];
        }
    }
    for (uint8_t f = S1_STORE_FX_V1; f < S1_FX_COUNT; f++) {
        s1_fx_slot_t tmp;
        s1_mixer_reset_fx_slot(&tmp, f);
        for (uint8_t k = 0u; k < S1_FX_PARAMS; k++) out->master_fx[f][k] = tmp.p[k];
    }

    for (uint8_t i = 0u; i < S1_STORE_MAX_PROFILES; i++) {
        const s1_store_profile_v1_t *sp = &v1->profiles[i];
        s1_store_profile_t *dp = &out->profiles[i];
        dp->dev_id = sp->dev_id;
        dp->seq    = sp->seq;
        dp->level  = sp->level;
        dp->pan    = sp->pan;
        dp->mute   = sp->mute;
        dp->solo   = sp->solo;
        for (uint8_t f = 0u; f < S1_STORE_FX_V1; f++) {
            for (uint8_t k = 0u; k < S1_FX_PARAMS; k++) {
                dp->fx[f][k] = sp->fx[f][k];
            }
        }
        if (sp->dev_id != 0ULL) {
            for (uint8_t f = S1_STORE_FX_V1; f < S1_FX_COUNT; f++) {
                if (f == S1_FX_AFB) {
                    for (uint8_t k = 0u; k < S1_FX_PARAMS; k++) dp->fx[f][k] = sp->afb[k];
                } else {
                    s1_fx_slot_t tmp;
                    s1_mixer_reset_fx_slot(&tmp, f);
                    for (uint8_t k = 0u; k < S1_FX_PARAMS; k++) dp->fx[f][k] = tmp.p[k];
                }
            }
            dp->in_cfg = 0x80u;
            uint8_t ovr = (v1->voc_profiles[i].chord_flags & 0x80u) ? 0x80u : 0u;
            dp->voc_ext[0] = (uint8_t)(0x40u | ovr | 3u);
            dp->voc_ext[1] = 64u;
        }
        out->voc_profiles[i] = v1->voc_profiles[i];
    }
}

static void s1_store_migrate_v2(const s1_store_blob_v2_t *v2, s1_store_blob_t *out) {
    memset(out, 0, sizeof(*out));
    out->magic           = S1_STORE_MAGIC;
    out->version         = S1_STORE_VERSION;
    out->size            = S1_STORE_SLOT_SIZE;
    out->seq             = v2->seq;
    out->bpm             = v2->bpm;
    out->master_vol      = v2->master_vol;
    out->master_trim     = v2->master_trim;
    out->master_mute     = v2->master_mute;
    out->master_pan      = v2->master_pan;
    out->song_root_scale = (uint8_t)(0u | ((uint8_t)S1_VOC_SCL_MAJ << 4));
    out->master_flags    = 0x80u;

    for (uint8_t f = 0u; f < S1_STORE_FX_V1; f++) {
        for (uint8_t k = 0u; k < S1_FX_PARAMS; k++) {
            out->master_fx[f][k] = v2->master_fx[f][k];
        }
    }
    for (uint8_t f = S1_STORE_FX_V1; f < S1_FX_COUNT; f++) {
        s1_fx_slot_t tmp;
        s1_mixer_reset_fx_slot(&tmp, f);
        for (uint8_t k = 0u; k < S1_FX_PARAMS; k++) out->master_fx[f][k] = tmp.p[k];
    }

    for (uint8_t i = 0u; i < S1_STORE_MAX_PROFILES; i++) {
        const s1_store_profile_v2_t *sp = &v2->profiles[i];
        s1_store_profile_t *dp = &out->profiles[i];
        dp->dev_id = sp->dev_id;
        dp->seq    = sp->seq;
        dp->level  = sp->level;
        dp->pan    = sp->pan;
        dp->mute   = sp->mute;
        dp->solo   = sp->solo;
        if (sp->dev_id != 0ULL) {
            for (uint8_t f = 0u; f < S1_FX_COUNT; f++) {
                s1_fx_slot_t tmp;
                s1_mixer_reset_fx_slot(&tmp, f);
                for (uint8_t k = 0u; k < S1_FX_PARAMS; k++) dp->fx[f][k] = tmp.p[k];
            }
            for (uint8_t f = 0u; f < S1_STORE_FX_V1; f++) {
                for (uint8_t k = 0u; k < S1_FX_PARAMS; k++) dp->fx[f][k] = sp->fx[f][k];
            }
            for (uint8_t k = 0u; k < S1_FX_PARAMS; k++) {
                dp->fx[S1_FX_TUNE][k] = sp->fx[9][k];
                if (!slot_is_all_zero(sp->fx[10])) {
                    dp->fx[S1_FX_CHOIR][k] = sp->fx[10][k];
                }
                dp->fx[S1_FX_AFB][k] = sp->afb[k];
            }
            dp->in_cfg = 0x80u;
            uint8_t ovr = (v2->voc_profiles[i].chord_flags & 0x80u) ? 0x80u : 0u;
            dp->voc_ext[0] = (uint8_t)(0x40u | ovr | 3u);
            dp->voc_ext[1] = 64u;
        }
        out->voc_profiles[i] = v2->voc_profiles[i];
    }
}

static uint64_t fnv1a_byte(uint64_t h, uint8_t b) {
    h ^= (uint64_t)b;
    h *= 1099511628211ULL;
    return h;
}

static uint64_t fnv1a_u16(uint64_t h, uint16_t v) {
    h = fnv1a_byte(h, (uint8_t)(v & 0xFFu));
    h = fnv1a_byte(h, (uint8_t)(v >> 8));
    return h;
}

static uint64_t fnv1a_u32(uint64_t h, uint32_t v) {
    h = fnv1a_byte(h, (uint8_t)(v & 0xFFu));
    h = fnv1a_byte(h, (uint8_t)((v >> 8) & 0xFFu));
    h = fnv1a_byte(h, (uint8_t)((v >> 16) & 0xFFu));
    h = fnv1a_byte(h, (uint8_t)((v >> 24) & 0xFFu));
    return h;
}

uint64_t s1_usb_dev_fingerprint(uint16_t vid, uint16_t pid, uint16_t bcd_dev,
                                uint32_t rate, uint8_t channels, uint8_t subframe,
                                const uint8_t *prod_bytes, uint8_t prod_len,
                                const uint8_t *ser_bytes, uint8_t ser_len) {
    uint64_t h = 14695981039346656037ULL;
    h = fnv1a_u16(h, vid);
    h = fnv1a_u16(h, pid);
    h = fnv1a_u16(h, bcd_dev);
    h = fnv1a_u32(h, rate);
    h = fnv1a_byte(h, channels);
    h = fnv1a_byte(h, subframe);
    h = fnv1a_byte(h, 0u);
    if (prod_bytes) {
        for (uint8_t i = 0; i < prod_len; i++) h = fnv1a_byte(h, prod_bytes[i]);
    }
    h = fnv1a_byte(h, 0u);
    if (ser_bytes) {
        for (uint8_t i = 0; i < ser_len; i++) h = fnv1a_byte(h, ser_bytes[i]);
    }
    return (h == 0ULL) ? 1ULL : h;
}

uint64_t s1_usb_dev_port_tiebreak(uint64_t base_id, uint8_t hub_port) {
    uint64_t h = 14695981039346656037ULL;
    h = fnv1a_u32(h, (uint32_t)(base_id & 0xFFFFFFFFu));
    h = fnv1a_u32(h, (uint32_t)(base_id >> 32));
    h = fnv1a_byte(h, 0x50u); /* 'P' tag */
    h = fnv1a_byte(h, hub_port);
    if (h == 0ULL || h == base_id) h ^= 0x9E3779B97F4A7C15ULL;
    return (h == 0ULL) ? 2ULL : h;
}

void s1_store_init(s1_store_t *st, const s1_store_io_t *io) {
    if (!st) return;
    memset(st, 0, sizeof(*st));
    if (io) st->io = *io;
    st->blob.magic   = S1_STORE_MAGIC;
    st->blob.version = S1_STORE_VERSION;
    st->blob.size    = S1_STORE_SLOT_SIZE;
    st->blob.bpm     = S1_BPM_DEFAULT;
    st->blob.master_vol      = 220u;
    st->blob.master_trim     = 200u;
    st->blob.song_root_scale = (uint8_t)(0u | ((uint8_t)S1_VOC_SCL_MAJ << 4));
    st->blob.master_flags    = 0x80u;
    st->ble_enabled          = 1u;
    st->midi_blob.magic      = S1_MIDI_STORE_MAGIC;
    st->midi_blob.version    = S1_MIDI_STORE_VERSION;
    st->midi_blob.size       = S1_MIDI_STORE_SLOT_SIZE;
}

bool s1_store_load(s1_store_t *st) {
    if (!st || !st->io.read) return false;

    s1_store_blob_t cand;
    bool found = false;
    uint32_t best_seq = 0u;
    uint8_t best_sec = 0u, best_slot = 0u;

    for (uint8_t sec = 0; sec < 2u; sec++) {
        uint32_t base = s1_store_sec_addr(sec);
        for (uint8_t slot = 0; slot < S1_STORE_SLOTS_PER_SEC; slot++) {
            uint32_t off = base + (uint32_t)slot * S1_STORE_SLOT_SIZE;
            if (st->io.read(off, (uint8_t *)&cand, sizeof(cand), st->io.ctx) != 0) continue;
            if (!s1_store_blob_valid(&cand)) continue;
            if (!found || cand.seq >= best_seq) {
                st->blob  = cand;
                best_seq  = cand.seq;
                best_sec  = sec;
                best_slot = slot;
                found     = true;
            }
        }
    }

    if (!found) {
        s1_store_blob_v2_t v2_cand, v2_best;
        uint32_t v2_seq = 0u;
        uint8_t v2_sec = 0u, v2_slot = 0u;
        bool v2_found = false;

        for (uint8_t sec = 0; sec < 2u; sec++) {
            uint32_t base = s1_store_sec_addr(sec);
            for (uint8_t slot = 0u; slot < S1_STORE_SLOTS_PER_SEC; slot++) {
                uint32_t off = base + (uint32_t)slot * S1_STORE_SLOT_SIZE;
                if (st->io.read(off, (uint8_t *)&v2_cand, sizeof(v2_cand), st->io.ctx) != 0) continue;
                if (!s1_store_blob_v2_valid(&v2_cand)) continue;
                if (!v2_found || v2_cand.seq >= v2_seq) {
                    v2_best  = v2_cand;
                    v2_seq   = v2_cand.seq;
                    v2_sec   = sec;
                    v2_slot  = slot;
                    v2_found = true;
                }
            }
        }
        if (v2_found) {
            s1_store_migrate_v2(&v2_best, &st->blob);
            best_sec  = v2_sec;
            best_slot = v2_slot;
            found     = true;
        }
    }

    if (!found) {
        s1_store_blob_v1_t v1_cand, v1_best;
        uint32_t v1_seq = 0u;
        uint8_t v1_sec = 0u;
        bool v1_found = false;
        uint32_t v1_per_sec = S1_STORE_SECTOR_SIZE / S1_STORE_SLOT_SIZE_V1;

        for (uint8_t sec = 0; sec < 2u; sec++) {
            uint32_t base = s1_store_sec_addr(sec);
            for (uint32_t slot = 0u; slot < v1_per_sec; slot++) {
                uint32_t off = base + slot * S1_STORE_SLOT_SIZE_V1;
                if (st->io.read(off, (uint8_t *)&v1_cand, sizeof(v1_cand), st->io.ctx) != 0) continue;
                if (!s1_store_blob_v1_valid(&v1_cand)) continue;
                if (!v1_found || v1_cand.seq >= v1_seq) {
                    v1_best  = v1_cand;
                    v1_seq   = v1_cand.seq;
                    v1_sec   = sec;
                    v1_found = true;
                }
            }
        }
        if (v1_found) {
            s1_store_migrate_v1(&v1_best, &st->blob);
            best_sec  = v1_sec;
            best_slot = (uint8_t)(S1_STORE_SLOTS_PER_SEC - 1u); /* next save rolls to alternate sector */
            found     = true;
        }
    }

    if (!found) {
        st->has_valid         = 0u;
        st->active_sec        = 0u;
        st->active_slot       = 0u;
        st->profile_lru_clock = 0u;
        st->ble_enabled       = 1u;
        return false;
    }

    st->has_valid   = 1u;
    st->active_sec  = best_sec;
    st->active_slot = best_slot;
    st->ble_enabled = ((st->blob.master_flags & 0x80u) && (st->blob.master_flags & 0x02u)) ? 0u : 1u;

    uint32_t max_lru = 0u;
    for (uint8_t i = 0; i < S1_STORE_MAX_PROFILES; i++) {
        if (st->blob.profiles[i].dev_id != 0ULL && st->blob.profiles[i].seq > max_lru) {
            max_lru = st->blob.profiles[i].seq;
        }
    }
    st->profile_lru_clock = max_lru;
    return true;
}

static int s1_store_find_profile(const s1_store_t *st, uint64_t dev_id) {
    if (!st || dev_id == 0ULL) return -1;
    for (uint8_t i = 0; i < S1_STORE_MAX_PROFILES; i++) {
        if (st->blob.profiles[i].dev_id == dev_id) return (int)i;
    }
    return -1;
}

static uint16_t clamp_u16(uint16_t v, uint16_t lo, uint16_t hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static int8_t clamp_pan(int8_t p) {
    if (p < -64) return -64;
    if (p >  64) return  64;
    return p;
}

void s1_store_apply_master(const s1_store_t *st, s1_mixer_t *m) {
    if (!st || !m || !st->has_valid) return;
    memset(m->remote_fx_amount[0], 0, S1_FX_COUNT);
    m->bpm         = clamp_u16(st->blob.bpm, S1_BPM_MIN, S1_BPM_MAX);
    m->master_vol  = st->blob.master_vol;
    m->master_trim = st->blob.master_trim;
    m->master_mute = st->blob.master_mute ? 1u : 0u;
    m->master_pan  = clamp_pan(st->blob.master_pan);
    if (st->blob.master_flags & 0x80u) {
        uint8_t sr = st->blob.song_root_scale & 0x0Fu;
        uint8_t ss = (st->blob.song_root_scale >> 4) & 0x0Fu;
        m->song_root   = (sr < 12u) ? sr : 0u;
        m->song_scale  = (ss < S1_VOC_SCL_COUNT) ? ss : (uint8_t)S1_VOC_SCL_MAJ;
        m->master_mono = (st->blob.master_flags & 0x01u) ? 1u : 0u;
        m->master_lim  = st->blob.master_lim;
    } else {
        m->song_root   = 0u;
        m->song_scale  = S1_VOC_SCL_MAJ;
        m->master_mono = 0u;
        m->master_lim  = 0u;
    }
    for (uint8_t f = 0; f < S1_FX_COUNT; f++) {
        if (f >= S1_FX_MASTER_COUNT) {
            s1_mixer_reset_fx_slot(&m->master_fx[f], f);
        } else {
            for (uint8_t k = 0; k < S1_FX_PARAMS; k++) {
                m->master_fx[f].p[k] = st->blob.master_fx[f][k];
            }
        }
    }
    if (st->blob.reserved1[8] & 0x01u) {
        int lo = (int8_t)st->blob.reserved1[0];
        int md = (int8_t)st->blob.reserved1[1];
        int hi = (int8_t)st->blob.reserved1[2];
        m->master_eq.low_db  = (int8_t)(lo < -12 ? -12 : (lo > 12 ? 12 : lo));
        m->master_eq.mid_db  = (int8_t)(md < -12 ? -12 : (md > 12 ? 12 : md));
        m->master_eq.hi_db   = (int8_t)(hi < -12 ? -12 : (hi > 12 ? 12 : hi));
        m->master_eq.mid_frq = st->blob.reserved1[3];
    } else {
        s1_mixer_reset_eq(&m->master_eq);
    }
    if (st->blob.reserved1[8] & 0x02u) {
        uint8_t src = st->blob.reserved1[4];
        m->duck.src    = (src <= S1_MAX_CH) ? src : 0u;
        m->duck.depth  = st->blob.reserved1[5];
        m->duck.thresh = st->blob.reserved1[6];
        m->duck.rel    = st->blob.reserved1[7];
    } else {
        s1_mixer_reset_duck(&m->duck);
    }
}

static void pack_voc(const s1_voc_cfg_t *v, s1_store_voc_t *out, uint8_t ext_out[2]) {
    int oct = v->octave;
    if (oct < -1) oct = -1;
    if (oct > 1)  oct = 1;
    out->mix         = v->mix;
    out->carrier_oct = (uint8_t)((v->carrier & 0x0Fu) | ((uint8_t)(oct + 1) << 4));
    out->root_scale  = (uint8_t)((v->root & 0x0Fu) | ((v->scale & 0x0Fu) << 4));
    out->chord_flags = (uint8_t)((v->chord & 0x0Fu) | 0x80u);
    if (ext_out) {
        int fmt = v->formant;
        if (fmt < -3) fmt = -3;
        if (fmt > 3)  fmt = 3;
        ext_out[0] = (uint8_t)(((uint8_t)(fmt + 3) & 0x0Fu) | (v->key_ovr ? 0x80u : 0u) | 0x40u);
        ext_out[1] = v->release;
    }
}

static void unpack_voc(const s1_store_voc_t *in, const uint8_t ext_in[2], s1_voc_cfg_t *out) {
    if (!in || !(in->chord_flags & 0x80u)) {
        s1_voc_cfg_default(out);
        return;
    }
    uint8_t car = in->carrier_oct & 0x0Fu;
    int oct     = (int)((in->carrier_oct >> 4) & 0x03u) - 1;
    uint8_t rt  = in->root_scale & 0x0Fu;
    uint8_t scl = (in->root_scale >> 4) & 0x0Fu;
    uint8_t chd = in->chord_flags & 0x0Fu;
    if (oct < -1 || oct > 1) oct = 0;
    out->mix     = in->mix;
    out->carrier = (car < S1_VOC_CAR_COUNT) ? car : S1_VOC_CAR_SAW;
    out->root    = (rt < 12u) ? rt : 0u;
    out->scale   = (scl < S1_VOC_SCL_COUNT) ? scl : S1_VOC_SCL_MAJ;
    out->chord   = (chd < S1_VOC_CHD_COUNT) ? chd : S1_VOC_CHD_OFF;
    out->octave  = (int8_t)oct;
    if (ext_in && (ext_in[0] & 0x40u)) {
        int fmt = (int)(ext_in[0] & 0x0Fu) - 3;
        if (fmt < -3 || fmt > 3) fmt = 0;
        out->formant = (int8_t)fmt;
        out->key_ovr = (ext_in[0] & 0x80u) ? 1u : 0u;
        out->release = ext_in[1];
    } else {
        out->formant = 0;
        out->key_ovr = 0u;
        out->release = 64u;
    }
}

static uint8_t pack_ch_in(const s1_ch_in_t *ic) {
    return (uint8_t)(0x80u | (ic->in_mode & 0x03u) |
                     ((ic->phase_inv ? 1u : 0u) << 2) |
                     ((ic->low_cut & 0x03u) << 3));
}

static void unpack_ch_in(int8_t pre_db, uint8_t packed, s1_ch_in_t *ic) {
    if (!(packed & 0x80u)) {
        s1_mixer_reset_ch_in(ic);
        return;
    }
    int p = (int)pre_db;
    if (p < -12) p = -12;
    if (p > 18)  p = 18;
    ic->pre_db    = (int8_t)p;
    ic->in_mode   = (uint8_t)(packed & 0x03u);
    ic->phase_inv = (packed & 0x04u) ? 1u : 0u;
    ic->low_cut   = (uint8_t)((packed >> 3) & 0x03u);
}

static void pack_eq(const s1_eq_cfg_t *eq, uint8_t out[4]) {
    int lo = eq->low_db;
    int md = eq->mid_db;
    int hi = eq->hi_db;
    if (lo < -12) lo = -12; else if (lo > 12) lo = 12;
    if (md < -12) md = -12; else if (md > 12) md = 12;
    if (hi < -12) hi = -12; else if (hi > 12) hi = 12;
    out[0] = (uint8_t)(int8_t)lo;
    out[1] = (uint8_t)(int8_t)md;
    out[2] = (uint8_t)(int8_t)hi;
    out[3] = (eq->mid_frq == 0u) ? 1u : eq->mid_frq;
}

static void unpack_eq(const uint8_t in[4], s1_eq_cfg_t *eq) {
    if (!in || in[3] == 0u) {
        s1_mixer_reset_eq(eq);
        return;
    }
    int lo = (int8_t)in[0];
    int md = (int8_t)in[1];
    int hi = (int8_t)in[2];
    if (lo < -12) lo = -12; else if (lo > 12) lo = 12;
    if (md < -12) md = -12; else if (md > 12) md = 12;
    if (hi < -12) hi = -12; else if (hi > 12) hi = 12;
    eq->low_db  = (int8_t)lo;
    eq->mid_db  = (int8_t)md;
    eq->hi_db   = (int8_t)hi;
    eq->mid_frq = (in[3] == 1u) ? 0u : in[3];
}

static void reset_channel_user_controls(s1_mix_ch_t *c) {
    c->level = 200u;
    c->pan   = 0;
    c->mute  = 0u;
    c->solo  = 0u;
    s1_mixer_reset_ch_in(&c->in_cfg);
    s1_mixer_reset_eq(&c->eq);
    s1_voc_cfg_default(&c->voc);
    for (uint8_t f = 0; f < S1_FX_COUNT; f++) {
        s1_mixer_reset_fx_slot(&c->fx[f], f);
    }
}

bool s1_store_apply_channel(s1_store_t *st, s1_mixer_t *m, uint8_t ch, uint64_t dev_id) {
    if (!m || ch >= S1_MAX_CH) return false;
    s1_mix_ch_t *c = &m->ch[ch];

    /* Always start a newly attached device clean instead of inheriting stale FX/mute */
    reset_channel_user_controls(c);
    memset(m->remote_fx_amount[ch + 1u], 0, S1_FX_COUNT);

    if (!st || dev_id == 0ULL) return false;
    int idx = s1_store_find_profile(st, dev_id);
    if (idx < 0) return false;

    s1_store_profile_t *pr = &st->blob.profiles[idx];
    c->level = pr->level;
    c->pan   = clamp_pan(pr->pan);
    c->mute  = pr->mute ? 1u : 0u;
    c->solo  = pr->solo ? 1u : 0u;
    unpack_ch_in(pr->pre_db, pr->in_cfg, &c->in_cfg);
    unpack_eq(pr->pad, &c->eq);
    for (uint8_t f = 0; f < S1_FX_COUNT; f++) {
        for (uint8_t k = 0; k < S1_FX_PARAMS; k++) {
            c->fx[f].p[k] = pr->fx[f][k];
        }
    }
    unpack_voc(&st->blob.voc_profiles[idx], pr->voc_ext, &c->voc);
    pr->seq = ++st->profile_lru_clock;
    return true;
}

void s1_store_capture_channel(s1_store_t *st, const s1_mixer_t *m, uint8_t ch, uint64_t dev_id) {
    if (!st || !m || ch >= S1_MAX_CH || dev_id == 0ULL) return;

    int target = s1_store_find_profile(st, dev_id);
    if (target < 0) {
        for (uint8_t i = 0; i < S1_STORE_MAX_PROFILES; i++) {
            if (st->blob.profiles[i].dev_id == 0ULL) {
                target = (int)i;
                break;
            }
        }
    }
    if (target < 0) {
        uint32_t min_seq = st->blob.profiles[0].seq;
        target = 0;
        for (uint8_t i = 1; i < S1_STORE_MAX_PROFILES; i++) {
            if (st->blob.profiles[i].seq < min_seq) {
                min_seq = st->blob.profiles[i].seq;
                target = (int)i;
            }
        }
    }

    s1_store_profile_t *pr = &st->blob.profiles[target];
    const s1_mix_ch_t *c = &m->ch[ch];
    memset(pr, 0, sizeof(*pr));
    pr->dev_id = dev_id;
    pr->seq    = ++st->profile_lru_clock;
    pr->level  = c->level;
    pr->pan    = c->pan;
    pr->mute   = c->mute ? 1u : 0u;
    pr->solo   = c->solo ? 1u : 0u;
    pr->pre_db = c->in_cfg.pre_db;
    pr->in_cfg = pack_ch_in(&c->in_cfg);
    pack_eq(&c->eq, pr->pad);
    for (uint8_t f = 0; f < S1_FX_COUNT; f++) {
        for (uint8_t k = 0; k < S1_FX_PARAMS; k++) {
            pr->fx[f][k] = c->fx[f].p[k];
        }
    }
    pack_voc(&c->voc, &st->blob.voc_profiles[target], pr->voc_ext);
}

bool s1_store_capture_if_changed(s1_store_t *st, const s1_mixer_t *m, uint8_t ch, uint64_t dev_id) {
    if (!st || !m || ch >= S1_MAX_CH || dev_id == 0ULL) return false;

    s1_store_profile_t exp;
    s1_store_voc_t exp_voc;
    int idx = s1_store_find_profile(st, dev_id);
    if (idx >= 0) {
        exp = st->blob.profiles[idx];
        s1_ch_in_t tmp_in;
        unpack_ch_in(exp.pre_db, exp.in_cfg, &tmp_in);
        exp.pre_db = tmp_in.pre_db;
        exp.in_cfg = pack_ch_in(&tmp_in);
        s1_voc_cfg_t tmp_voc;
        unpack_voc(&st->blob.voc_profiles[idx], exp.voc_ext, &tmp_voc);
        pack_voc(&tmp_voc, &exp_voc, exp.voc_ext);
        s1_eq_cfg_t tmp_eq;
        unpack_eq(exp.pad, &tmp_eq);
        pack_eq(&tmp_eq, exp.pad);
    } else {
        memset(&exp, 0, sizeof(exp));
        exp.level = 200u;
        s1_ch_in_t def_in;
        s1_mixer_reset_ch_in(&def_in);
        exp.pre_db = def_in.pre_db;
        exp.in_cfg = pack_ch_in(&def_in);
        s1_eq_cfg_t def_eq;
        s1_mixer_reset_eq(&def_eq);
        pack_eq(&def_eq, exp.pad);
        s1_fx_slot_t slot;
        for (uint8_t f = 0; f < S1_FX_COUNT; f++) {
            s1_mixer_reset_fx_slot(&slot, f);
            for (uint8_t k = 0; k < S1_FX_PARAMS; k++) exp.fx[f][k] = slot.p[k];
        }
        s1_voc_cfg_t def_voc;
        s1_voc_cfg_default(&def_voc);
        pack_voc(&def_voc, &exp_voc, exp.voc_ext);
    }

    const s1_mix_ch_t *c = &m->ch[ch];
    s1_store_voc_t cur_voc;
    uint8_t cur_vext[2];
    pack_voc(&c->voc, &cur_voc, cur_vext);
    uint8_t cur_ic = pack_ch_in(&c->in_cfg);
    uint8_t cur_eq[4];
    pack_eq(&c->eq, cur_eq);
    bool differs = (c->level != exp.level) ||
                   (c->pan != exp.pan) ||
                   ((c->mute ? 1u : 0u) != exp.mute) ||
                   ((c->solo ? 1u : 0u) != exp.solo) ||
                   (c->in_cfg.pre_db != exp.pre_db) ||
                   (cur_ic != exp.in_cfg) ||
                   (memcmp(cur_eq, exp.pad, 4u) != 0) ||
                   (cur_vext[0] != exp.voc_ext[0]) ||
                   (cur_vext[1] != exp.voc_ext[1]) ||
                   (memcmp(&cur_voc, &exp_voc, sizeof(cur_voc)) != 0);
    for (uint8_t f = 0; !differs && f < S1_FX_COUNT; f++) {
        for (uint8_t k = 0; k < S1_FX_PARAMS; k++) {
            if (c->fx[f].p[k] != exp.fx[f][k]) {
                differs = true;
                break;
            }
        }
    }
    if (!differs) return false;
    s1_store_capture_channel(st, m, ch, dev_id);
    return true;
}

static void s1_store_capture_master(s1_store_t *st, const s1_mixer_t *m) {
    st->blob.bpm             = m->bpm;
    st->blob.master_vol      = m->master_vol;
    st->blob.master_trim     = m->master_trim;
    st->blob.master_mute     = m->master_mute ? 1u : 0u;
    st->blob.master_pan      = m->master_pan;
    st->blob.song_root_scale = (uint8_t)((m->song_root & 0x0Fu) | ((m->song_scale & 0x0Fu) << 4));
    st->blob.master_flags    = (uint8_t)(0x80u | (m->master_mono ? 0x01u : 0x00u) |
                                         (st->ble_enabled ? 0x00u : 0x02u));
    st->blob.master_lim      = m->master_lim;
    for (uint8_t f = 0; f < S1_FX_COUNT; f++) {
        for (uint8_t k = 0; k < S1_FX_PARAMS; k++) {
            st->blob.master_fx[f][k] = m->master_fx[f].p[k];
        }
    }
    memset(st->blob.reserved1, 0, sizeof(st->blob.reserved1));
    st->blob.reserved1[0] = (uint8_t)m->master_eq.low_db;
    st->blob.reserved1[1] = (uint8_t)m->master_eq.mid_db;
    st->blob.reserved1[2] = (uint8_t)m->master_eq.hi_db;
    st->blob.reserved1[3] = m->master_eq.mid_frq;
    st->blob.reserved1[4] = m->duck.src;
    st->blob.reserved1[5] = m->duck.depth;
    st->blob.reserved1[6] = m->duck.thresh;
    st->blob.reserved1[7] = m->duck.rel;
    st->blob.reserved1[8] = 0x03u;
}

void s1_store_capture_all(s1_store_t *st, const s1_mixer_t *m, const s1_sched_t *sched) {
    if (!st || !m) return;
    s1_store_capture_master(st, m);
    if (!sched) return;
    for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
        if (sched->occupied[ch] && sched->cfg[ch].dev_id != 0ULL) {
            s1_store_capture_channel(st, m, ch, sched->cfg[ch].dev_id);
        }
    }
}

/* Signature over persistable live state: master + occupied channel user strips + profile_dirty */
static uint32_t s1_store_live_sig(const s1_store_t *st, const s1_mixer_t *m, const s1_sched_t *sched) {
    uint32_t crc = 0xFFFFFFFFu;
    uint16_t bpm  = m->bpm;
    uint8_t  mhdr[8] = {
        m->master_vol,
        m->master_trim,
        (uint8_t)(m->master_mute ? 1u : 0u),
        (uint8_t)m->master_pan,
        m->song_root,
        m->song_scale,
        (uint8_t)(m->master_mono ? 1u : 0u),
        m->master_lim
    };
    uint8_t pdirty = st ? st->profile_dirty : 0u;
    uint8_t ble_en = st ? (st->ble_enabled ? 1u : 0u) : 1u;
    crc = s1_store_crc32_cont(crc, &bpm, sizeof(bpm));
    crc = s1_store_crc32_cont(crc, mhdr, sizeof(mhdr));
    crc = s1_store_crc32_cont(crc, &pdirty, 1u);
    crc = s1_store_crc32_cont(crc, &ble_en, 1u);
    for (uint8_t f = 0; f < S1_FX_COUNT; f++) {
        uint8_t fp[S1_FX_PARAMS];
        for (uint8_t k = 0; k < S1_FX_PARAMS; k++) fp[k] = m->master_fx[f].p[k];
        crc = s1_store_crc32_cont(crc, fp, sizeof(fp));
    }
    uint8_t meq_d[8] = {
        (uint8_t)m->master_eq.low_db,
        (uint8_t)m->master_eq.mid_db,
        (uint8_t)m->master_eq.hi_db,
        m->master_eq.mid_frq,
        m->duck.src,
        m->duck.depth,
        m->duck.thresh,
        m->duck.rel
    };
    crc = s1_store_crc32_cont(crc, meq_d, sizeof(meq_d));
    for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
        bool occ = (sched && sched->occupied[ch] && sched->cfg[ch].dev_id != 0ULL);
        uint64_t did = occ ? sched->cfg[ch].dev_id : 0ULL;
        crc = s1_store_crc32_cont(crc, &did, sizeof(did));
        if (!occ) continue;
        const s1_mix_ch_t *c = &m->ch[ch];
        uint8_t chdr[6] = {
            c->level,
            (uint8_t)c->pan,
            (uint8_t)(c->mute ? 1u : 0u),
            (uint8_t)(c->solo ? 1u : 0u),
            (uint8_t)c->in_cfg.pre_db,
            pack_ch_in(&c->in_cfg)
        };
        crc = s1_store_crc32_cont(crc, chdr, sizeof(chdr));
        uint8_t ceq[4];
        pack_eq(&c->eq, ceq);
        crc = s1_store_crc32_cont(crc, ceq, sizeof(ceq));
        for (uint8_t f = 0; f < S1_FX_COUNT; f++) {
            uint8_t fp[S1_FX_PARAMS];
            for (uint8_t k = 0; k < S1_FX_PARAMS; k++) fp[k] = c->fx[f].p[k];
            crc = s1_store_crc32_cont(crc, fp, sizeof(fp));
        }
        s1_store_voc_t vpak;
        uint8_t vext[2];
        pack_voc(&c->voc, &vpak, vext);
        crc = s1_store_crc32_cont(crc, &vpak, sizeof(vpak));
        crc = s1_store_crc32_cont(crc, vext, sizeof(vext));
    }
    return ~crc;
}

void s1_store_mark_clean(s1_store_t *st, const s1_mixer_t *m, const s1_sched_t *sched) {
    if (!st || !m) return;
    st->profile_dirty      = 0u;
    st->midi_dirty         = 0u;
    st->midi_profile_dirty = 0u;
    st->clean_sig          = s1_store_live_sig(st, m, sched);
    st->dirty              = 0u;
}

void s1_store_sync_clean(s1_store_t *st, const s1_mixer_t *m, const s1_sched_t *sched) {
    if (!st || !m || st->dirty) return;
    st->clean_sig = s1_store_live_sig(st, m, sched);
}

bool s1_store_poll_dirty(s1_store_t *st, const s1_mixer_t *m, const s1_sched_t *sched) {
    if (!st || !m) return false;
    uint32_t sig = s1_store_live_sig(st, m, sched);
    st->dirty = (st->profile_dirty || st->scene_dirty || st->midi_dirty ||
                 st->midi_profile_dirty || sig != st->clean_sig) ? 1u : 0u;
    return st->dirty != 0u;
}

static bool s1_store_sector_is_erased(const s1_store_io_t *io, uint32_t sec_off) {
    for (uint8_t s = 0u; s < S1_STORE_SLOTS_PER_SEC; s++) {
        if (!s1_store_slot_is_erased(io, sec_off + (uint32_t)s * S1_STORE_SLOT_SIZE)) {
            return false;
        }
    }
    return true;
}

int s1_store_save(s1_store_t *st) {
    if (!st || !st->io.read || !st->io.write || !st->io.erase4k) return -1;

    uint8_t target_sec  = 0u;
    uint8_t target_slot = 0u;
    bool    need_erase  = false;

    if (!st->has_valid) {
        target_sec  = 0u;
        target_slot = 0u;
        need_erase  = !s1_store_sector_is_erased(&st->io, S1_STORE_SEC0);
    } else {
        uint8_t found_next = 0u;
        for (uint8_t s = (uint8_t)(st->active_slot + 1u); s < S1_STORE_SLOTS_PER_SEC; s++) {
            uint32_t off = s1_store_sec_addr(st->active_sec) + (uint32_t)s * S1_STORE_SLOT_SIZE;
            if (s1_store_slot_is_erased(&st->io, off)) {
                target_sec  = st->active_sec;
                target_slot = s;
                found_next  = 1u;
                break;
            }
        }
        if (!found_next) {
            target_sec  = (uint8_t)(st->active_sec ^ 1u);
            target_slot = 0u;
            need_erase  = !s1_store_sector_is_erased(&st->io, s1_store_sec_addr(target_sec));
        }
    }

    st->blob.magic   = S1_STORE_MAGIC;
    st->blob.version = S1_STORE_VERSION;
    st->blob.size    = S1_STORE_SLOT_SIZE;
    st->blob.seq     = st->has_valid ? (st->blob.seq + 1u) : 1u;
    memset(st->blob.reserved0, 0, sizeof(st->blob.reserved0));
    st->blob.crc32 = s1_store_crc32(&st->blob, offsetof(s1_store_blob_t, crc32));

    uint32_t sec_off  = s1_store_sec_addr(target_sec);
    uint32_t slot_off = sec_off + (uint32_t)target_slot * S1_STORE_SLOT_SIZE;

    if (st->io.before_write) st->io.before_write(st->io.ctx);
    int rc = 0;
    if (need_erase) {
        if (st->io.before_erase) st->io.before_erase(st->io.ctx);
        rc = st->io.erase4k(sec_off, st->io.ctx);
    }
    if (rc == 0) {
        rc = st->io.write(slot_off, (const uint8_t *)&st->blob, sizeof(st->blob), st->io.ctx);
    }
    if (st->io.after_write) st->io.after_write(st->io.ctx);
    if (rc != 0) return -2;

    const uint8_t *raw = (const uint8_t *)&st->blob;
    uint8_t vbuf[64];
    for (uint32_t pos = 0; pos < S1_STORE_SLOT_SIZE; pos += sizeof(vbuf)) {
        if (st->io.read(slot_off + pos, vbuf, sizeof(vbuf), st->io.ctx) != 0) return -3;
        if (memcmp(vbuf, raw + pos, sizeof(vbuf)) != 0) return -4;
    }

    st->has_valid   = 1u;
    st->active_sec  = target_sec;
    st->active_slot = target_slot;
    st->save_count++;
    return 0;
}

static int8_t clamp_i8(int8_t v, int8_t lo, int8_t hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static void s1_scene_sanitize(s1_scene_t *sc) {
    sc->valid       = sc->valid ? 1u : 0u;
    sc->master_pan  = clamp_pan(sc->master_pan);
    sc->master_mute = sc->master_mute ? 1u : 0u;
    sc->master_mono = sc->master_mono ? 1u : 0u;
    if (sc->song_root >= 12u) sc->song_root = 0u;
    if (sc->song_scale >= S1_VOC_SCL_COUNT) sc->song_scale = (uint8_t)S1_VOC_SCL_MAJ;
    sc->low_db = clamp_i8(sc->low_db, -12, 12);
    sc->mid_db = clamp_i8(sc->mid_db, -12, 12);
    sc->hi_db  = clamp_i8(sc->hi_db,  -12, 12);
    for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
        sc->ch[ch].pan    = clamp_pan(sc->ch[ch].pan);
        sc->ch[ch].mute   = sc->ch[ch].mute ? 1u : 0u;
        sc->ch[ch].solo   = sc->ch[ch].solo ? 1u : 0u;
        sc->ch[ch].low_db = clamp_i8(sc->ch[ch].low_db, -12, 12);
        sc->ch[ch].mid_db = clamp_i8(sc->ch[ch].mid_db, -12, 12);
        sc->ch[ch].hi_db  = clamp_i8(sc->ch[ch].hi_db,  -12, 12);
    }
}

static bool s1_scene_blob_valid(const s1_scene_blob_t *b) {
    if (b->magic != S1_SCENE_MAGIC) return false;
    if (b->version != S1_SCENE_VERSION) return false;
    if (b->size != S1_SCENE_SLOT_SIZE) return false;
    return b->crc32 == s1_store_crc32(b, offsetof(s1_scene_blob_t, crc32));
}

bool s1_store_load_scenes(s1_store_t *st, s1_scene_t out[S1_SCENE_COUNT]) {
    if (!out) return false;
    memset(out, 0, S1_SCENE_COUNT * sizeof(out[0]));
    if (!st || !st->io.read) return false;

    s1_scene_blob_t best;
    s1_scene_blob_t tmp;
    bool     found     = false;
    uint32_t best_seq  = 0u;
    uint8_t  best_slot = 0u;

    for (uint8_t slot = 0u; slot < S1_SCENE_SLOTS_PER_SEC; slot++) {
        uint32_t off = S1_SCENE_SEC + (uint32_t)slot * S1_SCENE_SLOT_SIZE;
        if (st->io.read(off, (uint8_t *)&tmp, sizeof(tmp), st->io.ctx) != 0) continue;
        if (s1_scene_blob_valid(&tmp) && (!found || tmp.seq >= best_seq)) {
            best      = tmp;
            best_seq  = tmp.seq;
            best_slot = slot;
            found     = true;
        }
    }

    if (!found) {
        st->scene_valid = 0u;
        st->scene_seq   = 0u;
        st->scene_slot  = 0u;
        st->scene_dirty = 0u;
        return false;
    }

    for (uint8_t s = 0u; s < S1_SCENE_COUNT; s++) {
        out[s] = best.scenes[s];
        s1_scene_sanitize(&out[s]);
    }
    st->scene_valid = 1u;
    st->scene_seq   = best.seq;
    st->scene_slot  = best_slot;
    st->scene_dirty = 0u;
    return true;
}

int s1_store_save_scenes(s1_store_t *st, const s1_scene_t scenes[S1_SCENE_COUNT]) {
    if (!st || !scenes || !st->io.read || !st->io.write || !st->io.erase4k) return -1;

    uint8_t target_slot = 0u;
    bool    need_erase  = false;
    if (!st->scene_valid) {
        target_slot = 0u;
        need_erase  = !s1_store_range_is_erased(&st->io, S1_SCENE_SEC, S1_STORE_SECTOR_SIZE);
    } else if ((uint8_t)(st->scene_slot + 1u) < S1_SCENE_SLOTS_PER_SEC) {
        uint8_t next_slot = (uint8_t)(st->scene_slot + 1u);
        uint32_t off = S1_SCENE_SEC + (uint32_t)next_slot * S1_SCENE_SLOT_SIZE;
        if (s1_store_range_is_erased(&st->io, off, S1_SCENE_SLOT_SIZE)) {
            target_slot = next_slot;
        } else {
            target_slot = 0u;
            need_erase  = !s1_store_range_is_erased(&st->io, S1_SCENE_SEC, S1_STORE_SECTOR_SIZE);
        }
    } else {
        target_slot = 0u;
        need_erase  = !s1_store_range_is_erased(&st->io, S1_SCENE_SEC, S1_STORE_SECTOR_SIZE);
    }

    s1_scene_blob_t blob;
    memset(&blob, 0, sizeof(blob));
    blob.magic   = S1_SCENE_MAGIC;
    blob.version = S1_SCENE_VERSION;
    blob.size    = S1_SCENE_SLOT_SIZE;
    blob.seq     = st->scene_valid ? (st->scene_seq + 1u) : 1u;
    for (uint8_t s = 0u; s < S1_SCENE_COUNT; s++) {
        blob.scenes[s] = scenes[s];
        s1_scene_sanitize(&blob.scenes[s]);
    }
    blob.crc32 = s1_store_crc32(&blob, offsetof(s1_scene_blob_t, crc32));

    uint32_t slot_off = S1_SCENE_SEC + (uint32_t)target_slot * S1_SCENE_SLOT_SIZE;
    if (st->io.before_write) st->io.before_write(st->io.ctx);
    int rc = 0;
    if (need_erase) {
        if (st->io.before_erase) st->io.before_erase(st->io.ctx);
        rc = st->io.erase4k(S1_SCENE_SEC, st->io.ctx);
    }
    if (rc == 0) {
        rc = st->io.write(slot_off, (const uint8_t *)&blob, sizeof(blob), st->io.ctx);
    }
    if (st->io.after_write) st->io.after_write(st->io.ctx);
    if (rc != 0) return -2;

    const uint8_t *raw = (const uint8_t *)&blob;
    uint8_t vbuf[64];
    for (uint32_t pos = 0; pos < S1_SCENE_SLOT_SIZE; pos += sizeof(vbuf)) {
        if (st->io.read(slot_off + pos, vbuf, sizeof(vbuf), st->io.ctx) != 0) return -3;
        if (memcmp(vbuf, raw + pos, sizeof(vbuf)) != 0) return -4;
    }

    st->scene_valid = 1u;
    st->scene_seq   = blob.seq;
    st->scene_slot  = target_slot;
    st->scene_dirty = 0u;
    return 0;
}

static uint32_t s1_midi_sec_addr(uint8_t sec) {
    return (sec == 0u) ? S1_MIDI_STORE_SEC0 : S1_MIDI_STORE_SEC1;
}

static bool s1_midi_blob_valid(const s1_midi_store_blob_t *b) {
    if (b->magic != S1_MIDI_STORE_MAGIC) return false;
    if (b->version != S1_MIDI_STORE_VERSION) return false;
    if (b->size != S1_MIDI_STORE_SLOT_SIZE) return false;
    return b->crc32 == s1_store_crc32(b, offsetof(s1_midi_store_blob_t, crc32));
}

static int s1_store_find_midi_profile(const s1_store_t *st, uint64_t dev_id) {
    if (!st || dev_id == 0ULL) return -1;
    for (uint8_t i = 0u; i < S1_STORE_MAX_PROFILES; i++) {
        if (st->midi_blob.profiles[i].dev_id == dev_id) return (int)i;
    }
    return -1;
}

static void pack_midi_profile(const s1_midi_dev_cfg_t *c, s1_midi_store_profile_t *pr) {
    pr->ch    = c->ch & 0x0Fu;
    pr->cable = c->cable & 0x0Fu;
    pr->vel   = (c->vel < 1u) ? 1u : ((c->vel > 127u) ? 127u : c->vel);
    pr->flags = (uint8_t)(0x80u |
                          (c->key_mode ? 0x01u : 0x00u) |
                          (c->clk_en ? 0x02u : 0x00u));
    pr->oct   = clamp_i8(c->oct, -3, 3);
    pr->pgm   = (c->pgm < 128u) ? c->pgm : S1_MIDI_PGM_UNSET;
    pr->multi_cc_idx = (c->multi_cc_idx < S1_MIDI_TOTAL_CCS) ? c->multi_cc_idx : 0u;
    pr->pad0  = 0u;
    for (uint8_t i = 0u; i < S1_MIDI_TOTAL_CCS; i++) {
        uint8_t b = (uint8_t)(i / S1_MIDI_CC_PER_BANK);
        uint8_t k = (uint8_t)(i % S1_MIDI_CC_PER_BANK);
        pr->cc_num[i] = c->cc_num[b][k] & 0x7Fu;
        for (uint8_t j = 0u; j < 4u; j++) {
            char ch = c->cc_lbl[b][k][j];
            if (ch == '\0') {
                while (j < 4u) pr->cc_lbl[i][j++] = 0u;
                break;
            }
            pr->cc_lbl[i][j] = (uint8_t)ch;
        }
    }
}

static void unpack_midi_profile(const s1_midi_store_profile_t *pr, s1_midi_dev_cfg_t *c) {
    s1_midi_dev_cfg_default(c);
    if (!pr || !(pr->flags & 0x80u)) return;
    c->ch           = pr->ch & 0x0Fu;
    c->cable        = pr->cable & 0x0Fu;
    c->vel          = (pr->vel < 1u) ? 1u : ((pr->vel > 127u) ? 127u : pr->vel);
    c->key_mode     = (pr->flags & 0x01u) ? S1_MIDI_KEY_SCL : S1_MIDI_KEY_CHR;
    c->clk_en       = (pr->flags & 0x02u) ? 1u : 0u;
    c->oct          = clamp_i8(pr->oct, -3, 3);
    c->pgm          = (pr->pgm < 128u) ? pr->pgm : S1_MIDI_PGM_UNSET;
    c->multi_cc_idx = (pr->multi_cc_idx < S1_MIDI_TOTAL_CCS) ? pr->multi_cc_idx : 0u;
    for (uint8_t i = 0u; i < S1_MIDI_TOTAL_CCS; i++) {
        uint8_t b = (uint8_t)(i / S1_MIDI_CC_PER_BANK);
        uint8_t k = (uint8_t)(i % S1_MIDI_CC_PER_BANK);
        c->cc_num[b][k] = pr->cc_num[i] & 0x7Fu;
        for (uint8_t j = 0u; j < 4u; j++) {
            uint8_t ch = pr->cc_lbl[i][j];
            c->cc_lbl[b][k][j] = (ch >= 0x20u && ch <= 0x7Eu) ? (char)ch : '\0';
        }
        c->cc_lbl[b][k][4] = '\0';
    }
}

bool s1_store_load_midi(s1_store_t *st) {
    if (!st || !st->io.read) return false;
    s1_midi_store_blob_t cand;
    bool found = false;
    uint32_t best_seq = 0u;
    uint8_t best_sec = 0u, best_slot = 0u;

    for (uint8_t sec = 0u; sec < 2u; sec++) {
        uint32_t base = s1_midi_sec_addr(sec);
        for (uint8_t slot = 0u; slot < S1_MIDI_STORE_SLOTS_SEC; slot++) {
            uint32_t off = base + (uint32_t)slot * S1_MIDI_STORE_SLOT_SIZE;
            if (st->io.read(off, (uint8_t *)&cand, sizeof(cand), st->io.ctx) != 0) continue;
            if (!s1_midi_blob_valid(&cand)) continue;
            if (!found || cand.seq >= best_seq) {
                st->midi_blob = cand;
                best_seq      = cand.seq;
                best_sec      = sec;
                best_slot     = slot;
                found         = true;
            }
        }
    }

    if (!found) {
        memset(&st->midi_blob, 0, sizeof(st->midi_blob));
        st->midi_blob.magic   = S1_MIDI_STORE_MAGIC;
        st->midi_blob.version = S1_MIDI_STORE_VERSION;
        st->midi_blob.size    = S1_MIDI_STORE_SLOT_SIZE;
        st->midi_valid        = 0u;
        st->midi_active_sec   = 0u;
        st->midi_active_slot  = 0u;
        st->midi_lru_clock    = 0u;
        return false;
    }

    st->midi_valid       = 1u;
    st->midi_active_sec  = best_sec;
    st->midi_active_slot = best_slot;
    uint32_t max_lru = 0u;
    for (uint8_t i = 0u; i < S1_STORE_MAX_PROFILES; i++) {
        if (st->midi_blob.profiles[i].dev_id != 0ULL &&
            st->midi_blob.profiles[i].seq > max_lru) {
            max_lru = st->midi_blob.profiles[i].seq;
        }
    }
    st->midi_lru_clock = max_lru;
    return true;
}

bool s1_store_apply_midi(s1_store_t *st, s1_midi_ctrl_t *mc, uint8_t port, uint64_t dev_id) {
    if (!mc || port >= S1_MIDI_PORTS) return false;
    s1_midi_port_reset(&mc->port[port]);
    if (!st || dev_id == 0ULL) return false;
    int idx = s1_store_find_midi_profile(st, dev_id);
    if (idx < 0) return false;
    s1_midi_store_profile_t *pr = &st->midi_blob.profiles[idx];
    unpack_midi_profile(pr, &mc->port[port].cfg);
    pr->seq = ++st->midi_lru_clock;
    return true;
}

void s1_store_capture_midi(s1_store_t *st, const s1_midi_ctrl_t *mc, uint8_t port, uint64_t dev_id) {
    if (!st || !mc || port >= S1_MIDI_PORTS || dev_id == 0ULL) return;
    int target = s1_store_find_midi_profile(st, dev_id);
    if (target < 0) {
        for (uint8_t i = 0u; i < S1_STORE_MAX_PROFILES; i++) {
            if (st->midi_blob.profiles[i].dev_id == 0ULL) {
                target = (int)i;
                break;
            }
        }
    }
    if (target < 0) {
        uint32_t min_seq = st->midi_blob.profiles[0].seq;
        target = 0;
        for (uint8_t i = 1u; i < S1_STORE_MAX_PROFILES; i++) {
            if (st->midi_blob.profiles[i].seq < min_seq) {
                min_seq = st->midi_blob.profiles[i].seq;
                target = (int)i;
            }
        }
    }
    s1_midi_store_profile_t *pr = &st->midi_blob.profiles[target];
    memset(pr, 0, sizeof(*pr));
    pr->dev_id = dev_id;
    pr->seq    = ++st->midi_lru_clock;
    pack_midi_profile(&mc->port[port].cfg, pr);
}

bool s1_store_capture_midi_if_changed(s1_store_t *st, const s1_midi_ctrl_t *mc, uint8_t port, uint64_t dev_id) {
    if (!st || !mc || port >= S1_MIDI_PORTS || dev_id == 0ULL) return false;
    s1_midi_store_profile_t exp, cur;
    memset(&exp, 0, sizeof(exp));
    memset(&cur, 0, sizeof(cur));
    int idx = s1_store_find_midi_profile(st, dev_id);
    if (idx >= 0) {
        s1_midi_dev_cfg_t tmp;
        unpack_midi_profile(&st->midi_blob.profiles[idx], &tmp);
        pack_midi_profile(&tmp, &exp);
    } else {
        s1_midi_dev_cfg_t def;
        s1_midi_dev_cfg_default(&def);
        pack_midi_profile(&def, &exp);
    }
    pack_midi_profile(&mc->port[port].cfg, &cur);
    if (memcmp(&exp.ch, &cur.ch, sizeof(s1_midi_store_profile_t) - offsetof(s1_midi_store_profile_t, ch)) == 0) {
        return false;
    }
    s1_store_capture_midi(st, mc, port, dev_id);
    return true;
}

void s1_store_capture_midi_all(s1_store_t *st, const s1_midi_ctrl_t *mc,
                               const s1_midi_port_info_t infos[S1_MIDI_PORTS]) {
    if (!st || !mc || !infos) return;
    for (uint8_t p = 0u; p < S1_MIDI_PORTS; p++) {
        if (infos[p].connected && infos[p].dev_id != 0ULL) {
            s1_store_capture_midi(st, mc, p, infos[p].dev_id);
        }
    }
}

int s1_store_save_midi(s1_store_t *st) {
    if (!st || !st->io.read || !st->io.write || !st->io.erase4k) return -1;

    uint8_t target_sec  = 0u;
    uint8_t target_slot = 0u;
    bool    need_erase  = false;
    if (!st->midi_valid) {
        target_sec  = 0u;
        target_slot = 0u;
        need_erase  = !s1_store_range_is_erased(&st->io, S1_MIDI_STORE_SEC0, S1_STORE_SECTOR_SIZE);
    } else {
        uint8_t found_next = 0u;
        for (uint8_t s = (uint8_t)(st->midi_active_slot + 1u); s < S1_MIDI_STORE_SLOTS_SEC; s++) {
            uint32_t off = s1_midi_sec_addr(st->midi_active_sec) + (uint32_t)s * S1_MIDI_STORE_SLOT_SIZE;
            if (s1_store_range_is_erased(&st->io, off, S1_MIDI_STORE_SLOT_SIZE)) {
                target_sec  = st->midi_active_sec;
                target_slot = s;
                found_next  = 1u;
                break;
            }
        }
        if (!found_next) {
            target_sec  = (uint8_t)(st->midi_active_sec ^ 1u);
            target_slot = 0u;
            need_erase  = !s1_store_range_is_erased(&st->io, s1_midi_sec_addr(target_sec), S1_STORE_SECTOR_SIZE);
        }
    }

    st->midi_blob.magic   = S1_MIDI_STORE_MAGIC;
    st->midi_blob.version = S1_MIDI_STORE_VERSION;
    st->midi_blob.size    = S1_MIDI_STORE_SLOT_SIZE;
    st->midi_blob.seq     = st->midi_valid ? (st->midi_blob.seq + 1u) : 1u;
    memset(st->midi_blob.reserved, 0, sizeof(st->midi_blob.reserved));
    st->midi_blob.crc32   = s1_store_crc32(&st->midi_blob, offsetof(s1_midi_store_blob_t, crc32));

    uint32_t sec_off  = s1_midi_sec_addr(target_sec);
    uint32_t slot_off = sec_off + (uint32_t)target_slot * S1_MIDI_STORE_SLOT_SIZE;

    if (st->io.before_write) st->io.before_write(st->io.ctx);
    int rc = 0;
    if (need_erase) {
        if (st->io.before_erase) st->io.before_erase(st->io.ctx);
        rc = st->io.erase4k(sec_off, st->io.ctx);
    }
    if (rc == 0) {
        rc = st->io.write(slot_off, (const uint8_t *)&st->midi_blob, sizeof(st->midi_blob), st->io.ctx);
    }
    if (st->io.after_write) st->io.after_write(st->io.ctx);
    if (rc != 0) return -2;

    const uint8_t *raw = (const uint8_t *)&st->midi_blob;
    uint8_t vbuf[64];
    for (uint32_t pos = 0u; pos < S1_MIDI_STORE_SLOT_SIZE; pos += sizeof(vbuf)) {
        if (st->io.read(slot_off + pos, vbuf, sizeof(vbuf), st->io.ctx) != 0) return -3;
        if (memcmp(vbuf, raw + pos, sizeof(vbuf)) != 0) return -4;
    }

    st->midi_valid         = 1u;
    st->midi_active_sec    = target_sec;
    st->midi_active_slot   = target_slot;
    st->midi_dirty         = 0u;
    st->midi_profile_dirty = 0u;
    return 0;
}
