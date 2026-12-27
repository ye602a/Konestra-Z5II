// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "fk_sd_loader.h"
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "M4 line %d: %s\n",__LINE__,#x); exit(1); } } while (0)
#include <stdbool.h>
#include <stdatomic.h>
#include "m4_resident.c"
static _Alignas(64) Resident resident;
#define c (resident.fk)
static _Alignas(64) uint32_t control[1024];
static uintptr_t alias=(uintptr_t)control;
#define W(off) ((_Atomic unsigned *)(alias+(off)))
#define FN(va,t) m4_tick
enum { Z5_VNVM_FLOOR=7864320, Z5_FLOOR=8126464, M3_READY=1 };
static unsigned grant=1;
static bool allow754(void) { return grant; }
static char z5_drive='A';
static int card;
static struct { void *card_lock; bool (*lock)(void *); } io;
static unsigned z5_pool_remaining(void) { return 10000000; }
static bool z5_vnvm_active(void) { return false; }
static void release(void *ctx,void *p) { (void)ctx; free(p); }
#include "m4_monitor.inc"
static unsigned damage, faults, closed_io, delays, interrupt, reads, closes, opens, event;
static unsigned depth, transient, header_mode, claims, releases;
static bool take(void *p) {
    CHECK(p==(depth ? io.card_lock : &exclusion));
    ++depth;
    return true;
}
static void drop(void *p) {
    CHECK(depth && p==(depth==2 ? io.card_lock : &exclusion));
    --depth;
}
static void no_file(void) { closed_io=1; }
#define Z5_M4
#define Z5_FX10_TEST
#define Z5_M2_FULL
#define Z5_BUILD_TAG "m1-abcdef12"
#include "m1_fx10.c"

/* Drive the real event hook. Only the native dispatcher and alias
 * acquisition are replaced. No replay of generation arithmetic here. */
enum { FX_BOOT_EVENT_OFFSET=0, FX_BOOT_GATE_ABORT=4, FX_BOOT_CONTROL_ADDRESS=1 };
static _Atomic unsigned phase=1;
#define PHASE_R (&phase)
#define CTRL_W(a,n) ((_Atomic uint32_t *)((a)+(n)))
static int fx_card_boot_control_ready(void) { return 1; }
static uintptr_t fx_card_boot_active_alias(void) { return alias; }
static int fx_card_boot_alias_live(unsigned page,uintptr_t ptr) { return page==1 && ptr==alias; }
static uint64_t fx_card_boot_original(void *msg,uint32_t sync) { CHECK(msg && !sync); return 1; }
static void start(unsigned slot) { (void)slot; CHECK(0); }
#include "m2_format_window.h"
#include "m2_events.h"
static void dispatch(unsigned id,unsigned slot) {
    uint32_t message[11]={id};
    message[10]=slot;
    CHECK(fx_card_boot_dispatch(message,0)==1);
}

_Alignas(64) uint8_t fk_test_slot[FK_SLOT];
static _Alignas(64) uint8_t rom[FK_SLOT], model[FK_PAYLOAD];
int fk_test_queues_idle=1;
uint32_t fk_test_queue_fail_mask;
uintptr_t fk_test_handle;
uint32_t fk_test_live[5]={20,15,1};
static uint32_t ready=1;
static uint8_t volumes[FK_VOL_STRIDE*2];
static uintptr_t base, registry[1538];
static uint32_t bytes;
static int32_t delay(uint32_t n) { CHECK(n==1 || n==10); ++delays; return n==interrupt; }
static int32_t mounted(uint32_t k) { return volumes[k*FK_VOL_STRIDE+FK_VOL_STATUS] ? 0 : FK_EMPTY; }
static int32_t opened(const char *path,uint32_t a,uint32_t b) {
    (void)a; (void)b;
    ++opens;
    if (transient) return -1;
    return path[0]==z5_drive ? 1 : FK_MISSING;
}
static int32_t closed(int fd) { CHECK(fd==1); ++closes; return 0; }
static int32_t read_part(int fd,void *p,uint32_t n,uint32_t *got) {
    CHECK(fd==1 && n);
    ++reads;
    if (header_mode && n==64) {
        uint32_t header[16]={0,1,4,0,FK_PAYLOAD,0,0,FK_HEADER,754};
        memcpy(header,"Z8M1",4);
        header[15]=fk_crc32((const uint8_t *)header,60)^(header_mode==1);
        memcpy(p,header,sizeof header);
        *got=64;
        return 0;
    }
    *(uint8_t *)p='3';
    *got=n>1 || reads%2 ? 1 : 0;
    if (event) atomic_store(W(event),event==4 ? 4 : 1);
    return 0;
}
const struct fk_rom fk_api={.delay=delay,.open=opened,.close=closed,.read=read_part,.mount_status=mounted,.ready=&ready,.vol_table=volumes,.pool_bytes=&bytes,
                           .pool_base=&base,.registry=registry};
void fk_test_cache(const uint8_t *b,int before) { (void)b; (void)before; }
void fk_test_after_copy(void) {}
void fk_test_after_write(void) {
    CHECK(closed_io && c.ipu.gate_word==CLOSED);
    if (faults) { --faults; NC_BODY[damage]^=1; }
}
static void reset(void) {
    memset(&resident,0,sizeof resident);
    memset(control,0,sizeof control);
    *(uintptr_t *)(alias+0x750)=(uintptr_t)&resident;
    atomic_store(W(0x758),1);
    atomic_store(W(0x7cc),1);
    atomic_store(W(0x7c4),1);
    atomic_store(W(4),8);
    resident.in=(M4Inputs){alias,NULL,no_file,0,0,0};
    delays=interrupt=reads=closes=opens=event=0;
    memset(volumes,0,sizeof volumes);
    z5_drive='A';
    memset(fk_test_slot,0,sizeof fk_test_slot);
    fk_test_rom=rom+FK_HEADER;
    fk_test_digest=rom;
    c.telemetry.rom_crc32=fk_crc32(fk_test_rom,FK_PAYLOAD);
    c.staging_raw=model;
    c.candidate_crc=fk_crc32(model,FK_PAYLOAD);
    c.slot_states=1;
    volumes[FK_VOL_STATUS]=1;
    memcpy(volumes+FK_VOL_NAME,"A:",3);
    closed_io=1;
    faults=0;
}
static void *provide(unsigned n,unsigned pool) {
    CHECK(n==sizeof resident+63 && !pool);
    return &resident;
}
static void *claim_stage(unsigned n,unsigned pool) {
    CHECK(n==1540608 && !pool && reads==3 && !c.telemetry.bytes_written);
    ++claims;
    return malloc(n);
}
static void free_stage(void *p) {
    CHECK(p && c.staging_raw==p);
    ++releases;
    free(p);
}
static void stage_failure(void) {
    static uint64_t handle[6]={0,0,10114128};
    base=fk_test_handle=(uintptr_t)handle;
    bytes=sizeof handle;
    struct fk_rom api=fk_api;
    api.alloc=claim_stage;
    api.release=free_stage;
    for (header_mode=1;header_mode<=2;header_mode++) {
        reset();
        c.staging_raw=NULL;
        fk_test_digest=NULL;
        fk_poll(&c,&api);
        CHECK(c.last_err==(header_mode==1 ? FK_HEADER_CRC : FK_ROM_MISMATCH));
        CHECK(!c.staging_raw && !c.telemetry.bytes_written && !c.ipu.gate_word);
        CHECK(claims==header_mode-1 && releases==claims && opens==closes);
    }
    header_mode=0;
    bytes=base=fk_test_handle=0;
    puts("PASS bad header takes no stage, baseline failure releases stage exactly once");
}
static void supervision(void) {
    reset();
    atomic_store(W(0x758),0);
    c.id=1;
    m4_preflight(alias);
    CHECK(!delays && !opens && !c.ipu.gate_word && !m4_writer(&c));
    M4Status state={0};
    CHECK(!m4_tick(&resident.in,&state) && !m4_transfer(&c));
    atomic_store(W(0x758),1);
    atomic_store(W(0x7c4),1);
    fk_test_live[0]=0;
    CHECK(!m4_tick(&resident.in,&state) && delays==4 && !opens && c.id==2);
    reset();
    c.id=1;
    atomic_store(W(0x7c4),1);
    interrupt=10;
    CHECK(!m4_tick(&resident.in,&state) && delays==1 && !opens && c.id==2);
    fk_test_live[0]=20;
    reset();
    atomic_store(W(0x758),0);
    *(uintptr_t *)(alias+0x750)=0;
    atomic_store(W(0x6d8),1);
    M4Inputs first={alias,provide,no_file,0,0,0};
    CHECK(!m4_tick(&first,&state) && c.raw==(uintptr_t)&resident &&
          c.telemetry.last_failure_offset==UINT32_MAX && c.telemetry.transition_reason==FK_BOOT_INIT &&
          c.telemetry.gate_state==FK_OPEN && !opens);
    puts("PASS readiness delay cap + sleep interrupt; initial B4-2 telemetry");
    native_take=take;
    native_drop=drop;
    io.card_lock=&card;
    io.lock=take_card;
    uint8_t rec[0x220]={0};
    memcpy(rec,"observe.flg",12);
    CHECK(!m4_entry_clear(rec));
    memcpy(rec,"OBSERV~1.FLA",13);
    CHECK(!m4_entry_clear(rec));
    memcpy(rec,"Z5II.REQ",9);
    CHECK(m4_entry_clear(rec));
    const char name[]="ObSeRvE.FlAg";
    for (size_t i=0;i<sizeof name;i++) rec[14+2*i]=name[i];
    CHECK(!m4_entry_clear(rec));
    reset();
    atomic_store(W(0x7cc),0);
    c.id=1;
    grant=0;
    CHECK(!monitor754(false) && !depth && !opens && c.id==2 && (m4_status().flags&256));
    grant=1;
    atomic_store(W(0x7cc),1);
    c.ipu.gap=1;
    CHECK(!monitor754(false) && !monitor754(true) && !opens && !depth);
    CHECK(!m4_transfer(&c) && !transfer(&c,model,0) && !publish(&c,&fk_api,0));
    CHECK(!c.ipu.gate_word && !c.telemetry.bytes_written && !atomic_load(W(0x7c0)));
    puts("PASS preflight no polling/NC, owner grant, short and long observe, latched RO, no drain/transfer");
    CHECK(take_card(&card));
    drop_card(&card);
    for (unsigned owner=0;owner<2;++owner) {
        reset();
        c.staging_raw=NULL;
        c.activated=1; c.state=FK_ACTIVE;
        c.request=(owner<<8)|'3';
        resident.in.owner=owner;
        z5_drive=(char)('A'+owner);
        volumes[FK_VOL_NAME]=z5_drive;
        c.slot_states=1u<<(8*owner);
        atomic_store(W(0x6a0),owner);
        for (unsigned i=1;i<=3;++i) {
            unsigned secondary=i<<(16*(1-owner));
            dispatch(i==1 ? 27 : i==2 ? 25 : 24,1-owner);
            CHECK(atomic_load(W(0x6ac))==secondary && atomic_load(W(4))==8);
            CHECK(!monitor754(false) && c.activated && !depth); /* pending */
            atomic_store(W(0x6c8),secondary);
            volumes[FK_VOL_STRIDE+FK_VOL_STATUS]=i==2;
            memcpy(volumes+FK_VOL_STRIDE+FK_VOL_NAME,owner ? "A:" : "B:",3);
            CHECK(!monitor754(false) && m4_status().state==FK_ACTIVE && !depth && c.activated);
        }
        unsigned count=opens;
        CHECK(count==4);
        for (unsigned i=0;i<8;++i) CHECK(!monitor754(false) && !depth && opens==count);
        transient=1;
        atomic_fetch_add(W(0x6ac),1u<<(16*(1-owner)));
        atomic_store(W(0x6c8),atomic_load(W(0x6ac)));
        CHECK(!monitor754(false) && c.activated && !c.safe_latched && !resident.scanned && atomic_load(W(4))==8);
        transient=0;
        CHECK(!monitor754(false) && resident.scanned && c.activated && !depth);
        dispatch(29,owner);
        CHECK(!monitor754(false) && !resident.in.stop && c.activated);
        dispatch(30,owner);
        CHECK(!monitor754(false) && c.activated);
        dispatch(27,owner);
        CHECK(!monitor754(false) && c.safe_latched && !depth);
    }
    for (unsigned i=0;i<3;++i) {
        reset();
        c.staging_raw=NULL;
        c.activated=1; c.telemetry.live_gen=1;
        interrupt=i==0 ? 1 : i==1 ? 10 : 0;
        if (i) c.ipu.pending=1;
        CHECK(!monitor754(true));
        CHECK(c.state==FK_FAULT_ISOLATED && c.telemetry.rollback_pending && c.ipu.gate_word&CLOSED);
        CHECK(delays==(i==0 ? 1 : i==1 ? 13 : 51));
    }
    reset();
    c.ipu.gap=1;
    CHECK(!monitor754(true) && c.state==FK_SAFE && c.ipu.gate_word==RETIRED);
    unsigned offsets[]={0x6a8,0x6ac,4,0x6d8};
    for (unsigned i=0;i<4;++i) {
        reset();
        event=offsets[i];
        int error=read_exact(&c,&fk_api,1,FK_CHUNK);
        CHECK(close_file(&c,&fk_api,1,error)==FK_CHANGED && reads==1 && closes==1);
    }
    reset();
    atomic_store(W(0x75c),1); atomic_store(W(0x6b0),1); atomic_store(W(0x758),0);
    m4_handoff(alias);
    CHECK(!atomic_load(W(0x758)) && !resident.in.stop && atomic_load(W(0x7c8)));
    puts("PASS actual resident/monitor, A/B secondary 27/insert/remove, pending, quiet heartbeat, format, active eject, bounded stop 1/13/51, 4 interrupted reads, handoff");
}
int main(void) {
    supervision();
    stage_failure();
    model[58]=1;
    model[59]=4;
    reset();
    CHECK(publish(&c,&fk_api,0) && c.telemetry.commit_count==1 && !memcmp(NC_BODY,model,FK_PAYLOAD));
    resident.in.stop=1;
    rollback(&c,&fk_api,FK_CHANGED,0,0);
    CHECK(c.safe_latched && !c.ipu.gate_word && nc_equals_rom() && c.telemetry.rollback_count==1);
    resident.in.stop=0;
    unsigned positions[]={0,FK_PAYLOAD/2,FK_PAYLOAD-1};
    for (unsigned i=0;i<3;i++) {
        reset();
        faults=1;
        damage=positions[i];
        CHECK(!publish(&c,&fk_api,0) && c.safe_latched && c.telemetry.rollback_count==1 &&
              c.telemetry.last_failure_offset==damage && !c.ipu.gate_word && nc_equals_rom());
        reset();
        faults=2;
        CHECK(!publish(&c,&fk_api,0) && c.state==FK_FAULT_ISOLATED &&
              c.telemetry.rollback_pending && !c.safe_latched && c.ipu.gate_word==CLOSED);
    }
    reset();
    c.ipu.service=1;
    CHECK(!publish(&c,&fk_api,0) && c.last_err==FK_BUSY_IPU && !c.ipu.gate_word && nc_equals_rom());
    /* Exercise the installed worker's actual backoff. A bad header lets
     * the test identify the first new validation without an NC write. */
    c.staging_raw=NULL;
    c.ipu.service=0;
    atomic_store(W(0x7cc),0);
    header_mode=1;
    for (unsigned n=4;n;--n) {
        CHECK(c.busy_backoff==n && !monitor754(false));
        CHECK(m4_status().state==FK_WAIT && m4_status().error==FK_BUSY_IPU && !depth);
    }
    CHECK(!c.busy_backoff && !monitor754(false) && c.last_err==FK_HEADER_CRC);
    CHECK(!atomic_load(W(0x7cc)) && !depth && !c.telemetry.bytes_written);
    header_mode=0;
    puts("PASS actual Busy -> four scans -> validation before startup release");
    reset();
    c.ipu.gap=1;
    CHECK(!publish(&c,&fk_api,0) && !c.telemetry.bytes_written);
    reset();
    c.ipu.gate_word=RETIRED;
    CHECK(!publish(&c,&fk_api,0) && c.ipu.gate_word==RETIRED);
    struct fk_fkb3 b;
    uint8_t fx[4096],page[4096]={0};
    CHECK(pool_bounds(0xa1702b000,4096,0xa1702b000));
    memset(page+0x750,0x5a,8);
    snapshot(fx,page,9000000,20,1,1);
    CHECK(!memcmp(fx,"FX10",4) && !fx[0x750]);
    uint32_t extension[]={0x4f52344d,2,37,36,12,1,5,8234100}, magic=0x3246324d;
    memcpy(page+0x700,&magic,4);
    memcpy(page+0x7a0,extension,sizeof extension);
    snapshot(fx,page,9000000,20,1,1);
    CHECK(!memcmp(fx+0x7a0,extension,sizeof extension) && !fx[0x750] && !fx[0x7c0]);
    snapshot(fx,page,9000000,20,1,0);
    CHECK(!fx[0x7a0]);
    base=registry[0]=(uintptr_t)&c;
    bytes=sizeof c;
    c.magic=FK_MAGIC;
    c.version=1;
    c.raw=UINTPTR_MAX;
    CHECK(fk_build_fkb3_snapshot(&b)==0x2001 && !memcmp(&b,"FKB3",4) &&
          b.version==2 && (b.flags&1) && !memcmp(b.skipped_pointer,page,8) && !b.private_area[0]);
    puts("M4 PASS gate busy/retired/gap, commit, removal, three rollback and three isolation faults, FX10 + FKB3");
}
