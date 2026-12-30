// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "v050/batt_hud.h"

static unsigned g_civac_calls, g_cvac_calls;
static void mock_civac(const void *addr, size_t len) {
    assert(addr != NULL && len > 0);
    g_civac_calls++;
}
static void mock_cvac(const void *addr, size_t len) {
    assert(addr != NULL && len > 0);
    g_cvac_calls++;
}

static void check_rect_only_sentinels(const BattHudSurface *s) {
    unsigned non_zero = 0, fg_pixels = 0;
    for (unsigned y = 0; y < s->height; y++) {
        for (unsigned x = 0; x < s->width; x++) {
            uint8_t a = s->alpha[(size_t)y * s->alpha_stride + x];
            bool inside = (x >= BATT_HUD_X && x < BATT_HUD_X + BATT_HUD_W &&
                           y >= BATT_HUD_Y && y < BATT_HUD_Y + BATT_HUD_H);
            if (!inside) {
                assert(a == 0u);
            } else if (a != 0u) {
                assert(batt_hud_is_sentinel(a));
                non_zero++;
                if (a == BATT_HUD_ALPHA_FG) fg_pixels++;
            }
        }
    }
    assert(non_zero > 1500u);
    assert(fg_pixels > 40u);
}

static void check_surface_clean(const BattHudSurface *s, unsigned exempt_x, unsigned exempt_y, uint8_t exempt_a) {
    for (unsigned y = 0; y < s->height; y++) {
        for (unsigned x = 0; x < s->width; x++) {
            uint8_t a = s->alpha[(size_t)y * s->alpha_stride + x];
            if (x == exempt_x && y == exempt_y) {
                assert(a == exempt_a);
            } else {
                assert(a == 0u);
            }
        }
    }
}

static void test_mmio_bitfields_and_multibank(void) {
    BattHudMmio r;
    memset(&r, 0, sizeof r);
    /* Verified P0 bitfields:
     *  +0x2100: bits[1:0] == 3
     *  +0x2200: bits[2:0] == 6 (upper bits [5:4] non-zero, e.g. 0x16 or 0x36!)
     *  +0x2214: bits[17:16] == active YUV bank 0..3
     *  +0x2580 / +0x25C0: lower 16 bits are stride, upper 16 bits may be non-zero! */
    r.osd_on = 0x80000003u;
    r.en     = 0x00000001u;
    r.fmt    = 0x00000036u; /* upper bits [5:4] set, (0x36 & 7) == 6 */
    r.size   = (682u << 16) | 1024u;
    r.ystr   = 0xABCD0000u | 2048u; /* non-zero upper 16 bits! */
    r.astr   = 0x12340000u | 1024u; /* non-zero upper 16 bits! */
    r.alp_lo = 0x1E600000u;
    r.alp_hi = 0x0000000Eu; /* 0xE1E600000 -> 0xA1E600000 */
    for (unsigned b = 0; b < 4u; b++) {
        uint64_t pa = 0xE1E000000ULL + (uint64_t)b * 0x400000ULL;
        r.yuv_lo[b] = (uint32_t)(pa & 0xFFFFFFFFu);
        r.yuv_hi[b] = (uint32_t)((pa >> 32) & 0xFu);
    }

    /* Multi-bank YUV selection across all 4 banks (0..3) */
    for (unsigned b = 0; b < 4u; b++) {
        r.bank_sel = 0xFF000000u | (b << 16) | 0x00FFu;
        BattHudSurface out;
        assert(batt_hud_parse_mmio(&r, &out));
        assert(out.width == 1024u && out.height == 682u);
        assert(out.yuv_stride == 2048u && out.alpha_stride == 1024u);
        assert((uintptr_t)out.yuv == (uintptr_t)(0xA1E000000ULL + (uint64_t)b * 0x400000ULL));
        assert((uintptr_t)out.alpha == (uintptr_t)0xA1E600000ULL);
    }

    /* Format upper bits [5:4] set (0x16 & 7 == 6) accepted; wrong low 3 bits (0x15) rejected */
    BattHudSurface out;
    r.fmt = 0x16u;
    assert(batt_hud_parse_mmio(&r, &out));
    r.fmt = 0x15u;
    assert(!batt_hud_parse_mmio(&r, &out));
    r.fmt = 0x16u;

    /* +0x2100 & 3 != 3 MUST be rejected (0, 1, 2 all rejected; 3 accepted) */
    for (unsigned bad = 0; bad < 3u; bad++) {
        r.osd_on = 0xFFFF0000u | bad;
        assert(!batt_hud_parse_mmio(&r, &out));
    }
    r.osd_on = 3u;
    assert(batt_hud_parse_mmio(&r, &out));

    /* +0x2640 bit 0 == 0 rejected */
    r.en = 0xFFFFFFFEu;
    assert(!batt_hud_parse_mmio(&r, &out));
}

int main(void) {
    /* 1. Bus PA -> Cacheable DDR VA translation & bounds checks */
    assert(batt_hud_bus_to_va(0x61E4FE400ULL, 0x258000u) == 0xA1E4FE400ULL);
    assert(batt_hud_bus_to_va(0xE1E4FE400ULL, 0x258000u) == 0xA1E4FE400ULL);
    assert(batt_hud_bus_to_va(0xA1E4FE400ULL, 0x258000u) == 0xA1E4FE400ULL);
    assert(batt_hud_bus_to_va(0x000000000ULL, 0x1000u) == 0u);
    assert(batt_hud_bus_to_va(0xE3FFF0000ULL, 0x20000u) == 0u);
    assert(batt_hud_bus_to_va(0x63FFF0000ULL, 0x20000u) == 0u);

    /* 2. P0 DU1 MMIO bitfields + multi-bank YUV (B3) */
    test_mmio_bitfields_and_multibank();

    /* 3. Label formatting */
    char txt[5];
    batt_hud_format(txt, 100u, false, true);  assert(strcmp(txt, "100%") == 0);
    batt_hud_format(txt, 85u, false, true);   assert(strcmp(txt, "85%") == 0);
    batt_hud_format(txt, 7u, false, true);    assert(strcmp(txt, "7%") == 0);
    batt_hud_format(txt, 0u, true, true);     assert(strcmp(txt, "EXT") == 0);
    batt_hud_format(txt, 50u, false, false);  assert(strcmp(txt, "--%") == 0);
    batt_hud_format(txt, 101u, false, true);  assert(strcmp(txt, "--%") == 0);

    /* 4. Format 6 YUYV/A8 rendering across 3 triple-buffered planes */
    const unsigned W = 1024u, H = 682u;
    const unsigned YSTR = W * 2u, ASTR = W;
    uint8_t *yuv[3], *alp[3];
    BattHudSurface surfs[3];
    for (unsigned i = 0; i < 3; i++) {
        yuv[i] = calloc((size_t)YSTR * H, 1);
        alp[i] = calloc((size_t)ASTR * H, 1);
        assert(yuv[i] && alp[i]);
        surfs[i] = (BattHudSurface){yuv[i], alp[i], W, H, YSTR, ASTR};
    }

    BattHudState st;
    memset(&st, 0, sizeof st);
    assert(batt_hud_paint_surface(&st, &surfs[0], 85u, false, true, mock_civac, mock_cvac));
    check_rect_only_sentinels(&surfs[0]);
    assert(st.paints == 1u && st.mru_count == 1u && st.drawn);
    /* Both arow AND yrow cleaned+invalidated with DC CIVAC (2*H) and cleaned with DC CVAC (2*H) */
    assert(g_civac_calls == BATT_HUD_H * 2u && g_cvac_calls == BATT_HUD_H * 2u);

    assert(batt_hud_paint_surface(&st, &surfs[0], 15u, false, true, mock_civac, mock_cvac));
    assert(batt_hud_paint_surface(&st, &surfs[1], 7u, false, true, mock_civac, mock_cvac));
    assert(batt_hud_paint_surface(&st, &surfs[2], 100u, true, true, mock_civac, mock_cvac));
    assert(st.mru_count == 3u && st.paints == 4u && st.collisions == 0u);
    for (unsigned i = 0; i < 3; i++) check_rect_only_sentinels(&surfs[i]);

    /* 5. Alpha-occupancy guard: Nikon non-sentinel pixel (0xFF) MUST abort without mutation */
    uint8_t *yuv_col = calloc((size_t)YSTR * H, 1);
    uint8_t *alp_col = calloc((size_t)ASTR * H, 1);
    assert(yuv_col && alp_col);
    BattHudSurface scol = {yuv_col, alp_col, W, H, YSTR, ASTR};
    alp_col[(size_t)(BATT_HUD_Y + 5u) * ASTR + (BATT_HUD_X + 12u)] = 0xFFu;
    yuv_col[(size_t)(BATT_HUD_Y + 5u) * YSTR + (BATT_HUD_X + 12u) * 2u] = 0xAAu;
    unsigned prev_paints = st.paints;
    assert(!batt_hud_paint_surface(&st, &scol, 90u, false, true, mock_civac, mock_cvac));
    assert(st.collisions == 1u && st.paints == prev_paints);
    for (size_t i = 0; i < (size_t)ASTR * H; i++) {
        size_t target = (size_t)(BATT_HUD_Y + 5u) * ASTR + (BATT_HUD_X + 12u);
        assert(alp_col[i] == (i == target ? 0xFFu : 0x00u));
    }
    assert(yuv_col[(size_t)(BATT_HUD_Y + 5u) * YSTR + (BATT_HUD_X + 12u) * 2u] == 0xAAu);

    /* 6. Geometry-checked 3-slot MRU wipe (B2):
     *    a) Active DU1 matching geometry clears all sentinels across 3 planes
     *       while preserving a Nikon native pixel (0xC0) written over plane 1. */
    const unsigned nx = BATT_HUD_X + 10u, ny = BATT_HUD_Y + 10u;
    alp[1][(size_t)ny * ASTR + nx] = 0xC0u;
    unsigned civac_before = g_civac_calls;
    batt_hud_wipe_mru_checked(&st, true, &surfs[0], mock_civac, mock_cvac);
    assert(!st.drawn && st.mru_count == 0u && st.wipes == 1u && st.stale_skips == 0u);
    assert(g_civac_calls == civac_before + 3u * BATT_HUD_H * 2u); /* symmetrical arow+yrow CIVAC */
    check_surface_clean(&surfs[0], W, H, 0u);
    check_surface_clean(&surfs[1], nx, ny, 0xC0u);
    check_surface_clean(&surfs[2], W, H, 0u);

    /*    b) Stale-plane skip when DU1 clock is OFF (du1_active == false):
     *       MUST clear mru[] WITHOUT writing a single byte to cached DDR! */
    assert(batt_hud_paint_surface(&st, &surfs[0], 77u, false, true, mock_civac, mock_cvac));
    uint8_t saved_a = alp[0][(size_t)(BATT_HUD_Y + 2u) * ASTR + (BATT_HUD_X + 2u)];
    assert(batt_hud_is_sentinel(saved_a));
    batt_hud_wipe_mru_checked(&st, false, NULL, mock_civac, mock_cvac);
    assert(st.mru_count == 0u && !st.drawn && st.stale_skips == 1u);
    assert(alp[0][(size_t)(BATT_HUD_Y + 2u) * ASTR + (BATT_HUD_X + 2u)] == saved_a);

    /*    c) Stale-plane skip when LCD (1024x682) -> EVF (1280x960) geometry changes! */
    memset(alp[0], 0, (size_t)ASTR * H);
    assert(batt_hud_paint_surface(&st, &surfs[0], 66u, false, true, mock_civac, mock_cvac));
    uint8_t saved_a2 = alp[0][(size_t)(BATT_HUD_Y + 2u) * ASTR + (BATT_HUD_X + 2u)];
    uint8_t evf_dummy[4] = {0};
    BattHudSurface evf_ref = {evf_dummy, evf_dummy, 1280u, 960u, 2560u, 1280u};
    batt_hud_wipe_mru_checked(&st, true, &evf_ref, mock_civac, mock_cvac);
    assert(st.mru_count == 0u && !st.drawn && st.stale_skips == 2u);
    assert(alp[0][(size_t)(BATT_HUD_Y + 2u) * ASTR + (BATT_HUD_X + 2u)] == saved_a2);

    /* 7. Invalid / degenerate surface rejection */
    BattHudSurface small = {yuv[0], alp[0], 64u, 64u, 128u, 64u};
    assert(!batt_hud_paint_surface(&st, &small, 50u, false, true, mock_civac, mock_cvac));

    for (unsigned i = 0; i < 3; i++) { free(yuv[i]); free(alp[i]); }
    free(yuv_col); free(alp_col);
    printf("PASS test_batt_hud (B1-B3: DU1 multi-bank 0..3, fmt/stride/2100 masks, DC CIVAC, stale-plane skip)\n");
    return 0;
}
