/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
/* Konestra-Z5II v0.6.0 — Single Authoritative Control-Page, U31 Veneer & Pool 0 Layout.
 *
 * Control page (0x401FF000) slot map:
 *   0x000..0x67F : Fenestra card boot ABI v3
 *   0x680..0x798 : v0.5.3 16U baseline slots (UNTOUCHED)
 *   0x7A0..0x7BF : v0.6.0 Community Unlocks / Wave 2 slots
 *   0x7C0..0x7DF : Reserved for offline emulation trace fixture (UNTOUCHED)
 *   0x7E0..0x7FF : v0.6.0 Emulora E1 / E2 slots
 *   0x800..0x9FF : Reserved for offline emulation CJK trace (UNTOUCHED)
 *
 * U31 low layout (0x401F0000..0x401F7FFF):
 *   0x401F0000..0x401F47FF : v0.5.2 FurryKON icons/trace/AF/IPU observer (UNTOUCHED)
 *   0x401F4800..0x401F7FFF : v0.6.0 unified read-only trampolines (all 40 new sites)
 *     0x401F7800           : Fixed symbol tramp_font_u137_stock (bypass for 0x40894608)
 */
#ifndef KONESTRA_V060_LAYOUT_H
#define KONESTRA_V060_LAYOUT_H

#include <stddef.h>
#include <stdint.h>

#define V60_CTRL_PAGE_VA         UINT64_C(0x401FF000)
#define V60_TRAMP_BASE_VA        UINT64_C(0x401F4800)
#define V60_TRAMP_FONT_STOCK_VA  UINT64_C(0x401F7800)
#define V60_TRAMP_LIMIT_VA       UINT64_C(0x401F8000)

/* Disjoint control-page pointer slots (0 overlap with 16U baseline or emulation trace) */
#define V60_CTRL_UNLOCKS_GATE    0x7A0u /* UnlocksRuntimeGate * (F1, F2, F3A, F3B, F4) */
#define V60_CTRL_GRID9_CB        0x7A8u /* V060Grid9Dispatch * (U71x2 + U82x4) */
#define V60_CTRL_FONT_U137       0x7B0u /* font_v060_slot1_router (U137 0x40894608) */
#define V60_CTRL_LONGEXP_U65     0x7B8u /* v060_u65_observer (U65 0x40418668) */
#define V60_CTRL_E1_PC_REC       0x7E0u /* v060_e1_pc_rec_hook (U263 0x4107F158/F364) */
#define V60_CTRL_E1_STILL_2A     0x7E8u /* v060_e1_mipu_hook (U228 0x40E4D89C/F348) */
#define V60_CTRL_E2_POST         0x7F0u /* v060_e2_post_hook (U231 0x40E7BED0/EAE0/0CA0) */
#define V60_CTRL_E2_GATE         0x7F8u /* v060_e2_gate_hook (U245 0x40F5F4B8/D060) */

#define V60_GRID9_MAGIC          0x39445247u /* "GRD9" */

/* Shared ABI dispatch table read by U31 Grid9 trampolines (U71x2 + U82x4) */
typedef struct {
    uint32_t  magic;         /* +0x00: V60_GRID9_MAGIC */
    uint32_t  enabled;       /* +0x04: 0 = instant stock passthrough, 1 = active */
    uintptr_t fn_u71_prop;   /* +0x08: uint32_t (*)(uint32_t prop_id) */
    uintptr_t fn_u82_psum;   /* +0x10: void (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t) */
    uintptr_t fn_u82_vsum;   /* +0x18: void (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t) */
    uintptr_t fn_u82_prev;   /* +0x20: uint32_t (*)(void *menu, void *widget) */
    uintptr_t fn_u82_title;  /* +0x28: uint32_t (*)(void *menu, uint32_t wid) */
} V060Grid9Dispatch;

_Static_assert(V60_CTRL_UNLOCKS_GATE >= 0x7A0u && V60_CTRL_LONGEXP_U65 <= 0x7B8u,
               "v0.6.0 low slots stay inside free [0x7A0..0x7BF]");
_Static_assert(V60_CTRL_E1_PC_REC >= 0x7E0u && V60_CTRL_E2_GATE <= 0x7F8u,
               "v0.6.0 high slots stay inside free [0x7E0..0x7FF]");
_Static_assert(offsetof(V060Grid9Dispatch, magic) == 0x00u, "grid9.magic offset");
_Static_assert(offsetof(V060Grid9Dispatch, enabled) == 0x04u, "grid9.enabled offset");
_Static_assert(offsetof(V060Grid9Dispatch, fn_u71_prop) == 0x08u, "grid9.fn_u71_prop offset");
_Static_assert(offsetof(V060Grid9Dispatch, fn_u82_psum) == 0x10u, "grid9.fn_u82_psum offset");
_Static_assert(offsetof(V060Grid9Dispatch, fn_u82_vsum) == 0x18u, "grid9.fn_u82_vsum offset");
_Static_assert(offsetof(V060Grid9Dispatch, fn_u82_prev) == 0x20u, "grid9.fn_u82_prev offset");
_Static_assert(offsetof(V060Grid9Dispatch, fn_u82_title) == 0x28u, "grid9.fn_u82_title offset");

#endif /* KONESTRA_V060_LAYOUT_H */
