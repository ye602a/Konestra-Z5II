#ifndef KONESTRA_V060_HL_METERING_H
#define KONESTRA_V060_HL_METERING_H

#include "unlocks_cfg.h"

/*
 * Feature 3B: Highlight-Weighted Metering Extended Fine-Tune +-2.0 EV (Nikon Z5II C 1.20)
 *
 * Community references audited:
 *   - Make-Z63-Great-Again/M6GA-Plugins (plugins/hlrange/src/module.c)
 *   - Make-Z63-Great-Again/M6GA-Fenestra (module_services/core/highlight_metering.c & gates.S)
 *   - feugi/z5ii-settings-editor (Z5II VNVM offset 0x530, b6 signed sixths [-6..+6])
 *
 * NVRAM / Card-Eject Safety Design (ZERO VNVM writes!):
 *   - Stock Nikon b6 Highlight-Weighted fine-tune (DSID 0x060015DB, VNVM 0x530,
 *     ROM table 0x44AE6CF0) is STRICTLY constrained to [-6..+6] sixths (+-1.0 EV).
 *   - Writing out-of-range values (+-12) to VNVM 0x530 would risk UI/DataService
 *     desync or invalid-index faults if the SD card is ejected and stock boots.
 *   - Instead, stock b6 stays 100% untouched in VNVM, and our +-2.0 EV extension
 *     (hl_extra_sixths in [-12..+12]) lives exclusively in SD UX.CFG + RAM gate!
 *   - Total combined offset is safely clamped to +-3.0 EV (+-576 in 1/192 EV units),
 *     matching Nikon Z5II's own downstream clamp at 0x40D854EC (cmp w8, #0x241).
 *   - Card-eject sets hl_extra_sixths = 0 immediately -> 100% stock metering, ZERO risk.
 *
 * Verified Z5II C 1.20 C 1.20 ROM addresses (+1U U216, reusing U215 from 67_ 16U!):
 *   Stock rescale: 0x40C7897C (U199) uint32_t rescale(int32_t unit, HlFraction *f)
 *   ALL 3 Highlight-Weighted b6 (+7788/+7792 = 0x1E6C/0x1E70) sites in P0:
 *     0x40D7C818 (U215*): F3B_hl_prog  (BL 0x40C7897C; guarded by metering_mode == 3 at [x8,#7160])
 *     0x40D7EE68 (U215*): F3B_hl_live  (BL 0x40C7897C; live-view exposure preview)
 *     0x40D84140 (U216) : F3B_hl_shot  (BL 0x40C7897C; actual shutter exposure capture)
 */

#define Z5II_HL_UNIT              192     /* 1 EV = 192 internal metering units */
#define Z5II_HL_PER_SIXTH         32      /* 1/6 EV = 32 units */
#define Z5II_HL_TOTAL_SIXTHS_MAX  18      /* +-3.0 EV = +-18 sixths = +-576 units */
#define Z5II_HL_TOTAL_CLAMP       (Z5II_HL_TOTAL_SIXTHS_MAX * Z5II_HL_PER_SIXTH) /* 576 */

#define Z5II_METERING_MATRIX      0u
#define Z5II_METERING_CENTER      1u
#define Z5II_METERING_SPOT        2u
#define Z5II_METERING_HIGHLIGHT   3u

typedef struct {
    int32_t unit;
    int32_t value;
} HlFraction;

typedef uint32_t (*HlStockRescaleFn)(int32_t unit, HlFraction *frac);

typedef struct {
    const UnlocksRuntimeGate *gate;
    HlStockRescaleFn          stock_rescale; /* 0x40C7897C */
    uint32_t                  applied_prog;
    uint32_t                  applied_live_or_shot;
    uint32_t                  skipped_non_highlight;
    uint32_t                  skipped_out_of_range;
    uint32_t                  clamped_hits;
} HlMeteringCtx;

void hl_metering_init(HlMeteringCtx *ctx,
                      const UnlocksRuntimeGate *gate,
                      HlStockRescaleFn stock_rescale);

/*
 * Pure math helper: computes combined value in 1/192 EV units.
 * Leaves camera value untouched if |camera| > 576 or extra == 0.
 */
int32_t hl_metering_apply_offset(int32_t camera_val_192,
                                 int32_t extra_sixths,
                                 bool *was_clamped);

/* Site 0x40D7C818 (U215 reused): applies ONLY when metering_mode == Z5II_METERING_HIGHLIGHT (3) */
uint32_t hl_hook_program(HlMeteringCtx *ctx,
                         int32_t unit,
                         HlFraction *frac,
                         uint32_t metering_mode);

/* Sites 0x40D7EE68 (U215 reused) & 0x40D84140 (U216): dedicated Highlight-Weighted b6 rescales */
uint32_t hl_hook_direct(HlMeteringCtx *ctx,
                        int32_t unit,
                        HlFraction *frac);

#endif /* KONESTRA_V060_HL_METERING_H */
