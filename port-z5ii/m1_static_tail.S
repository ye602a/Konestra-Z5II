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

#if defined(Z5_M2_BASE) || defined(Z5_M2_FULL)
// One replaced instruction. Preserve all argument registers on fallthrough.
// No stack frame or call until the Port publishes its resident dispatcher.
.macro guard name, op, index, slot=0xf6b0
    .org 128*\index
    .global m2_\name
m2_\name:
    mov x16, #\slot
    movk x16, #0x401f, lsl #16
#ifdef Z5_M4
.if (\index == 3) || (\index == 6) || (\index == 7)
    // VNVM persistence failed. Retain write suppression after disarm.
    ldr w17, [x16, #0x98]
    cbz w17, 3f
    mov w0, #0
    ret
3:
.endif
#endif
    ldar x17, [x16]
    cbz x17, 1f
#ifdef Z5_M5A
.if \index != 11 // only Pool B may finish a pending tombstone after abort
#endif
    sub x16, x16, #(\slot-0xf004)
    ldar w16, [x16]
    tbnz w16, #2, 1f
#ifdef Z5_M5A
.endif
#endif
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
    .org 128*\index+112
1:  .word 0
    b \name\()_continue
.endm
guard format, 0, 1
guard format_mbr, 1, 2
guard write_block, 2, 3
guard read_block, 3, 4
guard read_schema, 4, 5
guard write_schema, 5, 6
guard erase_block, 6, 7
#endif

#ifdef Z5_M2_FULL
guard lookup_ptr, 0, 8, 0xf6c0
guard lookup_map, 1, 9, 0xf6c0
guard lookup_direct, 2, 10, 0xf6c0
guard query_b, 3, 11, 0xf6c0
guard query_a, 4, 12, 0xf6c0
guard clear_a, 5, 13, 0xf6c0

    .org 128*14
    .global m2_flag_get
m2_flag_get:
    cmp w0, #16
    b.ne 1f
    mov x16, #0xf6b8
    movk x16, #0x401f, lsl #16
    ldar w17, [x16]
    cbz w17, 1f
    sub x16, x16, #0x6b4
    ldar w17, [x16]
    tbnz w17, #2, 1f
    mov w0, #1
    ret
    .org 128*14+112
1:  .word 0
    b flag_get_continue
    .org 128*15
    b m2_resolve
#endif

.section .rodata.descriptor,"a"
.balign 64
descriptor:
    .word 0x94f0, 1
    .space 32
    .quad m1_check, m1_exec, 0
empty:
    .hword 0
