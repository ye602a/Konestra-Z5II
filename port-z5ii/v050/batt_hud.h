// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* +0U LiveView Battery Percentage HUD (Z5II C 1.20 DU1 0x15484000 Slot 0 Format 6).
 * - Strictly 0 B Pool 0 heap (static BSS state only).
 * - DU1 (0x15484000) drives BOTH LCD (1024x682) and EVF (1280x960); gated on live
 *   DU1 clock bit 1 at 0xA02DAC928 and live LCD/EVF selector 0x403A099C in {1, 4}.
 * - Left-margin safe rect (x=8, y=240, w=68, h=28), even X & W for YUYV 4:2:2 pairs.
 * - Alpha-occupancy guard: writes ONLY sentinel alpha bytes 0xE8..0xEB; aborts
 *   immediately if ANY pixel in the rect has non-zero alpha outside [0xE8, 0xEB].
 * - Cache-safe: uses DC CIVAC before reading/modifying partial cache lines and
 *   DC CVAC after writes, plus geometry-checked 3-slot MRU wipe (never writes
 *   stale DDR pointers when DU1 is off or LCD<->EVF geometry changed).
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
    /* Verified Z5II C 1.20 P0 DU1 MMIO base, clock gate & Slot 0 Format 6 offsets */
    BATT_HUD_DU1_MMIO     = 0x15484000u,
    BATT_HUD_DU_CLK_VA    = 0x02DAC928u, /* + 0xA00000000ULL: bit 1 (2u) = DU1 active */
    BATT_HUD_DU1_CLK_BIT  = 2u,
    BATT_HUD_OFF_OSD_ON   = 0x2100u,     /* bits [1:0] == 3u (enabled + active) */
    BATT_HUD_OFF_FMT      = 0x2200u,     /* bits [2:0] == 6u (YUYV422 + A8) */
    BATT_HUD_OFF_BANK_SEL = 0x2214u,     /* bits [17:16] = active YUV bank 0..3 */
    BATT_HUD_OFF_SIZE     = 0x2400u,     /* [13:0] width, [29:16] height */
    BATT_HUD_OFF_YUV_BASE = 0x2440u,     /* + bank*8 (lo), + bank*8 + 4 (hi[3:0]) */
    BATT_HUD_OFF_ALP_L    = 0x2500u,
    BATT_HUD_OFF_ALP_H    = 0x2504u,
    BATT_HUD_OFF_YSTR     = 0x2580u,     /* bits [15:0] YUV stride */
    BATT_HUD_OFF_ASTR     = 0x25C0u,     /* bits [15:0] Alpha stride */
    BATT_HUD_OFF_EN       = 0x2640u,     /* bit 0 = Slot 0 enable */
};

typedef struct {
    uint32_t osd_on;       /* +0x2100 */
    uint32_t fmt;          /* +0x2200 */
    uint32_t bank_sel;     /* +0x2214 */
    uint32_t size;         /* +0x2400 */
    uint32_t yuv_lo[4];    /* +0x2440 + bank*8 */
    uint32_t yuv_hi[4];    /* +0x2444 + bank*8 */
    uint32_t alp_lo;       /* +0x2500 */
    uint32_t alp_hi;       /* +0x2504 */
    uint32_t ystr;         /* +0x2580 */
    uint32_t astr;         /* +0x25C0 */
    uint32_t en;           /* +0x2640 */
} BattHudMmio;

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
    unsigned paints, wipes, collisions, stale_skips;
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

/* Parse verified Z5II C 1.20 DU1 Slot 0 Format 6 MMIO fields with exact P0 masks. */
static inline bool batt_hud_parse_mmio(const BattHudMmio *r, BattHudSurface *out) {
    if (!r || !out) return false;
    if ((r->osd_on & 3u) != 3u) return false;
    if (!(r->en & 1u)) return false;
    if ((r->fmt & 7u) != BATT_HUD_FMT_YUYV_A8) return false;

    unsigned w = r->size & 0x3FFFu;
    unsigned h = (r->size >> 16) & 0x3FFFu;
    unsigned ystr = r->ystr & 0xFFFFu;
    unsigned astr = r->astr & 0xFFFFu;
    if (w < BATT_HUD_X + BATT_HUD_W || h < BATT_HUD_Y + BATT_HUD_H || w > 4096u || h > 4096u ||
        (ystr & 1u) || ystr < w * 2u || ystr > 8192u || astr < w || astr > 4096u)
        return false;

    unsigned bank = (r->bank_sel >> 16) & 3u;
    uint64_t yuv_pa = (uint64_t)r->yuv_lo[bank] | ((uint64_t)(r->yuv_hi[bank] & 0xFu) << 32);
    uint64_t alp_pa = (uint64_t)r->alp_lo | ((uint64_t)(r->alp_hi & 0xFu) << 32);
    uintptr_t yuv_va = batt_hud_bus_to_va(yuv_pa, (size_t)ystr * h);
    uintptr_t alp_va = batt_hud_bus_to_va(alp_pa, (size_t)astr * h);
    if (!yuv_va || !alp_va) return false;

    *out = (BattHudSurface){
        .yuv = (uint8_t *)yuv_va,
        .alpha = (uint8_t *)alp_va,
        .width = w,
        .height = h,
        .yuv_stride = ystr,
        .alpha_stride = astr,
    };
    return true;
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
        if (st->mru[i].alpha == s->alpha && st->mru[i].yuv == s->yuv &&
            st->mru[i].width == s->width && st->mru[i].height == s->height &&
            st->mru[i].yuv_stride == s->yuv_stride && st->mru[i].alpha_stride == s->alpha_stride) {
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
 * Uses dcache_civac (Clean & Invalidate) before reading partial cache lines,
 * and dcache_cvac (Clean) after writing. Returns true if painted cleanly. */
static inline bool batt_hud_paint_surface(BattHudState *st, const BattHudSurface *s,
                                          unsigned pct, bool external, bool valid,
                                          BattHudCacheOp dcache_civac,
                                          BattHudCacheOp dcache_cvac) {
    if (!st || !batt_hud_surface_valid(s)) return false;

    /* Step 1: Clean+invalidate alpha rect and enforce strict occupancy guard. */
    for (unsigned dy = 0; dy < BATT_HUD_H; dy++) {
        const uint8_t *arow = s->alpha + (size_t)(BATT_HUD_Y + dy) * s->alpha_stride + BATT_HUD_X;
        if (dcache_civac) dcache_civac(arow, BATT_HUD_W);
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

#ifdef Z5_V060
    #define BH_Y1 1u
    #define BH_U 2u
#else
    #define BH_Y1 2u
    #define BH_U 1u
#endif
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

    unsigned total_w = len ? (len * 12u - 2u) : 0u;
    unsigned gx0 = (BATT_HUD_W - total_w) / 2u;
    unsigned gy0 = (BATT_HUD_H - 14u) / 2u;

    for (unsigned dy = 0; dy < BATT_HUD_H; dy++) {
        uint8_t *arow = s->alpha + (size_t)(BATT_HUD_Y + dy) * s->alpha_stride + BATT_HUD_X;
        uint8_t *yrow = s->yuv + (size_t)(BATT_HUD_Y + dy) * s->yuv_stride + (size_t)BATT_HUD_X * 2u;
        if (dcache_civac) dcache_civac(yrow, BATT_HUD_W * 2u);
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
            yrow[dx * 2u + BH_U] = has_fg ? fg_u : 128u;
            yrow[dx * 2u + BH_Y1] = yv[1];
            yrow[dx * 2u + 3u] = has_fg ? fg_v : 128u;
        }
        if (dcache_cvac) {
            dcache_cvac(arow, BATT_HUD_W);
            dcache_cvac(yrow, BATT_HUD_W * 2u);
        }
    }

    batt_hud_mru_record(st, s);
    st->paints++;
    st->drawn = true;
    return true;
}

/* Geometry- & clock-checked 3-slot MRU wipe:
 * - If DU1 is inactive or live_ref is unavailable, simply clear mru[] without
 *   touching any potentially reclaimed/stale DDR pointer.
 * - For each cached plane matching live_ref geometry, DC CIVAC both arow and
 *   yrow before wiping ONLY sentinel pixels (0xE8..0xEB), then DC CVAC after. */
static inline void batt_hud_wipe_mru_checked(BattHudState *st, bool du1_active,
                                             const BattHudSurface *live_ref,
                                             BattHudCacheOp dcache_civac,
                                             BattHudCacheOp dcache_cvac) {
    if (!st || !st->mru_count) return;
    if (!du1_active || !batt_hud_surface_valid(live_ref)) {
        st->stale_skips += st->mru_count;
        st->mru_count = 0;
        st->drawn = false;
        st->wipes++;
        return;
    }
    for (unsigned i = 0; i < st->mru_count; i++) {
        const BattHudSurface *s = &st->mru[i];
        if (!batt_hud_surface_valid(s) ||
            s->width != live_ref->width || s->height != live_ref->height ||
            s->yuv_stride != live_ref->yuv_stride || s->alpha_stride != live_ref->alpha_stride) {
            st->stale_skips++;
            continue;
        }
        for (unsigned dy = 0; dy < BATT_HUD_H; dy++) {
            uint8_t *arow = s->alpha + (size_t)(BATT_HUD_Y + dy) * s->alpha_stride + BATT_HUD_X;
            uint8_t *yrow = s->yuv + (size_t)(BATT_HUD_Y + dy) * s->yuv_stride + (size_t)BATT_HUD_X * 2u;
            if (dcache_civac) {
                dcache_civac(arow, BATT_HUD_W);
                dcache_civac(yrow, BATT_HUD_W * 2u);
            }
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
                    yrow[dx * 2u + BH_Y1] = 0u;
                    touched = true;
                }
                if (s0 && s1) {
                    yrow[dx * 2u + BH_U] = 128u;
                    yrow[dx * 2u + 3u] = 128u;
                }
            }
            if (touched && dcache_cvac) {
                dcache_cvac(arow, BATT_HUD_W);
                dcache_cvac(yrow, BATT_HUD_W * 2u);
            }
        }
    }
    st->mru_count = 0;
    st->drawn = false;
    st->wipes++;
}
