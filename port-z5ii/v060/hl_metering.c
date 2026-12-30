#include "hl_metering.h"

void hl_metering_init(HlMeteringCtx *ctx,
                      const UnlocksRuntimeGate *gate,
                      HlStockRescaleFn stock_rescale) {
    if (!ctx) {
        return;
    }
    ctx->gate                  = gate;
    ctx->stock_rescale         = stock_rescale;
    ctx->applied_prog          = 0u;
    ctx->applied_live_or_shot  = 0u;
    ctx->skipped_non_highlight = 0u;
    ctx->skipped_out_of_range  = 0u;
    ctx->clamped_hits          = 0u;
}

static int32_t active_extra_sixths(const HlMeteringCtx *ctx) {
    if (!ctx || !unlocks_gate_is_live(ctx->gate)) {
        return 0;
    }
    int32_t extra = ctx->gate->hl_extra_sixths;
    if (extra < HL_EXTRA_SIXTHS_MIN) {
        extra = HL_EXTRA_SIXTHS_MIN;
    } else if (extra > HL_EXTRA_SIXTHS_MAX) {
        extra = HL_EXTRA_SIXTHS_MAX;
    }
    return extra;
}

int32_t hl_metering_apply_offset(int32_t camera_val_192,
                                 int32_t extra_sixths,
                                 bool *was_clamped) {
    if (was_clamped) {
        *was_clamped = false;
    }
    if (extra_sixths == 0) {
        return camera_val_192;
    }
    if (camera_val_192 < -Z5II_HL_TOTAL_CLAMP || camera_val_192 > Z5II_HL_TOTAL_CLAMP) {
        return camera_val_192;
    }
    if (extra_sixths < HL_EXTRA_SIXTHS_MIN) {
        extra_sixths = HL_EXTRA_SIXTHS_MIN;
    } else if (extra_sixths > HL_EXTRA_SIXTHS_MAX) {
        extra_sixths = HL_EXTRA_SIXTHS_MAX;
    }

    int32_t combined = camera_val_192 + (extra_sixths * Z5II_HL_PER_SIXTH);
    if (combined > Z5II_HL_TOTAL_CLAMP) {
        combined = Z5II_HL_TOTAL_CLAMP;
        if (was_clamped) {
            *was_clamped = true;
        }
    } else if (combined < -Z5II_HL_TOTAL_CLAMP) {
        combined = -Z5II_HL_TOTAL_CLAMP;
        if (was_clamped) {
            *was_clamped = true;
        }
    }
    return combined;
}

static uint32_t apply_after_stock(HlMeteringCtx *ctx,
                                  int32_t unit,
                                  HlFraction *frac,
                                  bool is_program) {
    if (!ctx || !ctx->stock_rescale) {
        return 0u;
    }
    uint32_t ok = ctx->stock_rescale(unit, frac);
    if (ok == 0u || !frac || unit != Z5II_HL_UNIT || frac->unit != Z5II_HL_UNIT) {
        return ok;
    }

    int32_t extra = active_extra_sixths(ctx);
    if (extra == 0) {
        return ok;
    }

    if (frac->value < -Z5II_HL_TOTAL_CLAMP || frac->value > Z5II_HL_TOTAL_CLAMP) {
        ctx->skipped_out_of_range++;
        return ok;
    }

    bool clamped = false;
    frac->value = hl_metering_apply_offset(frac->value, extra, &clamped);
    if (clamped) {
        ctx->clamped_hits++;
    }
    if (is_program) {
        ctx->applied_prog++;
    } else {
        ctx->applied_live_or_shot++;
    }
    return ok;
}

uint32_t hl_hook_program(HlMeteringCtx *ctx,
                         int32_t unit,
                         HlFraction *frac,
                         uint32_t metering_mode) {
    if (!ctx || !ctx->stock_rescale) {
        return 0u;
    }
    if (metering_mode != Z5II_METERING_HIGHLIGHT) {
        ctx->skipped_non_highlight++;
        return ctx->stock_rescale(unit, frac);
    }
    return apply_after_stock(ctx, unit, frac, true);
}

uint32_t hl_hook_direct(HlMeteringCtx *ctx,
                        int32_t unit,
                        HlFraction *frac) {
    return apply_after_stock(ctx, unit, frac, false);
}
