// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* QEMU-only input producer. No model, route or gate writes.
 * The low-power test supplies a battery reader before the first check.
 * The worker calls the installed SysC site with a local tagged message.
 * Do not deliver test power events to the rest of the stock camera. */
#include <stdint.h>
#include <stdatomic.h>
#if LOW || defined(AF_TOGGLE)
#define Z5_DYNAMIC 1
#include "../port-z5ii/z5_power_status.h"
static bool battery_stub(const Z5PowerCache *c,Z5PowerSnapshotV1 *s,Z5External *ext);
#endif
#define STR_(x) #x
#define STR(x) STR_(x)
__asm__(
".text\n"
"b fixture\n"
"mov w16,#0x7d5a\n"
"cmp w1,w16\n"
"b.ne 1f\n"
"mov w0,w16\n"
"ret\n"
"1: .inst " STR(STOCK) "\n"
"mov x16,#0xd008\nmovk x16,#0x401f,lsl #16\nbr x16\n");
/* Optional traps are installed in the anonymous image before boot.
 * Displaced words are checked against the C120 preimage by the harness. */
#if RESIDENT
__asm__(".text\n.org 64\n"
        "cmp w1,#3015\nb.lo 1f\nbrk #0x3015\n"
        "1: .inst 0xd284a388\n"
        "mov x16,#0x956c\nmovk x16,#0x4033,lsl #16\nbr x16\n");
#elif CJK
/* Capture the Port's SD call outcomes to anonymous test RAM. Execute each
 * unmodified C120 function body, preserving arguments and return value. */
#define TRACE(place,id,ins,cont) ".org " STR(place) "\n" \
    "stp x0,x1,[sp,#-48]!\nstr x30,[sp,#16]\nbl 1f\nstr x0,[sp,#24]\n" \
    "mov w0,#" STR(id) "\nldp x1,x2,[sp]\nldp x3,x4,[sp,#16]\nbl file_result\n" \
    "ldp x30,x0,[sp,#16]\nadd sp,sp,#48\nret\n1: .inst " STR(ins) "\n" \
    "mov x16,#" STR(cont) "\nmovk x16,#0x402e,lsl #16\nbr x16\n"
__asm__(".text\n"
    TRACE(64,1,0xf81d0ff6,0x6a08)
    TRACE(128,2,0xf81e0ff4,0x6a68)
    TRACE(192,3,0xa9be53f5,0x6f14)
    TRACE(256,4,0xf81e0ff4,0x6f64)
    TRACE(320,5,0xf81a0ffc,0x6c9c));
void file_result(unsigned type,uintptr_t a,unsigned flags,uintptr_t caller,unsigned rc) {
    if (caller<0xa1702b000ull || caller>=0xa17b2b000ull ||
        *(volatile unsigned *)0x401ff01c!=3) return;
    uintptr_t alias=*(volatile uintptr_t *)0x401ff028;
    if (!alias) return;
    _Atomic unsigned *head=(_Atomic unsigned *)(alias+0x800);
    unsigned i=atomic_fetch_add(head,1);
    if (i>=96) return;
    unsigned tag=(unsigned)a;
    if (type==1 || type==3 || type==4) {
        const char *path=(const char *)a,*base=path;
        for (unsigned j=0;j<96 && path[j];j++) if (path[j]=='\\') base=path+j+1;
        tag=0;
        for (unsigned j=0;j<4 && base[j];j++) tag|=(unsigned)(uint8_t)base[j]<<(8*j);
    }
    volatile unsigned *rec=(volatile unsigned *)head+1+4*i;
    rec[0]=type; rec[1]=tag; rec[2]=type==1 ? flags:0; rec[3]=rc;
}
#elif PERSIST || REJECT_UX
__asm__(".text\n.org 64\n"
        "stp x0,x1,[sp,#-32]!\nstr x30,[sp,#16]\nbl reject_rename\n"
        "ldr x30,[sp,#16]\ncbnz w0,1f\nldp x0,x1,[sp],#32\n"
        ".inst 0xa9be53f5\nmov x16,#0x6f14\nmovk x16,#0x402e,lsl #16\nbr x16\n"
        "1: add sp,sp,#32\nret\n");
unsigned reject_rename(const char *src,const char *dst) {
#if REJECT_UX
    const char a[]="A:\\FENESTRA\\UX.TM1", b[]="A:\\FENESTRA\\UX.CFG";
#else
    const char a[]="A:\\FURRYKON\\ACTIVE.TM1", b[]="A:\\FURRYKON\\ACTIVE.CFG";
#endif
    for (unsigned i=0;i<sizeof a;i++) if (src[i]!=a[i] || dst[i]!=b[i]) return 0;
    uintptr_t alias=*(volatile uintptr_t *)0x401ff028;
    return atomic_fetch_add((_Atomic unsigned *)(alias+0x7c4),1)<12;
}
#elif BUSY
/* Interpose only the current-page query *from publication*. All other
 * clients get the original C120 service. Never write menu or gate data. */
__asm__(".text\n.org 64\n"
        ".inst 0xf81f0ffe\nmov x0,x30\nbl busy_page\ncbz x0,1f\n"
        "ldr x30,[sp],#16\nret\n"
        "1: mov x16,#0x6fd0\nmovk x16,#0x403e,lsl #16\nbr x16\n");
uintptr_t busy_page(uintptr_t caller) {
    if (*(volatile unsigned *)0x401ff01c!=3 || *(volatile unsigned *)0x401ff600!=0x35554946 ||
        *(volatile unsigned *)0x401ff604!=1) return 0;
    uintptr_t guard=*(volatile uintptr_t *)0x401ff6b0;
    if (!guard || caller-(guard+PUBLISH_DELTA)>=0x2000) return 0;
    uintptr_t alias=*(volatile uintptr_t *)0x401ff028;
    _Atomic unsigned *mail=(_Atomic unsigned *)(alias+0x7c0);
    if (*mail>=BUSY) return 0;
    if (*(volatile uintptr_t *)0x401ff768 || *(volatile uintptr_t *)0x401ff770) ++mail[1];
    ++*mail;
    return 0xa028f9fc0ull+96*663;
}
#elif STARTUP
__asm__(".text\n.org 64\n"
        ".inst 0xf81f0ffe\nbl on_gui_get\nldr x30,[sp,#8]\n"
        "mov x16,#0x6fd0\nmovk x16,#0x403e,lsl #16\nbr x16\n");
void on_gui_get(void) {
    if (*(volatile unsigned *)0x401ff01c!=3 || *(volatile unsigned *)0x401ff600!=0x35554946 ||
        *(volatile unsigned *)0x401ff604!=4 || !*(volatile uintptr_t *)0x401ff6b0) return;
    uintptr_t alias=*(volatile uintptr_t *)0x401ff028;
    _Atomic unsigned *mail=(_Atomic unsigned *)(alias+0x7c0);
    if (atomic_load(mail)) return;
    atomic_store(mail+2,*(volatile unsigned *)0x401ff604);
    atomic_store(mail+3,*(volatile uintptr_t *)0x401ff680!=0);
#if LOW
    /* Inject a 3% snapshot and 20% write floor, prior to the first
     * supervisor file operation. No card mutation. */
    uintptr_t power=*(volatile uintptr_t *)0x401ff6b0+POWER_DELTA;
    *(volatile uintptr_t *)(power+8)=(uintptr_t)battery_stub;
    atomic_store((_Atomic unsigned *)(power+32),20);
    atomic_store(mail,3);
#else
    unsigned msg[32];
    for (unsigned i=0;i<32;i++) ((volatile unsigned *)msg)[i]=0;
    msg[8]=EVENT;
    typedef uint64_t (*Dispatch)(void *,unsigned);
    unsigned rc=((Dispatch)0x40d63c94)(msg,0x7d5a);
#if WAKE
    msg[8]=9;
    if (((Dispatch)0x40d63c94)(msg,0x7d5a)!=0x7d5a) rc=0;
#endif
    atomic_store(mail+1,rc);
    atomic_store(mail+4,*(volatile unsigned *)0x401ff6a8);
    atomic_store(mail,EVENT);
#endif
}
#endif
#if LOW || defined(AF_TOGGLE)
static bool battery_stub(const Z5PowerCache *c,Z5PowerSnapshotV1 *s,Z5External *ext) {
    (void)c;
    s->abi=1; s->bytes=sizeof *s; s->valid=1; s->active_slot=0; s->grip_attached=0;
    s->battery_status=Z5_BATT_OK; s->slot[0].valid=1;
    s->slot[0].charge_pct=LOW ? 3:85;
    ext->known=true; ext->active=false;
    return true;
}
#endif
#if VIDEO
/* Match the C120 video writer's frame. The stock epilogue returns to the
 * caller. The original on-image BL and all subsequent C120 stores execute.
 * The context and auxiliary size records are exclusively local to this task. */
extern unsigned video_tail(uint32_t *ctx,const uint32_t *identity);
__asm__(
".text\n"
"video_tail:\n"
"sub sp,sp,#0xc0\n"
"stp x29,x30,[sp,#0xb0]\nstp x20,x19,[sp,#0xa0]\n"
"stp x22,x21,[sp,#0x90]\nstp x24,x23,[sp,#0x80]\n"
"stp x26,x25,[sp,#0x70]\nstp x28,x27,[sp,#0x60]\n"
"ldp x8,x9,[x1]\nldp x10,x11,[x1,#16]\nldr w12,[x1,#32]\n"
"stp x8,x9,[sp,#32]\nstp x10,x11,[sp,#48]\nstr w12,[sp,#64]\n"
"mov x19,x0\nadd x21,x19,#0x5e0\nadd x22,x19,#0x5e4\n"
"add x23,x19,#0x5e8\nadd x28,x19,#0x600\nmov w25,#8\n"
"mov x16,#0x22f8\nmovk x16,#0x40cf,lsl #16\nbr x16\n");
#endif
void fixture(void) {
    const uintptr_t control=0x401ff000;
    uintptr_t alias=*(const volatile uintptr_t *)(control+40);
    _Atomic unsigned *mail=(_Atomic unsigned *)(alias+0x7c0);
    for (unsigned i=0;i<8000;i++) {
        if (*(volatile unsigned *)(control+4)!=42) break;
        uintptr_t guard=*(const volatile uintptr_t *)(control+0x6b0);
#ifdef INITIAL_RX
        if (guard) ((void (*)(void))INITIAL_RX)();
#if !EVENT
        if (guard && *(const volatile unsigned *)(guard+READY_DELTA)) break;
        ((void (*)(unsigned))0x40187b18)(25);
        continue;
#endif
#endif
#if VIDEO
        if (guard && *(const volatile unsigned *)(guard+READY_DELTA)) {
            _Alignas(16) uint32_t ctx[0x620/4];
            for (unsigned j=0;j<0x620/4;j++) ((volatile uint32_t *)ctx)[j]=0;
            ctx[0xfc/4]=0x5c000000;
            ctx[0x100/4]=0x64686b74;
            ctx[0x518/4]=3840;
            ctx[0x51c/4]=2160;
            const uint32_t identity[9]={256,0,0,0,256,0,0,0,64};
            unsigned rc=video_tail(ctx,identity);
            for (unsigned j=0;j<9;j++) atomic_store(mail+4+j,ctx[0x12c/4+j]);
            atomic_store(mail+1,ctx[0x150/4]);
            atomic_store(mail+2,ctx[0x154/4]);
            atomic_store(mail,rc ? 99:1);
            break;
        }
#elif CJK
        /* Supply the stock language selection on the anonymous C120 image.
         * Use the real property service and menu-bank refresh, never edit
         * the GUI state, text, slider or scroll offset from the harness. */
        if (guard && *(const volatile unsigned *)(guard+READY_DELTA)) {
            unsigned ok=((unsigned (*)(unsigned,unsigned))0x403f8d48)(0x02001b00,26);
            if (ok==1) ((void (*)(void))0x403fb0e4)();
            atomic_store(mail,ok);
            break;
        }
#elif PERSIST
        if (guard && *(const volatile unsigned *)(guard+READY_DELTA)) {
            unsigned mask=0;
            if (((_Bool (*)(_Bool))(guard+LOCK_DELTA))(1)) {
                for (unsigned k=0;k<13;k++)
                    if (((_Bool (*)(unsigned))(guard+SAVE_DELTA))(2)) mask|=1u<<k;
                ((void (*)(_Bool))(guard+UNLOCK_DELTA))(1);
            }
            atomic_store(mail,mask ? mask:99);
            break;
        }
#elif EVENT
        if (guard && *(const volatile unsigned *)(guard+READY_DELTA)) {
#if RESIDENT
            uintptr_t page=0xa028f9fc0ull+96*RESIDENT;
            if (*(volatile uintptr_t *)(page+32) &&
#if RESIDENT == 83
                *(volatile uint8_t *)(0xa0340fe00ull+0x2b4e - 0x27f2) &&
#else
                *(volatile uint32_t *)(page+48)>>16==ROW &&
#endif
                ((uintptr_t (*)(void))0x403e6fcc)()==page) {
                typedef void (*Text)(unsigned,unsigned,const uint16_t **,unsigned *);
                Text held=*(Text volatile *)(control+0x680);
                if (!held) break;
                atomic_store(mail+4,RESIDENT);
#else
            ((void (*)(unsigned))0x40187b18)(17000);
#ifdef AF_TOGGLE
            // QEMU has no physical battery sensor (reports 0%); supply an 85%
            // battery reader while keeping the built-in v0.5.2 floor=11 untouched.
            *(volatile uintptr_t *)(guard+POWER_DELTA+8)=(uintptr_t)battery_stub;
            // Through the same serialized request API as the AF menu.
            // Only observe the published state and the normal snapshot reader.
            const volatile unsigned *log=(const volatile unsigned *)(guard+AF_LOG);
            volatile unsigned *out=(volatile unsigned *)(alias+0x960);
            typedef _Bool (*Snapshot)(void *,unsigned);
            Snapshot snap=*(Snapshot volatile *)(control+0x790);
            for (unsigned i=0;i<4;i++) {
                unsigned wire[34];
                unsigned bit=i<2 ? 1:2;
                if (!((_Bool (*)(unsigned))(guard+AF_TOGGLE))(bit)) break;
                for (unsigned j=0;j<160 && log[2];j++) ((void (*)(unsigned))0x40187b18)(10);
                out[0]=log[3]; out[1]=log[6]; out[2]=log[21];
                if (!snap(wire,0x42485031)) break;
                out[3]=wire[0]; out[4]=wire[3]; out[5]=*(volatile unsigned *)(guard+AF_FLAGS);
                out+=6;
            }
#endif
#endif
            unsigned msg[32];
            for (unsigned j=0;j<32;j++) ((volatile unsigned *)msg)[j]=0;
            msg[8]=EVENT;
            msg[10]=*(const volatile unsigned *)(control+0x6a0);
#if PEER
            msg[10]^=1;
#endif
            typedef uint64_t (*Dispatch)(void *,unsigned);
#if EVENT == 8 && !WAKE
            /* The normal Settings API, immediately followed by SysC.
             * No direct setting, gate, file-system or route edits. */
            unsigned accepted=((_Bool (*)(unsigned))(guard+REQUEST_DELTA))(2);
            atomic_store(mail+2,accepted);
#endif
#if DRAIN31
            msg[8]=31;
            unsigned notified=((Dispatch)0x40d63c94)(msg,0x7d5a);
            atomic_store(mail+4,notified==0x7d5a ? *(volatile unsigned *)(control+0x6d8):99);
            msg[8]=EVENT;
#endif
            unsigned rc=((Dispatch)0x40d63c94)(msg,0x7d5a);
#if WAKE
            msg[8]=9;
            if (((Dispatch)0x40d63c94)(msg,0x7d5a)!=0x7d5a) rc=0;
#endif
#if RESIDENT
            unsigned good=0;
            unsigned ids[]={3015,3270,3271,65535,~0u};
            for (unsigned k=0;k<10;k++) {
                const uint16_t *ptr=0;
                unsigned len=9999;
                Text callback=k<5 ? (Text)0x40339564:held;
                callback(16,ids[k%5],&ptr,&len);
                if (ptr && !*ptr && !len) ++good;
            }
            atomic_store(mail+5,good);
#elif EVENT == 31
            uint64_t start,hz,now;
            __asm__ volatile("isb; mrs %0,cntpct_el0; mrs %1,cntfrq_el0":"=&r"(start),"=&r"(hz));
            atomic_store(mail+4,*(volatile unsigned *)(control+0x6d8));
            do {
                ((void (*)(unsigned))0x40187b18)(25);
                __asm__ volatile("isb; mrs %0,cntpct_el0":"=r"(now));
            } while (*(volatile unsigned *)(control+0x6d8) && now-start<20*hz);
            atomic_store(mail+5,(now-start)*1000/hz);
            atomic_store(mail+6,((_Bool (*)(unsigned))(guard+SELECT_DELTA))(2));
#endif
            unsigned empty=1;
#define CHECK_SLOT(i) empty&=!atomic_load((_Atomic uintptr_t *)(alias+(i)))
            CHECK_SLOT(0x680);
            CHECK_SLOT(0x6b0);
            CHECK_SLOT(0x748);
            CHECK_SLOT(0x6b8);
            CHECK_SLOT(0x760);
            CHECK_SLOT(0x768);
#undef CHECK_SLOT
            atomic_store(mail+3,empty);
            atomic_store(mail+1,rc);
            atomic_store(mail,rc==0x7d5a ? EVENT:99);
            break;
#if RESIDENT
            }
#endif
        }
#else
        const uintptr_t page=0xa028f9fc0ull+96*1588;
        if (guard && *(volatile uint32_t *)page>>16==1588 && *(volatile uintptr_t *)(page+32) &&
            *(volatile uint32_t *)(page+48)>>16==3) {
            const uintptr_t *d=*(const uintptr_t **)(page+80);
            const uintptr_t **events=(const uintptr_t **)d[3];
            const uintptr_t *e=events[3];
            unsigned answer=0;
            for (unsigned k=0;k<18 && e[0]!=1015;k++,e+=4) {
                if (e[0]!=0x02dc || e[1]!=guard+HELP_DELTA || e[2]) continue;
                answer=((unsigned (*)(void *))e[1])((void *)page);
                break;
            }
            atomic_store(mail,answer==1 ? 2:3);
            break;
        }
#endif
        ((void (*)(unsigned))0x40187b18)(25);
    }
    ((void (*)(void))0x40185d98)();
}
