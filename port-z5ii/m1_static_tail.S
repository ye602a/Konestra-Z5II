// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
.section .text.tail,"ax"
.global m1_lookup, m1_ptp_word, m1_dma, m1_safe
m1_lookup:
    b lookup
m1_dma:
    b m1_read
m1_safe:
    b m1_scan
lookup:
    // Lookup receives only an opcode. The native engine later supplies X1.
    mov w16, #0x94f0
    cmp w0, w16
    b.eq special
m1_ptp_word:
    .word 0                 // relocate original B to its original destination
    b ptp_continue
special:
    adr x0, descriptor
    ret

#ifdef Z5_SLIM_MENU
.global m1_text, m1_text_word
m1_text:
    sub w16, w1, #3015
#if defined(Z5_M2_BASE) || defined(Z5_DYNAMIC)
    cmp w16, #256
#else
    cmp w16, #4
#endif
    b.lo extended
m1_text_word:
    .word 0
    b text_continue
extended:
    mov x16, #0xf680
    movk x16, #0x401f, lsl #16
    ldar x16, [x16]
    cbnz x16, attached
    adr x16, empty
    cbz x2, 1f
    str x16, [x2]
1:  cbz x3, 2f
    str wzr, [x3]
2:  ret
attached:
    br x16
#endif

#ifdef Z5_M2_BASE
// One replaced instruction. Preserve all argument registers on fallthrough.
// No stack frame or call until the Port publishes its resident dispatcher.
.macro guard name, op
    .org 128*(\op+1)
    .global m2_\name
m2_\name:
    mov x16, #0xf6b0
    movk x16, #0x401f, lsl #16
    ldar x17, [x16]
    cbz x17, 1f
    sub x16, x16, #0x6ac
    ldar w16, [x16]
    tbnz w16, #2, 1f
    stp x29, x30, [sp, #-80]!
    stp x0, x1, [sp, #16]
    stp x2, x3, [sp, #32]
    stp x4, x5, [sp, #48]
    stp x6, x7, [sp, #64]
    mov w4, #\op
    blr x17
    ldp x6, x7, [sp, #64]
    ldp x4, x5, [sp, #48]
    ldp x2, x3, [sp, #32]
    cmp w0, #-1
    b.ne 2f
    ldp x0, x1, [sp, #16]
    ldp x29, x30, [sp], #80
    b 1f
2:  ldp x29, x30, [sp], #80
    ret
    .org 128*(\op+1)+112
1:  .word 0
    b \name\()_continue
.endm
guard format, 0
guard format_mbr, 1
guard write_block, 2
guard read_block, 3
guard read_schema, 4
guard write_schema, 5
guard erase_block, 6
#endif

.section .rodata.descriptor,"a"
.balign 64
descriptor:
    .word 0x94f0, 1
    .space 32
    .quad m1_check, m1_exec, 0
empty:
    .hword 0
