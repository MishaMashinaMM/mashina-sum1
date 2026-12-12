/* SPDX-License-Identifier: MPL-2.0
 * SUM-1 FM-1 Wi-Fi credential reader (FL_DATA_LO = 0x097000).
 *
 * Matches the FM-1 stored config header (magic 'FM1C', version 1..3)
 * byte-for-byte so SUM-1 can join the user's saved 2.4 GHz Wi-Fi network
 * without touching or overwriting the config sector.
 */
#ifndef S1_WIFI_CFG_H
#define S1_WIFI_CFG_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#define S1_WIFI_CFG_FLASH_OFF 0x097000u
#define S1_WIFI_CFG_MAGIC     0x43314D46u /* 'FM1C' */
#define S1_WIFI_SSID_MAX      33u
#define S1_WIFI_PASS_MAX      65u
#define S1_WIFI_CFG_HDR_BYTES (4u + 1u + 1u + S1_WIFI_SSID_MAX + S1_WIFI_PASS_MAX) /* 104 bytes */

typedef struct {
    char ssid[S1_WIFI_SSID_MAX];
    char pass[S1_WIFI_PASS_MAX];
} s1_wifi_creds_t;

/* Parse the first 104 bytes of the FM-1 stored config sector into out.
 * Returns true iff valid magic, version 1..4, has_wifi == 1, and non-empty SSID. */
static inline bool s1_parse_wifi_cfg(const uint8_t *raw, size_t len, s1_wifi_creds_t *out) {
    if (!raw || !out || len < S1_WIFI_CFG_HDR_BYTES) return false;
    uint32_t magic = (uint32_t)raw[0] | ((uint32_t)raw[1] << 8) |
                     ((uint32_t)raw[2] << 16) | ((uint32_t)raw[3] << 24);
    uint8_t version  = raw[4];
    uint8_t has_wifi = raw[5];
    if (magic != S1_WIFI_CFG_MAGIC || version < 1u || version > 4u || has_wifi != 1u) {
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

/* Pack FM-1 stored Wi-Fi config header ('FM1C', version 1, compatible with VizardFM v1->v4). */
static inline bool s1_pack_wifi_cfg(const char *ssid, const char *pass,
                                    uint8_t out[S1_WIFI_CFG_HDR_BYTES]) {
    if (!out || !ssid || ssid[0] == '\0') return false;
    memset(out, 0, S1_WIFI_CFG_HDR_BYTES);
    out[0] = (uint8_t)(S1_WIFI_CFG_MAGIC & 0xFFu);
    out[1] = (uint8_t)((S1_WIFI_CFG_MAGIC >> 8) & 0xFFu);
    out[2] = (uint8_t)((S1_WIFI_CFG_MAGIC >> 16) & 0xFFu);
    out[3] = (uint8_t)((S1_WIFI_CFG_MAGIC >> 24) & 0xFFu);
    out[4] = 1u; /* version 1 */
    out[5] = 1u; /* has_wifi */
    for (size_t i = 0u; i + 1u < S1_WIFI_SSID_MAX && ssid[i] != '\0'; i++) {
        out[6u + i] = (uint8_t)ssid[i];
    }
    if (pass) {
        for (size_t i = 0u; i + 1u < S1_WIFI_PASS_MAX && pass[i] != '\0'; i++) {
            out[6u + S1_WIFI_SSID_MAX + i] = (uint8_t)pass[i];
        }
    }
    return true;
}

/* Minimal SoftAP captive-portal DNS reply pointing any queried domain to ip4 */
static inline size_t s1_dns_build_captive_reply(const uint8_t *query, size_t qlen,
                                                 const uint8_t ip4[4],
                                                 uint8_t *out, size_t cap) {
    if (!query || !ip4 || !out || qlen < 17u) return 0u;
    size_t pos = 12u;
    while (pos < qlen && query[pos] != 0u) {
        pos += (size_t)query[pos] + 1u;
    }
    if (pos + 5u > qlen) return 0u;
    size_t q_end = pos + 5u;
    size_t needed = q_end + 16u;
    if (needed > cap) return 0u;

    memcpy(out, query, q_end);
    out[2] = 0x81u; out[3] = 0x80u; /* Response, recursion available, no error */
    out[6] = 0x00u; out[7] = 0x01u; /* ANCOUNT = 1 */
    out[8] = 0x00u; out[9] = 0x00u;
    out[10] = 0x00u; out[11] = 0x00u;

    size_t o = q_end;
    out[o++] = 0xC0u; out[o++] = 0x0Cu; /* Pointer to QNAME at offset 12 */
    out[o++] = 0x00u; out[o++] = 0x01u; /* TYPE A */
    out[o++] = 0x00u; out[o++] = 0x01u; /* CLASS IN */
    out[o++] = 0x00u; out[o++] = 0x00u; out[o++] = 0x00u; out[o++] = 60u; /* TTL 60s */
    out[o++] = 0x00u; out[o++] = 0x04u; /* RDLENGTH 4 */
    memcpy(out + o, ip4, 4u);
    o += 4u;
    return o;
}

/* Minimal RFC 6762 mDNS A-record answer for <hostname>.local -> ip4 */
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
