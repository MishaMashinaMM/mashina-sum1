/* SPDX-License-Identifier: MPL-2.0
 * SUM-1 host unit tests: UAC1 descriptor parsing, multi-device scheduler,
 * PCM peak metering, bus-load budget, and delivery statistics. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "usb/uac_host_desc.h"
#include "mix/s1_stream.h"
#include "mix/s1_vocoder.h"
#include "mix/s1_autotune.h"
#include "mix/s1_choir.h"
#include "mix/s1_mixer.h"
#include "midi/s1_midi_remote.h"
#include "store/s1_store.h"
#include "ui/s1_text.h"
#include "ui/s1_palette.h"
#include "ui/s1_splash.h"
#include "ui/s1_ui.h"
#include "debug/s1_wifi_cfg.h"
#include "debug/s1_diag.h"
#include "debug/s1_rpc.h"
#include "core/s1_proto.h"
#include "net/s1_mini_tcp.h"
#include "net/s1_usb_ncm.h"
#include "net/bbs_assets.h"

static void test_fm1_descriptor(void) {
    /* Realistic M-VAVE FM-1 composite descriptor */
    static const uint8_t fm1_cfg[] = {
        9, 2, 0, 0, 4, 1, 0, 0x80, 50,
        9, 4, 0, 0, 0, 1, 1, 0, 0,
        9, 4, 1, 0, 0, 1, 2, 0, 0,
        9, 4, 1, 1, 1, 1, 2, 0, 0,
        7, 0x24, 1, 1, 1, 0x01, 0x00,
        14, 0x24, 2, 1, 2, 2, 16, 2, 0x80, 0xBB, 0x00, 0x44, 0xAC, 0x00,
        9, 5, 0x84, 0x05, 196, 0, 1, 0, 0,
        7, 0x25, 1, 0x01, 0, 0, 0,
        9, 4, 1, 2, 1, 1, 2, 0, 0,
        7, 0x24, 1, 1, 1, 0x01, 0x00,
        11, 0x24, 2, 1, 2, 3, 24, 1, 0x44, 0xAC, 0x00,
        9, 5, 0x84, 0x05, 0x24, 1, 1, 0, 0,
        7, 0x25, 1, 0x00, 0, 0, 0,
        9, 4, 2, 1, 1, 1, 2, 0, 0,
        7, 0x24, 1, 2, 1, 0x01, 0x00,
        11, 0x24, 2, 1, 2, 2, 16, 1, 0x44, 0xAC, 0x00,
        9, 5, 0x04, 0x09, 180, 0, 1, 0, 0,
        9, 4, 3, 0, 2, 1, 3, 0, 0,
        7, 5, 0x01, 0x02, 64, 0, 0,
        7, 5, 0x81, 0x02, 64, 0, 0,
    };
    vuh_dev_t dev;
    assert(vuh_parse_config(fm1_cfg, (uint32_t)sizeof(fm1_cfg), &dev) == 1);
    assert(dev.uac_found && dev.uac_in_ep == 4u && dev.uac_alt == 1u);
    assert(dev.uac_channels == 2u && dev.uac_subframe == 2u && dev.uac_rate == 44100u);
}

static s1_ch_cfg_t mk_cfg(uint8_t addr, uint32_t rate, uint8_t ch, uint8_t sub) {
    s1_ch_cfg_t c;
    memset(&c, 0, sizeof(c));
    c.addr = addr;
    c.ep = 4u;
    c.interval = 1u;
    c.channels = ch;
    c.subframe = sub;
    c.rate = rate;
    c.mps = (uint16_t)(((rate + 999u) / 1000u) * ch * sub);
    c.hub_port = addr;
    return c;
}

static void test_scheduler_round_robin(void) {
    s1_sched_t s;
    s1_sched_init(&s, S1_POLL_BULK_EMU);
    assert(s.mode == S1_POLL_BULK_EMU);
    for (uint8_t i = 0; i < S1_MAX_CH; i++) {
        s1_ch_cfg_t c = mk_cfg((uint8_t)(i + 2u), 48000u, 2u, 2u);
        assert(s1_sched_add(&s, &c));
    }
    s1_ch_cfg_t extra = mk_cfg(9u, 48000u, 2u, 2u);
    assert(!s1_sched_add(&s, &extra));          /* table full */
    s1_ch_cfg_t bad = mk_cfg(9u, 48000u, 2u, 4u);
    s1_sched_t s2;
    s1_sched_init(&s2, S1_POLL_ISO);
    assert(!s1_sched_add(&s2, &bad));           /* 32-bit subframes unsupported */

    assert(s.cur == 0u);
    assert(s1_sched_next(&s) == 1u);
    assert(s1_sched_next(&s) == 2u);
    assert(s1_sched_next(&s) == 3u);
    assert(s1_sched_next(&s) == 0u);            /* wraps */

    /* Sparse 1:1 hub-port mapping & removal preserves remaining slots */
    s1_sched_t sp;
    s1_sched_init(&sp, S1_POLL_BULK_EMU);
    s1_ch_cfg_t p3 = mk_cfg(4u, 16000u, 1u, 2u); p3.hub_port = 3u;
    s1_ch_cfg_t p4 = mk_cfg(5u, 44100u, 2u, 2u); p4.hub_port = 4u;
    assert(s1_sched_pick_slot(&sp, 3u) == 2);
    assert(s1_sched_pick_slot(&sp, 4u) == 3);
    assert(s1_sched_set_slot(&sp, 2u, &p3));
    assert(s1_sched_set_slot(&sp, 3u, &p4));
    assert(sp.n == 2u && !sp.occupied[0] && !sp.occupied[1] && sp.occupied[2] && sp.occupied[3]);
    assert(s1_sched_first(&sp) == 2u);
    assert(s1_sched_next(&sp) == 3u);
    assert(s1_sched_next(&sp) == 2u);

    /* Unplug port 3 -> port 4 stays pinned in slot 3 (CH4)! */
    s1_sched_remove(&sp, 2u);
    assert(sp.n == 1u && !sp.occupied[2] && sp.occupied[3]);
    assert(s1_sched_first(&sp) == 3u && s1_sched_find_port(&sp, 4u) == 3);

    /* Plug port 1 -> lands in slot 0 (CH1), port 4 still in slot 3 (CH4) */
    s1_ch_cfg_t p1 = mk_cfg(2u, 48000u, 2u, 2u); p1.hub_port = 1u;
    assert(s1_sched_pick_slot(&sp, 1u) == 0);
    assert(s1_sched_set_slot(&sp, 0u, &p1));
    assert(sp.n == 2u && sp.occupied[0] && !sp.occupied[1] && !sp.occupied[2] && sp.occupied[3]);

    /* Mixer preserves per-channel FX & level across unplug/replug of CH3 */
    static s1_mixer_t mx;
    s1_mixer_init(&mx);
    s1_mixer_set_channel_source(&mx, 2u, true, 16000u);
    mx.ch[2].level = 140u;
    mx.ch[2].fx[S1_FX_ECHO].p[0] = 180u;
    mx.ch[2].fx[S1_FX_AFB].p[0] = 200u;
    s1_mixer_set_channel_source(&mx, 2u, false, S1_DAC_RATE); /* unplugged */
    s1_mixer_set_channel_source(&mx, 2u, true, 16000u);       /* replugged */
    assert(mx.ch[2].level == 140u && mx.ch[2].fx[S1_FX_ECHO].p[0] == 180u && mx.ch[2].fx[S1_FX_AFB].p[0] == 200u);
}

static void test_pcm_peak(void) {
    /* 16-bit stereo: L = 1000, -32768 ; R = -200, 300 */
    uint8_t p16[8] = { 0xE8, 0x03, 0x38, 0xFF, 0x00, 0x80, 0x2C, 0x01 };
    uint16_t l, r;
    uint32_t nf;
    s1_pcm_peak(p16, sizeof(p16), 2u, 2u, &l, &r, &nf);
    assert(nf == 2u && l == 32767u && r == 300u);

    /* 24-bit stereo uses top 16 bits: L = 0x123456 -> 0x1234, R = -1 -> 1 */
    uint8_t p24[6] = { 0x56, 0x34, 0x12, 0xFF, 0xFF, 0xFF };
    s1_pcm_peak(p24, sizeof(p24), 2u, 3u, &l, &r, &nf);
    assert(nf == 1u && l == 0x1234u && r == 1u);

    /* Mono duplicates L into R */
    uint8_t pm[2] = { 0x10, 0x00 };
    s1_pcm_peak(pm, sizeof(pm), 1u, 2u, &l, &r, &nf);
    assert(nf == 1u && l == 16u && r == 16u);

    /* Truncated trailing bytes ignored */
    s1_pcm_peak(p16, 5u, 2u, 2u, &l, &r, &nf);
    assert(nf == 1u);
}

static void test_bus_budget(void) {
    s1_ch_cfg_t c48 = mk_cfg(2u, 48000u, 2u, 2u);
    s1_ch_cfg_t c44 = mk_cfg(2u, 44100u, 2u, 2u);
    s1_ch_cfg_t c24 = mk_cfg(2u, 48000u, 2u, 3u);
    assert(s1_frame_bytes_per_ms(&c48) == 192u);
    assert(s1_frame_bytes_per_ms(&c44) == 180u);    /* 45 frames in the busiest ms */
    assert(s1_frame_bytes_per_ms(&c24) == 288u);

    s1_sched_t s;
    s1_sched_init(&s, S1_POLL_ISO);
    for (uint8_t i = 0; i < 4u; i++) {
        s1_ch_cfg_t c = mk_cfg((uint8_t)(i + 2u), 48000u, 2u, 2u);
        s1_sched_add(&s, &c);
    }
    /* 4 x (192 + 9) x 7/6 = 4 x 234 = 936 B of 1500 -> 62%: fits the 90% periodic limit */
    assert(s1_bus_load_pct(&s) == 62u);

    s1_sched_init(&s, S1_POLL_ISO);
    for (uint8_t i = 0; i < 4u; i++) {
        s1_ch_cfg_t c = mk_cfg((uint8_t)(i + 2u), 48000u, 2u, 3u);
        s1_sched_add(&s, &c);
    }
    /* 4 x 24-bit 48k stereo: 4 x (297 x 7/6 = 346) = 1384 -> 92%: over budget */
    assert(s1_bus_load_pct(&s) > 90u);
}

static void test_stats_and_delivery(void) {
    s1_sched_t s;
    s1_sched_init(&s, S1_POLL_BULK_EMU);
    s1_ch_cfg_t a = mk_cfg(2u, 48000u, 2u, 2u);
    s1_ch_cfg_t b = mk_cfg(3u, 48000u, 2u, 2u);
    s1_sched_add(&s, &a);
    s1_sched_add(&s, &b);
    s1_sched_reset_stats(&s, 1000u);

    uint8_t pkt[192];
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = 0x00; pkt[1] = 0x40;                  /* L = 16384 */
    /* 1 s: channel A gets every packet (1000), channel B only half (500) + 500 errors */
    for (uint32_t ms = 0; ms < 1000u; ms++) {
        s1_on_packet(&s, 0u, pkt, sizeof(pkt), 1000u + ms);
        if (ms & 1u) s1_on_packet(&s, 1u, pkt, sizeof(pkt), 1000u + ms);
        else         s1_on_error(&s, 1u, S1_ERR_DATA);
    }
    s1_on_packet(&s, 1u, pkt, 0u, 1999u);           /* zero-length packet */
    s1_on_error(&s, 1u, S1_ERR_TIMEOUT);
    s1_stats_tick(&s, 2000u);

    assert(s.st[0].pkts_per_s == 1000u && s.st[0].frames_per_s == 48000u);
    assert(s1_delivery_pct(&s, 0u) == 100u);
    assert(s.st[1].pkts_per_s == 500u && s1_delivery_pct(&s, 1u) == 50u);
    assert(s.st[1].errs == 501u && s.st[1].timeouts == 1u && s.st[1].empty == 1u);
    assert(s.txns_per_s == 2002u);
    /* Peak captured then decays by 1/8 per tick */
    assert(s.st[0].peak_l == (uint16_t)(16384u * 7u / 8u));
    assert(s.st[0].peak_r == 0u);

    /* Second window with no traffic -> rates drop to 0 */
    s1_stats_tick(&s, 3000u);
    assert(s.st[0].pkts_per_s == 0u && s1_delivery_pct(&s, 0u) == 0u);
}

static void test_text_render(void) {
    static uint16_t fb[S1_FB_W * S1_FB_H];
    memset(fb, 0, sizeof(fb));
    s1_text(fb, 0, 0, "A", 0xFFFFu, 1);
    assert(fb[1 * S1_FB_W + 0] == 0xFFFFu);       /* 'A' column 0 = 0x7E -> rows 1..6 lit */
    assert(fb[0] == 0u);
    s1_bar(fb, 0, 100, 100, 2, 16384u, 0x07E0u, 0x0001u);
    assert(fb[100 * S1_FB_W + 49] == 0x07E0u && fb[100 * S1_FB_W + 51] == 0x0001u);
    s1_fill(fb, 230, 230, 50, 50, 0x1234u);       /* clipped */
    assert(fb[239 * S1_FB_W + 239] == 0x1234u);
}

static void test_wifi_cfg_and_mdns(void) {
    uint8_t raw[S1_WIFI_CFG_HDR_BYTES];
    memset(raw, 0, sizeof(raw));
    raw[0] = 'F'; raw[1] = 'M'; raw[2] = '1'; raw[3] = 'C';
    raw[4] = 3u;
    raw[5] = 1u;
    memcpy(raw + 6u, "Studio24G", 9u);
    memcpy(raw + 6u + S1_WIFI_SSID_MAX, "secret-pass", 11u);

    s1_wifi_creds_t creds;
    assert(s1_parse_wifi_cfg(raw, sizeof(raw), &creds));
    assert(strcmp(creds.ssid, "Studio24G") == 0);
    assert(strcmp(creds.pass, "secret-pass") == 0);

    raw[5] = 0u; /* has_wifi = 0 */
    assert(!s1_parse_wifi_cfg(raw, sizeof(raw), &creds));
    raw[5] = 1u; raw[0] = 'X'; /* bad magic */
    assert(!s1_parse_wifi_cfg(raw, sizeof(raw), &creds));

    uint8_t ip4[4] = { 192u, 168u, 1u, 42u };
    uint8_t mdns[64];
    size_t n = s1_mdns_build_a_response("sum1", ip4, mdns, sizeof(mdns));
    assert(n == 12u + 5u + 6u + 1u + 14u);
    assert(mdns[2] == 0x84u && mdns[7] == 1u);
    assert(memcmp(mdns + n - 4u, ip4, 4u) == 0);

    /* Pack & parse 'FM1C' Wi-Fi config + v4 acceptance + captive DNS reply */
    uint8_t packed[S1_WIFI_CFG_HDR_BYTES];
    assert(s1_pack_wifi_cfg("MyStudio", "pass1234", packed));
    assert(s1_parse_wifi_cfg(packed, sizeof(packed), &creds));
    assert(strcmp(creds.ssid, "MyStudio") == 0 && strcmp(creds.pass, "pass1234") == 0);
    packed[4] = 4u; /* VizardFM v4 */
    assert(s1_parse_wifi_cfg(packed, sizeof(packed), &creds));

    uint8_t dns_q[32] = {
        0x12, 0x34, 0x01, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x07, 'e', 'x', 'a', 'm', 'p', 'l', 'e', 0x03, 'c', 'o', 'm', 0x00,
        0x00, 0x01, 0x00, 0x01
    };
    uint8_t dns_r[64];
    size_t dn = s1_dns_build_captive_reply(dns_q, 29u, ip4, dns_r, sizeof(dns_r));
    assert(dn == 29u + 16u);
    assert(dns_r[0] == 0x12u && dns_r[1] == 0x34u && dns_r[2] == 0x81u && dns_r[7] == 1u);
    assert(memcmp(dns_r + dn - 4u, ip4, 4u) == 0);
}

typedef struct {
    uint32_t          now;
    s1_sched_t       *sched;
    s1_diag_t        *diag;
    s1_deferred_act_t act;
    uint8_t           rescan_cnt;
    uint8_t           host_on;
    uint8_t           fake_flash[2u * S1_OTA_SECTOR_SIZE];
    uint8_t           fake_stage[4u * S1_OTA_SECTOR_SIZE];
} mock_ctx_t;

static uint32_t m_now(void *ctx) { return ((mock_ctx_t *)ctx)->now; }
static void m_set_mode(void *ctx, s1_poll_mode_t m) { ((mock_ctx_t *)ctx)->sched->mode = m; }
static void m_rescan(void *ctx) { ((mock_ctx_t *)ctx)->rescan_cnt++; }
static void m_set_host(void *ctx, uint8_t on) { ((mock_ctx_t *)ctx)->host_on = on; }
static void m_reset(void *ctx) { s1_sched_reset_stats(((mock_ctx_t *)ctx)->sched, ((mock_ctx_t *)ctx)->now); }
static int  m_flash_rd(void *ctx, uint32_t off, void *dst, uint32_t n) {
    mock_ctx_t *m = (mock_ctx_t *)ctx;
    if (off >= S1_OTA_STAGE_LO && off + n <= S1_OTA_STAGE_LO + sizeof(m->fake_stage)) {
        memcpy(dst, m->fake_stage + (off - S1_OTA_STAGE_LO), n);
        return 0;
    }
    if (off >= S1_OTA_APP_LO && off + n <= S1_OTA_APP_LO + sizeof(m->fake_flash)) {
        memcpy(dst, m->fake_flash + (off - S1_OTA_APP_LO), n);
        return 0;
    }
    memset(dst, 0xFF, n);
    return 0;
}
static int m_flash_erase4k(void *ctx, uint32_t off) {
    mock_ctx_t *m = (mock_ctx_t *)ctx;
    if (off < S1_OTA_STAGE_LO || off + S1_OTA_SECTOR_SIZE > S1_OTA_STAGE_LO + sizeof(m->fake_stage) ||
        (off & (S1_OTA_SECTOR_SIZE - 1u)) != 0u) {
        return -1;
    }
    memset(m->fake_stage + (off - S1_OTA_STAGE_LO), 0xFF, S1_OTA_SECTOR_SIZE);
    return 0;
}
static int m_flash_write(void *ctx, uint32_t off, const void *src, uint32_t n) {
    mock_ctx_t *m = (mock_ctx_t *)ctx;
    if (off < S1_OTA_STAGE_LO || off + n > S1_OTA_STAGE_LO + sizeof(m->fake_stage)) return -1;
    uint8_t *dst = m->fake_stage + (off - S1_OTA_STAGE_LO);
    const uint8_t *s = (const uint8_t *)src;
    for (uint32_t i = 0u; i < n; i++) dst[i] &= s[i]; /* NOR flash 1->0 semantics */
    return 0;
}
static void m_get_hw(void *ctx, s1_hw_info_t *out) {
    mock_ctx_t *m = (mock_ctx_t *)ctx;
    out->host_on = m->host_on;
    out->run = 1u;
    out->hub_found = 1u;
    out->hub_ports = 4u;
    out->probed = 2u;
    out->flash_ok = 1u;
    out->flash_jedec = 0x856014u;
    out->wifi_ip = 0xC0A8012Au;
    out->wifi_rssi = -48;
    out->wifi_state = "192.168.1.42";
    out->last_err = "OK";
    out->version = "0.2.0-dbg";
}
static void m_defer(void *ctx, s1_deferred_act_t act) { ((mock_ctx_t *)ctx)->act = act; }

static void test_diag_rpc_and_ota(void) {
    /* Verify IEEE 802.3 CRC32 matches Python zlib.crc32("123456789") = 0xCBF43926 */
    assert(s1_crc32((const uint8_t *)"123456789", 9u) == 0xCBF43926u);

    s1_sched_t sched;
    s1_diag_t diag;
    s1_sched_init(&sched, S1_POLL_BULK_EMU);
    s1_diag_init(&diag);

    s1_ch_cfg_t ch0 = mk_cfg(2u, 48000u, 2u, 2u);
    s1_sched_add(&sched, &ch0);
    s1_diag_record_hub(&diag, (const uint8_t *)"\x09\x29\x04\x00\x00\x32\x00", 7u);
    s1_diag_record_port(&diag, 2u, (const uint8_t *)"\x03\x01\x00\x00");
    s1_diag_record_dev(&diag, 2u, 2u, 1u, (const uint8_t *)"\x12\x01\x10\x01\x00\x00\x00\x40",
                       (const uint8_t *)"\x09\x02\x20\x00", 4u, 32u);
    s1_diag_isr_sample(&diag, 98u);
    s1_diag_isr_sample(&diag, 165u);
    assert(diag.isr_min_us == 98u && diag.isr_max_us == 165u && diag.isr_overruns == 1u);

    static uint8_t ota_sec_buf[S1_OTA_SECTOR_SIZE];
    mock_ctx_t mc;
    memset(&mc, 0, sizeof(mc));
    mc.now = 5000u;
    mc.sched = &sched;
    mc.diag = &diag;
    mc.host_on = 1u;
    memset(mc.fake_flash, 0xAA, sizeof(mc.fake_flash));
    memset(mc.fake_stage, 0x55, sizeof(mc.fake_stage));

    s1_rpc_ops_t ops = {
        .now_ms = m_now, .set_mode = m_set_mode, .rescan = m_rescan,
        .set_host = m_set_host, .reset_stats = m_reset, .start_cap = NULL,
        .flash_read = m_flash_rd, .flash_erase4k = m_flash_erase4k,
        .flash_write = m_flash_write, .get_hw = m_get_hw, .defer_act = m_defer
    };
    s1_rpc_t rpc;
    s1_rpc_init(&rpc, &sched, &diag, ota_sec_buf,
                S1_OTA_STAGE_LO, S1_OTA_STAGE_LO + sizeof(mc.fake_stage), &ops, &mc);

    uint8_t rep[S1_RPC_MAX_REPLY];
    size_t n = s1_rpc_handle(&rpc, (const uint8_t *)"0001 ping", 9u, rep, sizeof(rep));
    assert(n > 10u && strncmp((char *)rep, "0001 {\"ok\":1,", 13u) == 0);
    assert(strstr((char *)rep, "\"ip\":\"192.168.1.42\"") != NULL);

    n = s1_rpc_handle(&rpc, (const uint8_t *)"0002 mode iso", 13u, rep, sizeof(rep));
    assert(n > 0u && sched.mode == S1_POLL_ISO);

    /* Timed 2 s capture via RPC */
    n = s1_rpc_handle(&rpc, (const uint8_t *)"0003 run bulk 2 1", 17u, rep, sizeof(rep));
    assert(n > 0u && sched.mode == S1_POLL_BULK_EMU && diag.cap.state == S1_CAP_RUNNING && diag.cap.quiet == 1u);

    uint8_t pkt[192];
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = 0x00; pkt[1] = 0x20;
    for (uint32_t sec = 0; sec < 2u; sec++) {
        for (uint32_t ms = 0; ms < 1000u; ms++) {
            s1_on_packet(&sched, 0u, pkt, sizeof(pkt), mc.now + ms);
        }
        mc.now += 1000u;
        bool done = s1_cap_tick(&diag, &sched, mc.now);
        assert(done == (sec == 1u));
    }
    assert(diag.cap.state == S1_CAP_DONE && diag.cap.sum[0].avg_deliv == 100u);
    n = s1_rpc_handle(&rpc, (const uint8_t *)"0004 cap", 8u, rep, sizeof(rep));
    assert(n > 0u && strstr((char *)rep, "\"state\":2") != NULL && strstr((char *)rep, "\"avg\":100") != NULL);

    /* Diag + descriptor + logs */
    n = s1_rpc_handle(&rpc, (const uint8_t *)"0005 diag", 9u, rep, sizeof(rep));
    assert(n > 0u && strstr((char *)rep, "\"jedec\":\"856014\"") != NULL);
    n = s1_rpc_handle(&rpc, (const uint8_t *)"0006 desc 0 0", 13u, rep, sizeof(rep));
    assert(n > 0u && strstr((char *)rep, "\"hex\":\"09022000\"") != NULL);
    n = s1_rpc_handle(&rpc, (const uint8_t *)"0007 logs 0", 11u, rep, sizeof(rep));
    assert(n > 0u && strstr((char *)rep, "CAP DONE") != NULL);

    /* End-to-end flash-staged Wi-Fi OTA (2 sectors at 0x4000 and 0x5000) */
    uint8_t sec0[S1_OTA_SECTOR_SIZE], sec1[S1_OTA_SECTOR_SIZE];
    for (size_t i = 0; i < sizeof(sec0); i++) {
        sec0[i] = (uint8_t)(i * 7u + 3u);
        sec1[i] = (uint8_t)(i * 13u + 9u);
    }
    uint32_t sec0_crc = s1_crc32(sec0, sizeof(sec0));
    uint32_t sec1_crc = s1_crc32(sec1, sizeof(sec1));
    uint8_t off0_le[4] = { 0x00u, 0x40u, 0x00u, 0x00u };
    uint8_t off1_le[4] = { 0x00u, 0x50u, 0x00u, 0x00u };
    uint32_t tot_crc = s1_crc32_update(0u, off0_le, 4u);
    tot_crc = s1_crc32_update(tot_crc, sec0, sizeof(sec0));
    tot_crc = s1_crc32_update(tot_crc, off1_le, 4u);
    tot_crc = s1_crc32_update(tot_crc, sec1, sizeof(sec1));

    char cmd[96];
    snprintf(cmd, sizeof(cmd), "0010 ota_begin 2 %08x", (unsigned)tot_crc);
    n = s1_rpc_handle(&rpc, (const uint8_t *)cmd, strlen(cmd), rep, sizeof(rep));
    assert(n > 0u && strstr((char *)rep, "\"ok\":1") != NULL);

    /* Reject write below 0x4000 (protects bootloader!) */
    uint8_t ckt[S1_OTA_CHUNK_PKT];
    ckt[0] = 0x01u; ckt[1] = 'O'; ckt[2] = 'T'; ckt[3] = 'A';
    ckt[4] = 0x11u; ckt[5] = 0x00u; ckt[6] = 0u; ckt[7] = 0u;
    memset(ckt + 8, 0, 4u); /* off = 0x0000 -> forbidden! */
    uint32_t cc = s1_crc32(sec0, S1_OTA_CHUNK_SIZE);
    ckt[12] = (uint8_t)cc; ckt[13] = (uint8_t)(cc >> 8); ckt[14] = (uint8_t)(cc >> 16); ckt[15] = (uint8_t)(cc >> 24);
    memcpy(ckt + 16, sec0, S1_OTA_CHUNK_SIZE);
    n = s1_rpc_handle(&rpc, ckt, sizeof(ckt), rep, sizeof(rep));
    assert(n > 0u && strstr((char *)rep, "\"bad_off\"") != NULL);

    /* Upload slot 0 -> 0x4000, stage to mock flash + idempotent retry check */
    for (uint8_t ci = 0; ci < 4u; ci++) {
        uint16_t sq = (uint16_t)(0x20u + ci);
        ckt[4] = (uint8_t)sq; ckt[5] = (uint8_t)(sq >> 8);
        ckt[6] = 0u; ckt[7] = ci;
        memcpy(ckt + 8, off0_le, 4u);
        const uint8_t *p = sec0 + (size_t)ci * S1_OTA_CHUNK_SIZE;
        cc = s1_crc32(p, S1_OTA_CHUNK_SIZE);
        ckt[12] = (uint8_t)cc; ckt[13] = (uint8_t)(cc >> 8); ckt[14] = (uint8_t)(cc >> 16); ckt[15] = (uint8_t)(cc >> 24);
        memcpy(ckt + 16, p, S1_OTA_CHUNK_SIZE);
        n = s1_rpc_handle(&rpc, ckt, sizeof(ckt), rep, sizeof(rep));
        assert(n > 0u && strstr((char *)rep, "\"ok\":1") != NULL);
    }

    snprintf(cmd, sizeof(cmd), "0030 ota_slot_check 0 00004000 %08x", (unsigned)sec0_crc);
    n = s1_rpc_handle(&rpc, (const uint8_t *)cmd, strlen(cmd), rep, sizeof(rep));
    assert(n > 0u && strstr((char *)rep, "\"ok\":1") != NULL);
    assert(memcmp(mc.fake_stage, sec0, sizeof(sec0)) == 0);
    /* Idempotent retry of ota_slot_check after cur_slot moved/cleared */
    n = s1_rpc_handle(&rpc, (const uint8_t *)cmd, strlen(cmd), rep, sizeof(rep));
    assert(n > 0u && strstr((char *)rep, "\"ok\":1") != NULL);

    /* Upload slot 1 -> 0x5000 (overwrites ota_sec_buf safely without touching slot 0 in flash!) */
    for (uint8_t ci = 0; ci < 4u; ci++) {
        uint16_t sq = (uint16_t)(0x40u + ci);
        ckt[4] = (uint8_t)sq; ckt[5] = (uint8_t)(sq >> 8);
        ckt[6] = 1u; ckt[7] = ci;
        memcpy(ckt + 8, off1_le, 4u);
        const uint8_t *p = sec1 + (size_t)ci * S1_OTA_CHUNK_SIZE;
        cc = s1_crc32(p, S1_OTA_CHUNK_SIZE);
        ckt[12] = (uint8_t)cc; ckt[13] = (uint8_t)(cc >> 8); ckt[14] = (uint8_t)(cc >> 16); ckt[15] = (uint8_t)(cc >> 24);
        memcpy(ckt + 16, p, S1_OTA_CHUNK_SIZE);
        n = s1_rpc_handle(&rpc, ckt, sizeof(ckt), rep, sizeof(rep));
        assert(n > 0u && strstr((char *)rep, "\"ok\":1") != NULL);
    }
    snprintf(cmd, sizeof(cmd), "0045 ota_slot_check 1 00005000 %08x", (unsigned)sec1_crc);
    n = s1_rpc_handle(&rpc, (const uint8_t *)cmd, strlen(cmd), rep, sizeof(rep));
    assert(n > 0u && strstr((char *)rep, "\"ok\":1") != NULL);
    assert(memcmp(mc.fake_stage + S1_OTA_SECTOR_SIZE, sec1, sizeof(sec1)) == 0);
    assert(memcmp(mc.fake_stage, sec0, sizeof(sec0)) == 0);

    snprintf(cmd, sizeof(cmd), "0050 ota_commit %08x", (unsigned)tot_crc);
    n = s1_rpc_handle(&rpc, (const uint8_t *)cmd, strlen(cmd), rep, sizeof(rep));
    assert(n > 0u && strstr((char *)rep, "\"committing\":2") != NULL);
    assert(mc.act == S1_ACT_OTA_COMMIT);
}

static void push_const_pcm16(s1_mixer_t *m, uint8_t ch, int16_t l, int16_t r,
                             uint32_t frames, uint8_t nch) {
    uint8_t buf[256];
    uint32_t step = (uint32_t)nch * 2u;
    uint32_t max_f = (uint32_t)sizeof(buf) / step;
    while (frames > 0u) {
        uint32_t chunk = (frames > max_f) ? max_f : frames;
        for (uint32_t i = 0; i < chunk; i++) {
            buf[i * step]     = (uint8_t)(l & 0xFF);
            buf[i * step + 1] = (uint8_t)((l >> 8) & 0xFF);
            if (nch >= 2u) {
                buf[i * step + 2] = (uint8_t)(r & 0xFF);
                buf[i * step + 3] = (uint8_t)((r >> 8) & 0xFF);
            }
        }
        s1_mixer_push_pcm(m, ch, buf, chunk * step, nch, 2u);
        frames -= chunk;
    }
}

static void push_const_pcm24(s1_mixer_t *m, uint8_t ch, int16_t l, int16_t r, uint32_t frames) {
    uint8_t buf[288];
    uint32_t max_f = (uint32_t)sizeof(buf) / 6u;
    while (frames > 0u) {
        uint32_t chunk = (frames > max_f) ? max_f : frames;
        for (uint32_t i = 0; i < chunk; i++) {
            buf[i * 6u]     = 0u;
            buf[i * 6u + 1] = (uint8_t)(l & 0xFF);
            buf[i * 6u + 2] = (uint8_t)((l >> 8) & 0xFF);
            buf[i * 6u + 3] = 0u;
            buf[i * 6u + 4] = (uint8_t)(r & 0xFF);
            buf[i * 6u + 5] = (uint8_t)((r >> 8) & 0xFF);
        }
        s1_mixer_push_pcm(m, ch, buf, chunk * 6u, 2u, 3u);
        frames -= chunk;
    }
}

static void test_mixer_multirate_and_fx(void) {
    static s1_mixer_t mix;
    static int32_t out[256 * 2];
    s1_mixer_init(&mix);

    /* Multi-rate setup: CH0 = 16 kHz mono 16-bit, CH1 = 44.1 kHz stereo 16-bit, CH2 = 48 kHz stereo 24-bit */
    s1_mixer_set_channel_source(&mix, 0u, true, 16000u);
    s1_mixer_set_channel_source(&mix, 1u, true, 44100u);
    s1_mixer_set_channel_source(&mix, 2u, true, 48000u);

    /* Prime and run 200 ms of steady multi-rate streaming (1000 ms-rate pushes vs 44.1 kHz DAC halves) */
    uint32_t dac_acc = 0u;
    uint32_t f16_acc = 0u, f44_acc = 0u, f48_acc = 0u;
    for (uint32_t ms = 0; ms < 200u; ms++) {
        f16_acc += 16000u;
        uint32_t n16 = f16_acc / 1000u; f16_acc %= 1000u;
        push_const_pcm16(&mix, 0u, 2000, 2000, n16, 1u);

        f44_acc += 44100u;
        uint32_t n44 = f44_acc / 1000u; f44_acc %= 1000u;
        push_const_pcm16(&mix, 1u, 4000, -4000, n44, 2u);

        f48_acc += 48000u;
        uint32_t n48 = f48_acc / 1000u; f48_acc %= 1000u;
        push_const_pcm24(&mix, 2u, 1000, 1000, n48);

        dac_acc += 44100u;
        while (dac_acc >= 256u * 1000u) {
            dac_acc -= 256u * 1000u;
            s1_mixer_render(&mix, out, 256u);
        }
    }
    /* All three channels must be primed with zero underruns and zero overruns */
    for (uint8_t ch = 0; ch < 3u; ch++) {
        assert(mix.ch[ch].primed == 1u);
        assert(mix.ch[ch].underruns == 0u);
        assert(mix.ch[ch].overruns == 0u);
    }
    /* Expected sum at unity (level=200, master=200): L = 2000+4000+1000 = 7000, R = 2000-4000+1000 = -1000 (Q23 = *256) */
    int32_t last_l = out[255 * 2] >> 8;
    int32_t last_r = out[255 * 2 + 1] >> 8;
    assert(last_l > 6500 && last_l < 7500);
    assert(last_r < -800 && last_r > -1200);
    assert(mix.ch[0].peak_l > 1800 && mix.ch[1].peak_l > 3600 && mix.master_peak_l > 6500);

    /* Solo isolation: solo CH1 -> only CH1 (+4000, -4000) reaches master */
    mix.ch[1].solo = 1u;
    push_const_pcm16(&mix, 0u, 2000, 2000, 100u, 1u);
    push_const_pcm16(&mix, 1u, 4000, -4000, 256u, 2u);
    push_const_pcm24(&mix, 2u, 1000, 1000, 280u);
    s1_mixer_render(&mix, out, 256u);
    last_l = out[255 * 2] >> 8;
    last_r = out[255 * 2 + 1] >> 8;
    assert(last_l > 3700 && last_l < 4300);
    assert(last_r < -3700 && last_r > -4300);
    mix.ch[1].solo = 0u;

    /* Per-channel FX isolation: stackable KILL on CH1 (p[0]=255, FULL) leaves CH0+CH2 untouched */
    mix.ch[1].fx[S1_FX_KILL].p[0] = 255u;
    mix.ch[1].fx[S1_FX_KILL].p[1] = 0u; /* FULL kill */
    push_const_pcm16(&mix, 0u, 2000, 2000, 100u, 1u);
    push_const_pcm16(&mix, 1u, 4000, -4000, 256u, 2u);
    push_const_pcm24(&mix, 2u, 1000, 1000, 280u);
    s1_mixer_render(&mix, out, 256u);
    last_l = out[255 * 2] >> 8;
    last_r = out[255 * 2 + 1] >> 8;
    assert(last_l > 2700 && last_l < 3300);
    assert(last_r > 2700 && last_r < 3300);
    s1_mixer_reset_fx(&mix, 1, S1_FX_KILL);

    /* Per-channel MONO on CH1 (+4000/-4000 -> 0/0) leaves CH0+CH2 */
    mix.ch[1].fx[S1_FX_MONO].p[0] = 255u;
    push_const_pcm16(&mix, 0u, 2000, 2000, 100u, 1u);
    push_const_pcm16(&mix, 1u, 4000, -4000, 256u, 2u);
    push_const_pcm24(&mix, 2u, 1000, 1000, 280u);
    s1_mixer_render(&mix, out, 256u);
    last_l = out[255 * 2] >> 8;
    last_r = out[255 * 2 + 1] >> 8;
    assert(last_l > 2700 && last_l < 3300 && last_r > 2700 && last_r < 3300);
    s1_mixer_reset_fx(&mix, 1, S1_FX_MONO);

    /* Stackable Master FX: KILL + DRIVE both active simultaneously -> mask has both bits */
    mix.master_fx[S1_FX_KILL].p[0]  = 255u;
    mix.master_fx[S1_FX_DRIVE].p[0] = 128u;
    assert(s1_mixer_bus_fx_mask(&mix, -1) == (S1_FX_BIT(S1_FX_KILL) | S1_FX_BIT(S1_FX_DRIVE)));
    push_const_pcm16(&mix, 0u, 2000, 2000, 100u, 1u);
    push_const_pcm16(&mix, 1u, 4000, -4000, 256u, 2u);
    push_const_pcm24(&mix, 2u, 1000, 1000, 280u);
    s1_mixer_render(&mix, out, 256u);
    assert(out[255 * 2] == 0 && out[255 * 2 + 1] == 0);
    s1_mixer_reset_fx(&mix, -1, S1_FX_KILL);
    s1_mixer_reset_fx(&mix, -1, S1_FX_DRIVE);

    /* Per-channel Anti-Feedback: quiet mic bleed below gate threshold is ducked cleanly */
    s1_mixer_init(&mix);
    s1_mixer_set_channel_source(&mix, 0u, true, 44100u);
    mix.ch[0].fx[S1_FX_AFB].p[0] = 255u; /* AMT 100% */
    mix.ch[0].fx[S1_FX_AFB].p[1] = 200u; /* high gate threshold */
    mix.ch[0].fx[S1_FX_AFB].p[2] = 128u; /* +6 Hz Bode/Hilbert shift */
    mix.ch[0].fx[S1_FX_AFB].p[3] = 110u; /* HPF */
    for (int b = 0; b < 12; b++) {
        push_const_pcm16(&mix, 0u, 120, 120, 256u, 2u);
        s1_mixer_render(&mix, out, 256u);
    }
    int32_t gated_v = out[255 * 2] >> 8;
    if (gated_v < 0) gated_v = -gated_v;
    assert(gated_v < 25);

    /* BPM-synced Dub ECHO tail persists naturally after turning send back to 0 */
    s1_mixer_init(&mix);
    mix.bpm = 120u;
    s1_mixer_set_channel_source(&mix, 0u, true, 44100u);
    mix.ch[0].fx[S1_FX_ECHO].p[0] = 255u; /* SND 100% */
    mix.ch[0].fx[S1_FX_ECHO].p[1] = 128u; /* 1/8 note @ 120 BPM = 11025 frames (~43 blocks) */
    push_const_pcm16(&mix, 0u, 12000, 12000, 600u, 2u);
    s1_mixer_render(&mix, out, 256u);
    mix.ch[0].fx[S1_FX_ECHO].p[0] = 0u;
    int32_t max_tail = 0;
    for (uint32_t b = 0; b < 55u; b++) {
        push_const_pcm16(&mix, 0u, 0, 0, 256u, 2u);
        s1_mixer_render(&mix, out, 256u);
        if (b >= 38u) {
            for (uint32_t i = 0; i < 256u; i++) {
                int32_t v = out[i * 2] >> 8;
                if (v < 0) v = -v;
                if (v > max_tail) max_tail = v;
            }
        }
    }
    assert(max_tail > 2000);

    /* Soft limiter headroom: 4 channels full scale + max gain must never wrap or exceed Q23 */
    s1_mixer_init(&mix);
    mix.master_vol = 255u;
    for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
        s1_mixer_set_channel_source(&mix, ch, true, 44100u);
        mix.ch[ch].level = 255u;
        push_const_pcm16(&mix, ch, 30000, -30000, 600u, 2u);
    }
    s1_mixer_render(&mix, out, 256u);
    assert(mix.master_clip > 0u);
    assert(out[255 * 2] > 6291456 && out[255 * 2] <= 8388607);
    assert(out[255 * 2 + 1] < -6291456 && out[255 * 2 + 1] >= -8388608);

    /* Stage-0 Input Strip: L/R/L+R routing, phase invert, pre-gain (+6 dB), low-cut, and Master mono/limiter */
    s1_mixer_init(&mix);
    s1_mixer_set_channel_source(&mix, 0u, true, 44100u);
    mix.ch[0].in_cfg.in_mode = S1_IN_LEFT;
    push_const_pcm16(&mix, 0u, 2000, 0, 600u, 2u);
    s1_mixer_render(&mix, out, 256u);
    assert((out[255 * 2] >> 8) > 1500 && (out[255 * 2 + 1] >> 8) > 1500);
    mix.ch[0].in_cfg.in_mode   = S1_IN_STEREO;
    mix.ch[0].in_cfg.phase_inv = 1u;
    mix.ch[0].in_cfg.pre_db    = 6; /* ~2x */
    push_const_pcm16(&mix, 0u, 1500, 1500, 600u, 2u);
    s1_mixer_render(&mix, out, 256u);
    s1_mixer_render(&mix, out, 256u);
    assert((out[255 * 2] >> 8) < -2400 && (out[255 * 2] >> 8) > -3400);
    mix.ch[0].in_cfg.phase_inv = 0u;
    mix.ch[0].in_cfg.pre_db    = 0;
    mix.ch[0].in_cfg.low_cut   = 3u; /* 180 Hz HPF settles DC toward 0 */
    for (int b = 0; b < 8; b++) {
        push_const_pcm16(&mix, 0u, 4000, 4000, 256u, 2u);
        s1_mixer_render(&mix, out, 256u);
    }
    int32_t dc_cut = out[255 * 2] >> 8;
    if (dc_cut < 0) dc_cut = -dc_cut;
    assert(dc_cut < 300);
    s1_mixer_reset_ch_in(&mix.ch[0].in_cfg);
    mix.master_mono = 1u;
    mix.master_lim  = 128u;
    push_const_pcm16(&mix, 0u, 4000, -1000, 256u, 2u);
    s1_mixer_render(&mix, out, 256u);
    assert(out[255 * 2] == out[255 * 2 + 1]);

    /* REVERB send: stereo tail persists after turning SND back to 0 and spreads L != R */
    s1_mixer_init(&mix);
    s1_mixer_set_channel_source(&mix, 0u, true, 44100u);
    mix.ch[0].fx[S1_FX_REVERB].p[0] = 255u;
    mix.ch[0].fx[S1_FX_REVERB].p[1] = 200u; /* long decay */
    mix.ch[0].fx[S1_FX_REVERB].p[3] = 16u;  /* short pre-delay */
    for (int b = 0; b < 4; b++) {
        push_const_pcm16(&mix, 0u, (b & 1) ? 14000 : -14000, (b & 1) ? 14000 : -14000, 300u, 2u);
        s1_mixer_render(&mix, out, 256u);
    }
    mix.ch[0].fx[S1_FX_REVERB].p[0] = 0u;
    int32_t rev_tail = 0;
    int64_t rev_lr_diff = 0;
    for (int b = 0; b < 12; b++) {
        push_const_pcm16(&mix, 0u, 0, 0, 256u, 2u);
        s1_mixer_render(&mix, out, 256u);
        if (b >= 3) {
            for (uint32_t i = 0; i < 256u; i++) {
                int32_t vl = out[i * 2] >> 8;
                int32_t vr = out[i * 2 + 1] >> 8;
                int32_t al = (vl < 0) ? -vl : vl;
                int32_t df = (vl > vr) ? (vl - vr) : (vr - vl);
                if (al > rev_tail) rev_tail = al;
                rev_lr_diff += df;
            }
        }
    }
    assert(rev_tail > 500 && rev_lr_diff > 10000);

    /* COMP / PUMP: tames hot peaks and BPM sidechain pump modulates amplitude */
    s1_mixer_init(&mix);
    s1_mixer_set_channel_source(&mix, 0u, true, 44100u);
    mix.ch[0].fx[S1_FX_COMP].p[0] = 255u; /* AMT */
    mix.ch[0].fx[S1_FX_COMP].p[1] = 220u; /* low THR */
    mix.ch[0].fx[S1_FX_COMP].p[2] = 0u;   /* PMP off */
    mix.ch[0].fx[S1_FX_COMP].p[3] = 0u;   /* MUP 0% */
    for (int b = 0; b < 6; b++) {
        push_const_pcm16(&mix, 0u, 24000, 24000, 300u, 2u);
        s1_mixer_render(&mix, out, 256u);
    }
    int32_t comp_lvl = out[255 * 2] >> 8;
    assert(comp_lvl > 2000 && comp_lvl < 15000);
    mix.ch[0].fx[S1_FX_COMP].p[2] = 255u; /* PMP 100% */
    int32_t p_min = 32767, p_max = 0;
    for (int b = 0; b < 90; b++) {
        push_const_pcm16(&mix, 0u, 16000, 16000, 256u, 2u);
        s1_mixer_render(&mix, out, 256u);
        int32_t v = out[255 * 2] >> 8;
        if (v < p_min) p_min = v;
        if (v > p_max) p_max = v;
    }
    assert(p_max > p_min * 2);

    /* PHASER: stereo modulated allpass output stays bounded even at max FBK */
    s1_mixer_init(&mix);
    s1_mixer_set_channel_source(&mix, 0u, true, 44100u);
    mix.ch[0].fx[S1_FX_PHASER].p[0] = 255u;
    mix.ch[0].fx[S1_FX_PHASER].p[1] = 200u;
    mix.ch[0].fx[S1_FX_PHASER].p[2] = 255u;
    int64_t ph_diff = 0;
    for (int b = 0; b < 10; b++) {
        for (uint32_t i = 0; i < 300u; i++) {
            int16_t s = (int16_t)(((i % 32u) < 16u) ? 10000 : -10000);
            uint8_t pkt[4] = { (uint8_t)(s & 0xFF), (uint8_t)(s >> 8), (uint8_t)(s & 0xFF), (uint8_t)(s >> 8) };
            s1_mixer_push_pcm(&mix, 0u, pkt, 4u, 2u, 2u);
        }
        s1_mixer_render(&mix, out, 256u);
        for (uint32_t i = 0; i < 256u; i++) {
            assert(out[i * 2] >= -8388608 && out[i * 2] <= 8388607);
            int32_t d = (out[i * 2] >> 8) - (out[i * 2 + 1] >> 8);
            ph_diff += (d < 0) ? -d : d;
        }
    }
    assert(ph_diff > 10000);

    /* Beat STUT: captures slice then freezes & repeats even after input drops to 0; Master overrides CH */
    s1_mixer_init(&mix);
    mix.bpm = 120u;
    s1_mixer_set_channel_source(&mix, 0u, true, 44100u);
    mix.ch[0].fx[S1_FX_STUT].p[0] = 255u; /* AMT 100% */
    mix.ch[0].fx[S1_FX_STUT].p[1] = 192u; /* 1/32 note (~689 frames @ 22 kHz) */
    mix.ch[0].fx[S1_FX_STUT].p[3] = 0u;   /* DEC 0% infinite freeze */
    for (int b = 0; b < 13; b++) {
        for (uint32_t i = 0; i < 300u; i++) {
            int16_t s = (int16_t)(((i % 20u) < 10u) ? 12000 : -12000);
            uint8_t pkt[4] = { (uint8_t)(s & 0xFF), (uint8_t)(s >> 8), (uint8_t)(s & 0xFF), (uint8_t)(s >> 8) };
            s1_mixer_push_pcm(&mix, 0u, pkt, 4u, 2u, 2u);
        }
        s1_mixer_render(&mix, out, 256u);
    }
    assert(mix.stut.frozen == 1u && mix.stut.owner_bus == 0);
    int32_t stut_peak = 0;
    for (int b = 0; b < 6; b++) {
        push_const_pcm16(&mix, 0u, 0, 0, 256u, 2u);
        s1_mixer_render(&mix, out, 256u);
        for (uint32_t i = 0; i < 256u; i++) {
            int32_t a = out[i * 2] >> 8;
            if (a < 0) a = -a;
            if (a > stut_peak) stut_peak = a;
        }
    }
    assert(stut_peak > 3000);
    /* Pitch speed change (PIT=255 -> 2.0x) advances rd_q16 faster and produces bounded audio */
    mix.ch[0].fx[S1_FX_STUT].p[2] = 255u;
    uint32_t rd_before = mix.stut.rd_q16;
    push_const_pcm16(&mix, 0u, 0, 0, 256u, 2u);
    s1_mixer_render(&mix, out, 256u);
    assert(mix.stut.rd_q16 != rd_before);
    /* Master overrides CH0; resetting AMT to 0 releases stutter cleanly back to dry 0 */
    mix.master_fx[S1_FX_STUT].p[0] = 255u;
    push_const_pcm16(&mix, 0u, 0, 0, 256u, 2u);
    s1_mixer_render(&mix, out, 256u);
    assert(mix.stut.owner_bus == -1);
    s1_mixer_reset_fx(&mix, -1, S1_FX_STUT);
    s1_mixer_reset_fx(&mix, 0, S1_FX_STUT);
    push_const_pcm16(&mix, 0u, 0, 0, 256u, 2u);
    s1_mixer_render(&mix, out, 256u);
    assert(mix.stut.owner_bus == -2 && out[255 * 2] == 0);

    /* Meter decay & naming helpers */
    uint16_t before = mix.master_peak_l;
    s1_mixer_meter_tick(&mix);
    assert(mix.master_peak_l < before);
    assert(strcmp(s1_fx_name(S1_FX_ECHO), "ECHO") == 0);
    assert(strcmp(s1_fx_tag(S1_FX_ECHO), "EC") == 0);
    assert(strcmp(s1_fx_tag(S1_FX_REVERB), "RV") == 0);
    assert(strcmp(s1_fx_tag(S1_FX_COMP), "CP") == 0);
    assert(strcmp(s1_fx_tag(S1_FX_PHASER), "PH") == 0);
    assert(strcmp(s1_fx_tag(S1_FX_STUT), "ST") == 0);
    assert(strcmp(s1_fx_name(S1_FX_AFB), "ANTI-FB") == 0);
    assert(strcmp(s1_fx_tag(S1_FX_AFB), "FB") == 0);
}

static void test_mixer_fx_stress_and_headroom(void) {
    static s1_mixer_t mix;
    static int32_t out[512];

    /* 1. GATE sweep across AMT, DIV, DTY, SMH on hot 4-ch summed Master bus */
    s1_mixer_init(&mix);
    mix.master_vol  = 200u;
    mix.master_trim = 200u;
    for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
        s1_mixer_set_channel_source(&mix, ch, true, 44100u);
        mix.ch[ch].level = 255u;
        push_const_pcm16(&mix, ch, 20000, -20000, 512u, 2u);
    }
    s1_mixer_render(&mix, out, 256u); /* prime all 4 channels */

    static const uint8_t k_amt[3] = { 0u, 128u, 255u };
    static const uint8_t k_dty[5] = { 0u, 64u, 128u, 192u, 255u };
    static const uint8_t k_smh[3] = { 0u, 128u, 255u };
    for (uint8_t ai = 0; ai < 3u; ai++) {
        for (uint8_t div = 0; div < 4u; div++) {
            for (uint8_t di = 0; di < 5u; di++) {
                for (uint8_t si = 0; si < 3u; si++) {
                    mix.master_fx[S1_FX_GATE].p[0] = k_amt[ai];
                    mix.master_fx[S1_FX_GATE].p[1] = (uint8_t)(div << 6);
                    mix.master_fx[S1_FX_GATE].p[2] = k_dty[di];
                    mix.master_fx[S1_FX_GATE].p[3] = k_smh[si];
                    for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
                        push_const_pcm16(&mix, ch, 20000, -20000, 256u, 2u);
                    }
                    s1_mixer_render(&mix, out, 256u);
                    for (uint32_t i = 0; i < 256u; i++) {
                        assert(out[i * 2u] >= 0 && out[i * 2u] <= 8388607);
                        assert(out[i * 2u + 1u] <= 0 && out[i * 2u + 1u] >= -8388608);
                    }
                }
            }
        }
    }
    /* Return GATE AMT to 0 -> clean full output restored immediately */
    s1_mixer_reset_fx(&mix, -1, S1_FX_GATE);
    for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
        push_const_pcm16(&mix, ch, 20000, -20000, 256u, 2u);
    }
    s1_mixer_render(&mix, out, 256u);
    assert(out[255 * 2] > 6000000 && out[255 * 2 + 1] < -6000000);

    /* 2. Full-scale 4-ch input + master_vol=255 + master_trim=255 must never sign-wrap */
    s1_mixer_init(&mix);
    mix.master_vol  = 255u;
    mix.master_trim = 255u;
    for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
        s1_mixer_set_channel_source(&mix, ch, true, 44100u);
        mix.ch[ch].level = 255u;
        push_const_pcm16(&mix, ch, 32000, -32000, 512u, 2u);
    }
    s1_mixer_render(&mix, out, 256u);
    assert(out[255 * 2] > 6291456 && out[255 * 2] <= 8388607);
    assert(out[255 * 2 + 1] < -6291456 && out[255 * 2 + 1] >= -8388608);

    /* 3. Stack all 16 FX simultaneously at max on all channels + Master, then reset cleanly */
    for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
        for (uint8_t fx = 0; fx < S1_FX_COUNT; fx++) {
            for (uint8_t p = 0; p < S1_FX_PARAMS; p++) {
                mix.ch[ch].fx[fx].p[p] = 255u;
            }
        }
    }
    for (uint8_t fx = 0; fx < S1_FX_COUNT; fx++) {
        for (uint8_t p = 0; p < S1_FX_PARAMS; p++) {
            mix.master_fx[fx].p[p] = 255u;
        }
    }
    for (int blk = 0; blk < 4; blk++) {
        for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
            push_const_pcm16(&mix, ch, (blk & 1) ? 24000 : -24000, (blk & 1) ? -24000 : 24000, 256u, 2u);
        }
        s1_mixer_render(&mix, out, 256u);
        for (uint32_t i = 0; i < 512u; i++) {
            assert(out[i] >= -8388608 && out[i] <= 8388607);
        }
    }
    /* Reset everything back to 0% FX and verify clean signal returns without latching silent */
    for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
        for (uint8_t fx = 0; fx < S1_FX_COUNT; fx++) {
            s1_mixer_reset_fx(&mix, (int8_t)ch, fx);
        }
    }
    for (uint8_t fx = 0; fx < S1_FX_COUNT; fx++) {
        s1_mixer_reset_fx(&mix, -1, fx);
    }
    for (int blk = 0; blk < 3; blk++) {
        for (uint8_t ch = 0; ch < S1_MAX_CH; ch++) {
            push_const_pcm16(&mix, ch, 20000, -20000, 256u, 2u);
        }
        s1_mixer_render(&mix, out, 256u);
    }
    assert(out[255 * 2] > 6000000 && out[255 * 2 + 1] < -6000000);
}

/* Compare the rendered EQ labels and values against known glyphs. */
static void assert_eq_readout(const uint16_t *fb, unsigned knob, const char *label,
                              const char *value, const char *unit) {
    static uint16_t expected[S1_FB_W * S1_FB_H];
    const int x = 8 + (int)knob * 56;
    const uint16_t bg = s1_rgb(0, 0, 0);
    s1_fill(expected, x, 203, 54, 32, bg);
    const int lw = ((int)strlen(label) * 6 - 1) * 2;
    s1_text(expected, x + (54 - lw) / 2, 203, label, 0xFFFFu, 2);
    const int vw = ((int)strlen(value) * 6 - 1) * 2;
    const int uw = (int)strlen(unit) * 6 - 1;
    const int vx = x + (54 - vw - 2 - uw) / 2;
    s1_text(expected, vx, 221, value, 0xFFFFu, 2);
    s1_text(expected, vx + vw + 2, 228, unit, s1_rgb(255, 255, 255), 1);
    for (int y = 203; y < 235; y++)
        for (int px = x; px < x + 54; px++)
            assert(fb[y * S1_FB_W + px] == expected[y * S1_FB_W + px]);
}

static void test_quick_eq_shortcut(void) {
    static s1_mixer_t mix;
    static s1_sched_t sched;
    static s1_ui_t ui;
    static uint16_t fb[S1_FB_W * S1_FB_H];
    s1_sys_status_t sys = {0};
    s1_input_t in = {0};
    s1_ui_actions_t act;
    s1_leds_t leds;
    s1_mixer_init(&mix);
    s1_sched_init(&sched, S1_POLL_BULK_EMU);
    s1_ui_init(&ui);
    sys.usb_in_host = 1u;
    for (uint8_t ch = 0; ch < S1_MAX_CH; ch++)
        s1_mixer_set_channel_source(&mix, ch, true, 48000u);

#define EQ_TICK(ms) s1_ui_process_input(&ui, &in, &mix, &sched, &sys, (ms), &act)
#define EQ_CLEAR() memset(&in, 0, sizeof(in))
    assert(S1_EQ_KEY == S1_VOC_HOLD_KEY); /* contextual keyboard role */
    s1_ui_compute_leds(&ui, &mix, 0u, &leds);
    assert(leds.key[S1_EQ_KEY] == 1u);

    /* Tap F#5 directly from the default mixer. Focus changes, EQ doesn't. */
    in.keys = 1u << S1_EQ_KEY;
    EQ_TICK(10u);
    assert(ui.k_mode == S1_KMODE_EQ && s1_ui_active_scope(&ui) == -1);
    assert(mix.master_eq.low_db == 0 && mix.master_eq.mid_frq == 128u);
    EQ_CLEAR(); EQ_TICK(20u);
    s1_ui_compute_leds(&ui, &mix, 20u, &leds);
    assert(leds.key[S1_EQ_KEY] == 2u && leds.btn[S1_BTN_FX] == 1u &&
           leds.btn[S1_BTN_EDIT] == 1u && leds.btn[S1_BTN_ENV] == 1u);
    in.enc[S1_ENC_K1] = 4; in.enc[S1_ENC_K2] = -12;
    in.enc[S1_ENC_K3] = 2; in.enc[S1_ENC_K4] = 12;
    EQ_TICK(30u);
    assert(mix.master_eq.low_db == 4 && mix.master_eq.mid_db == -12 &&
           mix.master_eq.mid_frq == 160u && mix.master_eq.hi_db == 12);
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 30u);
    assert(fb[(35u + 9u) * S1_FB_W + 4u] == s1_rgb(80, 210, 255));
    assert_eq_readout(fb, 0u, "LOW", "+4", "dB");
    assert_eq_readout(fb, 1u, "MID", "-12", "dB");
    assert_eq_readout(fb, 2u, "FREQ", "1.6", "kHz");
    assert_eq_readout(fb, 3u, "HIGH", "+12", "dB");

    /* The same EQ mode follows all five scopes with tap/hold channel selection. */
    for (uint8_t ch = 0u; ch < S1_MAX_CH; ch++) {
        uint32_t now = 100u + ch * 100u;
        EQ_CLEAR(); in.keys = 1u << s1_ch_black_keys[ch]; EQ_TICK(now);
        EQ_CLEAR(); EQ_TICK(now + 10u);
        assert(ui.selected_ch == (int8_t)ch && ui.k_mode == S1_KMODE_EQ);
        in.enc[S1_ENC_K1] = (int8_t)(ch + 1u);
        in.enc[S1_ENC_K2] = -6;
        in.enc[S1_ENC_K3] = -4;
        in.enc[S1_ENC_K4] = -5;
        EQ_TICK(now + 20u);
        assert(mix.ch[ch].eq.low_db == (int8_t)(ch + 1u) && mix.ch[ch].eq.mid_db == -6 &&
               mix.ch[ch].eq.mid_frq == 64u && mix.ch[ch].eq.hi_db == -5);
        s1_ui_render(&ui, fb, &mix, &sched, &sys, now + 20u);
        assert(fb[(35u + (ch+1u)*25u + 9u)*S1_FB_W + 4u] == s1_rgb(80, 210, 255));
        assert_eq_readout(fb, 2u, "FREQ", "524", "Hz");
    }
    assert(mix.master_eq.low_db == 4 && mix.ch[0].eq.low_db == 1 &&
           mix.ch[1].eq.low_db == 2 && mix.ch[2].eq.low_db == 3 && mix.ch[3].eq.low_db == 4);

    /* Hold CH1 as a temporary scope, adjust EQ, release -> CH4 EQ. */
    EQ_CLEAR(); in.keys = 1u << s1_ch_black_keys[0]; EQ_TICK(510u);
    in.enc[S1_ENC_K1] = 2; EQ_TICK(520u);
    assert(mix.ch[0].eq.low_db == 3);
    EQ_CLEAR(); EQ_TICK(530u);
    assert(ui.selected_ch == 3 && ui.k_mode == S1_KMODE_EQ);

    /* Long hold with a knob movement cancels reset. A clean hold resets
     * only the selected bus, never another track or the Master. */
    in.keys = 1u << S1_EQ_KEY; EQ_TICK(600u);
    in.enc[S1_ENC_K4] = 2; EQ_TICK(620u);
    in.enc[S1_ENC_K4] = 0; EQ_TICK(1200u);
    assert(mix.ch[3].eq.hi_db == -3);
    EQ_CLEAR(); EQ_TICK(1210u);
    in.keys = 1u << S1_EQ_KEY; EQ_TICK(1220u);
    EQ_TICK(1220u + S1_LONG_PRESS_MS);
    assert(mix.ch[3].eq.low_db == 0 && mix.ch[3].eq.mid_db == 0 &&
           mix.ch[3].eq.mid_frq == 128u && mix.ch[3].eq.hi_db == 0 &&
           mix.ch[0].eq.low_db == 3 && mix.master_eq.low_db == 4);

    /* FX key leaves direct EQ, F#5 restores it; ENV peek temporarily levels. */
    EQ_CLEAR(); EQ_TICK(1800u);
    in.keys = 1u << s1_fx_white_keys[S1_FX_DRIVE]; EQ_TICK(1810u);
    assert(ui.k_mode == S1_KMODE_FX && ui.focused_fx == S1_FX_DRIVE);
    EQ_CLEAR(); EQ_TICK(1820u);
    in.keys = 1u << S1_EQ_KEY; EQ_TICK(1830u);
    assert(ui.k_mode == S1_KMODE_EQ);
    EQ_CLEAR(); EQ_TICK(1840u);
    in.buttons = 1u << S1_BTN_ENV; EQ_TICK(1850u);
    in.enc[S1_ENC_K1] = 1; EQ_TICK(1860u);
    assert(mix.ch[0].level == 208u && mix.ch[3].eq.low_db == 0);
    EQ_CLEAR(); EQ_TICK(1870u);
    assert(ui.k_mode == S1_KMODE_EQ);

    /* Existing BBS 2-bit mode encoding stays EDIT; no incompatible packet changes. */
    uint8_t pkt[S1_PKT_METERS_LEN];
    assert(s1_proto_pack_meters(pkt, 1u, &mix, &ui, &sys) == S1_PKT_METERS_LEN);
    assert(((pkt[19] >> 4) & 3u) == S1_KMODE_EDIT && s1_proto_verify_crc(pkt, S1_PKT_METERS_LEN));

    /* LFO consumes the same key as HOLD, returning safely to EQ on exit. */
    in.buttons = 1u << S1_BTN_LFO; EQ_TICK(1880u);
    assert(ui.k_mode == S1_KMODE_VOC);
    EQ_CLEAR(); EQ_TICK(1890u);
    in.keys = 1u << S1_EQ_KEY; EQ_TICK(1900u);
    assert(ui.k_mode == S1_KMODE_VOC && ui.voc_hold == 1u);
    EQ_CLEAR(); EQ_TICK(1910u);
    in.buttons = 1u << S1_BTN_LFO; EQ_TICK(1920u);
    assert(ui.k_mode == S1_KMODE_EQ && ui.voc_hold == 0u);
    EQ_CLEAR(); EQ_TICK(1930u);
    in.buttons = 1u << S1_BTN_HOME; EQ_TICK(1940u);
    assert(ui.k_mode == S1_KMODE_LEVELS && ui.selected_ch == -1);
#undef EQ_TICK
#undef EQ_CLEAR
}

static void test_shared_ui_palette(void) {
    s1_mixer_t mix;
    s1_sched_t sched;
    s1_ui_t ui;
    s1_sys_status_t sys = {0};
    static uint16_t fb[S1_FB_W * S1_FB_H];
    s1_mixer_init(&mix);
    s1_sched_init(&sched, S1_POLL_BULK_EMU);
    s1_ui_init(&ui);
    sys.usb_in_host = 1u;
    sys.battery_pct = 80u;
    s1_ch_cfg_t cfg = { .addr = 2u, .ep = 4u, .interval = 1u,
        .channels = 2u, .subframe = 2u, .mps = 196u, .rate = 48000u,
        .hub_port = 1u, .dev_id = 0x1001u };
    s1_sched_set_slot(&sched, 0u, &cfg);
    s1_mixer_set_channel_source(&mix, 0u, true, 48000u);

    /* Independent RGB565 checks: broad surfaces must emit true black.
     * A visually dark simulator RGB value is not adequate on the LCD. */
    assert(S1_COL_BG == s1_rgb(0, 0, 0));
    assert(S1_COL_PANEL == s1_rgb(0, 0, 0));
    assert(S1_COL_PANEL_OFF == s1_rgb(0, 0, 0));
    assert(S1_COL_PARAM_PANEL == 0x0000u);
    assert(S1_COL_HEADER == 0x0000u);
    assert(S1_COL_METER_BG == s1_rgb(16, 16, 16));
    assert(S1_COL_FX_OFF == s1_rgb(48, 48, 48));
    assert(S1_COL_FX_UNAVAILABLE == s1_rgb(8, 8, 8));
    assert(S1_COL_TEXT == 0xFFFFu);
    assert(S1_COL_BORDER == s1_rgb(36, 96, 94));
    assert(S1_COL_TEXT_DIM == s1_rgb(112, 112, 112));
    assert(S1_COL_CYAN == s1_rgb(80, 210, 255));

    ui.screen = S1_SCR_MIXER;
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 1000u);
    assert(fb[59 * S1_FB_W + 48] == 0x0000u);
    assert(fb[1 * S1_FB_W + 1] == 0x0000u);
    assert(fb[61 * S1_FB_W + 3] == 0x0000u);
    assert(fb[86 * S1_FB_W + 3] == 0x0000u);
    assert(fb[165 * S1_FB_W + 7] == 0x0000u);

    ui.screen = S1_SCR_GLO;
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 1000u);
    assert(fb[0] == S1_COL_BG);
    assert(fb[3 * S1_FB_W + 3] == S1_COL_HEADER);
    assert(fb[25 * S1_FB_W + 7] == S1_COL_BORDER);
    assert(fb[26 * S1_FB_W + 8] == S1_COL_PANEL);
    assert(fb[215 * S1_FB_W + 4] == S1_COL_PARAM_PANEL);

    ui.screen = S1_SCR_USB_TECH;
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 1000u);
    assert(fb[23 * S1_FB_W + 2] == S1_COL_BG);
    assert(fb[54 * S1_FB_W + 6] == S1_COL_BORDER);
    assert(fb[55 * S1_FB_W + 7] == S1_COL_PANEL);
    assert(fb[88 * S1_FB_W + 6] == S1_COL_BORDER_OFF);
    assert(fb[89 * S1_FB_W + 7] == S1_COL_PANEL_OFF);
    assert(fb[220 * S1_FB_W + 7] == S1_COL_PARAM_PANEL);

    ui.screen = S1_SCR_MIDI;
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 1000u);
    assert(fb[23 * S1_FB_W + 2] == S1_COL_BG);
    assert(fb[24 * S1_FB_W + 6] == S1_COL_CYAN);
    assert(fb[24 * S1_FB_W + 64] == S1_COL_BORDER_OFF);
    assert(fb[56 * S1_FB_W + 6] == S1_COL_BORDER);
    assert(fb[57 * S1_FB_W + 7] == S1_COL_PANEL);
    assert(fb[210 * S1_FB_W + 7] == S1_COL_PARAM_PANEL);
}

static void test_horizontal_home_fx_matrix(void) {
    static s1_mixer_t mix;
    static s1_sched_t sched;
    static s1_ui_t ui;
    static uint16_t fb[S1_FB_W * S1_FB_H];
    s1_sys_status_t sys = {0};
    s1_mixer_init(&mix);
    s1_sched_init(&sched, S1_POLL_BULK_EMU);
    s1_ui_init(&ui);
    sys.usb_in_host = 1u;
    for (uint8_t ch = 0u; ch < S1_MAX_CH; ch++)
        s1_mixer_set_channel_source(&mix, ch, true, 48000u);
    const uint16_t on = s1_rgb(64, 245, 104), off = s1_rgb(48, 48, 48);
    const uint16_t high = s1_rgb(255, 56, 56);
    const uint16_t unavailable = s1_rgb(8, 8, 8), bypass = s1_rgb(220, 160, 65);
    const uint16_t focus = s1_rgb(255, 184, 77);
    /* For each FX and bus, a single enable must affect exactly its cell. */
    for (uint8_t bus = 0u; bus <= S1_MAX_CH; bus++) {
        uint8_t n = bus ? S1_FX_COUNT : S1_FX_MASTER_COUNT;
        s1_fx_slot_t *arr = s1_mixer_bus_fx(&mix, (int8_t)bus - 1);
        for (uint8_t fx = 0u; fx < n; fx++) {
            arr[fx].p[0] = 1u; /* nonzero amount, however small, displays ON */
            s1_ui_render(&ui, fb, &mix, &sched, &sys, 0u);
            for (uint8_t b = 0u; b <= S1_MAX_CH; b++) {
                for (uint8_t f = 0u; f < S1_FX_COUNT; f++) {
                    int x = 4 + (int)f * 14 + (int)f / 2 + 6;
                    int y = 35 + (int)b * 25 + 19;
                    uint16_t expected = (b == 0u && f >= S1_FX_MASTER_COUNT) ? unavailable :
                                        (b == bus && f == fx) ? on : off;
                    assert(fb[y * S1_FB_W + x] == expected);
                }
            }
            arr[fx].p[0] = 0u;
        }
    }
    /* Full 16 FX on a channel, visible even under bypass. Anti-FB stays on. */
    for (uint8_t fx = 0; fx < S1_FX_COUNT; fx++) mix.ch[0].fx[fx].p[0] = 255u;
    mix.ch[0].fx_bypass = 1u;
    ui.selected_ch = 0;
    ui.k_mode = S1_KMODE_FX;
    ui.focused_fx = S1_FX_DRIVE;
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 123u);
    for (uint8_t fx = 0; fx < S1_FX_COUNT; fx++) {
        int x = 4 + (int)fx * 14 + (int)fx / 2;
        /* Non-bypassed Anti-Feedback still shows its actual maximum red;
         * other effects show amber above a black strike-through. */
        assert(fb[78 * S1_FB_W + x + 6] == (fx == S1_FX_AFB ? high : bypass));
        assert(fb[79 * S1_FB_W + x + 6] == (fx == S1_FX_AFB ? high : S1_COL_BG));
        if (fx == S1_FX_DRIVE) assert(fb[77 * S1_FB_W + x] == focus);
    }
    mix.ch[0].fx[S1_FX_DRIVE].p[0] = 0u;
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 123u);
    int drx = 4 + S1_FX_DRIVE * 14 + S1_FX_DRIVE / 2;
    assert(fb[79 * S1_FB_W + drx + 6] == off && fb[77 * S1_FB_W + drx] == focus);
    /* An unplugged or MIDI-only row cannot show stale active audio cells. */
    s1_mixer_set_channel_source(&mix, 0u, false, 0u);
    sys.midi_ports[0].connected = 1u;
    memcpy(sys.midi_ports[0].name, "KEYBOARD", 9u);
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 123u);
    for (uint8_t fx = 0; fx < S1_FX_COUNT; fx++) {
        int x = 4 + (int)fx * 14 + (int)fx / 2;
        assert(fb[79 * S1_FB_W + x + 6] == unavailable);
    }
    bool midi_label = false;
    for (int y = 62; y < 69; y++)
        for (int x = 25; x < 49; x++)
            if (fb[y * S1_FB_W + x] == s1_rgb(80, 210, 255)) midi_label = true;
    assert(midi_label);
    /* Maximum-volume pan text, clipped peak marker, all rows remain distinct. */
    mix.master_peak_l = 32767u;
    mix.master_hold_l = 32767u;
    mix.master_pan = 64;
    mix.master_vol = 255u;
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 0u);
    assert(fb[37 * S1_FB_W + 235] == s1_rgb(255, 76, 76));
    assert(fb[35 * S1_FB_W + 237] == s1_rgb(36, 96, 94));
}

/* Independent reference for the actual MIDI CC mapping and color ramp. */
static uint16_t expected_fx_cc_color(uint8_t value) {
    if (!value) return s1_rgb(48, 48, 48);
    int p = value == 127u ? 255 : (int)value * 2;
    if (p <= 128) {
        int t = p - 2;
        return s1_rgb((uint8_t)(64 + 191 * t / 126),
                      (uint8_t)(245 - 21 * t / 126),
                      (uint8_t)(104 - 56 * t / 126));
    }
    int t = p - 128;
    return s1_rgb(255, (uint8_t)(224 - 168 * t / 127),
                  (uint8_t)(48 + 8 * t / 127));
}

static void test_home_fx_amount_gradient(void) {
    static s1_mixer_t mix;
    static s1_sched_t sched;
    static s1_ui_t ui;
    static uint16_t fb[S1_FB_W * S1_FB_H];
    s1_sys_status_t sys = {0};
    s1_midi_remote_t remote;
    s1_remote_result_t result;
    s1_mixer_init(&mix);
    s1_sched_init(&sched, S1_POLL_BULK_EMU);
    s1_ui_init(&ui);
    s1_midi_remote_reset(&remote);
    sys.usb_in_host = 1u;
    for (uint8_t ch = 0u; ch < S1_MAX_CH; ch++)
        s1_mixer_set_channel_source(&mix, ch, true, 48000u);

    /* Anchor colors plus representative green-yellow and orange values. */
    assert(s1_palette_fx_amount(0) == s1_rgb(48, 48, 48));
    assert(s1_palette_fx_amount(1) == s1_rgb(64, 245, 104));
    assert(s1_palette_fx_amount(2) == s1_rgb(64, 245, 104));
    assert(s1_palette_fx_amount(60) == s1_rgb(151, 236, 79));
    assert(s1_palette_fx_amount(128) == s1_rgb(255, 224, 48));
    assert(s1_palette_fx_amount(180) == s1_rgb(255, 156, 51));
    assert(s1_palette_fx_amount(255) == s1_rgb(255, 56, 56));

    /* All 77 supported FX positions, including all five independent buses.
     * Send actual MIDI CC values to the mixer, then verify cell interiors. */
    const uint8_t samples[] = {1u, 30u, 64u, 90u, 127u, 0u};
    for (uint8_t bus = 0; bus <= S1_MAX_CH; bus++) {
        for (uint8_t fx = 0; fx < (bus ? S1_FX_COUNT : S1_FX_MASTER_COUNT); fx++) {
            int x = 4 + fx * 14 + fx / 2 + 6;
            int y = 35 + bus * 25 + 19;
            for (unsigned i = 0; i < sizeof(samples); i++) {
                uint8_t value = samples[i];
                assert(s1_midi_remote_apply(&remote, &mix,
                    s1_midi_ump_cc(0u, S1_REMOTE_DIRECT_FIRST_CH + bus,
                                  S1_REMOTE_FX_FIRST + fx, value), &result));
                s1_ui_render(&ui, fb, &mix, &sched, &sys, 0u);
                assert(fb[y * S1_FB_W + x] == expected_fx_cc_color(value));
            }
        }
    }

    /* Check every single CC value on the selected bus path (MIDI ch16).
     * Also confirm the finite RGB565 palette yields many distinct shades. */
    assert(s1_midi_remote_apply(&remote, &mix,
        s1_midi_ump_cc(0u, S1_REMOTE_MIDI_CH, S1_REMOTE_SELECT_FIRST + 1u, 127u), &result));
    int x = 4 + S1_FX_DRIVE * 14 + S1_FX_DRIVE / 2 + 6;
    uint16_t previous = 0u;
    unsigned distinct = 0;
    for (unsigned v = 0; v <= 127u; v++) {
        assert(s1_midi_remote_apply(&remote, &mix, s1_midi_ump_cc(0u,
            S1_REMOTE_MIDI_CH, S1_REMOTE_FX_FIRST + S1_FX_DRIVE, (uint8_t)v), &result));
        s1_ui_render(&ui, fb, &mix, &sched, &sys, 0u);
        uint16_t pixel = fb[79 * S1_FB_W + x];
        assert(pixel == expected_fx_cc_color((uint8_t)v));
        if (pixel != previous) distinct++;
        previous = pixel;
    }
    assert(distinct > 50u);
}

static void test_ui_controls_leds_and_screens(void) {
    static s1_mixer_t mix;
    static s1_sched_t sched;
    static s1_ui_t ui;
    static uint16_t fb[S1_FB_W * S1_FB_H];

    s1_mixer_init(&mix);
    s1_sched_init(&sched, S1_POLL_BULK_EMU);
    s1_ui_init(&ui);

    /* Attach CH1 (idx 0) and CH2 (idx 1), leave CH3 & CH4 unplugged */
    s1_ch_cfg_t c0 = mk_cfg(2u, 16000u, 1u, 2u);
    s1_ch_cfg_t c1 = mk_cfg(3u, 44100u, 2u, 2u);
    s1_sched_add(&sched, &c0);
    s1_sched_add(&sched, &c1);
    s1_mixer_set_channel_source(&mix, 0u, true, 16000u);
    s1_mixer_set_channel_source(&mix, 1u, true, 44100u);

    s1_sys_status_t sys;
    memset(&sys, 0, sizeof(sys));
    sys.usb_role     = S1_USB_ROLE_AUTO;
    sys.usb_in_host  = 1u;
    sys.hub_found    = 1u;
    sys.hub_ports    = 4u;
    sys.midi_clk_on  = 1u;
    sys.midi_out_cnt = 1u;
    sys.wifi_mode    = S1_WIFI_STA;
    sys.wifi_link    = S1_WST_CONNECTED;
    sys.wifi_ip_str  = "192.168.86.149";
    sys.battery_pct  = 82u;
    sys.version      = "0.4.0-mix";

    s1_input_t in;
    s1_ui_actions_t act;
    s1_leds_t leds;

    /* 1. Idle LEDs & Mixer-first default: plugged black keys CH1/CH2 = dim (1), unplugged = off (0),
     *    all FX start at 0% -> ALL white keys off (0), and K1-K4 boot in ENV (4-ch Mix Levels)! */
    s1_ui_compute_leds(&ui, &mix, 0u, &leds);
    assert(s1_ui_active_kmode(&ui) == S1_KMODE_LEVELS);
    assert(leds.btn[S1_BTN_ENV] == 2u && leds.btn[S1_BTN_FX] == 1u);
    assert(leds.key[s1_ch_black_keys[0]] == 1u);
    assert(leds.key[s1_ch_black_keys[1]] == 1u);
    assert(leds.key[s1_ch_black_keys[2]] == 0u);
    assert(leds.key[s1_ch_black_keys[3]] == 0u);
    assert(leds.key[s1_fx_white_keys[S1_FX_LPF]] == 0u);
    assert(leds.key[s1_fx_white_keys[S1_FX_ECHO]] == 0u);

    /* Simultaneous K1-K4 fader adjustments with velocity acceleration (while mixer screen renders cleanly) */
    memset(&in, 0, sizeof(in));
    in.enc[S1_ENC_K1] = +1; /* +8 */
    in.enc[S1_ENC_K3] = -2; /* -24 */
    in.enc[S1_ENC_K4] = +3; /* +48 */
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 50u, &act);
    assert(mix.ch[0].level == 208u && mix.ch[2].level == 176u && mix.ch[3].level == 248u);
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 50u);
    assert(fb[164 * S1_FB_W + 6] == S1_COL_TEAL); /* rendered levels panel */
    assert(fb[35 * S1_FB_W + 2] == s1_rgb(255, 184, 77)); /* selected Master */
    assert(fb[58 * S1_FB_W + 2] == s1_rgb(255, 184, 77));
    assert(fb[59 * S1_FB_W + 48] == s1_rgb(0, 0, 0)); /* row gap */
    assert(fb[60 * S1_FB_W + 2] == s1_rgb(36, 96, 94)); /* CH1 */
    assert(fb[85 * S1_FB_W + 2] == s1_rgb(36, 96, 94)); /* CH2 */
    assert(fb[110 * S1_FB_W + 2] == s1_rgb(24, 24, 24)); /* CH3 unplugged */
    assert(fb[135 * S1_FB_W + 2] == s1_rgb(24, 24, 24)); /* CH4 unplugged */
    assert(fb[164 * S1_FB_W + 6] == s1_rgb(40, 220, 175)); /* Enlarged levels panel */
    assert(fb[237 * S1_FB_W + 6] == s1_rgb(40, 220, 175));
    for (int k = 0; k < 4; k++) {
        unsigned white_label = 0u, white_value = 0u;
        int x0 = 8 + k * 56;
        for (int x = x0; x < x0 + 54; x++) {
            for (int y = 203; y < 217; y++)
                if (fb[y * S1_FB_W + x] == 0xFFFFu) white_label++;
            for (int y = 221; y < 235; y++)
                if (fb[y * S1_FB_W + x] == 0xFFFFu) white_value++;
        }
        assert(white_label > 20u && white_value > 20u);
    }
    /* The approved horizontal layout has two unframed, full-length quiet
     * meter backgrounds per row, including unplugged inputs. */
    for (int bus = 0; bus < 5; bus++) {
        int y = 35 + 25 * bus;
        for (int lr = 0; lr < 2; lr++)
            for (int x = 79; x < 236; x++)
                assert(fb[(y + 2 + lr * 7) * S1_FB_W + x] == s1_rgb(16, 16, 16));
    }
    mix.master_peak_l = 8000u;
    mix.master_hold_l = 20000u;
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 50u);
    assert(fb[37 * S1_FB_W + 79] == s1_rgb(40, 232, 120)); /* grows left-to-right */
    assert(fb[37 * S1_FB_W + 235] == s1_rgb(16, 16, 16)); /* unlit end */
    assert(fb[44 * S1_FB_W + 79] == s1_rgb(16, 16, 16)); /* independent right meter */
    int hold_x = 79 + (int)((16384u + ((20000u - 8192u) * 2u) / 3u) * 157u / 32767u) - 1;
    assert(fb[37 * S1_FB_W + hold_x] == s1_rgb(245, 250, 248));
    mix.master_peak_l = 0u;
    mix.master_hold_l = 0u;

    /* 2. Master FX workflow: press W9 (ECHO) -> auto-switches to FX mode, stays at 0% until K1 turns */
    memset(&in, 0, sizeof(in));
    in.keys = (1u << s1_fx_white_keys[S1_FX_ECHO]);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 100u, &act);
    assert(s1_ui_active_kmode(&ui) == S1_KMODE_FX);
    assert(ui.focused_fx == S1_FX_ECHO && mix.master_fx[S1_FX_ECHO].p[0] == 0u);
    s1_ui_compute_leds(&ui, &mix, 0u, &leds);
    assert(leds.btn[S1_BTN_FX] == 2u && leds.btn[S1_BTN_ENV] == 1u);
    assert(leds.key[s1_fx_white_keys[S1_FX_ECHO]] == 1u); /* selected in FX mode (0%) -> dim phase */
    assert(leds.key[s1_fx_white_keys[S1_FX_LPF]] == 0u);
    s1_ui_compute_leds(&ui, &mix, 450u, &leds);
    assert(leds.key[s1_fx_white_keys[S1_FX_ECHO]] == 0u); /* off phase of 1 <-> 0 blink */

    memset(&in, 0, sizeof(in));
    in.enc[S1_ENC_K1] = +5; /* dial up ECHO SND (accelerated: +80) */
    in.enc[S1_ENC_K3] = +2; /* tweak ECHO FBK */
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 150u, &act);
    assert(mix.master_fx[S1_FX_ECHO].p[0] == 80u);
    s1_ui_compute_leds(&ui, &mix, 0u, &leds);
    assert(leds.key[s1_fx_white_keys[S1_FX_ECHO]] == 2u); /* enabled & focused -> bright phase */
    s1_ui_compute_leds(&ui, &mix, 450u, &leds);
    assert(leds.key[s1_fx_white_keys[S1_FX_ECHO]] == 1u); /* enabled & focused -> dim pulse dip */

    /* Stack second Master FX (LPF): unfocused ECHO stays solid 2, focused LPF pulses 2 <-> 1! */
    memset(&in, 0, sizeof(in));
    in.keys = (1u << s1_fx_white_keys[S1_FX_LPF]);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 200u, &act);
    memset(&in, 0, sizeof(in));
    in.enc[S1_ENC_K1] = +4;
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 250u, &act);
    s1_ui_compute_leds(&ui, &mix, 0u, &leds);
    assert(leds.key[s1_fx_white_keys[S1_FX_ECHO]] == 2u);
    assert(leds.key[s1_fx_white_keys[S1_FX_LPF]] == 2u);
    s1_ui_compute_leds(&ui, &mix, 450u, &leds);
    assert(leds.key[s1_fx_white_keys[S1_FX_ECHO]] == 2u); /* unfocused active stays solid bright */
    assert(leds.key[s1_fx_white_keys[S1_FX_LPF]] == 1u);  /* focused active dips to dim */

    /* Long-press W9 (ECHO >= 550 ms) resets Master ECHO back to 0%, leaving Master LPF untouched */
    memset(&in, 0, sizeof(in));
    in.keys = (1u << s1_fx_white_keys[S1_FX_ECHO]);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 300u, &act);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 900u, &act);
    assert(mix.master_fx[S1_FX_ECHO].p[0] == 0u);
    assert(mix.master_fx[S1_FX_LPF].p[0] == 64u);

    /* 3. Hybrid Black Key HOLD-TO-PEEK: hold BK2 + turn SELECT (CH2 vol) + release -> snaps back to Master! */
    memset(&in, 0, sizeof(in));
    in.keys = (1u << s1_ch_black_keys[1]);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1000u, &act);
    in.enc[S1_ENC_SELECT] = -5; /* lower CH2 level via endless SELECT encoder (-80 accelerated) */
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1050u, &act);
    assert(mix.ch[1].level == 120u && s1_ui_active_scope(&ui) == 1);
    memset(&in, 0, sizeof(in)); /* release BK2 */
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1100u, &act);
    assert(s1_ui_active_scope(&ui) == -1); /* snapped back to Master! */

    /* 4. Hybrid Black Key SHORT-TAP: tap BK1 -> latches CH1, white keys show CH1 FX (all 0), EDIT adjusts Anti-FB! */
    memset(&in, 0, sizeof(in));
    in.keys = (1u << s1_ch_black_keys[0]);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1200u, &act);
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1280u, &act);
    assert(s1_ui_active_scope(&ui) == 0); /* CH1 latched! */
    s1_ui_compute_leds(&ui, &mix, 0u, &leds);
    assert(leds.key[s1_ch_black_keys[0]] == 2u);
    assert(leds.key[s1_fx_white_keys[S1_FX_LPF]] == 0u); /* Master LPF does NOT light CH1's LPF! */

    /* Anti-FB as White-Key FX (W16 G5): focus on CH1, K1 turns AMT up, LED lights, long-press resets */
    assert(S1_FX_COUNT == 16u && S1_FX_MASTER_COUNT == 13u);
    for (uint8_t fx = 0u; fx < S1_FX_COUNT; fx++) {
        assert(s1_fx_white_keys[fx] < S1_KEY_COUNT);
        if (fx > 0u) assert(s1_fx_white_keys[fx] > s1_fx_white_keys[fx - 1u]);
        for (uint8_t ch = 0u; ch < S1_MAX_CH; ch++) {
            assert(s1_fx_white_keys[fx] != s1_ch_black_keys[ch]);
        }
    }
    assert(s1_fx_white_keys[S1_FX_AFB] == 26u);
    memset(&in, 0, sizeof(in));
    in.keys = (1u << s1_fx_white_keys[S1_FX_AFB]);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1320u, &act);
    assert(s1_ui_active_kmode(&ui) == S1_KMODE_FX && ui.focused_fx == S1_FX_AFB);
    memset(&in, 0, sizeof(in));
    in.enc[S1_ENC_K1] = +10; /* enable Anti-FB on CH1 (+160 accelerated) */
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1340u, &act);
    assert(mix.ch[0].fx[S1_FX_AFB].p[0] == 160u && mix.ch[1].fx[S1_FX_AFB].p[0] == 0u);
    s1_ui_compute_leds(&ui, &mix, 0u, &leds);
    assert(leds.key[s1_fx_white_keys[S1_FX_AFB]] == 2u);
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 1340u); /* MIXER with CH1 AFB active */
    assert(fb[35 * S1_FB_W + 2] == s1_rgb(36, 96, 94));
    assert(fb[60 * S1_FB_W + 2] == s1_rgb(255, 184, 77));

    /* Long-press W16 resets CH1 Anti-FB, and Master guard blocks AFB on Master */
    memset(&in, 0, sizeof(in));
    in.keys = (1u << s1_fx_white_keys[S1_FX_AFB]);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1345u, &act);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1950u, &act);
    assert(mix.ch[0].fx[S1_FX_AFB].p[0] == 0u);
    assert((s1_mixer_bus_fx_mask(&mix, -1) & S1_FX_BIT(S1_FX_AFB)) == 0u);

    /* Re-focus ECHO on Master/CH1 for the remaining ENV/FX checks */
    memset(&in, 0, sizeof(in));
    in.keys = (1u << s1_fx_white_keys[S1_FX_ECHO]);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1960u, &act);
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1962u, &act);

    /* 4b. FX return, ENV momentary hold-to-peek, ENV tap latch/unlatch, and HOME reset */
    memset(&in, 0, sizeof(in));
    in.buttons = (1u << S1_BTN_FX);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1365u, &act);
    assert(s1_ui_active_kmode(&ui) == S1_KMODE_FX && ui.focused_fx == S1_FX_ECHO);

    /* Hold ENV + turn K2 -> momentary peek snaps back to FX on release */
    memset(&in, 0, sizeof(in));
    in.buttons = (1u << S1_BTN_ENV);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1370u, &act);
    assert(s1_ui_active_kmode(&ui) == S1_KMODE_LEVELS);
    s1_ui_compute_leds(&ui, &mix, 0u, &leds);
    assert(leds.btn[S1_BTN_ENV] == 2u && leds.btn[S1_BTN_FX] == 1u);
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 1370u); /* MIXER in LEVELS (HOLD) */
    in.enc[S1_ENC_K2] = -1;
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1375u, &act);
    assert(mix.ch[1].level == 112u);
    memset(&in, 0, sizeof(in)); /* release ENV -> snaps back to FX */
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1380u, &act);
    assert(s1_ui_active_kmode(&ui) == S1_KMODE_FX);

    /* Short-tap ENV -> latches LEVELS; FX returns to FX; short-tap ENV -> latches LEVELS -> toggles back to FX */
    memset(&in, 0, sizeof(in));
    in.buttons = (1u << S1_BTN_ENV);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1382u, &act);
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1385u, &act);
    assert(s1_ui_active_kmode(&ui) == S1_KMODE_LEVELS);

    memset(&in, 0, sizeof(in));
    in.buttons = (1u << S1_BTN_FX);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1387u, &act);
    assert(s1_ui_active_kmode(&ui) == S1_KMODE_FX && ui.focused_fx == S1_FX_ECHO);
    s1_ui_compute_leds(&ui, &mix, 0u, &leds);
    assert(leds.key[s1_fx_white_keys[S1_FX_ECHO]] == 1u);

    memset(&in, 0, sizeof(in));
    in.buttons = (1u << S1_BTN_ENV);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1390u, &act);
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1392u, &act);
    assert(s1_ui_active_kmode(&ui) == S1_KMODE_LEVELS);
    s1_ui_compute_leds(&ui, &mix, 0u, &leds);
    assert(leds.key[s1_fx_white_keys[S1_FX_ECHO]] == 0u); /* off again outside FX mode */

    /* Leaving FX mode (LEVELS) keeps active FX (e.g. CH1 LPF) solid 2u across pulse phase */
    mix.ch[0].fx[S1_FX_LPF].p[0] = 64u;
    ui.selected_ch = 0;
    ui.focused_fx  = S1_FX_LPF;
    s1_ui_compute_leds(&ui, &mix, 0u, &leds);
    assert(leds.key[s1_fx_white_keys[S1_FX_LPF]] == 2u);
    s1_ui_compute_leds(&ui, &mix, 450u, &leds);
    assert(leds.key[s1_fx_white_keys[S1_FX_LPF]] == 2u);
    mix.ch[0].fx[S1_FX_LPF].p[0] = 0u;
    ui.focused_fx = S1_FX_ECHO;

    memset(&in, 0, sizeof(in));
    in.buttons = (1u << S1_BTN_ENV);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1394u, &act);
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1396u, &act);
    assert(s1_ui_active_kmode(&ui) == S1_KMODE_FX);

    /* Pressing HOME while on Mixer resets scope to Master and K1-K4 back to LEVELS */
    memset(&in, 0, sizeof(in));
    in.buttons = (1u << S1_BTN_HOME);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1398u, &act);
    assert(s1_ui_active_scope(&ui) == -1 && s1_ui_active_kmode(&ui) == S1_KMODE_LEVELS);
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1399u, &act);

    /* 5. BPM control via PRESETS encoder (+1 single step, accelerated on fast turns) + ARP hold start/stop */
    memset(&in, 0, sizeof(in));
    in.enc[S1_ENC_PRESETS] = +4; /* fast turn -> +8 BPM */
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1400u, &act);
    assert(mix.bpm == 128u);
    assert(mix.bpm_running == 0u);
    memset(&in, 0, sizeof(in));
    in.buttons = (1u << S1_BTN_ARP);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1450u, &act);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1450u + S1_BK_HOLD_MS, &act);
    assert(mix.bpm_running == 1u && act.midi_transport == 1u); /* hold -> Start (0xFA) */
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1820u, &act); /* release ARP */
    assert(mix.bpm_running == 1u);
    memset(&in, 0, sizeof(in));
    in.buttons = (1u << S1_BTN_ARP);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1840u, &act);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1840u + S1_BK_HOLD_MS, &act);
    assert(mix.bpm_running == 0u && act.midi_transport == 2u); /* second hold -> Stop (0xFC) */
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 2210u, &act); /* release ARP */

    /* 6. Multi-page EDIT mode: Master 3 pages (KEY/EQ/DUCK), Ch 3 pages (KEY/IN/EQ) */
    memset(&in, 0, sizeof(in));
    in.buttons = (1u << S1_BTN_EDIT);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1495u, &act);
    assert(s1_ui_active_scope(&ui) == -1 && s1_ui_active_kmode(&ui) == S1_KMODE_EDIT && ui.edit_page == 0u);
    memset(&in, 0, sizeof(in));
    in.enc[S1_ENC_K1] = +2; /* D */
    in.enc[S1_ENC_K2] = +1; /* MIN */
    in.enc[S1_ENC_K3] = +8; /* LIM = 64 */
    in.enc[S1_ENC_K4] = +1; /* MONO ON */
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1496u, &act);
    assert(mix.song_root == 2u && mix.song_scale == S1_VOC_SCL_MIN &&
           mix.master_lim == 64u && mix.master_mono == 1u);
    assert(s1_mixer_eff_voc(&mix, 0u).root == 2u && s1_mixer_eff_voc(&mix, 0u).scale == S1_VOC_SCL_MIN);
    s1_ui_compute_leds(&ui, &mix, 0u, &leds);
    assert(leds.btn[S1_BTN_EDIT] == 2u);
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 1496u);
    /* Tap EDIT in Master -> Page 2/3 (EQ), then Page 3/3 (DUCK), then exit */
    memset(&in, 0, sizeof(in));
    in.buttons = (1u << S1_BTN_EDIT);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1496u, &act);
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1496u, &act);
    assert(s1_ui_active_kmode(&ui) == S1_KMODE_EDIT && ui.edit_page == 1u);
    in.enc[S1_ENC_K1] = +4; /* MST EQ LO +4 */
    in.enc[S1_ENC_K2] = -12;
    in.enc[S1_ENC_K3] = +2; /* MST EQ FQ 128+32=160 */
    in.enc[S1_ENC_K4] = +12;
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1496u, &act);
    assert(mix.master_eq.low_db == 4 && mix.master_eq.mid_frq == 160u);
    assert(mix.master_eq.mid_db == -12 && mix.master_eq.hi_db == 12);
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 1496u);
    assert_eq_readout(fb, 0u, "LOW", "+4", "dB");
    assert_eq_readout(fb, 1u, "MID", "-12", "dB");
    assert_eq_readout(fb, 2u, "FREQ", "1.6", "kHz");
    assert_eq_readout(fb, 3u, "HIGH", "+12", "dB");
    s1_ui_render(&ui, fb, &mix, &sched, &sys, ui.hud_until_ms + 1u);
    assert_eq_readout(fb, 0u, "LOW", "+4", "dB");
    assert_eq_readout(fb, 1u, "MID", "-12", "dB");
    assert_eq_readout(fb, 2u, "FREQ", "1.6", "kHz");
    assert_eq_readout(fb, 3u, "HIGH", "+12", "dB");
    /* Long-press EDIT on Page 2/3 resets Master EQ WITHOUT advancing to Page 3/3 */
    memset(&in, 0, sizeof(in));
    in.buttons = (1u << S1_BTN_EDIT);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1497u, &act);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1497u + S1_LONG_PRESS_MS, &act);
    assert(mix.master_eq.low_db == 0 && ui.edit_page == 1u && s1_ui_active_kmode(&ui) == S1_KMODE_EDIT);
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 1497u + S1_LONG_PRESS_MS);
    assert_eq_readout(fb, 0u, "LOW", "+0", "dB");
    assert_eq_readout(fb, 1u, "MID", "+0", "dB");
    assert_eq_readout(fb, 2u, "FREQ", "1.1", "kHz");
    assert_eq_readout(fb, 3u, "HIGH", "+0", "dB");
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 2060u, &act);
    assert(ui.edit_page == 1u);
    /* Tap EDIT -> Page 3/3 (DUCK) */
    in.buttons = (1u << S1_BTN_EDIT);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 2061u, &act);
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 2062u, &act);
    assert(s1_ui_active_kmode(&ui) == S1_KMODE_EDIT && ui.edit_page == 2u);
    in.enc[S1_ENC_K1] = +1; /* DUCK SRC CH1 */
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 2063u, &act);
    assert(mix.duck.src == 1u);
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 2063u);
    memset(&in, 0, sizeof(in));
    in.buttons = (1u << S1_BTN_EDIT);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 2064u, &act);
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 2065u, &act);
    assert(s1_ui_active_kmode(&ui) == S1_KMODE_LEVELS);
    s1_mixer_reset_eq(&mix.master_eq);
    s1_mixer_reset_duck(&mix.duck);
    /* Select CH1, tap EDIT -> Page 1/3 (KEY), Page 2/3 (IN), Page 3/3 (EQ), then exit */
    ui.selected_ch = 0;
    memset(&in, 0, sizeof(in));
    in.buttons = (1u << S1_BTN_EDIT);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 2066u, &act);
    assert(s1_ui_active_kmode(&ui) == S1_KMODE_EDIT && ui.edit_page == 0u);
    memset(&in, 0, sizeof(in));
    in.enc[S1_ENC_K2] = +2; /* D -> E with key_ovr=1 */
    in.enc[S1_ENC_K4] = -1; /* BAS */
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 2067u, &act);
    assert(mix.ch[0].voc.key_ovr == 1u && mix.ch[0].voc.root == 4u && mix.ch[0].voc.octave == -1);
    assert(s1_mixer_eff_voc(&mix, 1u).root == 2u); /* CH2 still follows song key */
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 2067u);
    memset(&in, 0, sizeof(in));
    in.buttons = (1u << S1_BTN_EDIT);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 2068u, &act);
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 2069u, &act);
    assert(s1_ui_active_kmode(&ui) == S1_KMODE_EDIT && ui.edit_page == 1u);
    in.enc[S1_ENC_K1] = +6; /* +6 dB */
    in.enc[S1_ENC_K2] = +1; /* L */
    in.enc[S1_ENC_K3] = +1; /* INV */
    in.enc[S1_ENC_K4] = +2; /* 120H */
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 2070u, &act);
    assert(mix.ch[0].in_cfg.pre_db == 6 && mix.ch[0].in_cfg.in_mode == S1_IN_LEFT &&
           mix.ch[0].in_cfg.phase_inv == 1u && mix.ch[0].in_cfg.low_cut == 2u);
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 2070u);
    memset(&in, 0, sizeof(in));
    in.buttons = (1u << S1_BTN_EDIT);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 2071u, &act);
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 2072u, &act);
    assert(s1_ui_active_kmode(&ui) == S1_KMODE_EDIT && ui.edit_page == 2u);
    in.enc[S1_ENC_K1] = +3; /* CH1 EQ LO +3 */
    in.enc[S1_ENC_K2] = -6;
    in.enc[S1_ENC_K3] = -4; /* 128-64=64 -> 524 Hz */
    in.enc[S1_ENC_K4] = -5; /* CH1 EQ HI -5 */
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 2073u, &act);
    assert(mix.ch[0].eq.low_db == 3 && mix.ch[0].eq.hi_db == -5);
    assert(mix.ch[0].eq.mid_db == -6 && mix.ch[0].eq.mid_frq == 64u);
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 2073u);
    assert_eq_readout(fb, 0u, "LOW", "+3", "dB");
    assert_eq_readout(fb, 1u, "MID", "-6", "dB");
    assert_eq_readout(fb, 2u, "FREQ", "524", "Hz");
    assert_eq_readout(fb, 3u, "HIGH", "-5", "dB");
    s1_ui_render(&ui, fb, &mix, &sched, &sys, ui.hud_until_ms + 1u);
    assert_eq_readout(fb, 2u, "FREQ", "524", "Hz");
    s1_mixer_reset_eq(&mix.ch[0].eq);
    /* Tap EDIT again -> exits cleanly; long-press EDIT resets current page */
    memset(&in, 0, sizeof(in));
    in.buttons = (1u << S1_BTN_EDIT);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 2074u, &act);
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 2075u, &act);
    assert(s1_ui_active_kmode(&ui) == S1_KMODE_LEVELS);
    ui.selected_ch = -1;
    memset(&in, 0, sizeof(in));
    in.buttons = (1u << S1_BTN_EDIT);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 2076u, &act);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 2076u + S1_LONG_PRESS_MS + 10u, &act);
    assert(mix.song_root == 0u && mix.song_scale == S1_VOC_SCL_MAJ &&
           mix.master_lim == 0u && mix.master_mono == 0u);
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 2650u, &act);
    for (int step = 0; step < 3; step++) {
        in.buttons = (1u << S1_BTN_EDIT);
        s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 2660u + (uint32_t)step * 4u, &act);
        in.buttons = 0u;
        s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 2662u + (uint32_t)step * 4u, &act);
    }
    assert(s1_ui_active_kmode(&ui) == S1_KMODE_LEVELS);

    /* 7. Enter GLO screen, cycle BLE MIDI & MIDI CLK, return HOME */
    memset(&in, 0, sizeof(in));
    in.buttons = (1u << S1_BTN_GLO);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1500u, &act);
    assert(ui.screen == S1_SCR_GLO && ui.glo_sel == S1_GLO_USB_ROLE);

    memset(&in, 0, sizeof(in));
    in.enc[S1_ENC_PRESETS] = +4; /* BLE MIDI row */
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1525u, &act);
    assert(ui.glo_sel == S1_GLO_BLE);

    sys.ble_enabled = 1u;
    memset(&in, 0, sizeof(in));
    in.buttons = (1u << S1_BTN_SEL);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1535u, &act);
    assert(act.set_ble_enable == 1u && act.new_ble_enable == 0u);

    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1540u, &act);

    sys.ble_enabled = 0u;
    memset(&in, 0, sizeof(in));
    in.buttons = (1u << S1_BTN_SEL);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1545u, &act);
    assert(act.set_ble_enable == 1u && act.new_ble_enable == 1u);

    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1548u, &act);

    memset(&in, 0, sizeof(in));
    in.enc[S1_ENC_PRESETS] = +2; /* MIDI CLK row */
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1550u, &act);
    assert(ui.glo_sel == S1_GLO_MIDI_CLK);

    /* SAVE button triggers manual save from any screen; LED brightens when dirty */
    assert(leds.btn[S1_BTN_SAVE] == 1u);
    ui.save_dirty = 1u;
    s1_ui_compute_leds(&ui, &mix, 0u, &leds);
    assert(leds.btn[S1_BTN_SAVE] == 2u);

    memset(&in, 0, sizeof(in));
    in.buttons = (1u << S1_BTN_SAVE);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1590u, &act);
    assert(act.trigger_save == 1u);

    memset(&in, 0, sizeof(in));
    in.buttons = (1u << S1_BTN_SEL);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1620u, &act);
    assert(act.toggle_midi_clk == 1u);

    /* Render all 3 screens + verify GLO HUD banner & Bluetooth icon states (OFF / ADV / CONNECTED) */
    sys.ble_enabled   = 1u;
    sys.ble_connected = 0u;
    sys.ble_name      = "SUM-1 A1B2";
    sys.ncm_ready     = 1u;
    s1_ui_hud(&ui, "SAVED", 1690u);
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 1700u); /* GLO with active HUD */
    assert(fb[100 * S1_FB_W + 2] == S1_COL_TEAL); /* GLO outer border */
    {
        bool found_amber_hud = false;
        for (int x = 90; x < 150 && !found_amber_hud; x++) {
            for (int y = 221; y <= 227; y++) {
                if (fb[y * S1_FB_W + x] == s1_rgb(255, 184, 77)) { found_amber_hud = true; break; }
            }
        }
        assert(found_amber_hud);
    }

    memset(&in, 0, sizeof(in));
    in.buttons = (1u << S1_BTN_HOME);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1750u, &act);
    assert(ui.screen == S1_SCR_MIXER);
    sys.ble_enabled   = 0u;
    sys.ble_connected = 0u;
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 1750u); /* MIXER: BT off + dirty dot */
    assert(fb[8 * S1_FB_W + 4] == S1_COL_WHITE); /* rendered S in SUM */
    assert(fb[6 * S1_FB_W + 35] == s1_rgb(255, 184, 77));
    assert(fb[6 * S1_FB_W + 157] == s1_rgb(80, 80, 80));

    /* Verify solo dimming, bypassed FX tag dimming, and Master/Ch hidden-state badges */
    mix.ch[0].solo = 1u;
    mix.ch[1].solo = 0u;
    mix.ch[0].fx_bypass = 1u;
    mix.ch[0].fx[S1_FX_LPF].p[0] = 128u;
    mix.ch[0].eq.low_db = 3;
    mix.ch[0].in_cfg.low_cut = 1u;
    mix.master_mono = 1u;
    mix.master_lim = 64u;
    mix.master_eq.hi_db = 2;
    ui.selected_ch = 0;
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 1755u);
    assert(fb[85 * S1_FB_W + 2] == s1_rgb(24, 24, 24)); /* CH2 dimmed border */
    assert(fb[78 * S1_FB_W + 10] == s1_rgb(220, 160, 65)); /* bypassed LP amber */
    assert(fb[79 * S1_FB_W + 10] == 0x0000u); /* bypass strike-through */
    assert(fb[79 * S1_FB_W + 24] == s1_rgb(48, 48, 48)); /* disabled HP dark */
    mix.ch[0].fx_bypass = 0u;
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 1755u);
    assert(fb[79 * S1_FB_W + 10] == s1_rgb(255, 224, 48)); /* amount 128 = yellow */
    bool found_mono_badge = false;
    for (int y = 44; y < 51; y++)
        for (int x = 25; x < 78; x++)
            if (fb[y * S1_FB_W + x] == s1_rgb(80, 210, 255)) found_mono_badge = true;
    assert(found_mono_badge); /* Master status area retains mono indication */
    mix.ch[0].solo = 0u;
    mix.ch[0].fx_bypass = 0u;
    mix.ch[0].fx[S1_FX_LPF].p[0] = 0u;
    mix.ch[0].eq.low_db = 0;
    mix.ch[0].in_cfg.low_cut = 0u;
    mix.master_mono = 0u;
    mix.master_lim = 0u;
    mix.master_eq.hi_db = 0;
    ui.selected_ch = -1;

    sys.ble_enabled   = 1u;
    sys.ble_connected = 0u;
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 1760u); /* MIXER: BT advertising */
    assert(fb[6 * S1_FB_W + 157] == s1_rgb(82, 150, 255));
    sys.ble_connected = 1u;
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 1770u); /* MIXER: BT connected */
    assert(fb[6 * S1_FB_W + 157] == s1_rgb(64, 225, 255));

    /* OCT- = FX Bypass (dim when active, bright when bypassed), OCT+ = Master Fade (stays on Mixer) */
    s1_ui_compute_leds(&ui, &mix, 1775u, &leds);
    assert(leds.btn[S1_BTN_OCT_M] == 1u && leds.btn[S1_BTN_OCT_P] == 1u);
    memset(&in, 0, sizeof(in));
    in.buttons = (1u << S1_BTN_OCT_P);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1780u, &act);
    assert(ui.screen == S1_SCR_MIXER && mix.master_fade_out == 1u);
    s1_ui_compute_leds(&ui, &mix, 1780u, &leds);
    assert(leds.btn[S1_BTN_OCT_P] == 2u);
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1782u, &act);
    in.buttons = (1u << S1_BTN_OCT_P);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1784u, &act);
    assert(mix.master_fade_out == 0u);

    /* GLO cycles: MIXER -> GLO -> USB_TECH -> MIXER; HOME exits from USB_TECH directly */
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1785u, &act);
    in.buttons = (1u << S1_BTN_GLO);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1790u, &act);
    assert(ui.screen == S1_SCR_GLO);
    s1_ui_compute_leds(&ui, &mix, 1790u, &leds);
    assert(leds.btn[S1_BTN_GLO] == 2u && leds.btn[S1_BTN_OCT_M] == 1u && leds.btn[S1_BTN_OCT_P] == 1u);

    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1795u, &act);
    in.buttons = (1u << S1_BTN_GLO);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1800u, &act);
    assert(ui.screen == S1_SCR_USB_TECH);
    s1_ui_compute_leds(&ui, &mix, 0u, &leds);
    assert(leds.btn[S1_BTN_GLO] == 2u);
    s1_ui_compute_leds(&ui, &mix, 400u, &leds);
    assert(leds.btn[S1_BTN_GLO] == 1u);
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 1800u); /* USB TECH */
    assert(fb[8 * S1_FB_W + 4] == S1_COL_WHITE); /* rendered S in SUM */

    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1805u, &act);
    in.buttons = (1u << S1_BTN_GLO);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1810u, &act);
    assert(ui.screen == S1_SCR_MIXER);

    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1815u, &act);
    in.buttons = (1u << S1_BTN_GLO);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1820u, &act);
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1825u, &act);
    in.buttons = (1u << S1_BTN_GLO);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1830u, &act);
    assert(ui.screen == S1_SCR_USB_TECH);
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1835u, &act);
    in.buttons = (1u << S1_BTN_HOME);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1840u, &act);
    assert(ui.screen == S1_SCR_MIXER);
}

typedef struct {
    uint8_t  mem[4u * S1_STORE_SECTOR_SIZE];
    uint32_t erase_calls;
    uint32_t write_calls;
    uint32_t before_erase_calls;
    uint32_t lock_depth;
} mock_flash_t;

static int mock_fl_map(uint32_t off, uint32_t len, uint32_t *idx_out) {
    if (off >= S1_STORE_SEC0 && (off - S1_STORE_SEC0) + len <= S1_STORE_SECTOR_SIZE) {
        *idx_out = off - S1_STORE_SEC0;
        return 0;
    }
    if (off >= S1_STORE_SEC1 && (off - S1_STORE_SEC1) + len <= S1_STORE_SECTOR_SIZE) {
        *idx_out = S1_STORE_SECTOR_SIZE + (off - S1_STORE_SEC1);
        return 0;
    }
    if (off >= S1_MIDI_STORE_SEC0 && (off - S1_MIDI_STORE_SEC0) + len <= S1_STORE_SECTOR_SIZE) {
        *idx_out = 2u * S1_STORE_SECTOR_SIZE + (off - S1_MIDI_STORE_SEC0);
        return 0;
    }
    if (off >= S1_MIDI_STORE_SEC1 && (off - S1_MIDI_STORE_SEC1) + len <= S1_STORE_SECTOR_SIZE) {
        *idx_out = 3u * S1_STORE_SECTOR_SIZE + (off - S1_MIDI_STORE_SEC1);
        return 0;
    }
    return -1;
}

static int mock_fl_read(uint32_t off, uint8_t *dst, uint32_t len, void *ctx) {
    mock_flash_t *mf = (mock_flash_t *)ctx;
    uint32_t idx = 0u;
    if (mock_fl_map(off, len, &idx) != 0) return -1;
    memcpy(dst, &mf->mem[idx], len);
    return 0;
}

static int mock_fl_erase4k(uint32_t off, void *ctx) {
    mock_flash_t *mf = (mock_flash_t *)ctx;
    uint32_t idx = 0u;
    if (mock_fl_map(off, S1_STORE_SECTOR_SIZE, &idx) != 0) return -1;
    if ((idx % S1_STORE_SECTOR_SIZE) != 0u) return -1;
    assert(mf->lock_depth == 1u);
    memset(&mf->mem[idx], 0xFF, S1_STORE_SECTOR_SIZE);
    mf->erase_calls++;
    return 0;
}

static int mock_fl_write(uint32_t off, const uint8_t *src, uint32_t len, void *ctx) {
    mock_flash_t *mf = (mock_flash_t *)ctx;
    uint32_t idx = 0u;
    if (mock_fl_map(off, len, &idx) != 0) return -1;
    assert(mf->lock_depth == 1u);
    for (uint32_t i = 0; i < len; i++) {
        /* Genuine NOR flash can only clear 1 -> 0 bits without an erase */
        mf->mem[idx + i] &= src[i];
    }
    mf->write_calls++;
    return 0;
}

static void mock_fl_before_write(void *ctx) {
    mock_flash_t *mf = (mock_flash_t *)ctx;
    assert(mf->lock_depth == 0u);
    mf->lock_depth++;
}

static void mock_fl_after_write(void *ctx) {
    mock_flash_t *mf = (mock_flash_t *)ctx;
    assert(mf->lock_depth == 1u);
    mf->lock_depth--;
}

static void mock_fl_before_erase(void *ctx) {
    mock_flash_t *mf = (mock_flash_t *)ctx;
    mf->before_erase_calls++;
}

static void test_store_persistence_and_usb_profiles(void) {
    mock_flash_t mf;
    memset(mf.mem, 0xFF, sizeof(mf.mem));
    mf.erase_calls = mf.write_calls = mf.before_erase_calls = mf.lock_depth = 0u;

    s1_store_io_t io = {
        .read         = mock_fl_read,
        .erase4k      = mock_fl_erase4k,
        .write        = mock_fl_write,
        .before_write = mock_fl_before_write,
        .after_write  = mock_fl_after_write,
        .before_erase = mock_fl_before_erase,
        .ctx          = &mf,
    };

    /* 1. Fingerprints & tie-breaker */
    const uint8_t ser1[] = "SN-ALPHA";
    const uint8_t ser2[] = "SN-BETA";
    const uint8_t prod[] = "FM-1 Synth";
    uint64_t id_a = s1_usb_dev_fingerprint(0x1234u, 0x5678u, 0x0100u, 44100u, 2u, 2u, prod, 10u, ser1, 8u);
    uint64_t id_b = s1_usb_dev_fingerprint(0x1234u, 0x5678u, 0x0100u, 44100u, 2u, 2u, prod, 10u, ser2, 7u);
    uint64_t id_c = s1_usb_dev_fingerprint(0x046Du, 0x0825u, 0x0012u, 16000u, 1u, 2u, NULL, 0u, NULL, 0u);
    assert(id_a != 0ULL && id_b != 0ULL && id_c != 0ULL);
    assert(id_a != id_b && id_a != id_c);
    uint64_t id_dup1 = s1_usb_dev_port_tiebreak(id_c, 1u);
    uint64_t id_dup2 = s1_usb_dev_port_tiebreak(id_c, 2u);
    assert(id_dup1 != id_c && id_dup2 != id_c && id_dup1 != id_dup2);

    /* 2. Fresh flash returns false */
    s1_store_t st;
    s1_mixer_t mix;
    s1_sched_t sched;
    s1_store_init(&st, &io);
    s1_mixer_init(&mix);
    s1_sched_init(&sched, S1_POLL_BULK_EMU);
    assert(!s1_store_load(&st));

    /* 2b. RAM-captured hot-unplug profile restores even before first flash save */
    mix.ch[0].level = 142u;
    s1_store_capture_channel(&st, &mix, 0u, id_c);
    assert(s1_store_apply_channel(&st, &mix, 3u, id_c));
    assert(mix.ch[3].level == 142u);
    s1_store_init(&st, &io);
    s1_mixer_init(&mix);

    /* 3. Edit Master + 2 USB devices, save to slot 0 of SEC0 (no erase needed on erased flash) */
    s1_ch_cfg_t c1 = { .addr = 2u, .ep = 1u, .interval = 1u, .channels = 2u, .subframe = 2u, .mps = 192u, .rate = 44100u, .hub_port = 1u, .dev_id = id_a };
    s1_ch_cfg_t c2 = { .addr = 3u, .ep = 2u, .interval = 1u, .channels = 1u, .subframe = 2u, .mps = 64u,  .rate = 16000u, .hub_port = 2u, .dev_id = id_b };
    assert(s1_sched_set_slot(&sched, 0u, &c1));
    assert(s1_sched_set_slot(&sched, 1u, &c2));
    s1_mixer_set_channel_source(&mix, 0u, true, 44100u);
    s1_mixer_set_channel_source(&mix, 1u, true, 16000u);

    mix.bpm = 144u;
    mix.bpm_running = 1u; /* transport state should NOT auto-run on next boot */
    mix.dac_enabled = 0u; /* GLO setting should NOT persist */
    mix.master_trim = 175u;
    mix.master_mute = 1u;
    mix.master_pan  = -24;
    mix.master_fx[S1_FX_ECHO].p[0] = 90u;
    mix.master_fx[S1_FX_ECHO].p[2] = 150u;

    mix.ch[0].level = 123u;
    mix.ch[0].pan   = 32;
    mix.ch[0].fx[S1_FX_AFB].p[0] = 75u;
    mix.ch[0].fx[S1_FX_LPF].p[0] = 160u;
    mix.ch[1].level = 88u;
    mix.ch[1].solo  = 1u;

    s1_store_capture_all(&st, &mix, &sched);
    assert(s1_store_save(&st) == 0);
    assert(mf.lock_depth == 0u);
    assert(mf.erase_calls == 0u);
    assert(st.active_sec == 0u && st.active_slot == 0u && st.blob.seq == 1u);

    /* 4. Reboot cleanly, verify Master restored, non-GLO invariant, and port-independent USB match */
    s1_store_t st2;
    s1_mixer_t mix2;
    s1_store_init(&st2, &io);
    s1_mixer_init(&mix2);
    assert(s1_store_load(&st2));
    s1_store_apply_master(&st2, &mix2);
    assert(mix2.bpm == 144u);
    assert(mix2.master_trim == 175u);
    assert(mix2.master_mute == 1u);
    assert(mix2.master_pan == -24);
    assert(mix2.master_fx[S1_FX_ECHO].p[0] == 90u && mix2.master_fx[S1_FX_ECHO].p[2] == 150u);
    assert(mix2.dac_enabled == 1u); /* GLO default preserved */
    assert(mix2.bpm_running == 0u); /* Transport stopped at boot */

    /* Attach device A on a DIFFERENT slot (CH3) -> profile follows device ID */
    assert(s1_store_apply_channel(&st2, &mix2, 2u, id_a));
    assert(mix2.ch[2].level == 123u && mix2.ch[2].pan == 32);
    assert(mix2.ch[2].fx[S1_FX_AFB].p[0] == 75u && mix2.ch[2].fx[S1_FX_LPF].p[0] == 160u);

    /* Attach unknown device C on CH3 -> cleanly resets to defaults */
    assert(!s1_store_apply_channel(&st2, &mix2, 2u, id_c));
    assert(mix2.ch[2].level == 200u && mix2.ch[2].pan == 0 && mix2.ch[2].fx[S1_FX_AFB].p[0] == 0u && mix2.ch[2].fx[S1_FX_LPF].p[0] == 0u);

    /* 5. Append slot 1 in SEC0, slots 0..1 in SEC1 (already 0xFF), then roll over to SEC0 with 1 erase */
    mix2.bpm = 102u;
    s1_store_capture_all(&st2, &mix2, NULL);
    assert(s1_store_save(&st2) == 0);
    assert(mf.erase_calls == 0u);
    assert(st2.active_sec == 0u && st2.active_slot == 1u && st2.blob.seq == 2u);

    for (uint32_t k = 3u; k <= 4u; k++) {
        mix2.bpm = (uint16_t)(100u + k);
        s1_store_capture_all(&st2, &mix2, NULL);
        assert(s1_store_save(&st2) == 0);
        assert(mf.erase_calls == 0u);
        assert(st2.active_sec == 1u && st2.active_slot == k - 3u && st2.blob.seq == k);
    }
    mix2.bpm = 105u;
    s1_store_capture_all(&st2, &mix2, NULL);
    assert(s1_store_save(&st2) == 0);
    assert(mf.erase_calls == 1u && mf.before_erase_calls == 1u);
    assert(st2.active_sec == 0u && st2.active_slot == 0u && st2.blob.seq == 5u);

    /* 6. Power-loss corruption of newest slot (SEC0 slot 0) falls back to seq=4 in SEC1 slot 1 */
    mf.mem[16u] ^= 0x5Au;
    s1_store_t st3;
    s1_store_init(&st3, &io);
    assert(s1_store_load(&st3));
    assert(st3.blob.seq == 4u && st3.active_sec == 1u && st3.active_slot == 1u);
    assert(st3.blob.bpm == 104u);

    /* 7. 16-profile LRU eviction */
    for (uint32_t i = 0u; i < 17u; i++) {
        mix2.ch[0].level = (uint8_t)(50u + i);
        s1_store_capture_channel(&st3, &mix2, 0u, 0xAAA000ULL + i);
    }
    assert(!s1_store_apply_channel(&st3, &mix2, 1u, 0xAAA000ULL));      /* oldest evicted */
    assert(s1_store_apply_channel(&st3, &mix2, 1u, 0xAAA010ULL));       /* newest present */
    assert(mix2.ch[1].level == 66u);

    /* 8. Dirty tracking for manual SAVE LED indicator */
    s1_sched_init(&sched, S1_POLL_BULK_EMU);
    s1_store_mark_clean(&st3, &mix2, &sched);
    assert(!s1_store_poll_dirty(&st3, &mix2, &sched));
    assert(st3.dirty == 0u);
    mix2.bpm = 132u;
    assert(s1_store_poll_dirty(&st3, &mix2, &sched));
    assert(st3.dirty == 1u);
    s1_store_mark_clean(&st3, &mix2, &sched);
    assert(!s1_store_poll_dirty(&st3, &mix2, &sched));
    assert(st3.dirty == 0u);

    /* 9. Change-checked capture & clearing old slot when moving USB device between channels */
    s1_mixer_init(&mix2);
    s1_store_init(&st3, &io);
    assert(s1_store_load(&st3));
    assert(s1_store_apply_channel(&st3, &mix2, 0u, id_a));
    /* Unchanged saved device -> no spurious capture/dirty */
    assert(!s1_store_capture_if_changed(&st3, &mix2, 0u, id_a));
    /* Untouched unknown device -> no spurious capture/dirty */
    assert(!s1_store_capture_if_changed(&st3, &mix2, 2u, id_c));
    /* Edited unknown device on CH1 -> captures on unplug, reset clears CH1, CH4 restores it */
    mix2.ch[0].fx[S1_FX_GATE].p[0] = 180u;
    mix2.ch[0].level = 110u;
    assert(s1_store_capture_if_changed(&st3, &mix2, 0u, id_c));
    s1_mixer_reset_channel(&mix2, 0u);
    assert(mix2.ch[0].level == 200u && mix2.ch[0].fx[S1_FX_GATE].p[0] == 0u);
    assert(s1_store_apply_channel(&st3, &mix2, 3u, id_c));
    assert(mix2.ch[3].level == 110u && mix2.ch[3].fx[S1_FX_GATE].p[0] == 180u);

    /* 10. Per-USB-device vocoder, input strip, song key, Master lim/mono, & new FX v3 persistence */
    mix2.song_root   = 7u; /* G */
    mix2.song_scale  = S1_VOC_SCL_DOR;
    mix2.master_lim  = 110u;
    mix2.master_mono = 1u;
    mix2.master_fx[S1_FX_REVERB].p[0] = 140u;
    mix2.master_fx[S1_FX_COMP].p[0]   = 96u;
    mix2.master_fx[S1_FX_PHASER].p[0] = 88u;
    mix2.master_fx[S1_FX_STUT].p[0]   = 64u;
    mix2.ch[3].in_cfg.pre_db    = 9;
    mix2.ch[3].in_cfg.in_mode   = S1_IN_RIGHT;
    mix2.ch[3].in_cfg.phase_inv = 1u;
    mix2.ch[3].in_cfg.low_cut   = 3u;
    mix2.ch[3].voc.mix     = 176u;
    mix2.ch[3].voc.carrier = S1_VOC_CAR_SUP;
    mix2.ch[3].voc.root    = 5u;
    mix2.ch[3].voc.scale   = S1_VOC_SCL_BLU;
    mix2.ch[3].voc.chord   = S1_VOC_CHD_7TH;
    mix2.ch[3].voc.octave  = -1;
    mix2.ch[3].voc.formant = -2;
    mix2.ch[3].voc.release = 192u;
    mix2.ch[3].voc.key_ovr = 1u;
    assert(s1_store_capture_if_changed(&st3, &mix2, 3u, id_c));
    s1_store_capture_all(&st3, &mix2, NULL);
    assert(s1_store_save(&st3) == 0);

    s1_store_t st4;
    s1_store_init(&st4, &io);
    assert(s1_store_load(&st4));
    s1_store_apply_master(&st4, &mix2);
    assert(mix2.song_root == 7u && mix2.song_scale == S1_VOC_SCL_DOR &&
           mix2.master_lim == 110u && mix2.master_mono == 1u);
    assert(mix2.master_fx[S1_FX_REVERB].p[0] == 140u && mix2.master_fx[S1_FX_COMP].p[0] == 96u &&
           mix2.master_fx[S1_FX_PHASER].p[0] == 88u && mix2.master_fx[S1_FX_STUT].p[0] == 64u);
    assert(s1_store_apply_channel(&st4, &mix2, 1u, id_c));
    assert(mix2.ch[1].in_cfg.pre_db == 9 && mix2.ch[1].in_cfg.in_mode == S1_IN_RIGHT &&
           mix2.ch[1].in_cfg.phase_inv == 1u && mix2.ch[1].in_cfg.low_cut == 3u);
    assert(mix2.ch[1].voc.mix == 176u && mix2.ch[1].voc.carrier == S1_VOC_CAR_SUP &&
           mix2.ch[1].voc.root == 5u && mix2.ch[1].voc.scale == S1_VOC_SCL_BLU &&
           mix2.ch[1].voc.chord == S1_VOC_CHD_7TH && mix2.ch[1].voc.octave == -1 &&
           mix2.ch[1].voc.formant == -2 && mix2.ch[1].voc.release == 192u &&
           mix2.ch[1].voc.key_ovr == 1u);

    /* Dirty-flag tracking detects edits to new v3 Song Key & Input Strip fields and BLE enable */
    s1_store_mark_clean(&st4, &mix2, &sched);
    assert(!s1_store_poll_dirty(&st4, &mix2, &sched));
    assert(st4.ble_enabled == 1u);
    st4.ble_enabled = 0u;
    assert(s1_store_poll_dirty(&st4, &mix2, &sched));
    s1_store_capture_all(&st4, &mix2, &sched);
    assert(s1_store_save(&st4) == 0);
    s1_store_t st_ble;
    s1_store_init(&st_ble, &io);
    assert(s1_store_load(&st_ble));
    assert(st_ble.ble_enabled == 0u);
    st_ble.ble_enabled = 1u;
    s1_store_capture_all(&st_ble, &mix2, &sched);
    assert(s1_store_save(&st_ble) == 0);
    s1_store_init(&st4, &io);
    assert(s1_store_load(&st4));
    assert(st4.ble_enabled == 1u);
    s1_store_mark_clean(&st4, &mix2, &sched);
    assert(!s1_store_poll_dirty(&st4, &mix2, &sched));
    mix2.song_root = 11u;
    assert(s1_store_poll_dirty(&st4, &mix2, &sched));
    s1_store_mark_clean(&st4, &mix2, &sched);
    assert(!s1_store_poll_dirty(&st4, &mix2, &sched));

    /* Simulate pre-vocoder flash record with chord_flags == 0 -> defaults restored cleanly */
    memset(st4.blob.voc_profiles, 0, sizeof(st4.blob.voc_profiles));
    assert(s1_store_apply_channel(&st4, &mix2, 1u, id_c));
    assert(mix2.ch[1].voc.mix == 255u && mix2.ch[1].voc.carrier == S1_VOC_CAR_SAW &&
           mix2.ch[1].voc.scale == S1_VOC_SCL_MAJ && mix2.ch[1].voc.chord == S1_VOC_CHD_OFF &&
           mix2.ch[1].voc.octave == 0);

    /* 11. Automatic v1 (1024 B) -> v2 (2048 B) migration on load + safe rollover save */
    {
        typedef struct {
            uint64_t dev_id;
            uint32_t seq;
            uint8_t  level;
            int8_t   pan;
            uint8_t  mute;
            uint8_t  solo;
            uint8_t  afb[S1_FX_PARAMS];
            uint8_t  fx[9][S1_FX_PARAMS];
        } test_v1_prof_t;
        typedef struct {
            uint32_t       magic;
            uint16_t       version;
            uint16_t       size;
            uint32_t       seq;
            uint16_t       bpm;
            uint8_t        master_vol;
            uint8_t        master_trim;
            uint8_t        master_mute;
            int8_t         master_pan;
            uint8_t        reserved0[2];
            uint8_t        master_fx[9][S1_FX_PARAMS];
            test_v1_prof_t profiles[S1_STORE_MAX_PROFILES];
            s1_store_voc_t voc_profiles[S1_STORE_MAX_PROFILES];
            uint8_t        reserved1[4];
            uint32_t       crc32;
        } test_v1_blob_t;

        mock_flash_t mf_v1;
        memset(mf_v1.mem, 0xFF, sizeof(mf_v1.mem));
        mf_v1.erase_calls = mf_v1.write_calls = mf_v1.before_erase_calls = mf_v1.lock_depth = 0u;
        s1_store_io_t io_v1 = io;
        io_v1.ctx = &mf_v1;

        test_v1_blob_t b_old, b_new;
        memset(&b_old, 0, sizeof(b_old));
        b_old.magic   = S1_STORE_MAGIC;
        b_old.version = S1_STORE_VERSION_V1;
        b_old.size    = S1_STORE_SLOT_SIZE_V1;
        b_old.seq     = 3u;
        b_old.bpm     = 112u;
        {
            const uint8_t *p = (const uint8_t *)&b_old;
            uint32_t crc = 0xFFFFFFFFu;
            for (size_t i = 0; i < offsetof(test_v1_blob_t, crc32); i++) {
                crc ^= p[i];
                for (uint8_t b = 0; b < 8u; b++) crc = (crc >> 1) ^ (0xEDB88320u & -(crc & 1u));
            }
            b_old.crc32 = ~crc;
        }

        memset(&b_new, 0, sizeof(b_new));
        b_new.magic   = S1_STORE_MAGIC;
        b_new.version = S1_STORE_VERSION_V1;
        b_new.size    = S1_STORE_SLOT_SIZE_V1;
        b_new.seq     = 7u;
        b_new.bpm     = 136u;
        b_new.master_vol  = 210u;
        b_new.master_trim = 190u;
        b_new.master_fx[S1_FX_ECHO][0] = 88u;
        b_new.profiles[0].dev_id = id_a;
        b_new.profiles[0].seq    = 4u;
        b_new.profiles[0].level  = 164u;
        b_new.profiles[0].pan    = -16;
        b_new.profiles[0].afb[0] = 66u;
        b_new.profiles[0].fx[S1_FX_LPF][0] = 132u;
        b_new.voc_profiles[0].mix         = 200u;
        b_new.voc_profiles[0].carrier_oct = (uint8_t)(S1_VOC_CAR_PLS | (2u << 4));
        b_new.voc_profiles[0].root_scale  = (uint8_t)(4u | (S1_VOC_SCL_DOR << 4));
        b_new.voc_profiles[0].chord_flags = (uint8_t)(S1_VOC_CHD_5TH | 0x80u);
        {
            const uint8_t *p = (const uint8_t *)&b_new;
            uint32_t crc = 0xFFFFFFFFu;
            for (size_t i = 0; i < offsetof(test_v1_blob_t, crc32); i++) {
                crc ^= p[i];
                for (uint8_t b = 0; b < 8u; b++) crc = (crc >> 1) ^ (0xEDB88320u & -(crc & 1u));
            }
            b_new.crc32 = ~crc;
        }

        memcpy(&mf_v1.mem[0], &b_new, sizeof(b_new));
        memcpy(&mf_v1.mem[1024], &b_old, sizeof(b_old));

        s1_store_t st_mig;
        static s1_mixer_t mix_mig;
        s1_store_init(&st_mig, &io_v1);
        s1_mixer_init(&mix_mig);
        assert(s1_store_load(&st_mig));
        assert(st_mig.blob.version == S1_STORE_VERSION && st_mig.blob.size == S1_STORE_SLOT_SIZE);
        assert(st_mig.blob.seq == 7u);
        s1_store_apply_master(&st_mig, &mix_mig);
        assert(mix_mig.bpm == 136u && mix_mig.master_vol == 210u && mix_mig.master_fx[S1_FX_ECHO].p[0] == 88u);
        assert(s1_store_apply_channel(&st_mig, &mix_mig, 0u, id_a));
        assert(mix_mig.ch[0].level == 164u && mix_mig.ch[0].pan == -16);
        assert(mix_mig.ch[0].fx[S1_FX_LPF].p[0] == 132u && mix_mig.ch[0].fx[S1_FX_AFB].p[0] == 66u);
        assert(mix_mig.ch[0].fx[S1_FX_TUNE].p[0] == 0u && mix_mig.ch[0].fx[S1_FX_TUNE].p[1] == 38u);
        assert(mix_mig.ch[0].voc.root == 4u && mix_mig.ch[0].voc.scale == S1_VOC_SCL_DOR &&
               mix_mig.ch[0].voc.octave == 1 && mix_mig.ch[0].voc.key_ovr == 1u);

        /* Next save writes v3 cleanly to SEC1 slot 0 without erasing SEC0 */
        mix_mig.ch[0].fx[S1_FX_TUNE].p[0] = 200u;
        s1_store_capture_channel(&st_mig, &mix_mig, 0u, id_a);
        assert(s1_store_save(&st_mig) == 0);
        assert(st_mig.active_sec == 1u && st_mig.active_slot == 0u && st_mig.blob.seq == 8u);

        s1_store_t st_mig2;
        s1_store_init(&st_mig2, &io_v1);
        assert(s1_store_load(&st_mig2));
        assert(st_mig2.blob.seq == 8u && st_mig2.blob.profiles[0].fx[S1_FX_TUNE][0] == 200u);
    }

    /* 12. Automatic v2 (2048 B, 11-FX + afb) -> v3 (2048 B, 16-FX) migration on load */
    {
        typedef struct {
            uint64_t dev_id;
            uint32_t seq;
            uint8_t  level;
            int8_t   pan;
            uint8_t  mute;
            uint8_t  solo;
            uint8_t  afb[S1_FX_PARAMS];
            uint8_t  fx[11][S1_FX_PARAMS];
        } test_v2_prof_t;
        typedef struct {
            uint32_t       magic;
            uint16_t       version;
            uint16_t       size;
            uint32_t       seq;
            uint16_t       bpm;
            uint8_t        master_vol;
            uint8_t        master_trim;
            uint8_t        master_mute;
            int8_t         master_pan;
            uint8_t        reserved0[2];
            uint8_t        master_fx[11][S1_FX_PARAMS];
            test_v2_prof_t profiles[S1_STORE_MAX_PROFILES];
            s1_store_voc_t voc_profiles[S1_STORE_MAX_PROFILES];
            uint8_t        reserved1[892];
            uint32_t       crc32;
        } test_v2_blob_t;

        mock_flash_t mf_v2;
        memset(mf_v2.mem, 0xFF, sizeof(mf_v2.mem));
        mf_v2.erase_calls = mf_v2.write_calls = mf_v2.before_erase_calls = mf_v2.lock_depth = 0u;
        s1_store_io_t io_v2 = io;
        io_v2.ctx = &mf_v2;

        test_v2_blob_t b2;
        memset(&b2, 0, sizeof(b2));
        b2.magic   = S1_STORE_MAGIC;
        b2.version = S1_STORE_VERSION_V2;
        b2.size    = S1_STORE_SLOT_SIZE;
        b2.seq     = 11u;
        b2.bpm     = 125u;
        b2.master_fx[S1_FX_ECHO][0] = 72u;
        b2.profiles[0].dev_id = id_b;
        b2.profiles[0].seq    = 9u;
        b2.profiles[0].level  = 180u;
        b2.profiles[0].afb[0] = 99u;
        b2.profiles[0].fx[9][0]  = 144u; /* old TUNE slot 9 -> new 13 */
        b2.profiles[0].fx[10][0] = 120u; /* old CHOIR slot 10 -> new 14 */
        b2.profiles[0].fx[10][1] = 160u;
        b2.voc_profiles[0].mix         = 180u;
        b2.voc_profiles[0].carrier_oct = S1_VOC_CAR_SQR;
        b2.voc_profiles[0].root_scale  = (uint8_t)(9u | (S1_VOC_SCL_MIN << 4)); /* A MIN */
        b2.voc_profiles[0].chord_flags = (uint8_t)(S1_VOC_CHD_TRI | 0x80u);
        {
            const uint8_t *p = (const uint8_t *)&b2;
            uint32_t crc = 0xFFFFFFFFu;
            for (size_t i = 0; i < offsetof(test_v2_blob_t, crc32); i++) {
                crc ^= p[i];
                for (uint8_t b = 0; b < 8u; b++) crc = (crc >> 1) ^ (0xEDB88320u & -(crc & 1u));
            }
            b2.crc32 = ~crc;
        }
        memcpy(&mf_v2.mem[0], &b2, sizeof(b2));

        s1_store_t st_v2;
        static s1_mixer_t mix_v2;
        s1_store_init(&st_v2, &io_v2);
        s1_mixer_init(&mix_v2);
        assert(s1_store_load(&st_v2));
        assert(st_v2.blob.version == S1_STORE_VERSION && st_v2.blob.seq == 11u);
        s1_store_apply_master(&st_v2, &mix_v2);
        assert(mix_v2.bpm == 125u && mix_v2.master_fx[S1_FX_ECHO].p[0] == 72u);
        assert(s1_store_apply_channel(&st_v2, &mix_v2, 0u, id_b));
        assert(mix_v2.ch[0].level == 180u);
        assert(mix_v2.ch[0].fx[S1_FX_TUNE].p[0] == 144u);
        assert(mix_v2.ch[0].fx[S1_FX_CHOIR].p[0] == 120u && mix_v2.ch[0].fx[S1_FX_CHOIR].p[1] == 160u);
        assert(mix_v2.ch[0].fx[S1_FX_AFB].p[0] == 99u);
        assert(mix_v2.ch[0].fx[S1_FX_REVERB].p[0] == 0u && mix_v2.ch[0].fx[S1_FX_REVERB].p[1] == 150u);
        assert(mix_v2.ch[0].voc.root == 9u && mix_v2.ch[0].voc.scale == S1_VOC_SCL_MIN &&
               mix_v2.ch[0].voc.key_ovr == 1u);
    }
}

static void test_vocoder_dsp_and_ui(void) {
    /* 1. DSP silence when no keys held @ 100% wet, strong output when key pressed across all carriers */
    s1_voc_cfg_t cfg;
    s1_voc_cfg_default(&cfg);
    s1_voc_state_t st;
    s1_voc_reset_state(&st);
    volatile uint8_t notes[S1_VOC_VOICES] = { 0u, 0u, 0u, 0u };

    int32_t max_silent = 0;
    for (uint32_t n = 0; n < 2000u; n++) {
        int32_t mod = (int32_t)((n % 80u) < 40u ? 10000 : -10000);
        int32_t sl = mod, sr = mod;
        s1_voc_process_sample(&st, &cfg, notes, &sl, &sr);
        if (n > 200u) {
            int32_t a = (sl < 0) ? -sl : sl;
            if (a > max_silent) max_silent = a;
        }
    }
    assert(max_silent == 0);

    for (uint8_t car = 0u; car < S1_VOC_CAR_COUNT; car++) {
        s1_voc_reset_state(&st);
        cfg.carrier = car;
        cfg.mix     = 255u;
        notes[0] = 48u;
        notes[1] = 55u;
        notes[2] = 60u;
        notes[3] = 0u;
        int32_t peak = 0;
        for (uint32_t n = 0; n < 4000u; n++) {
            /* Rich multi-harmonic speech-like modulator */
            int32_t saw1 = (int32_t)((n * 190u) & 16383u) - 8192;
            int32_t saw2 = (int32_t)((n * 820u) & 8191u) - 4096;
            int32_t sl = saw1 + saw2, sr = saw1 + saw2;
            s1_voc_process_sample(&st, &cfg, notes, &sl, &sr);
            assert(sl >= -32767 && sl <= 32767 && sr >= -32767 && sr <= 32767);
            if (n > 1500u) {
                int32_t a = (sl < 0) ? -sl : sl;
                if (a > peak) peak = a;
            }
        }
        assert(peak > 300);
    }

    /* Idle room-noise modulator (+-350) is gated to silence even while keys are held */
    s1_voc_reset_state(&st);
    cfg.mix     = 255u;
    cfg.carrier = S1_VOC_CAR_SAW;
    notes[0] = 48u;
    notes[1] = 55u;
    notes[2] = 60u;
    notes[3] = 0u;
    int32_t max_noise_gate = 0;
    for (uint32_t n = 0; n < 2000u; n++) {
        int32_t nz = ((n % 14u) < 7u) ? 350 : -350;
        int32_t sl = nz, sr = nz;
        s1_voc_process_sample(&st, &cfg, notes, &sl, &sr);
        int32_t a = (sl < 0) ? -sl : sl;
        if (a > max_noise_gate) max_noise_gate = a;
    }
    assert(max_noise_gate == 0);

    /* Validate all 16 white-key indices (especially 11th white key B4 == 18u, disjoint from black keys) */
    assert(s1_voc_white_keys[10] == 18u);
    for (uint8_t w = 0u; w < S1_VOC_WHITE_KEYS; w++) {
        assert(s1_voc_white_keys[w] < S1_KEY_COUNT);
        if (w > 0u) assert(s1_voc_white_keys[w] > s1_voc_white_keys[w - 1u]);
        assert(s1_voc_white_keys[w] != S1_VOC_HOLD_KEY);
        for (uint8_t ch = 0u; ch < S1_MAX_CH; ch++) {
            assert(s1_voc_white_keys[w] != s1_ch_black_keys[ch]);
        }
    }

    /* Dry/wet mix = 128 passes dry signal even with notes silent */
    s1_voc_reset_state(&st);
    notes[0] = notes[1] = notes[2] = notes[3] = 0u;
    cfg.mix = 128u;
    {
        int32_t sl = 10000, sr = 10000;
        s1_voc_process_sample(&st, &cfg, notes, &sl, &sr);
        assert(sl > 4500 && sl < 5500 && sr == sl);
    }

    /* Formant shift (+3) & release smear (220) keep vocoder output bounded and distinct */
    {
        s1_voc_cfg_default(&cfg);
        cfg.carrier = S1_VOC_CAR_SAW;
        notes[0] = 48u; notes[1] = 55u; notes[2] = 0u; notes[3] = 0u;
        int32_t peak_up = 0;
        cfg.formant = 3;
        cfg.release = 220u;
        s1_voc_reset_state(&st);
        for (uint32_t n = 0; n < 3000u; n++) {
            int32_t saw = (int32_t)((n * 210u) & 16383u) - 8192;
            int32_t sl = saw, sr = saw;
            s1_voc_process_sample(&st, &cfg, notes, &sl, &sr);
            assert(sl >= -32767 && sl <= 32767);
            if (n > 1500u) {
                int32_t a = (sl < 0) ? -sl : sl;
                if (a > peak_up) peak_up = a;
            }
        }
        assert(peak_up > 200);
    }

    /* Causal half-tick smoothness (0 zig-zags) + upper-formant intelligibility on SQR carrier */
    {
        s1_voc_cfg_default(&cfg);
        cfg.carrier = S1_VOC_CAR_SQR;
        cfg.mix     = 255u;
        notes[0] = 48u; notes[1] = 55u; notes[2] = 60u; notes[3] = 0u;
        s1_voc_reset_state(&st);
        uint32_t ph_lo = 0u, ph_hi = 0u;
        int32_t prev_y = 0, prev_d = 0, prev2_d = 0, peak_sqr = 0;
        uint32_t zigzags = 0u;
        for (uint32_t n = 0u; n < 8200u; n++) {
            ph_lo += (uint32_t)(((uint64_t)3000u << 32) / 441000ULL);
            ph_hi += (uint32_t)(((uint64_t)23000u << 32) / 441000ULL);
            uint32_t p0 = ph_lo >> 16, p1 = ph_hi >> 16;
            int32_t t0 = (p0 < 32768u) ? ((int32_t)p0 - 16384) : (49152 - (int32_t)p0);
            int32_t t1 = (p1 < 32768u) ? ((int32_t)p1 - 16384) : (49152 - (int32_t)p1);
            int32_t s  = ((t0 * 700) + (t1 * 450)) >> 14; /* ~1000 peak two-formant voice */
            int32_t sl = s, sr = s;
            s1_voc_process_sample(&st, &cfg, notes, &sl, &sr);
            int32_t d = sl - prev_y;
            if (n > 2000u) {
                int32_t a = (sl < 0) ? -sl : sl;
                if (a > peak_sqr) peak_sqr = a;
                if ((d > 50 && prev_d < -50 && prev2_d > 50) ||
                    (d < -50 && prev_d > 50 && prev2_d < -50)) zigzags++;
            }
            prev2_d = prev_d;
            prev_d  = d;
            prev_y  = sl;
        }
        assert(zigzags == 0u);
        assert((st.env[8] >> 8) > 60);
        assert(peak_sqr > 1000);
    }

    /* Q8 biquad & envelopes decay cleanly to zero after an impulse + silence */
    {
        s1_voc_cfg_default(&cfg);
        cfg.release = 0u;
        notes[0] = 48u; notes[1] = 0u; notes[2] = 0u; notes[3] = 0u;
        s1_voc_reset_state(&st);
        for (uint32_t n = 0u; n < 16000u; n++) {
            int32_t sl = (n < 10u) ? 4000 : 0, sr = sl;
            s1_voc_process_sample(&st, &cfg, notes, &sl, &sr);
        }
        assert((st.env[0] >> 8) < 10 && (st.mod_env >> 8) < 10 && st.gate_q15 == 0);
    }

    /* 2. Scale quantizer, chord builder, and root white-key markers across all scales/chords */
    s1_voc_cfg_default(&cfg);
    for (uint8_t scl = 0u; scl < S1_VOC_SCL_COUNT; scl++) {
        cfg.scale = scl;
        assert(s1_voc_is_root_wkey(&cfg, 0u));
        for (uint8_t chd = 0u; chd < S1_VOC_CHD_COUNT; chd++) {
            cfg.chord  = chd;
            cfg.octave = (chd & 1u) ? -1 : 1;
            uint8_t out[S1_VOC_VOICES];
            s1_voc_build_notes(&cfg, 0x0001u, 0u, out);
            assert(out[0] >= 24u && out[0] <= 96u);
            for (uint8_t v = 1u; v < S1_VOC_VOICES; v++) {
                assert(out[v] == 0u || (out[v] >= 24u && out[v] <= 96u));
            }
        }
    }
    /* Manual 4-voice polyphony with CHORD=OFF */
    cfg.chord = S1_VOC_CHD_OFF;
    cfg.scale = S1_VOC_SCL_MAJ;
    cfg.root  = 0u;
    cfg.octave = 0;
    {
        uint8_t out[S1_VOC_VOICES];
        s1_voc_build_notes(&cfg, (uint16_t)((1u << 0) | (1u << 2) | (1u << 4) | (1u << 7)), 7u, out);
        assert(out[0] == 60u && out[1] == 48u && out[2] == 52u && out[3] == 55u);
    }

    /* 3. UI & Mixer integration: LFO enter/exit, FX preserved, black keys, HOLD key, knobs, LEDs */
    s1_mixer_t mix;
    s1_sched_t sched;
    s1_ui_t ui;
    s1_sys_status_t sys;
    s1_input_t in;
    s1_ui_actions_t act;
    s1_leds_t leds;
    static uint16_t fb[S1_FB_W * S1_FB_H];

    s1_mixer_init(&mix);
    s1_sched_init(&sched, S1_POLL_BULK_EMU);
    s1_ui_init(&ui);
    memset(&sys, 0, sizeof(sys));
    s1_ch_cfg_t c1 = { .addr = 2u, .ep = 1u, .interval = 1u, .channels = 2u, .subframe = 2u, .mps = 192u, .rate = 44100u, .hub_port = 1u };
    s1_ch_cfg_t c2 = { .addr = 3u, .ep = 2u, .interval = 1u, .channels = 2u, .subframe = 2u, .mps = 192u, .rate = 44100u, .hub_port = 2u };
    assert(s1_sched_set_slot(&sched, 0u, &c1));
    assert(s1_sched_set_slot(&sched, 1u, &c2));
    s1_mixer_set_channel_source(&mix, 0u, true, 44100u);
    s1_mixer_set_channel_source(&mix, 1u, true, 44100u);

    /* Set Global Song Key to D Minor (root=2, scale=MIN) so CH2 inherits it automatically */
    mix.song_root  = 2u;
    mix.song_scale = S1_VOC_SCL_MIN;

    /* Enable LPF on CH2 and verify it stays intact when entering/using/exiting Vocoder */
    mix.ch[1].fx[S1_FX_LPF].p[0] = 150u;

    /* Select CH2, then press LFO -> Vocoder starts on CH2 cleanly */
    ui.selected_ch = 1;
    memset(&in, 0, sizeof(in));
    in.buttons = (1u << S1_BTN_LFO);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 100u, &act);
    assert(ui.k_mode == S1_KMODE_VOC && mix.voc_ch == 1);
    assert(mix.ch[1].fx[S1_FX_LPF].p[0] == 150u);
    s1_ui_compute_leds(&ui, &mix, 0u, &leds);
    assert(leds.btn[S1_BTN_LFO] == 2u);
    assert(leds.btn[S1_BTN_OCT_M] == 1u && leds.btn[S1_BTN_OCT_P] == 1u);
    assert(leds.key[S1_VOC_HOLD_KEY] == 1u);             /* HOLD key faint when idle */
    assert(leds.key[s1_voc_white_keys[0]] == 1u);        /* MIN root key faint */
    assert(leds.key[s1_voc_white_keys[7]] == 1u);        /* MIN +1oct root key faint */
    assert(leds.key[s1_voc_white_keys[1]] == 0u);        /* non-root idle white key off */

    /* OCT-/OCT+ step Vocoder octave (-1..+1) and light corresponding LED */
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 110u, &act);
    in.buttons = (1u << S1_BTN_OCT_P);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 115u, &act);
    assert(mix.ch[1].voc.octave == 1);
    s1_ui_compute_leds(&ui, &mix, 0u, &leds);
    assert(leds.btn[S1_BTN_OCT_P] == 2u && leds.btn[S1_BTN_OCT_M] == 1u);

    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 120u, &act);
    in.buttons = (1u << S1_BTN_OCT_M);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 125u, &act);
    assert(mix.ch[1].voc.octave == 0);
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 130u, &act);
    in.buttons = (1u << S1_BTN_OCT_M);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 135u, &act);
    assert(mix.ch[1].voc.octave == -1);
    s1_ui_compute_leds(&ui, &mix, 0u, &leds);
    assert(leds.btn[S1_BTN_OCT_M] == 2u && leds.btn[S1_BTN_OCT_P] == 1u);

    /* Step back to +1 octave for note check below */
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 138u, &act);
    in.buttons = (1u << S1_BTN_OCT_P);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 140u, &act);
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 142u, &act);
    in.buttons = (1u << S1_BTN_OCT_P);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 145u, &act);
    assert(mix.ch[1].voc.octave == 1);

    /* Knobs: SELECT = VOC MIX, ALGO = INPUT PAN, K1..K4 = CAR/FMT/REL/CHD */
    memset(&in, 0, sizeof(in));
    in.enc[S1_ENC_SELECT] = -4; /* 255 - 64 = 191 */
    in.enc[S1_ENC_ALGO]   = +2; /* pan +12 (accelerated) */
    in.enc[S1_ENC_K1]     = +2; /* SUP */
    in.enc[S1_ENC_K2]     = +2; /* FMT +2 */
    in.enc[S1_ENC_K3]     = +4; /* REL 64 + 64 = 128 */
    in.enc[S1_ENC_K4]     = +3; /* TRI */
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 150u, &act);
    assert(mix.ch[1].voc.mix == 191u && mix.ch[1].voc.octave == 1 && mix.ch[1].pan == 12 &&
           mix.ch[1].voc.carrier == S1_VOC_CAR_SUP && mix.ch[1].voc.formant == 2 &&
           mix.ch[1].voc.release == 128u && mix.ch[1].voc.chord == S1_VOC_CHD_TRI);

    /* Press white key 0 + HOLD key -> releases key yet latched chord remains playing! */
    memset(&in, 0, sizeof(in));
    in.keys = (1u << s1_voc_white_keys[0]) | (1u << S1_VOC_HOLD_KEY);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 200u, &act);
    assert(ui.voc_hold == 1u && mix.voc_notes[0] == 62u && mix.voc_notes[1] == 65u && mix.voc_notes[2] == 69u);
    s1_ui_compute_leds(&ui, &mix, 0u, &leds);
    assert(leds.key[S1_VOC_HOLD_KEY] == 2u && leds.key[s1_voc_white_keys[0]] == 2u);

    /* Release white key -> latched chord still holds */
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 250u, &act);
    assert(mix.voc_notes[0] == 62u && mix.voc_notes[1] == 65u);

    /* Render TFT in Vocoder mode (verifies badge + bottom K1-4 strip cleanly) */
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 260u);
    {
        unsigned ink = 0u;
        for (int y = 203; y < 235; y++)
            for (int x = 8; x < 62; x++)
                if (fb[y * S1_FB_W + x] == S1_COL_WHITE) ink++;
        assert(ink > 20u); /* K1 label and value, not background color */
    }

    /* Black key BK1 switches vocoder target to CH1 directly */
    memset(&in, 0, sizeof(in));
    in.keys = (1u << s1_ch_black_keys[0]);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 300u, &act);
    assert(ui.selected_ch == 0 && mix.voc_ch == 0);
    assert(mix.ch[1].fx[S1_FX_LPF].p[0] == 150u); /* CH2 FX intact */

    /* Press LFO again -> exits cleanly (clears hold, notes, voc_ch, restores previous mode) */
    memset(&in, 0, sizeof(in));
    in.buttons = (1u << S1_BTN_LFO);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 350u, &act);
    assert(ui.k_mode != S1_KMODE_VOC && mix.voc_ch == -1 && ui.voc_hold == 0u && mix.voc_notes[0] == 0u);
    assert(mix.ch[1].fx[S1_FX_LPF].p[0] == 150u);
}

static int32_t gen_tri_sample(uint32_t *ph, uint32_t hz_x10, int32_t amp) {
    uint32_t inc = (uint32_t)(((uint64_t)hz_x10 << 32) / 441000ULL);
    *ph += inc;
    uint32_t p = *ph >> 16; /* 0..65535 */
    int32_t tri = (p < 32768u) ? ((int32_t)p - 16384) : (49152 - (int32_t)p);
    return (tri * amp) >> 14;
}

static void test_autotune_dsp_and_ui(void) {
    /* 1. Scale mask helper */
    assert(s1_voc_scale_mask(0u, S1_VOC_SCL_CHR) == 0x0FFFu);
    assert(s1_voc_scale_mask(0u, S1_VOC_SCL_MAJ) == 0x0AB5u); /* C D E F G A B */

    /* 2. YIN pitch detection across BAS / ALT / SOP vocal ranges */
    static s1_at_state_t st;
    static s1_at_scratch_t scr;
    s1_voc_cfg_t voc;
    s1_voc_cfg_default(&voc);
    volatile uint8_t params[4] = { 255u, 0u, 0u, 0u }; /* MIX=100%, SPD=0ms, HUM=0%, FLX=0% */

    static const struct { int8_t oct; uint32_t hz_x10; uint8_t want_midi; } k_ranges[3] = {
        { -1, 1100u, 45u }, /* BAS: A2 110.0 Hz */
        {  0, 2616u, 60u }, /* ALT: C4 261.6 Hz */
        {  1, 8800u, 81u }, /* SOP: A5 880.0 Hz */
    };
    for (uint8_t r = 0u; r < 3u; r++) {
        s1_at_reset_state(&st);
        voc.octave = k_ranges[r].oct;
        uint32_t ph = 0u;
        for (uint32_t n = 0u; n < 3200u; n++) {
            int32_t s = gen_tri_sample(&ph, k_ranges[r].hz_x10, 14000);
            int32_t sl = s, sr = s;
            s1_at_process_sample(&st, &scr, params, &voc, &sl, &sr);
            assert(sl >= -32767 && sl <= 32767 && sr >= -32767 && sr <= 32767);
        }
        assert(st.voiced == 1u);
        assert(st.last_target_midi == k_ranges[r].want_midi);
        assert(st.last_cents >= -4 && st.last_cents <= 4);
    }

    /* 3. Sharp off-pitch 455 Hz: in C Major snaps down to A4 (MIDI 69); in Chromatic snaps up to A#4 (MIDI 70) */
    s1_at_reset_state(&st);
    voc.octave = 0;
    voc.root   = 0u;
    voc.scale  = S1_VOC_SCL_MAJ;
    {
        uint32_t ph = 0u;
        for (uint32_t n = 0u; n < 3200u; n++) {
            int32_t s = gen_tri_sample(&ph, 4550u, 14000);
            int32_t sl = s, sr = s;
            s1_at_process_sample(&st, &scr, params, &voc, &sl, &sr);
        }
        assert(st.voiced == 1u && st.last_target_midi == 69u);
        assert(st.shift_q8 < -100 && st.step_q16 < 65536u);
    }
    voc.scale = S1_VOC_SCL_CHR;
    s1_at_reset_state(&st);
    {
        uint32_t ph = 0u;
        for (uint32_t n = 0u; n < 3200u; n++) {
            int32_t s = gen_tri_sample(&ph, 4550u, 14000);
            int32_t sl = s, sr = s;
            s1_at_process_sample(&st, &scr, params, &voc, &sl, &sr);
        }
        assert(st.voiced == 1u && st.last_target_midi == 70u);
        assert(st.shift_q8 > 80 && st.step_q16 > 65536u);
    }

    /* 4. Unvoiced white noise -> voiced == 0, shift decays to 0, output bounded */
    voc.scale = S1_VOC_SCL_MAJ;
    {
        uint32_t lfsr = 0xACE1u;
        for (uint32_t n = 0u; n < 4000u; n++) {
            lfsr ^= lfsr << 13; lfsr ^= lfsr >> 17; lfsr ^= lfsr << 5;
            int32_t s = (int32_t)(int16_t)(lfsr & 0xFFFFu) >> 2;
            int32_t sl = s, sr = s;
            s1_at_process_sample(&st, &scr, params, &voc, &sl, &sr);
            assert(sl >= -32767 && sl <= 32767);
        }
        assert(st.voiced == 0u && st.shift_q8 == 0 && st.step_q16 == 65536u);
    }

    /* 5. Retune Speed (SPD=0 snaps faster than SPD=200) and Humanize (relaxes long hold) */
    s1_at_reset_state(&st);
    params[1] = 200u;
    {
        uint32_t ph = 0u;
        for (uint32_t n = 0u; n < 1800u; n++) {
            int32_t s = gen_tri_sample(&ph, 4550u, 14000);
            int32_t sl = s, sr = s;
            s1_at_process_sample(&st, &scr, params, &voc, &sl, &sr);
        }
        assert(st.voiced == 1u && st.shift_q8 < 0 && st.shift_q8 > -120);
    }
    s1_at_reset_state(&st);
    params[1] = 0u;
    params[2] = 255u; /* HUM=100% */
    {
        uint32_t ph = 0u;
        for (uint32_t n = 0u; n < 42000u; n++) {
            int32_t s = gen_tri_sample(&ph, 4550u, 14000);
            int32_t sl = s, sr = s;
            s1_at_process_sample(&st, &scr, params, &voc, &sl, &sr);
        }
        assert(st.hold_frames > 80u);
        assert(st.shift_q8 > -100 && st.shift_q8 < 0); /* Humanize relaxed full ~-148 Q8 shift */
    }

    /* 6. Flex-Tune detects smooth ~6 Hz vibrato and reduces correction strength */
    s1_at_reset_state(&st);
    params[1] = 0u;
    params[2] = 0u;
    params[3] = 255u; /* FLX=100% */
    {
        uint32_t ph = 0u;
        for (uint32_t n = 0u; n < 24000u; n++) {
            uint32_t m = n % 7200u;
            int32_t offset = (m < 3600u) ? ((int32_t)m * 240 / 3600 - 120)
                                         : (120 - ((int32_t)(m - 3600u) * 240 / 3600));
            uint32_t hz_x10 = (uint32_t)(4400 + offset); /* +-47 cents smooth triangle vibrato */
            int32_t s = gen_tri_sample(&ph, hz_x10, 14000);
            int32_t sl = s, sr = s;
            s1_at_process_sample(&st, &scr, params, &voc, &sl, &sr);
        }
        assert(st.vibrato_cnt >= 3u);
    }

    /* 7. UI / Mixer / LEDs / Vocoder-override integration */
    static s1_mixer_t mix;
    static s1_sched_t sched;
    static s1_ui_t ui;
    static uint16_t fb[S1_FB_W * S1_FB_H];
    s1_sys_status_t sys;
    s1_input_t in;
    s1_ui_actions_t act;
    s1_leds_t leds;

    s1_mixer_init(&mix);
    s1_sched_init(&sched, S1_POLL_BULK_EMU);
    s1_ui_init(&ui);
    memset(&sys, 0, sizeof(sys));
    s1_ch_cfg_t c1 = { .addr = 2u, .ep = 1u, .interval = 1u, .channels = 1u, .subframe = 2u, .mps = 192u, .rate = 44100u, .hub_port = 1u };
    assert(s1_sched_set_slot(&sched, 0u, &c1));
    s1_mixer_set_channel_source(&mix, 0u, true, 44100u);

    /* Validate White Key 14 index is 23 (E5), disjoint from black keys */
    assert(s1_fx_white_keys[S1_FX_TUNE] == 23u);
    for (uint8_t ch = 0u; ch < S1_MAX_CH; ch++) {
        assert(s1_fx_white_keys[S1_FX_TUNE] != s1_ch_black_keys[ch]);
    }

    /* Pressing W10 from Master scope auto-selects CH1 */
    memset(&in, 0, sizeof(in));
    in.keys = (1u << s1_fx_white_keys[S1_FX_TUNE]);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 100u, &act);
    assert(s1_ui_active_scope(&ui) == 0 && ui.focused_fx == S1_FX_TUNE &&
           s1_ui_active_kmode(&ui) == S1_KMODE_FX);

    /* Release W10, turn K1 +10 -> TUN MIX = 160 (accelerated), W10 LED bright */
    memset(&in, 0, sizeof(in));
    in.enc[S1_ENC_K1] = +10;
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 150u, &act);
    assert(mix.ch[0].fx[S1_FX_TUNE].p[0] == 160u);
    s1_ui_compute_leds(&ui, &mix, 0u, &leds);
    assert(leds.key[s1_fx_white_keys[S1_FX_TUNE]] == 2u);
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 160u);
    {
        unsigned ink = 0u;
        for (int y = 203; y < 235; y++)
            for (int x = 8; x < 62; x++)
                if (fb[y * S1_FB_W + x] == S1_COL_WHITE) ink++;
        assert(ink > 20u); /* K1 label and value, not background color */
    }

    /* HOME returns to Master scope where TUN is unavailable/off */
    memset(&in, 0, sizeof(in));
    in.buttons = (1u << S1_BTN_HOME);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 200u, &act);
    assert(s1_ui_active_scope(&ui) == -1 && ui.focused_fx != S1_FX_TUNE);
    assert((s1_mixer_bus_fx_mask(&mix, -1) & S1_FX_BIT(S1_FX_TUNE)) == 0u);
    s1_ui_compute_leds(&ui, &mix, 0u, &leds);
    assert(leds.key[s1_fx_white_keys[S1_FX_TUNE]] == 0u);

    /* Re-select CH1, enter Vocoder (LFO) -> TUN yields while LFO active, resumes after LFO exit */
    ui.selected_ch = 0;
    memset(&in, 0, sizeof(in));
    in.buttons = (1u << S1_BTN_LFO);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 250u, &act);
    assert(mix.voc_ch == 0 && mix.ch[0].fx[S1_FX_TUNE].p[0] == 160u);
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 260u, &act);
    {
        int32_t out[512];
        push_const_pcm16(&mix, 0u, 8000, 8000, 512u, 2u);
        s1_mixer_render(&mix, out, 256u);
        assert(mix.ch[0].at_st.voiced == 0u);
    }
    memset(&in, 0, sizeof(in));
    in.buttons = (1u << S1_BTN_LFO);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 300u, &act);
    assert(mix.voc_ch == -1 && mix.ch[0].fx[S1_FX_TUNE].p[0] == 160u);

    /* Long-press W10 resets TUN back to 0% */
    memset(&in, 0, sizeof(in));
    in.keys = (1u << s1_fx_white_keys[S1_FX_TUNE]);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 350u, &act);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 950u, &act);
    assert(mix.ch[0].fx[S1_FX_TUNE].p[0] == 0u);
}

static void test_choir_dsp_and_ui(void) {
    /* 1. Diatonic scale-degree shifts in C Major vs A Minor */
    assert(s1_voc_diatonic_shift(60u,  2, 0u, S1_VOC_SCL_MAJ) ==  4); /* C4 -> E4 (+M3) */
    assert(s1_voc_diatonic_shift(60u, -2, 0u, S1_VOC_SCL_MAJ) == -3); /* C4 -> A3 (-m3) */
    assert(s1_voc_diatonic_shift(62u,  2, 0u, S1_VOC_SCL_MAJ) ==  3); /* D4 -> F4 (+m3) */
    assert(s1_voc_diatonic_shift(69u,  2, 9u, S1_VOC_SCL_MIN) ==  3); /* A4 -> C5 (+m3) */
    assert(s1_voc_diatonic_shift(60u,  4, 0u, S1_VOC_SCL_MAJ) ==  7); /* C4 -> G4 (+P5) */

    /* 2. All 8 voicings produce bounded, audible stereo output; SPR widens L-R difference */
    static s1_at_state_t at;
    static s1_at_scratch_t scr;
    static s1_cho_state_t cho;
    s1_voc_cfg_t voc;
    s1_voc_cfg_default(&voc);

    for (uint8_t voi = 0u; voi < S1_CHO_VOI_COUNT; voi++) {
        s1_at_reset_state(&at);
        s1_cho_reset_state(&cho);
        volatile uint8_t params[4] = { 255u, (uint8_t)(voi * 32u), 220u, 128u };
        uint32_t ph = 0u;
        int32_t peak = 0;
        int64_t diff_acc = 0;
        for (uint32_t n = 0u; n < 4000u; n++) {
            int32_t s = gen_tri_sample(&ph, 2616u, 12000);
            int32_t sl = s, sr = s;
            s1_at_feed_sample(&at, &scr, &voc, sl, sr, s1_cho_needs_yin(params[1]));
            s1_cho_process_sample(&cho, &at, params, 0u, &voc, &sl, &sr);
            assert(sl >= -32767 && sl <= 32767 && sr >= -32767 && sr <= 32767);
            if (n > 2000u) {
                int32_t a = (sl < 0) ? -sl : sl;
                int32_t d = (sl > sr) ? (sl - sr) : (sr - sl);
                if (a > peak) peak = a;
                diff_acc += d;
            }
        }
        assert(peak > 1000);
        assert(diff_acc > 100000); /* Wide stereo image across all voicings */
        if (voi == S1_CHO_VOI_UNI) {
            assert(at.voiced == 0u); /* UNI skips YIN */
        } else {
            assert(at.voiced == 1u);
        }
    }

    /* Narrow spread (SPR=0) has much less L-R spread than wide spread (SPR=255) */
    int64_t diff_narrow = 0, diff_wide = 0;
    for (uint8_t pass = 0u; pass < 2u; pass++) {
        s1_at_reset_state(&at);
        s1_cho_reset_state(&cho);
        volatile uint8_t params[4] = { 255u, (uint8_t)(S1_CHO_VOI_TRI * 32u), pass ? 255u : 0u, 160u };
        uint32_t ph = 0u;
        int64_t acc = 0;
        for (uint32_t n = 0u; n < 3600u; n++) {
            int32_t s = gen_tri_sample(&ph, 2616u, 12000);
            int32_t sl = s, sr = s;
            s1_at_feed_sample(&at, &scr, &voc, sl, sr, true);
            s1_cho_process_sample(&cho, &at, params, 0u, &voc, &sl, &sr);
            if (n > 1800u) acc += (sl > sr) ? (sl - sr) : (sr - sl);
        }
        if (pass == 0u) diff_narrow = acc;
        else            diff_wide   = acc;
    }
    assert(diff_wide > diff_narrow * 2);

    /* 3. Single-pass stacking: TUN + CHO simultaneously produces clean bounded stereo output */
    s1_at_reset_state(&at);
    s1_cho_reset_state(&cho);
    {
        volatile uint8_t t_params[4] = { 255u, 0u, 0u, 0u };
        volatile uint8_t c_params[4] = { 160u, (uint8_t)(S1_CHO_VOI_TRI * 32u), 200u, 96u };
        uint32_t ph = 0u;
        int32_t peak = 0;
        for (uint32_t n = 0u; n < 3600u; n++) {
            int32_t s = gen_tri_sample(&ph, 4550u, 12000);
            int32_t sl = s, sr = s;
            s1_at_process_sample(&at, &scr, t_params, &voc, &sl, &sr);
            s1_cho_process_sample(&cho, &at, c_params, t_params[0], &voc, &sl, &sr);
            assert(sl >= -32767 && sl <= 32767 && sr >= -32767 && sr <= 32767);
            if (n > 1800u) {
                int32_t a = (sl < 0) ? -sl : sl;
                if (a > peak) peak = a;
            }
        }
        assert(at.voiced == 1u && at.last_target_midi == 69u && peak > 1500);
    }

    /* 4. UI / LEDs / Master-guard / K2 voicing steps / Vocoder-yield / Long-press reset */
    static s1_mixer_t mix;
    static s1_sched_t sched;
    static s1_ui_t ui;
    static uint16_t fb[S1_FB_W * S1_FB_H];
    s1_sys_status_t sys;
    s1_input_t in;
    s1_ui_actions_t act;
    s1_leds_t leds;

    s1_mixer_init(&mix);
    s1_sched_init(&sched, S1_POLL_BULK_EMU);
    s1_ui_init(&ui);
    memset(&sys, 0, sizeof(sys));
    s1_ch_cfg_t c1 = { .addr = 2u, .ep = 1u, .interval = 1u, .channels = 1u, .subframe = 2u, .mps = 192u, .rate = 44100u, .hub_port = 1u };
    assert(s1_sched_set_slot(&sched, 0u, &c1));
    s1_mixer_set_channel_source(&mix, 0u, true, 44100u);

    assert(s1_fx_white_keys[S1_FX_CHOIR] == 24u);
    for (uint8_t ch = 0u; ch < S1_MAX_CH; ch++) {
        assert(s1_fx_white_keys[S1_FX_CHOIR] != s1_ch_black_keys[ch]);
    }

    /* Pressing W11 from Master auto-selects CH1, focuses CHOIR, K2 steps voicing by 32 */
    memset(&in, 0, sizeof(in));
    in.keys = (1u << s1_fx_white_keys[S1_FX_CHOIR]);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 100u, &act);
    assert(s1_ui_active_scope(&ui) == 0 && ui.focused_fx == S1_FX_CHOIR &&
           s1_ui_active_kmode(&ui) == S1_KMODE_FX);

    memset(&in, 0, sizeof(in));
    in.enc[S1_ENC_K1] = +10; /* MIX = 160 (accelerated) */
    in.enc[S1_ENC_K2] = +1;  /* 128 + 32 = 160 -> 7TH */
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 150u, &act);
    assert(mix.ch[0].fx[S1_FX_CHOIR].p[0] == 160u && mix.ch[0].fx[S1_FX_CHOIR].p[1] == 160u);
    s1_ui_compute_leds(&ui, &mix, 0u, &leds);
    assert(leds.key[s1_fx_white_keys[S1_FX_CHOIR]] == 2u);
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 160u);
    {
        unsigned ink = 0u;
        for (int y = 203; y < 235; y++)
            for (int x = 8; x < 62; x++)
                if (fb[y * S1_FB_W + x] == S1_COL_WHITE) ink++;
        assert(ink > 20u); /* K1 label and value, not background color */
    }

    /* HOME returns to Master scope where CHO is off/inaccessible */
    memset(&in, 0, sizeof(in));
    in.buttons = (1u << S1_BTN_HOME);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 200u, &act);
    assert(s1_ui_active_scope(&ui) == -1 && ui.focused_fx != S1_FX_CHOIR);
    assert((s1_mixer_bus_fx_mask(&mix, -1) & S1_FX_BIT(S1_FX_CHOIR)) == 0u);
    s1_ui_compute_leds(&ui, &mix, 0u, &leds);
    assert(leds.key[s1_fx_white_keys[S1_FX_CHOIR]] == 0u);

    /* Long-press W11 on CH1 resets CHO back to 0% */
    ui.selected_ch = 0;
    memset(&in, 0, sizeof(in));
    in.keys = (1u << s1_fx_white_keys[S1_FX_CHOIR]);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 300u, &act);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 900u, &act);
    assert(mix.ch[0].fx[S1_FX_CHOIR].p[0] == 0u && mix.ch[0].fx[S1_FX_CHOIR].p[1] == 128u);
}

static uint32_t count_lit_pixels(const uint16_t *fb, int x0, int y0, int x1, int y1) {
    uint32_t n = 0u;
    for (int y = y0; y < y1; y++) {
        for (int x = x0; x < x1; x++) {
            if (fb[y * S1_FB_W + x] != 0u) n++;
        }
    }
    return n;
}

static void test_splash_animation(void) {
    uint16_t fb[S1_FB_W * S1_FB_H];

    assert(!s1_splash_render(NULL, 0u));
    assert(!s1_splash_render(fb, S1_SPLASH_DURATION_MS));
    assert(!s1_splash_render(fb, S1_SPLASH_DURATION_MS + 100u));

    /* Phase 1 early (120 ms): S has started unfolding, 1 has not started yet */
    assert(s1_splash_render(fb, 120u));
    assert(fb[0] == 0x0000u); /* pure black background */
    assert(count_lit_pixels(fb, 10, 98, 56, 143) > 0u);
    assert(count_lit_pixels(fb, 190, 98, 216, 143) == 0u);

    /* Phase 1 complete (850 ms): all 4 chars visible, SUM uncut across stripe band, no purple stripe */
    assert(s1_splash_render(fb, 850u));
    assert(count_lit_pixels(fb, 10, 98, 56, 143) > 200u);
    assert(count_lit_pixels(fb, 60, 98, 107, 143) > 200u);
    assert(count_lit_pixels(fb, 112, 98, 173, 143) > 200u);
    assert(count_lit_pixels(fb, 190, 98, 216, 143) > 100u);
    assert(count_lit_pixels(fb, 10, 117, 173, 124) > 100u);
    assert(fb[120 * S1_FB_W + 186] == 0x0000u);
    assert(fb[120 * S1_FB_W + 225] == 0x0000u);

    /* Phase 2 mid-flight (1050 ms): purple stripe moving across screen, carving black wake through S */
    assert(s1_splash_render(fb, 1050u));
    uint16_t purple = s1_rgb(0x7Au, 0x02u, 0xFCu);
    uint32_t purple_cnt = 0u;
    for (int x = 0; x < 230; x++) {
        if (fb[120 * S1_FB_W + x] == purple) purple_cnt++;
    }
    assert(purple_cnt >= 44u);

    /* Phase 3 static logo (1700 ms): SUM has full black stripe cut, purple stripe behind 1 with halo */
    assert(s1_splash_render(fb, 1700u));
    assert(count_lit_pixels(fb, 10, 117, 173, 124) == 0u);
    assert(fb[120 * S1_FB_W + 187] == purple);
    assert(fb[120 * S1_FB_W + 225] == purple);
    assert(fb[120 * S1_FB_W + 200] == 0x0000u); /* dark halo left of '1' stem */
    assert(fb[120 * S1_FB_W + 216] < purple);   /* antialiased dark halo right of '1' stem */
    assert(fb[120 * S1_FB_W + 208] != 0x0000u && fb[120 * S1_FB_W + 208] != purple); /* '1' stem */

    /* Phase 3 fade-out (2150 ms): dimmer than static hold */
    uint16_t fb_fade[S1_FB_W * S1_FB_H];
    assert(s1_splash_render(fb_fade, 2150u));
    assert(fb_fade[120 * S1_FB_W + 225] != 0x0000u);
    assert(fb_fade[120 * S1_FB_W + 225] < fb[120 * S1_FB_W + 225]);
}

static uint32_t g_mock_c1_calls;

static int mock_c1_run_sync(s1_c1_job_fn fn, uint32_t arg) {
    g_mock_c1_calls++;
    fn(arg);
    return 1;
}

static int mock_c1_wait_ok(void) {
    return 0;
}

static int mock_c1_run_drop(s1_c1_job_fn fn, uint32_t arg) {
    (void)fn;
    (void)arg;
    g_mock_c1_calls++;
    return 1;
}

static int mock_c1_wait_fail(void) {
    return -1;
}

static void setup_heavy_fx_mix(s1_mixer_t *m) {
    s1_mixer_init(m);
    m->bpm = 128u;
    m->master_vol  = 210u;
    m->master_trim = 200u;
    m->master_lim  = 160u;
    m->voc_ch      = 3;
    m->voc_notes[0] = 48u;
    m->voc_notes[1] = 55u;
    m->voc_notes[2] = 60u;

    for (uint8_t ch = 0u; ch < S1_MAX_CH; ch++) {
        s1_mixer_set_channel_source(m, ch, true, (ch == 0u) ? 48000u : 44100u);
        m->ch[ch].level            = (uint8_t)(190u + ch * 10u);
        m->ch[ch].pan              = (int8_t)((ch & 1u) ? 20 : -20);
        m->ch[ch].in_cfg.in_mode   = (uint8_t)(ch % S1_IN_MODE_COUNT);
        m->ch[ch].in_cfg.phase_inv = (uint8_t)(ch & 1u);
        m->ch[ch].in_cfg.pre_db    = (int8_t)(ch * 2);
        m->ch[ch].in_cfg.low_cut   = (uint8_t)(ch & 3u);

        m->ch[ch].fx[S1_FX_LPF].p[0]    = 140u;
        m->ch[ch].fx[S1_FX_HPF].p[0]    = 90u;
        m->ch[ch].fx[S1_FX_CRUSH].p[0]  = 80u;
        m->ch[ch].fx[S1_FX_DRIVE].p[0]  = 110u;
        m->ch[ch].fx[S1_FX_GATE].p[0]   = 100u;
        m->ch[ch].fx[S1_FX_TREM].p[0]   = 120u;
        m->ch[ch].fx[S1_FX_MONO].p[0]   = 60u;
        m->ch[ch].fx[S1_FX_KILL].p[0]   = 50u;
        m->ch[ch].fx[S1_FX_ECHO].p[0]   = 130u;
        m->ch[ch].fx[S1_FX_REVERB].p[0] = 140u;
        m->ch[ch].fx[S1_FX_COMP].p[0]   = 200u;
        m->ch[ch].fx[S1_FX_COMP].p[2]   = 128u;
        m->ch[ch].fx[S1_FX_PHASER].p[0] = 180u;
        m->ch[ch].fx[S1_FX_AFB].p[0]    = 160u;
    }
    /* Channel-only vocal FX on CH0 (TUNE+CHOIR), CH1 (CHOIR), CH2 (TUNE), CH3 (VOC) */
    m->ch[0].fx[S1_FX_TUNE].p[0]  = 220u;
    m->ch[0].fx[S1_FX_CHOIR].p[0] = 180u;
    m->ch[1].fx[S1_FX_CHOIR].p[0] = 200u;
    m->ch[2].fx[S1_FX_TUNE].p[0]  = 255u;

    /* Master FX + Beat Stutter on Master */
    m->master_fx[S1_FX_LPF].p[0]    = 80u;
    m->master_fx[S1_FX_COMP].p[0]   = 170u;
    m->master_fx[S1_FX_PHASER].p[0] = 120u;
    m->master_fx[S1_FX_ECHO].p[0]   = 100u;
    m->master_fx[S1_FX_REVERB].p[0] = 150u;
    m->master_fx[S1_FX_STUT].p[0]   = 200u;
}

static void push_wave_pcm16(s1_mixer_t *m, uint8_t ch, uint32_t blk, uint32_t frames) {
    for (uint32_t i = 0u; i < frames; i++) {
        uint32_t ph = blk * 256u + i;
        int16_t l = (int16_t)(((ph * (70u + ch * 17u)) & 16383u) - 8192);
        int16_t r = (int16_t)(((ph * (95u + ch * 13u)) & 16383u) - 8192);
        uint8_t pkt[4] = {
            (uint8_t)((uint16_t)l & 0xFFu), (uint8_t)((uint16_t)l >> 8),
            (uint8_t)((uint16_t)r & 0xFFu), (uint8_t)((uint16_t)r >> 8)
        };
        s1_mixer_push_pcm(m, ch, pkt, 4u, 2u, 2u);
    }
}

static void test_mixer_optimizations(void) {
    /* 1. Muted & zero-level channels drain ring buffers cleanly without invoking channel DSP */
    {
        static s1_mixer_t mix;
        static int32_t out[256 * 2];
        s1_mixer_init(&mix);
        for (uint8_t ch = 0u; ch < 3u; ch++) {
            s1_mixer_set_channel_source(&mix, ch, true, 44100u);
        }
        mix.ch[0].mute  = 1u;
        mix.ch[1].level = 0u;
        for (uint8_t ch = 0u; ch < 2u; ch++) {
            mix.ch[ch].fx[S1_FX_AFB].p[0]    = 255u;
            mix.ch[ch].fx[S1_FX_TUNE].p[0]   = 255u;
            mix.ch[ch].fx[S1_FX_CHOIR].p[0]  = 255u;
            mix.ch[ch].fx[S1_FX_COMP].p[0]   = 255u;
            mix.ch[ch].fx[S1_FX_PHASER].p[0] = 255u;
        }
        for (uint32_t b = 0u; b < 20u; b++) {
            push_const_pcm16(&mix, 0u, 15000, 15000, 256u, 2u);
            push_const_pcm16(&mix, 1u, -15000, -15000, 256u, 2u);
            push_const_pcm16(&mix, 2u, 3000, 3000, 256u, 2u);
            s1_mixer_render(&mix, out, 256u);
        }
        for (uint8_t ch = 0u; ch < 2u; ch++) {
            assert(mix.ch[ch].primed == 1u);
            assert(mix.ch[ch].underruns == 0u);
            assert(mix.ch[ch].overruns == 0u);
            assert(mix.ch[ch].r_idx > 4000u);
            assert(mix.ch[ch].peak_l == 0u && mix.ch[ch].peak_r == 0u);
            assert(mix.ch[ch].at_st.filled == 0u);
            assert(mix.ch[ch].cho_st.active_seen == 0u);
            assert(mix.ch[ch].afb_st.osc_phase == 0u);
        }
        assert((out[255 * 2] >> 8) > 2500 && (out[255 * 2] >> 8) < 3500);
    }

    /* 2. CPU1 parallel channel DSP bit-exact parity and fallback recovery */
    {
        static s1_mixer_t mix_single, mix_c1, mix_fb;
        static int32_t out_single[256 * 2], out_c1[256 * 2], out_fb[256 * 2];

        setup_heavy_fx_mix(&mix_single);
        setup_heavy_fx_mix(&mix_c1);
        setup_heavy_fx_mix(&mix_fb);

        for (uint32_t b = 0u; b < 8u; b++) {
            for (uint8_t ch = 0u; ch < S1_MAX_CH; ch++) {
                uint32_t n = (b == 0u) ? 512u : 280u;
                push_wave_pcm16(&mix_single, ch, b, n);
                push_wave_pcm16(&mix_c1, ch, b, n);
                push_wave_pcm16(&mix_fb, ch, b, n);
            }

            s1_mixer_set_cpu1_hooks(NULL, NULL);
            s1_mixer_render(&mix_single, out_single, 256u);

            g_mock_c1_calls = 0u;
            s1_mixer_set_cpu1_hooks(mock_c1_run_sync, mock_c1_wait_ok);
            s1_mixer_render(&mix_c1, out_c1, 256u);
            assert(g_mock_c1_calls == 4u); /* 256 frames = 4 x 64-frame blocks */

            g_mock_c1_calls = 0u;
            s1_mixer_set_cpu1_hooks(mock_c1_run_drop, mock_c1_wait_fail);
            s1_mixer_render(&mix_fb, out_fb, 256u);
            assert(g_mock_c1_calls == 4u);

            for (uint32_t i = 0u; i < 512u; i++) {
                assert(out_c1[i] == out_single[i]);
                assert(out_fb[i] == out_single[i]);
            }
        }
        s1_mixer_set_cpu1_hooks(NULL, NULL);
        for (uint8_t ch = 0u; ch < S1_MAX_CH; ch++) {
            assert(mix_c1.ch[ch].peak_l == mix_single.ch[ch].peak_l);
            assert(mix_c1.ch[ch].peak_r == mix_single.ch[ch].peak_r);
            assert(mix_fb.ch[ch].peak_l == mix_single.ch[ch].peak_l);
            assert(mix_fb.ch[ch].peak_r == mix_single.ch[ch].peak_r);
        }
        assert(mix_c1.master_peak_l == mix_single.master_peak_l);
        assert(mix_c1.master_peak_r == mix_single.master_peak_r);
        assert(mix_fb.master_peak_l == mix_single.master_peak_l);
        assert(mix_fb.master_peak_r == mix_single.master_peak_r);
    }

    /* 3. Division-free soft_clip_q23 monotonicity across knee..clipping and COMP gain shaping */
    {
        static s1_mixer_t mix;
        static int32_t out[256 * 2];
        int32_t prev_pos = 0;
        int32_t prev_neg = 0;
        static const int16_t k_amps[10] = { 2000, 5000, 8000, 12000, 16000, 20000, 24000, 28000, 31000, 32700 };
        for (uint8_t k = 0u; k < 10u; k++) {
            s1_mixer_init(&mix);
            mix.master_vol  = 255u;
            mix.master_trim = 255u;
            for (uint8_t ch = 0u; ch < S1_MAX_CH; ch++) {
                s1_mixer_set_channel_source(&mix, ch, true, 44100u);
                mix.ch[ch].level = 255u;
                push_const_pcm16(&mix, ch, k_amps[k], (int16_t)(-k_amps[k]), 512u, 2u);
            }
            s1_mixer_render(&mix, out, 256u);
            int32_t yl = out[255 * 2];
            int32_t yr = out[255 * 2 + 1];
            assert(yl >= prev_pos && yl <= 8388607);
            assert(yr <= prev_neg && yr >= -8388608);
            prev_pos = yl;
            prev_neg = yr;
        }
        assert(prev_pos > 6291456 && prev_neg < -6291456);
    }
}

static void test_s1_proto(void) {
    /* 1. CCITT CRC-16 known vector */
    assert(s1_crc16((const uint8_t *)"123456789", 9u) == 0x29B1u);

    /* 2. 7-bit SysEx round-trip (F0 7D 53 31 ... F7) & VizardFM rejection */
    for (size_t n = 0u; n <= 96u; n += 7u) {
        uint8_t raw[96], sx[128], dec[96];
        for (size_t i = 0u; i < n; i++) raw[i] = (uint8_t)(i * 37u + 0x80u);
        size_t slen = s1_sysex_encode(raw, n, sx, sizeof(sx));
        assert(slen >= 5u && sx[0] == 0xF0u && sx[1] == 0x7Du && sx[2] == 0x53u &&
               sx[3] == 0x31u && sx[slen - 1u] == 0xF7u);
        for (size_t j = 1u; j + 1u < slen; j++) assert((sx[j] & 0x80u) == 0u);
        size_t dlen = s1_sysex_decode(sx, slen, dec, sizeof(dec));
        assert(dlen == n);
        if (n > 0u) assert(memcmp(dec, raw, n) == 0);
    }
    {
        uint8_t viz_sx[] = { 0xF0u, 0x7Du, 0x46u, 0x31u, 0x00u, 0x01u, 0xF7u };
        uint8_t tmp[16];
        assert(s1_sysex_decode(viz_sx, sizeof(viz_sx), tmp, sizeof(tmp)) == 0u);
    }

    /* 3. METERS / PARAM_SET / CH_SNAPSHOT / MST_SNAPSHOT / SYS_DIAG / WIFI_PROVISION */
    s1_mixer_t mix;
    s1_ui_t ui;
    s1_sched_t sched;
    s1_sys_status_t sys;
    s1_mixer_init(&mix);
    s1_ui_init(&ui);
    s1_sched_init(&sched, S1_POLL_BULK_EMU);
    memset(&sys, 0, sizeof(sys));
    sys.usb_in_host = 1u;
    sys.battery_pct = 82u;
    sys.wifi_ip_str = "192.168.4.1";
    sys.version     = "0.8.1";

    s1_ch_cfg_t c0 = mk_cfg(1u, 48000u, 2u, 2u);
    s1_sched_add(&sched, &c0);
    s1_mixer_set_channel_source(&mix, 0u, true, 48000u);

    uint8_t m_pkt[S1_PKT_METERS_LEN];
    assert(s1_proto_pack_meters(m_pkt, 42u, &mix, &ui, &sys) == S1_PKT_METERS_LEN);
    assert(s1_proto_verify_crc(m_pkt, S1_PKT_METERS_LEN));
    assert(m_pkt[23] == 82u);

    uint8_t ch_snap[S1_PKT_CH_SNAP_LEN];
    assert(s1_proto_pack_ch_snapshot(ch_snap, 0u, &mix, &sched) == S1_PKT_CH_SNAP_LEN);
    assert(s1_proto_verify_crc(ch_snap, S1_PKT_CH_SNAP_LEN));

    uint8_t mst_snap[S1_PKT_MST_SNAP_LEN];
    assert(s1_proto_pack_master_snapshot(mst_snap, &mix, &sched, &sys, 1u, 0u) == S1_PKT_MST_SNAP_LEN);
    assert(s1_proto_verify_crc(mst_snap, S1_PKT_MST_SNAP_LEN));

    uint8_t diag_pkt[S1_PKT_DIAG_LEN];
    assert(s1_proto_pack_sys_diag(diag_pkt, &mix, &sched, &sys) == S1_PKT_DIAG_LEN);
    assert(s1_proto_verify_crc(diag_pkt, S1_PKT_DIAG_LEN));

    s1_param_evt_t evt = { .scope = 0, .group = S1_PG_STRIP, .slot = 0u, .param = S1_P_STRIP_LEVEL, .val = 144 };
    uint8_t p_pkt[S1_PKT_PARAM_LEN];
    assert(s1_proto_pack_param(p_pkt, &evt) == S1_PKT_PARAM_LEN);
    s1_param_evt_t evt2;
    assert(s1_proto_parse_param(p_pkt, S1_PKT_PARAM_LEN, &evt2));
    assert(evt2.scope == 0 && evt2.group == S1_PG_STRIP && evt2.val == 144);

    s1_ui_actions_t act;
    assert(s1_proto_apply_param(&mix, &ui, &evt2, 1000u, &act));
    assert(mix.ch[0].level == 144u);

    s1_param_evt_t glo_clk = { .scope = S1_SCOPE_SYS, .group = S1_PG_GLO, .slot = 0u, .param = S1_P_GLO_MIDI_CLK, .val = 1 };
    assert(s1_proto_apply_param(&mix, &ui, &glo_clk, 1000u, &act));
    assert(act.set_midi_clk == 1u && act.new_midi_clk == 1u);

    /* Wi-Fi provision packet parse */
    uint8_t wp[32];
    memset(wp, 0, sizeof(wp));
    wp[0] = S1_PKT_MAGIC_0; wp[1] = S1_PKT_MAGIC_1; wp[2] = S1_PKT_VERSION; wp[3] = S1_PKT_WIFI_PROVISION;
    wp[4] = 4u; wp[5] = 4u;
    memcpy(wp + 6, "Test", 4u);
    memcpy(wp + 10, "Pass", 4u);
    uint16_t wcrc = s1_crc16(wp, 14u);
    wp[14] = (uint8_t)(wcrc & 0xFFu); wp[15] = (uint8_t)(wcrc >> 8);
    char ssid[33], pass[65];
    assert(s1_proto_parse_wifi_provision(wp, 16u, ssid, pass));
    assert(strcmp(ssid, "Test") == 0 && strcmp(pass, "Pass") == 0);
}

/* ---- Mock TCP / USB-NCM packet capture harness ---- */
typedef struct {
    uint8_t  frames[64][1600];
    uint32_t lens[64];
    uint32_t count;
    uint32_t total_bytes;
    uint8_t  ws_last[256];
    size_t   ws_last_len;
    uint8_t  ws_last_conn;
    uint32_t ws_rx_cnt;
    char     prov_ssid[33];
    char     prov_pass[65];
} net_mock_t;

static net_mock_t g_net_mock;

static uint16_t test_rd16be(const uint8_t *p) { return (uint16_t)(((uint16_t)p[0] << 8) | p[1]); }
static uint32_t test_rd32be(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
static void test_wr16be(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)(v & 0xFFu); }
static void test_wr32be(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}

static bool net_mock_tcp_tx(void *ctx, uint32_t dst_ip, const uint8_t dst_mac[6],
                            const uint8_t *tcp_seg, uint32_t tcp_len) {
    (void)ctx; (void)dst_ip; (void)dst_mac;
    if (g_net_mock.count < 64u && tcp_len <= 1600u) {
        memcpy(g_net_mock.frames[g_net_mock.count], tcp_seg, tcp_len);
        g_net_mock.lens[g_net_mock.count] = tcp_len;
        g_net_mock.count++;
    }
    g_net_mock.total_bytes += tcp_len;
    return true;
}

static bool net_mock_eth_tx(void *ctx, const uint8_t *eth, uint32_t len) {
    (void)ctx;
    if (g_net_mock.count < 64u && len <= 1600u) {
        memcpy(g_net_mock.frames[g_net_mock.count], eth, len);
        g_net_mock.lens[g_net_mock.count] = len;
        g_net_mock.count++;
    }
    g_net_mock.total_bytes += len;
    return true;
}

static void net_mock_ws_rx(uint8_t conn_id, const uint8_t *data, size_t len, void *ctx) {
    (void)ctx;
    g_net_mock.ws_last_conn = conn_id;
    g_net_mock.ws_last_len  = (len <= sizeof(g_net_mock.ws_last)) ? len : sizeof(g_net_mock.ws_last);
    if (g_net_mock.ws_last_len > 0u) memcpy(g_net_mock.ws_last, data, g_net_mock.ws_last_len);
    g_net_mock.ws_rx_cnt++;
}

static bool net_mock_wifi_prov(const char *ssid, const char *pass, void *ctx) {
    (void)ctx;
    snprintf(g_net_mock.prov_ssid, sizeof(g_net_mock.prov_ssid), "%s", ssid ? ssid : "");
    snprintf(g_net_mock.prov_pass, sizeof(g_net_mock.prov_pass), "%s", pass ? pass : "");
    return ssid && ssid[0] != '\0';
}

static void net_mock_status(char *buf, size_t cap, void *ctx) {
    (void)ctx;
    snprintf(buf, cap, "{\"product\":\"SUM-1\",\"ok\":1}");
}

static size_t build_tcp_seg(uint8_t *out, uint16_t sport, uint16_t dport,
                            uint32_t seq, uint32_t ack, uint8_t flags,
                            const uint8_t *payload, size_t plen) {
    memset(out, 0, 20u);
    test_wr16be(out + 0, sport);
    test_wr16be(out + 2, dport);
    test_wr32be(out + 4, seq);
    test_wr32be(out + 8, ack);
    out[12] = 0x50u;
    out[13] = flags;
    test_wr16be(out + 14, 4096u);
    if (payload && plen > 0u) memcpy(out + 20u, payload, plen);
    return 20u + plen;
}

static void test_mini_tcp(void) {
    /* 1. RFC 6455 Sec-WebSocket-Accept canonical test vector */
    char accept[32];
    s1_ws_compute_accept_key("dGhlIHNhbXBsZSBub25jZQ==", accept);
    assert(strcmp(accept, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=") == 0);

    static const s1_net_cb_t cb = {
        .on_ws_packet       = net_mock_ws_rx,
        .on_wifi_provision  = net_mock_wifi_prov,
        .on_get_status_json = net_mock_status,
        .ctx                = NULL,
    };
    static const uint8_t cli_mac[6] = { 0x10, 0x20, 0x30, 0x40, 0x50, 0x60 };
    uint32_t cli_ip = 0xC0A80402u;
    uint32_t srv_ip = 0xC0A80401u;

    /* 2. TCP 3-way handshake + GET /api/status */
    memset(&g_net_mock, 0, sizeof(g_net_mock));
    s1_mini_tcp_server_t srv;
    s1_mini_tcp_init(&srv, 80u, srv_ip, true, &cb, net_mock_tcp_tx, NULL);

    uint8_t seg[1024];
    uint32_t c_seq = 1000u;
    size_t slen = build_tcp_seg(seg, 40001u, 80u, c_seq, 0u, 0x02u, NULL, 0u);
    s1_mini_tcp_rx(&srv, cli_ip, cli_mac, seg, (uint32_t)slen, 10u);
    assert(g_net_mock.count == 1u && (g_net_mock.frames[0][13] & 0x12u) == 0x12u);
    uint32_t s_seq = test_rd32be(g_net_mock.frames[0] + 4);
    c_seq++;
    s_seq++;

    slen = build_tcp_seg(seg, 40001u, 80u, c_seq, s_seq, 0x10u, NULL, 0u);
    s1_mini_tcp_rx(&srv, cli_ip, cli_mac, seg, (uint32_t)slen, 11u);

    static const char req_status[] = "GET /api/status HTTP/1.1\r\nHost: 192.168.4.1\r\n\r\n";
    g_net_mock.count = 0u;
    slen = build_tcp_seg(seg, 40001u, 80u, c_seq, s_seq, 0x18u,
                        (const uint8_t *)req_status, strlen(req_status));
    s1_mini_tcp_rx(&srv, cli_ip, cli_mac, seg, (uint32_t)slen, 12u);
    assert(g_net_mock.count >= 1u);
    uint32_t doff = (uint32_t)(g_net_mock.frames[0][12] >> 4) * 4u;
    char status_rep[512];
    size_t srlen = g_net_mock.lens[0] - doff;
    assert(srlen < sizeof(status_rep));
    memcpy(status_rep, g_net_mock.frames[0] + doff, srlen);
    status_rep[srlen] = '\0';
    assert(strstr(status_rep, "200 OK") != NULL && strstr(status_rep, "{\"product\":\"SUM-1\",\"ok\":1}") != NULL);

    /* 3. GET / streams full gzipped BBS body + 304 ETag check */
    s1_mini_tcp_init(&srv, 80u, srv_ip, false, &cb, net_mock_tcp_tx, NULL);
    memset(&g_net_mock, 0, sizeof(g_net_mock));
    c_seq = 5000u;
    slen = build_tcp_seg(seg, 40002u, 80u, c_seq, 0u, 0x02u, NULL, 0u);
    s1_mini_tcp_rx(&srv, cli_ip, cli_mac, seg, (uint32_t)slen, 20u);
    s_seq = test_rd32be(g_net_mock.frames[0] + 4) + 1u;
    c_seq++;
    slen = build_tcp_seg(seg, 40002u, 80u, c_seq, s_seq, 0x10u, NULL, 0u);
    s1_mini_tcp_rx(&srv, cli_ip, cli_mac, seg, (uint32_t)slen, 21u);

    static const char req_root[] = "GET / HTTP/1.1\r\nHost: sum1.local\r\n\r\n";
    g_net_mock.count = 0u;
    slen = build_tcp_seg(seg, 40002u, 80u, c_seq, s_seq, 0x18u,
                        (const uint8_t *)req_root, strlen(req_root));
    s1_mini_tcp_rx(&srv, cli_ip, cli_mac, seg, (uint32_t)slen, 22u);
    assert(s1_mini_tcp_is_streaming(&srv));
    assert(g_net_mock.count >= 1u);
    assert(strstr((const char *)(g_net_mock.frames[0] + 20), "Content-Encoding: gzip") != NULL);

    /* 4. WebSocket /ws upgrade + masked binary RX + unmasked binary TX */
    s1_mini_tcp_init(&srv, 80u, srv_ip, false, &cb, net_mock_tcp_tx, NULL);
    memset(&g_net_mock, 0, sizeof(g_net_mock));
    c_seq = 9000u;
    slen = build_tcp_seg(seg, 40003u, 80u, c_seq, 0u, 0x02u, NULL, 0u);
    s1_mini_tcp_rx(&srv, cli_ip, cli_mac, seg, (uint32_t)slen, 30u);
    s_seq = test_rd32be(g_net_mock.frames[0] + 4) + 1u;
    c_seq++;
    slen = build_tcp_seg(seg, 40003u, 80u, c_seq, s_seq, 0x10u, NULL, 0u);
    s1_mini_tcp_rx(&srv, cli_ip, cli_mac, seg, (uint32_t)slen, 31u);

    static const char req_ws[] =
        "GET /ws HTTP/1.1\r\n"
        "Host: sum1.local\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n";
    g_net_mock.count = 0u;
    slen = build_tcp_seg(seg, 40003u, 80u, c_seq, s_seq, 0x18u,
                        (const uint8_t *)req_ws, strlen(req_ws));
    s1_mini_tcp_rx(&srv, cli_ip, cli_mac, seg, (uint32_t)slen, 32u);
    c_seq += (uint32_t)strlen(req_ws);
    assert(s1_mini_tcp_ws_client_count(&srv) == 1u);
    assert(g_net_mock.count == 1u);
    assert(strstr((const char *)(g_net_mock.frames[0] + 20), "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=") != NULL);

    /* ACK the 101 Switching Protocols response so ws_tx ring is clear */
    uint32_t ws_101_len = g_net_mock.lens[0] - 20u;
    s_seq += ws_101_len;
    slen = build_tcp_seg(seg, 40003u, 80u, c_seq, s_seq, 0x10u, NULL, 0u);
    s1_mini_tcp_rx(&srv, cli_ip, cli_mac, seg, (uint32_t)slen, 33u);
    assert(s1_mini_tcp_ws_tx_free(&srv, 0u) == S1_MINI_TCP_WS_TX_CAP);

    /* Send masked binary WS frame containing S1_PKT_PING */
    uint8_t ping[S1_PKT_SIMPLE_LEN];
    s1_proto_pack_simple(ping, S1_PKT_PING);
    uint8_t ws_in[2u + 4u + S1_PKT_SIMPLE_LEN];
    const uint8_t mask[4] = { 0x11u, 0x22u, 0x33u, 0x44u };
    ws_in[0] = 0x82u;
    ws_in[1] = 0x80u | S1_PKT_SIMPLE_LEN;
    memcpy(ws_in + 2, mask, 4u);
    for (size_t i = 0u; i < S1_PKT_SIMPLE_LEN; i++) ws_in[6 + i] = ping[i] ^ mask[i & 3u];
    slen = build_tcp_seg(seg, 40003u, 80u, c_seq, s_seq, 0x18u, ws_in, sizeof(ws_in));
    s1_mini_tcp_rx(&srv, cli_ip, cli_mac, seg, (uint32_t)slen, 34u);
    assert(g_net_mock.ws_rx_cnt == 1u && g_net_mock.ws_last_len == S1_PKT_SIMPLE_LEN);
    assert(memcmp(g_net_mock.ws_last, ping, S1_PKT_SIMPLE_LEN) == 0);

    /* Broadcast S1_PKT_PONG back over WS */
    uint8_t pong[S1_PKT_SIMPLE_LEN];
    s1_proto_pack_simple(pong, S1_PKT_PONG);
    g_net_mock.count = 0u;
    assert(s1_mini_tcp_broadcast_bin(&srv, pong, S1_PKT_SIMPLE_LEN, 35u));
    assert(g_net_mock.count == 1u);
    assert(g_net_mock.frames[0][20] == 0x82u && g_net_mock.frames[0][21] == S1_PKT_SIMPLE_LEN);
    assert(memcmp(g_net_mock.frames[0] + 22, pong, S1_PKT_SIMPLE_LEN) == 0);
}

static uint16_t test_ipv4_csum(const uint8_t *p, uint32_t len) {
    uint32_t sum = 0u;
    for (uint32_t i = 0u; i + 1u < len; i += 2u) sum += test_rd16be(p + i);
    if (len & 1u) sum += (uint32_t)p[len - 1u] << 8;
    while (sum >> 16) sum = (sum & 0xFFFFu) + (sum >> 16);
    return (uint16_t)(~sum & 0xFFFFu);
}

static void test_usb_ncm_net(void) {
    static const uint8_t dev_mac[6]  = { 0x02u, 0x53u, 0x55u, 0x4Du, 0x31u, 0x01u };
    static const uint8_t host_mac[6] = { 0x02u, 0x53u, 0x55u, 0x4Du, 0x31u, 0x02u };
    static const s1_net_cb_t cb = {
        .on_ws_packet       = net_mock_ws_rx,
        .on_wifi_provision  = net_mock_wifi_prov,
        .on_get_status_json = net_mock_status,
        .ctx                = NULL,
    };

    s1_usb_ncm_t ncm;
    s1_usb_ncm_init(&ncm, dev_mac, 80u, &cb, net_mock_eth_tx, NULL);
    assert(ncm.local_ip == 0xC0A80801u && ncm.peer_ip == 0xC0A80802u);

    /* 1. ARP Request for 192.168.8.1 */
    memset(&g_net_mock, 0, sizeof(g_net_mock));
    uint8_t arp[42];
    memset(arp, 0xFF, 6u);
    memcpy(arp + 6, host_mac, 6u);
    test_wr16be(arp + 12, 0x0806u);
    test_wr16be(arp + 14, 1u);
    test_wr16be(arp + 16, 0x0800u);
    arp[18] = 6u; arp[19] = 4u;
    test_wr16be(arp + 20, 1u);
    memcpy(arp + 22, host_mac, 6u);
    test_wr32be(arp + 28, S1_USB_NCM_PEER_IP);
    memset(arp + 32, 0, 6u);
    test_wr32be(arp + 38, S1_USB_NCM_LOCAL_IP);
    s1_usb_ncm_rx_eth(&ncm, arp, sizeof(arp), 100u);
    assert(ncm.arp_replies == 1u && g_net_mock.count == 1u);
    assert(test_rd16be(g_net_mock.frames[0] + 20) == 2u);
    assert(test_rd32be(g_net_mock.frames[0] + 28) == S1_USB_NCM_LOCAL_IP);

    /* 2. DHCP DISCOVER -> DHCPOFFER leasing 192.168.8.2 with no Option 3 router */
    memset(&g_net_mock, 0, sizeof(g_net_mock));
    uint8_t dhcp_eth[14 + 20 + 8 + 250];
    memset(dhcp_eth, 0, sizeof(dhcp_eth));
    memset(dhcp_eth, 0xFF, 6u);
    memcpy(dhcp_eth + 6, host_mac, 6u);
    test_wr16be(dhcp_eth + 12, 0x0800u);
    uint8_t *ip = dhcp_eth + 14;
    ip[0] = 0x45u;
    test_wr16be(ip + 2, 20u + 8u + 250u);
    ip[8] = 64u; ip[9] = 17u;
    test_wr32be(ip + 16, 0xFFFFFFFFu);
    test_wr16be(ip + 10, test_ipv4_csum(ip, 20u));
    uint8_t *udp = ip + 20;
    test_wr16be(udp + 0, 68u); test_wr16be(udp + 2, 67u);
    test_wr16be(udp + 4, 8u + 250u);
    uint8_t *bo = udp + 8;
    bo[0] = 1u; bo[1] = 1u; bo[2] = 6u;
    memcpy(bo + 28, host_mac, 6u);
    test_wr32be(bo + 236, 0x63825363u);
    bo[240] = 53u; bo[241] = 1u; bo[242] = 1u; bo[243] = 255u;
    s1_usb_ncm_rx_eth(&ncm, dhcp_eth, sizeof(dhcp_eth), 101u);
    assert(ncm.dhcp_replies == 1u && g_net_mock.count == 1u);
    const uint8_t *rep_bo = g_net_mock.frames[0] + 14 + 20 + 8;
    assert(test_rd32be(rep_bo + 16) == 0xC0A80802u); /* 192.168.8.2 */
    assert(test_rd32be(rep_bo + 20) == 0xC0A80801u); /* 192.168.8.1 */

    /* 3. mDNS sum1.local -> 192.168.8.1, while vizard.local is ignored */
    memset(&g_net_mock, 0, sizeof(g_net_mock));
    uint8_t mdns_eth[14 + 20 + 8 + 28];
    memset(mdns_eth, 0, sizeof(mdns_eth));
    memcpy(mdns_eth + 6, host_mac, 6u);
    test_wr16be(mdns_eth + 12, 0x0800u);
    ip = mdns_eth + 14;
    ip[0] = 0x45u;
    test_wr16be(ip + 2, 20u + 8u + 28u);
    ip[8] = 64u; ip[9] = 17u;
    test_wr32be(ip + 12, S1_USB_NCM_PEER_IP);
    test_wr32be(ip + 16, 0xE00000FBu);
    test_wr16be(ip + 10, test_ipv4_csum(ip, 20u));
    udp = ip + 20;
    test_wr16be(udp + 0, 5353u); test_wr16be(udp + 2, 5353u);
    test_wr16be(udp + 4, 8u + 28u);
    uint8_t *dns = udp + 8;
    test_wr16be(dns + 4, 1u);
    memcpy(dns + 12, "\x04sum1\x05local\x00", 12u);
    test_wr16be(dns + 24, 1u); test_wr16be(dns + 26, 1u);
    s1_usb_ncm_rx_eth(&ncm, mdns_eth, sizeof(mdns_eth), 102u);
    assert(ncm.mdns_replies == 1u && g_net_mock.count == 1u);
    assert(test_rd32be(g_net_mock.frames[0] + g_net_mock.lens[0] - 4u) == 0xC0A80801u);

    /* Query for vizard.local must not match */
    uint8_t viz_eth[14 + 20 + 8 + 30];
    memset(viz_eth, 0, sizeof(viz_eth));
    memcpy(viz_eth + 6, host_mac, 6u);
    test_wr16be(viz_eth + 12, 0x0800u);
    ip = viz_eth + 14;
    ip[0] = 0x45u;
    test_wr16be(ip + 2, 20u + 8u + 30u);
    ip[8] = 64u; ip[9] = 17u;
    test_wr32be(ip + 12, S1_USB_NCM_PEER_IP);
    test_wr32be(ip + 16, 0xE00000FBu);
    test_wr16be(ip + 10, test_ipv4_csum(ip, 20u));
    udp = ip + 20;
    test_wr16be(udp + 0, 5353u); test_wr16be(udp + 2, 5353u);
    test_wr16be(udp + 4, 8u + 30u);
    dns = udp + 8;
    test_wr16be(dns + 4, 1u);
    memcpy(dns + 12, "\x06vizard\x05local\x00", 14u);
    test_wr16be(dns + 26, 1u); test_wr16be(dns + 28, 1u);
    s1_usb_ncm_rx_eth(&ncm, viz_eth, sizeof(viz_eth), 103u);
    assert(ncm.mdns_replies == 1u);
}

static void test_ui_mutes_scenes_rec_sel(void) {
    s1_mixer_t mix;
    s1_sched_t sched;
    s1_ui_t ui;
    s1_sys_status_t sys;
    s1_input_t in;
    s1_ui_actions_t act;
    s1_leds_t leds;

    s1_mixer_init(&mix);
    s1_sched_init(&sched, S1_POLL_BULK_EMU);
    s1_ui_init(&ui);
    memset(&sys, 0, sizeof(sys));
    s1_mixer_set_channel_source(&mix, 0u, true, 44100u);
    s1_mixer_set_channel_source(&mix, 1u, true, 44100u);

    /* 1. Direct CH1..CH4 Mute black keys (D#4..A#4) without changing scope */
    memset(&in, 0, sizeof(in));
    in.keys = (1u << s1_mute_black_keys[1]);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 100u, &act);
    assert(mix.ch[1].mute == 1u && ui.selected_ch == -1);
    s1_ui_compute_leds(&ui, &mix, 100u, &leds);
    assert(leds.key[s1_mute_black_keys[0]] == 1u);
    assert(leds.key[s1_mute_black_keys[1]] == 2u);
    assert(leds.key[s1_mute_black_keys[2]] == 0u);

    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 120u, &act);
    in.keys = (1u << s1_mute_black_keys[1]);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 140u, &act);
    assert(mix.ch[1].mute == 0u);
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 160u, &act);

    /* 2. Quick Mix/FX Scenes (C#5, D#5) */
    /* Tap empty scene slot -> stays invalid */
    in.keys = (1u << s1_scene_black_keys[0]);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 180u, &act);
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 220u, &act);
    assert(ui.scenes[0].valid == 0u);
    s1_ui_compute_leds(&ui, &mix, 220u, &leds);
    assert(leds.key[s1_scene_black_keys[0]] == 0u);

    /* Configure mix & hold C#5 >= 550ms to save Scene 1 */
    mix.ch[0].level = 160u;
    mix.ch[0].pan   = -24;
    mix.ch[0].mute  = 1u;
    mix.ch[0].fx[S1_FX_LPF].p[0]  = 120u;
    mix.ch[0].fx[S1_FX_TUNE].p[0] = 200u;
    mix.ch[0].fx[S1_FX_AFB].p[0]  = 90u;
    mix.ch[0].in_cfg.pre_db       = 6;
    mix.master_trim = 180u;
    mix.master_lim  = 80u;
    mix.master_mono = 1u;
    mix.master_fx[S1_FX_ECHO].p[0] = 110u;
    mix.song_root   = 5u;
    mix.bpm         = 132u;

    in.keys = (1u << s1_scene_black_keys[0]);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 300u, &act);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 300u + S1_LONG_PRESS_MS, &act);
    assert(ui.scenes[0].valid == 1u && ui.active_scene == 0);
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 900u, &act);
    s1_ui_compute_leds(&ui, &mix, 900u, &leds);
    assert(leds.key[s1_scene_black_keys[0]] == 2u);

    /* Mutate mix (including protected AFB, Input Strip, BPM) -> Scene 1 LED dims to 1 */
    mix.ch[0].level = 80u;
    mix.ch[0].pan   = 16;
    mix.ch[0].mute  = 0u;
    mix.ch[0].fx[S1_FX_LPF].p[0]  = 0u;
    mix.ch[0].fx[S1_FX_TUNE].p[0] = 0u;
    mix.ch[0].fx[S1_FX_AFB].p[0]  = 150u;
    mix.ch[0].in_cfg.pre_db       = 12;
    mix.master_trim = 100u;
    mix.master_lim  = 0u;
    mix.master_mono = 0u;
    mix.master_fx[S1_FX_ECHO].p[0] = 0u;
    mix.song_root   = 0u;
    mix.bpm         = 95u;
    s1_ui_compute_leds(&ui, &mix, 920u, &leds);
    assert(leds.key[s1_scene_black_keys[0]] == 1u);

    /* Save Scene 2 on D#5 */
    in.keys = (1u << s1_scene_black_keys[1]);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1000u, &act);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1000u + S1_LONG_PRESS_MS, &act);
    assert(ui.scenes[1].valid == 1u && ui.active_scene == 1);
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1600u, &act);
    s1_ui_compute_leds(&ui, &mix, 1600u, &leds);
    assert(leds.key[s1_scene_black_keys[1]] == 2u && leds.key[s1_scene_black_keys[0]] == 1u);

    /* Short tap C#5 -> recalls Scene 1, preserves AFB, Input Strip, and BPM */
    in.keys = (1u << s1_scene_black_keys[0]);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1650u, &act);
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1700u, &act);
    assert(ui.active_scene == 0);
    assert(mix.ch[0].level == 160u && mix.ch[0].pan == -24 && mix.ch[0].mute == 1u);
    assert(mix.ch[0].fx[S1_FX_LPF].p[0] == 120u && mix.ch[0].fx[S1_FX_TUNE].p[0] == 200u);
    assert(mix.master_trim == 180u && mix.master_lim == 80u && mix.master_mono == 1u);
    assert(mix.master_fx[S1_FX_ECHO].p[0] == 110u && mix.song_root == 5u);
    assert(mix.ch[0].fx[S1_FX_AFB].p[0] == 150u && mix.ch[0].in_cfg.pre_db == 12 && mix.bpm == 95u);
    s1_ui_compute_leds(&ui, &mix, 1700u, &leds);
    assert(leds.key[s1_scene_black_keys[0]] == 2u && leds.key[s1_scene_black_keys[1]] == 1u);

    /* Hold REC + tap C#5 clears Scene 1 and suppresses REC reset even past 550ms */
    in.buttons = (1u << S1_BTN_REC);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1800u, &act);
    in.keys = (1u << s1_scene_black_keys[0]);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1850u, &act);
    in.keys = 0u;
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1850u + S1_LONG_PRESS_MS + 50u, &act);
    assert(ui.scenes[0].valid == 0u && mix.master_trim == 180u);
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 2500u, &act);
    s1_ui_compute_leds(&ui, &mix, 2500u, &leds);
    assert(leds.key[s1_scene_black_keys[0]] == 0u);

    /* Vocoder mode ignores mute & scene black keys and turns their LEDs off */
    in.buttons = (1u << S1_BTN_LFO);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 2550u, &act);
    assert(ui.k_mode == S1_KMODE_VOC);
    memset(&in, 0, sizeof(in));
    in.keys = (1u << s1_mute_black_keys[0]) | (1u << s1_scene_black_keys[1]);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 2570u, &act);
    assert(mix.ch[0].mute == 1u && mix.ch[0].level == 160u);
    s1_ui_compute_leds(&ui, &mix, 2570u, &leds);
    assert(leds.key[s1_mute_black_keys[0]] == 0u && leds.key[s1_scene_black_keys[1]] == 0u);
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 2580u, &act);
    in.buttons = (1u << S1_BTN_LFO);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 2590u, &act);
    assert(ui.k_mode != S1_KMODE_VOC);

    /* 3. REC long-press guard: short taps do not reset Master or Channel; >= 550ms resets */
    ui.selected_ch = -1;
    memset(&in, 0, sizeof(in));
    in.buttons = (1u << S1_BTN_REC);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 2700u, &act);
    s1_ui_compute_leds(&ui, &mix, 2700u, &leds);
    assert(leds.btn[S1_BTN_REC] == 2u);
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 2800u, &act);
    assert(mix.master_trim == 180u && mix.master_fx[S1_FX_ECHO].p[0] == 110u);

    ui.selected_ch = 0;
    in.buttons = (1u << S1_BTN_REC);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 2900u, &act);
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 3000u, &act);
    assert(mix.ch[0].level == 160u && mix.ch[0].fx[S1_FX_LPF].p[0] == 120u);

    in.buttons = (1u << S1_BTN_REC);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 3100u, &act);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 3100u + S1_LONG_PRESS_MS, &act);
    assert(mix.ch[0].level == 200u && mix.ch[0].fx[S1_FX_LPF].p[0] == 0u);
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 3700u, &act);

    ui.selected_ch = -1;
    in.buttons = (1u << S1_BTN_REC);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 3800u, &act);
    assert(strcmp(ui.hud_msg, "HOLD REC: RST...") == 0);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 3800u + S1_LONG_PRESS_MS, &act);
    assert(strcmp(ui.hud_msg, "MASTER RESET") == 0);
    assert(mix.master_trim == 200u && mix.master_fx[S1_FX_ECHO].p[0] == 0u &&
           mix.master_lim == 0u && mix.master_mono == 0u);
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 4400u, &act);

    /* 3b. Rolling 4-tap average Tap Tempo (520, 480, 500 ms -> avg 500 ms -> 120 BPM) & stale-gap reset */
    mix.bpm = 90u;
    const uint32_t tap_ts[4] = { 10000u, 10520u, 11000u, 11500u };
    for (int t = 0; t < 4; t++) {
        in.buttons = (1u << S1_BTN_ARP);
        s1_ui_process_input(&ui, &in, &mix, &sched, &sys, tap_ts[t], &act);
        in.buttons = 0u;
        s1_ui_process_input(&ui, &in, &mix, &sched, &sys, tap_ts[t] + 10u, &act);
    }
    assert(mix.bpm == 120u);
    /* Gap > 1500 ms resets rolling history */
    in.buttons = (1u << S1_BTN_ARP);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 14000u, &act);
    in.buttons = 0u;
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 14010u, &act);
    assert(ui.tap_cnt == 0u && strcmp(ui.hud_msg, "TAP AGAIN FOR BPM") == 0);

    /* 4. SEL short-tap solo in channel scope & long-press clear-all-solos from any scope */
    ui.selected_ch = 0;
    in.buttons = (1u << S1_BTN_SEL);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 4500u, &act);
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 4560u, &act);
    assert(mix.ch[0].solo == 1u);

    ui.selected_ch = 1;
    in.buttons = (1u << S1_BTN_SEL);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 4600u, &act);
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 4660u, &act);
    assert(mix.ch[0].solo == 1u && mix.ch[1].solo == 1u);

    /* Long-press SEL while in CH2 scope clears all solos and does not re-toggle on release */
    in.buttons = (1u << S1_BTN_SEL);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 4700u, &act);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 4700u + S1_LONG_PRESS_MS, &act);
    assert(mix.ch[0].solo == 0u && mix.ch[1].solo == 0u);
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 5300u, &act);
    assert(mix.ch[0].solo == 0u && mix.ch[1].solo == 0u);

    /* Master scope SEL clears solos immediately on press */
    mix.ch[0].solo = 1u;
    ui.selected_ch = -1;
    in.buttons = (1u << S1_BTN_SEL);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 5400u, &act);
    assert(mix.ch[0].solo == 0u);
}

static void test_mixer_peak_hold_clip_and_slew(void) {
    static s1_mixer_t mix;
    static int32_t out[256 * 2];
    s1_mixer_init(&mix);
    s1_mixer_set_channel_source(&mix, 0u, true, 44100u);

    /* 1. Peak hold captures peak, holds for 30 meter ticks, then decays */
    push_const_pcm16(&mix, 0u, 16000, 12000, 600u, 2u);
    s1_mixer_render(&mix, out, 256u);
    assert(mix.ch[0].peak_l >= 15000u && mix.ch[0].peak_r >= 11000u);
    assert(mix.ch[0].clip == 0u);

    s1_mixer_meter_tick(&mix);
    uint16_t h_l = mix.ch[0].peak_hold_l;
    uint16_t mh_l = mix.master_hold_l;
    assert(h_l >= 15000u && mh_l > 0u);
    for (int i = 0; i < 30; i++) s1_mixer_meter_tick(&mix);
    assert(mix.ch[0].peak_hold_l == h_l);
    s1_mixer_meter_tick(&mix);
    assert(mix.ch[0].peak_hold_l < h_l);

    /* 2. Per-channel clip triggers on near-full-scale signal and decays in meter_tick */
    push_const_pcm16(&mix, 0u, 32700, 32700, 512u, 2u);
    s1_mixer_render(&mix, out, 256u);
    s1_mixer_render(&mix, out, 256u);
    assert(mix.ch[0].clip == 15u);
    for (int i = 0; i < 15; i++) s1_mixer_meter_tick(&mix);
    assert(mix.ch[0].clip == 0u);

    /* 3. Mute slews gain smoothly down instead of hard-dropping to 0 on sample 0 */
    push_const_pcm16(&mix, 0u, 16000, 16000, 600u, 2u);
    s1_mixer_render(&mix, out, 256u);
    mix.ch[0].mute = 1u;
    push_const_pcm16(&mix, 0u, 16000, 16000, 600u, 2u);
    s1_mixer_render(&mix, out, 256u);
    assert(out[0] != 0); /* first sample ramps down rather than snapping to 0 */
    for (int b = 0; b < 4; b++) {
        push_const_pcm16(&mix, 0u, 16000, 16000, 300u, 2u);
        s1_mixer_render(&mix, out, 256u);
    }
    assert(mix.ch[0].cur_gl == 0 && mix.ch[0].cur_gr == 0);
    assert(out[255 * 2] == 0);
}

static void push_sine_pcm16(s1_mixer_t *m, uint8_t ch, uint32_t hz, int32_t amp, uint32_t frames) {
    uint8_t buf[256];
    uint32_t ph = 0u;
    uint32_t inc = (uint32_t)(((uint64_t)hz << 32) / 44100ULL);
    while (frames > 0u) {
        uint32_t chunk = (frames > 64u) ? 64u : frames;
        for (uint32_t i = 0; i < chunk; i++) {
            ph += inc;
            /* Simple triangle approximation is fine for spectral separation (low vs high) */
            int32_t q = (int32_t)(ph >> 16);
            int32_t tri = (q < 32768) ? (q - 16384) : (49152 - q);
            int16_t s = (int16_t)((tri * amp) >> 14);
            buf[i * 4u + 0u] = (uint8_t)(s & 0xFF);
            buf[i * 4u + 1u] = (uint8_t)((s >> 8) & 0xFF);
            buf[i * 4u + 2u] = buf[i * 4u + 0u];
            buf[i * 4u + 3u] = buf[i * 4u + 1u];
        }
        s1_mixer_push_pcm(m, ch, buf, chunk * 4u, 2u, 2u);
        frames -= chunk;
    }
}

static void test_mixer_eq_and_ducker(void) {
    static s1_mixer_t mix;
    static int32_t out[256 * 2];
    s1_mixer_init(&mix);
    s1_mixer_set_channel_source(&mix, 0u, true, 44100u);
    s1_mixer_set_channel_source(&mix, 1u, true, 44100u);

    /* 1. Channel 3-Band EQ: low boost amplifies 80 Hz; high cut attenuates 8 kHz */
    mix.ch[0].eq.low_db = +12;
    mix.ch[0].eq.hi_db  = -12;
    push_sine_pcm16(&mix, 0u, 80u, 4000, 768u);
    s1_mixer_render(&mix, out, 256u);
    s1_mixer_render(&mix, out, 256u);
    uint16_t low_pk = mix.ch[0].peak_l;

    s1_mixer_set_channel_source(&mix, 0u, true, 44100u);
    push_sine_pcm16(&mix, 0u, 8000u, 4000, 768u);
    s1_mixer_render(&mix, out, 256u);
    s1_mixer_render(&mix, out, 256u);
    uint16_t hi_pk = mix.ch[0].peak_l;
    assert(low_pk > 7000u && hi_pk < 2500u && low_pk > hi_pk * 3u);

    /* Mid EQ boost at 1.1 kHz increases 1 kHz peak vs flat */
    s1_mixer_reset_eq(&mix.ch[0].eq);
    s1_mixer_set_channel_source(&mix, 0u, true, 44100u);
    push_sine_pcm16(&mix, 0u, 1050u, 4000, 768u);
    s1_mixer_render(&mix, out, 256u);
    uint16_t flat_mid = mix.ch[0].peak_l;
    mix.ch[0].eq.mid_db = +12;
    mix.ch[0].eq.mid_frq = 128u;
    push_sine_pcm16(&mix, 0u, 1050u, 4000, 768u);
    s1_mixer_render(&mix, out, 256u);
    s1_mixer_render(&mix, out, 256u);
    assert(mix.ch[0].peak_l > flat_mid + 2000u);

    /* 2. Master Talkover Ducker: CH1 signal ducks CH2, leaves CH1 untouched, recovers on silence */
    s1_mixer_init(&mix);
    s1_mixer_set_channel_source(&mix, 0u, true, 44100u);
    s1_mixer_set_channel_source(&mix, 1u, true, 44100u);
    mix.duck.src    = 1u; /* CH1 keys the ducker */
    mix.duck.depth  = 255u;
    mix.duck.thresh = 160u;
    mix.duck.rel    = 0u; /* fast recovery */
    for (int b = 0; b < 14; b++) {
        push_const_pcm16(&mix, 0u, 18000, 18000, (b == 0) ? 768u : 256u, 2u);
        push_const_pcm16(&mix, 1u, 10000, 10000, (b == 0) ? 768u : 256u, 2u);
        s1_mixer_render(&mix, out, 256u);
        if (b < 13) s1_mixer_meter_tick(&mix);
    }
    assert(mix.duck_active == 1u);
    assert(mix.ch[0].peak_l > 16000u); /* trigger CH1 stays full */
    assert(mix.ch[1].peak_l < 3000u);  /* ducked CH2 attenuated strongly */

    for (int b = 0; b < 24; b++) {
        push_const_pcm16(&mix, 0u, 0, 0, 256u, 2u);
        push_const_pcm16(&mix, 1u, 10000, 10000, 256u, 2u);
        s1_mixer_render(&mix, out, 256u);
        if (b < 23) s1_mixer_meter_tick(&mix);
    }
    assert(mix.duck_active == 0u && mix.ch[1].peak_l > 9000u);

    /* 3. Flash store round-trip for channel EQ, Master EQ, and Master Ducker */
    mock_flash_t mf;
    memset(mf.mem, 0xFF, sizeof(mf.mem));
    mf.erase_calls = mf.write_calls = mf.before_erase_calls = mf.lock_depth = 0u;
    s1_store_io_t io = {
        .read         = mock_fl_read,
        .erase4k      = mock_fl_erase4k,
        .write        = mock_fl_write,
        .before_write = mock_fl_before_write,
        .after_write  = mock_fl_after_write,
        .before_erase = mock_fl_before_erase,
        .ctx          = &mf,
    };
    s1_store_t st;
    s1_sched_t sched;
    s1_sched_init(&sched, S1_POLL_BULK_EMU);
    s1_ch_cfg_t c0 = { .addr = 2u, .ep = 1u, .interval = 1u, .channels = 2u, .subframe = 2u, .mps = 192u, .rate = 44100u, .hub_port = 1u, .dev_id = 0x1122334455667788ULL };
    s1_sched_set_slot(&sched, 0u, &c0);
    s1_mixer_init(&mix);
    s1_mixer_set_channel_source(&mix, 0u, true, 44100u);
    mix.ch[0].eq.low_db = -4; mix.ch[0].eq.mid_db = 5; mix.ch[0].eq.hi_db = 7; mix.ch[0].eq.mid_frq = 64u;
    mix.master_eq.low_db = 3; mix.master_eq.mid_db = -2; mix.master_eq.hi_db = 4; mix.master_eq.mid_frq = 192u;
    mix.duck.src = 1u; mix.duck.depth = 200u; mix.duck.thresh = 110u; mix.duck.rel = 80u;
    s1_store_init(&st, &io);
    s1_store_capture_all(&st, &mix, &sched);
    assert(s1_store_save(&st) == 0);

    s1_mixer_t mix2;
    s1_store_t st2;
    s1_mixer_init(&mix2);
    s1_store_init(&st2, &io);
    assert(s1_store_load(&st2));
    s1_store_apply_master(&st2, &mix2);
    assert(s1_store_apply_channel(&st2, &mix2, 0u, sched.cfg[0].dev_id));
    assert(mix2.ch[0].eq.low_db == -4 && mix2.ch[0].eq.mid_db == 5 &&
           mix2.ch[0].eq.hi_db == 7 && mix2.ch[0].eq.mid_frq == 64u);
    assert(mix2.master_eq.low_db == 3 && mix2.master_eq.mid_db == -2 &&
           mix2.master_eq.hi_db == 4 && mix2.master_eq.mid_frq == 192u);
    assert(mix2.duck.src == 1u && mix2.duck.depth == 200u &&
           mix2.duck.thresh == 110u && mix2.duck.rel == 80u);

    /* 4. s1_proto apply & snapshot pack for EQ + Ducker */
    s1_param_evt_t ev = { .scope = 0, .group = S1_PG_EQ, .slot = 0, .param = S1_P_EQ_LOW, .val = -6 };
    assert(s1_proto_apply_param(&mix2, NULL, &ev, 0u, NULL));
    ev.scope = S1_SCOPE_MASTER; ev.group = S1_PG_DUCK; ev.param = S1_P_DUCK_SRC; ev.val = 2;
    assert(s1_proto_apply_param(&mix2, NULL, &ev, 0u, NULL));
    uint8_t snap[S1_PKT_CH_SNAP_LEN];
    assert(s1_proto_pack_ch_snapshot(snap, 0u, &mix2, &sched) == S1_PKT_CH_SNAP_LEN);
    assert((int8_t)snap[90] == -6);
    assert(s1_proto_pack_master_snapshot(snap, &mix2, &sched, NULL, 0u, 1u) == S1_PKT_MST_SNAP_LEN);
    assert(snap[22] == 2u);
}

static void test_fx_bypass_and_master_fade(void) {
    static s1_mixer_t mix;
    static int32_t out[256 * 2];
    s1_sched_t sched;
    s1_ui_t ui;
    s1_sys_status_t sys;
    s1_input_t in;
    s1_ui_actions_t act;
    s1_leds_t leds;

    s1_mixer_init(&mix);
    s1_sched_init(&sched, S1_POLL_BULK_EMU);
    s1_ui_init(&ui);
    memset(&sys, 0, sizeof(sys));
    s1_mixer_set_channel_source(&mix, 0u, true, 44100u);

    /* 1. OCT- tap latches FX bypass; hold >= 350ms peeks and snaps back */
    ui.selected_ch = 0;
    memset(&in, 0, sizeof(in));
    in.buttons = (1u << S1_BTN_OCT_M);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 100u, &act);
    assert(mix.ch[0].fx_bypass == 1u);
    s1_ui_compute_leds(&ui, &mix, 100u, &leds);
    assert(leds.btn[S1_BTN_OCT_M] == 2u);
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 200u, &act); /* short tap -> stays bypassed */
    assert(mix.ch[0].fx_bypass == 1u);

    in.buttons = (1u << S1_BTN_OCT_M);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 300u, &act);
    assert(mix.ch[0].fx_bypass == 0u);
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 300u + S1_BK_HOLD_MS, &act); /* long hold -> snaps back to 1 */
    assert(mix.ch[0].fx_bypass == 1u);

    /* 2. DSP: creative FX (KILL) bypassed while Anti-Feedback (AFB gate) stays active */
    mix.ch[0].fx[S1_FX_KILL].p[0] = 255u;
    mix.ch[0].fx[S1_FX_KILL].p[1] = 0u; /* FULL kill */
    push_const_pcm16(&mix, 0u, 8000, 8000, 768u, 2u);
    s1_mixer_render(&mix, out, 256u);
    assert((out[255 * 2] >> 8) > 7000); /* KILL bypassed */

    mix.ch[0].fx[S1_FX_AFB].p[0] = 255u;
    mix.ch[0].fx[S1_FX_AFB].p[1] = 255u; /* high gate threshold */
    push_const_pcm16(&mix, 0u, 100, 100, 768u, 2u);
    for (int b = 0; b < 4; b++) s1_mixer_render(&mix, out, 256u);
    assert((out[255 * 2] >> 8) < 20); /* AFB still gates quiet signal even during fx_bypass */
    mix.ch[0].fx[S1_FX_AFB].p[0] = 0u;

    /* Master FX bypass */
    mix.master_fx[S1_FX_KILL].p[0] = 255u;
    mix.master_fx[S1_FX_KILL].p[1] = 0u;
    mix.master_fx_bypass = 1u;
    push_const_pcm16(&mix, 0u, 8000, 8000, 768u, 2u);
    s1_mixer_render(&mix, out, 256u);
    assert((out[255 * 2] >> 8) > 7000);
    mix.master_fx_bypass = 0u;
    mix.master_fx[S1_FX_KILL].p[0] = 0u;

    /* 3. OCT+ smooth Master Fade Out & Fade In */
    ui.selected_ch = -1;
    in.buttons = (1u << S1_BTN_OCT_P);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 800u, &act);
    assert(mix.master_fade_out == 1u);
    memset(&in, 0, sizeof(in));
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 820u, &act);

    push_const_pcm16(&mix, 0u, 8000, 8000, 512u, 2u);
    s1_mixer_render(&mix, out, 256u);
    assert(mix.master_fade_q20 > 0 && mix.master_fade_q20 < (1 << 20));
    s1_ui_compute_leds(&ui, &mix, 0u, &leds);
    assert(leds.btn[S1_BTN_OCT_P] == 2u);
    s1_ui_compute_leds(&ui, &mix, 250u, &leds);
    assert(leds.btn[S1_BTN_OCT_P] == 1u);

    for (int b = 0; b < 520; b++) {
        push_const_pcm16(&mix, 0u, 8000, 8000, 256u, 2u);
        s1_mixer_render(&mix, out, 256u);
    }
    assert(mix.master_fade_q20 == 0 && out[255 * 2] == 0);
    s1_ui_compute_leds(&ui, &mix, 250u, &leds);
    assert(leds.btn[S1_BTN_OCT_P] == 2u);

    /* Fade back in */
    in.buttons = (1u << S1_BTN_OCT_P);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1000u, &act);
    assert(mix.master_fade_out == 0u);
    for (int b = 0; b < 520; b++) {
        push_const_pcm16(&mix, 0u, 8000, 8000, 256u, 2u);
        s1_mixer_render(&mix, out, 256u);
    }
    assert(mix.master_fade_q20 == (1 << 20) && (out[255 * 2] >> 8) > 7000);

    /* 4. Protocol apply & snapshot flags */
    s1_param_evt_t ev = { .scope = 0, .group = S1_PG_STRIP, .slot = 0, .param = S1_P_STRIP_FX_BYP, .val = 0 };
    assert(s1_proto_apply_param(&mix, NULL, &ev, 0u, NULL));
    assert(mix.ch[0].fx_bypass == 0u);
    ev.scope = S1_SCOPE_MASTER; ev.param = S1_P_MST_FADE; ev.val = 1;
    assert(s1_proto_apply_param(&mix, NULL, &ev, 0u, NULL));
    assert(mix.master_fade_out == 1u);
    uint8_t snap[S1_PKT_CH_SNAP_LEN];
    assert(s1_proto_pack_master_snapshot(snap, &mix, &sched, &sys, 0u, 1u) == S1_PKT_MST_SNAP_LEN);
    assert((snap[5] & 0x80u) != 0u);
}

typedef struct {
    uint8_t  sec[S1_STORE_SECTOR_SIZE];
    uint32_t erases;
    uint32_t writes;
    uint32_t lock_depth;
} sc_mock_flash_t;

static int sc_fl_read(uint32_t off, uint8_t *dst, uint32_t len, void *ctx) {
    const sc_mock_flash_t *mf = (const sc_mock_flash_t *)ctx;
    if (off < S1_SCENE_SEC || off + len > S1_SCENE_SEC + S1_STORE_SECTOR_SIZE) return -1;
    memcpy(dst, mf->sec + (off - S1_SCENE_SEC), len);
    return 0;
}

static int sc_fl_erase4k(uint32_t off, void *ctx) {
    sc_mock_flash_t *mf = (sc_mock_flash_t *)ctx;
    if (off != S1_SCENE_SEC || mf->lock_depth != 1u) return -1;
    memset(mf->sec, 0xFF, S1_STORE_SECTOR_SIZE);
    mf->erases++;
    return 0;
}

static int sc_fl_write(uint32_t off, const uint8_t *src, uint32_t len, void *ctx) {
    sc_mock_flash_t *mf = (sc_mock_flash_t *)ctx;
    if (off < S1_SCENE_SEC || off + len > S1_SCENE_SEC + S1_STORE_SECTOR_SIZE) return -1;
    if (mf->lock_depth != 1u) return -1;
    for (uint32_t i = 0; i < len; i++) {
        mf->sec[(off - S1_SCENE_SEC) + i] &= src[i];
    }
    mf->writes++;
    return 0;
}

static void sc_fl_before(void *ctx) { ((sc_mock_flash_t *)ctx)->lock_depth++; }
static void sc_fl_after(void *ctx)  { ((sc_mock_flash_t *)ctx)->lock_depth--; }

static void test_store_scene_persistence_and_tuner(void) {
    /* 1. Flash-persisted Quick Mix scenes at S1_SCENE_SEC (0x0FC000) */
    sc_mock_flash_t cf;
    memset(&cf, 0xFF, sizeof(cf));
    cf.erases = 0u; cf.writes = 0u; cf.lock_depth = 0u;

    const s1_store_io_t io = {
        .read         = sc_fl_read,
        .erase4k      = sc_fl_erase4k,
        .write        = sc_fl_write,
        .before_write = sc_fl_before,
        .after_write  = sc_fl_after,
        .before_erase = NULL,
        .ctx          = &cf
    };
    s1_store_t st;
    s1_store_init(&st, &io);
    s1_scene_t loaded[S1_SCENE_COUNT];
    assert(!s1_store_load_scenes(&st, loaded));

    s1_scene_t sc[S1_SCENE_COUNT];
    memset(sc, 0, sizeof(sc));
    sc[0].valid        = 1u;
    sc[0].master_trim  = 180u;
    sc[0].master_pan   = -12;
    sc[0].song_root    = 4u;
    sc[0].song_scale   = S1_VOC_SCL_MIN;
    sc[0].low_db       = 3;
    sc[0].mid_db       = -4;
    sc[0].hi_db        = 6;
    sc[0].mid_frq      = 96u;
    sc[0].master_fx[S1_FX_ECHO][0] = 75u;
    sc[0].ch[0].level  = 210u;
    sc[0].ch[0].low_db = -6;
    sc[0].ch[1].mute   = 1u;
    sc[1].valid        = 1u;
    sc[1].master_trim  = 220u;
    sc[1].ch[2].solo   = 1u;

    /* First 4 saves append across already-erased slots 0..3 with 0 erases */
    for (uint8_t k = 0u; k < S1_SCENE_SLOTS_PER_SEC; k++) {
        sc[0].master_trim = (uint8_t)(180u + k);
        assert(s1_store_save_scenes(&st, sc) == 0);
        assert(st.scene_valid == 1u);
        assert(st.scene_slot == k);
        assert(st.scene_seq == (uint32_t)(k + 1u));
        assert(cf.erases == 0u);
        assert(cf.lock_depth == 0u);
    }

    /* 5th save wraps to slot 0 and erases once */
    sc[0].master_trim = 199u;
    assert(s1_store_save_scenes(&st, sc) == 0);
    assert(cf.erases == 1u);
    assert(st.scene_slot == 0u);
    assert(st.scene_seq == 5u);
    assert(st.scene_dirty == 0u);

    /* Reload on a fresh s1_store_t recovers exact scene state */
    s1_store_t st2;
    s1_store_init(&st2, &io);
    assert(s1_store_load_scenes(&st2, loaded));
    assert(st2.scene_seq == 5u && st2.scene_slot == 0u);
    assert(loaded[0].valid == 1u && loaded[0].master_trim == 199u && loaded[0].master_pan == -12);
    assert(loaded[0].low_db == 3 && loaded[0].mid_db == -4 && loaded[0].hi_db == 6);
    assert(loaded[0].ch[0].level == 210u && loaded[0].ch[0].low_db == -6 && loaded[0].ch[1].mute == 1u);
    assert(loaded[1].valid == 1u && loaded[1].master_trim == 220u && loaded[1].ch[2].solo == 1u);

    /* Poll dirty flag includes scene_dirty */
    s1_mixer_t mix;
    s1_sched_t sched;
    s1_mixer_init(&mix);
    s1_sched_init(&sched, S1_POLL_BULK_EMU);
    s1_store_mark_clean(&st2, &mix, &sched);
    assert(!s1_store_poll_dirty(&st2, &mix, &sched));
    st2.scene_dirty = 1u;
    assert(s1_store_poll_dirty(&st2, &mix, &sched));
    assert(st2.dirty == 1u);

    /* Corrupted CRC rejects slot 0 */
    cf.sec[20] ^= 0x55u;
    assert(!s1_store_load_scenes(&st2, loaded));

    /* 2. Dry chromatic tuner (TN focused, MIX=0%, live and muted silent tuning) */
    s1_mixer_init(&mix);
    s1_mixer_set_channel_source(&mix, 0u, true, S1_DAC_RATE);
    mix.ch[0].level = 200u;
    mix.master_vol  = 200u;
    mix.ch[0].fx[S1_FX_TUNE].p[0] = 0u; /* Dry tuner */

    s1_ui_t ui;
    s1_ui_init(&ui);
    ui.selected_ch = 0;
    ui.k_mode      = S1_KMODE_FX;
    ui.focused_fx  = S1_FX_TUNE;
    s1_input_t in;
    memset(&in, 0, sizeof(in));
    s1_sys_status_t sys;
    memset(&sys, 0, sizeof(sys));
    s1_ui_actions_t act;
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 100u, &act);
    assert(mix.tuner_ch == 0);

    /* Push 440.0 Hz tone (A4 = MIDI 69) across multiple render blocks */
    uint32_t ph = 0u;
    int16_t pcm[256 * 2];
    int32_t out[256 * 2];
    for (int b = 0; b < 16; b++) {
        for (uint32_t i = 0u; i < 256u; i++) {
            int16_t s = (int16_t)gen_tri_sample(&ph, 4400u, 12000);
            pcm[i * 2u]      = s;
            pcm[i * 2u + 1u] = s;
        }
        s1_mixer_push_pcm(&mix, 0u, (const uint8_t *)pcm, (uint32_t)sizeof(pcm), 2u, 2u);
        s1_mixer_render(&mix, out, 256u);
    }
    assert(mix.ch[0].at_st.voiced == 1u);
    assert(mix.ch[0].at_st.last_target_midi == 69u);
    assert(mix.ch[0].at_st.last_cents >= -5 && mix.ch[0].at_st.last_cents <= 5);
    /* Audio still passes through when unmuted */
    int32_t max_live = 0;
    for (int i = 0; i < 256 * 2; i++) {
        int32_t a = (out[i] < 0) ? -out[i] : out[i];
        if (a > max_live) max_live = a;
    }
    assert(max_live > (3000 << 8));

    /* Protocol METERS packet encodes live tuner telemetry on bytes 26..29 */
    uint8_t mpkt[S1_PKT_METERS_LEN];
    assert(s1_proto_pack_meters(mpkt, 7u, &mix, &ui, &sys) == S1_PKT_METERS_LEN);
    assert(mpkt[26] == 1u && mpkt[27] == 1u && mpkt[28] == 69u);
    assert((int8_t)mpkt[29] >= -5 && (int8_t)mpkt[29] <= 5);

    /* UI strip renders dry TUNER A4 readout + visual pitch needle bar */
    static uint16_t fb[320 * 240];
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 120u);
    {
        bool found_needle = false;
        for (int x = 10; x < 54; x++) {
            if (fb[184 * S1_FB_W + x] == s1_rgb(40, 220, 175)) { found_needle = true; break; }
        }
        assert(found_needle);
    }

    /* Silent tuning: mute CH1, let gain slew settle to 0, reset voiced, feed A4 again */
    mix.ch[0].mute = 1u;
    mix.ch[0].cur_gl = 0;
    mix.ch[0].cur_gr = 0;
    mix.ch[0].at_st.voiced = 0u;
    mix.ch[0].at_st.last_target_midi = 0u;
    for (int b = 0; b < 16; b++) {
        for (uint32_t i = 0u; i < 256u; i++) {
            int16_t s = (int16_t)gen_tri_sample(&ph, 4400u, 12000);
            pcm[i * 2u]      = s;
            pcm[i * 2u + 1u] = s;
        }
        s1_mixer_push_pcm(&mix, 0u, (const uint8_t *)pcm, (uint32_t)sizeof(pcm), 2u, 2u);
        s1_mixer_render(&mix, out, 256u);
    }
    for (int i = 0; i < 256 * 2; i++) {
        assert(out[i] == 0);
    }
    assert(mix.ch[0].at_st.voiced == 1u);
    assert(mix.ch[0].at_st.last_target_midi == 69u);
    assert(mix.ch[0].at_st.last_cents >= -5 && mix.ch[0].at_st.last_cents <= 5);
}

static void test_autotune_choir_smoothness_and_resampler(void) {
    static s1_at_state_t st;
    static s1_at_scratch_t scr;
    s1_voc_snap_t voc = {
        .mix = 255u, .carrier = 0u, .root = 0u, .scale = S1_VOC_SCL_MAJ,
        .chord = 0u, .release = 0u, .key_ovr = 0u, .octave = 0, .formant = 128u
    };
    const uint8_t params[4] = { 255u, 38u, 64u, 96u };
    int32_t bl[64], br[64];

    /* 1. Steady 226 Hz (+47 cents sharp of A3=220 Hz): 0 zig-zags, low step jump, pitch shifts down */
    s1_at_reset_state(&st);
    uint32_t ph = 0u;
    int32_t prev_y = 0, prev_d = 0, prev2_d = 0, prev_in = 0;
    int32_t max_jump = 0;
    uint32_t zigzags = 0u, zc_in = 0u, zc_out = 0u;
    for (uint32_t blk = 0u; blk < 400u; blk++) {
        for (uint32_t i = 0u; i < 64u; i++) {
            int32_t s = gen_tri_sample(&ph, 2260u, 12000);
            bl[i] = s;
            br[i] = s;
            if (blk >= 50u && prev_in <= 0 && s > 0) zc_in++;
            prev_in = s;
        }
        s1_at_process_block(&st, &scr, params, &voc, bl, br, 64u);
        for (uint32_t i = 0u; i < 64u; i++) {
            int32_t d = bl[i] - prev_y;
            int32_t ad = (d < 0) ? -d : d;
            if (blk >= 50u) {
                if (ad > max_jump) max_jump = ad;
                if ((d > 50 && prev_d < -50 && prev2_d > 50) ||
                    (d < -50 && prev_d > 50 && prev2_d < -50)) zigzags++;
                if (prev_y <= 0 && bl[i] > 0) zc_out++;
            }
            prev2_d = prev_d;
            prev_d = d;
            prev_y = bl[i];
        }
    }
    assert(st.voiced == 1u && st.last_target_midi == 57u);
    assert(zigzags == 0u);
    assert(max_jump < 800);
    assert(zc_out < zc_in); /* shifted down from 226 Hz toward 220 Hz */

    /* 2. Smooth pitch glide crossing shift_q8 == 0 (216 Hz -> 224 Hz): click-free */
    s1_at_reset_state(&st);
    ph = 0u; prev_y = 0; prev_d = 0; prev2_d = 0; max_jump = 0; zigzags = 0u;
    for (uint32_t blk = 0u; blk < 260u; blk++) {
        uint32_t hz_x10 = 2160u + ((blk * 80u) / 260u);
        for (uint32_t i = 0u; i < 64u; i++) {
            int32_t s = gen_tri_sample(&ph, hz_x10, 12000);
            bl[i] = s;
            br[i] = s;
        }
        s1_at_process_block(&st, &scr, params, &voc, bl, br, 64u);
        for (uint32_t i = 0u; i < 64u; i++) {
            int32_t d = bl[i] - prev_y;
            int32_t ad = (d < 0) ? -d : d;
            if (blk >= 50u) {
                if (ad > max_jump) max_jump = ad;
                if ((d > 50 && prev_d < -50 && prev2_d > 50) ||
                    (d < -50 && prev_d > 50 && prev2_d < -50)) zigzags++;
            }
            prev2_d = prev_d;
            prev_d = d;
            prev_y = bl[i];
        }
    }
    assert(zigzags == 0u);
    assert(max_jump < 800);

    /* 3. Unvoiced consonant burst passes full-bandwidth dry once wet_env_q15 settles to 0 */
    uint32_t lfsr = 0x13579BDFu;
    int32_t dry_in[64];
    for (uint32_t blk = 0u; blk < 80u; blk++) {
        for (uint32_t i = 0u; i < 64u; i++) {
            lfsr ^= lfsr << 13; lfsr ^= lfsr >> 17; lfsr ^= lfsr << 5;
            int32_t nz = (int32_t)(int16_t)(lfsr & 0xFFFFu) >> 3;
            int32_t s = ((i & 1u) ? 2500 : -2500) + nz; /* high-freq sibilant */
            dry_in[i] = s;
            bl[i] = s;
            br[i] = s;
        }
        s1_at_process_block(&st, &scr, params, &voc, bl, br, 64u);
        if (blk == 79u) {
            assert(st.voiced == 0u && st.wet_env_q15 == 0);
            for (uint32_t i = 0u; i < 64u; i++) {
                assert(bl[i] == dry_in[i] && br[i] == dry_in[i]);
            }
        }
    }

    /* 4. Choir + Auto-Tune stacked block has causal half-tick smoothness (0 zig-zags) */
    static s1_cho_state_t cho;
    s1_at_reset_state(&st);
    s1_cho_reset_state(&cho);
    const uint8_t cho_p[4] = { 255u, 0u, 160u, 96u }; /* UNI */
    ph = 0u; prev_y = 0; prev_d = 0; prev2_d = 0; max_jump = 0; zigzags = 0u;
    for (uint32_t blk = 0u; blk < 200u; blk++) {
        for (uint32_t i = 0u; i < 64u; i++) {
            int32_t s = gen_tri_sample(&ph, 2260u, 12000);
            bl[i] = s;
            br[i] = s;
        }
        s1_cho_process_with_at_block(&cho, &st, &scr, cho_p, params, true, &voc, bl, br, 64u);
        for (uint32_t i = 0u; i < 64u; i++) {
            int32_t d = bl[i] - prev_y;
            int32_t ad = (d < 0) ? -d : d;
            if (blk >= 50u) {
                if (ad > max_jump) max_jump = ad;
                if ((d > 50 && prev_d < -50 && prev2_d > 50) ||
                    (d < -50 && prev_d > 50 && prev2_d < -50)) zigzags++;
            }
            prev2_d = prev_d;
            prev_d = d;
            prev_y = bl[i];
        }
    }
    assert(zigzags == 0u);
    assert(max_jump < 800);

    /* 5. Mixer EMA resampler drift lock at 16 kHz and 44.1 kHz with packet-size jitter */
    static s1_mixer_t mix;
    static int32_t out[256 * 2];
    s1_mixer_init(&mix);
    s1_mixer_set_channel_source(&mix, 0u, true, 16000u);
    s1_mixer_set_channel_source(&mix, 1u, true, 44100u);
    uint32_t dac_acc = 0u;
    for (uint32_t ms = 0u; ms < 500u; ms++) {
        uint32_t n16 = (ms & 1u) ? 14u : 18u; /* +-2 frame arrival jitter @ 16 kHz */
        uint32_t n44 = (ms % 10u == 0u) ? 45u : ((ms & 1u) ? 42u : 46u);
        push_const_pcm16(&mix, 0u, 1500, 1500, n16, 1u);
        push_const_pcm16(&mix, 1u, 3000, -3000, n44, 2u);
        dac_acc += 44100u;
        while (dac_acc >= 256u * 1000u) {
            dac_acc -= 256u * 1000u;
            s1_mixer_render(&mix, out, 256u);
        }
    }
    for (uint8_t ch = 0u; ch < 2u; ch++) {
        assert(mix.ch[ch].primed == 1u);
        assert(mix.ch[ch].underruns == 0u);
        assert(mix.ch[ch].overruns == 0u);
        int32_t e = mix.ch[ch].err_ema_q4;
        if (e < 0) e = -e;
        assert(e < (64 << 4));
    }

    /* 6. Auto-Tune tracks soft Blue Yeti levels (amp = 350) and stays locked across melodic leaps */
    s1_at_reset_state(&st);
    ph = 0u;
    for (uint32_t blk = 0u; blk < 200u; blk++) {
        for (uint32_t i = 0u; i < 64u; i++) {
            int32_t s = gen_tri_sample(&ph, 2260u, 350);
            bl[i] = s;
            br[i] = s;
        }
        s1_at_process_block(&st, &scr, params, &voc, bl, br, 64u);
    }
    assert(st.voiced == 1u && st.last_target_midi == 57u);
    for (uint32_t blk = 0u; blk < 160u; blk++) {
        for (uint32_t i = 0u; i < 64u; i++) {
            int32_t s = gen_tri_sample(&ph, 3400u, 350); /* ~7 semitone leap -> E4 (MIDI 64) */
            bl[i] = s;
            br[i] = s;
        }
        s1_at_process_block(&st, &scr, params, &voc, bl, br, 64u);
    }
    assert(st.voiced == 1u && st.last_target_midi == 64u && st.wet_env_q15 > 28000);
}

static void test_midi_ctrl_and_ui(void) {
    /* 1. Engine: CHR vs SCL key mapping, octave, velocity */
    s1_midi_ctrl_t mc;
    s1_midi_ctrl_init(&mc);
    s1_midi_port_info_t infos[S1_MIDI_PORTS];
    memset(infos, 0, sizeof(infos));
    infos[0].connected = 1u; infos[0].hub_port = 1u; infos[0].dev_id = 0x1111ULL;
    memcpy(infos[0].name, "JUNO-D", 7u);
    infos[2].connected = 1u; infos[2].hub_port = 3u; infos[2].dev_id = 0x3333ULL;
    memcpy(infos[2].name, "DIGITA", 7u);
    s1_midi_ctrl_sync_ports(&mc, infos);
    assert(mc.active_port == 0u && mc.target_mask == 0x01u);

    /* Key 7 is C4 (MIDI 60) in CHR; black key 1 in SCL returns -1; white key 0 in SCL is degree 0 = F3/root */
    assert(s1_midi_ctrl_key_to_note(&mc, 0u, 7u, 0u, 0u) == 60);
    assert(s1_midi_ctrl_key_to_note(&mc, 0u, 1u, 0u, 0u) == 54);
    mc.port[0].cfg.key_mode = S1_MIDI_KEY_SCL;
    assert(s1_midi_ctrl_key_to_note(&mc, 0u, 1u, 0u, 0u) == -1);
    mc.port[0].cfg.key_mode = S1_MIDI_KEY_CHR;

    /* 2. Hold/Latch persists across target switch and releases cleanly when turned off */
    s1_midi_out_buf_t out;
    memset(&out, 0, sizeof(out));
    mc.port[0].cfg.vel = 110u;
    mc.port[0].cfg.ch  = 2u; /* Ch 3 */
    s1_midi_ctrl_toggle_hold(&mc, &out);
    assert(mc.port[0].hold_on == 1u);
    s1_midi_ctrl_handle_keys(&mc, (1u << 7), 0u, 0u, 0u, &out); /* C4 down */
    assert(out.cnt == 1u && out.evts[0].port_mask == 0x01u);
    assert(out.evts[0].ump == s1_midi_ump_note_on(0u, 2u, 60u, 110u));

    /* Switch active target to P3 while P1 keeps its held note alive */
    memset(&out, 0, sizeof(out));
    s1_midi_ctrl_select_port(&mc, 2u, &out);
    assert(mc.active_port == 2u && mc.target_mask == 0x04u);
    assert(mc.port[0].held_notes[0] == 60u);
    /* P3 receives E4 (key 11 -> 64) */
    s1_midi_ctrl_handle_keys(&mc, (1u << 11), (1u << 7), 0u, 0u, &out);
    assert(out.cnt == 1u && out.evts[0].port_mask == 0x04u);
    assert(out.evts[0].ump == s1_midi_ump_note_on(0u, 0u, 64u, 100u));

    /* Switch back to P1 and toggle Hold OFF -> Note Off for latched C4 */
    s1_midi_ctrl_select_port(&mc, 0u, &out);
    memset(&out, 0, sizeof(out));
    s1_midi_ctrl_toggle_hold(&mc, &out);
    assert(mc.port[0].hold_on == 0u && mc.port[0].held_notes[0] == 0xFFu);
    assert(out.cnt == 1u && out.evts[0].ump == s1_midi_ump_note_off(0u, 2u, 60u));

    /* 3. Layer All + MULTI bank + Program Change 120 ms debounce + Panic */
    uint8_t cmask = s1_midi_connected_mask(infos);
    assert(cmask == 0x05u);
    s1_midi_ctrl_toggle_layer_all(&mc, cmask);
    assert(mc.layer_all == 1u && mc.target_mask == 0x05u);
    memset(&out, 0, sizeof(out));
    s1_midi_ctrl_handle_keys(&mc, (1u << 7), 0u, 0u, 0u, &out); /* C4 -> P1 Ch3 + P3 Ch1 */
    assert(out.cnt == 2u);
    s1_midi_ctrl_toggle_layer_all(&mc, cmask); /* back to single active port (P1) */
    assert(mc.layer_all == 0u && mc.target_mask == 0x01u);

    mc.bank = S1_MIDI_BANK_MULTI;
    mc.port[2].cfg.multi_cc_idx = 5u; /* Bank 2, knob 2 (K2 FX/MOD) */
    memset(&out, 0, sizeof(out));
    s1_midi_ctrl_turn_cc(&mc, 2u, 3, cmask, &out, NULL, 0u);
    assert(out.cnt == 1u && out.evts[0].port_mask == 0x04u);

    /* PGM debounce: nothing before 120 ms, emits 0xC0 | ch once due */
    memset(&out, 0, sizeof(out));
    s1_midi_ctrl_turn_pgm(&mc, 4, 1000u, NULL, 0u);
    assert(mc.port[0].cfg.pgm == 4u && mc.port[0].pgm_pending == 1u);
    s1_midi_ctrl_tick(&mc, 1110u, &out);
    assert(out.cnt == 0u);
    s1_midi_ctrl_tick(&mc, 1125u, &out);
    assert(out.cnt == 1u && out.evts[0].port_mask == 0x01u);
    assert(out.evts[0].ump == s1_midi_ump_pgm(0u, 2u, 4u));

    memset(&out, 0, sizeof(out));
    s1_midi_ctrl_panic(&mc, &out);
    assert(out.cnt == 10u); /* 2 live Note-Offs + CC 123/120 across all 4 ports */
    assert(mc.port[0].live_notes[0] == 0xFFu && mc.port[2].live_notes[0] == 0xFFu);

    /* 4. UI integration: SEQ toggle + LEDs, ARP tap/hold + beat blink, SELECT vol + ALG PGM, Render */
    static s1_mixer_t mix;
    static s1_sched_t sched;
    static s1_sys_status_t sys;
    static s1_ui_t ui;
    static uint16_t fb[S1_FB_W * S1_FB_H];
    s1_mixer_init(&mix);
    s1_sched_init(&sched, S1_POLL_BULK_EMU);
    memset(&sys, 0, sizeof(sys));
    s1_ui_init(&ui);
    s1_mixer_set_channel_source(&mix, 0u, true, 48000u);
    sys.midi_ports[0] = infos[0];
    sys.midi_ports[2] = infos[2];

    s1_input_t in;
    s1_ui_actions_t act;
    s1_leds_t leds;
    memset(&in, 0, sizeof(in));

    /* Before opening MIDI screen with connected devices: SEQ LED = 1 (ready) */
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 100u, &act);
    s1_ui_compute_leds(&ui, &mix, 100u, &leds);
    assert(leds.btn[S1_BTN_SEQ] == 1u);

    /* Tap SEQ -> enters S1_SCR_MIDI (SEQ LED = 2) */
    in.buttons = (1u << S1_BTN_SEQ);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 120u, &act);
    s1_ui_compute_leds(&ui, &mix, 120u, &leds);
    assert(ui.screen == S1_SCR_MIDI && leds.btn[S1_BTN_SEQ] == 2u);
    in.buttons = 0u;
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 150u, &act);

    /* SELECT adjusts active port P1 audio level; ALGORITHM adjusts PGM */
    uint8_t prev_lvl = mix.ch[0].level;
    in.enc[S1_ENC_SELECT] = 2;
    in.enc[S1_ENC_ALGO]   = 1;
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 200u, &act);
    assert(mix.ch[0].level > prev_lvl);
    assert(ui.midi.port[0].cfg.pgm == 1u);
    in.enc[S1_ENC_SELECT] = 0;
    in.enc[S1_ENC_ALGO]   = 0;
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 330u, &act);
    assert(act.midi_out.cnt == 1u && act.midi_out.evts[0].ump == s1_midi_ump_pgm(0u, 0u, 1u));

    /* ENV held toggles Mix Levels peek; render both Mixer + MIDI screen cleanly */
    in.buttons = (1u << S1_BTN_ENV);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 360u, &act);
    assert(ui.env_held == 1u);
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 360u);
    in.buttons = 0u;
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 380u, &act);
    s1_ui_render(&ui, fb, &mix, &sched, &sys, 380u);

    /* ARP tap (< 350 ms) runs tap tempo; ARP hold (>= 350 ms) starts BPM clock & pulses ARP LED */
    in.buttons = (1u << S1_BTN_ARP);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 500u, &act);
    in.buttons = 0u;
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 600u, &act);
    assert(strcmp(ui.hud_msg, "TAP AGAIN FOR BPM") == 0);
    assert(mix.bpm_running == 0u);

    in.buttons = (1u << S1_BTN_ARP);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1000u, &act);
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1400u, &act);
    s1_ui_compute_leds(&ui, &mix, 1400u, &leds);
    assert(mix.bpm_running == 1u && act.midi_transport == 1u);
    assert(leds.btn[S1_BTN_ARP] >= 1u);
    in.buttons = 0u;
    s1_ui_process_input(&ui, &in, &mix, &sched, &sys, 1450u, &act);
}

static void test_midi_store_fl_auto(void) {
    mock_flash_t mf;
    memset(mf.mem, 0xFF, sizeof(mf.mem));
    mf.erase_calls = mf.write_calls = mf.before_erase_calls = mf.lock_depth = 0u;

    s1_store_io_t io = {
        .read         = mock_fl_read,
        .erase4k      = mock_fl_erase4k,
        .write        = mock_fl_write,
        .before_write = mock_fl_before_write,
        .after_write  = mock_fl_after_write,
        .before_erase = mock_fl_before_erase,
        .ctx          = &mf,
    };

    s1_store_t st;
    s1_midi_ctrl_t mc;
    s1_store_init(&st, &io);
    s1_midi_ctrl_init(&mc);

    /* 1. Empty FL_AUTO returns false */
    assert(!s1_store_load_midi(&st));

    /* 2. Customize port 0 & capture + save to slot 0 SEC0 */
    uint64_t dev1 = 0xAABBCCDDEEFF0011ULL;
    mc.port[0].cfg.ch = 5u;
    mc.port[0].cfg.vel = 88u;
    mc.port[0].cfg.oct = -1;
    mc.port[0].cfg.key_mode = S1_MIDI_KEY_SCL;
    mc.port[0].cfg.clk_en = 0u;
    mc.port[0].cfg.pgm = 42u;
    mc.port[0].cfg.multi_cc_idx = 7u;
    mc.port[0].cfg.cc_num[1][2] = 91u;
    memcpy(mc.port[0].cfg.cc_lbl[1][2], "RVB ", 5u);

    s1_store_capture_midi(&st, &mc, 0u, dev1);
    assert(s1_store_save_midi(&st) == 0);
    assert(mf.write_calls > 0u && mf.erase_calls == 0u);

    /* 3. Reload into fresh store + fresh ctrl -> exact match */
    s1_store_t st2;
    s1_midi_ctrl_t mc2;
    s1_store_init(&st2, &io);
    s1_midi_ctrl_init(&mc2);
    assert(s1_store_load_midi(&st2));
    assert(s1_store_apply_midi(&st2, &mc2, 2u, dev1));
    assert(mc2.port[2].cfg.ch == 5u && mc2.port[2].cfg.vel == 88u && mc2.port[2].cfg.oct == -1);
    assert(mc2.port[2].cfg.key_mode == S1_MIDI_KEY_SCL && mc2.port[2].cfg.clk_en == 0u);
    assert(mc2.port[2].cfg.pgm == 42u && mc2.port[2].cfg.multi_cc_idx == 7u);
    assert(mc2.port[2].cfg.cc_num[1][2] == 91u);
    assert(memcmp(mc2.port[2].cfg.cc_lbl[1][2], "RVB ", 4u) == 0);

    /* 4. Ping-pong save advances slots and triggers erase on rollover */
    for (uint32_t k = 0u; k < 20u; k++) {
        uint64_t dk = 0x1000000000000000ULL + (uint64_t)k;
        mc.port[0].cfg.ch = (uint8_t)(k & 0x0Fu);
        s1_store_capture_midi(&st2, &mc, 0u, dk);
        assert(s1_store_save_midi(&st2) == 0);
    }
    assert(mf.erase_calls > 0u);
    /* LRU capacity = 16: earliest dev1 was evicted, most recent 16 retained */
    s1_store_t st3;
    s1_midi_ctrl_t mc3;
    s1_store_init(&st3, &io);
    s1_midi_ctrl_init(&mc3);
    assert(s1_store_load_midi(&st3));
    assert(!s1_store_apply_midi(&st3, &mc3, 0u, dev1));
    assert(s1_store_apply_midi(&st3, &mc3, 0u, 0x1000000000000013ULL));
    assert(mc3.port[0].cfg.ch == (19u & 0x0Fu));
}

static void test_midi_proto(void) {
    s1_mixer_t mix;
    s1_ui_t ui;
    s1_ui_actions_t act;
    s1_mixer_init(&mix);
    s1_ui_init(&ui);

    s1_midi_port_info_t info;
    memset(&info, 0, sizeof(info));
    info.connected = 1u; info.hub_port = 2u; info.dev_id = 0x42ULL;
    memcpy(info.name, "PRO-800 ", 9u);

    ui.midi.active_port = 1u;
    ui.midi.bank = 2u;
    ui.midi.layer_all = 1u;
    ui.midi.target_mask = 0x07u;
    ui.midi.port[1].hold_on = 1u;
    ui.midi.port[1].cfg.ch = 9u;
    ui.midi.port[1].cfg.cable = 2u;
    ui.midi.port[1].cfg.vel = 120u;
    ui.midi.port[1].cfg.oct = -2;
    ui.midi.port[1].cfg.key_mode = S1_MIDI_KEY_SCL;
    ui.midi.port[1].cfg.clk_en = 0u;
    ui.midi.port[1].cfg.pgm = 77u;
    ui.midi.port[1].cfg.multi_cc_idx = 9u;
    ui.midi.port[1].cc_val[2][3] = 99u;

    uint8_t snap[S1_PKT_MIDI_SNAP_LEN];
    assert(s1_proto_pack_midi_snapshot(snap, 1u, &ui.midi, &info) == S1_PKT_MIDI_SNAP_LEN);
    assert(s1_proto_verify_crc(snap, S1_PKT_MIDI_SNAP_LEN));
    assert(snap[3] == S1_PKT_MIDI_SNAPSHOT && snap[4] == 1u);
    assert((snap[5] & 0x3Fu) == (1u | 2u | 8u | 16u | 32u)); /* conn, scl, hold, lyr_all, armed; clk=0 */
    assert(snap[6] == (1u | (2u << 4)));
    assert(snap[7] == 9u && snap[8] == 2u && snap[9] == 120u && (int8_t)snap[10] == -2);
    assert(snap[11] == 77u && snap[12] == 9u);
    assert(memcmp(&snap[13], "PRO-800 ", 8u) == 0);
    assert(snap[33u + 11u] == 99u);

    /* MIDI label packet pack + apply */
    uint8_t lpkt[S1_PKT_MIDI_LBL_LEN];
    assert(s1_proto_pack_midi_label(lpkt, 1u, 5u, "FLT1") == S1_PKT_MIDI_LBL_LEN);
    assert(s1_proto_verify_crc(lpkt, S1_PKT_MIDI_LBL_LEN));
    uint8_t port_out = 99u;
    assert(s1_proto_apply_midi_label(lpkt, S1_PKT_MIDI_LBL_LEN, &ui.midi, &port_out));
    assert(port_out == 1u && strcmp(ui.midi.port[1].cfg.cc_lbl[1][1], "FLT1") == 0);

    /* S1_PG_MIDI param apply */
    s1_param_evt_t e = { .scope = 1, .group = S1_PG_MIDI, .slot = 6u, .param = S1_P_MIDI_CC_VAL, .val = 111 };
    assert(s1_proto_apply_param(&mix, &ui, &e, 1000u, &act));
    assert(ui.midi.port[1].cc_val[1][2] == 111u && act.midi_out.cnt == 1u);

    s1_param_evt_t en = { .scope = 1, .group = S1_PG_MIDI, .slot = 60u, .param = S1_P_MIDI_NOTE, .val = 127 };
    assert(s1_proto_apply_param(&mix, &ui, &en, 1010u, &act));
    assert(act.midi_out.cnt == 1u && act.midi_out.evts[0].ump == s1_midi_ump_note_on(2u, 9u, 60u, 127u));
}

/* MIDI channel argument here is human-readable, 1..16. */
static s1_remote_result_t remote_cc_ch(s1_midi_remote_t *r, s1_mixer_t *mix,
                                       uint8_t ch, uint8_t cc, uint8_t val) {
    s1_remote_result_t res;
    assert(s1_midi_remote_apply(r, mix, s1_midi_ump_cc(0u, ch - 1u, cc, val), &res));
    return res;
}

static s1_remote_result_t remote_cc(s1_midi_remote_t *r, s1_mixer_t *mix, uint8_t cc, uint8_t val) {
    return remote_cc_ch(r, mix, 16u, cc, val);
}

static void test_incoming_mixer_remote(void) {
    static s1_mixer_t mix;
    s1_mixer_init(&mix);
    s1_midi_remote_t ble, usb;
    s1_midi_remote_reset(&ble);
    s1_midi_remote_reset(&usb);
    s1_remote_result_t res;

    /* Only channels 11..16 and valid Control Change CIN/status/data are accepted. */
    assert(!s1_midi_remote_apply(&ble, &mix, s1_midi_ump_cc(0u, 0u, 81u, 127u), &res));
    assert(!s1_midi_remote_apply(&ble, &mix, s1_midi_ump3(0u, 9u, 0xBFu, 81u, 127u), &res));
    assert(!s1_midi_remote_apply(&ble, &mix, s1_midi_ump3(0u, 0xBu, 0xBFu, 81u, 128u), &res));
    assert(!s1_midi_remote_apply(&ble, &mix, s1_midi_ump3(0u, 0xBu, 0xBFu, 128u, 127u), &res));
    assert(!s1_midi_remote_apply(&ble, &mix, s1_midi_ump_note_on(0u, 15u, 45u, 127u), &res));
    assert(!s1_midi_remote_apply(&ble, &mix, s1_midi_ump_cc(0u, 15u, 64u, 127u), &res));
    assert(ble.bus == 0u && res.dirty_mask == 0u);

    /* Exhaust every MIDI value on all 77 supported FX instances, both
     * selected and direct addressing. Every other parameter stays intact. */
    for (uint8_t bus = 0u; bus <= S1_MAX_CH; bus++) {
        res = remote_cc(&ble, &mix, (uint8_t)(80u + bus), 127u);
        assert(res.notice == S1_REMOTE_SELECT && res.bus == bus && res.dirty_mask == 0u);
        assert(ble.bus == bus && usb.bus == 0u);
        res = remote_cc(&ble, &mix, (uint8_t)(80u + bus), 0u);
        assert(ble.bus == bus && res.notice == S1_REMOTE_NONE);
        s1_fx_slot_t *slots = s1_mixer_bus_fx(&mix, (int8_t)bus - 1);
        uint8_t count = bus ? S1_FX_COUNT : S1_FX_MASTER_COUNT;
        uint16_t expected_dirty = (uint16_t)(1u << (bus ? bus - 1u : 4u));
        for (uint8_t f = 0u; f < count; f++) {
            uint8_t p1 = slots[f].p[1], p2 = slots[f].p[2], p3 = slots[f].p[3];
            uint8_t cc = (uint8_t)(42u + f);
            for (uint8_t v = 0u; v < 128u; v++) {
                uint8_t amount = (uint8_t)((unsigned)v * 255u / 127u);
                uint8_t prev = slots[f].p[0];
                res = remote_cc(&ble, &mix, cc, v);
                assert(slots[f].p[0] == amount);
                assert(res.dirty_mask == (prev != amount ? expected_dirty : 0u));
                if (prev != amount) {
                    assert(res.notice == S1_REMOTE_FX && res.bus == bus &&
                           res.fx == f && res.amount == amount);
                }
                assert(remote_cc_ch(&usb, &mix, (uint8_t)(11u + bus), cc, v).dirty_mask == 0u);
                /* Exercise actual direct writes, including zero and low amounts. */
                uint8_t alt = (uint8_t)(127u - v);
                res = remote_cc_ch(&usb, &mix, (uint8_t)(11u + bus), cc, alt);
                assert(res.dirty_mask == expected_dirty && res.notice == S1_REMOTE_FX &&
                       res.bus == bus && res.fx == f && res.amount == (unsigned)alt * 255u / 127u);
                assert(slots[f].p[0] == res.amount && usb.bus == 0u && ble.bus == bus);
                assert(slots[f].p[1] == p1 && slots[f].p[2] == p2 && slots[f].p[3] == p3);
            }
            uint8_t v = (uint8_t)(10u + 20u * bus + f);
            remote_cc_ch(&usb, &mix, (uint8_t)(11u + bus), cc, v);
        }
    }
    /* Different amounts remained isolated across all buses. */
    for (uint8_t bus = 0u; bus <= S1_MAX_CH; bus++) {
        s1_fx_slot_t *slots = s1_mixer_bus_fx(&mix, (int8_t)bus - 1);
        uint8_t count = bus ? S1_FX_COUNT : S1_FX_MASTER_COUNT;
        for (uint8_t f = 0u; f < count; f++) assert(slots[f].p[0] == 2u * (10u + 20u * bus + f));
    }
    for (uint8_t cc = 55u; cc <= 57u; cc++) {
        assert(remote_cc(&usb, &mix, cc, 127u).dirty_mask == 0u);
        assert(remote_cc_ch(&usb, &mix, 11u, cc, 127u).dirty_mask == 0u);
    }
    assert(mix.master_fx[S1_FX_TUNE].p[0] == 0u && mix.master_fx[S1_FX_CHOIR].p[0] == 0u &&
           mix.master_fx[S1_FX_AFB].p[0] == 0u);
    assert(ble.bus == 4u && usb.bus == 0u);
    remote_cc(&ble, &mix, 80u, 0u);
    assert(ble.bus == 4u);
    /* Momentary direct pads have stable targets even if the selected bus changes. */
    remote_cc_ch(&ble, &mix, 12u, 45u, 32u);
    remote_cc_ch(&ble, &mix, 13u, 45u, 96u);
    remote_cc(&ble, &mix, 82u, 127u);
    remote_cc_ch(&ble, &mix, 12u, 45u, 0u);
    assert(mix.ch[0].fx[S1_FX_DRIVE].p[0] == 0u &&
           mix.ch[1].fx[S1_FX_DRIVE].p[0] == 192u && ble.bus == 2u);
    remote_cc(&ble, &mix, 45u, 1u);
    assert(mix.ch[1].fx[S1_FX_DRIVE].p[0] == 2u);
    /* Selected-bus changes are isolated from direct targeting and transport. */
    assert(!s1_midi_remote_apply(&ble, &mix, s1_midi_ump_cc(0u, 11u, 84u, 127u), &res));
    assert(!s1_midi_remote_apply(&ble, &mix, s1_midi_ump_cc(0u, 11u, 7u, 127u), &res));
    assert(!s1_midi_remote_apply(&ble, &mix, s1_midi_ump_cc(0u, 11u, 9u, 127u), &res));
    assert(!s1_midi_remote_apply(&ble, &mix, s1_midi_ump_cc(0u, 9u, 45u, 127u), &res));
    assert(ble.bus == 2u && usb.bus == 0u);
    assert(!s1_mixer_set_fx_amount(&mix, -2, S1_FX_DRIVE, 255u));
    assert(!s1_mixer_set_fx_amount(&mix, 4, S1_FX_DRIVE, 255u));
    assert(!s1_mixer_set_fx_amount(&mix, -1, S1_FX_TUNE, 255u));
    assert(!s1_mixer_set_fx_amount(&mix, 0, S1_FX_COUNT, 255u));
    s1_mixer_reset_fx(&mix, 1, S1_FX_DRIVE);
    assert(mix.ch[1].fx[S1_FX_DRIVE].p[0] == 0u);
    remote_cc(&ble, &mix, 45u, 127u);
    assert(mix.ch[1].fx[S1_FX_DRIVE].p[0] == 255u);

    /* Selected-scope controls, including center/end points and Master trim. */
    remote_cc(&ble, &mix, 83u, 127u);
    remote_cc(&ble, &mix, 85u, 100u);
    remote_cc(&ble, &mix, 86u, 64u);
    remote_cc(&ble, &mix, 87u, 127u);
    remote_cc(&ble, &mix, 88u, 127u);
    remote_cc(&ble, &mix, 89u, 127u);
    remote_cc(&ble, &mix, 90u, 0u);
    remote_cc(&ble, &mix, 91u, 64u);
    remote_cc(&ble, &mix, 92u, 127u);
    remote_cc(&ble, &mix, 93u, 127u);
    assert(mix.ch[2].level == 200u && mix.ch[2].pan == 0 && mix.ch[2].mute == 1u &&
           mix.ch[2].solo == 1u && mix.ch[2].fx_bypass == 1u &&
           mix.ch[2].eq.low_db == -12 && mix.ch[2].eq.mid_db == 0 &&
           mix.ch[2].eq.hi_db == 12 && mix.ch[2].eq.mid_frq == 255u);
    assert(remote_cc(&ble, &mix, 87u, 127u).dirty_mask == 0u);
    assert(remote_cc(&ble, &mix, 87u, 0u).dirty_mask == 4u);
    remote_cc(&ble, &mix, 86u, 0u);
    assert(mix.ch[2].pan == -64);
    remote_cc(&ble, &mix, 86u, 127u);
    assert(mix.ch[2].pan == 64);
    remote_cc(&ble, &mix, 80u, 127u);
    uint8_t vol = mix.master_vol;
    remote_cc(&ble, &mix, 85u, 127u);
    assert(mix.master_trim == 255u && mix.master_vol == vol);
    assert(remote_cc(&ble, &mix, 88u, 0u).dirty_mask == 0u && mix.ch[2].solo == 1u);
    remote_cc(&ble, &mix, 90u, 127u);
    assert(mix.master_eq.low_db == 12 && mix.ch[2].eq.low_db == -12);

    /* Direct channels also route CC85..93 without modifying the selector. */
    for (uint8_t bus = 0u; bus <= S1_MAX_CH; bus++) {
        uint8_t ch = (uint8_t)(11u + bus);
        remote_cc_ch(&usb, &mix, ch, 85u, (uint8_t)(40u + bus));
        remote_cc_ch(&usb, &mix, ch, 86u, (uint8_t)(64u + bus));
        remote_cc_ch(&usb, &mix, ch, 87u, 127u);
        remote_cc_ch(&usb, &mix, ch, 88u, 127u);
        remote_cc_ch(&usb, &mix, ch, 89u, 127u);
        remote_cc_ch(&usb, &mix, ch, 90u, 0u);
        remote_cc_ch(&usb, &mix, ch, 91u, 64u);
        remote_cc_ch(&usb, &mix, ch, 92u, 127u);
        remote_cc_ch(&usb, &mix, ch, 93u, (uint8_t)(60u + bus));
        assert(usb.bus == 0u && ble.bus == 0u);
        if (bus) {
            s1_mix_ch_t *c = &mix.ch[bus-1u];
            assert(c->level == 2u*(40u+bus) && c->pan == bus && c->mute && c->solo &&
                   c->fx_bypass && c->eq.low_db == -12 && c->eq.mid_db == 0 &&
                   c->eq.hi_db == 12 && c->eq.mid_frq == 2u*(60u+bus));
        } else {
            assert(mix.master_trim == 80u && mix.master_pan == 0 && mix.master_mute &&
                   mix.master_fx_bypass && mix.master_eq.low_db == -12 && mix.master_eq.mid_db == 0 &&
                   mix.master_eq.hi_db == 12 && mix.master_eq.mid_frq == 120u);
        }
    }

    /* Direct CCs always address their documented bus, with no scope change. */
    remote_cc(&ble, &mix, 84u, 127u);
    for (uint8_t ch = 0u; ch < S1_MAX_CH; ch++) {
        remote_cc(&ble, &mix, (uint8_t)(20u + ch), (uint8_t)(10u + ch));
        remote_cc(&ble, &mix, (uint8_t)(24u + ch), 0u);
        remote_cc(&ble, &mix, (uint8_t)(28u + ch), 127u);
        remote_cc(&ble, &mix, (uint8_t)(102u + ch), 0u);
        remote_cc(&ble, &mix, (uint8_t)(106u + ch), 127u);
        assert(mix.ch[ch].level == 2u * (10u + ch) && mix.ch[ch].pan == -64 &&
               mix.ch[ch].mute == 1u && mix.ch[ch].solo == 0u && mix.ch[ch].fx_bypass == 1u);
    }
    remote_cc(&ble, &mix, 7u, 127u);
    remote_cc(&ble, &mix, 10u, 64u);
    remote_cc(&ble, &mix, 11u, 50u);
    remote_cc(&ble, &mix, 12u, 127u);
    remote_cc(&ble, &mix, 14u, 127u);
    remote_cc(&ble, &mix, 15u, 127u);
    assert(ble.bus == 4u && mix.master_vol == 255u && mix.master_pan == 0 &&
           mix.master_trim == 100u && mix.master_fx_bypass == 1u && mix.master_mute == 1u &&
           mix.master_fade_out == 1u);
    assert(remote_cc(&ble, &mix, 9u, 127u).notice == S1_REMOTE_TAP);
    assert(remote_cc(&ble, &mix, 9u, 127u).notice == S1_REMOTE_NONE);
    assert(remote_cc(&ble, &mix, 9u, 0u).notice == S1_REMOTE_NONE);
    assert(remote_cc(&ble, &mix, 9u, 64u).notice == S1_REMOTE_TAP);
    s1_midi_remote_reset(&ble);
    assert(ble.bus == 0u && ble.tap_high == 0u);
    assert(remote_cc(&ble, &mix, 9u, 127u).notice == S1_REMOTE_TAP);
}

static void test_trs_mixer_remote_parser(void) {
    s1_remote_uart_t parser;
    s1_remote_uart_reset(&parser);
    static s1_mixer_t mix;
    s1_mixer_init(&mix);
    s1_midi_remote_t trs;
    s1_midi_remote_reset(&trs);
    s1_remote_result_t res;
    uint32_t pkt = 0u;

    /* Running status and realtime clock interleaving: select CH2, enable Drive,
     * repeat the same CC with value 0, then re-enable. */
    const uint8_t stream[] = {0xBFu, 82u, 0xF8u, 127u, 45u, 127u, 45u, 0u, 0xFAu, 45u, 127u};
    unsigned accepted = 0u;
    for (size_t i = 0u; i < sizeof(stream); i++) {
        if (s1_remote_uart_byte(&parser, stream[i], &pkt)) {
            assert(s1_midi_remote_apply(&trs, &mix, pkt, &res));
            accepted++;
        }
    }
    assert(accepted == 4u && trs.bus == 2u);
    assert(mix.ch[1].fx[S1_FX_DRIVE].p[0] == 255u && mix.ch[0].fx[S1_FX_DRIVE].p[0] == 0u);
    /* Direct Ch12 Drive press/release survives interleaved Ch16 selection. */
    const uint8_t direct[] = {0xBBu, 45u, 64u, 0xBFu, 83u, 127u, 0xBBu, 45u, 0u};
    for (size_t i = 0u; i < sizeof(direct); i++) {
        if (s1_remote_uart_byte(&parser, direct[i], &pkt))
            assert(s1_midi_remote_apply(&trs, &mix, pkt, &res));
    }
    assert(trs.bus == 3u && mix.ch[0].fx[S1_FX_DRIVE].p[0] == 0u &&
           mix.ch[1].fx[S1_FX_DRIVE].p[0] == 255u);
    /* SysEx and System Common cancel running status, Note On/PC/Pitch Bend
     * and their running status may not be reinterpreted as mixer commands. */
    const uint8_t ignored[] = {0xF0u, 45u, 0u, 0xF8u, 0xF7u, 45u, 0u,
        0x9Fu, 45u, 0u, 45u, 0u, 0xCFu, 45u, 0u, 0xEFu, 45u, 0u,
        0xF2u, 45u, 0u, 45u, 0u};
    for (size_t i = 0u; i < sizeof(ignored); i++)
        assert(!s1_remote_uart_byte(&parser, ignored[i], &pkt));
    assert(mix.ch[1].fx[S1_FX_DRIVE].p[0] == 255u);
    assert(!s1_remote_uart_byte(&parser, 0xB0u, &pkt));
    assert(!s1_remote_uart_byte(&parser, 45u, &pkt));
    assert(s1_remote_uart_byte(&parser, 0u, &pkt));
    assert(!s1_midi_remote_apply(&trs, &mix, pkt, &res)); /* MIDI Ch1 ignored */
    assert(!s1_remote_uart_byte(&parser, 0xBFu, &pkt));
    assert(!s1_remote_uart_byte(&parser, 45u, &pkt));
    s1_remote_uart_reset(&parser); /* DMA overrun/restart loses partial packet */
    assert(!s1_remote_uart_byte(&parser, 0u, &pkt));
    assert(!s1_remote_uart_byte(&parser, 45u, &pkt));
    assert(!s1_remote_uart_byte(&parser, 0u, &pkt));
    assert(mix.ch[1].fx[S1_FX_DRIVE].p[0] == 255u);
}

int main(void) {
    test_fm1_descriptor();
    test_scheduler_round_robin();
    test_pcm_peak();
    test_bus_budget();
    test_stats_and_delivery();
    test_text_render();
    test_wifi_cfg_and_mdns();
    test_diag_rpc_and_ota();
    test_mixer_multirate_and_fx();
    test_mixer_fx_stress_and_headroom();
    test_mixer_optimizations();
    test_mixer_peak_hold_clip_and_slew();
    test_mixer_eq_and_ducker();
    test_fx_bypass_and_master_fade();
    test_ui_controls_leds_and_screens();
    test_quick_eq_shortcut();
    test_shared_ui_palette();
    test_horizontal_home_fx_matrix();
    test_home_fx_amount_gradient();
    test_ui_mutes_scenes_rec_sel();
    test_store_persistence_and_usb_profiles();
    test_store_scene_persistence_and_tuner();
    test_vocoder_dsp_and_ui();
    test_autotune_dsp_and_ui();
    test_choir_dsp_and_ui();
    test_autotune_choir_smoothness_and_resampler();
    test_splash_animation();
    test_s1_proto();
    test_midi_ctrl_and_ui();
    test_midi_store_fl_auto();
    test_midi_proto();
    test_incoming_mixer_remote();
    test_trs_mixer_remote_parser();
    test_mini_tcp();
    test_usb_ncm_net();
    printf("PASS: SUM-1 host tests (UAC1, scheduler, peaks, budget, stats, text, Wi-Fi cfg/mDNS, diag/capture, RPC/OTA, 4-ch mixer/FX, UI/GLO/LEDs, flash persistence, vocoder, autotune, choir, boot splash, s1_proto, mixer MIDI remote/TRS parser, mini_tcp, usb_ncm)\n");
    return 0;
}
