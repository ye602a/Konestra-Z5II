// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include <stdlib.h>
#include <string.h>
#include "m2_base.h"
#include "m3_status.h"
#define CHECK(x) do { if (!(x)) abort(); } while (0)
static unsigned live,fail;
void *z5_general(unsigned n,unsigned pool) {
    CHECK(!pool && !live && n && n<=8*6896);
    if (fail) return NULL;
    live=n;
    void *p=malloc(n);
    memset(p,0xaa,n);
    return p;
}
static void release(void *p) { CHECK(live); live=0; free(p); }
#define Z5_FREE release
#include "platform/common/port_worker.h"
#include "worker_layout.h"
#include "m3_workers.h"
static unsigned closes;
FxResult fx_port_session_close(FxPortModuleSession *s) {
    CHECK(s && live);
    ++closes;
    return FX_OK;
}
uint32_t z5_pool_remaining(void) { return 10000000-live; }
#include "m3_launch.h"

static void test_rollback(void) {
    Worker w={0};
    M3Launch log={.heap_before=z5_pool_remaining(),.bytes=4096};
    w.allocation=z5_general(log.bytes,0);
    w.task.id=-1;
    m3_rollback(&w,&log);
    CHECK(!w.allocation && !live && !closes && log.heap_before==log.heap_after && log.returned==log.bytes);
    w.session=w.allocation=z5_general(log.bytes,0);
    w.task.stack=(uintptr_t)w.allocation;
    w.task.stack_bytes=4096;
    w.buf.kernel_stack=w.allocation;
    w.task.id=7;
    log.returned=0;
    m3_rollback(&w,&log);
    CHECK(live && log.retained==log.bytes && !log.returned && !closes && w.session && w.task.stack);
    /* Independent failed CREATE with the same mocked backing store. */
    w.task.id=-1;
    atomic_store(&w.entered,1u);
    m3_rollback(&w,&log);
    CHECK(live && !closes);
    atomic_store(&w.entered,0u);
    m3_rollback(&w,&log);
    m3_rollback(&w,&log);
    CHECK(!live && !w.session && !w.allocation && !w.task.stack && !w.task.stack_bytes && !w.buf.kernel_stack);
    CHECK(closes==1 && log.heap_before==log.heap_after && log.returned==4096);
}

static uintptr_t d[]={0xa00001000ull,0xa00000,0xa00000000ull};
static unsigned calls,mode;
static int32_t report(uintptr_t h,uint64_t *v) {
    CHECK(h==d[0]);
    ++calls;
    v[0]=d[1]; v[8]=9000000; v[9]=8000000; v[10]=8100000;
    if (mode==1) ++d[0];
    if (mode==2) v[10]=v[8]+1;
    if (mode==3) v[8]=v[0]+1;
    if (mode==4) v[9]=v[8]+1;
    return mode==5 ? -1 : 0;
}
int main(void) {
    test_rollback();
    CHECK(z5_workers_start(9)==FX_BOUNDS);
    fail=1;
    CHECK(z5_workers_start(2)==FX_BUDGET && !workers && !worker_count);
    fail=0;
    for (unsigned n=0;n<=8;++n) {
        CHECK(z5_workers_start(n)==FX_OK && worker_count==n && live==6896*n);
        if (n) {
            CHECK(z5_workers_start(n)==FX_BUSY);
            for (unsigned j=0;j<live;++j) CHECK(!((unsigned char *)workers)[j]);
            workers[n-1].task.id=1;
            z5_workers_release_unused();
            CHECK(workers && worker_count==n);
            /* Simulate an independent loader that never created an RTOS task. */
            workers[n-1].task.id=-1;
        }
        z5_workers_release_unused();
        z5_workers_release_unused();
        CHECK(!live && !workers && !worker_count);
    }
    M3Pool p={0};
    CHECK(!m3_sample_pool(NULL,report,&p) && !m3_sample_pool(d,NULL,&p));
    CHECK(!m3_sample_pool(d,report,NULL));
    uintptr_t start=d[0],size=d[1];
    d[0]=d[2]+size-1016;
    CHECK(!m3_sample_pool(d,report,&p));
    d[0]=start;
    d[1]=1023;
    CHECK(!m3_sample_pool(d,report,&p));
    d[1]=size;
    ++d[0];
    CHECK(!m3_sample_pool(d,report,&p) && !calls);
    --d[0];
    CHECK(m3_sample_pool(d,report,&p) && calls==1);
    CHECK(p.total==9000000 && p.largest==8100000 && p.tail==8000000);
    for (mode=1;mode<=5;++mode) {
        p.total=17;
        CHECK(!m3_sample_pool(d,report,&p) && p.total==17);
        if (mode==1) --d[0];
    }
    PortMemoryInfo info=m3_loan_info((M3Pool){5000000,4000000,100});
    CHECK(info.lendable && info.largest<=info.lendable && !(info.largest&4095));
    CHECK(!m3_loan_info((M3Pool){1,1,1}).largest);
    return 0;
}
