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
    cmp w16, #4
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

.section .rodata.descriptor,"a"
.balign 64
descriptor:
    .word 0x94f0, 1
    .space 32
    .quad m1_check, m1_exec, 0
empty:
    .hword 0
