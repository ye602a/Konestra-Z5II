// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
.section .text.vectors,"ax"
.global m4_start
m4_start:
    b m4_tick
    b fk_build_fkb3_snapshot
    b m4_preflight
    b m4_handoff

// U31 maps once, NOR -> invalid -> permanent DDR. Only the final state
// admits a load. A successful translation to NOR alone is not sufficient.
.text
.global m4_lookup
m4_lookup:
    mov x17, x30
    bl m4_checked
    mov x0, x15
    ret x17
.global m4_checked
m4_checked:
    mov x15, #0
    ldr x9, =0x401ff750
    mrs x10, daif
    msr daifset, #15
    mrs x11, par_el1
    at s1e1r, x9
    isb
    mrs x12, par_el1
    msr par_el1, x11
    isb
    msr daif, x10
    isb
    tbnz x12, #0, 1f
    ubfx x12, x12, #30, #18
    cmp x12, #40
    b.ne 1f
    ldar x10, [x9]
    tst x10, #63
    b.ne 1f
    ldr x11, =0xa1702b000
    cmp x10, x11
    b.lo 1f
    ldr x11, =0xa17b2a000
    cmp x10, x11
    b.hs 1f
    add x12, x10, #0x800
    add x12, x12, #2, lsl #12
    cmp x12, x11
    b.hi 1f
    ldr x11, [x10, #0xc8]
    cmp x10, x11
    b.ne 1f
    ldr w11, =0x44534b46
    ldr w12, [x10, #0x80]
    cmp w12, w11
    b.ne 1f
    ldr w12, [x10, #0x84]
    cmp w12, #1
    b.ne 1f
    ldr w12, [x10, #0x304]
    cmp w12, w11
    b.ne 1f
    mov x15, x10
1:  ret
