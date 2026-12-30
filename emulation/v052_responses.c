// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// Disposable P0 guest only. Model the absent accelerator's RX notifications.
// Do not synthesize a gate, READY store, FIFO send, snapshot or commit.
#include <stdint.h>
#include "m5a/state.h"

#define PAGE ((volatile uintptr_t *)0x401ff000)
#define DATA ((volatile uint32_t *)(PAGE[5]+0x900))
typedef int (*Dispatch)(uintptr_t,unsigned,uintptr_t *);
typedef unsigned (*Send)(unsigned,uintptr_t,unsigned,unsigned);
extern unsigned boot_rx(unsigned);

// Same initial RX stack fixture as the M5-A guest. Leave through the
// production RX path except for the stack descriptor's ACK.
__asm__(".text\n.global boot_rx, boot_return\n"
    "boot_rx:\n"
    "stp x24,x25,[sp,#-128]!\n"
    "stp x26,x27,[sp,#16]\n"
    "stp x28,x29,[sp,#32]\n"
    "str x30,[sp,#48]\n"
    "ldr x24,=0xa02fbaf64\n"
    "add x25,sp,#64\n"
    "stp xzr,xzr,[x25,#32]\n"
    "mov w28,w0\n"
    "ldr x29,=0x70000bb0\n"
    "ldr x8,=0x40c9a414\n"
    "br x8\n"
    "boot_return:\n"
    "ldr x8,=0x70000bb0\n"
    "cmp x8,x29\n"
    "b.ne 1f\n"
    "ldr x30,[sp,#48]\n"
    "ldp x28,x29,[sp,#32]\n"
    "ldp x26,x27,[sp,#16]\n"
    "ldp x24,x25,[sp],#128\n"
    "ret\n"
    "1: mov w8,#0xffff2000\n"
    "b rx_continue\n");

void initial_rx(void) {
    if (DATA[0] || !PAGE[0x780/8]) return;
    DATA[0]=1;
    if (*(volatile uint8_t *)0xa02fbaf64 || (*(volatile unsigned *)0x15d80084&1)) return;
    DATA[1]=boot_rx(1);
    if (!DATA[1]) boot_rx(5);
    DATA[2]=*(volatile uint8_t *)0xa02fbaf64;
}
#ifdef V060_ATTACH_RX
/* The RC2 transaction runs while attach owns the card, before the old
 * worker-exit fixture. Give the absent accelerator its boot IRQs on the
 * first file-open after observer publication. Replay the exact prologue. */
static __attribute__((used,noinline)) void early_rx(void) {
    if (((volatile unsigned *)PAGE)[1]!=34 || !PAGE[5] || !PAGE[0x780/8]) return;
#ifdef V060_LOW_BOOT
    /* Negative control only. Take a real allocation, never patch the
     * allocator or its free-byte counter. The exit fixture releases it. */
    if (!DATA[0]) {
        const volatile uintptr_t *pool=*(const volatile uintptr_t *volatile *)0xa033664e0ull;
        if (pool && pool[2]>9453184 && pool[2]<0xb00000) {
            DATA[4]=(unsigned)pool[2];
            uintptr_t ptr=((uintptr_t (*)(unsigned,unsigned))0x40d3168c)(DATA[4]-9102368,0);
            *(volatile uintptr_t *)(PAGE[5]+0x920)=ptr;
            DATA[5]=(unsigned)pool[2];
        }
    }
#endif
    initial_rx();
}
__asm__(".text\n.global card_open_rx\n"
    "card_open_rx:\n"
    "stp x29,x30,[sp,#-80]!\n"
    "stp x0,x1,[sp,#16]\n"
    "stp x2,x3,[sp,#32]\n"
    "stp x4,x5,[sp,#48]\n"
    "stp x6,x7,[sp,#64]\n"
    "bl early_rx\n"
    "ldp x6,x7,[sp,#64]\n"
    "ldp x4,x5,[sp,#48]\n"
    "ldp x2,x3,[sp,#32]\n"
    "ldp x0,x1,[sp,#16]\n"
    "ldp x29,x30,[sp],#80\n"
    ".inst 0xf81d0ff6\n"
    "b card_open_continue\n");
#endif
// Suppress native jobs for which there is no accelerator to complete them.
unsigned unavailable(void) { return 0; }

// Installed on the cold-start RET, after native release of RESET.
void cold_rx(void) {
    unsigned gate=((volatile unsigned *)PAGE)[1]&~4u;
    if (((volatile unsigned *)PAGE)[7]!=3 || (gate!=42
#ifdef V060_ATTACH_RX
        && gate!=34
#endif
        )) return;
    uintptr_t r=PAGE[0x780/8];
    Dispatch dispatch=(Dispatch)PAGE[0x788/8];
    if (!r || !dispatch) return;
    M5State *m=(M5State *)(r+0x2840);
    if (M5_LOAD(m->diag.phase)!=M5_COLD || M5_LOAD(m->diag.hs)!=M5_RELEASED) return;
    uintptr_t x[32];
    x[1]=0;
    x[3]=0;
    dispatch(r,18,x);
    x[28]=0x12340001;
    dispatch(r,12,x);
    x[0]=5;
    x[1]=M5_H;
    x[2]=0xa8;
    dispatch(r,13,x);
    x[0]=((Send)0x40c0c3f0)(5,M5_H,0xa8,0);
    dispatch(r,23,x);
    x[1]=0;
    dispatch(r,18,x);
    x[28]=0x12340005;
    dispatch(r,14,x);
    DATA[3]++;
}
