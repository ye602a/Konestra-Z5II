/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
/* Konestra-Z5II v0.6.0 — +0U LiveView Focal Length HUD on DU1 (0x15484000)
 *
 * Verified Nikon Z5II C 1.20 (C 1.20 ROM) live lens RAM / property sources:
 *   0x04002C0C -> RAM 0xA03EB58B0 (u32): Lens mount/CPU kind
 *       0 = Detached / passive unchipped adapter (0x403A9C48)
 *       1 = Z-mount CPU lens (live bus 0x127 -> 0.1 mm at 0x4104BEA0)
 *       2 = Non-CPU manual lens
 *       3 = F-mount CPU lens via FTZ (LUT 0xA02B1F248 -> 0.1 mm at 0x4104BF1C)
 *   0x00002C01 -> RAM 0xA03EB5880 (u32): Live focal length in 0.1 mm (PTP 0x5008 *10)
 *   0x04002C07 -> RAM 0xA03EB5894 (u32): Lens min focal length in 0.1 mm (PTP 0xD0E3)
 *   0x04002C08 -> RAM 0xA03EB5898 (u32): Lens max focal length in 0.1 mm (PTP 0xD0E4)
 *   0x06001B33 -> RAM 0xA03EA87AC (u32): Active Non-CPU slot (0..19 = #1..#20)
 *   0x06001B34+slot -> RAM 0xA03EA87B0 + 4*slot (u32): Registered Non-CPU fl (0.1 mm)
 *
 * Geometry & coexistence with 67_ batt_hud (x=8, y=240, w=68, h=28, alpha 0xE8..0xEB):
 *   - Positioned cleanly 6px below batt_hud: (x=8, y=274, w=96, h=38), even X & W.
 *   - Dedicated sentinel alpha band: 0xEC..0xEF (zero overlap with batt_hud or guides).
 *   - Strictly 0 B Pool 0 heap (static BSS state only).
 *   - Default OFF (UX_FOCAL_HUD W_PILL bit 6 = 0); instant MRU wipe on toggle OFF / eject.
 */
#ifndef KONESTRA_VF_FOCAL_HUD_H
#define KONESTRA_VF_FOCAL_HUD_H

#include "vf_du1_common.h"

/* Verified Z5II C 1.20 live lens RAM addresses */
#define VF_Z5II_RAM_LENS_KIND       UINT64_C(0xA03EB58B0) /* 0x04002C0C u32 */
#define VF_Z5II_RAM_FOCAL_CUR_DM    UINT64_C(0xA03EB5880) /* 0x00002C01 u32 (0.1 mm) */
#define VF_Z5II_RAM_FOCAL_MIN_DM    UINT64_C(0xA03EB5894) /* 0x04002C07 u32 (0.1 mm) */
#define VF_Z5II_RAM_FOCAL_MAX_DM    UINT64_C(0xA03EB5898) /* 0x04002C08 u32 (0.1 mm) */
#define VF_Z5II_RAM_NONCPU_SLOT     UINT64_C(0xA03EA87AC) /* 0x06001B33 u32 (0..19) */
#define VF_Z5II_RAM_NONCPU_FL_BASE  UINT64_C(0xA03EA87B0) /* 0x06001B34+slot u32[20] (0.1 mm) */
#define VF_Z5II_RAM_LENS_CONTACT    UINT64_C(0xA03EB52FA) /* 0x00002508 u8 */

enum {
    VF_FOCAL_HUD_X         = 8u,
    VF_FOCAL_HUD_Y         = 274u, /* 6px below batt_hud (240 + 28 = 268) */
    VF_FOCAL_HUD_W         = 96u,  /* even width for YUYV 4:2:2 pairs */
    VF_FOCAL_HUD_H         = 38u,
    VF_FOCAL_NONCPU_SLOTS  = 20u,
    VF_FOCAL_DM_MIN        = 10u,    /* 1.0 mm */
    VF_FOCAL_DM_MAX        = 99990u, /* 9999.0 mm (matches Nikon 0x4042C934 clamp 0x18696) */
};

_Static_assert((VF_FOCAL_HUD_X & 1u) == 0u && (VF_FOCAL_HUD_W & 1u) == 0u,
               "Focal HUD rect X and W must be even for YUYV 4:2:2");
_Static_assert(VF_FOCAL_HUD_Y >= 240u + 28u + 4u,
               "Focal HUD must stay strictly below batt_hud (240..268)");

typedef enum {
    VF_LENS_DETACHED      = 0, /* 2C0C == 0 or invalid */
    VF_LENS_Z_PRIME       = 1, /* 2C0C == 1, min == max */
    VF_LENS_Z_ZOOM        = 2, /* 2C0C == 1, min < max */
    VF_LENS_FTZ_PRIME     = 3, /* 2C0C == 3, min == max */
    VF_LENS_FTZ_ZOOM      = 4, /* 2C0C == 3, min < max */
    VF_LENS_NONCPU_REG    = 5, /* 2C0C == 2, slot < 20, fl > 0 */
    VF_LENS_NONCPU_UNREG  = 6, /* 2C0C == 2, slot >= 20 or fl == 0 */
} VfLensStatus;

/* Raw snapshot read atomically from Z5II RAM (or mock test fixture) */
typedef struct {
    uint32_t lens_kind_2c0c;     /* 0xA03EB58B0 */
    uint32_t focal_cur_dm_2c01;  /* 0xA03EB5880 (0.1 mm) */
    uint32_t focal_min_dm_2c07;  /* 0xA03EB5894 (0.1 mm) */
    uint32_t focal_max_dm_2c08;  /* 0xA03EB5898 (0.1 mm) */
    uint32_t noncpu_slot_1b33;   /* 0xA03EA87AC (0..19) */
    uint32_t noncpu_fl_dm;       /* *(0xA03EA87B0 + 4*slot) if slot < 20 else 0 */
} VfLensRaw;

typedef struct {
    VfLensStatus status;
    uint32_t focal_dm;   /* Validated 0.1 mm (0 when invalid/detached/unregistered) */
    uint32_t min_dm;     /* Validated min 0.1 mm (0 when unavailable) */
    uint32_t max_dm;     /* Validated max 0.1 mm (0 when unavailable) */
    uint8_t  noncpu_num; /* 1..20 for registered non-CPU, else 0 */
    uint8_t  valid;      /* 1 = focal_dm valid, 0 = do not fabricate focal length */
    char primary[10];    /* e.g. "35mm", "24.5mm", "1043mm", "--mm" */
    char subline[14];    /* e.g. "24-70", "Z PRIME", "FTZ 70-200", "MF #1", "NO LENS" */
} VfFocalResolved;

typedef struct {
    VfDu1Surface mru[VF_DU1_MRU_SLOTS];
    uint32_t mru_count;
    uint32_t paints;
    uint32_t wipes;
    uint32_t collisions;
    uint32_t stale_skips;
    uint8_t  drawn;
    uint8_t  pad[3];
} VfFocalHudState;

/* Pure resolver: turns raw Z5II RAM lens values into validated display strings.
 * NEVER fabricates focal length for detached or unregistered non-CPU lenses. */
void vf_focal_resolve(const VfLensRaw *raw, VfFocalResolved *out);

/* Paint focal length pill at (8, 274, 96, 38) on DU1 Format 6 surface.
 * Enforces strict foreign-alpha occupancy guard (never overwrites Nikon OSD or
 * batt_hud 0xE8..0xEB; may paint cleanly over our own guide sentinel 0xE4..0xE7). */
bool vf_focal_hud_paint_surface(VfFocalHudState *st, const VfDu1Surface *s,
                                const VfFocalResolved *res,
                                VfCacheOp dcache_civac, VfCacheOp dcache_cvac);

/* Geometry- and clock-checked 3-slot MRU wipe (clears ONLY sentinels 0xEC..0xEF). */
void vf_focal_hud_wipe_mru_checked(VfFocalHudState *st, bool du1_active,
                                   const VfDu1Surface *live_ref,
                                   VfCacheOp dcache_civac, VfCacheOp dcache_cvac);

#endif /* KONESTRA_VF_FOCAL_HUD_H */
