// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include "zsp/zsp_catalog.h"
#include "v050/health.h"
#include "v050/selection.h"
#include "m4.h"
#define M5_BUILD 1
#include "v050/first_fault.h"
#include "m5a/cycle.h"

#define CHECK(e) do { if (!(e)) { fprintf(stderr,"line %d: %s\n",__LINE__,#e); abort(); } } while (0)
typedef struct { unsigned generation; } M3Media;
static struct zsp_catalog zsp_items;
static struct { unsigned cleanup, cleanup_errors; } slim;
static struct { atomic_uint saves; } zsp_log;
static int m3_power, guard;
static const char z5_drive='A';
#define Z5_NO_FILE 0x80000010u
static unsigned mode,created,removed,old_count,attempts;
static bool held,foreign,low;
static uint8_t tmp[48],cfg[48];
static bool ticket(void) { return !foreign; }
static bool owner_live(void) { return !foreign; }
static bool m3_power_file_refused(int *p) { CHECK(p==&m3_power); return low; }
static M3Media m3_media(void) { return (M3Media){1234}; }
static bool m3_mutable(const M3Media *m) { return ticket() && m->generation==1234 && !low; }
static int which(const char *s) {
    CHECK(!strncmp(s,"A:\\FURRYKON\\ACTIVE.TM",21) && strlen(s)==22);
    char end=s[21];
    CHECK(end=='P' || (end>='1' && end<='9'));
    return end=='P' ? 0:end-'0';
}
static int op(const char *path,unsigned flags,unsigned zero) {
    CHECK(!zero);
    unsigned id=which(path);
    if (!flags) return id<old_count ? 99:(int)Z5_NO_FILE;
    CHECK(flags==0x301 && !held && id==old_count && !foreign);
    created++;
    held=true;
    return 7;
}
static unsigned mkdir_mock(const char *dir) { CHECK(!strcmp(dir,"A:\\FURRYKON")); return 0; }
static unsigned close_mock(int fd) { CHECK(fd==7 || fd==99); return fd==7 && mode==2; }
static unsigned private_write(M3Media *m,int fd,const void *data,unsigned n,unsigned *put) {
    CHECK(m->generation==1234 && fd==7 && n==48 && held);
    memcpy(tmp,data,n);
    *put=mode==1 ? 47:48;
    if (mode==6) foreign=true;
    if (mode==7) low=true;
    return mode==8;
}
static unsigned load(void *ctx,int g,const char *name,uint8_t *data,unsigned n,unsigned *got) {
    CHECK(!ctx && g==guard && n==48);
    bool final=!strcmp(name,"A:\\FURRYKON\\ACTIVE.CFG");
    CHECK(final || (held && (unsigned)which(name)==old_count));
    memcpy(data,final ? cfg:tmp,n);
    if ((final && mode==5) || (!final && mode==3)) data[0]^=1;
    *got=n;
    return 0;
}
static unsigned rename_mock(const char *src,const char *dst) {
    CHECK(!strcmp(dst,"A:\\FURRYKON\\ACTIVE.CFG") && (unsigned)which(src)==old_count && held);
    attempts++;
    if (mode==4 || mode==9) return 1;
    memcpy(cfg,tmp,sizeof cfg);
    held=false;
    return 0;
}
static unsigned m3_remove(const char *name) {
    CHECK(held && (unsigned)which(name)==old_count && ticket() && !low);
    if (mode==9) return 1;
    removed++;
    held=false;
    return 0;
}
#define Z5_OPEN 1
#define Z5_MKDIR 2
#define Z5_CLOSE 3
#define FN_1 op
#define FN_2 mkdir_mock
#define FN_3 close_mock
#define FN_0x402e6f10 rename_mock
#define FN_IMPL(id) FN_##id
#define FN(id,type) FN_IMPL(id)
#include "v050/persist.inc"

static void recovery(void) {
    zsp_items.slot[2].key[0]=0x7a;
    old_count=1; mode=4;
    for (unsigned i=0;i<12;i++) CHECK(!save_slot(2) && !held && !cfg[0]);
    mode=0;
    CHECK(save_slot(2) && !held && attempts==13 && created==13 && removed==12 &&
          slim.cleanup==12 && !slim.cleanup_errors && zsp_log.saves==1);
    struct zsp_choice c;
    CHECK(zsp_resolve(&c,cfg,sizeof cfg,0,false)==Z_OK && c.slot==2 && c.key[0]==0x7a);
    unsigned fails[]={1,2,3,4,8};
    for (unsigned i=0;i<15;i++) {
        mode=fails[i%5]; old_count=i%10;
        CHECK(!save_slot(2) && !held && removed==13+i);
    }
    mode=0;
    CHECK(save_slot(2) && zsp_log.saves==2);
    unsigned n=created;
    old_count=10;
    CHECK(!save_slot(2) && created==n && !held);
    old_count=0; mode=5;
    CHECK(!save_slot(2) && !held && removed==27);
    for (mode=6;mode<=9;mode++) {
        if (mode==8) continue;
        held=foreign=low=false;
        CHECK(!save_slot(2) && held && removed==27);
    }
    CHECK(slim.cleanup_errors==1);
    puts("save_slot: 12 rename faults, attempt 13, mixed 15+1, foreign card, all ten names, low, unlink error");
}

#define Z5_DMA_TEST 1
static int z5_media_ready(void) { return 1; }
static void z5_sync(uint8_t *ptr,int before) { CHECK(!((uintptr_t)ptr&63) && (unsigned)before<=1); }
static uint32_t native(int32_t fd,void *dst,uint32_t n,uint32_t *got);
#define Z5_NATIVE_READ native
#include "dma_card.h"
_Alignas(64) uint8_t v050_bounce[Z5_CHUNK];
_Atomic unsigned v050_dma_busy;
static unsigned reads;
static uint32_t native(int32_t fd,void *dst,uint32_t n,uint32_t *got) {
    uint32_t again=7;
    CHECK(z5_dma_read(fd,dst,n,&again)!=0 && !again);
    CHECK(dst==v050_bounce && n<=4096);
    ++reads;
    memset(dst,reads,n); *got=n;
    return fd==2 ? 11:0;
}
static void boundary(void) {
    uint8_t data[8193]={0};
    unsigned got=7;
    CHECK(z5_dma_read(2,data,1,&got)==11 && !got);
    CHECK(!z5_dma_read(1,data,sizeof data,&got) && got==sizeof data && reads==4 &&
          data[0]==2 && data[4096]==3 && data[8192]==4);
    CHECK(v050_generation(0,0x20001,1) && !v050_generation(0,0x20002,1));
    CHECK(v050_generation(1,0x20001,2) && !v050_generation(1,0x30001,2) && !v050_generation(2,0,0));
    uint64_t since=0;
    _Atomic uint32_t window=2;
    CHECK(!v050_window(&window,1,&since,true,false));
    CHECK(!v050_window(&window,15000,&since,true,false) && window==2);
    CHECK(v050_window(&window,15001,&since,true,false) && !window);
    window=3;
    CHECK(!v050_window(&window,50000,&since,true,true) && window==3);
    window=2;
    CHECK(!v050_window(&window,60000,&since,false,true) && window==2);
    CHECK(v050_window(&window,70000,&since,true,true) && !window);
    uint8_t row[544]={0};
    memcpy(row,"other",6);
    CHECK(m4_entry_clear(row));
    const char *names[]={"Observe.flg","OBSERVE.FLAG","OBSERV~1.FLA"};
    for (unsigned i=0;i<3;i++) {
        memset(row,0,sizeof row);
        memcpy(row,names[i],strlen(names[i]));
        CHECK(!m4_entry_clear(row));
        if (i==2) continue;
        memcpy(row,"other",6);
        for (unsigned j=0;names[i][j];j++) row[14+j*2]=(uint8_t)names[i][j];
        CHECK(!m4_entry_clear(row));
    }
    CHECK(sizeof(struct zsp_work)<512);
    printf("work=%zu allocation=%zu bounce=%zu, generation, 15s window, aliases OK\n",
           sizeof(struct zsp_work),sizeof(struct zsp_work)+65536+63,sizeof v050_bounce);
}
static _Atomic uintptr_t live;
static _Atomic unsigned sequence,done,seen;
static void *reader(void *ctx) {
    (void)ctx;
    do {
        struct selection view;
        if (!v050_snapshot(&live,&sequence,&view)) continue;
        unsigned char expected=(unsigned char)view.generation;
        for (unsigned i=0;i<832;i++) CHECK(((unsigned char *)&view)[i]==expected);
        CHECK(view.slot==1+(view.generation&1));
        seen++;
    } while (!done);
    return NULL;
}
static void snapshots(void) {
    struct selection view;
    CHECK(!v050_snapshot(&live,&sequence,&view));
    live=(uintptr_t)&records[0]; sequence=2; records[0].generation=1;
    CHECK(!v050_snapshot(&live,&sequence,&view));
    CHECK(v050_claim(0) && !v050_claim(0));
    records[0].generation=2;
    CHECK(!v050_snapshot(&live,&sequence,&view));
    v050_release(0);
    CHECK(v050_snapshot(&live,&sequence,&view));
    live=0; sequence=0;
    pthread_t thread;
    CHECK(!pthread_create(&thread,NULL,reader,NULL));
    for (unsigned i=1;i<=50000;i++) {
        unsigned k=i&1;
        while (!v050_claim(k)) {}
        memset(&records[k],i,832);
        records[k].slot=1+k;
        records[k].generation=i;
        sequence=i;
        live=(uintptr_t)&records[k];
        v050_release(k);
    }
    while (!seen) {}
    done=1;
    CHECK(!pthread_join(thread,NULL) && seen);
    printf("50000 record publications, %u consistent reads\n",seen);
}
struct cycle_test {
    M5State state;
    V050FirstFault capture;
    unsigned time,fail;
};
static unsigned micros(void *p) { return ((struct cycle_test *)p)->time; }
static int observe(void *p,unsigned phase,unsigned mode,uint64_t generation,int *progress) {
    struct cycle_test *f=p;
    M5State *m=&f->state;
    if (phase==M5_STOP) *progress|=M5_DID_STOP;
    if (phase==M5_COLD) m->diag.hs=M5_RELEASED;
    if (phase==M5_WAIT && (mode==M5_STOCK || f->fail!=M5_WAIT)) m->diag.hs=M5_RX5;
    f->time+=mode==M5_STOCK ? 9:phase*50000;
    if (mode!=M5_STOCK && phase==f->fail) {
        v050_first_fault(&f->capture,m,phase,generation,1,phase*50000,251000);
        if (phase!=M5_STOP) return 0;
        m->stop_timeout=1;
    }
    return 1;
}
static void latch(void) {
    const M5Ops ops={observe,micros};
    for (unsigned phase=M5_STOP;phase<=M5_PUBLISH;phase++) {
        struct cycle_test f={.fail=phase};
        int progress;
        CHECK(m5_cycle(&f.state,&ops,&f,M5_ON,&progress)==M5_DONE && f.state.diag.restores==1);
        V050FirstFault before=f.capture;
        CHECK(before.first_fault_phase==phase && before.valid && before.first_reset==1);
        CHECK(before.first_ticket==(M5_CLOSED|65536) && before.release_age_us==251000);
        CHECK(before.first_fault_elapsed[phase<=6 ? phase-1:5]==(phase<=6 ? phase:6)*50000);
        if (phase==M5_WAIT)
            CHECK(before.first_fault_hs==M5_RELEASED && f.state.diag.elapsed[5]==9);
        v050_first_fault(&f.capture,&f.state,M5_WAIT,0,0,8,40);
        CHECK(!memcmp(&before,&f.capture,sizeof before));
    }
    puts("M5 candidate STOP..PUBLISH first fault survives Stock recovery");
}
extern void boot_cases(void);
int main(void) { recovery(); boot_cases(); boundary(); snapshots(); latch(); return 0; }
