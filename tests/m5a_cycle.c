// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define M5_BUILD 123
#include "m5a/cycle.h"
#define M5_PROJECTION_TEST
#include "m5a/projection.c"
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"line %d: %s\n",__LINE__,#x); exit(1); } } while (0)

typedef struct {
    M5State m;
    int progress;
    unsigned fail, step, action, wr, rd, old, time, stops, images, model;
} Trial;
static Trial t;

static unsigned us(void *p) { return ++((Trial *)p)->time; }
static int step(void *p,unsigned phase,unsigned mode,uint64_t g,int *progress) {
    Trial *a=p;
    M5State *m=&a->m;
    CHECK((g&M5_CLOSED) && (M5_LOAD(m->epoch)&~UINT64_C(65535))==g);
    CHECK(phase<=M5_DRAIN || M5_LOAD(m->epoch)==g);
    CHECK(phase>=1 && phase<=7 && (phase==M5_CLOSE || a->step+1==phase));
    a->step=phase;
    if (phase==M5_CLOSE) *progress|=M5_DID_CLOSE;
    if (phase==M5_DRAIN && !m5_quiet_ring(a->wr,a->rd,0x2b,2,2,0)) return 0;
    if (phase==M5_STOP) {
        *progress|=M5_DID_STOP;
        ++a->stops;
        CHECK(a->wr==a->rd);
        if (a->action==3) {
            a->time+=120001;
            m->stop_timeout=1;
            ++m->diag.timeouts;
        }
    }
    if (phase==M5_COPY) {
        a->images=mode==M5_ON;
        if (mode!=M5_TEST) a->model=a->images;
        memset(m->bh,0,sizeof m->bh);
    }
    if (phase==M5_COLD) {
        ++m->diag.cold;
        m->diag.hs=M5_RELEASED;
        m->diag.release_irq=m->diag.irq;
    }
    if (phase==M5_WAIT) {
        ++m->diag.irq;
        CHECK(m5_handshake(m,g,M5_RX1,1,1,0,0,0,0));
        CHECK(m5_handshake(m,g,M5_TX5,2,5,M5_H,0xa8,0,1));
        ++m->diag.irq;
        CHECK(m5_handshake(m,g,M5_RX5,3,5,0,0,0,0));
    }
    if (a->fail==phase && mode==M5_ON) {
        if (!a->action) m5_revoke(m);
        if (a->action==1) return 0;
        if (a->action==2) m5_bad(&m->diag);
    }
    return 1;
}
static const M5Ops ops={step,us};

static void handshakes(void) {
    for (unsigned i=0;i<12;i++) {
        memset(&t,0,sizeof t);
        M5State *m=&t.m;
        uint64_t g=m5_revoke(m);
        m->diag.hs_epoch=g;
        m->diag.hs=M5_RELEASED;
        ++m->diag.irq;
        if (!i) m5_bad(&m->diag); // event 2 / A82C
        else if (i==1) CHECK(!m5_handshake(m,g,M5_RX5,1,5,0,0,0,0));
        else if (i==2) CHECK(!m5_handshake(m,g+65536,M5_RX1,1,1,0,0,0,0));
        else {
            CHECK(m5_handshake(m,g,M5_RX1,1,1,0,0,0,0));
            if (i==3) CHECK(!m5_handshake(m,g,M5_RX1,1,1,0,0,0,0));
            else if (i<9)
                CHECK(!m5_handshake(m,g,M5_TX5,2,i==4 ? 1 : 5,M5_H+(i==5),
                                    0xa8+(i==6),i==7,i!=8));
            else if (i==10) {
                ++m->diag.irq;
                uintptr_t x[]={5,M5_H,0xa8,0};
                CHECK(!m5_tx_begin(&m->diag,x));
                m5_bad(&m->diag);
            } else if (i==11) {
                CHECK(!m5_handshake(m,g,M5_TX5,0,5,M5_H,0xa8,0,1));
            } else {
                CHECK(m5_handshake(m,g,M5_TX5,2,5,M5_H,0xa8,0,1));
                CHECK(!m5_handshake(m,g,M5_RX5,3,5,0,0,0,0));
            }
        }
        CHECK(m->diag.hs==M5_INVALID && m->diag.blocked==1 && !m5_open(m->epoch));
    }
    puts("PASS event 2, isolated cmd5, stale generation, duplicate, wrong TX5, missing send and stale RX");
}
static void frames(void) {
    /* Frozen mode 3 leaves BH off and uses the non-ON counter. The SD
     * supervisor accounts for this subset in zsp_log.basic. */
    memset(&t,0,sizeof t);
    CHECK(m5_cycle(&t.m,&ops,&t,3u,&t.progress)==M5_DONE);
    CHECK(t.m.intent==3 && !t.m.profile && t.m.diag.restores==1 && !t.m.diag.commits);
    memset(&t,0,sizeof t);
    CHECK(m5_cycle(&t.m,&ops,&t,M5_ON,&t.progress));
    CHECK(m5_frame(&t.m,0x8000,0) && m5_frame(&t.m,0x9000,0));
    CHECK(!m5_frame(&t.m,0x8000,0));
    uint64_t stale=t.m.epoch;
    uint64_t g=m5_revoke(&t.m);
    CHECK(!m5_acquire(&t.m) && !m5_commit(&t.m,g,M5_STOCK));
    CHECK(m5_frame(&t.m,0x9000,1)); m5_release(&t.m);
    CHECK(m5_frame(&t.m,0x8000,1)); m5_release(&t.m);
    CHECK(!m5_frame(&t.m,0x8000,1));
    CHECK(m5_commit(&t.m,g,M5_STOCK));
    uint8_t *b=malloc(0x69000);
    CHECK(b);
    uintptr_t q=(uintptr_t)b, desc=q+0x100;
    for (unsigned kind=M5_VEH;kind<=M5_DM;kind++) {
        unsigned n=kind==M5_VEH ? 208 : kind==M5_FI ? 52 : 8;
        uintptr_t p=kind==M5_VEH ? desc+0x679c0 : q+0x58;
        *(uintptr_t *)(desc+0x88)=desc+0x679c0;
        *(uintptr_t *)(q+16)=q+0x58;
        for (unsigned op=0;op<3;op++) {
            memset((void *)(p-1),0x77,n+2);
            m5_aux(&t.m,kind,q,desc,op ? t.m.epoch : stale,op!=1);
            CHECK(*(uint8_t *)(p-1)==0x77 && *(uint8_t *)(p+n)==0x77);
            for (unsigned j=0;j<n;j++) CHECK(*(uint8_t *)(p+j)==(op==2 ? 0x77 : 0));
        }
    }
    free(b);
    t.m.epoch=M5_GEN-65536;
    CHECK(!m5_revoke(&t.m) && !m5_revoke(&t.m) && !m5_open(t.m.epoch));
    puts("PASS nested frames, cancellation, paired teardown, rollover, stale/empty/valid VEH FI DM");
}
static void redteam(void) {
    CHECK(m5_nodes(M5_DRAIN,127,1,0,0));
    CHECK(m5_nodes(M5_DRAIN,126,1,0,0) && !m5_nodes(M5_DRAIN,125,1,0,0));
    CHECK(!m5_nodes(M5_STOP,127,1,0,1) && m5_nodes(M5_STOP,128,1,0,0));
    CHECK(!m5_nodes(M5_STOP,128,0,0,0) && !m5_nodes(M5_WAIT,127,1,0,0));
    CHECK(m5_nodes(M5_WAIT,127,1,0,1) && m5_nodes(M5_WAIT,127,0,1,0));
    uintptr_t x[]={5,M5_H,0xa8,0};
    for (unsigned fail=0;fail<=2;fail++) {
        memset(&t,0,sizeof t);
        M5State *m=&t.m;
        uint64_t g=m5_revoke(m);
        M5Diag *d=&m->diag;
        d->hs_epoch=g;
        d->hs=M5_RELEASED;
        d->phase=M5_COLD;
        ++d->irq;
        m5_receive(m,g,12,1,fail==1 ? 0x12342001 : 0x12340001);
        if (fail==1) { CHECK(d->hs==M5_INVALID); continue; }
        CHECK(m5_tx_begin(d,x));
        ++d->irq;
        CHECK(m5_handshake(m,g,M5_TX5,2,5,M5_H,0xa8,0,1) && d->isr_seq==1);
        m5_receive(m,g,14,3,fail==2 ? 0x12342005 : 0x12340005);
        CHECK(d->hs==(fail ? M5_INVALID : M5_RX5));
    }
    CHECK(m5_rounds('A')==10 && m5_rounds('9')==9 && m5_rounds('0')==1 && m5_rounds(0)==1);
    memset(&t,0,sizeof t);
    for (unsigned i=0;i<m5_rounds('5');i++) CHECK(m5_cycle(&t.m,&ops,&t,M5_TEST,&t.progress)==M5_DONE);
    CHECK(t.m.diag.test==5 && t.m.diag.cold==5 && !t.m.diag.owner);
    puts("PASS 127/empty, post-stop 128, preemptive IRQ, high w28, bit13, 5 selftests");
    uint32_t wire[1024], live[]={0,1,2,2,43,127,234567};
    M5State *m=&t.m;
    memset(m->frames,0xaf,sizeof m->frames);
    memset(m->node,0xaf,sizeof m->node);
    memset(m->bh,0xaf,sizeof m->bh);
    m->magic=M5_MAGIC; m->abi=1; m->length=15064; m->build=M5_BUILD;
    CHECK(!m5_project(wire,m,live,3,0) && m5_project(wire,m,live,4,0));
    CHECK(m5_project(wire,m,live,4,1) && !m5_project(wire,m,live,6,1));
    CHECK(!memcmp(wire,"M5A1",4) && wire[1]==1 && wire[2]==4096 && wire[3]==4 && wire[81]==4);
    CHECK(!memcmp(wire+4,m,64) && !memcmp(wire+20,&m->diag,216) && !memcmp(wire+74,live,28));
    for (unsigned i=82;i<1024;i++) CHECK(!wire[i]);
    ++m->diag.irq;
    CHECK(!m5_project(wire,m,live,4,1));
    puts("PASS M5A1 4096B seqlock, state, full diag, live and no pointers");
}
int main(void) {
    redteam();
    CHECK(m5_in_time(20,20+2879999,24000000,120000));
    CHECK(!m5_in_time(20,20+2880000,24000000,120000));
    CHECK(!m5_in_time(20,20+6000001,24000000,250000));
    CHECK(!m5_in_time(20,19,24000000,120000));
    CHECK(!m5_in_time(20,UINT64_MAX,24000000,120000));
    CHECK(!m5_in_time(20,20,0,120000));
    puts("PASS strict deadlines, final poll, clock reversal, long stall, missing clock");
    handshakes();
    frames();
    for (unsigned phase=M5_CLOSE;phase<=M5_PUBLISH;phase++) {
        for (unsigned i=0;i<2;i++) {
            memset(&t,0,sizeof t);
            t.fail=phase;
            t.action=i;
            t.m.bh[4095]=1;
            int status=m5_cycle(&t.m,&ops,&t,M5_ON,&t.progress);
            if (phase<=M5_DRAIN) {
                CHECK(status==M5_BUSY && !t.stops && !t.m.diag.owner && !t.m.diag.restores &&
                      !t.m.diag.cold && t.m.bh[4095] && !(t.m.epoch&M5_CLOSED));
                continue;
            }
            CHECK(status==M5_DONE);
            CHECK(!m5_open(t.m.epoch) && !t.images && !t.model && !t.m.bh[4095] &&
                  t.m.diag.restores==1 && !t.m.diag.commits && t.m.diag.last_fault==phase);
        }
    }
    memset(&t,0,sizeof t);
    t.fail=M5_PUBLISH;
    t.action=2;
    CHECK(m5_cycle(&t.m,&ops,&t,M5_ON,&t.progress));
    CHECK(t.m.diag.blocked==1 && !t.m.diag.commits && t.m.diag.restores==1);
    puts("PASS unexpected pre-TX IRQ, stale TX timestamp and handshake revoked during publication");
    memset(&t,0,sizeof t);
    t.wr=3; t.rd=2;
    CHECK(m5_cycle(&t.m,&ops,&t,M5_ON,&t.progress)==M5_BUSY);
    CHECK(t.m.diag.phase==M5_IDLE && !t.stops && t.wr==3 && t.rd==2 && t.m.epoch==65536);
    CHECK(t.progress==M5_DID_CLOSE);
    t.m.epoch|=M5_FURRY|3;
    uint64_t prior=t.m.epoch;
    CHECK(m5_cycle(&t.m,&ops,&t,M5_ON,&t.progress)==M5_BUSY);
    CHECK((t.m.epoch&M5_GEN)>(prior&M5_GEN) && m5_open(t.m.epoch) && (t.m.epoch&65535)==3);
    prior=t.m.epoch;
    CHECK(m5_cycle(&t.m,&ops,&t,M5_STOCK,&t.progress)==M5_BUSY);
    CHECK((t.m.epoch&M5_GEN)>(prior&M5_GEN) && !(t.m.epoch&M5_FURRY) && (t.m.epoch&65535)==3);
    t.m.epoch=(t.m.epoch&M5_GEN)|M5_FURRY;
    prior=t.m.epoch;
    t.fail=M5_DRAIN;
    t.rd=t.wr;
    CHECK(m5_cycle(&t.m,&ops,&t,M5_ON,&t.progress)==M5_BUSY);
    CHECK((t.m.epoch&M5_GEN)==(prior&M5_GEN)+2*65536 && !(t.m.epoch&M5_FURRY));
    t.fail=0;
    puts("PASS busy epoch strictly advances, live references retained, STOCK and concurrent revoke stay off");
    CHECK(m5_cycle(&t.m,&ops,&t,M5_ON,&t.progress)==M5_DONE && t.m.diag.commits==1);
    CHECK(!m5_native_claim(&t.m,t.m.epoch) && !t.m.diag.owner);
    CHECK(!m5_native_claim(&t.m,M5_CLOSED) && !t.m.diag.owner);
    CHECK(m5_native_claim(&t.m,0) && t.m.diag.owner==2);
    CHECK(!m5_quiet_ring(2,2,0x2a,1,1,0) && !m5_quiet_ring(2,2,0x2b,2,1,0) &&
          !m5_quiet_ring(2,2,0x2b,2,2,1));
    memset(&t,0,sizeof t);
    CHECK(m5_cycle(&t.m,&ops,&t,M5_TEST,&t.progress) && !m5_open(t.m.epoch) && t.m.diag.test==1);
    memset(&t,0,sizeof t);
    t.action=3;
    CHECK(m5_cycle(&t.m,&ops,&t,M5_ON,&t.progress)==M5_DONE && t.m.intent==M5_STOCK && t.m.diag.restores==1);
    CHECK(t.stops==1 && t.m.diag.cold==1 && t.m.diag.elapsed[2]>120000 && !t.m.diag.conflict);
    CHECK(!t.m.diag.owner && t.m.diag.hs==M5_RX5 && !m5_open(t.m.epoch));
    printf("PASS late STOP -> clean stock wake, owner, 2x2 early busy + 5x2 rollback, RX ring unchanged, ISR/2B, selftest, size=%zu\n",
           sizeof(M5State)+0x2840);
}
