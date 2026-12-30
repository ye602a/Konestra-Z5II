/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
/* Konestra-Z5II v0.6.0 — Unified +0U DU1 Viewfinder Coordinator
 *
 * Harmonizes 3 independent DU1 Format 6 overlays on 0x15484000 (0 B Pool 0):
 *   1. Battery % HUD  (67_ batt_hud.h,  rect 8,240,68,28,  alpha 0xE8..0xEB)
 *   2. Focal Len HUD  (vf_focal_hud.h,  rect 8,274,96,38,  alpha 0xEC..0xEF)
 *   3. Aspect Guides  (vf_guides_du1.h, active 3:2 viewport, alpha 0xE4..0xE7)
 *
 * Paint order is ALWAYS: Battery -> Focal -> Guides (per-pair yield).
 * If Battery transitions OFF -> ON while Guides (e.g. 4:3 at x=58) are already
 * on screen, Guides are wiped first so untouched 67_ batt_hud sees clean 0x00
 * alpha (zero collisions), then Guides immediately re-paint yielding cleanly
 * around both pills and all Nikon OSD icons.
 */
#ifndef KONESTRA_VF_DU1_COORDINATOR_H
#define KONESTRA_VF_DU1_COORDINATOR_H

#include "../v050/batt_hud.h"
#include "vf_focal_hud.h"
#include "vf_guides_du1.h"

typedef struct {
    BattHudState    batt;
    VfFocalHudState focal;
    VfGuidesState   guides;
} VfDu1CoordState;

typedef struct {
    bool          in_liveview;
    bool          du1_clock_on;
    uint32_t      active_dev;   /* 1 = LCD, 4 = EVF, else off/HDMI */
    bool          batt_en;      /* UX_BATT_HUD (default OFF) */
    uint32_t      batt_pct;
    bool          batt_external;
    bool          batt_valid;
    bool          focal_en;     /* UX_FOCAL_HUD (default OFF) */
    VfLensRaw     lens_raw;
    VfGuidePreset guide_preset; /* Off / 2.39:1 / 65:24 / 4:3 / 1:1 */
} VfDu1CoordInput;

/* One cache line per enabled overlay. No stale MRU dereferences when
 * the LCD/EVF switches or the compositor rotates the active buffer. */
static inline bool vf_mark(const VfDu1Surface *s,unsigned x,unsigned y,
                           unsigned lo,VfCacheOp inv) {
    if (x>=s->width || y>=s->height) return false;
    uint8_t *p=s->alpha+y*s->alpha_stride+x;
    if (inv) inv(p,1);
    unsigned a=*(volatile uint8_t *)p;
    return a-lo<4;
}
static inline bool vf_du1_intact(const VfDu1CoordState *c,const VfDu1Surface *s,
                                 bool battery,bool focal,unsigned guide,VfCacheOp inv) {
    if (battery) {
        const BattHudSurface *b=&c->batt.mru[0];
        uintptr_t dx=(uintptr_t)b->alpha-(uintptr_t)s->alpha;
        if (!c->batt.mru_count || dx>160 || b->yuv!=s->yuv+dx*2 ||
            !vf_mark(s,BATT_HUD_X+(unsigned)dx+8,BATT_HUD_Y+8,VF_ALPHA_BATT_MIN,inv)) return false;
    }
    if (focal && (!c->focal.mru_count || c->focal.mru[0].alpha!=s->alpha ||
        !vf_mark(s,VF_FOCAL_HUD_X+8,VF_FOCAL_HUD_Y+8,VF_ALPHA_FOCAL_MIN,inv))) return false;
    if (guide) {
        const VfGuideMruSlot *m=&c->guides.mru[0];
        if (!c->guides.mru_count || m->surf.alpha!=s->alpha || guide!=m->preset ||
            !vf_mark(s,m->crop.x0,m->crop.y0,VF_ALPHA_GUIDE_MIN,inv)) return false;
    }
    return true;
}

static inline void vf_du1_coord_wipe_all(VfDu1CoordState *c, bool du1_active,
                                         const VfDu1Surface *live_ref,
                                         VfCacheOp civac, VfCacheOp cvac) {
    if (!c) return;
    BattHudSurface b_live = {0};
    const BattHudSurface *b_ref = NULL;
    if (du1_active && live_ref) {
        b_live.yuv = live_ref->yuv;
        b_live.alpha = live_ref->alpha;
        b_live.width = live_ref->width;
        b_live.height = live_ref->height;
        b_live.yuv_stride = live_ref->yuv_stride;
        b_live.alpha_stride = live_ref->alpha_stride;
        b_ref = &b_live;
    }
    vf_guides_wipe_mru_checked(&c->guides, du1_active, live_ref, civac, cvac);
    vf_focal_hud_wipe_mru_checked(&c->focal, du1_active, live_ref, civac, cvac);
    batt_hud_wipe_mru_checked(&c->batt, du1_active, b_ref, civac, cvac);
}

static inline bool vf_du1_coord_tick(VfDu1CoordState *c, const VfDu1CoordInput *in,
                                     const VfDu1Surface *surf, const VfViewportRegs *vp,
                                     VfCacheOp civac, VfCacheOp cvac) {
    if (!c || !in) return false;
    bool du1_live = in->du1_clock_on &&
                    (in->active_dev == VF_DU1_DEV_LCD || in->active_dev == VF_DU1_DEV_EVF) &&
                    vf_du1_surface_valid(surf);

    if (!in->in_liveview || !du1_live) {
        vf_du1_coord_wipe_all(c, du1_live, du1_live ? surf : NULL, civac, cvac);
        return false;
    }

    BattHudSurface b_surf = {
        .yuv = surf->yuv,
        .alpha = surf->alpha,
        .width = surf->width,
        .height = surf->height,
        .yuv_stride = surf->yuv_stride,
        .alpha_stride = surf->alpha_stride,
    };

    /* Edge guard: if Battery is turning ON while Guides are drawn (e.g. 4:3 passes x=58),
     * wipe Guides first so untouched 67_ batt_hud sees 0x00 alpha with 0 collisions. */
    if (in->batt_en && !c->batt.drawn && c->guides.drawn) {
        vf_guides_wipe_mru_checked(&c->guides, true, surf, civac, cvac);
    }

    /* 1. Battery % HUD (0xE8..0xEB) */
    if (in->batt_en) {
        /* Alternate left gutter, retaining the original pitches. The MRU
         * records the translated base so the corresponding wipe is exact. */
        for (unsigned dx=0; dx<=160 && dx+BATT_HUD_X+BATT_HUD_W<=surf->width; dx+=80) {
            b_surf.yuv=surf->yuv+2*dx;
            b_surf.alpha=surf->alpha+dx;
            if (batt_hud_paint_surface(&c->batt,&b_surf,in->batt_pct,
                                       in->batt_external,in->batt_valid,civac,cvac)) break;
        }
    } else if (c->batt.mru_count > 0u) {
        batt_hud_wipe_mru_checked(&c->batt, true, &b_surf, civac, cvac);
    }

    /* 2. Focal Length HUD (0xEC..0xEF) */
    if (in->focal_en) {
        VfFocalResolved res;
        vf_focal_resolve(&in->lens_raw, &res);
        (void)vf_focal_hud_paint_surface(&c->focal, surf, &res, civac, cvac);
    } else if (c->focal.mru_count > 0u) {
        vf_focal_hud_wipe_mru_checked(&c->focal, true, surf, civac, cvac);
    }

    /* 3. Aspect Frame Guides (0xE4..0xE7) — yields per-pair to Nikon OSD + pills */
    if (in->guide_preset > VF_GUIDE_OFF && in->guide_preset < VF_GUIDE_COUNT) {
        VfRect active;
        if (vf_resolve_active_3to2_rect(surf, in->active_dev, vp, &active)) {
            (void)vf_guides_paint_surface(&c->guides, surf, &active, in->guide_preset, civac, cvac);
        }
    } else if (c->guides.mru_count > 0u) {
        vf_guides_wipe_mru_checked(&c->guides, true, surf, civac, cvac);
    }

    return true;
}

#endif /* KONESTRA_VF_DU1_COORDINATOR_H */
