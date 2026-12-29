// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* Anonymous QEMU image only. Capture the return from 40CA2974 before
 * 40CA3300 forwards it to the stock submit routine. Under the same engine
 * lock, interleave six sparse jobs, then model a single external reset
 * of the alternate RAM payload. Restore the input fields before unlock.
 * Do not touch the Port, Y, MMIO, the selector or the returned mask. */
#include <stdint.h>
#define U32(p) (*(volatile unsigned *)(uintptr_t)(p))
#define BYTE(p) (*(volatile uint8_t *)(uintptr_t)(p))
#define PTR(p) (*(volatile uintptr_t *)(uintptr_t)(p))
__asm__(".text\n.globl probe\nprobe:\n"
        "str x30,[sp,#-16]!\nb 1f\n"
        /* +8: replace mov x0,x21 at 40E4F488, keeping the original
         * packer call and its saved LR at [sp,#40] intact. */
        "str x30,[sp,#-16]!\nmov x0,x21\nldr x1,[sp,#56]\nbl partial\n"
        "ldr x30,[sp],#16\nmov x0,x21\nret\n"
        "1: mov w1,w19\nldr x2,[sp,#24]\nbl observe\n"
        "ldr x30,[sp],#16\n.inst 0xd28adb08\n"
        "mov x16,#0x3304\nmovk x16,#0x40ca,lsl #16\nbr x16\n");

enum { PHASE, BEFORE, AFTER, FIRST_MASK, STABLE_MASK, REPAIR_MASK, RESTORE_MASK,
       IDLE_MASK, FIRST_UPLOAD, REPAIR_UPLOAD, RESTORES, ERROR, LAST_LANES,
       LAST_MASK, LAST_UPLOAD, LAST_RESTORE, IDLE, RESET_WORDS,
       M_JOBS, T_JOBS, THIRD_JOBS, M_MASK, T_MASK, THIRD_MASK, PENDING,
       ORIGINAL_FLAGS, ORIGINAL_V };
#define V 0xa03cca998ull

/* Convert two triples of normal Neutral jobs to the input shape produced
 * by 40E5A27C..A2D0, only while the engine 1 lock is held. The independent
 * Unicorn test executes that constructor and dispatcher directly. */
void partial(uintptr_t v,uintptr_t caller) {
    if (v!=V || caller!=0x40e6353c || U32(0x401ff01c)!=3) return;
    uintptr_t alias=PTR(0x401ff028);
    if (!alias) return;
    volatile unsigned *r=(volatile unsigned *)(alias+0x800);
    if (r[PHASE]!=1 || r[ERROR] || r[BEFORE]>=6) return;
    uintptr_t s=PTR(v+0x458),m=PTR(v+0x400),t=PTR(v+0x418);
    if (r[PENDING] || (s&7) || s<0xa00000000ull || s>0xa40000000ull-0xa60) {
        r[ERROR]=7;
        return;
    }
    if (U32(v+4)!=5 || U32(s+16)!=5) { r[ERROR]=10; return; }
    if (!BYTE(s+0x54) || !BYTE(s+0x55)) { r[ERROR]=11; return; }
    /* The source job may be in the WB alias. Never write it. */
    if (!((m>=0xa00000000ull && m<=0xa40000000ull-0x5000) ||
          (m>=0xe00000000ull && m<=0xe40000000ull-0x5000))) { r[ERROR]=12; return; }
    if (t!=m+0x20e8-0x1bd8) { r[ERROR]=13; return; }
    unsigned part=r[BEFORE]%3;
    volatile uintptr_t *original=(volatile uintptr_t *)(r+ORIGINAL_V);
    r[ORIGINAL_FLAGS]=U32(s+0x54);
    original[0]=m;
    original[1]=t;
    original[2]=PTR(v+0x408);
    r[PENDING]=part+1;
    BYTE(s+0x54)=part==0;
    BYTE(s+0x55)=part==1;
    BYTE(s+0x57)=part==2;
    PTR(v+0x400)=part==0 ? m:0;
    PTR(v+0x418)=part==1 ? t:0;
    PTR(v+0x408)=part==2 ? m+0x5d94-0x1bd8:0;
}
static void finish_partial(volatile unsigned *r,unsigned mask) {
    unsigned part=r[PENDING]-1;
    uintptr_t s=PTR(V+0x458);
    volatile uintptr_t *original=(volatile uintptr_t *)(r+ORIGINAL_V);
    if (part>=3 || s<0xa00000000ull || s>0xa40000000ull-0xa60 || (s&7)) {
        r[ERROR]=8;
        return;
    }
    BYTE(s+0x54)=r[ORIGINAL_FLAGS];
    BYTE(s+0x55)=r[ORIGINAL_FLAGS]>>8;
    BYTE(s+0x57)=r[ORIGINAL_FLAGS]>>24;
    PTR(V+0x400)=original[0];
    PTR(V+0x418)=original[1];
    PTR(V+0x408)=original[2];
    r[PENDING]=0;
    if (r[M_JOBS+part] && r[M_MASK+part]!=mask) r[ERROR]=9;
    r[M_MASK+part]=mask;
    ++r[M_JOBS+part];
}
static void record(unsigned mask) {
    uintptr_t alias=PTR(0x401ff028), route=PTR(0x401ff768);
    if (!alias || route<0xa1702b000ull || route>=0xa17b2b000ull) return;
    volatile unsigned *r=(volatile unsigned *)(alias+0x800);
    uintptr_t ux=route+UX_DELTA;
    unsigned phase=r[PHASE],dirty=U32(ux+32),uploads=U32(ux+40),restores=U32(ux+48);
    if (r[PENDING]) finish_partial(r,mask);
    if (phase>=5 || r[ERROR] || (!phase && !dirty)) return;
    uintptr_t y=0xa03cc1908ull+0xb68;
    unsigned lanes=0;
    for (unsigned i=0;i<9;i++) {
        unsigned off=i<6 ? 0x390+i*16:0x3f8+(i-6)*8;
        if (PTR(y+off)) lanes|=1u<<i;
    }
    r[LAST_LANES]=lanes;
    r[LAST_MASK]=mask;
    r[LAST_UPLOAD]=uploads;
    r[LAST_RESTORE]=restores;
    if (!dirty) {
        if (phase==3 && restores==1 && (mask&16) && lanes==511) {
            r[RESTORE_MASK]=mask;
            r[RESTORES]=restores;
            r[PHASE]=4;
        } else if (phase==4 && restores==1 && !(mask&16) && !lanes) {
            r[IDLE_MASK]=mask;
            if (++r[IDLE]==3) r[PHASE]=5;
        } else r[ERROR]=1;
        return;
    }
    if (U32(0xa02fc578cull)!=1) { r[ERROR]=2; return; }
    uintptr_t ram=PTR(0xa028086f8ull);
    if ((ram&3) || ram<0xa00000000ull || ram>0xa40000000ull-0x418c) {
        r[ERROR]=3;
        return;
    }
    /* Check all nine lanes, including the last word of each RGB curve.
     * Deliberately reset only after eight untouched sparse submits. */
    const uint16_t *custom=(const uint16_t *)(ux+64+20);
    const uint16_t *stock=(const uint16_t *)(ux+864+794+20);
    unsigned reset=phase==1 && r[BEFORE]==7 && !lanes && !(mask&16);
    unsigned changed=0;
    for (unsigned i=0;i<9;i++) {
        unsigned off=i<6 ? 0x3040+128*i:0x4000+132*(i-6);
        volatile uint16_t *p=(volatile uint16_t *)(ram+off);
        for (unsigned j=0;j<(i<6 ? 32u:65u);j++,custom++,stock++) {
            if (p[j]!=*custom) { r[ERROR]=4; return; }
            if (reset) {
                changed+=*custom!=*stock;
                p[j]=*stock;
            }
        }
    }
    if (!phase || phase==2) {
        if (!(mask&16) || lanes!=511 || uploads!=1+(phase==2)) { r[ERROR]=5; return; }
        r[phase ? REPAIR_MASK:FIRST_MASK]=mask;
        r[phase ? REPAIR_UPLOAD:FIRST_UPLOAD]=uploads;
        r[PHASE]=phase+1;
    } else if (lanes || (mask&16) || uploads!=1+(phase==3)) {
        r[ERROR]=6;
    } else {
        r[STABLE_MASK]=mask;
        ++r[phase==1 ? BEFORE:AFTER];
        if (reset) {
            r[RESET_WORDS]=changed;
            r[PHASE]=2;
        }
    }
}
unsigned observe(unsigned mask,unsigned engine,uintptr_t caller) {
    if (engine==1 && caller==0x40e4f4ac && U32(0x401ff01c)==3) record(mask);
    return mask;
}
