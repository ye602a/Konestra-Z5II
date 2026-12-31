/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#include "emulora15_mipu.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_checks = 0;

static void check(int cond, const char *msg) {
    g_checks++;
    if (!cond) {
        fprintf(stderr, "FAIL: %s\n", msg);
        exit(1);
    }
}

static void make_identity(Em15Table *t) {
    memset(t, 0, sizeof(*t));
    for (uint32_t k = 0; k < EM15_SECTORS; k++) {
        t->h[0][k] = 256u;
        t->h[3][k] = 256u;
    }
    for (uint32_t c = 0; c < EM15_RGB_LANES; c++) {
        for (uint32_t j = 0; j < EM15_RGB_KNOTS; j++) {
            t->rgb[c][j] = (uint16_t)(j == 64u ? 4095u : j * 64u);
        }
    }
}

static void make_vivid_native(Em15Table *t) {
    make_identity(t);
    for (uint32_t k = 0; k < EM15_SECTORS; k++) {
        int32_t a = 240 + (int32_t)((k * 5u) % 41u) - 10;
        int32_t b = (int32_t)((k * 7u) % 37u) - 18;
        int32_t c = -b;
        int32_t d = 238 + (int32_t)((k * 3u) % 31u) - 8;
        int32_t e = (int32_t)((k * 11u) % 29u) - 14;
        int32_t f = (int32_t)((k * 13u) % 25u) - 12;
        t->h[0][k] = (uint16_t)((uint32_t)a & 1023u);
        t->h[1][k] = (uint16_t)((uint32_t)b & 1023u);
        t->h[2][k] = (uint16_t)((uint32_t)c & 1023u);
        t->h[3][k] = (uint16_t)((uint32_t)d & 1023u);
        t->h[4][k] = (uint16_t)((uint32_t)e & 1023u);
        t->h[5][k] = (uint16_t)((uint32_t)f & 1023u);
    }
    /* Non-identity native curve */
    for (uint32_t c = 0; c < EM15_RGB_LANES; c++) {
        for (uint32_t j = 1; j < 64u; j++) {
            int32_t v = (int32_t)(j * 64u);
            int32_t bend = (int32_t)(c == 0 ? 48 : c == 1 ? 16 : -24);
            v += (int32_t)(((int64_t)(v - 2048) * v * (4095 - v)) / (4095LL * 2048LL * 4LL));
            v += bend * (int32_t)(v * (4095 - v)) / (4095 * 1024);
            if (v <= (int32_t)t->rgb[c][j - 1]) v = (int32_t)t->rgb[c][j - 1] + 1;
            if (v > 4095 - (int32_t)(64u - j)) v = 4095 - (int32_t)(64u - j);
            t->rgb[c][j] = (uint16_t)v;
        }
    }
}

static void make_bw_filter(Em15Table *t) {
    memset(t, 0, sizeof(*t));
    for (uint32_t k = 0; k < EM15_SECTORS; k++) {
        int32_t e = -180 + (int32_t)((k * 17u) % 60u);
        int32_t f = 220 - (int32_t)((k * 13u) % 50u);
        t->h[4][k] = (uint16_t)((uint32_t)e & 1023u);
        t->h[5][k] = (uint16_t)((uint32_t)f & 1023u);
    }
    for (uint32_t c = 0; c < EM15_RGB_LANES; c++) {
        for (uint32_t j = 0; j < EM15_RGB_KNOTS; j++) {
            t->rgb[c][j] = (uint16_t)(j == 64u ? 4095u : j * 64u);
        }
    }
}

static void make_color_film(Em15Table *t) {
    memset(t, 0, sizeof(*t));
    for (uint32_t k = 0; k < EM15_SECTORS; k++) {
        int32_t a = 280 + (int32_t)((k * 9u) % 50u) - 25;
        int32_t b = (int32_t)((k * 7u) % 41u) - 20;
        int32_t c = (int32_t)((k * 5u) % 35u) - 17;
        int32_t d = 270 + (int32_t)((k * 11u) % 45u) - 22;
        int32_t e = (int32_t)((k * 13u) % 61u) - 30;
        int32_t f = (int32_t)((k * 17u) % 57u) - 28;
        t->h[0][k] = (uint16_t)((uint32_t)a & 1023u);
        t->h[1][k] = (uint16_t)((uint32_t)b & 1023u);
        t->h[2][k] = (uint16_t)((uint32_t)c & 1023u);
        t->h[3][k] = (uint16_t)((uint32_t)d & 1023u);
        t->h[4][k] = (uint16_t)((uint32_t)e & 1023u);
        t->h[5][k] = (uint16_t)((uint32_t)f & 1023u);
    }
    for (uint32_t j = 0; j < EM15_RGB_KNOTS; j++) {
        int32_t x = (int32_t)(j == 64u ? 4095u : j * 64u);
        /* Deliberate S-curve + warm tint */
        int32_t base = x + (x - 2048) * (x * (4095 - x) / 4095) / 4096;
        int32_t r = base + (x * (4095 - x) / 4095) / 14;
        int32_t g = base;
        int32_t b = base - (x * (4095 - x) / 4095) / 16;
        t->rgb[0][j] = (uint16_t)(j == 0 ? 0 : j == 64 ? 4095 : r < 0 ? 0 : r > 4095 ? 4095 : r);
        t->rgb[1][j] = (uint16_t)(j == 0 ? 0 : j == 64 ? 4095 : g < 0 ? 0 : g > 4095 ? 4095 : g);
        t->rgb[2][j] = (uint16_t)(j == 0 ? 0 : j == 64 ? 4095 : b < 0 ? 0 : b > 4095 ? 4095 : b);
    }
    for (uint32_t c = 0; c < 3u; c++) {
        int32_t tmp[65];
        for (uint32_t j = 0; j < 65u; j++) tmp[j] = (int32_t)t->rgb[c][j];
        em15_pav_monotone_rgb65(tmp, t->rgb[c], 1, 1);
    }
}

static void test_pav(void) {
    int32_t dec[65];
    uint16_t out[65];
    for (int i = 0; i < 65; i++) dec[i] = 4095 - i * 64;
    em15_pav_monotone_rgb65(dec, out, 0, 1);
    check(out[0] == 0u && out[64] == 4095u, "PAV non-strict anchors");
    for (int i = 1; i < 65; i++) check(out[i] >= out[i - 1], "PAV non-strict monotonic");

    em15_pav_monotone_rgb65(dec, out, 1, 1);
    check(out[0] == 0u && out[64] == 4095u, "PAV strict anchors");
    for (int i = 1; i < 65; i++) check(out[i] > out[i - 1], "PAV strict monotonic");

    /* Exact L2 regression test on interior plateau with strict=0, anchor_ends=0.
     * bump[20]=1500, bump[21]=1000, bump[22]=1100, bump[23]=1150 -> 4750/4 = 1187.5 -> 1188,
     * stopping before bump[24]=1200! */
    int32_t bump[65];
    for (int i = 0; i < 65; i++) bump[i] = i * 50;
    bump[20] = 1500;
    bump[21] = 1000;
    em15_pav_monotone_rgb65(bump, out, 0, 0);
    check(out[19] == 950u && out[20] == 1188u && out[21] == 1188u &&
          out[22] == 1188u && out[23] == 1188u && out[24] == 1200u,
          "PAV exact 4-block merge average 1188");
    /* Isolated 2-element inversion: 1090, 1000 (<= bump[22]=1100) -> 1045, 1045 */
    for (int i = 0; i < 65; i++) bump[i] = i * 50;
    bump[20] = 1090;
    bump[21] = 1000;
    em15_pav_monotone_rgb65(bump, out, 0, 0);
    check(out[20] == 1045u && out[21] == 1045u && out[22] == 1100u, "PAV exact 2-block merge average 1045");
    for (int i = 1; i < 65; i++) check(out[i] >= out[i - 1], "PAV bump monotonic");

    /* 500 deterministic pseudo-random noisy curves */
    uint32_t seed = 0x15a5c321u;
    for (int trial = 0; trial < 500; trial++) {
        int32_t raw[65];
        for (int i = 0; i < 65; i++) {
            seed = seed * 1664525u + 1013904223u;
            int32_t noise = (int32_t)((seed >> 20) & 0x3ffu) - 512;
            raw[i] = i * 64 + noise;
        }
        em15_pav_monotone_rgb65(raw, out, 1, 1);
        check(out[0] == 0u && out[64] == 4095u, "PAV rand anchors");
        for (int i = 1; i < 65; i++) check(out[i] > out[i - 1], "PAV rand strict");
    }
}

static void test_pchip_and_light_less(void) {
    uint16_t row[65];
    /* Steep knee curve */
    for (int i = 0; i < 65; i++) {
        int32_t v = i < 16 ? i * 16 : i < 48 ? 256 + (i - 16) * 110 : 3776 + (i - 48) * 19;
        if (i == 64) v = 4095;
        row[i] = (uint16_t)v;
    }
    int32_t prev = -1;
    for (uint32_t x = 0; x <= 4095u; x++) {
        int32_t y = em15_pchip_eval_rgb65(row, x);
        check(y >= 0 && y <= 4095, "PCHIP bounds");
        check(y >= prev, "PCHIP monotone (zero overshoot)");
        if ((x & 63u) == 0u) check(y == (int32_t)row[x >> 6], "PCHIP exact knot");
        prev = y;
    }
    check(em15_pchip_eval_rgb65(row, 4095u) == 4095, "PCHIP exact endpoint 4095");

    /* LIGHT_LESS highlight roll-off */
    check(em15_light_less_q10(0, 1024) == 0, "LIGHT_LESS black");
    check(em15_light_less_q10(2867, 1024) == 2867, "LIGHT_LESS knee untouched");
    check(em15_light_less_q10(4095, 1024) == 4095, "LIGHT_LESS white anchored");
    check(em15_light_less_q10(3481, 1024) < 3481, "LIGHT_LESS pulls high-mids down");
    int32_t pl = -1;
    for (int32_t x = 0; x <= 4095; x++) {
        int32_t y = em15_light_less_q10(x, 1024);
        check(y >= pl, "LIGHT_LESS strictly non-decreasing");
        pl = y;
    }
}

static void test_synth_and_dual_publish(void) {
    Em15Table id, vivid, bw, color, out;
    make_identity(&id);
    make_vivid_native(&vivid);
    make_bw_filter(&bw);
    make_color_film(&color);
    check(em15_validate_table(&id), "valid id");
    check(em15_validate_table(&vivid), "valid vivid");
    check(em15_validate_table(&bw), "valid bw");
    check(em15_validate_table(&color), "valid color");
    check(em15_is_zero_chroma_table(&bw) == 1, "bw detected zero_chroma");
    check(em15_is_zero_chroma_table(&color) == 0, "color not zero_chroma");

    /* 0% exact byte-for-byte bypass */
    Em15SynthOpts o0 = {0u, 3u, 2, 1024u, 1u, 1u};
    em15_synth(&out, &vivid, &color, &o0);
    check(memcmp(&out, &vivid, sizeof(out)) == 0, "0% exact bypass");

    /* Full B&W matrix: ZeroChroma MUST zero h[0..3] and lock R==G==B at pct=100, warmth=0 */
    const Em15Table *natives[2] = {&id, &vivid};
    for (int ni = 0; ni < 2; ni++) {
        for (uint16_t pct = 0; pct <= 100u; pct += 20u) {
            for (uint8_t tone = 0; tone < 4u; tone++) {
                for (int8_t w = -2; w <= 2; w++) {
                    for (uint16_t ll = 0; ll <= 1024u; ll += 512u) {
                        Em15SynthOpts o = {pct, tone, w, ll, 1u, 1u};
                        em15_synth(&out, natives[ni], &bw, &o);
                        check(em15_validate_table(&out), "bw synth valid");
                        if (pct == 100u) {
                            for (int r = 0; r < 4; r++) {
                                for (int k = 0; k < 32; k++) {
                                    check(out.h[r][k] == 0u, "bw zero chroma H[0..3]==0");
                                }
                            }
                            if (w == 0) {
                                check(memcmp(out.rgb[0], out.rgb[1], sizeof(out.rgb[0])) == 0, "bw R==G");
                                check(memcmp(out.rgb[1], out.rgb[2], sizeof(out.rgb[1])) == 0, "bw G==B");
                            }
                        }
                    }
                }
            }
        }
    }

    /* Full color matrix: strict monotonicity + bounds + CPXS identity check */
    for (int ni = 0; ni < 2; ni++) {
        for (uint16_t pct = 0; pct <= 100u; pct += 20u) {
            for (uint8_t tone = 0; tone < 4u; tone++) {
                for (int8_t w = -2; w <= 2; w++) {
                    Em15SynthOpts o = {pct, tone, w, 512u, 0u, 1u};
                    em15_synth(&out, natives[ni], &color, &o);
                    check(em15_validate_table(&out), "color synth valid");
                    if (pct > 0u) {
                        for (int c = 0; c < 3; c++) {
                            check(out.rgb[c][0] == 0u && out.rgb[c][64] == 4095u, "color endpoints");
                            for (int j = 1; j < 65; j++) {
                                check(out.rgb[c][j] > out.rgb[c][j - 1], "color strict mono");
                            }
                        }
                    }
                }
            }
        }
    }

    /* Verify em15_cpxs_compose(id, id, 100, 0) == id */
    em15_cpxs_compose(&out, &id, &id, 100, 0);
    check(memcmp(out.h, id.h, sizeof(out.h)) == 0, "CPXS identity == identity");

    /* Verify em15_cpxs_compose(vivid, color, 100, 0) is strictly within [-512, 511] */
    em15_cpxs_compose(&out, &vivid, &color, 100, 0);
    for (int r = 0; r < 6; r++) {
        for (int k = 0; k < 32; k++) {
            check(out.h[r][k] < 1024u, "CPXS 10-bit bound");
        }
    }

    /* Verify em15_publish_dual populates BOTH Set 0 and Set 1 + RGB + optional M1 */
    uint8_t ybuf[0x560];
    memset(ybuf, 0xaa, sizeof(ybuf));
    em15_publish_dual((uintptr_t)ybuf, &out, 0);
    uint64_t m_sentinel;
    memcpy(&m_sentinel, ybuf + 0x318u, 8);
    check(m_sentinel == 0xaaaaaaaaaaaaaaaaULL, "publish_dual matrix_override=0 preserves M1");
    for (uint32_t r = 0; r < 6u; r++) {
        uint64_t p0, p1;
        memcpy(&p0, ybuf + em15_dual_y_offsets[1u + r], 8);
        memcpy(&p1, ybuf + em15_dual_y_offsets[7u + r], 8);
        check(p0 == (uint64_t)(uintptr_t)&out.h[r][0], "publish_dual Set 0");
        check(p1 == (uint64_t)(uintptr_t)&out.h[r][0], "publish_dual Set 1");
    }
    for (uint32_t c = 0; c < 3u; c++) {
        uint64_t pr;
        memcpy(&pr, ybuf + em15_dual_y_offsets[13u + c], 8);
        check(pr == (uint64_t)(uintptr_t)&out.rgb[c][0], "publish_dual RGB");
    }
    em15_publish_dual((uintptr_t)ybuf, &out, 1);
    memcpy(&m_sentinel, ybuf + 0x318u, 8);
    check(m_sentinel == (uint64_t)(uintptr_t)&out.control, "publish_dual matrix_override=1 writes M1");

    /* Check CRC32 standard test vector "123456789" == 0xCBF43926 */
    check(em15_crc32((const uint8_t *)"123456789", 9u) == 0xcbf43926u, "CRC32 check vector");
}

int main(void) {
    test_pav();
    test_pchip_and_light_less();
    test_synth_and_dual_publish();
    printf("PASS test_emulora15_c: %d checks, 0 failures\n", g_checks);
    return 0;
}
