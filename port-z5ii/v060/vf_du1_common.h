/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
/* Konestra-Z5II v0.6.0 — Shared DU1 Format 6 Overlay Infrastructure (+0U, 0 B Pool 0)
 *
 * C120 DU1 (0x15484000) internal panel contract:
 *   - Hardware target: DU1 (0x15484000) ONLY (drives BOTH LCD 1024x682 & EVF 1280x960).
 *     DU0 (0x15480000, HDMI) is NEVER probed or written.
 *   - Clock gate: (*(const volatile uint32_t *)0xA02DAC928 & 2u) != 0 &&
 *                 *(const volatile uintptr_t *)0xA02808478 == 0x15484000.
 *   - Live output selector: 0x403A099C() in {1 (LCD), 4 (EVF)}.
 *   - Read slot 0 directly at +0x2440/+0x2444.
 *   - Cache safety: DC CIVAC before reading/modifying partial cache lines; DC CVAC
 *     after writes. NEVER emits DC IVAC.
 *   - Disjoint sentinel alpha bands across all 3 DU1 overlays (compile-time verified):
 *       Aspect Frame Guides (vf_guides_du1): 0xE4..0xE7
 *       Battery % HUD       (67_ batt_hud):  0xE8..0xEB (untouched!)
 *       LiveView Focal HUD  (vf_focal_hud):  0xEC..0xEF
 */
#ifndef KONESTRA_VF_DU1_COMMON_H
#define KONESTRA_VF_DU1_COMMON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Verified Z5II C 1.20 ROM DU1 (0x15484000) Slot 0 Format 6 constants */
enum {
    VF_DU1_MMIO_BASE      = 0x15484000u,
    VF_DU1_CLK_BIT        = 2u,          /* Bit 1 of 0xA02DAC928 */
    VF_DU1_DEV_LCD        = 1u,          /* 0x403A099C() == 1 -> LCD 1024x682 */
    VF_DU1_DEV_EVF        = 4u,          /* 0x403A099C() == 4 -> EVF 1280x960 */
    VF_DU1_FMT_Y0Y1UV_A8    = 6u,          /* Format 6: Y0Y1UV 4:2:2 + separate A8 */
    VF_DU1_OFF_OSD_ON     = 0x1200u,     /* output 0, bits [1:0] == 3u */
    VF_DU1_OFF_OSD_ON_1   = 0x1280u,     /* output 1 */
    VF_DU1_OFF_OUTPUT     = 0x15CCu,     /* 402b6a30, active output index */
    VF_DU1_OFF_FMT        = 0x2200u,     /* bits [2:0] == 6u */
    VF_DU1_OFF_BANK_SEL   = 0x2214u,     /* bits [17:16] = bank 0..3 */
    VF_DU1_OFF_SIZE       = 0x2400u,     /* [13:0] w, [29:16] h */
    VF_DU1_OFF_YUV_BASE   = 0x2440u,     /* + bank*8 (lo), + bank*8 + 4 (hi[3:0]) */
    VF_DU1_OFF_ALP_L      = 0x2500u,
    VF_DU1_OFF_ALP_H      = 0x2504u,
    VF_DU1_OFF_YSTR       = 0x2580u,     /* [15:0] YUV stride */
    VF_DU1_OFF_ASTR       = 0x25C0u,     /* [15:0] Alpha stride */
    VF_DU1_OFF_EN         = 0x2640u,     /* bit 0 = Slot 0 enable */
    VF_DU1_MRU_SLOTS      = 3u,

    /* Strictly disjoint sentinel alpha ranges */
    VF_ALPHA_GUIDE_MIN    = 0xE4u,
    VF_ALPHA_GUIDE_CORNER_SH = 0xE4u,
    VF_ALPHA_GUIDE_SHADOW = 0xE5u,
    VF_ALPHA_GUIDE_CORE   = 0xE6u,
    VF_ALPHA_GUIDE_CORNER = 0xE7u,
    VF_ALPHA_GUIDE_MAX    = 0xE7u,

    VF_ALPHA_BATT_MIN     = 0xE8u,       /* Owned by 67_ batt_hud.h */
    VF_ALPHA_BATT_MAX     = 0xEBu,

    VF_ALPHA_FOCAL_MIN    = 0xECu,
    VF_ALPHA_FOCAL_BG     = 0xECu,
    VF_ALPHA_FOCAL_SUB    = 0xEDu,
    VF_ALPHA_FOCAL_BD     = 0xEEu,
    VF_ALPHA_FOCAL_FG     = 0xEFu,
    VF_ALPHA_FOCAL_MAX    = 0xEFu,

    /* v0.6.0 UxConfig bit extensions (compatible with v0.5.3 UX_BATT_HUD = 32) */
    VF_UX_BATT_HUD_BIT    = 32u,         /* bit 5 (existing v0.5.3 W_PILL, default OFF) */
    VF_UX_FOCAL_HUD_BIT   = 64u,         /* bit 6 (new v0.6.0 W_PILL, default OFF) */
};

_Static_assert(VF_ALPHA_GUIDE_MAX < VF_ALPHA_BATT_MIN, "Guide and Batt sentinels must be disjoint");
_Static_assert(VF_ALPHA_BATT_MAX < VF_ALPHA_FOCAL_MIN, "Batt and Focal sentinels must be disjoint");
_Static_assert(VF_ALPHA_FOCAL_MAX < 0xF0u, "Sentinels must stay strictly below 0xF0");

/* Verified Z5II C 1.20 RAM addresses */
#define VF_Z5II_VA_DU_CLK          UINT64_C(0xA02DAC928) /* u32, bit 1 = DU1 clock */
#define VF_Z5II_VA_DU1_BASE_PTR    UINT64_C(0xA02808478) /* ptr == 0x15484000 */
#define VF_Z5II_VA_VIEWPORT_STRUCT UINT64_C(0xA0338C650) /* Live 3:2 viewport (0x4039E228) */
#define VF_Z5II_FN_ACTIVE_DEV      UINT64_C(0x403A099C)  /* uint32_t (*)(void) -> 1=LCD, 4=EVF */

typedef struct {
    uint32_t osd_on;       /* selected +0x1200 or +0x1280 */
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
} VfDu1Mmio;

typedef struct {
    uint8_t *yuv;
    uint8_t *alpha;
    uint32_t width;
    uint32_t height;
    uint32_t yuv_stride;
    uint32_t alpha_stride;
} VfDu1Surface;

typedef struct {
    uint32_t unused[2],format,pad;
    uint64_t base;
    uint32_t stride,height,area,width,plane[4];
    uint64_t descriptor;
} VfL1Query;
_Static_assert(sizeof(VfL1Query)==64 && offsetof(VfL1Query,base)==16 &&
               offsetof(VfL1Query,descriptor)==56,"C120 L1 ABI");

static inline bool vf_l1_surface(VfDu1Surface *s,unsigned dev,const VfL1Query *q,
                                 uintptr_t desc, uintptr_t alpha) {
    uint32_t w=dev==1 ? 1024u:1280u, h=dev==1 ? 682u:960u;
    uintptr_t delta=desc-0xa02f97058ull;
    if ((dev!=1 && dev!=4) || delta>2*0x4c0 || delta%0x4c0 || q->descriptor!=desc ||
        q->format!=5 || q->width!=w || q->stride!=w || q->height!=h || q->area!=w*h ||
        q->base!=0xa1e4fe400ull+delta/0x4c0*0x384000 ||
        alpha!=q->base+2*w*h || alpha+w*h>0xa1ef8a400ull) return false;
    *s=(VfDu1Surface){(uint8_t *)q->base,(uint8_t *)alpha,w,h,2*w,w};
    return true;
}

typedef struct {
    uint32_t x0;
    uint32_t y0;
    uint32_t x1; /* exclusive */
    uint32_t y1; /* exclusive */
} VfRect;

/* Exact mirror of Z5II C 1.20 0xA0338C650 live viewport struct (verified at 0x4047AF60) */
typedef struct {
    uint32_t flags;       /* +0x00: bit 0 = LCD valid, bit 2 = EVF valid */
    uint16_t lcd_disp_w;  /* +0x04 */
    uint16_t lcd_disp_h;  /* +0x06 */
    int16_t  lcd_l;       /* +0x08 */
    int16_t  lcd_t;       /* +0x0A */
    int16_t  lcd_r;       /* +0x0C */
    int16_t  lcd_b;       /* +0x0E */
    uint16_t evf_disp_w;  /* +0x10 */
    uint16_t evf_disp_h;  /* +0x12 */
    int16_t  evf_l;       /* +0x14 */
    int16_t  evf_t;       /* +0x16 */
    int16_t  evf_r;       /* +0x18 */
    int16_t  evf_b;       /* +0x1A */
} VfViewportRegs;

_Static_assert(sizeof(VfViewportRegs) == 28u, "VfViewportRegs must match 0xA0338C650 layout");

typedef void (*VfCacheOp)(const void *addr, size_t len);

static inline bool vf_alpha_is_guide(uint8_t a) {
    return a >= VF_ALPHA_GUIDE_MIN && a <= VF_ALPHA_GUIDE_MAX;
}

static inline bool vf_alpha_is_batt(uint8_t a) {
    return a >= VF_ALPHA_BATT_MIN && a <= VF_ALPHA_BATT_MAX;
}

static inline bool vf_alpha_is_focal(uint8_t a) {
    return a >= VF_ALPHA_FOCAL_MIN && a <= VF_ALPHA_FOCAL_MAX;
}

static inline bool vf_du1_surface_valid(const VfDu1Surface *s) {
    if (!s || !s->yuv || !s->alpha) return false;
    if (s->width < 128u || s->height < 128u || s->width > 4096u || s->height > 4096u) return false;
    if ((s->yuv_stride & 1u) != 0u || s->yuv_stride < s->width * 2u || s->yuv_stride > 8192u) return false;
    if (s->alpha_stride < s->width || s->alpha_stride > 4096u) return false;
    return true;
}

static inline bool vf_du1_surface_same_geom(const VfDu1Surface *a, const VfDu1Surface *b) {
    return a && b &&
           a->width == b->width && a->height == b->height &&
           a->yuv_stride == b->yuv_stride && a->alpha_stride == b->alpha_stride;
}

/* C120 A19400000..A3fffffff is NC. Use its WB alias only after
 * checking translations. Never turn low bus offsets into RAM. */
static inline uintptr_t vf_du1_bus_to_va(uint64_t pa,size_t bytes) {
    if ((pa>>34)==3) pa-=UINT64_C(0x400000000);
    if (pa<UINT64_C(0xa19400000) || !bytes || bytes>0x26c00000u ||
        pa>UINT64_C(0xa40000000)-bytes || (pa&3)) return 0;
    return pa+UINT64_C(0x400000000);
}

static inline void vf_disp_slot0(const volatile uint32_t *du,VfDu1Mmio *r) {
    /* 402b2e9c selects the command register by output. Do not accept a
     * running inactive output or a switch in progress. */
    unsigned output=du[VF_DU1_OFF_OUTPUT/4]&1;
    r->osd_on=du[(output ? VF_DU1_OFF_OSD_ON_1:VF_DU1_OFF_OSD_ON)/4];
    r->fmt=du[VF_DU1_OFF_FMT/4];
    r->en=du[VF_DU1_OFF_EN/4];
    r->size=du[VF_DU1_OFF_SIZE/4];
    r->yuv_lo[0]=du[VF_DU1_OFF_YUV_BASE/4];
    r->yuv_hi[0]=du[VF_DU1_OFF_YUV_BASE/4+1];
    r->alp_lo=du[VF_DU1_OFF_ALP_L/4];
    r->alp_hi=du[VF_DU1_OFF_ALP_H/4];
    r->ystr=du[VF_DU1_OFF_YSTR/4];
    r->astr=du[VF_DU1_OFF_ASTR/4];
    if ((du[VF_DU1_OFF_OUTPUT/4]&1)!=output) r->osd_on=0;
}

/* Parse verified Z5II C 1.20 DU1 Slot 0 Format 6 MMIO snapshot with exact P0 masks. */
static inline bool vf_du1_parse_mmio(const VfDu1Mmio *r, VfDu1Surface *out) {
    if (!r || !out) return false;
    if ((r->osd_on & 3u) != 3u) return false;
    if ((r->en & 1u) == 0u) return false;
    if ((r->fmt & 7u) != VF_DU1_FMT_Y0Y1UV_A8) return false;

    uint32_t w = r->size & 0x3FFFu;
    uint32_t h = (r->size >> 16) & 0x3FFFu;
    uint32_t ystr = r->ystr & 0xFFFFu;
    uint32_t astr = r->astr & 0xFFFFu;
    if (w < 128u || h < 128u || w > 4096u || h > 4096u ||
        (ystr & 1u) != 0u || ystr < w * 2u || ystr > 8192u || astr < w || astr > 4096u) {
        return false;
    }

    const uint32_t bank=0;
    uint64_t yuv_pa = (uint64_t)r->yuv_lo[bank] | ((uint64_t)(r->yuv_hi[bank] & 0xFu) << 32);
    uint64_t alp_pa = (uint64_t)r->alp_lo | ((uint64_t)(r->alp_hi & 0xFu) << 32);
    uintptr_t yuv_va = vf_du1_bus_to_va(yuv_pa, (size_t)ystr * h);
    uintptr_t alp_va = vf_du1_bus_to_va(alp_pa, (size_t)astr * h);
    if (!yuv_va || !alp_va || (w&1) ||
        (yuv_va<alp_va+(size_t)astr*h && alp_va<yuv_va+(size_t)ystr*h)) return false;

    out->yuv = (uint8_t *)yuv_va;
    out->alpha = (uint8_t *)alp_va;
    out->width = w;
    out->height = h;
    out->yuv_stride = ystr;
    out->alpha_stride = astr;
    return true;
}

/* Resolve the live 3:2 LiveView active viewport on LCD (dev=1) or EVF (dev=4).
 * Uses firmware 0xA0338C650 when valid and geometry-matched, otherwise computes
 * the exact centered 3:2 active rect inside the surface (even-aligned X). */
static inline bool vf_resolve_active_3to2_rect(const VfDu1Surface *surf, uint32_t dev,
                                               const VfViewportRegs *vp, VfRect *out) {
    if (!vf_du1_surface_valid(surf) || !out) return false;
    if (dev != VF_DU1_DEV_LCD && dev != VF_DU1_DEV_EVF) return false;

    if (vp) {
        bool valid = (dev == VF_DU1_DEV_LCD) ? ((vp->flags & 1u) != 0u)
                                             : ((vp->flags & 4u) != 0u);
        uint32_t dw = (dev == VF_DU1_DEV_LCD) ? vp->lcd_disp_w : vp->evf_disp_w;
        uint32_t dh = (dev == VF_DU1_DEV_LCD) ? vp->lcd_disp_h : vp->evf_disp_h;
        int32_t l = (dev == VF_DU1_DEV_LCD) ? vp->lcd_l : vp->evf_l;
        int32_t t = (dev == VF_DU1_DEV_LCD) ? vp->lcd_t : vp->evf_t;
        int32_t r = (dev == VF_DU1_DEV_LCD) ? vp->lcd_r : vp->evf_r;
        int32_t b = (dev == VF_DU1_DEV_LCD) ? vp->lcd_b : vp->evf_b;

        if (valid && dw == surf->width && dh == surf->height &&
            l >= 0 && t >= 0 && r <= (int32_t)surf->width && b <= (int32_t)surf->height &&
            (r - l) >= 128 && (b - t) >= 96) {
            uint32_t x0 = (uint32_t)l & ~1u;
            uint32_t x1 = (uint32_t)r & ~1u;
            if (x1 > x0 + 64u) {
                out->x0 = x0;
                out->y0 = (uint32_t)t;
                out->x1 = x1;
                out->y1 = (uint32_t)b;
                return true;
            }
        }
    }

    /* Deterministic centered 3:2 fallback:
     *   LCD 1024x682 -> (0, 0, 1024, 682)   [exact 3:2: 1024*2=2048 vs 682*3=2046]
     *   EVF 1280x960 -> (0, 54, 1280, 906)  [1280x852, exact centered 3:2] */
    uint32_t w = surf->width & ~1u;
    uint32_t h = surf->height;
    if (w * 2u > h * 3u + 3u) {
        /* Wider than 3:2 -> pillarbox */
        uint32_t aw = ((h * 3u) / 2u) & ~1u;
        uint32_t x0 = ((w - aw) / 2u) & ~1u;
        out->x0 = x0;
        out->y0 = 0u;
        out->x1 = x0 + aw;
        out->y1 = h;
    } else if (h * 3u > w * 2u + 3u) {
        /* Taller than 3:2 (e.g. 4:3 EVF 1280x960) -> letterbox */
        uint32_t ah = ((w * 2u) / 3u) & ~1u;
        uint32_t y0 = (h - ah) / 2u;
        out->x0 = 0u;
        out->y0 = y0;
        out->x1 = w;
        out->y1 = y0 + ah;
    } else {
        out->x0 = 0u;
        out->y0 = 0u;
        out->x1 = w;
        out->y1 = h;
    }
    return true;
}

#endif /* KONESTRA_VF_DU1_COMMON_H */
