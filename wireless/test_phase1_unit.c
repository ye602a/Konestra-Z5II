/* Clean-room Route 1 Phase 1 Host Unit Test Suite (GCC 13 ASan + UBSan, -Wall -Wextra -Werror).
 * Tests:
 *  1. ISO/IEC 18004 QR Encoder (V1..V5, ECC-L & ECC-M) + Horizontal RLE exact pixel verification
 *  2. FENESTRA/WIFI.CFG INI/line parser (4 prioritized networks, mode, ap_band, injection rejection)
 *  3. ctrlWM BORROW vs OWNER arbitration & ordered NET_DOWN barrier (R237 R-2)
 *  4. +0U Playback Current Photo resolver (0xA0338AC30 / 0x4810, RAW+JPG split, B: slot, fallback)
 *  5. RFC 1035 Minimal Captive Portal UDP:53 DNS responder (A, AAAA, HTTPS, malformed bounds)
 *  6. Live subprocess E2E under ASan+UBSan:
 *     - Mode A Auto-STA + LocalSend v2 Gateway-Unicast Discovery + 512 KiB Upload (SHA-256 match)
 *     - Mode B Auto-5GHz AP (NO-IR 500ms auto-fallback -> 2.4GHz) + option 0x72 unrestricted
 *       + DHCP lease auto-flip + Safari explicit token-authenticated download (SHA-256 match)
 *     - Optional Captive Portal mode: DNS A/AAAA + captive.apple.com + generate_204 + cna_released
 *     - Ordered KSHM_CMD_NET_DOWN teardown (0 zombies, clean /tmp/konestra).
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "../port-z5ii/v050/kshm_proto.h"
#include "../port-z5ii/v050/wd_scan.h"
#include "../port-z5ii/v050/qr_min.h"
#include "../port-z5ii/v050/qr_modal_ui.h"
#include "sendd/dns_portal.h"

#ifdef Z5_V060
static uint8_t workspace[4][QR_MIN_MAX_SIZE][QR_MIN_MAX_SIZE];
static bool qr_lease;
void *v060_qr_workspace(void) { return qr_lease ? workspace : NULL; }
#endif

static int checks = 0;
#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "PHASE1 UNIT FAIL line %d: %s\n", __LINE__, msg); \
        exit(1); \
    } \
    checks++; \
} while (0)

static void test_qr_encoder_and_rle(const char *dump_path) {
    FILE *df = dump_path ? fopen(dump_path, "w") : NULL;
    struct { const char *text; uint8_t ecc; uint8_t min_ver; } cases[] = {
        { "HELLO", QR_ECC_L, 1 },
        { "HELLO", QR_ECC_M, 1 },
        { "http://192.168.42.1:53317", QR_ECC_L, 2 },
        { "http://192.168.42.1:53317/?t=a1b2c3d4", QR_ECC_L, 3 },
        { "WIFI:S:Z5II-1A2B;T:WPA;P:7K4M9P2R;;", QR_ECC_L, 3 },
        { "WIFI:S:Z5II-1A2B;T:WPA;P:7K4M9P2R;;", QR_ECC_M, 3 },
        { "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789abcdef0123456789", QR_ECC_M, 4 }, /* V4-M 2 blocks! */
        { "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789abcdef0123456789abcdefghijklmno", QR_ECC_M, 5 }, /* V5-M 2 blocks! */
        { "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789abcdefghijklmnopqrstuvwxyz0123456789ABCDEFGHIJKLMNOPQRSTUV", QR_ECC_L, 5 },
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        QrMinMatrix m;
        CHECK(qr_min_encode_text(cases[i].text, cases[i].ecc, &m), "qr_min_encode_text ok");
        CHECK(m.version >= cases[i].min_ver && m.version <= QR_MIN_MAX_VER, "qr version range");
        CHECK(m.size == (uint8_t)(17u + 4u * m.version), "qr size matches version");
        CHECK(m.mask <= 7u, "qr mask range");
        /* Finder pattern top-left (0,0) dark, (1,1) light, (3,3) dark, (7,0) light separator */
        CHECK(qr_min_get(&m, 0, 0) && !qr_min_get(&m, 1, 1) && qr_min_get(&m, 3, 3) && !qr_min_get(&m, 7, 0),
              "qr finder pattern");
        /* Dark module at (8, size - 8) */
        CHECK(qr_min_get(&m, 8, (int)m.size - 8), "qr dark module");

        /* Test horizontal RLE geometry on 296x296 box (LCD 640x422 standard) */
        QrMinRect rects[QR_MIN_MAX_RECTS];
        int16_t scale = 0;
        QrMinRect qz = {0, 0, 0, 0};
        unsigned n = qr_min_rle_rects(&m, 18, 64, 296, rects, QR_MIN_MAX_RECTS, &scale, &qz);
        CHECK(n > 40u && n <= QR_MIN_MAX_RECTS, "rle rect count in bounds");
        CHECK(scale >= 6, "rle scale >= 6 px/mod");
        CHECK(qz.x == 18 && qz.y == 64 && qz.w == 296 && qz.h == 296, "quiet zone box");

        /* Rasterize RLE rects into a 296x296 canvas and assert 100% pixel-exact match! */
        uint8_t canvas[296][296];
        memset(canvas, 0, sizeof(canvas));
        for (unsigned r = 0; r < n; r++) {
            CHECK(rects[r].x >= 18 + 4 * scale && rects[r].y >= 64 + 4 * scale, "4-mod top/left quiet zone");
            CHECK(rects[r].x + rects[r].w <= 18 + 296 - 4 * scale, "4-mod right quiet zone");
            CHECK(rects[r].y + rects[r].h <= 64 + 296 - 4 * scale, "4-mod bottom quiet zone");
            CHECK(rects[r].h == scale && (rects[r].w % scale) == 0, "integer module multiples");
            for (int y = rects[r].y - 64; y < rects[r].y - 64 + rects[r].h; y++)
                for (int x = rects[r].x - 18; x < rects[r].x - 18 + rects[r].w; x++)
                    canvas[y][x]++;
        }
        int total_mods = (int)m.size + 8;
        int pad = (296 - total_mods * scale) / 2;
        for (int my = 0; my < (int)m.size; my++) {
            for (int mx = 0; mx < (int)m.size; mx++) {
                uint8_t expect = qr_min_get(&m, mx, my) ? 1u : 0u;
                int py = pad + (my + 4) * scale;
                int px = pad + (mx + 4) * scale;
                CHECK(canvas[py][px] == expect, "rle canvas exact match (no overlap, no missing)");
            }
        }
        if (df) {
            fprintf(df, "CASE %u %u %u %s\n", m.version, m.ecc, m.size, cases[i].text);
            for (int y = 0; y < (int)m.size; y++) {
                for (int x = 0; x < (int)m.size; x++) fputc(qr_min_get(&m, x, y) ? '1' : '0', df);
                fputc('\n', df);
            }
        }
    }
    /* Overflow rejected cleanly */
    QrMinMatrix m;
    uint8_t too_big[120];
    memset(too_big, 'A', sizeof(too_big));
    CHECK(!qr_min_encode(too_big, 107, QR_ECC_L, &m), "reject >106B for V5-L");
    CHECK(!qr_min_encode(too_big, 85, QR_ECC_M, &m), "reject >84B for V5-M");
    CHECK(!qr_min_encode(too_big, 0, QR_ECC_L, &m), "reject empty payload");
    if (df) fclose(df);
}

static void test_wifi_cfg_and_ctrlwm(void) {
    const char *sample =
        "# Z5II Phase 1 WIFI.CFG\r\n"
        "[global]\r\n"
        "mode=portal\r\n"
        "ap_band=5g\r\n"
        "ap_prefix=Z5II-PRO-\r\n"
        "sta_timeout_ms=3200\r\n"
        "country=cn\r\n"
        "regrev=81\r\n"
        "[net1]\r\n"
        "ssid=Studio_5G\r\n"
        "psk=StudioKey123\r\n"
        "priority=40\r\n"
        "[net2]\r\n"
        "ssid=HANO iPhone\r\n"
        "psk=HotspotPass99\r\n"
        "priority=100\r\n"
        "[net3]\r\n"
        "ssid=Bad\"Inject\r\n"
        "psk=12345678\r\n"
        "priority=200\r\n"
        "[net4]\r\n"
        "ssid=HomeNet\r\n"
        "psk=short\r\n" /* < 8 chars -> rejected */
        "priority=90\r\n";

    WdWifiCfg cfg;
    wd_parse_wifi_cfg(sample, strlen(sample), &cfg);
    CHECK(cfg.mode == WD_CFG_PORTAL, "cfg mode portal");
    CHECK(cfg.ap_band == 1u, "cfg ap_band 5g");
    CHECK(strcmp(cfg.ap_prefix, "Z5II-PRO-") == 0, "cfg ap_prefix");
    CHECK(cfg.sta_timeout_ms == 3200u, "cfg sta_timeout_ms");
    CHECK(cfg.has_country == 1u && strcmp(cfg.country, "CN") == 0 && cfg.regrev == 81u, "cfg country/regrev");
    CHECK(cfg.net_count == 2u, "bad injection + short psk dropped -> 2 valid nets");
    CHECK(strcmp(cfg.nets[0].ssid, "HANO iPhone") == 0 && cfg.nets[0].priority == 100u, "sorted prio #1");
    CHECK(strcmp(cfg.nets[1].ssid, "Studio_5G") == 0 && cfg.nets[1].priority == 40u, "sorted prio #2");

    /* R246 M-1: Reject WIFI: QR delimiters (':', ',', '.', ';') in ap_prefix! */
    const char *bad_pre = "ap_prefix=Z5II:evil,x\n";
    wd_parse_wifi_cfg(bad_pre, strlen(bad_pre), &cfg);
    CHECK(strcmp(cfg.ap_prefix, "Z5II-") == 0, "R246 M-1: ':' and ',' rejected in ap_prefix");
    CHECK(!wd_safe_ap_prefix("Z5II:1", 6) && !wd_safe_ap_prefix("Z5II,1", 6) &&
          !wd_safe_ap_prefix("Z5II.1", 6) && wd_safe_ap_prefix("Z5II_PRO-1", 10),
          "R246 M-1: ap_prefix strict [A-Za-z0-9_-] whitelist");

    /* R246 C-1: Verified P0 ROM-resident country pointers (NEVER SD RAM pointer!) */
    CHECK(wd_rom_country_va("CN") == 0x41793128ull &&
          wd_rom_country_va("US") == 0x41C4B1E4ull &&
          wd_rom_country_va("JP") == 0x42A07052ull &&
          wd_rom_country_va("ZZ") == 0u,
          "R246 C-1: ROM country VA mapping");

    /* Flat ssid/psk lines without [net] headers */
    const char *flat = "mode=auto\nssid=Cafe5G\npsk=Coffee1234\nssid=Backup2G\npsk=BackupPass88\n";
    wd_parse_wifi_cfg(flat, strlen(flat), &cfg);
    CHECK(cfg.mode == WD_CFG_AUTO && cfg.net_count == 2u, "flat cfg 2 nets");
    CHECK(strcmp(cfg.nets[0].ssid, "Cafe5G") == 0 && strcmp(cfg.nets[1].ssid, "Backup2G") == 0, "flat order");

    /* R267 [C-1/C-2]: Real-HW passive BORROW-ONLY arbitration truth table (ZERO ctrlWM mutation!) */
    CHECK(wd_radio_arbitrate(1, 0x03, false, false) == 1u, "BT+WiFi ON + init=1 -> BORROW");
    CHECK(wd_radio_arbitrate(1, 0x02, false, true)  == 1u, "WiFi ON + init=1 -> BORROW");
    CHECK(wd_radio_arbitrate(0, 0x02, false, false) == 0u, "R267 C-1: wm_init=0 blocks even if bit1 set!");
    CHECK(wd_radio_arbitrate(1, 0x03, true,  false) == 0u, "R266/R267 C-2: linux_suspended blocks EVEN BORROW!");
    CHECK(wd_radio_arbitrate(1, 0x02, true,  false) == 0u, "R266/R267 C-2: linux_suspended checked FIRST!");
    CHECK(wd_radio_arbitrate(1, 0x01, false, false) == 0u, "R267 C-1: BT-only -> BLOCKED (never mutates ctrlWM!)");
    CHECK(wd_radio_arbitrate(1, 0x00, false, false) == 0u, "R267 C-1: Wi-Fi OFF -> BLOCKED (never mutates ctrlWM!)");
    CHECK(wd_radio_arbitrate(0, 0x00, false, false) == 0u, "R267 C-1: Cold boot -> BLOCKED (never mutates ctrlWM!)");

    /* R267 [C-4]: Exact release-ordered exit ACK confirmation (never accepts stale EXITED!) */
    CHECK( wd_is_confirmed_exit_ack(42u, KSHM_STAT_MAGIC, 42u, KSHM_STATE_EXITED), "exact-seq EXITED confirmed");
    CHECK(!wd_is_confirmed_exit_ack(42u, KSHM_STAT_MAGIC, 41u, KSHM_STATE_EXITED), "R267 C-4: stale seq EXITED rejected!");
    CHECK(!wd_is_confirmed_exit_ack(42u, KSHM_STAT_MAGIC, 42u, KSHM_STATE_IDLE),   "R267 C-4: non-EXITED state rejected!");
    CHECK(!wd_is_confirmed_exit_ack(42u, 0u,              42u, KSHM_STATE_EXITED), "R267 C-4: bad magic rejected!");

    /* R266 [C-2]: Strict BORROW usability gate -> NO IP / loopback / stale seq => NO_WIFI! */
    CHECK( wd_borrow_query_usable(7u, 7u, KSHM_WIFI_UP, 0xC0A80101u), "BORROW valid UP + non-lo IP -> usable");
    CHECK(!wd_borrow_query_usable(7u, 6u, KSHM_WIFI_UP, 0xC0A80101u), "BORROW stale ack_seq -> NO_WIFI!");
    CHECK(!wd_borrow_query_usable(7u, 7u, KSHM_WIFI_NO_WLAN0, 0xC0A80101u), "BORROW not UP -> NO_WIFI!");
    CHECK(!wd_borrow_query_usable(7u, 7u, KSHM_WIFI_UP, 0u), "BORROW zero IP -> NO_WIFI (never touch wlan0!)");
    CHECK(!wd_borrow_query_usable(7u, 7u, KSHM_WIFI_UP, 0x7F000001u), "BORROW 127.0.0.1 loopback -> NO_WIFI!");

    /* Ordered teardown barrier (R237 R-2 + R265 [P0-1] + R266 [C-3] 5-condition PMIC rail guard) */
    CHECK(!wd_can_radio_off(WD_RADIO_BORROW, true),  "BORROW NEVER calls wm_radio_off!");
    CHECK(!wd_can_radio_off(WD_RADIO_NONE,   true),  "NONE NEVER calls wm_radio_off!");
    CHECK(!wd_can_radio_off(WD_RADIO_OWNER_ON, false), "OWNER without NET_DOWN ACK NEVER calls wm_radio_off!");
    CHECK( wd_can_radio_off(WD_RADIO_OWNER_ON, true),  "OWNER + confirmed NET_DOWN ACK -> wm_radio_off OK");
    CHECK(!wd_can_rail_off(false, WD_RADIO_OWNER_ON, true,  true,  0x00), "Non-rail-owner NEVER cuts PMIC rail");
    CHECK(!wd_can_rail_off(true,  WD_RADIO_OWNER_ON, true,  true,  0x01), "R266 C-3: BT SnapBridge ON (bit0) NEVER cuts rail!");
    CHECK(!wd_can_rail_off(true,  WD_RADIO_OWNER_ON, true,  true,  0x02), "R266 C-3: Wi-Fi bit1 still set NEVER cuts rail!");
    CHECK(!wd_can_rail_off(true,  WD_RADIO_OWNER_ON, true,  true,  0x03), "R266 C-3: BT+WiFi bits set NEVER cuts rail!");
    CHECK(!wd_can_rail_off(true,  WD_RADIO_OWNER_ON, false, true,  0x00), "R266 C-3: Missing genuine NET_DOWN NEVER cuts rail!");
    CHECK(!wd_can_rail_off(true,  WD_RADIO_OWNER_ON, true,  false, 0x00), "R266 C-3: Incomplete radio_off NEVER cuts rail!");
    CHECK(!wd_can_rail_off(true,  WD_RADIO_BORROW,   true,  true,  0x00), "R266 C-3: BORROW NEVER cuts rail!");
    CHECK( wd_can_rail_off(true,  WD_RADIO_OWNER_ON, true,  true,  0x00), "R266 C-3: All 5 verified -> safe rail off");

    /* Active BORROW preemption check (R265 [P0-2] USB-C / stock Wi-Fi drop) */
    CHECK(!wd_should_preempt_borrow(WD_RADIO_BORROW, false, 1, 0x02), "BORROW active Wi-Fi -> stay");
    CHECK( wd_should_preempt_borrow(WD_RADIO_BORROW, false, 1, 0x00), "BORROW Wi-Fi dropped -> preempt!");
    CHECK( wd_should_preempt_borrow(WD_RADIO_BORROW, false, 0, 0x00), "BORROW rail dropped (USB-C) -> preempt!");
    CHECK(!wd_should_preempt_borrow(WD_RADIO_BORROW, true,  0, 0x00), "QEMU allow_lo bypasses hw borrow preempt");
    CHECK(!wd_should_preempt_borrow(WD_RADIO_OWNER_ON, false, 0, 0x00), "OWNER handled separately");

    /* R266 [H-1]: Single-writer toggle arbitration with strict stop-priority & P2F DONE->OFF teardown */
    CHECK(wd_toggle_action(WD_STATE_OFF,      0, 0, 0) == 1u, "OFF idle -> request start");
    CHECK(wd_toggle_action(WD_STATE_OFF,      0, 1, 0) == 0u, "R266 H-1: active stop_req blocks toggle restart!");
    CHECK(wd_toggle_action(WD_STATE_DONE,     0, 1, 0) == 0u, "R266 H-1: stop_req in DONE NEVER clobbered!");
    CHECK(wd_toggle_action(WD_STATE_DONE,     0, 0, 1) == 1u, "R266 H-1: DONE+resident P2F allows fresh start when stop_req==0");
    CHECK(wd_toggle_action(WD_STATE_OFF,      0, 0, 1) == 0u, "R266 H-1: OFF with teardown active==1 blocks restart!");
    CHECK(wd_toggle_action(WD_STATE_BOOTING,  0, 0, 1) == 0u, "BOOTING ignores toggle");
    CHECK(wd_toggle_action(WD_STATE_STOPPING, 0, 0, 1) == 0u, "STOPPING ignores toggle");
    CHECK(wd_toggle_action(WD_STATE_SERVING,  0, 0, 1) == 2u, "SERVING -> request stop");
    CHECK(wd_should_teardown_p2f_off(0u, true,  WD_STATE_DONE, 0u),  "R266 H-1: P2F OFF while DONE+resident -> teardown!");
    CHECK(!wd_should_teardown_p2f_off(1u, true,  WD_STATE_DONE, 0u), "P2F PROTECT keeps resident DONE alive");
    CHECK(!wd_should_teardown_p2f_off(0u, false, WD_STATE_DONE, 0u), "No resident conn -> no teardown needed");
    CHECK(!wd_should_teardown_p2f_off(0u, true,  WD_STATE_DONE, 1u), "Pending manual start_req not clobbered");

    /* R266 [M-2]: Single auto-flip Stage 1->2 per session (manual flip back to Stage 1 stays!) */
    bool flipped = false;
    CHECK(!wd_should_auto_flip_s2(&flipped, 1u, 0u, true) && !flipped, "no DHCP client -> no flip");
    CHECK( wd_should_auto_flip_s2(&flipped, 1u, 1u, true) &&  flipped, "first DHCP lease -> auto-flip 1->2!");
    CHECK(!wd_should_auto_flip_s2(&flipped, 1u, 1u, true),             "R266 M-2: user flips back to 1 -> NEVER re-flips!");

    /* R266 [M-1] + R267 [M-2/M-3]: Signed int16_t viewport intersection & true >=2.0-module QR border */
    QrmRect vr;
    int16_t vis_ok[4] = { 4, 29, 636, 451 };
    CHECK(qrm_intersect_viewport(640, 480, true, vis_ok, &vr) &&
          vr.x == 4 && vr.y == 29 && vr.w == 632 && vr.h == 422, "exact 632x422 viewport intersection");
    int16_t vis_neg[4] = { -16, -24, 636, 451 };
    CHECK(qrm_intersect_viewport(640, 480, true, vis_neg, &vr) &&
          vr.x == 0 && vr.y == 0 && vr.w == 636 && vr.h == 451, "R267 M-2: negative signed sx0/sy0 clamp to 0!");
    int16_t vis_all_neg[4] = { -200, -100, -10, -5 };
    CHECK(!qrm_intersect_viewport(640, 480, true, vis_all_neg, &vr), "R267 M-2: offscreen negative rect rejected!");
    int16_t vis_clip[4] = { 10, 20, 900, 700 };
    CHECK(qrm_intersect_viewport(640, 480, true, vis_clip, &vr) &&
          vr.x == 10 && vr.y == 20 && vr.w == 630 && vr.h == 460, "partially out-of-bounds clamped cleanly");
    int16_t vis_tiny[4] = { 500, 400, 640, 480 }; /* 140x80 < 200x160 */
    CHECK(!qrm_intersect_viewport(640, 480, true, vis_tiny, &vr), "R266 M-1: degenerate <200x160 rect skipped!");
    int16_t vis_inv[4] = { 300, 200, 100, 100 };
    CHECK(!qrm_intersect_viewport(640, 480, true, vis_inv, &vr), "inverted rect rejected cleanly");
    {
        const char *qr_samples[] = {
            "http://192.168.1.1:53317",
            "WIFI:S:Z5II-A4F9;T:WPA;P:7K4M9P2R;;",
            "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789abcdef0123456789",
        };
        for (size_t qi = 0; qi < sizeof(qr_samples) / sizeof(qr_samples[0]); qi++) {
            QrMinMatrix qm;
            CHECK(qr_min_encode_text(qr_samples[qi], QR_ECC_L, &qm), "tight qr enc");
            QrMinRect rbuf[QR_MIN_MAX_RECTS], qz = {0, 0, 0, 0};
            int16_t sc = 0;
            unsigned nr = qr_min_rle_rects_tight(&qm, 27, 45, 278, QRM_QR_QUIET_MOD,
                                                 rbuf, QR_MIN_MAX_RECTS, &sc, &qz);
            CHECK(nr > 40u && sc >= 6 && qz.w <= 278, "tight QR fits plinth");
            int border_px = (qz.w - (int)qm.size * sc) / 2;
            CHECK(border_px >= 2 * sc, "R267 M-3: exact >= 2.0-module quiet zone guaranteed!");
        }
    }

    /* QR payload formatters */
    char qbuf[96];
    CHECK(wd_format_wifi_qr(qbuf, sizeof(qbuf), "Z5II-1A2B", "7K4M9P2R") > 0, "wifi qr fmt");
#ifdef Z5_V060
    CHECK(strcmp(qbuf, "WIFI:T:WPA;S:Z5II-1A2B;P:7K4M9P2R;;") == 0, "wifi qr exact");
#else
    CHECK(strcmp(qbuf, "WIFI:S:Z5II-1A2B;T:WPA;P:7K4M9P2R;;") == 0, "wifi qr exact");
#endif
    CHECK(wd_format_url_qr(qbuf, sizeof(qbuf), 0xC0A82A01u, 53317u, "a1b2c3d4") > 0, "url qr fmt");
    CHECK(strcmp(qbuf, "http://192.168.42.1:53317/?t=a1b2c3d4") == 0, "url qr exact");

    /* FX11 ctrlWM packing */
    uint32_t wm_w = wd_pack_fx11_ctrlwm(KSHM_NET_AP, WD_RADIO_OWNER_ON, 5u, 0xB2u, 0x17u);
    CHECK(((wm_w >> 24) & 0xFFu) == WD_FX11_TAG, "ctrlwm fx11 tag");
    CHECK(((wm_w >> 20) & 0xFu) == KSHM_NET_AP, "ctrlwm net_mode");
    CHECK(((wm_w >> 18) & 0x3u) == WD_RADIO_OWNER_ON, "ctrlwm owner");
    CHECK(((wm_w >> 16) & 0x3u) == 2u, "ctrlwm 5GHz band code");
    CHECK(((wm_w >> 8) & 0xFFu) == 0xB2u && (wm_w & 0xFFu) == 0x17u, "ctrlwm flags & phase");
}

typedef struct {
    uint32_t cache_key;
    uint32_t live_key;
    uint32_t pair_jpg_key;
    uint32_t pair_nef_key;
    const char *path_jpg;
    const char *path_nef;
    uint64_t size_jpg;
    uint64_t size_nef;
    bool valid_ret;
    uintptr_t vol_ptrs[2];
    char boot_drive;
    unsigned split_calls;
} MockPbCtx;

static uint32_t m_pb_cache(void *c) { return ((MockPbCtx *)c)->cache_key; }
static uint32_t m_pb_live(void *c)  { return ((MockPbCtx *)c)->live_key; }
static bool m_pb_vol_ready(void *c, uint32_t k) {
    MockPbCtx *m = (MockPbCtx *)c;
    return wd_pb_vol_guard(k, m->boot_drive, m->vol_ptrs[0], m->vol_ptrs[1]);
}
static uint32_t m_pb_type(void *c, uint32_t k) { (void)c; uint32_t t = k & 0xFu; return t == 0xFu ? 0xEu : t; }
static bool m_pb_split(void *c, uint32_t k, uint32_t mask, uint32_t *out) {
    (void)k;
    MockPbCtx *m = (MockPbCtx *)c;
    m->split_calls++;
    if ((mask & 0x04u) && !(mask & 0x03u) && m->pair_nef_key) { *out = m->pair_nef_key; return true; }
    if ((mask & 0x03u) && m->pair_jpg_key) { *out = m->pair_jpg_key; return true; }
    if (mask == 0x1FFu && m->pair_jpg_key) { *out = m->pair_jpg_key; return true; }
    return false;
}
static bool m_pb_valid(void *c, uint32_t k) { return ((MockPbCtx *)c)->valid_ret && (k & 0xFu) < 9u; }
static bool m_pb_path(void *c, uint32_t k, char *out, size_t cap) {
    MockPbCtx *m = (MockPbCtx *)c;
    const char *src = ((k & 0xFu) == 2u) ? m->path_nef : m->path_jpg;
    if (!src) return false;
    snprintf(out, cap, "%s", src);
    return true;
}
static bool m_pb_size(void *c, uint32_t k, uint64_t *out) {
    MockPbCtx *m = (MockPbCtx *)c;
    *out = ((k & 0xFu) == 2u) ? m->size_nef : m->size_jpg;
    return *out > 0;
}

static void test_playback_photo_resolver(void) {
    WdPbOps ops = {
        .read_menu_cache = m_pb_cache,
        .prop_get_4810   = m_pb_live,
        .vol_ready       = m_pb_vol_ready,
        .key_type        = m_pb_type,
        .split_pair      = m_pb_split,
        .key_valid       = m_pb_valid,
        .resolve_path    = m_pb_path,
        .resolve_size    = m_pb_size,
        .guard_drive     = 'A',
    };
    /* Case 1: 0xA0338AC30 holds RAW+JPG pair key (type=14) -> prefer JPG vs explicit NEF */
    MockPbCtx ctx = {
        .cache_key = 0x0348002Eu, /* vol=0 (A:), dir=105, file=1, type=14 (pair) */
        .live_key = 0,
        .pair_jpg_key = 0x03480020u, /* type=0 JPG */
        .pair_nef_key = 0x03480022u, /* type=2 NEF */
        .path_jpg = "A:\\DCIM\\105NZ5_2\\DSC_4024.JPG",
        .path_nef = "A:\\DCIM\\105NZ5_2\\DSC_4024.NEF",
        .size_jpg = 8498925ULL,
        .size_nef = 28500123ULL,
        .valid_ret = true,
        .vol_ptrs = { 0xA05000000ull, 0xA05100000ull },
        .boot_drive = 'A',
        .split_calls = 0,
    };
    WdPbResolved r;
    CHECK(wd_resolve_playback_photo(&ops, &ctx, false, &r), "pair -> prefer JPG");
    CHECK(r.was_pair && r.type == 0u && r.file_size == 8498925ULL && strcmp(r.name, "DSC_4024.JPG") == 0,
          "pair JPG resolved");
    CHECK(wd_resolve_playback_photo(&ops, &ctx, true, &r), "pair -> explicit NEF");
    CHECK(r.was_pair && r.type == 2u && r.file_size == 28500123ULL && strcmp(r.name, "DSC_4024.NEF") == 0,
          "pair NEF resolved");

    /* R246 C-2 Negative #1: NULL volume pointer for Slot B pair key (vol=1) MUST reject BEFORE split_pair! */
    ctx.cache_key = 0x2348002Eu; /* vol=1 (B:), pair */
    ctx.vol_ptrs[1] = 0u;        /* NULL slot table pointer! */
    ctx.boot_drive = 'B';
    ops.guard_drive = 'B';
    ctx.split_calls = 0;
    CHECK(!wd_resolve_playback_photo(&ops, &ctx, false, &r), "R246 C-2: NULL vol1_ptr cleanly rejected");
    CHECK(ctx.split_calls == 0u, "R246 C-2: split_pair NEVER called when vol_ptr == NULL!");

    /* R246 C-2 Negative #2: Cross-slot B:\ key while booted from A:\ MUST reject! */
    ctx.vol_ptrs[1] = 0xA05100000ull;
    ctx.boot_drive = 'A';
    ops.guard_drive = 'A';
    ctx.split_calls = 0;
    CHECK(!wd_resolve_playback_photo(&ops, &ctx, false, &r), "R246 C-2: cross-slot B:\\ rejected when guard_drive=A");
    CHECK(ctx.split_calls == 0u, "R246 C-2: cross-slot blocked BEFORE split_pair!");

    /* Case 2: 0xA0338AC30 == 0 -> fallback to live 0x4810 on Slot B (when booted from Slot B!) */
    ctx.cache_key = 0;
    ctx.live_key = 0x23480021u; /* vol=1 (B:), type=1 HIF */
    ctx.path_jpg = "B:\\DCIM\\105NZ5_2\\DSC_4025.HIF";
    ctx.size_jpg = 5120000ULL;
    ctx.boot_drive = 'B';
    ops.guard_drive = 'B';
    CHECK(wd_resolve_playback_photo(&ops, &ctx, false, &r), "live 0x4810 Slot B HIF");
    CHECK(!r.was_pair && r.type == 1u && strcmp(r.path, "B:\\DCIM\\105NZ5_2\\DSC_4025.HIF") == 0, "Slot B path");

    /* Case 3: Both 0 -> clean fallback (returns false so caller uses DCIM -> SENDTEST) */
    ctx.live_key = 0;
    CHECK(!wd_resolve_playback_photo(&ops, &ctx, false, &r), "empty keys fall back cleanly");

    /* Case 4: Invalid key rejected */
    ctx.cache_key = 0x03480020u;
    ctx.valid_ret = false;
    CHECK(!wd_resolve_playback_photo(&ops, &ctx, false, &r), "invalid key rejected");
}

static size_t build_dns_query(uint8_t *buf, uint16_t id, const char *host, uint16_t qtype) {
    memset(buf, 0, 12);
    buf[0] = (uint8_t)(id >> 8); buf[1] = (uint8_t)(id & 0xFFu);
    buf[2] = 0x01; /* RD=1 */
    buf[5] = 0x01; /* QDCOUNT=1 */
    size_t pos = 12;
    const char *p = host;
    while (*p) {
        const char *dot = strchr(p, '.');
        size_t l = dot ? (size_t)(dot - p) : strlen(p);
        buf[pos++] = (uint8_t)l;
        memcpy(buf + pos, p, l);
        pos += l;
        if (!dot) break;
        p = dot + 1;
    }
    buf[pos++] = 0;
    buf[pos++] = (uint8_t)(qtype >> 8); buf[pos++] = (uint8_t)(qtype & 0xFFu);
    buf[pos++] = 0x00; buf[pos++] = 0x01; /* IN */
    return pos;
}

static void test_dns_portal_responder(void) {
    uint8_t req[256], resp[512];
    uint32_t ap_ip = htonl(0xC0A82A01u); /* 192.168.42.1 */

    /* QTYPE=A -> 1 answer with 192.168.42.1 */
    size_t qlen = build_dns_query(req, 0x1234u, "captive.apple.com", 1u);
    size_t rlen = dns_portal_build_reply(req, qlen, ap_ip, resp, sizeof(resp));
    CHECK(rlen == qlen + 16u, "DNS A reply length");
    CHECK(resp[0] == 0x12 && resp[1] == 0x34 && (resp[2] & 0x84u) == 0x84u && (resp[3] & 0x0Fu) == 0u, "DNS A hdr");
    CHECK(resp[6] == 0 && resp[7] == 1, "DNS A ANCOUNT=1");
    CHECK(memcmp(resp + rlen - 4, &ap_ip, 4) == 0, "DNS A returns 192.168.42.1");

    /* QTYPE=AAAA (28) & QTYPE=HTTPS (65) -> empty NOERROR (ANCOUNT=0) */
    qlen = build_dns_query(req, 0x5678u, "captive.apple.com", 28u);
    rlen = dns_portal_build_reply(req, qlen, ap_ip, resp, sizeof(resp));
    CHECK(rlen == qlen && resp[6] == 0 && resp[7] == 0 && (resp[3] & 0x0Fu) == 0u, "DNS AAAA empty NOERROR");

    qlen = build_dns_query(req, 0x9ABCu, "z5.cam", 65u);
    rlen = dns_portal_build_reply(req, qlen, ap_ip, resp, sizeof(resp));
    CHECK(rlen == qlen && resp[6] == 0 && resp[7] == 0, "DNS HTTPS empty NOERROR");

    /* Malformed / truncated / compression pointer in query rejected cleanly */
    CHECK(dns_portal_build_reply(req, 8, ap_ip, resp, sizeof(resp)) == 0, "DNS short rejected");
    req[12] = 0xC0u; /* illegal compression pointer in query */
    CHECK(dns_portal_build_reply(req, qlen, ap_ip, resp, sizeof(resp)) == 0, "DNS ptr loop rejected");
}

/* Mock LocalSend v2 HTTP Receiver thread for Mode A gateway-unicast + upload verification */
typedef struct {
    int lfd;
    int port;
    uint64_t rx_bytes;
    char rx_sha256[65];
    int register_hits;
    volatile int stop;
} MockLocalSend;

static void write_all_fd(int fd, const char *s, size_t n) {
    size_t off = 0;
    while (off < n) {
        ssize_t w = write(fd, s + off, n - off);
        if (w <= 0) break;
        off += (size_t)w;
    }
}

static void *mock_localsend_thread(void *arg) {
    MockLocalSend *m = (MockLocalSend *)arg;
    while (!m->stop) {
        struct pollfd pf = { .fd = m->lfd, .events = POLLIN };
        if (poll(&pf, 1, 50) <= 0) continue;
        int cfd = accept(m->lfd, NULL, NULL);
        if (cfd < 0) continue;
        char hdr[4096];
        size_t used = 0;
        while (used + 1 < sizeof(hdr)) {
            ssize_t r = read(cfd, hdr + used, 1);
            if (r <= 0) break;
            if (used == 0 && (unsigned char)hdr[0] < 0x20u) { used = 0; break; } /* reject binary TLS ClientHello */
            used += (size_t)r;
            if (used >= 4 && memcmp(hdr + used - 4, "\r\n\r\n", 4) == 0) break;
        }
        if (used < 4) { close(cfd); continue; }
        hdr[used] = '\0';
        size_t cl = 0;
        const char *clp = strcasestr(hdr, "\r\nContent-Length:");
        if (clp) cl = (size_t)strtoull(clp + 17, NULL, 10);

        if (strstr(hdr, "POST /api/localsend/v2/register ") != NULL) {
            char trash[2048];
            size_t rem = cl;
            while (rem > 0) {
                ssize_t r = read(cfd, trash, rem > sizeof(trash) ? sizeof(trash) : rem);
                if (r <= 0) break;
                rem -= (size_t)r;
            }
            m->register_hits++;
            char body[512], resp[1024];
            snprintf(body, sizeof(body),
                     "{\"alias\":\"HANO_iPhone\",\"version\":\"2.0\",\"deviceModel\":\"iPhone16\","
                     "\"deviceType\":\"mobile\",\"fingerprint\":\"fedcba9876543210fedcba9876543210\","
                     "\"port\":%d,\"protocol\":\"http\"}", m->port);
            snprintf(resp, sizeof(resp),
                     "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n%s",
                     strlen(body), body);
            write_all_fd(cfd, resp, strlen(resp));
        } else if (strstr(hdr, "POST /api/localsend/v2/prepare-upload ") != NULL) {
            char body_in[2048];
            size_t got = 0;
            while (got < cl && got + 1 < sizeof(body_in)) {
                ssize_t r = read(cfd, body_in + got, cl - got);
                if (r <= 0) break;
                got += (size_t)r;
            }
            body_in[got] = '\0';
            /* Extract fileId from "\"id\":\"" */
            char fid[64] = "f1";
            const char *idp = strstr(body_in, "\"id\":\"");
            if (idp) {
                idp += 6;
                const char *ide = strchr(idp, '"');
                if (ide && (size_t)(ide - idp) < sizeof(fid)) {
                    memcpy(fid, idp, (size_t)(ide - idp));
                    fid[ide - idp] = '\0';
                }
            }
            char body[256], resp[512];
            snprintf(body, sizeof(body), "{\"sessionId\":\"sess01\",\"files\":{\"%s\":\"tok01\"}}", fid);
            snprintf(resp, sizeof(resp),
                     "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n%s",
                     strlen(body), body);
            write_all_fd(cfd, resp, strlen(resp));
        } else if (strstr(hdr, "POST /api/localsend/v2/upload?") != NULL) {
            kshm_sha256_ctx sha;
            kshm_sha256_init(&sha);
            uint8_t buf[16384];
            size_t rem = cl;
            m->rx_bytes = 0;
            while (rem > 0) {
                ssize_t r = read(cfd, buf, rem > sizeof(buf) ? sizeof(buf) : rem);
                if (r <= 0) break;
                kshm_sha256_update(&sha, buf, (size_t)r);
                m->rx_bytes += (uint64_t)r;
                rem -= (size_t)r;
            }
            kshm_sha256_final_hex(&sha, m->rx_sha256);
            const char *resp = "HTTP/1.1 200 OK\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
            write_all_fd(cfd, resp, strlen(resp));
        }
        close(cfd);
    }
    return NULL;
}

static uint32_t wait_ack(volatile kshm_linux_stat_t *st, uint32_t seq) {
    for (int i = 0; i < 8000; i++) {
        __sync_synchronize();
        if (st->ack_seq == seq) return st->state;
        usleep(1000);
    }
    fprintf(stderr, "PHASE1 UNIT TIMEOUT waiting ack_seq=%u (got %u state=%u)\n",
            seq, st->ack_seq, st->state);
    exit(2);
}

static void issue(volatile kshm_rtos_ctrl_t *ctrl, uint32_t cmd, uint32_t *seq,
                  uint32_t sess, uint32_t mode, uint32_t off, uint32_t len,
                  uint64_t fsize, uint32_t crc, uint32_t flags) {
    (*seq)++;
    ctrl->magic = KSHM_CTRL_MAGIC;
    ctrl->version = KSHM_VERSION;
    ctrl->cmd = cmd;
    ctrl->session_id = sess;
    ctrl->mode = mode;
    ctrl->data_off = off;
    ctrl->data_len = len;
    ctrl->file_size = fsize;
    ctrl->chunk_crc32 = crc;
    ctrl->flags = flags;
    ctrl->rtos_hb++;
    __sync_synchronize();
    ctrl->seq = *seq;
    __sync_synchronize();
}

static int http_exchange(int port, const char *raw_req, char *resp_buf, size_t cap,
                         uint8_t *body_sha_out, size_t *body_len_out) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port)};
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    for (int t = 0; t < 40; t++) {
        if (connect(fd, (void *)&a, sizeof(a)) == 0) break;
        usleep(25000);
    }
    write_all_fd(fd, raw_req, strlen(raw_req));
    size_t used = 0;
    while (used + 1 < cap) {
        ssize_t r = read(fd, resp_buf + used, 1);
        if (r <= 0) break;
        used += (size_t)r;
        if (used >= 4 && memcmp(resp_buf + used - 4, "\r\n\r\n", 4) == 0) break;
    }
    resp_buf[used] = '\0';
    int status = 0;
    if (strncmp(resp_buf, "HTTP/1.1 ", 9) == 0) status = atoi(resp_buf + 9);
    size_t cl = 0;
    const char *clp = strcasestr(resp_buf, "\r\nContent-Length:");
    if (clp) cl = (size_t)strtoull(clp + 17, NULL, 10);
    kshm_sha256_ctx sha;
    kshm_sha256_init(&sha);
    size_t got = 0;
    uint8_t tmp[4096];
    while (got < cl) {
        size_t want = cl - got;
        if (want > sizeof(tmp)) want = sizeof(tmp);
        ssize_t r = read(fd, tmp, want);
        if (r <= 0) break;
        kshm_sha256_update(&sha, tmp, (size_t)r);
        if (!body_sha_out && used + (size_t)r < cap) {
            memcpy(resp_buf + used, tmp, (size_t)r);
            used += (size_t)r;
            resp_buf[used] = '\0';
        }
        got += (size_t)r;
    }
    close(fd);
    if (body_len_out) *body_len_out = got;
    if (body_sha_out) kshm_sha256_final_hex(&sha, (char *)body_sha_out);
    return status;
}

static void write_exec_script(const char *path, const char *body) {
    int fd = open(path, O_CREAT | O_TRUNC | O_WRONLY, 0700);
    CHECK(fd >= 0, "create mock script");
    write_all_fd(fd, body, strlen(body));
    close(fd);
}

static void test_live_dual_mode_and_portal(const char *kboot_bin, const char *sendd_bin) {
    char td[] = "/tmp/p1_unit_XXXXXX";
    CHECK(mkdtemp(td) != NULL, "mkdtemp");
    char shm_path[256], lock_path[256], bin_dir[256];
    snprintf(shm_path, sizeof(shm_path), "%s/shm.bin", td);
    snprintf(lock_path, sizeof(lock_path), "%s/kboot.lock", td);
    snprintf(bin_dir, sizeof(bin_dir), "%s/bin", td);
    CHECK(mkdir(bin_dir, 0700) == 0, "mkdir bin_dir");

    /* Mock net tools:
     *  - hostapd: FAILS on hw_mode=a with "NO-IR" so we PROVE 500ms fallback to hw_mode=g ch 6!
     *  - udhcpd: stays alive cleanly until SIGTERM
     *  - wpa_supplicant / wpa_cli / udhcpc: simulates Mode A STA join with IP=127.0.0.1 GW=127.0.0.1
     *  - ip: no-op exit 0
     */
    char sp[320];
    snprintf(sp, sizeof(sp), "%s/ip", bin_dir);
    write_exec_script(sp, "#!/bin/sh\nexit 0\n");

    snprintf(sp, sizeof(sp), "%s/wpa_supplicant", bin_dir);
    write_exec_script(sp, "#!/bin/sh\ntrap 'exit 0' TERM INT\nsleep 30\n");

    snprintf(sp, sizeof(sp), "%s/wpa_cli", bin_dir);
    write_exec_script(sp, "#!/bin/sh\necho 'wpa_state=COMPLETED'\nexit 0\n");

    snprintf(sp, sizeof(sp), "%s/udhcpc", bin_dir);
    write_exec_script(sp, "#!/bin/sh\nprintf 'IP=127.0.0.1\\nGW=127.0.0.1\\n' > /tmp/konestra/net.env\nexit 0\n");

    snprintf(sp, sizeof(sp), "%s/hostapd", bin_dir);
    write_exec_script(sp,
        "#!/bin/sh\n"
        "trap 'exit 0' TERM INT\n"
        "if grep -q 'hw_mode=a' \"$1\"; then\n"
        "  echo 'wlan0: Channel 36 NO-IR not allowed'\n"
        "  exit 1\n"
        "fi\n"
        "echo 'wlan0: AP-ENABLED'\n"
        "sleep 30\n");

    snprintf(sp, sizeof(sp), "%s/udhcpd", bin_dir);
    write_exec_script(sp, "#!/bin/sh\ntrap 'exit 0' TERM INT\nsleep 30\n");

    /* Create SHM file & spawn kboot-host-asan */
    int sfd = open(shm_path, O_CREAT | O_TRUNC | O_RDWR, 0600);
    CHECK(sfd >= 0 && ftruncate(sfd, KSHM_TOTAL_SIZE) == 0, "shm file");
    uint8_t *base = mmap(NULL, KSHM_TOTAL_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, sfd, 0);
    CHECK(base != MAP_FAILED, "mmap shm");
    memset(base, 0, KSHM_TOTAL_SIZE);

    volatile kshm_rtos_ctrl_t  *ctrl = (volatile kshm_rtos_ctrl_t *)(base + KSHM_CTRL_OFF);
    volatile kshm_linux_stat_t *st   = (volatile kshm_linux_stat_t *)(base + KSHM_STAT_OFF);
    kshm_meta_t *meta = (kshm_meta_t *)(base + KSHM_META_OFF);
    kshm_out_t  *out  = (kshm_out_t *)(base + KSHM_OUT_OFF);
    uint8_t     *ring = base + KSHM_RING_OFF;

    /* Pick ephemeral ports for portal & DNS so unprivileged host ASan binds cleanly */
    char pport_s[16], dport_s[16];
    int pport = 18080 + (getpid() % 1000);
    int dport = 15353 + (getpid() % 1000);
    int wport = 25317 + (getpid() % 1000);
    snprintf(pport_s, sizeof(pport_s), "%d", pport);
    snprintf(dport_s, sizeof(dport_s), "%d", dport);

    pid_t kpid = fork();
    if (kpid == 0) {
        setenv("KONESTRA_PORTAL_PORT", pport_s, 1);
        setenv("KONESTRA_DNS_PORT", dport_s, 1);
        setenv("KONESTRA_GRACE_MS", "500", 1);
        execl(kboot_bin, kboot_bin, "0x0", "--foreground",
              "--shm-file", shm_path, "--lock-file", lock_path,
              "--net-bin-dir", bin_dir, "--sendd-bin", sendd_bin, (char *)NULL);
        _exit(127);
    }
    CHECK(kpid > 0, "fork kboot");

    for (int i = 0; i < 3000; i++) {
        __sync_synchronize();
        if (st->magic == KSHM_STAT_MAGIC && st->state == KSHM_STATE_IDLE) break;
        usleep(1000);
    }
    CHECK(st->magic == KSHM_STAT_MAGIC && st->state == KSHM_STATE_IDLE, "kboot ready");

    /* Pass mandatory 256-round coherence gate */
    uint32_t seq = 0;
    for (uint32_t r = 0; r < KSHM_COH_REQUIRED_ROUNDS; r++) {
        uint8_t pat[64];
        kshm_coh_fill(pat, 0x20261229u, r);
        uint32_t off = (r < 128u) ? 0u : ((r & 3u) * 64u);
        memcpy(ring + off, pat, 64);
        issue(ctrl, KSHM_CMD_COH_PING, &seq, 0, 0, off, 64, 0, kshm_crc32(pat, 64), r);
        CHECK(wait_ack(st, seq) == KSHM_STATE_IDLE, "coh ack");
    }

    /* === TEST A: Mode A Auto-STA + Gateway-Unicast LocalSend v2 Discovery + Upload === */
    MockLocalSend mls;
    memset(&mls, 0, sizeof(mls));
    mls.lfd = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(mls.lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in ma = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    CHECK(bind(mls.lfd, (void *)&ma, sizeof(ma)) == 0 && listen(mls.lfd, 4) == 0, "mock localsend bind");
    socklen_t malen = sizeof(ma);
    getsockname(mls.lfd, (void *)&ma, &malen);
    mls.port = ntohs(ma.sin_port);
    pthread_t mt;
    CHECK(pthread_create(&mt, NULL, mock_localsend_thread, &mls) == 0, "start mock localsend");

    memset(meta, 0, sizeof(*meta));
    meta->sta_net_count = 1;
    meta->sta_timeout_ms = 2000;
    strcpy(meta->sta_nets[0].ssid, "HANO_iPhone");
    strcpy(meta->sta_nets[0].psk, "HotspotPass99");
    meta->sta_nets[0].priority = 100;
    issue(ctrl, KSHM_CMD_WIFI_STA_JOIN, &seq, 0, 0, 0, 0, 0, 0, 0);
    CHECK(wait_ack(st, seq) == KSHM_STATE_STA_JOINED, "Mode A STA joined");
    CHECK(strcmp(out->wlan_ip_str, "127.0.0.1") == 0 && strcmp(out->gw_ip_str, "127.0.0.1") == 0, "STA IP+GW");

    /* Run gateway-unicast discovery (data_len carries gw_port!) */
    memset(meta, 0, sizeof(*meta));
    strcpy(meta->bind_ip, "127.0.0.1");
    strcpy(meta->gw_ip, "127.0.0.1");
    meta->port = (uint32_t)wport;
    meta->ttl = 3;
    issue(ctrl, KSHM_CMD_DISCOVER, &seq, 0, 0, 0, (uint32_t)mls.port, 0, 0, 0);
    CHECK(wait_ack(st, seq) == KSHM_STATE_IDLE, "Mode A discover ok");
    CHECK(out->peer_count >= 1u && mls.register_hits >= 1, "gateway unicast discovered peer!");
    CHECK(strcmp(out->peers[0].alias, "HANO_iPhone") == 0 && strcmp(out->peers[0].model, "iPhone16") == 0 &&
          out->peers[0].port == (uint16_t)mls.port, "peer metadata parsed");

    /* Push 192 KiB payload over LocalSend v2 to discovered peer! */
    const size_t psz = 192u * 1024u;
    uint8_t *payload = malloc(psz);
    CHECK(payload != NULL, "alloc payload");
    for (size_t i = 0; i < psz; i++) payload[i] = (uint8_t)((i * 73u + 19u) & 0xFFu);
    char exp_sha[65];
    kshm_sha256_ctx sctx;
    kshm_sha256_init(&sctx);
    kshm_sha256_update(&sctx, payload, psz);
    kshm_sha256_final_hex(&sctx, exp_sha);

    memset(meta, 0, sizeof(*meta));
    strcpy(meta->filename, "DSC_4024.JPG");
    strcpy(meta->bind_ip, "127.0.0.1");
    strcpy(meta->peer_ip, "127.0.0.1");
    meta->port = (uint32_t)mls.port;
    meta->ttl = 30;
    meta->idle = 10;
    issue(ctrl, KSHM_CMD_SESS_START, &seq, 1, KSHM_MODE_LOCALSEND_TLS, 0, 0, psz, 0, 0);
    CHECK(wait_ack(st, seq) == KSHM_STATE_RUNNING, "Mode A push started");
    for (size_t off = 0; off < psz; off += KSHM_MAX_CHUNK) {
        size_t clen = psz - off > KSHM_MAX_CHUNK ? KSHM_MAX_CHUNK : psz - off;
        uint32_t roff = (uint32_t)(((off / KSHM_MAX_CHUNK) % 3u) * KSHM_MAX_CHUNK);
        memcpy(ring + roff, payload + off, clen);
        issue(ctrl, KSHM_CMD_DATA_CHUNK, &seq, 1, KSHM_MODE_LOCALSEND_TLS,
              roff, (uint32_t)clen, psz, kshm_crc32(payload + off, clen), 0);
        CHECK(wait_ack(st, seq) == KSHM_STATE_RUNNING, "push chunk ack");
    }
    issue(ctrl, KSHM_CMD_DATA_EOF, &seq, 1, KSHM_MODE_LOCALSEND_TLS, 0, 0, psz, 0, 0);
    CHECK(wait_ack(st, seq) == KSHM_STATE_IDLE, "Mode A push EOF complete");
    CHECK(mls.rx_bytes == psz && strcmp(mls.rx_sha256, exp_sha) == 0, "Mode A push 0-byte SHA-256 diff!");

    mls.stop = 1;
    pthread_join(mt, NULL);
    close(mls.lfd);

    /* R246 M-1: HTTPS peer missing 64-hex cert MUST fail closed (NO silent downgrade to HTTP!) */
    memset(meta, 0, sizeof(*meta));
    strcpy(meta->filename, "DSC_4024.JPG");
    strcpy(meta->bind_ip, "127.0.0.1");
    strcpy(meta->peer_ip, "127.0.0.1");
    meta->port = 53317u;
    meta->ttl = 15u;
    meta->idle = 5u;
    meta->flags = KSHM_META_FLAG_HTTPS_PEER;
    issue(ctrl, KSHM_CMD_SESS_START, &seq, 99, KSHM_MODE_LOCALSEND_TLS, 0, 0, psz, 0, 0);
    CHECK(wait_ack(st, seq) == KSHM_STATE_ERROR && st->err_code == KSHM_ERR_BAD_HDR,
          "R246 M-1: HTTPS peer without cert fails closed (no silent HTTP downgrade!)");

    /* === TEST B: Mode B Auto-5GHz AP (NO-IR fallback -> 2.4GHz) + option 0x72 + Lease Auto-Flip + Full-Res Safari === */
    memset(meta, 0, sizeof(*meta));
    meta->flags = KSHM_META_FLAG_ALLOW_LOOPBACK;
    strcpy(meta->ap_prefix, "Z5II-");
    issue(ctrl, KSHM_CMD_WIFI_AP_START, &seq, 0, 0, 0, 0, 0, 0, 0);
    CHECK(wait_ack(st, seq) == KSHM_STATE_AP_READY, "Mode B AP started");
    CHECK(out->ap_band_actual == 2u && out->ap_channel == 6u, "5GHz NO-IR auto-fell-back to 2.4GHz ch 6!");
    CHECK(strncmp(out->ap_ssid, "Z5II-", 5) == 0 && strlen(out->ap_psk) == 8 && strlen(out->url_token) == 8, "AP creds");

    /* Verify /tmp/konestra/udhcpd.conf contains option 0x72 unrestricted in default 2-stage QR mode! */
    FILE *dfp = fopen("/tmp/konestra/udhcpd.conf", "r");
    CHECK(dfp != NULL, "udhcpd.conf exists");
    char dconf[1024] = {0};
    size_t dn = fread(dconf, 1, sizeof(dconf) - 1, dfp);
    fclose(dfp);
    CHECK(dn > 0 && strstr(dconf, "option 0x72 75726e3a696574663a706172616d733a636170706f72743a756e72657374726963746564") != NULL,
          "default 2-stage mode sets RFC 8910 option 0x72 unrestricted");
    CHECK(strstr(dconf, "opt router") == NULL, "default 2-stage mode omits opt router");

    /* Simulate DHCP lease arrival -> KSHM_CMD_POLL_STATUS detects client IP (triggers QR auto-flip!) */
    FILE *lfp = fopen("/tmp/konestra/udhcpd.leases", "w");
    CHECK(lfp != NULL, "write mock lease");
    fputs("192.168.42.10 aa:bb:cc:dd:ee:ff iPhone\n", lfp);
    fclose(lfp);
    issue(ctrl, KSHM_CMD_POLL_STATUS, &seq, 0, 0, 0, 0, 0, 0, 0);
    (void)wait_ack(st, seq);
    CHECK(out->ap_client_count == 1u && strcmp(out->ap_client_ip, "192.168.42.10") == 0, "DHCP lease detected!");

    /* Start WebDrop in Optional Captive Portal mode (tests DNS:port + Portal HTTP + cna_released + Safari downloads!) */
    char tok[16];
    snprintf(tok, sizeof(tok), "%.15s", out->url_token);
    memset(meta, 0, sizeof(*meta));
    meta->flags = KSHM_META_FLAG_AP_PORTAL | KSHM_META_FLAG_ALLOW_LOOPBACK;
    strcpy(meta->ap_prefix, "Z5II-");
    strcpy(meta->url_token, tok);
    issue(ctrl, KSHM_CMD_WIFI_AP_START, &seq, 0, 0, 0, 0, 0, 0, 0);
    CHECK(wait_ack(st, seq) == KSHM_STATE_AP_READY, "Portal AP started");
    dfp = fopen("/tmp/konestra/udhcpd.conf", "r");
    CHECK(dfp != NULL, "portal udhcpd.conf exists");
    memset(dconf, 0, sizeof(dconf));
    size_t dn2 = fread(dconf, 1, sizeof(dconf) - 1, dfp);
    fclose(dfp);
    CHECK(dn2 > 0 && strstr(dconf, "option 0x72") == NULL && strstr(dconf, "opt router 192.168.42.1") != NULL &&
          strstr(dconf, "opt dns 192.168.42.1") != NULL, "Portal mode omits 0x72 and sets router+dns");

    memset(meta, 0, sizeof(*meta));
    strcpy(meta->filename, "DSC_4024.JPG");
    strcpy(meta->bind_ip, "127.0.0.1");
    strcpy(meta->url_token, tok);
    meta->port = (uint32_t)wport;
    meta->ttl = 60;
    meta->idle = 15;
    meta->flags = KSHM_META_FLAG_TOKEN_AUTH | KSHM_META_FLAG_AP_PORTAL | KSHM_META_FLAG_ALLOW_LOOPBACK;
    issue(ctrl, KSHM_CMD_SESS_START, &seq, 2, KSHM_MODE_WEBDROP_PORTAL, 0, 0, psz, 0, 0);
    CHECK(wait_ack(st, seq) == KSHM_STATE_RUNNING, "Captive Portal WebDrop running");

    /* 1) Live UDP DNS query to sendd's DNS port (A -> 127.0.0.1, AAAA -> empty NOERROR) */
    {
        int ufd = socket(AF_INET, SOCK_DGRAM, 0);
        struct timeval tv = { .tv_sec = 2, .tv_usec = 0 };
        setsockopt(ufd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        struct sockaddr_in da = {.sin_family = AF_INET, .sin_port = htons((uint16_t)dport),
                                 .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
        uint8_t q[128], r[256];
        size_t ql = build_dns_query(q, 0x3344u, "captive.apple.com", 1u);
        CHECK(sendto(ufd, q, ql, 0, (void *)&da, sizeof(da)) == (ssize_t)ql, "send live DNS A");
        ssize_t rl = recvfrom(ufd, r, sizeof(r), 0, NULL, NULL);
        CHECK(rl == (ssize_t)(ql + 16u) && r[7] == 1 && r[rl - 4] == 127 && r[rl - 1] == 1, "live DNS A -> 127.0.0.1");

        ql = build_dns_query(q, 0x5566u, "captive.apple.com", 28u);
        CHECK(sendto(ufd, q, ql, 0, (void *)&da, sizeof(da)) == (ssize_t)ql, "send live DNS AAAA");
        rl = recvfrom(ufd, r, sizeof(r), 0, NULL, NULL);
        CHECK(rl == (ssize_t)ql && r[7] == 0 && (r[3] & 0x0Fu) == 0, "live DNS AAAA -> empty NOERROR");
        close(ufd);
    }

    /* 2) Live Captive Portal HTTP probes BEFORE cna_released -> portal HTML / 302 */
    char hreq[512], hresp[8192];
    snprintf(hreq, sizeof(hreq),
             "GET /hotspot-detect.html HTTP/1.1\r\nHost: captive.apple.com\r\nConnection: close\r\n\r\n");
    CHECK(http_exchange(pport, hreq, hresp, sizeof(hresp), NULL, NULL) == 200, "Apple CNA probe 200");
    CHECK(strstr(hresp, "Success") == NULL && strstr(hresp, "cna-release") != NULL,
          "Apple CNA page omits Success & has unlock button");

    snprintf(hreq, sizeof(hreq),
             "GET /generate_204 HTTP/1.1\r\nHost: connectivitycheck.gstatic.com\r\nConnection: close\r\n\r\n");
    CHECK(http_exchange(pport, hreq, hresp, sizeof(hresp), NULL, NULL) == 302, "Android generate_204 -> 302");

    snprintf(hreq, sizeof(hreq),
             "GET /connecttest.txt HTTP/1.1\r\nHost: www.msftconnecttest.com\r\nConnection: close\r\n\r\n");
    CHECK(http_exchange(pport, hreq, hresp, sizeof(hresp), NULL, NULL) == 302, "Win connecttest -> 302");

    /* 3) POST /api/konestra/cna-release -> subsequent Apple CNA probe returns <BODY>Success</BODY>! */
    snprintf(hreq, sizeof(hreq),
             "POST /api/konestra/cna-release HTTP/1.1\r\nHost: captive.apple.com\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
    CHECK(http_exchange(pport, hreq, hresp, sizeof(hresp), NULL, NULL) == 200 && strstr(hresp, "\"released\":true") != NULL,
          "cna-release 200");

    snprintf(hreq, sizeof(hreq),
             "GET /hotspot-detect.html HTTP/1.1\r\nHost: captive.apple.com\r\nConnection: close\r\n\r\n");
    CHECK(http_exchange(pport, hreq, hresp, sizeof(hresp), NULL, NULL) == 200 &&
          strstr(hresp, "<BODY>Success</BODY>") != NULL, "Apple CNA after release returns Success!");

    snprintf(hreq, sizeof(hreq),
             "GET /generate_204 HTTP/1.1\r\nHost: connectivitycheck.gstatic.com\r\nConnection: close\r\n\r\n");
    CHECK(http_exchange(pport, hreq, hresp, sizeof(hresp), NULL, NULL) == 204, "Android after release -> 204");

    /* 4) Rendering this page must not consume the one-way stream. */
    snprintf(hreq, sizeof(hreq), "GET /?t=%s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nConnection: close\r\n\r\n", tok, wport);
    CHECK(http_exchange(wport, hreq, hresp, sizeof(hresp), NULL, NULL) == 200, "Safari token page 200");
    CHECK(!strstr(hresp, "<img") && !strstr(hresp, "/photo/full?t=") &&
          strstr(hresp, "/photo/download?t=") && strstr(hresp, "Download Original"),
          "Safari page offers a single explicit download");

    /* Stream the 192 KiB payload TWICE in the SAME session (R246 M-1 Safari dual-GET rewind!):
     * GET #1: /photo/full?t=<tok> (explicit legacy client) -> triggers SCM_RIGHTS rewind ->
     * GET #2: /photo/download?t=<tok> (download button) -> both 0-byte SHA-256 diff! */
    pid_t dl_pid = fork();
    if (dl_pid == 0) {
        char got_sha1[65] = {0}, got_sha2[65] = {0};
        size_t got_len1 = 0, got_len2 = 0;
        snprintf(hreq, sizeof(hreq),
                 "GET /photo/full?t=%s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nConnection: close\r\n\r\n", tok, wport);
        int c1 = http_exchange(wport, hreq, hresp, sizeof(hresp), (uint8_t *)got_sha1, &got_len1);
        bool ok1 = (c1 == 200 && strstr(hresp, "Content-Type: image/jpeg") != NULL &&
                    got_len1 == psz && strcmp(got_sha1, exp_sha) == 0);
        snprintf(hreq, sizeof(hreq),
                 "GET /photo/download?t=%s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nConnection: close\r\n\r\n", tok, wport);
        int c2 = http_exchange(wport, hreq, hresp, sizeof(hresp), (uint8_t *)got_sha2, &got_len2);
        bool ok2 = (c2 == 200 && strstr(hresp, "attachment") != NULL &&
                    got_len2 == psz && strcmp(got_sha2, exp_sha) == 0);
        _exit((ok1 && ok2) ? 0 : 9);
    }
    for (int pass = 0; pass < 2; pass++) {
        for (size_t off = 0; off < psz; off += KSHM_MAX_CHUNK) {
            size_t clen = psz - off > KSHM_MAX_CHUNK ? KSHM_MAX_CHUNK : psz - off;
            uint32_t roff = (uint32_t)(((off / KSHM_MAX_CHUNK) % 3u) * KSHM_MAX_CHUNK);
            memcpy(ring + roff, payload + off, clen);
            issue(ctrl, KSHM_CMD_DATA_CHUNK, &seq, 2, KSHM_MODE_WEBDROP_PORTAL,
                  roff, (uint32_t)clen, psz, kshm_crc32(payload + off, clen), 0);
            CHECK(wait_ack(st, seq) == KSHM_STATE_RUNNING, "safari chunk ack");
        }
        issue(ctrl, KSHM_CMD_DATA_EOF, &seq, 2, KSHM_MODE_WEBDROP_PORTAL, 0, 0, psz, 0, 0);
        uint32_t eof_st = wait_ack(st, seq);
        if (pass == 0) {
            CHECK(eof_st == KSHM_STATE_REWIND, "R246 M-1: pass 1 DATA_EOF -> KSHM_STATE_REWIND!");
        } else {
            CHECK(eof_st == KSHM_STATE_IDLE, "R246 M-1: pass 2 DATA_EOF -> KSHM_STATE_IDLE!");
        }
    }
    int dwst = 0;
    CHECK(waitpid(dl_pid, &dwst, 0) == dl_pid && WIFEXITED(dwst) && WEXITSTATUS(dwst) == 0,
          "R246 M-1: Safari 2x GETs (/photo/full + /photo/download) 0-byte SHA-256 diff!");

    /* === TEST B2 (R248 M-1): Single-GET /photo/full natural completion (NO /photo/download!) === */
    /* Simulates iPhone user long-pressing "Save to Photos": sendd exits 0 cleanly after grace_ms (600ms)
     * even though meta->ttl=600s, and kboot reports KSHM_STATE_IDLE (err=0, downloads_ok=1)! */
    memset(meta, 0, sizeof(*meta));
    strcpy(meta->filename, "DSC_4024.JPG");
    strcpy(meta->bind_ip, "127.0.0.1");
    strcpy(meta->url_token, tok);
    meta->port = (uint32_t)wport;
    meta->ttl = 600;
    meta->idle = 60;
    meta->flags = KSHM_META_FLAG_TOKEN_AUTH | KSHM_META_FLAG_ALLOW_LOOPBACK;
    issue(ctrl, KSHM_CMD_SESS_START, &seq, 3, KSHM_MODE_WEBDROP, 0, 0, psz, 0, 0);
    CHECK(wait_ack(st, seq) == KSHM_STATE_RUNNING, "R248 M-1 single-GET session running");

    pid_t sg_pid = fork();
    if (sg_pid == 0) {
        char got_sha[65] = {0};
        size_t got_len = 0;
        snprintf(hreq, sizeof(hreq),
                 "GET /photo/full?t=%s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nConnection: close\r\n\r\n", tok, wport);
        int code = http_exchange(wport, hreq, hresp, sizeof(hresp), (uint8_t *)got_sha, &got_len);
        bool ok = (code == 200 && strstr(hresp, "Content-Type: image/jpeg") != NULL &&
                   got_len == psz && strcmp(got_sha, exp_sha) == 0);
        _exit(ok ? 0 : 9);
    }
    for (size_t off = 0; off < psz; off += KSHM_MAX_CHUNK) {
        size_t clen = psz - off > KSHM_MAX_CHUNK ? KSHM_MAX_CHUNK : psz - off;
        uint32_t roff = (uint32_t)(((off / KSHM_MAX_CHUNK) % 3u) * KSHM_MAX_CHUNK);
        memcpy(ring + roff, payload + off, clen);
        issue(ctrl, KSHM_CMD_DATA_CHUNK, &seq, 3, KSHM_MODE_WEBDROP,
              roff, (uint32_t)clen, psz, kshm_crc32(payload + off, clen), 0);
        CHECK(wait_ack(st, seq) == KSHM_STATE_RUNNING, "R248 M-1 chunk ack");
    }
    issue(ctrl, KSHM_CMD_DATA_EOF, &seq, 3, KSHM_MODE_WEBDROP, 0, 0, psz, 0, 0);
    CHECK(wait_ack(st, seq) == KSHM_STATE_IDLE && st->err_code == KSHM_OK && out->downloads_ok == 1u,
          "R248 M-1: single-GET /photo/full naturally exited 0 -> KSHM_STATE_IDLE (err=0, dl=1)!");
    int sgst = 0;
    CHECK(waitpid(sg_pid, &sgst, 0) == sg_pid && WIFEXITED(sgst) && WEXITSTATUS(sgst) == 0,
          "R248 M-1: single-GET /photo/full 0-byte SHA-256 diff!");

    /* === TEST B3 (R253 M-1): Paced GET /photo/download crossing 500 ms grace boundary === */
    /* Child sleeps 350 ms after GET /photo/full, then starts GET /photo/download while parent
     * paces chunks across > 360 ms (crossing 500 ms grace boundary at ~710 ms!).
     * Must NOT truncate mid-body: 100% bytes, exact SHA-256, sendd exit 0, KSHM_STATE_IDLE! */
    memset(meta, 0, sizeof(*meta));
    strcpy(meta->filename, "DSC_4024.JPG");
    strcpy(meta->bind_ip, "127.0.0.1");
    strcpy(meta->url_token, tok);
    meta->port = (uint32_t)wport;
    meta->ttl = 60;
    meta->idle = 15;
    meta->flags = KSHM_META_FLAG_TOKEN_AUTH | KSHM_META_FLAG_ALLOW_LOOPBACK;
    issue(ctrl, KSHM_CMD_SESS_START, &seq, 4, KSHM_MODE_WEBDROP, 0, 0, psz, 0, 0);
    CHECK(wait_ack(st, seq) == KSHM_STATE_RUNNING, "R253 M-1 cross-grace session running");

    pid_t cg_pid = fork();
    if (cg_pid == 0) {
        char got_sha1[65] = {0}, got_sha2[65] = {0};
        size_t got_len1 = 0, got_len2 = 0;
        snprintf(hreq, sizeof(hreq),
                 "GET /photo/full?t=%s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nConnection: close\r\n\r\n", tok, wport);
        int c1 = http_exchange(wport, hreq, hresp, sizeof(hresp), (uint8_t *)got_sha1, &got_len1);
        bool ok1 = (c1 == 200 && got_len1 == psz && strcmp(got_sha1, exp_sha) == 0);
        usleep(350000); /* Sleep 350 ms into the 500 ms grace window! */
        snprintf(hreq, sizeof(hreq),
                 "GET /photo/download?t=%s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nConnection: close\r\n\r\n", tok, wport);
        int c2 = http_exchange(wport, hreq, hresp, sizeof(hresp), (uint8_t *)got_sha2, &got_len2);
        bool ok2 = (c2 == 200 && got_len2 == psz && strcmp(got_sha2, exp_sha) == 0);
        _exit((ok1 && ok2) ? 0 : 11);
    }
    for (int pass = 0; pass < 2; pass++) {
        for (size_t off = 0; off < psz; off += KSHM_MAX_CHUNK) {
            if (pass == 1) usleep(120000); /* Pace pass 2 across 3*120=360 ms -> crosses 500 ms grace! */
            size_t clen = psz - off > KSHM_MAX_CHUNK ? KSHM_MAX_CHUNK : psz - off;
            uint32_t roff = (uint32_t)(((off / KSHM_MAX_CHUNK) % 3u) * KSHM_MAX_CHUNK);
            memcpy(ring + roff, payload + off, clen);
            issue(ctrl, KSHM_CMD_DATA_CHUNK, &seq, 4, KSHM_MODE_WEBDROP,
                  roff, (uint32_t)clen, psz, kshm_crc32(payload + off, clen), 0);
            CHECK(wait_ack(st, seq) == KSHM_STATE_RUNNING, "R253 M-1 chunk ack");
        }
        issue(ctrl, KSHM_CMD_DATA_EOF, &seq, 4, KSHM_MODE_WEBDROP, 0, 0, psz, 0, 0);
        uint32_t eof_st = wait_ack(st, seq);
        if (pass == 0) {
            CHECK(eof_st == KSHM_STATE_REWIND, "R253 M-1 pass 1 -> KSHM_STATE_REWIND");
        } else {
            CHECK(eof_st == KSHM_STATE_IDLE && st->err_code == KSHM_OK && out->downloads_ok == 2u,
                  "R253 M-1 paced pass 2 crossed 500ms grace cleanly -> KSHM_STATE_IDLE (err=0, dl=2)!");
        }
    }
    int cgst = 0;
    CHECK(waitpid(cg_pid, &cgst, 0) == cg_pid && WIFEXITED(cgst) && WEXITSTATUS(cgst) == 0,
          "R253 M-1: paced GET /photo/download crossed grace with 0 truncation & 0-byte SHA-256 diff!");

    /* === TEST B4 (R256 Phase 2 + R257 H-1 & L-2): Auth-gated GET /api/konestra/status + 2-photo burst (seq 256->257!) === */
    for (int burst = 1; burst <= 2; burst++) {
        uint32_t test_seq = 255u + (uint32_t)burst; /* Tests R257 L-2 256 -> 257 monotonic 32-bit seq! */
        memset(meta, 0, sizeof(*meta));
        snprintf(meta->filename, sizeof(meta->filename), "DSC_402%d.JPG", 3 + burst);
        strcpy(meta->bind_ip, "127.0.0.1");
        strcpy(meta->url_token, tok);
        meta->port = (uint32_t)wport;
        meta->ttl = 60;
        meta->idle = 15;
        meta->flags = KSHM_META_FLAG_TOKEN_AUTH | KSHM_META_FLAG_ALLOW_LOOPBACK | KSHM_META_FLAG_P2F_FEED;
        meta->p2f_mode = 1u;
        meta->p2f_queued = (uint8_t)(2 - burst);
        meta->p2f_sent = (uint8_t)(burst - 1);
        meta->p2f_seq = (uint8_t)(((test_seq - 1u) % 255u) + 1u);
        uint32_t sid = (uint32_t)(4 + burst);
        ctrl->p2f_seq = test_seq;
        issue(ctrl, KSHM_CMD_SESS_START, &seq, sid, KSHM_MODE_WEBDROP, 0, 0, psz, 0, 0);
        CHECK(wait_ack(st, seq) == KSHM_STATE_RUNNING, "R256 P2F feed session running");

        /* R257 H-1: Unauthenticated AND wrong-token GET /api/konestra/status MUST return 403 Forbidden! */
        snprintf(hreq, sizeof(hreq),
                 "GET /api/konestra/status HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nConnection: close\r\n\r\n", wport);
        CHECK(http_exchange(wport, hreq, hresp, sizeof(hresp), NULL, NULL) == 403,
              "R257 H-1: unauthenticated GET /api/konestra/status MUST return 403!");
        const char *bad_tok = (!strcmp(tok, "00000000")) ? "ffffffff" : "00000000";
        snprintf(hreq, sizeof(hreq),
                 "GET /api/konestra/status?t=%s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nConnection: close\r\n\r\n",
                 bad_tok, wport);
        CHECK(http_exchange(wport, hreq, hresp, sizeof(hresp), NULL, NULL) == 403,
              "R257 H-1: wrong-token GET /api/konestra/status MUST return 403!");

        /* Authenticated GET /api/konestra/status?t=<tok> returns 200 OK with exact 32-bit seq (256/257)! */
        snprintf(hreq, sizeof(hreq),
                 "GET /api/konestra/status?t=%s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nConnection: close\r\n\r\n",
                 tok, wport);
        CHECK(http_exchange(wport, hreq, hresp, sizeof(hresp), NULL, NULL) == 200,
              "R257 H-1: authenticated GET /api/konestra/status?t= -> 200 OK");
        char exp_json[192];
        snprintf(exp_json, sizeof(exp_json),
                 "{\"seq\":%u,\"filename\":\"DSC_402%d.JPG\",\"size\":%zu,"
                 "\"downloads_ok\":0,\"p2f_queued\":%d,\"p2f_sent\":%d}",
                 test_seq, 3 + burst, psz, 2 - burst, burst - 1);
        CHECK(strstr(hresp, exp_json) != NULL, "R256+R257 status JSON matches exact burst telemetry!");

        snprintf(hreq, sizeof(hreq),
                 "GET /?t=%s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nConnection: close\r\n\r\n", tok, wport);
        char exp_fetch[96];
        snprintf(exp_fetch, sizeof(exp_fetch), "/api/konestra/status?t=%s", tok);
        CHECK(http_exchange(wport, hreq, hresp, sizeof(hresp), NULL, NULL) == 200 &&
              strstr(hresp, exp_fetch) != NULL &&
              strstr(hresp, "Protect/Star-to-Fly") != NULL,
              "R257 H-1: WebDrop page JS passes ?t=<tok> to /api/konestra/status");

        pid_t p2_pid = fork();
        if (p2_pid == 0) {
            char got_sha[65] = {0};
            size_t got_len = 0;
            snprintf(hreq, sizeof(hreq),
                     "GET /photo/download?t=%s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nConnection: close\r\n\r\n", tok, wport);
            int code = http_exchange(wport, hreq, hresp, sizeof(hresp), (uint8_t *)got_sha, &got_len);
            _exit((code == 200 && got_len == psz && strcmp(got_sha, exp_sha) == 0) ? 0 : 12);
        }
        for (size_t off = 0; off < psz; off += KSHM_MAX_CHUNK) {
            size_t clen = psz - off > KSHM_MAX_CHUNK ? KSHM_MAX_CHUNK : psz - off;
            uint32_t roff = (uint32_t)(((off / KSHM_MAX_CHUNK) % 3u) * KSHM_MAX_CHUNK);
            memcpy(ring + roff, payload + off, clen);
            issue(ctrl, KSHM_CMD_DATA_CHUNK, &seq, sid, KSHM_MODE_WEBDROP,
                  roff, (uint32_t)clen, psz, kshm_crc32(payload + off, clen), 0);
            CHECK(wait_ack(st, seq) == KSHM_STATE_RUNNING, "R256 burst chunk ack");
        }
        issue(ctrl, KSHM_CMD_DATA_EOF, &seq, sid, KSHM_MODE_WEBDROP, 0, 0, psz, 0, 0);
        CHECK(wait_ack(st, seq) == KSHM_STATE_IDLE && st->err_code == KSHM_OK && out->downloads_ok == 1u,
              "R256 P2F burst photo finished cleanly");
        int p2st = 0;
        CHECK(waitpid(p2_pid, &p2st, 0) == p2_pid && WIFEXITED(p2st) && WEXITSTATUS(p2st) == 0,
              "R256 P2F burst photo 0-byte SHA-256 diff!");
    }

    /* === TEST C: Ordered KSHM_CMD_NET_DOWN + R266 C-2/C-3 negative checks + DAEMON_EXIT === */
    /* R266 [C-3]: Simulate ip link down failure -> kboot MUST report KSHM_STATE_ERROR, NOT fake NET_DOWN! */
    snprintf(sp, sizeof(sp), "%s/ip", bin_dir);
    write_exec_script(sp, "#!/bin/sh\nif [ \"$1\" = \"link\" ] && [ \"$4\" = \"down\" ]; then exit 1; fi\nexit 0\n");
    issue(ctrl, KSHM_CMD_NET_DOWN, &seq, 0, 0, 0, 0, 0, 0, KSHM_NET_DOWN_FLAG_OWNER);
    CHECK(wait_ack(st, seq) == KSHM_STATE_ERROR && st->err_code == KSHM_ERR_IO,
          "R266 C-3: kboot returns genuine KSHM_STATE_ERROR when wlan0 down fails (never fakes NET_DOWN)!");

    /* Restore working ip -> retry NET_DOWN -> genuine KSHM_STATE_NET_DOWN! */
    write_exec_script(sp, "#!/bin/sh\nexit 0\n");
    issue(ctrl, KSHM_CMD_NET_DOWN, &seq, 0, 0, 0, 0, 0, 0, KSHM_NET_DOWN_FLAG_OWNER);
    CHECK(wait_ack(st, seq) == KSHM_STATE_NET_DOWN, "ordered NET_DOWN ACK");
    CHECK(access("/tmp/konestra/hostapd.conf", F_OK) != 0 && access("/tmp/konestra/udhcpd.conf", F_OK) != 0,
          "/tmp/konestra net files cleaned");

    /* R267 [H-1]: Dead udhcpd MUST cause AP_START readiness failure (never fake AP_READY!) */
    snprintf(sp, sizeof(sp), "%s/udhcpd", bin_dir);
    write_exec_script(sp, "#!/bin/sh\nexit 1\n");
    memset(meta, 0, sizeof(*meta));
    meta->flags = KSHM_META_FLAG_ALLOW_LOOPBACK;
    strcpy(meta->ap_prefix, "Z5II-");
    issue(ctrl, KSHM_CMD_WIFI_AP_START, &seq, 0, 0, 0, 0, 0, 0, 0);
    CHECK(wait_ack(st, seq) == KSHM_STATE_ERROR && st->err_code == KSHM_ERR_NO_WIFI,
          "R267 H-1: AP_START fails cleanly when udhcpd exits early!");
    write_exec_script(sp, "#!/bin/sh\ntrap 'exit 0' TERM INT\nsleep 30\n");

    /* R266 [C-2]: Latch BORROW_ONLY via WIFI_QUERY -> STA_JOIN, AP_START, NET_DOWN MUST ALL reject! */
    issue(ctrl, KSHM_CMD_WIFI_QUERY, &seq, 0, 0, 0, 0, 0, 0, KSHM_META_FLAG_BORROW_ONLY);
    (void)wait_ack(st, seq);
    memset(meta, 0, sizeof(*meta));
    meta->sta_net_count = 1;
    strcpy(meta->sta_nets[0].ssid, "ShouldReject");
    strcpy(meta->sta_nets[0].psk, "12345678");
    issue(ctrl, KSHM_CMD_WIFI_STA_JOIN, &seq, 0, 0, 0, 0, 0, 0, 0);
    CHECK(wait_ack(st, seq) == KSHM_STATE_ERROR && st->err_code == KSHM_ERR_BAD_STATE,
          "R266 C-2: kboot REJECTS STA_JOIN in BORROW_ONLY mode!");
    memset(meta, 0, sizeof(*meta));
    strcpy(meta->ap_prefix, "Z5II-");
    issue(ctrl, KSHM_CMD_WIFI_AP_START, &seq, 0, 0, 0, 0, 0, 0, 0);
    CHECK(wait_ack(st, seq) == KSHM_STATE_ERROR && st->err_code == KSHM_ERR_BAD_STATE,
          "R266 C-2: kboot REJECTS AP_START in BORROW_ONLY mode!");
    issue(ctrl, KSHM_CMD_NET_DOWN, &seq, 0, 0, 0, 0, 0, 0, 0);
    CHECK(wait_ack(st, seq) == KSHM_STATE_ERROR && st->err_code == KSHM_ERR_BAD_STATE,
          "R266 C-2: kboot REJECTS NET_DOWN in BORROW_ONLY mode (never touches stock wlan0)!");

    issue(ctrl, KSHM_CMD_DAEMON_EXIT, &seq, 0, 0, 0, 0, 0, 0, 0);
    CHECK(wait_ack(st, seq) == KSHM_STATE_EXITED, "kboot clean exit");
    int kwst = 0;
    CHECK(waitpid(kpid, &kwst, 0) == kpid && WIFEXITED(kwst) && WEXITSTATUS(kwst) == 0, "kboot exit 0");

    free(payload);
    munmap(base, KSHM_TOTAL_SIZE);
    close(sfd);
    unlink(shm_path);
    unlink(lock_path);
    char rmcmd[300];
    snprintf(rmcmd, sizeof(rmcmd), "rm -rf %s", td);
    int rrc = system(rmcmd);
    CHECK(rrc == 0, "cleanup tmp dir");
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
#ifdef Z5_V060
    QrMinMatrix qr;
    CHECK(!qr_min_encode_text("no lease",QR_ECC_L,&qr),"refuse QR without lease");
    qr_lease=true;
    char join[96];
    CHECK(wd_format_wifi_qr(join,sizeof join,"unit;1","test:only") &&
          strcmp(join,"WIFI:T:WPA;S:unit\\;1;P:test\\:only;;")==0,"QR escape");
#endif
    const char *kboot_bin = argc > 1 ? argv[1] : NULL;
    const char *sendd_bin = argc > 2 ? argv[2] : NULL;
    const char *qr_dump   = argc > 3 ? argv[3] : NULL;

    test_qr_encoder_and_rle(qr_dump);
    test_wifi_cfg_and_ctrlwm();
    test_playback_photo_resolver();
    test_dns_portal_responder();
    if (kboot_bin && sendd_bin) {
        test_live_dual_mode_and_portal(kboot_bin, sendd_bin);
    }
    printf("PHASE1_HOST_UNIT_PASS checks=%d\n", checks);
    return 0;
}
