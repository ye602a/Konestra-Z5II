// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "v050/batt_hud.h"

static unsigned g_inval_calls, g_clean_calls;
static void mock_inval(const void *addr, size_t len) {
    assert(addr != NULL && len > 0);
    g_inval_calls++;
}
static void mock_clean(const void *addr, size_t len) {
    assert(addr != NULL && len > 0);
    g_clean_calls++;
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

int main(void) {
    /* 1. Bus PA -> Cacheable DDR VA translation & bounds checks */
    assert(batt_hud_bus_to_va(0x61E4FE400ULL, 0x258000u) == 0xA1E4FE400ULL);
    assert(batt_hud_bus_to_va(0xE1E4FE400ULL, 0x258000u) == 0xA1E4FE400ULL);
    assert(batt_hud_bus_to_va(0xA1E4FE400ULL, 0x258000u) == 0xA1E4FE400ULL);
    assert(batt_hud_bus_to_va(0x000000000ULL, 0x1000u) == 0u);
    assert(batt_hud_bus_to_va(0xE3FFF0000ULL, 0x20000u) == 0u); /* overflow past 0xA40000000 */
    assert(batt_hud_bus_to_va(0x63FFF0000ULL, 0x20000u) == 0u);

    /* 2. Label formatting */
    char txt[5];
    batt_hud_format(txt, 100u, false, true);  assert(strcmp(txt, "100%") == 0);
    batt_hud_format(txt, 85u, false, true);   assert(strcmp(txt, "85%") == 0);
    batt_hud_format(txt, 7u, false, true);    assert(strcmp(txt, "7%") == 0);
    batt_hud_format(txt, 0u, true, true);     assert(strcmp(txt, "EXT") == 0);
    batt_hud_format(txt, 50u, false, false);  assert(strcmp(txt, "--%") == 0);
    batt_hud_format(txt, 101u, false, true);  assert(strcmp(txt, "--%") == 0);

    /* 3. Format 6 YUYV/A8 rendering across 3 triple-buffered planes */
    const unsigned W = 640u, H = 480u;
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
    assert(batt_hud_paint_surface(&st, &surfs[0], 85u, false, true, mock_inval, mock_clean));
    check_rect_only_sentinels(&surfs[0]);
    assert(st.paints == 1u && st.mru_count == 1u && st.drawn);
    assert(g_inval_calls == BATT_HUD_H && g_clean_calls == BATT_HUD_H * 2u);

    /* Re-paint over our own sentinels (15% amber, 7% red, EXT cyan) must succeed! */
    assert(batt_hud_paint_surface(&st, &surfs[0], 15u, false, true, mock_inval, mock_clean));
    assert(batt_hud_paint_surface(&st, &surfs[1], 7u, false, true, mock_inval, mock_clean));
    assert(batt_hud_paint_surface(&st, &surfs[2], 100u, true, true, mock_inval, mock_clean));
    assert(st.mru_count == 3u && st.paints == 4u && st.collisions == 0u);
    for (unsigned i = 0; i < 3; i++) check_rect_only_sentinels(&surfs[i]);

    /* 4. Alpha-occupancy guard: Nikon non-sentinel pixel (e.g. 0xFF) MUST abort without mutation */
    uint8_t *yuv_col = calloc((size_t)YSTR * H, 1);
    uint8_t *alp_col = calloc((size_t)ASTR * H, 1);
    assert(yuv_col && alp_col);
    BattHudSurface scol = {yuv_col, alp_col, W, H, YSTR, ASTR};
    alp_col[(size_t)(BATT_HUD_Y + 5u) * ASTR + (BATT_HUD_X + 12u)] = 0xFFu;
    yuv_col[(size_t)(BATT_HUD_Y + 5u) * YSTR + (BATT_HUD_X + 12u) * 2u] = 0xAAu;
    unsigned prev_paints = st.paints;
    assert(!batt_hud_paint_surface(&st, &scol, 90u, false, true, mock_inval, mock_clean));
    assert(st.collisions == 1u && st.paints == prev_paints);
    /* Verify zero bytes modified in collision surface */
    for (size_t i = 0; i < (size_t)ASTR * H; i++) {
        size_t target = (size_t)(BATT_HUD_Y + 5u) * ASTR + (BATT_HUD_X + 12u);
        assert(alp_col[i] == (i == target ? 0xFFu : 0x00u));
    }
    assert(yuv_col[(size_t)(BATT_HUD_Y + 5u) * YSTR + (BATT_HUD_X + 12u) * 2u] == 0xAAu);

    /* 5. 3-slot MRU wipe: clears ALL our sentinels across all 3 planes,
     *    while preserving a Nikon native pixel (0xC0) written over plane 1! */
    const unsigned nx = BATT_HUD_X + 10u, ny = BATT_HUD_Y + 10u;
    alp[1][(size_t)ny * ASTR + nx] = 0xC0u;
    batt_hud_wipe_mru(&st, mock_inval, mock_clean);
    assert(!st.drawn && st.mru_count == 0u && st.wipes == 1u);
    check_surface_clean(&surfs[0], W, H, 0u);
    check_surface_clean(&surfs[1], nx, ny, 0xC0u);
    check_surface_clean(&surfs[2], W, H, 0u);

    /* 6. Invalid / degenerate surface rejection */
    BattHudSurface small = {yuv[0], alp[0], 64u, 64u, 128u, 64u};
    assert(!batt_hud_paint_surface(&st, &small, 50u, false, true, mock_inval, mock_clean));

    for (unsigned i = 0; i < 3; i++) { free(yuv[i]); free(alp[i]); }
    free(yuv_col); free(alp_col);
    printf("PASS test_batt_hud (Format 6 YUYV/A8, alpha-occupancy guard, 3-plane MRU wipe)\n");
    return 0;
}
