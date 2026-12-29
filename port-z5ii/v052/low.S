// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// U31 low veneer. The observer and cleanup must survive event 27 until
// the last outstanding reference has retired. Only the PIE enables AF.
.section .low_icons,"ax"
.macro icon n
    .org \n*128
    stp x29,x30,[sp,#-80]!
    stp x0,x1,[sp,#16]
    stp x2,x3,[sp,#32]
    stp x4,x5,[sp,#48]
    stp x6,x7,[sp,#64]
    bl m4_checked
    cbz x15,1f
    adrp x16,control_page
    add x16,x16,#0x798
    ldar x17,[x16]
    cbz x17,1f
    mov w4,#\n
    blr x17
    cmn w0,#1
    b.ne 2f
1:  ldp x0,x1,[sp,#16]
    ldp x2,x3,[sp,#32]
    ldp x4,x5,[sp,#48]
    ldp x6,x7,[sp,#64]
    ldp x29,x30,[sp],#80
    b 3f
2:  ldp x29,x30,[sp],#80
    ret
    .org \n*128+112
3:  .word 0
    b icon_cont\n
.endm
icon 0
icon 1
icon 2
icon 3
icon 4
icon 5

.section .text,"ax"
.global m5_dispatch
m5_dispatch:
    cbz x0,1f
    adrp x16,control_page
    add x16,x16,#0x788
    ldar x17,[x16]
    cbz x17,1f
    br x17
1:  mov x0,xzr
    ret
