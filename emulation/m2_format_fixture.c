// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* QEMU-only. Enter the C 1.20 card worker after message dequeue. */
#include <stdint.h>
extern unsigned format_card(void);
void fixture(void)
{
    volatile unsigned *out = (void *)(*(volatile uintptr_t *)0x401ff028 + 0x780);
    ((void (*)(unsigned))0x40187b18)(2500);
    for (unsigned i = 0; i < 2; ++i) {
        if (!*(volatile uintptr_t *)0x401ff6b0 || *(volatile unsigned *)0x401ff004 != 42)
            break;
        out[4*i] = 0xffffffff;
        out[4*i+1] = format_card();
        out[4*i] = *(volatile unsigned *)0x401ff728;
        out[4*i+2] = *(volatile unsigned *)0x401ff004;
        out[4*i+3] = !!*(volatile uintptr_t *)0x401ff6b0;
    }
    ((void (*)(void))0x40185d98)();
}

/* Mirror the task frame and supply the completion callback. Enter the
 * original case at 4087f4e4, return via the stock epilogue at 4087f6ec. */
__asm__(
"b fixture\n"
"format_card:\n"
"sub sp, sp, #208\n"
"stp x28,x27,[sp,#112]\n"
"stp x26,x25,[sp,#128]\n"
"stp x24,x23,[sp,#144]\n"
"stp x22,x21,[sp,#160]\n"
"stp x20,x19,[sp,#176]\n"
"stp x29,x30,[sp,#192]\n"
"ldr x21, =0xa04a7fec0\n"
"ldr w22, =0x04320080\n"
"sub w8,w22,#0x60\n"
"sub w9,w22,#0x5f\n"
"sub w10,w22,#0x3e\n"
"str w8,[sp,#24]\n"
"stp w10,w9,[sp,#16]\n"
"adr x8,1f\n"
"stp x8,xzr,[sp,#72]\n"
"ldr x8,=0x4087f4e4\n"
"br x8\n"
"1: ldr w0,[x1]\n"
"ldr x8,=0x4087f6ec\n"
"br x8\n"
);
