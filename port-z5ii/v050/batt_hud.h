// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* +0U LiveView Battery Percentage HUD (DISP0 EVF / DISP1 LCD Slot 0 Format 6).
 * - Strictly 0 B Pool 0 heap (static BSS state only).
 * - Left-margin safe rect (x=8, y=240, w=68, h=28), even X & W for YUYV 4:2:2 pairs.
 * - Alpha-occupancy guard: writes ONLY sentinel alpha bytes 0xE8..0xEB; aborts
 *   immediately if ANY pixel in the rect has non-zero alpha outside [0xE8, 0xEB].
 * - 3-slot MRU alpha-plane ring wipe on menu / playback / standby / toggle-off / eject.
 */
enum {
    BATT_HUD_X = 8,
    BATT_HUD_Y = 240,
    BATT_HUD_W = 68,
    BATT_HUD_H = 28,
    BATT_HUD_ALPHA_MIN = 0xE8,
    BATT_HUD_ALPHA_BG  = 0xE8,
    BATT_HUD_ALPHA_BD  = 0xEA,
    BATT_HUD_ALPHA_FG  = 0xEB,
    BATT_HUD_ALPHA_MAX = 0xEB,
    BATT_HUD_MRU_SLOTS = 3,
    BATT_HUD_FMT_YUYV_A8 = 6,
    /* Verified Z5II C 1.20 Milbeaut DU0/DU1 MMIO bases & Slot 0 Format 6 offsets */
    BATT_HUD_DU0_MMIO  = 0x15480000u,
    BATT_HUD_DU1_MMIO  = 0x15484000u,
    BATT_HUD_OFF_CTRL  = 0x1200u,
    BATT_HUD_OFF_OSD_ON = 0x2100u,
    BATT_HUD_OFF_FMT   = 0x2200u,
    BATT_HUD_OFF_SIZE  = 0x2400u,
    BATT_HUD_OFF_YUV_L = 0x2440u,
    BATT_HUD_OFF_YUV_H = 0x2444u,
    BATT_HUD_OFF_ALP_L = 0x2500u,
    BATT_HUD_OFF_ALP_H = 0x2504u,
    BATT_HUD_OFF_YSTR  = 0x2580u,
    BATT_HUD_OFF_ASTR  = 0x25C0u,
    BATT_HUD_OFF_EN    = 0x2640u,
};

typedef struct {
    uint8_t *yuv;
    uint8_t *alpha;
    unsigned width, height;
    unsigned yuv_stride, alpha_stride;
} BattHudSurface;

typedef void (*BattHudCacheOp)(const void *addr, size_t len);

typedef struct {
    BattHudSurface mru[BATT_HUD_MRU_SLOTS];
    unsigned mru_count;
    unsigned paints, wipes, collisions;
    bool drawn;
} BattHudState;

static inline bool batt_hud_is_sentinel(uint8_t a) {
    return a >= BATT_HUD_ALPHA_MIN && a <= BATT_HUD_ALPHA_MAX;
}

static inline bool batt_hud_surface_valid(const BattHudSurface *s) {
    if (!s || !s->yuv || !s->alpha) return false;
    if (s->width < BATT_HUD_X + BATT_HUD_W || s->height < BATT_HUD_Y + BATT_HUD_H) return false;
    if (s->width > 4096u || s->height > 4096u) return false;
    if ((s->yuv_stride & 1u) || s->yuv_stride < s->width * 2u || s->yuv_stride > 8192u) return false;
    if (s->alpha_stride < s->width || s->alpha_stride > 4096u) return false;
    return true;
}

/* Convert verified Z5II bus PA (0x6_xxxx_xxxx or 0xE_xxxx_xxxx) to cacheable DDR VA
 * in [0xA00000000, 0xA40000000). Rejects any out-of-DDR or overflowing region. */
static inline uintptr_t batt_hud_bus_to_va(uint64_t pa, size_t bytes) {
    uint64_t va = 0;
    if (pa >= 0x600000000ull && pa < 0x640000000ull) va = pa + 0x400000000ull;
    else if (pa >= 0xE00000000ull && pa < 0xE40000000ull) va = pa - 0x400000000ull;
    else if (pa >= 0xA00000000ull && pa < 0xA40000000ull) va = pa;
    else return 0;
    if (bytes == 0 || bytes > 0x40000000ull || va > 0xA40000000ull - bytes) return 0;
    return (uintptr_t)va;
}

/* 5x7 crisp bitmap glyphs for '0'..'9', '%', 'E', 'X', 'T', '-' */
static inline uint8_t batt_hud_glyph_row(char ch, unsigned row) {
    static const uint8_t digits[10][7] = {
        {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}, /* 0 */
        {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}, /* 1 */
        {0x0E,0x11,0x01,0x06,0x08,0x10,0x1F}, /* 2 */
        {0x1E,0x01,0x01,0x0E,0x01,0x01,0x1E}, /* 3 */
        {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}, /* 4 */
        {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}, /* 5 */
        {0x0E,0x10,0x1E,0x11,0x11,0x11,0x0E}, /* 6 */
        {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}, /* 7 */
        {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}, /* 8 */
        {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}, /* 9 */
    };
    static const uint8_t pct[7]  = {0x19,0x19,0x02,0x04,0x08,0x13,0x13};
    static const uint8_t ch_e[7] = {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F};
    static const uint8_t ch_x[7] = {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11};
    static const uint8_t ch_t[7] = {0x1F,0x04,0x04,0x04,0x04,0x04,0x04};
    static const uint8_t dash[7] = {0x00,0x00,0x00,0x1F,0x00,0x00,0x00};
    if (row >= 7u) return 0;
    if (ch >= '0' && ch <= '9') return digits[ch - '0'][row];
    if (ch == '%') return pct[row];
    if (ch == 'E') return ch_e[row];
    if (ch == 'X') return ch_x[row];
    if (ch == 'T') return ch_t[row];
    if (ch == '-') return dash[row];
    return 0;
}

static inline void batt_hud_format(char out[5], unsigned pct, bool external, bool valid) {
    if (external) {
        out[0] = 'E'; out[1] = 'X'; out[2] = 'T'; out[3] = 0; out[4] = 0;
        return;
    }
    if (!valid || pct > 100u) {
        out[0] = '-'; out[1] = '-'; out[2] = '%'; out[3] = 0; out[4] = 0;
        return;
    }
    unsigned p = 0;
    if (pct == 100u) {
        out[p++] = '1'; out[p++] = '0'; out[p++] = '0'; out[p++] = '%';
    } else if (pct >= 10u) {
        out[p++] = (char)('0' + pct / 10u);
        out[p++] = (char)('0' + pct % 10u);
        out[p++] = '%';
    } else {
        out[p++] = (char)('0' + pct);
        out[p++] = '%';
    }
    out[p] = 0;
}

static inline void batt_hud_mru_record(BattHudState *st, const BattHudSurface *s) {
    for (unsigned i = 0; i < st->mru_count; i++) {
        if (st->mru[i].alpha == s->alpha && st->mru[i].yuv == s->yuv) {
            BattHudSurface cur = st->mru[i];
            for (unsigned j = i; j > 0; j--) st->mru[j] = st->mru[j - 1];
            st->mru[0] = cur;
            return;
        }
    }
    unsigned limit = st->mru_count < BATT_HUD_MRU_SLOTS ? st->mru_count : BATT_HUD_MRU_SLOTS - 1u;
    for (unsigned j = limit; j > 0; j--) st->mru[j] = st->mru[j - 1];
    st->mru[0] = *s;
    if (st->mru_count < BATT_HUD_MRU_SLOTS) st->mru_count++;
}

/* Format 6 YUYV422 + A8 paint with strict alpha-occupancy guard.
 * Returns true if painted cleanly, false if aborted (invalid surface or collision). */
static inline bool batt_hud_paint_surface(BattHudState *st, const BattHudSurface *s,
                                          unsigned pct, bool external, bool valid,
                                          BattHudCacheOp dcache_inval,
                                          BattHudCacheOp dcache_clean) {
    if (!st || !batt_hud_surface_valid(s)) return false;

    /* Step 1: Invalidate alpha rect and enforce strict occupancy guard. */
    for (unsigned dy = 0; dy < BATT_HUD_H; dy++) {
        const uint8_t *arow = s->alpha + (size_t)(BATT_HUD_Y + dy) * s->alpha_stride + BATT_HUD_X;
        if (dcache_inval) dcache_inval(arow, BATT_HUD_W);
        for (unsigned dx = 0; dx < BATT_HUD_W; dx++) {
            uint8_t a = arow[dx];
            if (a != 0u && !batt_hud_is_sentinel(a)) {
                st->collisions++;
                return false;
            }
        }
    }

    /* Step 2: Format label ("100%", "85%", "7%", "EXT", "--%"). */
    char text[5];
    batt_hud_format(text, pct, external, valid);
    unsigned len = 0;
    while (len < 4u && text[len]) len++;

    /* YUV palette (BT.601 limited range, YUYV 4:2:2 pairs share U/V):
     * - Darkroom matte pill background: Y=18, U=128, V=128 (alpha=0xE8)
     * - Subtle neutral border:          Y=96, U=128, V=128 (alpha=0xEA)
     * - Foreground text (warm white >=21%, amber 11..20%, red <=10%, cyan EXT) */
    uint8_t fg_y = 235u, fg_u = 128u, fg_v = 128u;
    if (external) {
        fg_y = 200u; fg_u = 148u; fg_v = 104u;
    } else if (valid && pct <= 10u) {
        fg_y = 92u; fg_u = 96u; fg_v = 230u;
    } else if (valid && pct <= 20u) {
        fg_y = 196u; fg_u = 72u; fg_v = 166u;
    }

    /* 2x scaled 5x7 glyphs = 10x14 px each, 2 px spacing (12 px pitch).
     * 4 chars = 46 px fits cleanly inside 68 px with 11 px horizontal margin. */
    unsigned total_w = len ? (len * 12u - 2u) : 0u;
    unsigned gx0 = (BATT_HUD_W - total_w) / 2u;
    unsigned gy0 = (BATT_HUD_H - 14u) / 2u;

    for (unsigned dy = 0; dy < BATT_HUD_H; dy++) {
        uint8_t *arow = s->alpha + (size_t)(BATT_HUD_Y + dy) * s->alpha_stride + BATT_HUD_X;
        uint8_t *yrow = s->yuv + (size_t)(BATT_HUD_Y + dy) * s->yuv_stride + (size_t)BATT_HUD_X * 2u;
        for (unsigned dx = 0; dx < BATT_HUD_W; dx += 2u) {
            uint8_t yv[2] = {18u, 18u};
            uint8_t av[2] = {BATT_HUD_ALPHA_BG, BATT_HUD_ALPHA_BG};
            bool has_fg = false;
            for (unsigned sub = 0; sub < 2u; sub++) {
                unsigned px = dx + sub;
                bool corner = ((px == 0u || px == BATT_HUD_W - 1u) &&
                               (dy == 0u || dy == BATT_HUD_H - 1u));
                if (corner) {
                    yv[sub] = 0u;
                    av[sub] = 0u;
                    continue;
                }
                bool border = (px == 0u || px == BATT_HUD_W - 1u ||
                               dy == 0u || dy == BATT_HUD_H - 1u);
                if (border) {
                    yv[sub] = 96u;
                    av[sub] = BATT_HUD_ALPHA_BD;
                    continue;
                }
                if (dy >= gy0 && dy < gy0 + 14u && px >= gx0 && px < gx0 + total_w) {
                    unsigned rel_x = px - gx0;
                    unsigned ci = rel_x / 12u;
                    unsigned col_2x = rel_x % 12u;
                    if (ci < len && col_2x < 10u) {
                        uint8_t bits = batt_hud_glyph_row(text[ci], (dy - gy0) / 2u);
                        if ((bits >> (4u - (col_2x / 2u))) & 1u) {
                            yv[sub] = fg_y;
                            av[sub] = BATT_HUD_ALPHA_FG;
                            has_fg = true;
                        }
                    }
                }
            }
            arow[dx]      = av[0];
            arow[dx + 1u] = av[1];
            yrow[dx * 2u]      = yv[0];
            yrow[dx * 2u + 1u] = has_fg ? fg_u : 128u;
            yrow[dx * 2u + 2u] = yv[1];
            yrow[dx * 2u + 3u] = has_fg ? fg_v : 128u;
        }
        if (dcache_clean) {
            dcache_clean(arow, BATT_HUD_W);
            dcache_clean(yrow, BATT_HUD_W * 2u);
        }
    }

    batt_hud_mru_record(st, s);
    st->paints++;
    st->drawn = true;
    return true;
}

/* Wipe ONLY sentinel pixels (0xE8..0xEB) across all 3 MRU triple-buffered OSD planes.
 * Never touches any pixel overwritten by Nikon native UI! */
static inline void batt_hud_wipe_mru(BattHudState *st,
                                     BattHudCacheOp dcache_inval,
                                     BattHudCacheOp dcache_clean) {
    if (!st || !st->mru_count) return;
    for (unsigned i = 0; i < st->mru_count; i++) {
        const BattHudSurface *s = &st->mru[i];
        if (!batt_hud_surface_valid(s)) continue;
        for (unsigned dy = 0; dy < BATT_HUD_H; dy++) {
            uint8_t *arow = s->alpha + (size_t)(BATT_HUD_Y + dy) * s->alpha_stride + BATT_HUD_X;
            uint8_t *yrow = s->yuv + (size_t)(BATT_HUD_Y + dy) * s->yuv_stride + (size_t)BATT_HUD_X * 2u;
            if (dcache_inval) dcache_inval(arow, BATT_HUD_W);
            bool touched = false;
            for (unsigned dx = 0; dx < BATT_HUD_W; dx += 2u) {
                bool s0 = batt_hud_is_sentinel(arow[dx]);
                bool s1 = batt_hud_is_sentinel(arow[dx + 1u]);
                if (s0) {
                    arow[dx] = 0u;
                    yrow[dx * 2u] = 0u;
                    touched = true;
                }
                if (s1) {
                    arow[dx + 1u] = 0u;
                    yrow[dx * 2u + 2u] = 0u;
                    touched = true;
                }
                if (s0 && s1) {
                    yrow[dx * 2u + 1u] = 128u;
                    yrow[dx * 2u + 3u] = 128u;
                }
            }
            if (touched && dcache_clean) {
                dcache_clean(arow, BATT_HUD_W);
                dcache_clean(yrow, BATT_HUD_W * 2u);
            }
        }
    }
    st->mru_count = 0;
    st->drawn = false;
    st->wipes++;
}
