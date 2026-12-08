/* SPDX-License-Identifier: MPL-2.0
 * Shared VizardFM / SUM-1 Wi-Fi credential reader (FL_DATA_LO = 0x097000).
 *
 * Matches VizardFM's fm1_stored_config_t header (magic 'FM1C', version 1..3)
 * byte-for-byte so SUM-1 can join the user's saved 2.4 GHz Wi-Fi network
 * without touching or overwriting VizardFM's config sector.
 */
#ifndef S1_WIFI_CFG_H
#define S1_WIFI_CFG_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#define S1_VIZ_CFG_FLASH_OFF 0x097000u
#define S1_VIZ_CFG_MAGIC     0x43314D46u /* 'FM1C' */
#define S1_WIFI_SSID_MAX     33u
#define S1_WIFI_PASS_MAX     65u
#define S1_VIZ_CFG_HDR_BYTES (4u + 1u + 1u + S1_WIFI_SSID_MAX + S1_WIFI_PASS_MAX) /* 104 bytes */

typedef struct {
    char ssid[S1_WIFI_SSID_MAX];
    char pass[S1_WIFI_PASS_MAX];
} s1_wifi_creds_t;

/* Parse the first 104 bytes of VizardFM's stored config sector into out.
 * Returns true iff valid magic, version 1..3, has_wifi == 1, and non-empty SSID. */
static inline bool s1_parse_vizard_wifi_cfg(const uint8_t *raw, size_t len, s1_wifi_creds_t *out) {
    if (!raw || !out || len < S1_VIZ_CFG_HDR_BYTES) return false;
    uint32_t magic = (uint32_t)raw[0] | ((uint32_t)raw[1] << 8) |
                     ((uint32_t)raw[2] << 16) | ((uint32_t)raw[3] << 24);
    uint8_t version  = raw[4];
    uint8_t has_wifi = raw[5];
    if (magic != S1_VIZ_CFG_MAGIC || version < 1u || version > 3u || has_wifi != 1u) {
        return false;
    }
    const uint8_t *ssid = raw + 6u;
    const uint8_t *pass = raw + 6u + S1_WIFI_SSID_MAX;
    if (ssid[0] == 0u || ssid[0] == 0xFFu) return false;

    memset(out, 0, sizeof(*out));
    for (size_t i = 0; i < S1_WIFI_SSID_MAX - 1u && ssid[i] != 0u; i++) {
        if (ssid[i] < 0x20u || ssid[i] > 0x7Eu) return false;
        out->ssid[i] = (char)ssid[i];
    }
    for (size_t i = 0; i < S1_WIFI_PASS_MAX - 1u && pass[i] != 0u; i++) {
        if (pass[i] < 0x20u || pass[i] > 0x7Eu) return false;
        out->pass[i] = (char)pass[i];
    }
    return out->ssid[0] != '\0';
}

/* Minimal RFC 6762 mDNS A-record answer for <hostname>.local -> ip4 (from VizardFM) */
static inline size_t s1_mdns_build_a_response(const char *hostname, const uint8_t ip4[4],
                                              uint8_t *out, size_t cap) {
    if (!hostname || !ip4 || !out) return 0u;
    size_t hlen = strlen(hostname);
    if (hlen == 0u || hlen > 63u) return 0u;
    size_t needed = 12u + 1u + hlen + 6u + 1u + 14u;
    if (needed > cap) return 0u;

    memset(out, 0, needed);
    out[2] = 0x84u; out[3] = 0x00u; /* Authoritative response */
    out[7] = 1u;                    /* ANCOUNT = 1 */
    size_t o = 12u;
    out[o++] = (uint8_t)hlen;
    memcpy(out + o, hostname, hlen);
    o += hlen;
    out[o++] = 5u;
    memcpy(out + o, "local", 5u);
    o += 5u;
    out[o++] = 0u;
    out[o++] = 0x00u; out[o++] = 0x01u; /* TYPE A */
    out[o++] = 0x80u; out[o++] = 0x01u; /* CLASS IN + cache flush */
    out[o++] = 0x00u; out[o++] = 0x00u; out[o++] = 0x00u; out[o++] = 120u; /* TTL 120s */
    out[o++] = 0x00u; out[o++] = 0x04u; /* RDLENGTH 4 */
    memcpy(out + o, ip4, 4u);
    o += 4u;
    return o;
}

#endif /* S1_WIFI_CFG_H */
