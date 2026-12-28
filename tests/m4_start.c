// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include "dynamic_policy.h"
#include "m4.h"
#include "zsp/vnvm.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr,"start line %d\n",__LINE__); exit(1); } } while (0)
static _Atomic unsigned words[1024];
#define W(off) (&words[(off)/4])
static uintptr_t alias=1;
static unsigned tail,polls,waits,abort_at,fail_at,busy,gen,restored,owner_loss;
static M4Status status;
static bool running(void) { return !(atomic_load(W(4))&4) && !atomic_load(W(0x6a8)); }
static bool same_card(void *p) { (void)p; return gen==0; }
static unsigned samples;
static unsigned z5_pool_remaining(void) { ++samples; return tail; }
M4Status m4_status(void) { return status; }
static int fx_port_task_delay_ticks(unsigned ticks) {
    CHECK(ticks==50 || ticks==25);
    ++waits;
    if (abort_at==waits) atomic_store(W(0x6a8),1);
    if (owner_loss==waits) atomic_store(W(0x758),2);
    if (restored==waits) tail=8534416;
    return fail_at==waits ? FX_INTERRUPTED : FX_OK;
}
static void monitor754(bool stop) {
    CHECK(!stop && running() && !gen && atomic_load(W(0x758))==1 && !atomic_load(W(0x7cc)));
    ++polls;
    status=(M4Status){.state=7};
    if (polls<=busy) status=(M4Status){.state=1,.error=17};
}
#include "m4_start.inc"

static void reset(unsigned b) {
    for (unsigned i=0;i<1024;++i) atomic_store(&words[i],0);
    atomic_store(W(0x758),1);
    busy=b;
    gen=waits=polls=abort_at=restored=fail_at=owner_loss=0;
    tail=8534416;
}
static void done(void) {
    atomic_store(W(0x7d4),8534416);
    atomic_store(W(0x7cc),1);
}
static void boundaries(void) {
    const unsigned limits[]={7864320,8089320,8650752};
    for (unsigned k=0;k<3;k++) for (unsigned j=0;j<3;j++) for (unsigned released=0;released<2;released++) {
        reset(0);
        if (released) done();
        tail=limits[k]+j-1;
        bool ok=tail>=7864320u;
        bool immediate=!released || tail>=8650752u || tail>=8089320u;
        CHECK(m4_settle()==ok);
        CHECK(waits==(ok && !immediate ? 10u : 0u));
        CHECK(atomic_load(W(0x7dc))==(ok ? tail : 0u));
    }
    const unsigned margins[]={1048576,131072,196608,262144};
    for (unsigned k=0;k<4;k++) for (unsigned j=0;j<3;j++) {
        samples=0;
        tail=8500000u+margins[k]+j-1u;
        Z5Admission a=z5_measure(8000000u,500000u,z5_pool_remaining);
        CHECK(samples==1 && a.tail==tail && a.reserve==1548576u);
        for (unsigned i=0;i<4;i++) {
            unsigned need=8500000u+margins[i];
            CHECK(a.deficit[i]==(tail<need ? need-tail : 0u));
            CHECK(!!(a.pass & (1u<<i))==(tail>=need));
        }
    }
}
int main(void) {
    boundaries();
    reset(0);
    m4_first_poll();
    CHECK(polls==1 && !waits && !admit_session(tail,249000,10687));
    atomic_store(W(0x7d4),8534416);
    CHECK(z5_general_floor()==Z5_FLOOR);
    done();
    CHECK(m4_settle() && !waits && !atomic_load(W(4)) && atomic_load(W(0x7dc))==tail);
    CHECK(z5_general_floor()==7864320 && admit_session(tail,249000,10687));
    CHECK(!admit_session(8089320,1,1) && !admit_session(UINT32_MAX,1,UINT32_MAX));
    tail=8089320;
    CHECK(m4_settle() && !waits);
    tail=7864320;
    CHECK(m4_settle() && waits==10 && !atomic_load(W(4)));
    tail--;
    CHECK(!m4_settle() && atomic_load(W(4))==4);
    reset(0); done(); tail=8000000; restored=3;
    CHECK(m4_settle() && waits==3);
    gen=1;
    CHECK(!m4_settle() && atomic_load(W(4))==4);
    reset(0); done(); tail=8000000; abort_at=1;
    CHECK(!m4_settle() && waits==1);
    reset(5); m4_first_poll();
    CHECK(status.state==7 && polls==6 && waits==4);
    reset(99); m4_first_poll();
    CHECK(status.error==17 && polls==6 && waits==4);
    reset(99); fail_at=1; m4_first_poll();
    CHECK(polls==2 && waits==1);
    reset(99); owner_loss=2; m4_first_poll();
    CHECK(polls==3 && waits==2);
    reset(99); abort_at=3; m4_first_poll();
    CHECK(polls==4 && waits==3);
    puts("PASS pinned tail, floor, admission, eject, Busy backoff, deadline, delay/owner/abort");
}
