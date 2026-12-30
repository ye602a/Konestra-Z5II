#include "dx_fx_unlock.h"

bool dx_fx_unlock_is_active(const UnlocksRuntimeGate *gate) {
    return unlocks_gate_is_live(gate) && (gate->disable_auto_dx != 0u);
}

void dx_fx_evaluate(const UnlocksRuntimeGate *gate,
                    const DxLensState *lens,
                    DxDecision *out) {
    if (!lens || !out) {
        return;
    }
    bool allow_fx_on_dx = lens->stock_dx_exception || dx_fx_unlock_is_active(gate);

    if (!lens->dx_lens_attached) {
        /* FX or non-CPU lens: user's chosen area is always honored regardless of toggle */
        out->effective_area         = lens->user_selected_area;
        out->menu_grayed_out        = false;
        out->forced_dx_flag_written = false;
        out->ptp_fx_allowed         = true;
        out->raw_exif_matches_area  = true;
        return;
    }

    if (allow_fx_on_dx) {
        /* All 9 hooks suppress forced DX rewrite; Nikon encodes full RAW/EXIF for effective_area */
        out->effective_area         = lens->user_selected_area;
        out->menu_grayed_out        = false;
        out->forced_dx_flag_written = false;
        out->ptp_fx_allowed         = true;
        out->raw_exif_matches_area  = true;
    } else {
        /* Stock behavior: DX lens forces DX crop and grays out Photo Shooting Image Area */
        out->effective_area         = Z5II_AREA_DX;
        out->menu_grayed_out        = true;
        out->forced_dx_flag_written = true;
        out->ptp_fx_allowed         = false;
        out->raw_exif_matches_area  = true;
    }
}
