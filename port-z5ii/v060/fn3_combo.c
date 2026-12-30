#include "fn3_combo.h"

static uint32_t rd32_le(const uint8_t *p) {
    return ((uint32_t)p[0]) |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static void wr32_le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void copy_report_52(uint8_t *dst, const uint8_t *src) {
    for (size_t i = 0; i < Z5II_SWITCH_REPORT_LEN; ++i) {
        dst[i] = src[i];
    }
}

#include "../z5_atomic.h"
static bool has_dial_activity(Fn3ComboCtx *ctx, const uint8_t *report) {
    bool changed = false;
    for (unsigned i = 16; i < 32; ++i) changed |= report[i] != 0;
    for (unsigned i = 0; i < 20; ++i) {
        changed |= ctx->abs_valid && ctx->prev_abs[i] != report[i+32];
        ctx->prev_abs[i] = report[i+32];
    }
    ctx->abs_valid = true;
    return changed;
}

void fn3_combo_init(Fn3ComboCtx *ctx, const UnlocksRuntimeGate *gate) {
    if (!ctx) {
        return;
    }
    ctx->abs_valid = false;
    ctx->gate                           = gate;
    ctx->state                          = FN3_SM_IDLE;
    ctx->priority_blocked_until_release = false;
    ctx->mailbox.pending_action         = (uint32_t)FN3_ACTION_OFF;
    ctx->mailbox.last_action            = (uint32_t)FN3_ACTION_OFF;
    ctx->mailbox.trigger_seq            = 0u;
    ctx->mailbox.priority_aborts        = 0u;
    ctx->mailbox.rolling_masks          = 0u;
}

void fn3_combo_reset(Fn3ComboCtx *ctx) {
    if (!ctx) {
        return;
    }
    ctx->state                          = FN3_SM_IDLE;
    ctx->priority_blocked_until_release = false;
}

static uint32_t active_fn3_action(const Fn3ComboCtx *ctx) {
    if (!ctx || !unlocks_gate_is_live(ctx->gate)) {
        return (uint32_t)FN3_ACTION_OFF;
    }
    uint32_t action = ctx->gate->fn3_action;
    if (action == (uint32_t)FN3_ACTION_OFF || action >= (uint32_t)FN3_ACTION_COUNT) {
        return (uint32_t)FN3_ACTION_OFF;
    }
    return action;
}

static const uint8_t *emit_masked_copy(const uint8_t *report_in,
                                       uint8_t *report_copy_out,
                                       uint32_t sw0,
                                       uint32_t sw2) {
    copy_report_52(report_copy_out, report_in);
    /* Mask ONLY Fn1 (SW0 bit 14) and Fn2 (SW2 bit 14); shutter, AF-ON, dials untouched */
    wr32_le(report_copy_out + 0u, sw0 & ~Z5II_SW0_FN1);
    wr32_le(report_copy_out + 8u, sw2 & ~Z5II_SW2_FN2);
    return report_copy_out;
}

const uint8_t *fn3_combo_filter_report(Fn3ComboCtx *ctx,
                                       const uint8_t *report_in,
                                       uint8_t *report_copy_out) {
    if (!ctx || !report_in || !report_copy_out) {
        return report_in;
    }

    uint32_t action = active_fn3_action(ctx);
    if (action == (uint32_t)FN3_ACTION_OFF) {
        /* Disabled or card ejected -> reset state and return verbatim pointer */
        ctx->state                          = FN3_SM_IDLE;
        ctx->priority_blocked_until_release = false;
        return report_in;
    }

    uint32_t sw0 = rd32_le(report_in + 0u);
    uint32_t sw1 = rd32_le(report_in + 4u);
    uint32_t sw2 = rd32_le(report_in + 8u);

    bool fn1      = (sw0 & Z5II_SW0_FN1) != 0u;
    bool fn2      = (sw2 & Z5II_SW2_FN2) != 0u;
    bool priority = has_dial_activity(ctx, report_in) || ((sw0 & Z5II_SW0_PRIORITY_MASK) != 0u) ||
                    ((sw1 & Z5II_SW1_CANCEL_MASK) != 0u);

    /* Both Fn keys released -> always return to clean IDLE */
    if (!fn1 && !fn2) {
        ctx->state                          = FN3_SM_IDLE;
        ctx->priority_blocked_until_release = false;
        return report_in;
    }

    /* Priority controls (shutter half/full, AF-ON, dials, MENU/PLAY/DELETE/MOVIE) ALWAYS win! */
    if (priority) {
        if (ctx->state == FN3_SM_CHORD_ACTIVE || ctx->state == FN3_SM_ROLLING_SUPPRESS) {
            ctx->mailbox.priority_aborts++;
            ctx->state                          = FN3_SM_ROLLING_SUPPRESS;
            ctx->priority_blocked_until_release = true;
            /* Let shutter / AF-ON / dials pass 100% intact; mask only lingering chord Fn bits */
            return emit_masked_copy(report_in, report_copy_out, sw0, sw2);
        }
        /* Never interfere with normal Fn1+dial / Fn2+dial / shutter / AF-ON! */
        ctx->priority_blocked_until_release = true;
        ctx->state = fn1 ? FN3_SM_SINGLE_FN1 : FN3_SM_SINGLE_FN2;
        return report_in;
    }

    if (ctx->priority_blocked_until_release) {
        /* Wait until both Fn keys are fully released before allowing a new chord */
        if (ctx->state == FN3_SM_ROLLING_SUPPRESS) {
            ctx->mailbox.rolling_masks++;
            return emit_masked_copy(report_in, report_copy_out, sw0, sw2);
        }
        return report_in;
    }

    /* Both Fn1 and Fn2 pressed cleanly with zero priority interference */
    if (fn1 && fn2) {
        bool hold_fn1_only = (ctx->gate && ctx->gate->fn3_hold_fn1_only != 0u);

        if (ctx->state == FN3_SM_CHORD_ACTIVE) {
            /* Stay latched: mask Fn1 & Fn2, do NOT re-trigger while held */
            return emit_masked_copy(report_in, report_copy_out, sw0, sw2);
        }

        if (ctx->state == FN3_SM_ROLLING_SUPPRESS) {
            ctx->mailbox.rolling_masks++;
            return emit_masked_copy(report_in, report_copy_out, sw0, sw2);
        }

        /* Strict Fn1-first mode ignores Fn2-held + Fn1-pressed */
        if (hold_fn1_only && ctx->state == FN3_SM_SINGLE_FN2) {
            ctx->priority_blocked_until_release = true;
            return report_in;
        }

        /* Clean rising edge: IDLE (simultaneous), SINGLE_FN1 (hold Fn1 + press Fn2), or SINGLE_FN2 */
        ctx->state                  = FN3_SM_CHORD_ACTIVE;
        ctx->mailbox.pending_action = action;
        ctx->mailbox.last_action    = action;
        ctx->mailbox.trigger_seq++;
        return emit_masked_copy(report_in, report_copy_out, sw0, sw2);
    }

    /* Only ONE of Fn1 or Fn2 is pressed */
    if (ctx->state == FN3_SM_CHORD_ACTIVE || ctx->state == FN3_SM_ROLLING_SUPPRESS) {
        /* Rolling release after a chord: suppress lingering single Fn until BOTH lift */
        ctx->state = FN3_SM_ROLLING_SUPPRESS;
        ctx->mailbox.rolling_masks++;
        return emit_masked_copy(report_in, report_copy_out, sw0, sw2);
    }

    /* Normal single Fn1 or single Fn2 press: zero interference, pass original pointer */
    ctx->state = fn1 ? FN3_SM_SINGLE_FN1 : FN3_SM_SINGLE_FN2;
    return report_in;
}

uint32_t fn3_combo_consume_action(Fn3ComboCtx *ctx) {
    if (!ctx) {
        return (uint32_t)FN3_ACTION_OFF;
    }
    return z5_take(&ctx->mailbox.pending_action, FN3_ACTION_OFF);
}
