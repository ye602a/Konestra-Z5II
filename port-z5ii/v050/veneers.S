// Fixed veneers. A null slot runs the displaced instruction in U31.
// Every pointer is naturally aligned. The gate closes before detachment.
// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
.macro route name, index, slot, resume
    .org \index
    .global \name
\name:
    adr x16, \name + (\slot - 0x8000 - \index)
    adr x15,0f
    b control_probe
0:
.if \index == 40
    cbz x17,text_off
.else
    cbz x17,1f
.endif
.if \index == 320
    mov x3,x19
    br x17
1:  b stock_copy
.else
    br x17
    .org \index + 32
1:  .word 0
    b \resume
.endif
.endm
route m1_text,       40, 0xf680, text_continue
route m2_format,    128, 0xf6b0, format_continue
route m2_format_mbr,192, 0xf748, format_mbr_continue
route m2_flag_get,  256, 0xf6b8, flag_get_continue
route v050_tkhd,    320, 0xf760, stock_copy
    // The loader maps the zero-filled control page once via a transient
    // unmapped state. A concurrent CPU can already be in a stock getter.
    // Preserve the caller's PAR and DAIF. x9-x17 are AAPCS64 temporaries.
    .org 384
control_probe:
    mrs x9,daif
    msr daifset,#15
    mrs x10,par_el1
    at s1e1r,x16
    isb
    mrs x17,par_el1
    msr par_el1,x10
    isb
    b control_load
    // Mask until the last LDAR. PAR[47:30] = 40 accepts only the
    // physical DDR aperture [0xa00000000,0xa40000000). ABI 3 must
    // be visible before reading a slot. No pointer is a lease: this
    // boot may revoke but must never free or remap its PIE/UI pages.
    .org 448
control_load:
    tbnz x17,#0,deny
    ubfx x17,x17,#30,#18
    cmp x17,#40
    b.ne deny
    adr x11,control_load + (0x701c - 448)
    ldar w10,[x11]
    cmp w10,#3
    b.ne deny
    ldar x17,[x16]
#ifdef Z5_WAVE1
    // Keep native 2A recovery and an existing PC projection coherent
    // during deferred teardown. No new projection on a closed gate.
    and x10,x16,#4095
    cmp x10,#0x770
    b.eq done
#endif
    sub x11,x11,#24
    ldar w10,[x11]
    tbnz w10,#2,deny
    add x11,x11,#0x6a4
    ldar w10,[x11]
    cbz w10,done
deny:
    mov x17,xzr
done:
    msr daif,x9
    isb
    br x15
text_off:
    cmp w1,#3015
    b.lo m1_text + 32
    adr x16,blank
    cbz x2,1f
    str x16,[x2]
1:  cbz x3,2f
    str wzr,[x3]
2:  ret
blank:
    .word 0
    .org 576
    b m2_resolve

#ifdef Z5_WAVE1
    // Non-call sites are in the middle of live register ranges. Save
    // x0..x23, LR and NZCV. PIE code is built with -mgeneral-regs-only.
    // The stock packer runs under its native lock before the 2A filter.
.macro ux_site name, n
    .org 640 + 192*\n
    .global \name
\name:
.if \n == 7
    stp x29,x30,[sp,#-16]!
    bl stock_preview
    ldp x29,x30,[sp],#16
.endif
    stp x0,x1,[sp,#-208]!
    stp x2,x3,[sp,#16]
    stp x4,x5,[sp,#32]
    stp x6,x7,[sp,#48]
    stp x8,x9,[sp,#64]
    stp x10,x11,[sp,#80]
    stp x12,x13,[sp,#96]
    stp x14,x15,[sp,#112]
    stp x16,x17,[sp,#128]
    stp x18,x19,[sp,#144]
    stp x20,x21,[sp,#160]
    stp x22,x23,[sp,#176]
    mrs x9,nzcv
    stp x30,x9,[sp,#192]
.if (\n >= 4) && (\n <= 7)
    adr x16, m1_lookup + 0x7770
.else
    adr x16, m1_lookup + 0x7768
.endif
    adr x15,1f
    b control_probe
1:  cbz x17,2f
    mov x0,sp
    mov w1,#\n
    blr x17
2:  ldp x30,x9,[sp,#192]
    msr nzcv,x9
    ldp x22,x23,[sp,#176]
    ldp x20,x21,[sp,#160]
    ldp x18,x19,[sp,#144]
    ldp x16,x17,[sp,#128]
    ldp x14,x15,[sp,#112]
    ldp x12,x13,[sp,#96]
    ldp x10,x11,[sp,#80]
    ldp x8,x9,[sp,#64]
    ldp x6,x7,[sp,#48]
    ldp x4,x5,[sp,#32]
    ldp x2,x3,[sp,#16]
    ldp x0,x1,[sp],#208
.if \n == 7
    ret
.elseif \n == 8
    b stock_guides
.else
    b 3f
    .org 640 + 192*\n + 176
3:  .word 0
    b \name\()_continue
.endif
.endm
ux_site keys_draw,0
ux_site keys_ok,1
ux_site keys_touch,2
ux_site keys_move,3
ux_site pc_visibility,4
ux_site pc_find,5
ux_site pc_rank,6
ux_site preview,7
ux_site guides,8
#endif
