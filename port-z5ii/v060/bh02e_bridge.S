// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// C120, after the gated BH-02d match loop. X0 = matches, X2 = tracks, X22 = list.
.section .bh02e_entry,"ax"
.global bh02e_entry
bh02e_entry:
    sub sp,sp,#0xa0
    stp x0,x1,[sp,#0]
    stp x2,x3,[sp,#16]
    stp x4,x5,[sp,#32]
    stp x6,x7,[sp,#48]
    stp x8,x9,[sp,#64]
    stp x10,x11,[sp,#80]
    stp x12,x13,[sp,#96]
    stp x14,x15,[sp,#112]
    stp x16,x17,[sp,#128]
    mrs x8,nzcv
    stp x8,x30,[sp,#144]
    mov x1,x2
    mov x2,x22
    bl bh02e_dedup
    ldp x8,x30,[sp,#144]
    msr nzcv,x8
    ldp x0,x1,[sp,#0]
    ldp x2,x3,[sp,#16]
    ldp x4,x5,[sp,#32]
    ldp x6,x7,[sp,#48]
    ldp x8,x9,[sp,#64]
    ldp x10,x11,[sp,#80]
    ldp x12,x13,[sp,#96]
    ldp x14,x15,[sp,#112]
    ldp x16,x17,[sp,#128]
    add sp,sp,#0xa0
    b bh02e_resume
