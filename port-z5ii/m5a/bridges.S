// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// U29. GPR-only C helpers. Preserve the caller LR, NZCV, x18 and the
// unmodified native SP even at a conditional branch or a frame epilogue.
.macro observe5 op
    sub sp, sp, #256
    stp x16, x17, [sp, #128]
    str x30, [sp, #240]
    mov w16, #\op
    bl mux
.endm
.macro restore5
    ldr x30, [sp, #240]
    ldp x16, x17, [sp, #128]
    add sp, sp, #256
.endm
.section .m5code,"ax"
mux:
    stp x0, x1, [sp]
    stp x2, x3, [sp, #16]
    stp x4, x5, [sp, #32]
    stp x6, x7, [sp, #48]
    stp x8, x9, [sp, #64]
    stp x10, x11, [sp, #80]
    stp x12, x13, [sp, #96]
    stp x14, x15, [sp, #112]
    stp x18, x19, [sp, #144]
    stp x20, x21, [sp, #160]
    stp x22, x23, [sp, #176]
    stp x24, x25, [sp, #192]
    stp x26, x27, [sp, #208]
    stp x28, x29, [sp, #224]
    mrs x19, nzcv
    str x19, [sp, #248]
    mov x19, x30
    mov x20, x16
    bl m4_lookup
    mov x1, x20
    mov x2, sp
    bl m5_dispatch
    mov x16, x0
    mov x30, x19
    ldr x17, [sp, #248]
    msr nzcv, x17
    ldp x28, x29, [sp, #224]
    ldp x26, x27, [sp, #208]
    ldp x24, x25, [sp, #192]
    ldp x22, x23, [sp, #176]
    ldp x20, x21, [sp, #160]
    ldp x18, x19, [sp, #144]
    ldp x14, x15, [sp, #112]
    ldp x12, x13, [sp, #96]
    ldp x10, x11, [sp, #80]
    ldp x8, x9, [sp, #64]
    ldp x6, x7, [sp, #48]
    ldp x4, x5, [sp, #32]
    ldp x2, x3, [sp, #16]
    ldp x0, x1, [sp]
    ret

.macro af n, addr
hook\n:
    observe5 \n
    cbz w16, 1f
    restore5
    b \addr
1:  restore5
.endm
hook0:
    ldr w9, [x9, x4, lsl #2]
    observe5 0
    restore5
    b cont0
af 1, ap
    b original_ap
af 2, roi
    b original_roi
af 3, bh+0x634
    str w14, [x24, #0x58]
    b cont3
af 4, bh+0x714
    sub sp, sp, #0x180
    b cont4
af 5, bh+0x91c
    add sp, sp, #0x180
    b cont5
af 6, bh+0x9a8
    b.eq 2f
    b role_ne
2:  b cont6
af 7, bh+0xd50
    cbnz w24, 2f
    b role_zero
2:  b cont7
af 8, bh+0x1214
    str w8, [x25, #0x13c]
    b cont8

// Claim before B5FC. Observe both sides of the DMA and hold the owner
// across the native tail cache call. Conflicts fail closed before launch.
hook9:
    observe5 9
    cbnz w16, 1f
    restore5
    str x20, [sp, #-32]!
    b cont9
1:  restore5
    ret
hook10:
    observe5 10
    restore5
    bl native_dma
    observe5 22
    restore5
    ldr x30, =cont10
    ret
hook11:
    stp x29, x30, [sp, #-16]!
    bl native_sync
    ldp x29, x30, [sp], #16
    observe5 11
    restore5
    ret
hook12:
    observe5 12
    restore5
    b native_h
hook13:
    observe5 13
    restore5
    bl native_send
    observe5 23
    restore5
    ldr x30, =cont13
    ret
.macro ready n, reg, base
hook\n:
    observe5 \n
    cbnz w16, 1f
    restore5
    strb \reg, [\base]
    b cont\n
1:  restore5
    b cont\n
.endm
ready 14, w8, x24
ready 15, w10, x9
ready 16, w20, x25
hook17:
    observe5 17
    restore5
    b native_start
hook18:
    observe5 18
    restore5
    mov x0, #0xaa10
    b cont18
hook19:
    ldrb w0, [x8]
    observe5 19
    restore5
    b cont19
hook20:
    mov x19, x0
    observe5 20
    restore5
    b cont20
hook21:
    // Before the native free-list insertion, while x26 still owns the node.
    mov x1, x26
    observe5 21
    restore5
    b cont21
.ltorg
#include "bridges.inc"
.section .m5id,"a"
.word M5_BUILD
    b m5_snapshot
.section .m5ap,"ax"
.incbin "af0.bin"
.section .m5roi,"ax"
.incbin "af1.bin"
.section .m5bh,"ax"
.incbin "af2.bin"
