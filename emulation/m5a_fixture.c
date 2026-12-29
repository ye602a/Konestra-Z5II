// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// Linked only into a disposable anonymous QEMU guest. Never linked into
// resident, Port, BOOT, the loader fragment, or the packaged plugin.
#include <stdint.h>
#include "m4.h"
#include "m5a/state.h"
extern int dispatch(void *,unsigned,uintptr_t *);
extern int step(void *,unsigned,unsigned,uint64_t,int *);
extern unsigned tick(const M4Inputs *,M4Status *);
typedef int (*Entry)(uint32_t,uint32_t *,const void **,unsigned,unsigned);
typedef int (*Tx)(uint32_t,uintptr_t,unsigned,uintptr_t);

static int candidate_step(void *r,unsigned phase,unsigned mode,uint64_t g,int *stopped) {
#if ZSP_BUSY
    /* Refuse ownership before the first close. Exercise the real BUSY
     * cleanup and Port backoff, without changing any resident counters. */
    if (phase==M5_CLOSE && mode==M5_ON &&
        (ZSP_BUSY==2 || !((M5State *)((uintptr_t)r+0x2840))->diag.rejected)) return 0;
#endif
    if (phase==M5_COLD) {
        M5Diag *d=&((M5State *)((uintptr_t)r+0x2840))->diag;
        uintptr_t a=*(volatile uintptr_t *)0x401ff028;
        if (d->cold<10) ((volatile uint32_t *)(a+0xb80))[d->cold]=d->elapsed[3];
    }
    if (phase==M5_WAIT) {
#if ZSP_MISSING_ACK
        /* Negative control only. Let the native deadline expire on the
         * first subject, then deliver the usual handshake on recovery. */
        if (mode==M5_ON) return step(r,phase,mode,g,stopped);
#endif
        // Deliver receive notifications at the production dispatcher and
        // use the actual stock TX function. Never set READY, hs, or epoch.
        uintptr_t x[32];
        x[1]=0; x[3]=0;
        dispatch(r,18,x);
        x[28]=0x12340001;
        dispatch(r,12,x);
        x[0]=5; x[1]=M5_H; x[2]=0xa8;
        dispatch(r,13,x);
        x[0]=((Tx)0x40c0c3f0)(5,M5_H,0xa8,0);
        dispatch(r,23,x);
        x[1]=0;
        dispatch(r,18,x);
        x[28]=0x12340005;
        dispatch(r,14,x);
    }
    return step(r,phase,mode,g,stopped);
}

#if ZSP_CAPTURE
#include "v050/first_fault.h"
static uint64_t counter(void) {
    uint64_t t;
    __asm__ volatile("isb; mrs %0,cntpct_el0":"=r"(t));
    return t;
}
#endif
int synthetic(void *r,unsigned phase,unsigned mode,uint64_t g,int *stopped) {
#if ZSP_CAPTURE
    uint64_t start=counter();
#endif
    int ok=candidate_step(r,phase,mode,g,stopped);
#if ZSP_CAPTURE
    /* This is the candidate step of the original m5_cycle. Copy before
     * returning a failure to the loop that will rebuild Stock. Preserve
     * all original deadlines, handshake, return values and stop state. */
    M5State *m=(M5State *)((uintptr_t)r+0x2840);
    uint64_t ticket=M5_LOAD(m->epoch);
    if (mode!=M5_STOCK && (!ok || !g || M5_LOAD(m->diag.conflict) ||
        (ticket&~UINT64_C(65535))!=g || (phase>=M5_DRAIN && ticket!=g) ||
        (phase==M5_STOP && M5_LOAD(m->stop_timeout)) ||
        (phase>=M5_WAIT && M5_LOAD(m->diag.hs)!=M5_RX5))) {
        uintptr_t a=*(volatile uintptr_t *)0x401ff028;
        uint64_t now=counter(),hz;
        __asm__ volatile("mrs %0,cntfrq_el0":"=r"(hz));
        uint64_t release=m->diag.release_tick;
        unsigned age=phase>=M5_COLD && release && hz && now>=release ?
            (unsigned)((now-release)*1000000/hz):0;
        v050_first_fault((V050FirstFault *)(a+0xd80),m,phase,g,*(volatile unsigned *)0x15d80084,
                         hz ? (unsigned)((now-start)*1000000/hz):0,age);
    }
#endif
    return ok;
}

static void probe(volatile uint32_t *out,Entry fn) {
    const unsigned ids[]={0x1693,0x169f,0x16a0,0x16a1};
    for (unsigned i=0;i<4;i++) {
        uint32_t size=0;
        const void *ptr=0;
        out[4*i]=fn(ids[i],&size,&ptr,0,2);
        // Query again at the actual U51 entry, including displaced stock
        // lookup on a miss. Compare both routes for positive overrides.
        uint32_t n=size;
        const void *before=ptr;
        size=0;
        ptr=0;
        ((void (*)(unsigned,uint32_t *,const void **))0x40339164)(ids[i],&size,&ptr);
        if (!out[4*i] && (size!=n || ptr!=before)) out[4*i]=1;
        out[4*i+1]=size;
        out[4*i+2]=(uintptr_t)ptr;
        out[4*i+3]=(uintptr_t)ptr>>32;
    }
}
// Only the physical transport is stubbed. Lookup, descriptor check, exec,
// projection, validation and the native operation selector run in the guest.
typedef struct { uint32_t length; uint16_t type, opcode; uint32_t tid, p1; } Request;
typedef struct { uint64_t header[5]; int (*check)(void *,Request *), (*exec)(void *,Request *); } Descriptor;
#define CTRL (*(volatile uintptr_t *)0x401ff028)
#define PTP ((volatile uint32_t *)(CTRL+0xa00))
#define BUFFER (*(volatile uintptr_t *)(CTRL+0x7f8))
void *buffer(void) { return (void *)BUFFER; }
uint32_t capacity(void) { return 4096; }
int send_data(Request *r,uint32_t *p,unsigned n,unsigned mode) {
    if (p!=buffer() || n!=4096 || mode!=UINT32_MAX || r->tid>=4) return 0;
    volatile uint32_t *log=PTP;
    if (r->tid==0) {
        uintptr_t base=*(uintptr_t *)(CTRL+0x750);
        M5State *m=(M5State *)(base+0x2840);
        uint32_t mismatch=0;
        for (unsigned i=0;i<1024;i++) {
            if (i<82) log[i]=p[i];
            else mismatch|=p[i];
            if (i>=4 && i<20) mismatch|=p[i]^((volatile uint32_t *)m)[i-4];
            if (i>=20 && i<74) mismatch|=p[i]^((volatile uint32_t *)&m->diag)[i-20];
        }
        uintptr_t head=0xa02daf0f8, node=head;
        unsigned count=0;
        while ((node=*(volatile uintptr_t *)node)!=head && count<129) ++count;
        uint32_t live[]={*(volatile unsigned *)0x15d80084,*(volatile uint8_t *)0xa02fbaf64,
                         *(volatile unsigned *)0xa02daefd8,*(volatile unsigned *)0xa02daefdc,
                         *(volatile unsigned *)0xa02813728,count};
        for (unsigned i=0;i<6;i++) mismatch|=live[i]^p[74+i];
        mismatch|=*(volatile uint32_t *)(base+0x280)^p[3];
        mismatch|=*(volatile uint32_t *)(base+0x2c4)^p[80];
        log[82]=mismatch;
    }
    log[83+r->tid]=p[0];
    return 1;
}
void response(Request *r,unsigned status,unsigned n,void *data,unsigned mode) {
    if (r->tid<4 && !n && !data && !mode) PTP[87+r->tid]=status;
}
static __attribute__((noinline)) void ptp(void) {
    uint32_t words[1024];
    BUFFER=(uintptr_t)words;
    const unsigned params[]={0x4d354131,0x46583130,0x46583131,0x464b4233};
    Descriptor *d=((Descriptor *(*)(unsigned,unsigned))0x40803f68)(0x94f0,1);
    for (unsigned i=0;i<4;i++) {
        Request r={16,1,0x94f0,i,params[i]};
        if (!d || !d->check(d,&r) || !d->exec(d,&r)) break;
    }
    BUFFER=0;
}
// The accelerator is absent at initial boot too. Feed the native RX
// dispatcher once, before the supervisor can start the first transaction.
// Only the stock RX5 handler may publish initial READY.
extern unsigned boot_rx(unsigned cmd);
static void boot_handshake(uintptr_t a) {
    volatile unsigned *log=(volatile unsigned *)(a+0xbc0);
    const volatile uint8_t *ready=(const volatile uint8_t *)0xa02fbaf64;
    if (log[0] || *(volatile unsigned *)(a+0x758)!=1) return;
    log[0]=1;
    log[1]=*ready;
    log[2]=*(volatile unsigned *)0x15d80084&1;
    if (log[1] || log[2]) return;
    log[3]=boot_rx(1);
    uintptr_t p=*(volatile uintptr_t *)0xa02daefc0;
    if (log[3] || p<0xa02daf110 || p>=0xa02daf110+128*0x38 || (p-0xa02daf110)%0x38 ||
        *(volatile unsigned *)(p+28)!=5 || *(volatile uintptr_t *)(p+32)!=M5_H ||
        *(volatile unsigned *)(p+40)!=0xa8 || *(volatile uintptr_t *)(p+48) || *ready) return;
    log[4]=5;
    boot_rx(5);
    log[5]=*ready;
}
unsigned poll(const M4Inputs *in,M4Status *out) {
    uintptr_t a=in->alias;
    if (!in->stop && a==0x70000000) boot_handshake(a);
    volatile uint32_t *log=(volatile uint32_t *)(a+0x800);
    Entry fn=*(Entry *)(a+0x6c0);
    uintptr_t p=*(uintptr_t *)(a+0x750);
    int ready=p && fn && *(volatile unsigned *)(a+0x7cc);
    if (ready && !in->stop) {
        M5State *m=(M5State *)(p+0x2840);
        if (m5_open(M5_LOAD(m->epoch))) {
            probe(log+2,fn);
            ++log[0];
#if EJECT
            unsigned painted=EJECT==2 ? 1u:*(volatile unsigned *)(a+0x914);
            if (painted && log[0]>=painted+12) {
                // Event 27 generation change, exactly as in the M4 fixture.
                __atomic_fetch_add((unsigned *)(a+0x6ac),1u<<(16*in->owner),__ATOMIC_ACQ_REL);
                __atomic_fetch_or((unsigned *)(a+4),4,__ATOMIC_ACQ_REL);
                log[1]=1;
            }
#endif
        }
    }
    unsigned rc=tick(in,out);
    if (p && ((out->state==7 && log[0]) || out->state==5) && !PTP[90]) ptp();
    if (ready && log[1]==1 && out->state==5) {
        probe(log+18,fn);
#if EJECT == 2
        // Query Pool B through the real icon entry after disarm. A direct
        // op=2 lookup alone cannot retire the previous PNG generation.
        (void)fn(0,0,0,0,3);
#endif
        log[1]=2;
    }
    return rc;
}
