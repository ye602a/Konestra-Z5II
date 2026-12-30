#ifndef KONESTRA_V060_FN3_COMBO_H
#define KONESTRA_V060_FN3_COMBO_H

#include "unlocks_cfg.h"

/*
 * Feature 4: Fn1 + Fn2 Virtual Fn3 Combo (Nikon Z5II C 1.20)
 *
 * Community references audited:
 *   - Make-Z63-Great-Again/M6GA-Plugins (plugins/fn3/src/fn3_policy.c)
 *   - Make-Z63-Great-Again/M6GA-Fenestra (fn3_gates.S, fn3_addrs.h, docs/z63-c201-fn3.md)
 *   - Prior Z5II audit R187 (§4 & Appendix A.1 switch bitmask table)
 *
 * Verified Z5II C 1.20 C 1.20 ROM hook site (+1U U210 ONLY!):
 *   0x40D2AB8C (U210): B 0x40D2A5D8 (pre16: 93feff1708e886d2c866a0f24801c0f2)
 *   Entry register: x0 = const uint8_t report[52] (0x34-byte physical MCU switch report)
 *     report[0..3]   = SW0 (uint32_t LE)
 *     report[4..7]   = SW1 (uint32_t LE)
 *     report[8..11]  = SW2 (uint32_t LE)
 *     report[12..15] = SW3 (uint32_t LE)
 *     report[16..51] = dials & auxiliary MCU payload (36 bytes)
 *
 * Exact verified Z5II physical key bitmasks (R187 Appendix A.1):
 *   SW0: FN1 = 0x00004000, AF_ON = 0x00200000, RELEASE_ON = 0x40000000,
 *        RELEASE_HALF = 0x80000000, VPOS/10PIN_RELEASE = 0x3C000000
 *   SW1: PLAY = 0x00000002, PIC_CTRL = 0x00000800, MOVIE = 0x00002000,
 *        DELETE = 0x00004000, MENU = 0x00008000
 *   SW2: FN2 = 0x00004000, FN3 = 0x00002000, DISP = 0x00100000
 *
 * Zero-interference state machine:
 *   - Single Fn1 or single Fn2 passes straight through UNMODIFIED!
 *   - Shutter half-press, full release, AF-ON, VPOS/10PIN release, dials, MENU, PLAY,
 *     DELETE, MOVIE are NEVER blocked or delayed (immediate priority abort!).
 *   - Simultaneous chord OR hold-Fn1 + press-Fn2 fires ONE edge-triggered shortcut
 *     to the Konestra mailbox and masks Fn1/Fn2 in a stack copy until both keys lift
 *     (eliminating rolling-release false triggers!).
 */

#define Z5II_SWITCH_REPORT_LEN  52u

/* Verified Z5II SW0 bits */
#define Z5II_SW0_FN1            0x00004000u
#define Z5II_SW0_AF_ON          0x00200000u
#define Z5II_SW0_REL_AUX_MASK   0x3C000000u /* VPOS / 10-pin half & full release */
#define Z5II_SW0_RELEASE_ON     0x40000000u
#define Z5II_SW0_RELEASE_HALF   0x80000000u
#define Z5II_SW0_PRIORITY_MASK  (Z5II_SW0_AF_ON | Z5II_SW0_REL_AUX_MASK | \
                                 Z5II_SW0_RELEASE_ON | Z5II_SW0_RELEASE_HALF)

/* Verified Z5II SW1 cancel bits */
#define Z5II_SW1_PLAY           0x00000002u
#define Z5II_SW1_PIC_CTRL       0x00000800u
#define Z5II_SW1_MOVIE          0x00002000u
#define Z5II_SW1_DELETE         0x00004000u
#define Z5II_SW1_MENU           0x00008000u
#define Z5II_SW1_CANCEL_MASK    (Z5II_SW1_PLAY | Z5II_SW1_PIC_CTRL | \
                                 Z5II_SW1_MOVIE | Z5II_SW1_DELETE | Z5II_SW1_MENU)

/* Verified Z5II SW2 bits */
#define Z5II_SW2_FN3_HW         0x00002000u
#define Z5II_SW2_FN2            0x00004000u
#define Z5II_SW2_DISP           0x00100000u

typedef enum {
    FN3_SM_IDLE             = 0u,
    FN3_SM_SINGLE_FN1       = 1u,
    FN3_SM_SINGLE_FN2       = 2u,
    FN3_SM_CHORD_ACTIVE     = 3u,
    FN3_SM_ROLLING_SUPPRESS = 4u
} Fn3ComboState;

typedef struct {
    _Atomic unsigned pending_action;   /* Consumed by Konestra UI/runtime loop (0=none, 1..4=Fn3ShortcutAction) */
    uint32_t last_action;
    uint32_t trigger_seq;      /* Monotonic count of fired virtual Fn3 triggers */
    uint32_t priority_aborts;  /* Count of chords aborted due to shutter/AF-ON/dial/menu */
    uint32_t rolling_masks;    /* Count of rolling-release frames suppressed */
} Fn3Mailbox;

typedef struct {
    const UnlocksRuntimeGate *gate;
    Fn3ComboState             state;
    bool                      priority_blocked_until_release;
    bool abs_valid;
    uint8_t prev_abs[20];
    Fn3Mailbox                mailbox;
} Fn3ComboCtx;

void fn3_combo_init(Fn3ComboCtx *ctx, const UnlocksRuntimeGate *gate);
void fn3_combo_reset(Fn3ComboCtx *ctx);

/*
 * Filters a 52-byte physical MCU switch report before forwarding to 0x40D2A5D8.
 * Returns:
 *   - `report_in` directly when unmodified (fast path: OFF, card-ejected, single Fn1/Fn2, shutter)
 *   - `report_copy_out` (caller-provided >= 52-byte stack buffer) when Fn1/Fn2 bits are masked
 */
const uint8_t *fn3_combo_filter_report(Fn3ComboCtx *ctx,
                                       const uint8_t *report_in,
                                       uint8_t *report_copy_out);

/* Consumer side: atomically pops pending shortcut action (returns FN3_ACTION_OFF if none) */
uint32_t fn3_combo_consume_action(Fn3ComboCtx *ctx);

#endif /* KONESTRA_V060_FN3_COMBO_H */
