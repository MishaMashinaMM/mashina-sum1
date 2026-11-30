/* SPDX-License-Identifier: MPL-2.0
 * SUM-1 host unit tests: UAC1 descriptor parsing, multi-device scheduler,
 * PCM peak metering, bus-load budget, and delivery statistics. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "usb/uac_host_desc.h"
#include "mix/s1_stream.h"
#include "ui/s1_text.h"

static void test_fm1_descriptor(void) {
    /* Realistic M-VAVE FM-1 composite descriptor (from VizardFM's test suite) */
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

int main(void) {
    test_fm1_descriptor();
    test_scheduler_round_robin();
    test_pcm_peak();
    test_bus_budget();
    test_stats_and_delivery();
    test_text_render();
    printf("PASS: SUM-1 host tests (UAC1 parser, round-robin scheduler, PCM peaks, FS bus budget, delivery stats, text)\n");
    return 0;
}
