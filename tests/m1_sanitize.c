// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define Z5_BUILD_TAG "m1-1234abcd"
#define Z5_FX10_TEST
#include "m1_fx10.c"
#include "z5_slim_menu_text.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr,"%d: %s\n",__LINE__,#x); exit(1); } } while (0)
static unsigned calls, syncs, mode, total;
static int z5_media_ready(void) { return mode!=3 || !calls; }
static void z5_sync(uint8_t *p,int before) {
    CHECK(!((uintptr_t)p&63) && before==(int)!(syncs&1));
    ++syncs;
}
static uint32_t mock_read(int32_t fd,void *p,uint32_t n,uint32_t *actual) {
    CHECK(fd==7 && n<=2048 && n && (syncs&1));
    ++calls;
    memset(p,0x31+calls,n);
    *actual=mode==1 ? n/2 : mode==2 ? n+1 : n;
    total+=n;
    return mode==4 ? 123 : 0;
}
#define Z5_DMA_TEST
#define Z5_NATIVE_READ mock_read
#include "dma_card.h"

static void dma_test(void) {
    uint8_t a[4101];
    uint32_t got;
    for (mode=0; mode<=4; ++mode) {
        memset(a,0,sizeof a);
        calls=syncs=total=0;
        uint32_t rc=z5_dma_read(7,a+1,4099,&got);
        CHECK(syncs==2*calls && !a[0] && !a[4100]);
        if (!mode) {
            CHECK(!rc && got==4099 && calls==3 && total==4099);
            CHECK(a[1]==0x32 && a[2048]==0x32 && a[2049]==0x33 && a[4099]==0x34);
        } else if (mode==1) CHECK(!rc && got==1024 && !a[1025]);
        else CHECK(rc && !got && !a[1]);
    }
    CHECK(z5_dma_read(-1,a,4,&got) && z5_dma_read(7,NULL,1,&got));
    CHECK(z5_dma_read(7,a,4,NULL) && z5_dma_read(7,(void *)(UINTPTR_MAX-3),4,&got));
}

static void slim_test(void) {
    z5_dynamic_text d;
    uint16_t buf[24];
    const uint16_t *p;
    uint32_t n;
    z5_slim_text_slot slot={.dynamic=&d};
    z5_slim_text_table tbl={&slot,1,true};
    CHECK(z5_slim_text_init(&d,buf,12));
    CHECK(z5_slim_text_update(&d,"Press 0"));
    CHECK(z5_slim_text_resolve(&tbl,0,3015,&p,&n,NULL,NULL)==Z5_TEXT_BORROWED);
    CHECK(n==14 && p[6]=='0' && p[7]==0);
    CHECK(z5_slim_text_update(&d,"Press 1") && !z5_slim_text_update(&d,"Press 2"));
    z5_slim_text_release(&d,p);
    CHECK(z5_slim_text_update(&d,"Press 2") && z5_slim_text_update(&d,"Press 3"));
    CHECK(z5_slim_text_resolve(&tbl,28,3015,&p,&n,NULL,NULL)==Z5_TEXT_BORROWED && p[6]=='3');
    z5_slim_text_release(&d,p);
    CHECK(z5_slim_text_resolve(&tbl,0,3016,&p,&n,NULL,NULL)==Z5_TEXT_FALLBACK && !n);
    CHECK(z5_slim_text_budget_bytes(4,39,1)<512);
}

static void output(uint8_t *page, uint64_t tail) {
    uint8_t packet[4096];
    memset(packet,0xa5,sizeof packet);
    snapshot(packet,page,tail,20,!!page);
    CHECK(fwrite(packet,1,sizeof packet,stdout)==sizeof packet);
}
int main(void) {
    dma_test();
    slim_test();
    uintptr_t base=0xa1702b000;
    CHECK(pool_bounds(base,48,base) && pool_bounds(base,0xb00000,base+0xb00000-48));
    CHECK(!pool_bounds(base,47,base) && !pool_bounds(base,64,base+1));
    CHECK(!pool_bounds(base,64,base+24) && !pool_bounds(base,0xb00001,base));
    CHECK(!pool_bounds(UINTPTR_MAX,128,base) && !pool_bounds(base,128,base-8));
    _Alignas(64) uint8_t page[4096]={0};
    unsigned pointers[]={8,40,0x130,0x138,0x158,0x178,0x258,0x260,0x268,0x270,
                         0x458,0x460,0x468,0x470,0x680};
    for (unsigned i=0; i<sizeof pointers/sizeof pointers[0]; ++i) memset(page+pointers[i],0xaf,8);
    memcpy(page+0x100,"ZS5Q",4);
    memcpy(page+0x600,"FIU5",4);
    page[0x604]=5;
    page[0x64c]=3;
    page[0x200]=page[0x400]=6;
    _Atomic uint32_t *seq=(_Atomic uint32_t *)(page+0x688);
    atomic_init(seq,21u<<8);
    output(page,123456);
    uint8_t packet[4096];
    const unsigned invalid[]={0x600,0x605,4};
    for (unsigned i=0; i<sizeof invalid/sizeof invalid[0]; ++i) {
        page[invalid[i]] ^= 4;
        snapshot(packet,page,123456,20,1);
        CHECK(!(packet[12]&SLIM));
        page[invalid[i]] ^= 4;
    }
    atomic_store((_Atomic uintptr_t *)(page+0x680),0);
    snapshot(packet,page,123456,20,1);
    CHECK(!(packet[12]&SLIM) && packet[0x604]==5 && !(packet[0x84]&4));
    atomic_fetch_add(seq,1);
    output(page,0xb00001);
    output(NULL,UINT64_MAX);
    return 0;
}
