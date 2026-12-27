// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"host line %d: %s\n",__LINE__,#x); exit(1); } } while (0)
#define M5_PROJECTION_TEST
static unsigned sim_reset, drain_fault, bad_layout;
#include "m4_resident.c"

_Alignas(64) uint8_t fk_test_slot[FK_SLOT];
static _Alignas(64) uint8_t rom[FK_SLOT], package[FK_PAYLOAD+64], rank[48068];
static _Alignas(64) uint32_t page[1024];
static uint64_t pool[6]={0,0,10114128};
static uintptr_t base=(uintptr_t)pool, registry[1538];
static uint32_t bytes=sizeof pool, mounted_ready=1;
int fk_test_queues_idle=1;
uint32_t fk_test_queue_fail_mask, fk_test_live[5]={20,15,1};
uintptr_t fk_test_handle=(uintptr_t)pool;
static uint8_t volumes[FK_VOL_STRIDE*2], flag;
static unsigned claims, releases, pauses, expect_flag, pos, length;
static const uint8_t *source;
static int32_t mounted(uint32_t i) { return i ? FK_EMPTY : 0; }
static int32_t opened(const char *path,uint32_t a,uint32_t b) {
    CHECK(!a && !b && !source && !(resident.fk.ipu.gate_word&CLOSED));
    pos=0;
    if (strstr(path,"BA2_STOCK.FLG")) {
        if (!expect_flag) return FK_MISSING;
        source=&flag; length=!!flag;
    } else if (strstr(path,"Z5II.REQ")) {
        if (expect_flag) return FK_MISSING;
        source=(const uint8_t *)"3"; length=1;
    } else if (strstr(path,"PCNNP754.BIN")) {
        source=package; length=sizeof package;
    } else if (strstr(path,"RANK754.BIN")) {
        source=rank; length=sizeof rank;
    } else return FK_MISSING;
    return 1;
}
static int32_t closed(int fd) { CHECK(fd==1 && source); source=NULL; return 0; }
static int32_t read_part(int fd,void *p,uint32_t n,uint32_t *got) {
    CHECK(fd==1 && source && pos<=length);
    if (n>length-pos) n=length-pos;
    memcpy(p,source+pos,n);
    *got=n; pos+=n;
    return 0;
}
static int32_t delay(uint32_t n) {
    if (n==1 && resident.m.diag.phase==M5_DRAIN && drain_fault) {
        CHECK(!ready && (resident.fk.ipu.gate_word&CLOSED));
        if (drain_fault==1) { ++resident.fk.ipu.resets; return 0; }
        if (drain_fault==2) sim_reset=1;
        else bad_layout=1;
        return 1;
    }
    if (n==500) {
        CHECK(ready && !(resident.fk.ipu.gate_word&CLOSED));
        ++pauses;
    }
    return 0;
}
static void *claim(uint32_t n,uint32_t pool_id) {
    CHECK(!pool_id && n==1588736 && claims==releases);
    ++claims;
    return malloc(n);
}
static void release_stage(void *p) {
    CHECK(p && p==resident.fk.staging_raw && claims==releases+1);
    CHECK(!memcmp(m5_rank(&resident.fk),rank,sizeof rank));
    ++releases;
    free(p);
}
const struct fk_rom fk_api={.delay=delay,.open=opened,.close=closed,.read=read_part,
    .mount_status=mounted,.ready=&mounted_ready,.vol_table=volumes,.pool_bytes=&bytes,
    .pool_base=&base,.registry=registry,.alloc=claim,.release=release_stage};
void fk_test_cache(const uint8_t *p,int before) { (void)p; (void)before; }
void fk_test_after_copy(void) {}
void fk_test_after_write(void) {}
static void no_io(void) { CHECK(!source); }
static void load(const char *name,unsigned offset,void *p,size_t n) {
    FILE *f=fopen(getenv(name),"rb");
    CHECK(f && !fseek(f,offset,SEEK_SET) && fread(p,1,n,f)==n && !fclose(f));
}
static void reset(unsigned selftest) {
    memset(&resident,0,sizeof resident);
    memset(page,0,sizeof page);
    page[0x758/4]=page[0x7c4/4]=1;
    resident.in=(M4Inputs){(uintptr_t)page,NULL,no_io,0,0,0,M5_BUILD};
    resident.fk.slot_states=1;
    resident.m.magic=M5_MAGIC; resident.m.build=M5_BUILD;
    resident.m.length=sizeof resident; resident.m.abi=1;
    volumes[FK_VOL_STATUS]=1;
    memcpy(volumes+FK_VOL_NAME,"A:",3);
    fk_test_rom=rom+FK_HEADER;
    memcpy(fk_test_slot,rom,sizeof rom);
    memcpy(image,firmware,sizeof image);
    ready=1;
    rx_wr=rx_rd=slow=damage=sim_reset=stops=starts=syncs=pauses=opened_gate=0;
    drain_fault=bad_layout=0;
    expect_flag=selftest;
    flag=selftest;
}
int main(void) {
    load("Z5II_P0",0x25f0000,rom,sizeof rom);
    load("Z5II_P0",0x1f40000,firmware,sizeof firmware);
    load("M5A_PACKAGE",0,package,sizeof package);
    load("M5A_RANK",0,rank,sizeof rank);
    struct fk_control *c=&resident.fk;
    M5State *m=&resident.m;
    reset(0);
    ready=0;
    CHECK(healthy(c) && !m5_run(c,M5_TEST) && !ready && !opened_gate);
    CHECK(c->state==FK_WAIT && c->last_err==FK_BUSY_IPU && !c->ipu.gate_word && !stops);
    reset(0);
    ready=0;
    ++c->ipu.resets;
    CHECK(!healthy(c) && !m5_run(c,M5_TEST) && !ready && !opened_gate);
    CHECK(c->state==FK_FAULT_ISOLATED && c->last_err==FK_BUSY_IPU && !stops);
    puts("PASS pre-CLOSE READY=0 untouched, unhealthy pre-CLOSE isolated without publishing READY");
    for (unsigned fault=1;fault<=3;fault++) {
        reset(0);
        drain_fault=fault;
        CHECK(!m5_run(c,M5_TEST) && !ready && !opened_gate && !stops && !starts && !syncs);
        CHECK(m->diag.last_fault==M5_DRAIN && !m->diag.owner && (c->ipu.gate_word&CLOSED));
        CHECK(c->state==FK_FAULT_ISOLATED && c->last_err==FK_BUSY_IPU && (m->epoch&M5_CLOSED));
        CHECK(fault==1 ? !healthy(c) : fault==2 ? sim_reset : !m5_layout());
    }
    puts("PASS DRAIN faults: ipu.resets, hardware RESET and invalid layout isolated; READY stays zero");
    reset(0);
    ready=0;
    m->diag.owner=2;
    CHECK(!m5_run(c,M5_TEST) && c->last_err==FK_BUSY_IPU && !ready && m->diag.owner==2 && !opened_gate);
    reset(0);
    rx_wr=3; rx_rd=2;
    fk_poll(c,&fk_api);
    printf("busy state=%u error=%u claims=%u releases=%u\n",c->state,c->last_err,claims,releases);
    CHECK(c->state==FK_WAIT && c->last_err==FK_BUSY_IPU && c->busy_backoff==4);
    CHECK(ready && opened_gate && !c->ipu.gate_word && m->epoch==65536 && !m->diag.owner);
    CHECK(!stops && !starts && !syncs && rx_wr==3 && rx_rd==2 && !memcmp(image,firmware,sizeof image));
    CHECK(!c->staging_raw && claims==1 && releases==1 && !c->safe_latched && !m->diag.restores);
    rx_rd=rx_wr;
    for (unsigned i=0;i<5;i++) fk_poll(c,&fk_api);
    printf("retry state=%u error=%u claims=%u releases=%u phase=%u fault=%u stops=%u starts=%u hs=%u driver=%u c=%u crc=%x\n",
           c->state,c->last_err,claims,releases,m->diag.phase,m->diag.last_fault,stops,starts,
           m->diag.hs,m->diag.driver,c->quiet_diag,m->diag.model_crc);
    CHECK(c->activated && m5_open(m->epoch) && !c->staging_raw && claims==2 && releases==2);
    CHECK(stops==1 && starts==1 && m->diag.hs==M5_RX5 && !memcmp(image+0x3e3ac,rank,sizeof rank));
    CHECK(!memcmp(NC_BODY,package+64,FK_PAYLOAD) && m->diag.model_crc==0xeedc884b);
    puts("PASS fk_poll 127/empty, DRAIN timeout, zero writes, reopen before READY, backoff, commit");
    reset(0);
    rank[123]^=1;
    fk_poll(c,&fk_api);
    CHECK(c->state==FK_REJECTED && c->last_err==FK_SHA && claims==3 && releases==3 && !c->staging_raw);
    rank[123]^=1;
    reset(0);
    slow=1;
    fk_poll(c,&fk_api);
    CHECK(stops==1 && starts==1 && !sim_reset && m->stop_timeout && !m->diag.conflict);
    CHECK(ready && m->diag.restores==1 && !c->activated && !memcmp(image,firmware,sizeof image));
    CHECK(!memcmp(NC_BODY,ROM_BODY,FK_PAYLOAD) && claims==4 && releases==4 && !c->staging_raw);
    puts("PASS STOP timeout stock wake, strict new IRQ before COLD returns, combined staging success/failure released");
    reset(0);
    damage=1;
    fk_poll(c,&fk_api);
    CHECK(stops==2 && starts==1 && !sim_reset && ready && !c->activated && m->diag.last_fault==M5_COPY);
    CHECK(m->diag.restores==1 && !memcmp(image,firmware,sizeof image));
    CHECK(!memcmp(NC_BODY,ROM_BODY,FK_PAYLOAD) && claims==5 && releases==5 && !c->staging_raw);
    puts("PASS injected BA2 non-slice corruption rejected, complete stock readback and cleanup");
    reset('5');
    fk_poll(c,&fk_api);
    CHECK(stops==5 && starts==5 && pauses==4 && !c->activated && ready && m->diag.test==5);
    CHECK(m->diag.cold==5 && m->diag.writes==524288 && claims==5 && releases==5 && !c->staging_raw);
    uint32_t packet[1024], live[7]={0};
    CHECK(m5_project(packet,m,live,c->telemetry.snapshot_seq,0));
    CHECK(!memcmp(packet+4,m,64) && !memcmp(packet+20,&m->diag,216));
    puts("PASS BA2_STOCK.FLG=5, four 500ms delays, zero staging, stock 754 untouched, no leaked nodes");
    for (unsigned i=0;i<3;i++) {
        reset(i ? i==1 ? '?' : 'A' : 0);
        expect_flag=1;
        fk_poll(c,&fk_api);
        CHECK(stops==(i==2 ? 10u : 1u) && stops==starts && pauses==starts-1 && m->diag.test==starts);
        CHECK(!memcmp(image,firmware,sizeof image) && !memcmp(NC_BODY,ROM_BODY,FK_PAYLOAD));
    }
    puts("PASS empty/unknown/A -> 1/1/10 stock cycles");
}
