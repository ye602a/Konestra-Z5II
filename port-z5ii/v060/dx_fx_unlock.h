#ifndef KONESTRA_V060_DX_FX_UNLOCK_H
#define KONESTRA_V060_DX_FX_UNLOCK_H

#include "unlocks_cfg.h"

/*
 * Feature 3A: Disable Auto DX Crop (Nikon Z5II C 1.20)
 *
 * Community references audited:
 *   - QHXWL/zf-mods (docs/features/auto-dx-crop.md)
 *   - YCX81/z8-extended (modules/dx-fx/src/dx_fx.c & dx_fx_hooks.S)
 *   - Prior Z5II audit d158689a
 *
 * Verified Z5II C 1.20 DSIDs & C 1.20 ROM hook sites (9 sites across +6U):
 *   DSIDs:
 *     0x04002C0C : DX lens attached (1=DX lens, 0=FX/non-CPU)
 *     0x04002C13 : DX exception flag ("allow FX image area with DX lens")
 *   Hook sites (100% parity with YCX81/z8-extended, all default OFF!):
 *     0x40EA8AB4 (U234): F3A_dx_helper      (cbnz w6, 0x40EA8AC4)
 *     0x40EA8C7C (U234): F3A_dx_movie_frame (and w8, w9, w8)
 *     0x40EA8E7C (U234): F3A_dx_photo_area  (cbnz w12, 0x40EA8E88)
 *     0x403ADE9C (U58) : F3A_dx_menu_pred   (stp x19, x30, [sp, #-16]!; PTR64 @ 0x42CC46A0)
 *     0x405F442C (U95) : F3A_dx_route_1     (cbnz w0, 0x405F4460)
 *     0x40690888 (U105): F3A_dx_route_2     (cset w8, eq; preceded by cmp w0, #0)
 *     0x4083E7A8 (U131): F3A_dx_ptp_a       (cbz w0, 0x4083E7BC)
 *     0x4083EB4C (U131): F3A_dx_ptp_b       (cbz w0, 0x4083EB8C)
 *     0x4085DD98 (U133): F3A_dx_ptp_c       (cmp w0, #1; followed by b.eq 0x4085DDF0)
 *
 * Safety & UX improvements over zf-mods:
 *   - Default OFF (opt-in W_PILL), with explicit corner-vignetting warning in [?] help.
 *   - Zero VNVM writes; lens swap re-evaluates DSID 0x04002C0C dynamically.
 *   - Card-eject immediately reverts all 9 trampolines to bit-exact stock behavior.
 */

typedef enum {
    Z5II_AREA_FX = 0u,
    Z5II_AREA_DX = 1u,
    Z5II_AREA_1_1 = 2u,
    Z5II_AREA_16_9 = 3u
} Z5iiImageArea;

typedef struct {
    bool          dx_lens_attached;
    bool          stock_dx_exception;
    Z5iiImageArea user_selected_area;
} DxLensState;

typedef struct {
    Z5iiImageArea effective_area;
    bool          menu_grayed_out;
    bool          forced_dx_flag_written;
    bool          ptp_fx_allowed;
    bool          raw_exif_matches_area;
} DxDecision;

bool dx_fx_unlock_is_active(const UnlocksRuntimeGate *gate);

/*
 * Models the combined decision of the 9 Z5II DX-crop hooks during lens attach,
 * swap, menu selection, shooting, and PTP remote image-area queries.
 */
void dx_fx_evaluate(const UnlocksRuntimeGate *gate,
                    const DxLensState *lens,
                    DxDecision *out);

#endif /* KONESTRA_V060_DX_FX_UNLOCK_H */
