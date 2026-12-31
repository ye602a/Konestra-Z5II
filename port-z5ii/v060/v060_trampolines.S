// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// Konestra-Z5II v0.6.0 — Unified Read-Only U31 Low Trampolines (0x401F4800..0x401F7FFF)
// Consolidates 28 new v0.6.0 hook sites across E1, F1, F2, F3B, F4,
// Grid9 (U71/U82), U47 Font Slot 1, and U65 LongExp non-consuming observer.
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
.equ CTRL_FONT_U47,     0x7B0
.equ CTRL_LONGEXP_U65,   0x7B8
.equ CTRL_E1_PC_REC,     0x7E0
.equ CTRL_E1_STILL_2A,   0x7E8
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
.equ GRD9_FN_U82_TITLE,  0x20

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
    // Cleanup-only callbacks remain pinned across stop until consumer ack.
    and     x10, x16, #4095
    sub     x10, x10, #CTRL_FONT_U47
    cbz     x10, .Lload_slot
    sub     x10, x10, #(CTRL_E1_STILL_2A-CTRL_FONT_U47)
    cbz     x10, .Lload_slot
    sub     x11, x11, #0x18          // gate bit 2 == closed
    ldar    w10, [x11]
    tbnz    w10, #2, 1f
    add     x11, x11, #0x6a4         // 0x6a8 == stop/shutdown
    ldar    w10, [x11]
    cbnz    w10, 1f
.Lload_slot:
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
// E1: four new sites plus the existing U228 F490 call through ux_preview.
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
    mov     x2, x30
    mov     w3, #-1
    mov     w4, wzr
    mov     w5, #0
    mov     x6, x19
    blr     x17
    str     w0, [sp, #40]
    ldp     x0, x1, [sp, #16]
    adr     x30, 1f
    stp     x21, x20, [sp, #-32]!
    b       z5ii_4107f15c
1:
    mov     w3, w0
    ldr     x2, [sp, #8]
    ldr     w4, [sp, #40]
    ldr     x17, [sp, #32]
    ldp     x0, x1, [sp, #16]
    mov     w5, #0
    mov     x6, x19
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
    mov     x2, x30
    mov     w3, #-1
    mov     w4, wzr
    mov     w5, #1
    mov     x6, x19
    blr     x17
    str     w0, [sp, #40]
    ldp     x0, x1, [sp, #16]
    adr     x30, 1f
    stp     x21, x20, [sp, #-32]!
    b       z5ii_4107f368
1:
    mov     w3, w0
    ldr     x2, [sp, #8]
    ldr     w4, [sp, #40]
    ldr     x17, [sp, #32]
    ldp     x0, x1, [sp, #16]
    mov     w5, #1
    mov     x6, x19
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
    mov     w2, w19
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
    mov     w2, w20
    blr     x17
1:
    ldr     x0, [sp, #32]
    ldp     x29, x30, [sp], #48
    ret

// ===========================================================================
// 3. F1 USB-C Playback / Control / Movie-Rec Unlock (7 sites: U128, U98*, U212)
// ===========================================================================

.balign 16
.global tramp_f1_pb_ok
.type tramp_f1_pb_ok, %function
tramp_f1_pb_ok:
    stp     x16, x17, [sp, #-16]!
    mov     x16, #0x59ec
    movk    x16, #0x4040, lsl #16
    eor     x16, x30, x16
    cbnz    x16, 1f
    ldp     x16, x17, [sp], #16
    b       playback_eligibility
1:
    ldp     x16, x17, [sp], #16
    b       z5ii_408028b0
playback_eligibility:
    PROBE_UNLOCKS_GATE_NOFLAGS .Lf1_pb_stock
    ldr     w17, [x16, #GATE_USB_C_UNLOCK]
    cbz     w17, .Lf1_pb_stock
    ldr     x17, [x16, #GATE_FN_USB_PB_OK]
    cbz     x17, .Lf1_pb_stock
    br      x17
.Lf1_pb_stock:
    b       z5ii_408028b0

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
    b       .Lwind_press
.Lwind_fn3:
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
// 8. Wave 2: Native 9-Grid (5 sites: U71*x2 + U82x3, U83 = 0!)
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
// 9. Wave 2: U47 Slot 1 Fallback Font Router (4 BL sites to 0x40894608)
// ===========================================================================

.balign 16
.global tramp_font_u47
.type tramp_font_u47, %function
tramp_font_u47:
    adrp    x16, control_page
    add     x16, x16, #CTRL_FONT_U47
    adr     x15, 0f
    b       v060_probe_noflags
0:
    cbnz    x17, 1f
    b       z5ii_40894608
1:  br      x17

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

// W2. The F4 veneer already validated the report gate. Sample SW0 bit 30
// before checking the optional Fn3 action. No writes to the MCU report.
.balign 16
.Lwind_press:
    add     x15, x16, #0x68
    ldar    x17, [x15]
    cbz     x17, 1f
    cbz     x0, 1f
    ldr     w10, [x0]
    ubfx    w10, w10, #30, #1
    ldr     w11, [x17, #64]
    str     w10, [x17, #64]
    cbz     w10, 1f
    cbnz    w11, 1f
    isb
    mrs     x9, cntpct_el0
    mov     x10, #24
    udiv    x9, x9, x10
    stlr    x9, [x17]
1:  ldr     w17, [x16, #GATE_FN3_ACTION]
    b       .Lwind_fn3

// No SD-code calls, VFS, waits or retries on shutter/interrupt paths.
// Preserve all registers (including original LR and NZCV) after replay.
// Each source publishes its latest microsecond sample independently.
.macro WIND_SITE name, offset, insn
.global tramp_wind_\name
tramp_wind_\name:
    .inst   \insn
    stp     x12, x30, [sp, #-64]!
    mov     x12, #\offset
    bl      .Lwind_mark
    ldp     x12, x30, [sp], #64
    b       wind_resume_\name
.endm
WIND_SITE start,   8, 0xd289e608
WIND_SITE end,    16, 0xd289e608
WIND_SITE a,      24, 0xb9400288
WIND_SITE b,      32, 0xb9400288
WIND_SITE timer,  40, 0xd289e608
WIND_SITE count,  48, 0xf9000168
WIND_SITE result, 56, 0xb9000109

.Lwind_mark:
    stp     x9, x10, [sp, #16]
    stp     x11, x15, [sp, #32]
    stp     x16, x17, [sp, #48]
    PROBE_UNLOCKS_GATE_NOFLAGS .Lwind_exit
    add     x16, x16, #0x68
    ldar    x16, [x16]
    cbz     x16, .Lwind_exit
    isb
    mrs     x11, cntpct_el0
    mov     x10, #24
    udiv    x11, x11, x10
    sub     x10, x12, #56
    cbnz    x10, .Lwind_store
    // 344c0 is a shared epilogue. Only the BL at 40f2f12c
    // has the op9 caller error word at original SP+0x50+8.
    ldr     x9, [sp, #8]
    mov     x10, #0xf130
    movk    x10, #0x40f2, lsl #16
    eor     x9, x9, x10
    cbnz    x9, .Lwind_exit
    str     xzr, [x16, #56]
    dmb     ishst
    ldr     w9, [sp, #16]
    ldr     w10, [sp, #152]
    orr     w9, w9, w10
    str     w9, [x16, #68]
    mov     x15, #0x03d1
    movk    x15, #0xa, lsl #16
    lsl     x15, x15, #16
    add     x15, x15, #5, lsl #12
    ldr     w9, [x15, #0x538]
    str     w9, [x16, #72]
    sub     x15, x15, #1, lsl #12
    ldr     w9, [x15, #0xf30]
    str     w9, [x16, #76]
    mov     x15, #0x03eb
    movk    x15, #0xa, lsl #16
    lsl     x15, x15, #16
    add     x15, x15, #4, lsl #12
    ldr     w9, [x15, #0xe7c]
    ldr     w10, [x15, #0xb64]
    stp     w9, w10, [x16, #80]
    sub     x15, x15, #8, lsl #12
    ldr     w9, [x15, #0xf60]
    sub     x15, x15, #4, lsl #12
    ldr     w10, [x15, #0xe70]
    stp     w9, w10, [x16, #88]
    // Read-only snapshots at the actual op9 exit, not when opening Diagnostics.
.macro WIND_SAMPLE top, low, off, op=ldr
    mov     x15, #\low
    movk    x15, #\top, lsl #16
    movk    x15, #0xa, lsl #32
    \op     w9, [x15]
    str     w9, [x16, #\off]
.endm
    WIND_SAMPLE 0x3a5, 0x8774, 96
    WIND_SAMPLE 0x3a5, 0x9328, 100
    WIND_SAMPLE 0x3d2, 0x00d8, 104
    WIND_SAMPLE 0x2e6, 0x8938, 108
    WIND_SAMPLE 0x351, 0xe8e4, 112, ldrb
    WIND_SAMPLE 0x3d1, 0xb184, 116
    WIND_SAMPLE 0x3eb, 0x4b20, 120
    WIND_SAMPLE 0x408, 0xf4d0, 124, ldrb
.Lwind_store:
    add     x16, x16, x12
    stlr    x11, [x16]
.Lwind_exit:
    ldp     x16, x17, [sp, #48]
    ldp     x11, x15, [sp, #32]
    ldp     x9, x10, [sp, #16]
    ret
