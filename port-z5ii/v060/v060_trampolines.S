// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// Konestra-Z5II v0.6.0 — Unified Read-Only U31 Low Trampolines (0x401F4800..0x401F7FFF)
// Consolidates ALL 40 new v0.6.0 hook sites across E1, E2, F1, F2, F3A, F3B, F4,
// Grid9 (U71/U82), U137 Font Slot 1, and U65 LongExp non-consuming observer.
//
// Hard invariants:
//   - Zero RW data (.data/.bss == 0), zero relocations, zero FP/SIMD, zero dc ivac.
//   - Shared flag-preserving hardware probe (DAIF mask + at s1e1r + PAR_EL1 DDR
//     aperture == 40 + ABI == 3 + gate bit 2 == 0 + stop 0x6a8 == 0 + ldar).
//   - All mid-function B hooks preserve x0..x30, sp, and NZCV flags cleanly on both
//     active and stock fallback paths.
//   - Disarming control page slots [0x7A0..0x7B8, 0x7E0..0x7F8] or card eject
//     immediately restores 100% bit-exact stock execution with zero DDR reads.

.section .v060, "ax"
.balign 64

.equ CTRL_UNLOCKS_GATE,  0x7A0
.equ CTRL_GRID9_CB,      0x7A8
.equ CTRL_FONT_U137,     0x7B0
.equ CTRL_LONGEXP_U65,   0x7B8
.equ CTRL_E1_PC_REC,     0x7E0
.equ CTRL_E1_STILL_2A,   0x7E8
.equ CTRL_E2_POST,       0x7F0
.equ CTRL_E2_GATE,       0x7F8

.equ GATE_MAGIC_LO,      0x3630
.equ GATE_MAGIC_HI,      0x5630
.equ GATE_MAGIC,         0x00
.equ GATE_CARD_MOUNTED,  0x04
.equ GATE_SAFE_BYPASS,   0x08
.equ GATE_QUIESCED,      0x0C
.equ GATE_USB_C_UNLOCK,  0x10
.equ GATE_FOCUS_COLOR,   0x14
.equ GATE_DISABLE_DX,    0x1C
.equ GATE_HL_EXTRA,      0x20
.equ GATE_FN3_ACTION,    0x24
.equ GATE_FN_USB_PB_OK,  0x30
.equ GATE_FN_USB_SUBV,   0x38
.equ GATE_FN_USB_MOVIE,  0x40
.equ GATE_FN_F2_DRAW,    0x48
.equ GATE_FN_HL_PROG,    0x50
.equ GATE_FN_HL_DIRECT,  0x58
.equ GATE_FN_FN3_FILTER, 0x60

.equ GRD9_MAGIC_LO,      0x5247
.equ GRD9_MAGIC_HI,      0x3944
.equ GRD9_MAGIC,         0x00
.equ GRD9_ENABLED,       0x04
.equ GRD9_FN_U71_PROP,   0x08
.equ GRD9_FN_U82_PSUM,   0x10
.equ GRD9_FN_U82_VSUM,   0x18
.equ GRD9_FN_U82_PREV,   0x20
.equ GRD9_FN_U82_TITLE,  0x28

// ---------------------------------------------------------------------------
// Shared hardware-safe, flag-preserving control-page slot probe.
// In:  x16 = slot VA (0x401FF7A0..0x401FF7F8), x15 = return PC.
// Out: x17 = slot pointer or 0 (disarmed / early boot / aborted / stopped).
// Clobbers ONLY x9, x10, x11, x17; NEVER modifies NZCV!
// ---------------------------------------------------------------------------
.global v060_probe_noflags
.type v060_probe_noflags, %function
v060_probe_noflags:
    mrs     x9, daif
    msr     daifset, #15
    mrs     x10, par_el1
    at      s1e1r, x16
    isb
    mrs     x17, par_el1
    msr     par_el1, x10
    isb
    tbnz    x17, #0, 1f
    ubfx    x17, x17, #30, #18
    sub     x17, x17, #40
    cbnz    x17, 1f
    and     x11, x16, #~4095
    add     x11, x11, #0x1c          // ABI == 3
    ldar    w10, [x11]
    sub     w10, w10, #3
    cbnz    w10, 1f
    sub     x11, x11, #0x18          // gate bit 2 == closed
    ldar    w10, [x11]
    tbnz    w10, #2, 1f
    add     x11, x11, #0x6a4         // 0x6a8 == stop/shutdown
    ldar    w10, [x11]
    cbnz    w10, 1f
    ldar    x17, [x16]
    b       2f
1:
    mov     x17, xzr
2:
    msr     daif, x9
    isb
    br      x15

// Helper: probe UnlocksRuntimeGate* into x16, verify live flags, jump to fail if inactive.
// Uses x9, x10, x11, x15, x16, x17; NEVER modifies NZCV!
.macro PROBE_UNLOCKS_GATE_NOFLAGS fail_lbl
    adrp    x16, control_page
    add     x16, x16, #CTRL_UNLOCKS_GATE
    adr     x15, 99f
    b       v060_probe_noflags
99:
    cbz     x17, \fail_lbl
    mov     x16, x17
    ldr     w17, [x16, #GATE_MAGIC]
    movz    w15, #GATE_MAGIC_LO
    movk    w15, #GATE_MAGIC_HI, lsl #16
    eor     w17, w17, w15
    cbnz    w17, \fail_lbl
    ldr     w17, [x16, #GATE_CARD_MOUNTED]
    cbz     w17, \fail_lbl
    ldr     w15, [x16, #GATE_SAFE_BYPASS]
    ldr     w17, [x16, #GATE_QUIESCED]
    orr     w17, w17, w15
    cbnz    w17, \fail_lbl
.endm

// Helper: probe V060Grid9Dispatch* into x16, verify magic + enabled != 0.
.macro PROBE_GRID9_NOFLAGS fail_lbl
    adrp    x16, control_page
    add     x16, x16, #CTRL_GRID9_CB
    adr     x15, 98f
    b       v060_probe_noflags
98:
    cbz     x17, \fail_lbl
    mov     x16, x17
    ldr     w17, [x16, #GRD9_MAGIC]
    movz    w15, #GRD9_MAGIC_LO
    movk    w15, #GRD9_MAGIC_HI, lsl #16
    eor     w17, w17, w15
    cbnz    w17, \fail_lbl
    ldr     w17, [x16, #GRD9_ENABLED]
    cbz     w17, \fail_lbl
.endm

// ===========================================================================
// 1. E1 Dedicated Picture Control (4 sites: U263x2 + U228x2)
// ===========================================================================

// U263 0x4107F158 (get_still_pc_rec): displaced `stp x21, x20, [sp, #-32]!`
.balign 16
.global tramp_e1_still_pc
.type tramp_e1_still_pc, %function
tramp_e1_still_pc:
    adrp    x16, control_page
    add     x16, x16, #CTRL_E1_PC_REC
    adr     x15, 0f
    b       v060_probe_noflags
0:
    cbz     x17, 2f
    stp     x29, x30, [sp, #-48]!
    stp     x0, x1, [sp, #16]
    str     x17, [sp, #32]
    adr     x30, 1f
    stp     x21, x20, [sp, #-32]!
    b       z5ii_4107f15c
1:
    mov     w3, w0
    mov     w2, wzr
    ldr     x17, [sp, #32]
    ldp     x0, x1, [sp, #16]
    blr     x17
    ldp     x29, x30, [sp], #48
    ret
2:
    stp     x21, x20, [sp, #-32]!
    b       z5ii_4107f15c

// U263 0x4107F364 (get_video_pc_rec): displaced `stp x21, x20, [sp, #-32]!`
.balign 16
.global tramp_e1_video_pc
.type tramp_e1_video_pc, %function
tramp_e1_video_pc:
    adrp    x16, control_page
    add     x16, x16, #CTRL_E1_PC_REC
    adr     x15, 0f
    b       v060_probe_noflags
0:
    cbz     x17, 2f
    stp     x29, x30, [sp, #-48]!
    stp     x0, x1, [sp, #16]
    str     x17, [sp, #32]
    adr     x30, 1f
    stp     x21, x20, [sp, #-32]!
    b       z5ii_4107f368
1:
    mov     w3, w0
    mov     w2, #1
    ldr     x17, [sp, #32]
    ldp     x0, x1, [sp, #16]
    blr     x17
    ldp     x29, x30, [sp], #48
    ret
2:
    stp     x21, x20, [sp, #-32]!
    b       z5ii_4107f368

// U228 0x40E4D89C (Still MIPU pack): replaces `bl 0x40E4DDF0`
.balign 16
.global tramp_e1_still_mipu
.type tramp_e1_still_mipu, %function
tramp_e1_still_mipu:
    stp     x29, x30, [sp, #-48]!
    stp     x0, x1, [sp, #16]
    bl      z5ii_40e4ddf0
    str     x0, [sp, #32]
    adrp    x16, control_page
    add     x16, x16, #CTRL_E1_STILL_2A
    adr     x15, 0f
    b       v060_probe_noflags
0:
    cbz     x17, 1f
    ldp     x0, x1, [sp, #16]
    mov     w2, #1
    blr     x17
1:
    ldr     x0, [sp, #32]
    ldp     x29, x30, [sp], #48
    ret

// U228 0x40E4F348 (Init MIPU pack): replaces `bl 0x40E4DDF0`
.balign 16
.global tramp_e1_init_mipu
.type tramp_e1_init_mipu, %function
tramp_e1_init_mipu:
    stp     x29, x30, [sp, #-48]!
    stp     x0, x1, [sp, #16]
    bl      z5ii_40e4ddf0
    str     x0, [sp, #32]
    adrp    x16, control_page
    add     x16, x16, #CTRL_E1_STILL_2A
    adr     x15, 0f
    b       v060_probe_noflags
0:
    cbz     x17, 1f
    ldp     x0, x1, [sp, #16]
    mov     w2, #2
    blr     x17
1:
    ldr     x0, [sp, #32]
    ldp     x29, x30, [sp], #48
    ret

// ===========================================================================
// 2. E2 Single-Shot Still Post-Processing (5 sites: U231x3 + U245x2)
// ===========================================================================

// U231 0x40E7BED0: replaces `bl 0x40E4D320`
.balign 16
.global tramp_e2_u231_jpg
.type tramp_e2_u231_jpg, %function
tramp_e2_u231_jpg:
    adrp    x16, control_page
    add     x16, x16, #CTRL_E2_POST
    adr     x15, 0f
    b       v060_probe_noflags
0:
    cbz     x17, 1f
    stp     x29, x30, [sp, #-80]!
    stp     x0, x1, [sp, #16]
    stp     x2, x3, [sp, #32]
    stp     x4, x5, [sp, #48]
    stp     x6, x7, [sp, #64]
    mov     x2, x19
    mov     w3, wzr
    blr     x17
    ldp     x6, x7, [sp, #64]
    ldp     x4, x5, [sp, #48]
    ldp     x2, x3, [sp, #32]
    ldp     x0, x1, [sp, #16]
    ldp     x29, x30, [sp], #80
1:
    b       z5ii_40e4d320

// U231 0x40E7EAE0: replaces `bl 0x406D49C4`
.balign 16
.global tramp_e2_u231_hdr
.type tramp_e2_u231_hdr, %function
tramp_e2_u231_hdr:
    adrp    x16, control_page
    add     x16, x16, #CTRL_E2_POST
    adr     x15, 0f
    b       v060_probe_noflags
0:
    cbz     x17, 1f
    stp     x29, x30, [sp, #-80]!
    stp     x0, x1, [sp, #16]
    stp     x2, x3, [sp, #32]
    stp     x4, x5, [sp, #48]
    stp     x6, x7, [sp, #64]
    mov     w3, #1
    blr     x17
    ldp     x6, x7, [sp, #64]
    ldp     x4, x5, [sp, #48]
    ldp     x2, x3, [sp, #32]
    ldp     x0, x1, [sp, #16]
    ldp     x29, x30, [sp], #80
1:
    b       z5ii_406d49c4

// U231 0x40E70CA0: replaces `bl 0x406D49C8`
.balign 16
.global tramp_e2_u231_wr
.type tramp_e2_u231_wr, %function
tramp_e2_u231_wr:
    adrp    x16, control_page
    add     x16, x16, #CTRL_E2_POST
    adr     x15, 0f
    b       v060_probe_noflags
0:
    cbz     x17, 1f
    stp     x29, x30, [sp, #-80]!
    stp     x0, x1, [sp, #16]
    stp     x2, x3, [sp, #32]
    stp     x4, x5, [sp, #48]
    stp     x6, x7, [sp, #64]
    mov     w3, #2
    blr     x17
    ldp     x6, x7, [sp, #64]
    ldp     x4, x5, [sp, #48]
    ldp     x2, x3, [sp, #32]
    ldp     x0, x1, [sp, #16]
    ldp     x29, x30, [sp], #80
1:
    b       z5ii_406d49c8

// U245 0x40F5F4B8: replaces `bl 0x40E976A4`
.balign 16
.global tramp_e2_u245_cap
.type tramp_e2_u245_cap, %function
tramp_e2_u245_cap:
    adrp    x16, control_page
    add     x16, x16, #CTRL_E2_GATE
    adr     x15, 0f
    b       v060_probe_noflags
0:
    cbz     x17, 1f
    stp     x29, x30, [sp, #-80]!
    stp     x0, x1, [sp, #16]
    stp     x2, x3, [sp, #32]
    stp     x4, x5, [sp, #48]
    stp     x6, x7, [sp, #64]
    mov     w2, wzr
    blr     x17
    ldp     x6, x7, [sp, #64]
    ldp     x4, x5, [sp, #48]
    ldp     x2, x3, [sp, #32]
    ldp     x0, x1, [sp, #16]
    ldp     x29, x30, [sp], #80
1:
    b       z5ii_40e976a4

// U245 0x40F5D060: mid-function B, displaced `str wzr, [x29, #8]`, preserves all regs & NZCV!
.balign 16
.global tramp_e2_u245_clr
.type tramp_e2_u245_clr, %function
tramp_e2_u245_clr:
    stp     x9, x10, [sp, #-48]!
    stp     x11, x15, [sp, #16]
    stp     x16, x17, [sp, #32]
    adrp    x16, control_page
    add     x16, x16, #CTRL_E2_GATE
    adr     x15, 0f
    b       v060_probe_noflags
0:
    cbz     x17, 1f
    stp     x0, x1, [sp, #-112]!
    stp     x2, x3, [sp, #16]
    stp     x4, x5, [sp, #32]
    stp     x6, x7, [sp, #48]
    stp     x8, x12, [sp, #64]
    stp     x13, x14, [sp, #80]
    mrs     x12, nzcv
    stp     x12, x30, [sp, #96]
    ldr     w0, [x29, #8]
    mov     x1, x29
    mov     w2, #1
    blr     x17
    ldp     x12, x30, [sp, #96]
    msr     nzcv, x12
    ldp     x13, x14, [sp, #80]
    ldp     x8, x12, [sp, #64]
    ldp     x6, x7, [sp, #48]
    ldp     x4, x5, [sp, #32]
    ldp     x2, x3, [sp, #16]
    ldp     x0, x1, [sp], #112
1:
    ldp     x16, x17, [sp, #32]
    ldp     x11, x15, [sp, #16]
    ldp     x9, x10, [sp], #48
    str     wzr, [x29, #8]
    b       z5ii_40f5d064

// ===========================================================================
// 3. F1 USB-C Playback / Control / Movie-Rec Unlock (7 sites: U64, U98*, U212)
// ===========================================================================

.balign 16
.global tramp_f1_pb_ok
.type tramp_f1_pb_ok, %function
tramp_f1_pb_ok:
    PROBE_UNLOCKS_GATE_NOFLAGS .Lf1_pb_stock
    ldr     w17, [x16, #GATE_USB_C_UNLOCK]
    cbz     w17, .Lf1_pb_stock
    ldr     x17, [x16, #GATE_FN_USB_PB_OK]
    cbz     x17, .Lf1_pb_stock
    br      x17
.Lf1_pb_stock:
    b       z5ii_4073a6e4

.balign 16
.global tramp_f1_subview
.type tramp_f1_subview, %function
tramp_f1_subview:
    PROBE_UNLOCKS_GATE_NOFLAGS .Lf1_sub_stock
    ldr     w17, [x16, #GATE_USB_C_UNLOCK]
    cbz     w17, .Lf1_sub_stock
    ldr     x17, [x16, #GATE_FN_USB_SUBV]
    cbz     x17, .Lf1_sub_stock
    br      x17
.Lf1_sub_stock:
    b       z5ii_404052d0

.balign 16
.global tramp_f1_movie_rec
.type tramp_f1_movie_rec, %function
tramp_f1_movie_rec:
    PROBE_UNLOCKS_GATE_NOFLAGS .Lf1_mov_stock
    ldr     w17, [x16, #GATE_USB_C_UNLOCK]
    cbz     w17, .Lf1_mov_stock
    ldr     x17, [x16, #GATE_FN_USB_MOVIE]
    cbz     x17, .Lf1_mov_stock
    br      x17
.Lf1_mov_stock:
    b       z5ii_40d555ac

// ===========================================================================
// 4. F2 High-Contrast Idle Focus Box Color (3 sites, ALL U56)
// ===========================================================================

// U56 0x4038D308: displaced `stp w10, w11, [x19, #12]`, preserves NZCV & x9/x10/x11!
.balign 16
.global tramp_f2_af_state_color
.type tramp_f2_af_state_color, %function
tramp_f2_af_state_color:
    stp     x9, x10, [sp, #-48]!
    stp     x11, x15, [sp, #16]
    stp     x16, x17, [sp, #32]
    PROBE_UNLOCKS_GATE_NOFLAGS .Lf2_state_stock
    ldr     w17, [x16, #GATE_FOCUS_COLOR]
    cbz     w17, .Lf2_state_stock
    // Restore original w9, w10, w11 before inspecting AF state & logical color
    ldp     x9, x10, [sp]
    ldr     x11, [sp, #16]
    eor     w17, w10, #1
    cbnz    w17, .Lf2_state_done_restored
    lsr     w17, w9, #5
    cbnz    w17, .Lf2_state_done_restored
    movz    w15, #0x0821
    movk    w15, #0x000A, lsl #16
    lsr     w17, w15, w9
    tbz     w17, #0, .Lf2_state_done_restored
    mov     w10, #5
.Lf2_state_done_restored:
    ldr     x15, [sp, #24]
    ldp     x16, x17, [sp, #32]
    add     sp, sp, #48
    stp     w10, w11, [x19, #12]
    b       z5ii_4038d30c
.Lf2_state_stock:
    ldp     x16, x17, [sp, #32]
    ldp     x11, x15, [sp, #16]
    ldp     x9, x10, [sp], #48
    stp     w10, w11, [x19, #12]
    b       z5ii_4038d30c

// U56 0x40389330 & 0x403895A0: replaces `bl 0x403FDFA8`
.balign 16
.global tramp_f2_draw_bar
.type tramp_f2_draw_bar, %function
tramp_f2_draw_bar:
    PROBE_UNLOCKS_GATE_NOFLAGS .Lf2_draw_stock
    ldr     x17, [x16, #GATE_FN_F2_DRAW]
    cbz     x17, .Lf2_draw_stock
    br      x17
.Lf2_draw_stock:
    b       z5ii_403fdfa8

// ===========================================================================
// 5. F3A Disable Auto DX Crop (9 sites: U58, U95, U105, U131x2, U133, U234x3)
// All 9 preserve x0..x30, sp, and NZCV flags!
// ===========================================================================

.macro CHECK_DX_FX_ACTIVE stock_lbl
    stp     x9, x10, [sp, #-48]!
    stp     x11, x15, [sp, #16]
    stp     x16, x17, [sp, #32]
    PROBE_UNLOCKS_GATE_NOFLAGS \stock_lbl
    ldr     w17, [x16, #GATE_DISABLE_DX]
    cbz     w17, \stock_lbl
    ldp     x16, x17, [sp, #32]
    ldp     x11, x15, [sp, #16]
    ldp     x9, x10, [sp], #48
.endm

.macro RESTORE_DX_STOCK
    ldp     x16, x17, [sp, #32]
    ldp     x11, x15, [sp, #16]
    ldp     x9, x10, [sp], #48
.endm

.balign 16
.global tramp_f3a_dx_helper
tramp_f3a_dx_helper:
    CHECK_DX_FX_ACTIVE .Lf3a_1_stock
    b       z5ii_40ea8ac4
.Lf3a_1_stock:
    RESTORE_DX_STOCK
    cbz     w6, .Lf3a_1_fall
    b       z5ii_40ea8ac4
.Lf3a_1_fall:
    b       z5ii_40ea8ab8

.balign 16
.global tramp_f3a_dx_movie_frame
tramp_f3a_dx_movie_frame:
    CHECK_DX_FX_ACTIVE .Lf3a_2_stock
    mov     w8, wzr
    b       z5ii_40ea8c80
.Lf3a_2_stock:
    RESTORE_DX_STOCK
    and     w8, w9, w8
    b       z5ii_40ea8c80

.balign 16
.global tramp_f3a_dx_photo_area
tramp_f3a_dx_photo_area:
    CHECK_DX_FX_ACTIVE .Lf3a_3_stock
    b       z5ii_40ea8e88
.Lf3a_3_stock:
    RESTORE_DX_STOCK
    cbz     w12, .Lf3a_3_fall
    b       z5ii_40ea8e88
.Lf3a_3_fall:
    b       z5ii_40ea8e80

.balign 16
.global tramp_f3a_dx_menu_pred
tramp_f3a_dx_menu_pred:
    CHECK_DX_FX_ACTIVE .Lf3a_4_stock
    mov     w0, wzr
    ret
.Lf3a_4_stock:
    RESTORE_DX_STOCK
    stp     x19, x30, [sp, #-16]!
    b       z5ii_403adea0

.balign 16
.global tramp_f3a_dx_route_1
tramp_f3a_dx_route_1:
    CHECK_DX_FX_ACTIVE .Lf3a_5_stock
    b       z5ii_405f4460
.Lf3a_5_stock:
    RESTORE_DX_STOCK
    cbz     w0, .Lf3a_5_fall
    b       z5ii_405f4460
.Lf3a_5_fall:
    b       z5ii_405f4430

.balign 16
.global tramp_f3a_dx_route_2
tramp_f3a_dx_route_2:
    CHECK_DX_FX_ACTIVE .Lf3a_6_stock
    mov     w8, wzr
    b       z5ii_4069088c
.Lf3a_6_stock:
    RESTORE_DX_STOCK
    cset    w8, eq
    b       z5ii_4069088c

.balign 16
.global tramp_f3a_dx_ptp_a
tramp_f3a_dx_ptp_a:
    CHECK_DX_FX_ACTIVE .Lf3a_7_stock
    b       z5ii_4083e7ac
.Lf3a_7_stock:
    RESTORE_DX_STOCK
    cbnz    w0, .Lf3a_7_fall
    b       z5ii_4083e7bc
.Lf3a_7_fall:
    b       z5ii_4083e7ac

.balign 16
.global tramp_f3a_dx_ptp_b
tramp_f3a_dx_ptp_b:
    CHECK_DX_FX_ACTIVE .Lf3a_8_stock
    b       z5ii_4083eb50
.Lf3a_8_stock:
    RESTORE_DX_STOCK
    cbnz    w0, .Lf3a_8_fall
    b       z5ii_4083eb8c
.Lf3a_8_fall:
    b       z5ii_4083eb50

.balign 16
.global tramp_f3a_dx_ptp_c
tramp_f3a_dx_ptp_c:
    CHECK_DX_FX_ACTIVE .Lf3a_9_stock
    b       z5ii_4085ddf0
.Lf3a_9_stock:
    RESTORE_DX_STOCK
    cmp     w0, #1
    b       z5ii_4085dd9c

// ===========================================================================
// 6. F3B Highlight-Weighted Metering +-2.0 EV (3 sites: U215*x2, U216)
// ===========================================================================

.balign 16
.global tramp_f3b_hl_prog
tramp_f3b_hl_prog:
    PROBE_UNLOCKS_GATE_NOFLAGS .Lf3b_prog_stock
    ldr     w17, [x16, #GATE_HL_EXTRA]
    cbz     w17, .Lf3b_prog_stock
    ldr     x17, [x16, #GATE_FN_HL_PROG]
    cbz     x17, .Lf3b_prog_stock
    ldr     x15, [x23]
    ldr     w2, [x15, #7160]
    br      x17
.Lf3b_prog_stock:
    b       z5ii_40c7897c

.balign 16
.global tramp_f3b_hl_direct
tramp_f3b_hl_direct:
    PROBE_UNLOCKS_GATE_NOFLAGS .Lf3b_dir_stock
    ldr     w17, [x16, #GATE_HL_EXTRA]
    cbz     w17, .Lf3b_dir_stock
    ldr     x17, [x16, #GATE_FN_HL_DIRECT]
    cbz     x17, .Lf3b_dir_stock
    br      x17
.Lf3b_dir_stock:
    b       z5ii_40c7897c

// ===========================================================================
// 7. F4 Fn1+Fn2 Virtual Fn3 Combo (1 site: U210 0x40D2AB8C)
// ===========================================================================

.balign 16
.global tramp_f4_fn3_report
tramp_f4_fn3_report:
    PROBE_UNLOCKS_GATE_NOFLAGS .Lf4_stock
    ldr     w17, [x16, #GATE_FN3_ACTION]
    cbz     w17, .Lf4_stock
    ldr     x17, [x16, #GATE_FN_FN3_FILTER]
    cbz     x17, .Lf4_stock
    sub     sp, sp, #80
    str     x30, [sp, #64]
    mov     x1, sp
    blr     x17
    bl      z5ii_40d2a5d8
    ldr     x30, [sp, #64]
    add     sp, sp, #80
    ret
.Lf4_stock:
    b       z5ii_40d2a5d8

// ===========================================================================
// 8. Wave 2: Native 9-Grid (6 sites: U71*x2 + U82x4, U83 = 0!)
// ===========================================================================

// U71 0x4047B0D4 & 0x4047B5A0: replaces `bl 0x403F8D44(prop_id)`
.balign 16
.global tramp_g9_u71_prop
tramp_g9_u71_prop:
    PROBE_GRID9_NOFLAGS .Lg9_u71_stock
    ldr     x17, [x16, #GRD9_FN_U71_PROP]
    cbz     x17, .Lg9_u71_stock
    br      x17
.Lg9_u71_stock:
    b       z5ii_403f8d44

// U82 0x40526EEC (d16 photo parent summary): replaces `bl 0x40392D14`
.balign 16
.global tramp_g9_u82_photo_sum
tramp_g9_u82_photo_sum:
    PROBE_GRID9_NOFLAGS .Lg9_sum_stock
    ldr     x17, [x16, #GRD9_FN_U82_PSUM]
    cbz     x17, .Lg9_sum_stock
    br      x17
.Lg9_sum_stock:
    b       z5ii_40392d14

// U82 0x40529954 (g17 video parent summary): replaces `bl 0x40392D14`
.balign 16
.global tramp_g9_u82_video_sum
tramp_g9_u82_video_sum:
    PROBE_GRID9_NOFLAGS .Lg9_sum_stock
    ldr     x17, [x16, #GRD9_FN_U82_VSUM]
    cbz     x17, .Lg9_sum_stock
    br      x17

// U82 0x4052D690 (shared preview lookup): displaced `str x20, [sp, #-0x20]!`
.balign 16
.global tramp_g9_u82_preview
tramp_g9_u82_preview:
    PROBE_GRID9_NOFLAGS .Lg9_prev_stock
    ldr     x17, [x16, #GRD9_FN_U82_PREV]
    cbz     x17, .Lg9_prev_stock
    stp     x29, x30, [sp, #-48]!
    stp     x0, x1, [sp, #16]
    stp     x2, x3, [sp, #32]
    blr     x17
    cbnz    w0, .Lg9_prev_handled
    ldp     x2, x3, [sp, #32]
    ldp     x0, x1, [sp, #16]
    ldp     x29, x30, [sp], #48
.Lg9_prev_stock:
    str     x20, [sp, #-0x20]!
    b       z5ii_4052d694
.Lg9_prev_handled:
    ldp     x29, x30, [sp], #48
    ret

// U82 0x4052D708 (shared title lookup): displaced `stp x21, x20, [sp, #-0x20]!`
.balign 16
.global tramp_g9_u82_title
tramp_g9_u82_title:
    PROBE_GRID9_NOFLAGS .Lg9_title_stock
    ldr     x17, [x16, #GRD9_FN_U82_TITLE]
    cbz     x17, .Lg9_title_stock
    stp     x29, x30, [sp, #-48]!
    stp     x0, x1, [sp, #16]
    stp     x2, x3, [sp, #32]
    blr     x17
    cbnz    w0, .Lg9_title_handled
    ldp     x2, x3, [sp, #32]
    ldp     x0, x1, [sp, #16]
    ldp     x29, x30, [sp], #48
.Lg9_title_stock:
    stp     x21, x20, [sp, #-0x20]!
    b       z5ii_4052d70c
.Lg9_title_handled:
    ldp     x29, x30, [sp], #48
    ret

// ===========================================================================
// 9. Wave 2: U137 Slot 1 Fallback Font Router (1 site: U137 0x40894608)
// ===========================================================================

.balign 16
.global tramp_font_u137
.type tramp_font_u137, %function
tramp_font_u137:
    adrp    x16, control_page
    add     x16, x16, #CTRL_FONT_U137
    adr     x15, 0f
    b       v060_probe_noflags
0:
    cbz     x17, tramp_font_u137_stock
    br      x17

// ===========================================================================
// 10. Wave 2: U65 Non-Consuming LongExp Event Observer (1 site: U65 0x40418668)
// Displaced instruction: `ldr x22, [sp, #0x18]`
// Preserves x0..x30, sp, and NZCV flags!
// ===========================================================================

.balign 16
.global tramp_longexp_u65
.type tramp_longexp_u65, %function
tramp_longexp_u65:
    stp     x9, x10, [sp, #-48]!
    stp     x11, x15, [sp, #16]
    stp     x16, x17, [sp, #32]
    adrp    x16, control_page
    add     x16, x16, #CTRL_LONGEXP_U65
    adr     x15, 0f
    b       v060_probe_noflags
0:
    cbz     x17, 1f
    stp     x0, x1, [sp, #-112]!
    stp     x2, x3, [sp, #16]
    stp     x4, x5, [sp, #32]
    stp     x6, x7, [sp, #48]
    stp     x8, x12, [sp, #64]
    stp     x13, x14, [sp, #80]
    mrs     x12, nzcv
    stp     x12, x30, [sp, #96]
    // Original sp was sp + 112 + 48 = sp + 160; load msg_ptr from [orig_sp, #0x18]
    ldr     x0, [sp, #184]
    blr     x17
    ldp     x12, x30, [sp, #96]
    msr     nzcv, x12
    ldp     x13, x14, [sp, #80]
    ldp     x8, x12, [sp, #64]
    ldp     x6, x7, [sp, #48]
    ldp     x4, x5, [sp, #32]
    ldp     x2, x3, [sp, #16]
    ldp     x0, x1, [sp], #112
1:
    ldp     x16, x17, [sp, #32]
    ldp     x11, x15, [sp, #16]
    ldp     x9, x10, [sp], #48
    ldr     x22, [sp, #0x18]
    b       z5ii_4041866c

// Fixed bypass symbol at exact VA 0x401F7800 (.v060 + 0x3000) for font_v060_prepare
.org 0x3000
.global tramp_font_u137_stock
.type tramp_font_u137_stock, %function
tramp_font_u137_stock:
    mov     x8, x0
    b       z5ii_4089460c
