/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#include "vf_guides_du1.h"

static bool rect_equal(const VfRect *a, const VfRect *b) {
    return a->x0 == b->x0 && a->y0 == b->y0 && a->x1 == b->x1 && a->y1 == b->y1;
}

bool vf_guides_compute_crop(const VfRect *active, VfGuidePreset preset, VfRect *out_crop) {
    if (!active || !out_crop) return false;
    if (preset <= VF_GUIDE_OFF || preset >= VF_GUIDE_COUNT) return false;
    if (active->x1 <= active->x0 + 64u || active->y1 <= active->y0 + 64u) return false;

    uint32_t aw = (active->x1 - active->x0) & ~1u;
    uint32_t ah = active->y1 - active->y0;
    uint32_t num = 0u, den = 1u;

    switch (preset) {
        case VF_GUIDE_239_1: num = 239u; den = 100u; break;
        case VF_GUIDE_65_24: num = 65u;  den = 24u;  break;
        case VF_GUIDE_4_3:   num = 4u;   den = 3u;   break;
        case VF_GUIDE_1_1:   num = 1u;   den = 1u;   break;
        default: return false;
    }

    uint32_t cx0 = active->x0 & ~1u;
    uint32_t cy0 = active->y0;
    uint32_t cw = aw;
    uint32_t ch = ah;

    if ((uint64_t)aw * den > (uint64_t)ah * num) {
        /* Target narrower than 3:2 (4:3, 1:1) -> vertical frame lines */
        cw = (uint32_t)(((uint64_t)ah * num) / den) & ~1u;
        if (cw < 32u || cw > aw) return false;
        cx0 += ((aw - cw) / 2u) & ~1u;
    } else {
        /* Target wider than 3:2 (2.39:1, 65:24) -> horizontal frame lines */
        ch = (uint32_t)(((uint64_t)aw * den) / num);
        if (ch < 32u || ch > ah) return false;
        cy0 += (ah - ch) / 2u;
    }

    out_crop->x0 = cx0;
    out_crop->y0 = cy0;
    out_crop->x1 = cx0 + cw;
    out_crop->y1 = cy0 + ch;
    return true;
}

/* Safely paint a single 2px Y0Y1UV pair at even px if neither pixel has foreign alpha.
 * Always neutral chroma (U=128, V=128) so guides never bleed color onto LiveView. */
static void paint_pair_checked(VfGuidesState *st, const VfDu1Surface *s,
                               uint32_t px, uint32_t py,
                               uint8_t y0, uint8_t a0, uint8_t y1, uint8_t a1,
                               VfCacheOp dcache_civac, VfCacheOp dcache_cvac) {
    if ((px & 1u) != 0u || px + 1u >= s->width || py >= s->height) return;
    uint8_t *arow = s->alpha + (size_t)py * s->alpha_stride + px;
    uint8_t *yrow = s->yuv + (size_t)py * s->yuv_stride + (size_t)px * 2u;
    if (dcache_civac) {
        dcache_civac(arow, 2u);
        dcache_civac(yrow, 4u);
    }
    uint8_t cur0 = arow[0];
    uint8_t cur1 = arow[1];
    if ((cur0 != 0u && !vf_alpha_is_guide(cur0)) ||
        (cur1 != 0u && !vf_alpha_is_guide(cur1))) {
        st->yielded_pairs++;
        return;
    }
    arow[0] = a0;
    arow[1] = a1;
    yrow[0] = y0;
    yrow[2] = 128u;
    yrow[1] = y1;
    yrow[3] = 128u;
    if (dcache_cvac) {
        dcache_cvac(arow, 2u);
        dcache_cvac(yrow, 4u);
    }
    st->drawn_pairs++;
}

/* Paint an even-aligned horizontal span [x0, x1) on row py with single cache pass. */
static void paint_hspan(VfGuidesState *st, const VfDu1Surface *s,
                        uint32_t x0, uint32_t x1, uint32_t py,
                        uint8_t luma, uint8_t alpha,
                        VfCacheOp dcache_civac, VfCacheOp dcache_cvac) {
    if (py >= s->height) return;
    x0 &= ~1u;
    x1 &= ~1u;
    if (x1 > s->width) x1 = s->width & ~1u;
    if (x1 <= x0) return;

    uint32_t len = x1 - x0;
    uint8_t *arow = s->alpha + (size_t)py * s->alpha_stride + x0;
    uint8_t *yrow = s->yuv + (size_t)py * s->yuv_stride + (size_t)x0 * 2u;
    if (dcache_civac) {
        dcache_civac(arow, len);
        dcache_civac(yrow, (size_t)len * 2u);
    }
    bool touched = false;
    for (uint32_t dx = 0u; dx < len; dx += 2u) {
        uint8_t c0 = arow[dx];
        uint8_t c1 = arow[dx + 1u];
        if ((c0 != 0u && !vf_alpha_is_guide(c0)) ||
            (c1 != 0u && !vf_alpha_is_guide(c1))) {
            st->yielded_pairs++;
            continue;
        }
        arow[dx]      = alpha;
        arow[dx + 1u] = alpha;
        yrow[dx * 2u]      = luma;
        yrow[dx * 2u + 2u] = 128u;
        yrow[dx * 2u + 1u] = luma;
        yrow[dx * 2u + 3u] = 128u;
        st->drawn_pairs++;
        touched = true;
    }
    if (touched && dcache_cvac) {
        dcache_cvac(arow, len);
        dcache_cvac(yrow, (size_t)len * 2u);
    }
}

/* Wipe an even-aligned horizontal span [x0, x1) on row py (ONLY 0xE4..0xE7). */
static void wipe_hspan(const VfDu1Surface *s, uint32_t x0, uint32_t x1, uint32_t py,
                       VfCacheOp dcache_civac, VfCacheOp dcache_cvac) {
    if (py >= s->height) return;
    x0 &= ~1u;
    x1 &= ~1u;
    if (x1 > s->width) x1 = s->width & ~1u;
    if (x1 <= x0) return;

    uint32_t len = x1 - x0;
    uint8_t *arow = s->alpha + (size_t)py * s->alpha_stride + x0;
    uint8_t *yrow = s->yuv + (size_t)py * s->yuv_stride + (size_t)x0 * 2u;
    if (dcache_civac) {
        dcache_civac(arow, len);
        dcache_civac(yrow, (size_t)len * 2u);
    }
    bool touched = false;
    for (uint32_t dx = 0u; dx < len; dx += 2u) {
        bool s0 = vf_alpha_is_guide(arow[dx]);
        bool s1 = vf_alpha_is_guide(arow[dx + 1u]);
        if (s0) { arow[dx] = 0u; yrow[dx * 2u] = 0u; touched = true; }
        if (s1) { arow[dx + 1u] = 0u; yrow[dx * 2u + 1u] = 0u; touched = true; }
        if (s0 && s1) { yrow[dx * 2u + 2u] = 128u; yrow[dx * 2u + 3u] = 128u; }
    }
    if (touched && dcache_cvac) {
        dcache_cvac(arow, len);
        dcache_cvac(yrow, (size_t)len * 2u);
    }
}

#if defined(__aarch64__)
/* Aligned 2-pixel pairs never straddle a 64-byte DU1 line. One barrier
 * per plane pair per column, instead of two barriers per scanline. */
static void cache_column(const VfDu1Surface *s, uint32_t x, uint32_t y0,
                         uint32_t y1, bool invalidate) {
    if ((x&1u) || x+1>=s->width || y1>s->height) return;
    for (uint32_t y=y0;y<y1;y++) {
        uint8_t *a=s->alpha+(size_t)y*s->alpha_stride+x;
        uint8_t *p=s->yuv+(size_t)y*s->yuv_stride+x*2;
        if (invalidate) __asm__ volatile("dc civac,%0\ndc civac,%1"::"r"(a),"r"(p):"memory");
        else __asm__ volatile("dc cvac,%0\ndc cvac,%1"::"r"(a),"r"(p):"memory");
    }
    __asm__ volatile("dsb sy" ::: "memory");
}
#endif

/* Wipe a 2px vertical pair column at even px across [y0, y1) (ONLY 0xE4..0xE7). */
static void wipe_vcol_pair(const VfDu1Surface *s, uint32_t px, uint32_t y0, uint32_t y1,
                           VfCacheOp dcache_civac, VfCacheOp dcache_cvac) {
    if ((px & 1u) != 0u || px + 1u >= s->width) return;
    if (y1 > s->height) y1 = s->height;
#if defined(__aarch64__)
    if (dcache_civac) cache_column(s,px,y0,y1,true);
    bool flush=dcache_cvac!=NULL;
    dcache_civac=dcache_cvac=NULL;
#endif
    for (uint32_t py = y0; py < y1; py++) {
        uint8_t *arow = s->alpha + (size_t)py * s->alpha_stride + px;
        uint8_t *yrow = s->yuv + (size_t)py * s->yuv_stride + (size_t)px * 2u;
        if (dcache_civac) {
            dcache_civac(arow, 2u);
            dcache_civac(yrow, 4u);
        }
        bool s0 = vf_alpha_is_guide(arow[0]);
        bool s1 = vf_alpha_is_guide(arow[1]);
        if (s0 || s1) {
            if (s0) { arow[0] = 0u; yrow[0] = 0u; }
            if (s1) { arow[1] = 0u; yrow[1] = 0u; }
            if (s0 && s1) { yrow[2] = 128u; yrow[3] = 128u; }
            if (dcache_cvac) {
                dcache_cvac(arow, 2u);
                dcache_cvac(yrow, 4u);
            }
        }
    }
#if defined(__aarch64__)
    if (flush) cache_column(s,px,y0,y1,false);
#endif
}

static void wipe_slot_spans(const VfGuideMruSlot *slot,
                            VfCacheOp dcache_civac, VfCacheOp dcache_cvac) {
    const VfDu1Surface *s = &slot->surf;
    const VfRect *c = &slot->crop;
    const VfRect *a = &slot->active;
    uint32_t clen = VF_GUIDE_CORNER_LEN;

    /* Wipe horizontal bars (2.39:1, 65:24) + corner brackets */
    if (c->y0 > a->y0) {
        if (c->y0 > 0u) wipe_hspan(s, c->x0, c->x1, c->y0 - 1u, dcache_civac, dcache_cvac);
        wipe_hspan(s, c->x0, c->x1, c->y0, dcache_civac, dcache_cvac);
        if (c->y1 > 0u) wipe_hspan(s, c->x0, c->x1, c->y1 - 1u, dcache_civac, dcache_cvac);
        if (c->y1 < s->height) wipe_hspan(s, c->x0, c->x1, c->y1, dcache_civac, dcache_cvac);
        /* Vertical corner ticks at left & right */
        uint32_t ty_end = (c->y0 + clen < c->y1) ? (c->y0 + clen) : c->y1;
        uint32_t by_beg = (c->y1 > c->y0 + clen) ? (c->y1 - clen) : c->y0;
        wipe_vcol_pair(s, c->x0, c->y0, ty_end, dcache_civac, dcache_cvac);
        wipe_vcol_pair(s, c->x0, by_beg, c->y1, dcache_civac, dcache_cvac);
        if (c->x1 >= 2u) {
            wipe_vcol_pair(s, c->x1 - 2u, c->y0, ty_end, dcache_civac, dcache_cvac);
            wipe_vcol_pair(s, c->x1 - 2u, by_beg, c->y1, dcache_civac, dcache_cvac);
        }
    }

    /* Wipe vertical bars (4:3, 1:1) + corner ticks */
    if (c->x0 > a->x0 && c->x1 >= 2u) {
        wipe_vcol_pair(s, c->x0, c->y0, c->y1, dcache_civac, dcache_cvac);
        wipe_vcol_pair(s, c->x1 - 2u, c->y0, c->y1, dcache_civac, dcache_cvac);
        uint32_t lx1 = (c->x0 + clen < c->x1) ? (c->x0 + clen) : c->x1;
        uint32_t rx0 = (c->x1 > c->x0 + clen) ? (c->x1 - clen) : c->x0;
        wipe_hspan(s, c->x0, lx1, c->y0, dcache_civac, dcache_cvac);
        wipe_hspan(s, c->x0, lx1, c->y0 + 1u, dcache_civac, dcache_cvac);
        wipe_hspan(s, rx0, c->x1, c->y0, dcache_civac, dcache_cvac);
        wipe_hspan(s, rx0, c->x1, c->y0 + 1u, dcache_civac, dcache_cvac);
        if (c->y1 >= 2u) {
            wipe_hspan(s, c->x0, lx1, c->y1 - 2u, dcache_civac, dcache_cvac);
            wipe_hspan(s, c->x0, lx1, c->y1 - 1u, dcache_civac, dcache_cvac);
            wipe_hspan(s, rx0, c->x1, c->y1 - 2u, dcache_civac, dcache_cvac);
            wipe_hspan(s, rx0, c->x1, c->y1 - 1u, dcache_civac, dcache_cvac);
        }
    }
}

static void guides_mru_record(VfGuidesState *st, const VfDu1Surface *s,
                              const VfRect *active, const VfRect *crop,
                              VfGuidePreset preset) {
    for (uint32_t i = 0u; i < st->mru_count; i++) {
        if (st->mru[i].surf.alpha == s->alpha && st->mru[i].surf.yuv == s->yuv &&
            vf_du1_surface_same_geom(&st->mru[i].surf, s)) {
            VfGuideMruSlot cur = { *s, *active, *crop, (uint8_t)preset, {0u, 0u, 0u} };
            for (uint32_t j = i; j > 0u; j--) st->mru[j] = st->mru[j - 1u];
            st->mru[0] = cur;
            return;
        }
    }
    uint32_t limit = (st->mru_count < VF_DU1_MRU_SLOTS) ? st->mru_count : (VF_DU1_MRU_SLOTS - 1u);
    for (uint32_t j = limit; j > 0u; j--) st->mru[j] = st->mru[j - 1u];
    st->mru[0] = (VfGuideMruSlot){ *s, *active, *crop, (uint8_t)preset, {0u, 0u, 0u} };
    if (st->mru_count < VF_DU1_MRU_SLOTS) st->mru_count++;
}

bool vf_guides_paint_surface(VfGuidesState *st, const VfDu1Surface *s,
                             const VfRect *active, VfGuidePreset preset,
                             VfCacheOp dcache_civac, VfCacheOp dcache_cvac) {
    if (!st || !vf_du1_surface_valid(s) || !active) return false;
    if (preset <= VF_GUIDE_OFF || preset >= VF_GUIDE_COUNT) {
        vf_guides_wipe_mru_checked(st, true, s, dcache_civac, dcache_cvac);
        return false;
    }

    VfRect crop;
    if (!vf_guides_compute_crop(active, preset, &crop)) return false;

    /* If preset or crop rect changed from what is currently cached, wipe old spans first! */
    if (st->mru_count > 0u &&
        (st->active_preset != (uint8_t)preset ||
         !rect_equal(&st->mru[0].crop, &crop) ||
         !vf_du1_surface_same_geom(&st->mru[0].surf, s))) {
        vf_guides_wipe_mru_checked(st, true, s, dcache_civac, dcache_cvac);
    }

    const uint8_t y_core = 232u;
    const uint8_t y_sh   = 20u;
    const uint8_t y_crn  = 244u;
    uint32_t clen = VF_GUIDE_CORNER_LEN;

    if (crop.y0 > active->y0) {
        /* Wide aspect (2.39:1, 65:24): crisp dual-contrast horizontal hairlines + corner L-ticks */
        if (crop.y0 > 0u) {
            paint_hspan(st, s, crop.x0, crop.x1, crop.y0 - 1u, y_sh, VF_ALPHA_GUIDE_SHADOW,
                        dcache_civac, dcache_cvac);
        }
        paint_hspan(st, s, crop.x0, crop.x1, crop.y0, y_core, VF_ALPHA_GUIDE_CORE,
                    dcache_civac, dcache_cvac);
        if (crop.y1 > 0u) {
            paint_hspan(st, s, crop.x0, crop.x1, crop.y1 - 1u, y_core, VF_ALPHA_GUIDE_CORE,
                        dcache_civac, dcache_cvac);
        }
        if (crop.y1 < s->height) {
            paint_hspan(st, s, crop.x0, crop.x1, crop.y1, y_sh, VF_ALPHA_GUIDE_SHADOW,
                        dcache_civac, dcache_cvac);
        }
        /* Subtle 14px vertical corner brackets at frame edges */
        uint32_t ty_end = (crop.y0 + clen < crop.y1) ? (crop.y0 + clen) : crop.y1;
        uint32_t by_beg = (crop.y1 > crop.y0 + clen) ? (crop.y1 - clen) : crop.y0;
        for (uint32_t py = crop.y0; py < ty_end; py++) {
            paint_pair_checked(st, s, crop.x0, py, y_crn, VF_ALPHA_GUIDE_CORNER,
                               y_sh, VF_ALPHA_GUIDE_CORNER_SH, dcache_civac, dcache_cvac);
            if (crop.x1 >= 2u) {
                paint_pair_checked(st, s, crop.x1 - 2u, py, y_sh, VF_ALPHA_GUIDE_CORNER_SH,
                                   y_crn, VF_ALPHA_GUIDE_CORNER, dcache_civac, dcache_cvac);
            }
        }
        for (uint32_t py = by_beg; py < crop.y1; py++) {
            paint_pair_checked(st, s, crop.x0, py, y_crn, VF_ALPHA_GUIDE_CORNER,
                               y_sh, VF_ALPHA_GUIDE_CORNER_SH, dcache_civac, dcache_cvac);
            if (crop.x1 >= 2u) {
                paint_pair_checked(st, s, crop.x1 - 2u, py, y_sh, VF_ALPHA_GUIDE_CORNER_SH,
                                   y_crn, VF_ALPHA_GUIDE_CORNER, dcache_civac, dcache_cvac);
            }
        }
    } else if (crop.x0 > active->x0 && crop.x1 >= 2u) {
        /* Narrow aspect (4:3, 1:1): dual-contrast 2px Y0Y1UV-pair vertical bars + horizontal corner ticks */
        VfCacheOp before=dcache_civac,after=dcache_cvac;
#if defined(__aarch64__)
        if (before) {
            cache_column(s,crop.x0,crop.y0,crop.y1,true);
            cache_column(s,crop.x1-2,crop.y0,crop.y1,true);
        }
        before=after=NULL;
#endif
        for (uint32_t py = crop.y0; py < crop.y1; py++) {
            /* Left bar: outer shadow at x0, warm-white core at x0+1 */
            paint_pair_checked(st, s, crop.x0, py, y_sh, VF_ALPHA_GUIDE_SHADOW,
                               y_core, VF_ALPHA_GUIDE_CORE, before, after);
            /* Right bar: warm-white core at x1-2, outer shadow at x1-1 */
            paint_pair_checked(st, s, crop.x1 - 2u, py, y_core, VF_ALPHA_GUIDE_CORE,
                               y_sh, VF_ALPHA_GUIDE_SHADOW, before, after);
        }
#if defined(__aarch64__)
        if (dcache_cvac) {
            cache_column(s,crop.x0,crop.y0,crop.y1,false);
            cache_column(s,crop.x1-2,crop.y0,crop.y1,false);
        }
#endif
        /* Subtle 14px inward horizontal corner ticks at top & bottom of crop frame */
        uint32_t lx1 = (crop.x0 + clen < crop.x1) ? (crop.x0 + clen) : crop.x1;
        uint32_t rx0 = (crop.x1 > crop.x0 + clen) ? (crop.x1 - clen) : crop.x0;
        paint_hspan(st, s, crop.x0, lx1, crop.y0, y_crn, VF_ALPHA_GUIDE_CORNER, dcache_civac, dcache_cvac);
        paint_hspan(st, s, crop.x0, lx1, crop.y0 + 1u, y_sh, VF_ALPHA_GUIDE_CORNER_SH, dcache_civac, dcache_cvac);
        paint_hspan(st, s, rx0, crop.x1, crop.y0, y_crn, VF_ALPHA_GUIDE_CORNER, dcache_civac, dcache_cvac);
        paint_hspan(st, s, rx0, crop.x1, crop.y0 + 1u, y_sh, VF_ALPHA_GUIDE_CORNER_SH, dcache_civac, dcache_cvac);
        if (crop.y1 >= 2u) {
            paint_hspan(st, s, crop.x0, lx1, crop.y1 - 2u, y_sh, VF_ALPHA_GUIDE_CORNER_SH, dcache_civac, dcache_cvac);
            paint_hspan(st, s, crop.x0, lx1, crop.y1 - 1u, y_crn, VF_ALPHA_GUIDE_CORNER, dcache_civac, dcache_cvac);
            paint_hspan(st, s, rx0, crop.x1, crop.y1 - 2u, y_sh, VF_ALPHA_GUIDE_CORNER_SH, dcache_civac, dcache_cvac);
            paint_hspan(st, s, rx0, crop.x1, crop.y1 - 1u, y_crn, VF_ALPHA_GUIDE_CORNER, dcache_civac, dcache_cvac);
        }
    } else {
        return false;
    }

    guides_mru_record(st, s, active, &crop, preset);
    st->active_preset = (uint8_t)preset;
    st->paints++;
    st->drawn = 1u;
    return true;
}

void vf_guides_wipe_mru_checked(VfGuidesState *st, bool du1_active,
                                const VfDu1Surface *live_ref,
                                VfCacheOp dcache_civac, VfCacheOp dcache_cvac) {
    if (!st || st->mru_count == 0u) return;
    if (!du1_active || !vf_du1_surface_valid(live_ref)) {
        st->stale_skips += st->mru_count;
        st->mru_count = 0u;
        st->active_preset = (uint8_t)VF_GUIDE_OFF;
        st->drawn = 0u;
        st->wipes++;
        return;
    }

    for (uint32_t i = 0u; i < st->mru_count; i++) {
        const VfGuideMruSlot *slot = &st->mru[i];
        if (!vf_du1_surface_valid(&slot->surf) ||
            !vf_du1_surface_same_geom(&slot->surf, live_ref)) {
            st->stale_skips++;
            continue;
        }
        wipe_slot_spans(slot, dcache_civac, dcache_cvac);
    }

    st->mru_count = 0u;
    st->active_preset = (uint8_t)VF_GUIDE_OFF;
    st->drawn = 0u;
    st->wipes++;
}
