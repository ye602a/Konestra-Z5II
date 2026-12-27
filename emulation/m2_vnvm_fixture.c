// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* Q3-vnvm only. Called instead of task exit in the disposable QEMU image.
 * Produce two real hooked calls, without requiring a power-off during Menu. */
#include <stdint.h>
typedef struct { uintptr_t ptr; uint32_t size; } Schema;

/* Only the disposable busy-menu boot redirects the GUI query from the
 * relocated Port. Firmware callers execute the displaced prologue. */
#ifdef BUSY_MENU
__asm__(
"b fixture\n"
"lsr x9,x30,#32\n"
"cmp x9,#10\n"
"b.ne 1f\n"
"ldr x0,=0xa02909860\n" /* Setup page 663 */
"ldr x8,=0x401ff028\n"
"ldr x8,[x8]\n"
"ldr w9,[x8,#0x790]\n"
"add w9,w9,#1\n"
"str w9,[x8,#0x790]\n"
/* Sample the actual Pool 0 tail immediately before and after VNVM admission.
 * Record feature bits on the second poll, before the long retry interval. */
"cmp w9,#2\n"
"b.hi 2f\n"
"ldr x10,=0xa033664e0\n"
"ldr x10,[x10]\n"
"ldr w10,[x10,#16]\n"
"add x11,x8,#0x798\n"
"str w10,[x11,x9,lsl #2]\n"
"ldr w10,[x8,#0x704]\n"
"str w10,[x8,#0x7a4]\n"
"2: ret\n"
"1: str x30,[sp,#-16]!\n"
"ldr x8,=0x403e6fd0\n"
"br x8\n");
#endif

void fixture(void)
{
    uintptr_t dispatch = *(volatile uintptr_t *)0x401ff6b0;
    if (dispatch && *(volatile unsigned *)(dispatch + DIAG_DELTA) == 3 &&
        *(volatile unsigned *)0x401ff004 == 42) {
        volatile unsigned *out = (void *)(*(volatile uintptr_t *)0x401ff028 + 0x780);
        unsigned (*get)(unsigned) = (void *)0x403f8d44;
        out[0] = get(0x02001b04);
#ifndef BUSY_MENU
        /* The Setup page encodes neutral as 5 and +1 as 6. */
        out[1] = ((unsigned (*)(unsigned,unsigned))0x403f8d48)(0x02001b04,6);
#endif
        out[2] = get(0x02001b04);
        out[3] = *(volatile uint8_t *)0xa03ea79d0;
        out[5] = *(volatile uint8_t *)(0xa03ebca94 + 0x317f0 - 1);
        Schema desc = {0xa03e9c3e0, 0x18638};
        int schema = ((int (*)(unsigned, Schema *))0x40d6f958)(0x10, &desc);
        int block = ((int (*)(unsigned, uintptr_t, unsigned))0x40d6f484)(0x57, 0xa03ebca94, 0x317f0);
        uintptr_t alias = *(volatile uintptr_t *)0x401ff028;
        *(volatile unsigned *)(alias + 0x6d4) = (unsigned)schema | ((unsigned)block << 8);
    }
    ((void (*)(void))0x40185d98)();
}
