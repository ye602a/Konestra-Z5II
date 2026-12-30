/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
/* Konestra-Z5II v0.6.0 — +0U LiveView Aspect Frame Guides on DU1 (0x15484000)
 *
 * Presets: Off / 2.39:1 / 65:24 (XPan) / 4:3 / 1:1
 * - Respects exact live 3:2 active viewport on LCD (1024x682) and EVF (1280x960)
 *   via 0xA0338C650 (or deterministic centered 3:2 fallback).
 * - Dedicated sentinel alpha band 0xE4..0xE7 (disjoint from batt_hud 0xE8..0xEB
 *   and focal_hud 0xEC..0xEF).
 * - Per-pair alpha-occupancy yield: NEVER overwrites Nikon OSD icons, AF boxes,
 *   batt_hud, or focal_hud (skips any 2px YUYV pair containing foreign alpha).
 * - O(W+H) span-tracked 3-slot geometry- & clock-checked MRU wipe with DC CIVAC
 *   and DC CVAC (instant clean erase on preset change, menu open, playback,
 *   LCD<->EVF switch, or card eject). Strictly 0 B Pool 0 heap.
 */
#ifndef KONESTRA_VF_GUIDES_DU1_H
#define KONESTRA_VF_GUIDES_DU1_H

#include "vf_du1_common.h"

typedef enum {
    VF_GUIDE_OFF   = 0,
    VF_GUIDE_239_1 = 1, /* CinemaScope 2.39:1 (239:100) */
    VF_GUIDE_65_24 = 2, /* Hasselblad XPan 65:24 */
    VF_GUIDE_4_3   = 3, /* Classic / Medium Format 4:3 */
    VF_GUIDE_1_1   = 4, /* Square 1:1 */
    VF_GUIDE_COUNT = 5
} VfGuidePreset;

enum {
    VF_GUIDE_CORNER_LEN = 14u, /* L-shaped corner tick length (even for YUYV safety) */
};

typedef struct {
    VfDu1Surface surf;
    VfRect active;
    VfRect crop;
    uint8_t preset;
    uint8_t pad[3];
} VfGuideMruSlot;

typedef struct {
    VfGuideMruSlot mru[VF_DU1_MRU_SLOTS];
    uint32_t mru_count;
    uint32_t paints;
    uint32_t wipes;
    uint32_t yielded_pairs;
    uint32_t drawn_pairs;
    uint32_t stale_skips;
    uint8_t  active_preset;
    uint8_t  drawn;
    uint8_t  pad[2];
} VfGuidesState;

/* Compute exact inscribed even-X crop rect inside a 3:2 active LiveView rect. */
bool vf_guides_compute_crop(const VfRect *active, VfGuidePreset preset, VfRect *out_crop);

/* Paint aspect frame guides directly onto DU1 Format 6 surface.
 * Automatically wipes stale spans first if preset or geometry changed. */
bool vf_guides_paint_surface(VfGuidesState *st, const VfDu1Surface *s,
                             const VfRect *active, VfGuidePreset preset,
                             VfCacheOp dcache_civac, VfCacheOp dcache_cvac);

/* O(W+H) span-tracked geometry- & clock-checked MRU wipe (clears ONLY 0xE4..0xE7). */
void vf_guides_wipe_mru_checked(VfGuidesState *st, bool du1_active,
                                const VfDu1Surface *live_ref,
                                VfCacheOp dcache_civac, VfCacheOp dcache_cvac);

#endif /* KONESTRA_VF_GUIDES_DU1_H */
