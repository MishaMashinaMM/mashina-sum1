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

_Static_assert(sizeof(s1_store_profile_v1_t) == 56u, "v1 profile size must be 56B");
_Static_assert(sizeof(s1_store_blob_v1_t) == S1_STORE_SLOT_SIZE_V1, "v1 store blob must be 1024B");
_Static_assert(sizeof(s1_store_profile_t) == 64u, "profile size must be 64B");
_Static_assert(sizeof(s1_store_voc_t) == 4u, "voc profile must be 4B");
_Static_assert(sizeof(s1_store_blob_t) == S1_STORE_SLOT_SIZE, "store blob must be 2048B");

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

static bool s1_store_slot_is_erased(const s1_store_io_t *io, uint32_t off) {
    if (!io || !io->read) return false;
    uint8_t buf[64];
    for (uint32_t pos = 0; pos < S1_STORE_SLOT_SIZE; pos += sizeof(buf)) {
        if (io->read(off + pos, buf, sizeof(buf), io->ctx) != 0) return false;
        for (uint32_t i = 0; i < sizeof(buf); i++) {
            if (buf[i] != 0xFFu) return false;
        }
    }
    return true;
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

static void s1_store_migrate_v1(const s1_store_blob_v1_t *v1, s1_store_blob_t *out) {
    memset(out, 0, sizeof(*out));
    out->magic       = S1_STORE_MAGIC;
    out->version     = S1_STORE_VERSION;
    out->size        = S1_STORE_SLOT_SIZE;
    out->seq         = v1->seq;
    out->bpm         = v1->bpm;
    out->master_vol  = v1->master_vol;
    out->master_trim = v1->master_trim;
    out->master_mute = v1->master_mute;
    out->master_pan  = v1->master_pan;

    for (uint8_t f = 0u; f < S1_STORE_FX_V1; f++) {
        for (uint8_t k = 0u; k < S1_FX_PARAMS; k++) {
            out->master_fx[f][k] = v1->master_fx[f][k];
        }
    }
    s1_fx_slot_t tmp_tun, tmp_cho;
    s1_mixer_reset_fx_slot(&tmp_tun, S1_FX_TUNE);
    s1_mixer_reset_fx_slot(&tmp_cho, S1_FX_CHOIR);
    for (uint8_t k = 0u; k < S1_FX_PARAMS; k++) {
        out->master_fx[S1_FX_TUNE][k]  = tmp_tun.p[k];
        out->master_fx[S1_FX_CHOIR][k] = tmp_cho.p[k];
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
        for (uint8_t k = 0u; k < S1_FX_PARAMS; k++) {
            dp->afb[k] = sp->afb[k];
        }
        for (uint8_t f = 0u; f < S1_STORE_FX_V1; f++) {
            for (uint8_t k = 0u; k < S1_FX_PARAMS; k++) {
                dp->fx[f][k] = sp->fx[f][k];
            }
        }
        if (sp->dev_id != 0ULL) {
            for (uint8_t k = 0u; k < S1_FX_PARAMS; k++) {
                dp->fx[S1_FX_TUNE][k]  = tmp_tun.p[k];
                dp->fx[S1_FX_CHOIR][k] = tmp_cho.p[k];
            }
        }
        out->voc_profiles[i] = v1->voc_profiles[i];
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
    st->blob.master_vol  = 220u;
    st->blob.master_trim = 200u;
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
        return false;
    }

    st->has_valid   = 1u;
    st->active_sec  = best_sec;
    st->active_slot = best_slot;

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
    m->bpm         = clamp_u16(st->blob.bpm, S1_BPM_MIN, S1_BPM_MAX);
    m->master_vol  = st->blob.master_vol;
    m->master_trim = st->blob.master_trim;
    m->master_mute = st->blob.master_mute ? 1u : 0u;
    m->master_pan  = clamp_pan(st->blob.master_pan);
    for (uint8_t f = 0; f < S1_FX_COUNT; f++) {
        for (uint8_t k = 0; k < S1_FX_PARAMS; k++) {
            m->master_fx[f].p[k] = st->blob.master_fx[f][k];
        }
    }
}

static void pack_voc(const s1_voc_cfg_t *v, s1_store_voc_t *out) {
    int oct = v->octave;
    if (oct < -1) oct = -1;
    if (oct > 1)  oct = 1;
    out->mix         = v->mix;
    out->carrier_oct = (uint8_t)((v->carrier & 0x0Fu) | ((uint8_t)(oct + 1) << 4));
    out->root_scale  = (uint8_t)((v->root & 0x0Fu) | ((v->scale & 0x0Fu) << 4));
    out->chord_flags = (uint8_t)((v->chord & 0x0Fu) | 0x80u);
}

static void unpack_voc(const s1_store_voc_t *in, s1_voc_cfg_t *out) {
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
}

static void reset_channel_user_controls(s1_mix_ch_t *c) {
    c->level = 200u;
    c->pan   = 0;
    c->mute  = 0u;
    c->solo  = 0u;
    s1_mixer_reset_afb(&c->afb);
    s1_voc_cfg_default(&c->voc);
    for (uint8_t f = 0; f < S1_FX_COUNT; f++) {
        s1_mixer_reset_fx_slot(&c->fx[f], f);
    }
}

static bool slot_is_all_zero(const uint8_t p[S1_FX_PARAMS]) {
    return (p[0] | p[1] | p[2] | p[3]) == 0u;
}

bool s1_store_apply_channel(s1_store_t *st, s1_mixer_t *m, uint8_t ch, uint64_t dev_id) {
    if (!m || ch >= S1_MAX_CH) return false;
    s1_mix_ch_t *c = &m->ch[ch];

    /* Always start a newly attached device clean instead of inheriting stale FX/mute */
    reset_channel_user_controls(c);

    if (!st || dev_id == 0ULL) return false;
    int idx = s1_store_find_profile(st, dev_id);
    if (idx < 0) return false;

    s1_store_profile_t *pr = &st->blob.profiles[idx];
    c->level = pr->level;
    c->pan   = clamp_pan(pr->pan);
    c->mute  = pr->mute ? 1u : 0u;
    c->solo  = pr->solo ? 1u : 0u;
    for (uint8_t k = 0; k < S1_FX_PARAMS; k++) {
        c->afb.p[k] = pr->afb[k];
    }
    for (uint8_t f = 0; f < S1_FX_COUNT; f++) {
        if (f == S1_FX_CHOIR && slot_is_all_zero(pr->fx[f])) {
            s1_mixer_reset_fx_slot(&c->fx[f], f);
        } else {
            for (uint8_t k = 0; k < S1_FX_PARAMS; k++) {
                c->fx[f].p[k] = pr->fx[f][k];
            }
        }
    }
    unpack_voc(&st->blob.voc_profiles[idx], &c->voc);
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
    pr->dev_id = dev_id;
    pr->seq    = ++st->profile_lru_clock;
    pr->level  = c->level;
    pr->pan    = c->pan;
    pr->mute   = c->mute ? 1u : 0u;
    pr->solo   = c->solo ? 1u : 0u;
    for (uint8_t k = 0; k < S1_FX_PARAMS; k++) {
        pr->afb[k] = c->afb.p[k];
    }
    for (uint8_t f = 0; f < S1_FX_COUNT; f++) {
        for (uint8_t k = 0; k < S1_FX_PARAMS; k++) {
            pr->fx[f][k] = c->fx[f].p[k];
        }
    }
    pack_voc(&c->voc, &st->blob.voc_profiles[target]);
}

bool s1_store_capture_if_changed(s1_store_t *st, const s1_mixer_t *m, uint8_t ch, uint64_t dev_id) {
    if (!st || !m || ch >= S1_MAX_CH || dev_id == 0ULL) return false;

    s1_store_profile_t exp;
    s1_store_voc_t exp_voc;
    int idx = s1_store_find_profile(st, dev_id);
    if (idx >= 0) {
        exp = st->blob.profiles[idx];
        if (slot_is_all_zero(exp.fx[S1_FX_CHOIR])) {
            s1_fx_slot_t slot;
            s1_mixer_reset_fx_slot(&slot, S1_FX_CHOIR);
            for (uint8_t k = 0; k < S1_FX_PARAMS; k++) exp.fx[S1_FX_CHOIR][k] = slot.p[k];
        }
        s1_voc_cfg_t tmp_voc;
        unpack_voc(&st->blob.voc_profiles[idx], &tmp_voc);
        pack_voc(&tmp_voc, &exp_voc);
    } else {
        memset(&exp, 0, sizeof(exp));
        exp.level = 200u;
        s1_afb_cfg_t afb;
        s1_mixer_reset_afb(&afb);
        for (uint8_t k = 0; k < S1_FX_PARAMS; k++) exp.afb[k] = afb.p[k];
        s1_fx_slot_t slot;
        for (uint8_t f = 0; f < S1_FX_COUNT; f++) {
            s1_mixer_reset_fx_slot(&slot, f);
            for (uint8_t k = 0; k < S1_FX_PARAMS; k++) exp.fx[f][k] = slot.p[k];
        }
        s1_voc_cfg_t def_voc;
        s1_voc_cfg_default(&def_voc);
        pack_voc(&def_voc, &exp_voc);
    }

    const s1_mix_ch_t *c = &m->ch[ch];
    s1_store_voc_t cur_voc;
    pack_voc(&c->voc, &cur_voc);
    bool differs = (c->level != exp.level) ||
                   (c->pan != exp.pan) ||
                   ((c->mute ? 1u : 0u) != exp.mute) ||
                   ((c->solo ? 1u : 0u) != exp.solo) ||
                   (memcmp(&cur_voc, &exp_voc, sizeof(cur_voc)) != 0);
    for (uint8_t k = 0; !differs && k < S1_FX_PARAMS; k++) {
        if (c->afb.p[k] != exp.afb[k]) differs = true;
    }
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
    st->blob.bpm         = m->bpm;
    st->blob.master_vol  = m->master_vol;
    st->blob.master_trim = m->master_trim;
    st->blob.master_mute = m->master_mute ? 1u : 0u;
    st->blob.master_pan  = m->master_pan;
    for (uint8_t f = 0; f < S1_FX_COUNT; f++) {
        for (uint8_t k = 0; k < S1_FX_PARAMS; k++) {
            st->blob.master_fx[f][k] = m->master_fx[f].p[k];
        }
    }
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
    uint8_t  mhdr[5] = {
        m->master_vol,
        m->master_trim,
        (uint8_t)(m->master_mute ? 1u : 0u),
        (uint8_t)m->master_pan,
        st ? st->profile_dirty : 0u
    };
    crc = s1_store_crc32_cont(crc, &bpm, sizeof(bpm));
    crc = s1_store_crc32_cont(crc, mhdr, sizeof(mhdr));
    for (uint8_t f = 0; f < S1_FX_COUNT; f++) {
        uint8_t fp[S1_FX_PARAMS];
        for (uint8_t k = 0; k < S1_FX_PARAMS; k++) fp[k] = m->master_fx[f].p[k];
        crc = s1_store_crc32_cont(crc, fp, sizeof(fp));
    }
    for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
        bool occ = (sched && sched->occupied[ch] && sched->cfg[ch].dev_id != 0ULL);
        uint64_t did = occ ? sched->cfg[ch].dev_id : 0ULL;
        crc = s1_store_crc32_cont(crc, &did, sizeof(did));
        if (!occ) continue;
        const s1_mix_ch_t *c = &m->ch[ch];
        uint8_t chdr[4] = {
            c->level,
            (uint8_t)c->pan,
            (uint8_t)(c->mute ? 1u : 0u),
            (uint8_t)(c->solo ? 1u : 0u)
        };
        crc = s1_store_crc32_cont(crc, chdr, sizeof(chdr));
        uint8_t afbp[S1_FX_PARAMS];
        for (uint8_t k = 0; k < S1_FX_PARAMS; k++) afbp[k] = c->afb.p[k];
        crc = s1_store_crc32_cont(crc, afbp, sizeof(afbp));
        for (uint8_t f = 0; f < S1_FX_COUNT; f++) {
            uint8_t fp[S1_FX_PARAMS];
            for (uint8_t k = 0; k < S1_FX_PARAMS; k++) fp[k] = c->fx[f].p[k];
            crc = s1_store_crc32_cont(crc, fp, sizeof(fp));
        }
        s1_store_voc_t vpak;
        pack_voc(&c->voc, &vpak);
        crc = s1_store_crc32_cont(crc, &vpak, sizeof(vpak));
    }
    return ~crc;
}

void s1_store_mark_clean(s1_store_t *st, const s1_mixer_t *m, const s1_sched_t *sched) {
    if (!st || !m) return;
    st->profile_dirty = 0u;
    st->clean_sig     = s1_store_live_sig(st, m, sched);
    st->dirty         = 0u;
}

void s1_store_sync_clean(s1_store_t *st, const s1_mixer_t *m, const s1_sched_t *sched) {
    if (!st || !m || st->dirty) return;
    st->clean_sig = s1_store_live_sig(st, m, sched);
}

bool s1_store_poll_dirty(s1_store_t *st, const s1_mixer_t *m, const s1_sched_t *sched) {
    if (!st || !m) return false;
    uint32_t sig = s1_store_live_sig(st, m, sched);
    st->dirty = (st->profile_dirty || sig != st->clean_sig) ? 1u : 0u;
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
    memset(st->blob.reserved1, 0, sizeof(st->blob.reserved1));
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
