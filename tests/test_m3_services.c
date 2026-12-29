// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "m2_base.h"
#include "m3_services.h"
#include "m3_status.h"
#include "fenestra_extensions.h"
#include "fenestra_module_bus.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr,"line %d %s\n",__LINE__,#x); return 1; } } while (0)
Z5Package z5_packages[Z5_MODULES];
Z5PowerCache z5_power_cache;
static unsigned locked,card_locks,ram_locks,closes,drops,opens,flags_seen[4],charge;
static bool present=true,cancel,aborted,eject_on_open;
static uint64_t now,last_power,icon_cookie;
static int32_t first;
static unsigned phase,guard;
enum { Z5_RUNNING, Z5_SHUTDOWN_DRAIN, ICON_OK=0 };
static unsigned z5_full_diag[]={1};
static _Atomic unsigned icon_owner;
static struct { Z5IconEngine engine; } icons;
char z5_drive='A';
bool m3_lock(bool card) {
    if (locked) abort();
    if (card) ++card_locks; else ++ram_locks;
    locked=1+card;
    return true;
}
void m3_unlock(bool card) { if (locked!=1u+card) abort(); locked=0; }
M3Media m3_media(void) { return (M3Media){NULL,7,'A'}; }
static bool same_card(void *ctx) { (void)ctx; return present; }
static bool media(void *ctx) { return same_card(ctx) && !phase; }
static bool z5_aborted(void) { return aborted; }
static bool z5_cancelled(unsigned g) { (void)g; return cancel; }
static unsigned z5_state(unsigned g) { (void)g; return phase; }
static uint32_t make_dir(const char *p) { (void)p; return 0; }
static int32_t native_open(const char *p,unsigned flags,unsigned attr) {
    if (locked!=2 || attr || strcmp(p,"A:\\FENESTRA\\DATA\\probe\\CHECK.BIN") || opens>=4) abort();
    flags_seen[opens++]=flags;
    if (eject_on_open) present=false;
    return opens==1 ? first : 9;
}
static uint32_t release_fd(const M3Media *m,int32_t fd,bool valid) {
    if (!m || locked!=2 || fd!=9) abort();
    if (valid) ++closes; else ++drops;
    return 0;
}
#define FN(name,type) ((type)name)
#define Z5_OPEN native_open
#define Z5_MKDIR make_dir
#define W(n) (&window)
#define Z5_NO_FILE UINT32_C(0x80000010)
enum { Z5_COUNT=10 };
void z5_path(char path[32],unsigned i,unsigned slot);
static _Atomic unsigned window;
static unsigned removals,remove_error,interrupt_remove;
static uint32_t mock_unlink(const char *path) {
    if (locked!=2 || strcmp(path,"A:\\FENESTRA\\DATA\\probe\\CHECK.BIN")) abort();
    ++removals;
    if (interrupt_remove) window=1;
    return remove_error;
}
#define Z5_UNLINK mock_unlink
#define Z5_FREE free
typedef struct { FxPlatformOwner owner; unsigned owner_id,index; bool output_mismatch,scene_submit; } Worker;
static unsigned detached;
static void scene_detach(unsigned i) { if (i) abort(); ++detached; }
bool z5_icon_set_enabled(Z5IconEngine *engine,bool on) { atomic_store(&engine->desired,on); return true; }
static uint64_t now_ms(void) { return now; }
static unsigned source_mode,ac,p4,p5;
static void info(void *c,Z5RawPowerInfo140 *out) {
    if (locked || c) abort();
    out->valid=1;
    out->usb_charge_state=source_mode;
    out->ac_power=ac;
    out->slot[0].charge_pct=charge;
}
static void status(void *c,uint32_t *s) { (void)c; *s=Z5_BATT_OK; }
static bool temp(void *c,int32_t *s) { (void)c; (void)s; return false; }
static uint32_t prop(void *c,uint32_t id) { (void)c; return id==0x4f00 ? p4 : p5; }
const Z5PowerSource power_source={NULL,info,status,temp,prop};
void z5_full_power(uint32_t a,uint32_t b,uint32_t c,uint32_t d,uint32_t e,uint32_t f) {
    (void)a;(void)b;(void)c;(void)d;(void)e;(void)f;
}
static unsigned sleeps, paced;
#define z5_trace_epoch(x) ((void)(x))
static bool cancelled(Worker *w) { return !w; }
static int z5_menu_pending(void) { return 0; }
bool z5_wake(unsigned index) { (void)index; return false; }
static uint64_t clock_ms(void) { return now; }
static FxResult fx_port_task_delay_ticks(unsigned ticks) {
    if (ticks==33 && !locked) { ++paced; return FX_OK; }
    if (ticks!=5 || locked || ++sleeps>10) abort();
    now+=ticks;
    return FX_OK;
}
#include "native.h"
const M3FileOps m3_native_files={.live=live,.open=private_open,.release=release_fd,.busy=draining};
FxResult fx_platform_stop(FxPlatformOwner *o,uint32_t panic) {
    if (!panic || locked) abort();
    return z5_icon_resource(o->owner,FX_RESOURCE_PANIC,&icon_cookie,NULL,NULL);
}
void *z5_general(unsigned n,unsigned pool) { return pool ? NULL : malloc(n); }

static FxPlatformOwner owners[4];
static FxServiceReply a;
static uint64_t cookies[4];
static FxResult call(unsigned id,const char *name,unsigned cmd,uint64_t arg,
                     const void *data,unsigned n) {
    FxServiceRequest q={.arg={FX_BIND_CALL,0,cmd,arg},.bytes=n};
    if (n) memcpy(q.data,data,n);
    a=(FxServiceReply){0};
    return m3_resource(&owners[id],name,FX_RESOURCE_CALL,&cookies[id],&q,&a,100);
}
static FxResult attach(unsigned id,const char *name) {
    return m3_resource(&owners[id],name,FX_RESOURCE_ATTACH,&cookies[id],NULL,NULL,0);
}
static bool valid_report;
bool m3_read_pool(unsigned i,M3Pool *p) {
    if (i || locked!=1) abort();
    *p=(M3Pool){10000000,8500000,8200000};
    return valid_report;
}
int main(void) {
    const char *mem="core.memory",*bus="core.services",*time="core.time";
    FxMemoryRequest req={.bytes=16384};
    for (unsigned i=1;i<=3;++i) {
        owners[i].owner=i;
        owners[i].generation=1;
        owners[i].capabilities=0x370000;
        CHECK(attach(i,mem)==FX_OK);
    }
    CHECK(call(1,mem,FX_MEMORY_ALLOCATE,0,&req,sizeof req)==FX_OK && !a.value[1]);
    FxMemoryRequest read={a.value[0],4,16380};
    CHECK(call(1,mem,FX_MEMORY_READ,0,&read,sizeof read)==FX_OK && a.bytes==4 && !memcmp(a.data,"\0\0\0\0",4));
    CHECK(call(2,mem,FX_MEMORY_READ,0,&read,sizeof read)==FX_STALE);
    read.offset=UINT32_MAX;
    CHECK(call(1,mem,FX_MEMORY_READ,0,&read,sizeof read)==FX_BOUNDS);
    CHECK(call(1,mem,FX_MEMORY_ALLOCATE,0,&req,sizeof req)==FX_BUDGET);
    CHECK(call(2,mem,FX_MEMORY_COPY_ALLOCATE,1,&req,sizeof req)==FX_OK && !a.value[1]);
    CHECK(call(3,mem,FX_MEMORY_ALLOCATE,0,&req,sizeof req)==FX_BUDGET);
    CHECK(m3_cleanup(2)==FX_OK);
    CHECK(call(3,mem,FX_MEMORY_ALLOCATE,0,&req,sizeof req)==FX_OK);
    const char *stats=PORT_MEMORY_SERVICE;
    CHECK(attach(1,stats)==FX_OK);
    CHECK(call(1,stats,PORT_MEMORY_QUERY,0,NULL,0)==FX_IO);
    valid_report=true;
    CHECK(call(1,stats,PORT_MEMORY_QUERY,1,NULL,0)==FX_ARGUMENT);
    CHECK(call(1,stats,PORT_MEMORY_BORROW,0,NULL,0)==FX_CAPABILITY);
    CHECK(call(1,stats,PORT_MEMORY_RETURN,0,NULL,0)==FX_CAPABILITY);
    CHECK(call(1,stats,PORT_MEMORY_QUERY,0,NULL,0)==FX_OK && a.bytes==32 &&
          a.value[0]==10000000 && a.value[1]==8500000 && a.value[2]==8200000);
    CHECK(attach(1,bus)==FX_OK && attach(2,bus)==FX_OK);
    FxEndpointRequest bad_name={.name="example~1",.version=1};
    CHECK(call(1,bus,FX_BUS_PUBLISH,0,&bad_name,sizeof bad_name)==FX_ARGUMENT);
    FxEndpointRequest ep={.name="example.channel",.version=1};
    CHECK(call(1,bus,FX_BUS_PUBLISH,0,&ep,sizeof ep)==FX_OK);
    uint64_t token=a.value[0];
    CHECK(call(2,bus,FX_BUS_PUBLISH,0,&ep,sizeof ep)==FX_BUSY);
    CHECK(call(2,bus,FX_BUS_LOOKUP,0,&ep,sizeof ep)==FX_OK && a.value[0]==token);
    FxModuleMessage msg={.endpoint=token,.sender=42,.bytes=1,.data={12,34}};
    CHECK(call(2,bus,FX_BUS_SEND,0,&msg,sizeof msg)==FX_OK && m3_wake(0,100));
    CHECK(call(2,bus,FX_BUS_SEND,0,&msg,sizeof msg)==FX_OK);
    CHECK(call(2,bus,FX_BUS_SEND,0,&msg,sizeof msg)==FX_BUSY);
    CHECK(call(2,bus,FX_BUS_POLL,0,&msg,sizeof msg)==FX_CAPABILITY);
    CHECK(call(1,bus,FX_BUS_POLL,0,&msg,sizeof msg)==FX_OK && a.bytes==sizeof msg);
    memcpy(&msg,a.data,sizeof msg);
    CHECK(msg.sender==2 && msg.generation==1 && msg.data[0]==12 && msg.data[1]==0);
    CHECK(call(1,bus,FX_BUS_REMOVE,0,&msg,sizeof msg)==FX_OK);
    CHECK(call(2,bus,FX_BUS_SEND,0,&msg,sizeof msg)==FX_STALE);
    CHECK(attach(3,time)==FX_OK && call(3,time,FX_TIME_CREATE,0,NULL,0)==FX_OK);
    FxTimerRequest timer={a.value[0],110,10};
    CHECK(call(3,time,FX_TIME_ARM,0,&timer,sizeof timer)==FX_OK);
    z5_packages[2].pinned_fk=true;
    CHECK(deadline(0)==5000 && deadline(2)==60000);
    CHECK(miss_loop(FX_CAPABILITY,false)==FX_TIMEOUT && sleeps==7);
    CHECK(miss_loop(FX_STATE,true)==FX_OK && sleeps==7);
    CHECK(scene_pace(FX_STATE,false)==FX_EMPTY && !paced);
    CHECK(scene_pace(FX_STATE,true)==FX_OK && paced==1);
    CHECK(scene_pace(FX_BUSY,true)==FX_OK && paced==2);
    CHECK(!m3_wake(2,109) && m3_wake(2,135));
    CHECK(call(3,time,FX_TIME_POLL,timer.token,NULL,0)==FX_OK);
    FxTimerInfo t;
    memcpy(&t,a.data,sizeof t);
    CHECK(t.expirations==3 && t.deadline_ms==140 && t.armed);
    Worker timer_owner={.index=2};
    now=135;
    CHECK(pacing(&timer_owner)==FX_OK && sleeps==8);
    CHECK(pacing(&timer_owner)==FX_OK && sleeps==10);
    CHECK(call(3,time,FX_TIME_CANCEL,timer.token,NULL,0)==FX_OK && !m3_wake(2,160));
    CHECK(call(3,time,FX_TIME_RELEASE,timer.token,NULL,0)==FX_OK);
    CHECK(call(3,time,FX_TIME_POLL,timer.token,NULL,0)==FX_STALE);
    for (unsigned i=1;i<=3;++i) CHECK(m3_cleanup(i)==FX_OK);
    CHECK(!locked && ram_locks && !card_locks);
    const char *card="card.files";
    strcpy(z5_packages[0].id,"probe");
    FxFileRequest file={.name="CHECK.BIN",.mode=FX_FILE_READ_WRITE};
    CHECK(attach(1,card)==FX_OK);
    first=9;
    CHECK(call(1,card,FX_FILE_OPEN,0,&file,sizeof file)==FX_OK && opens==1 && flags_seen[0]==2);
    uint64_t h=a.value[0];
    phase=Z5_SHUTDOWN_DRAIN;
    CHECK(call(1,card,FX_FILE_CLOSE,h,NULL,0)==FX_BUSY && !closes && !drops);
    phase=Z5_RUNNING;
    CHECK(call(1,card,FX_FILE_CLOSE,h,NULL,0)==FX_OK && closes==1);
    opens=0; first=(int32_t)0x80000002u;
    CHECK(call(1,card,FX_FILE_OPEN,0,&file,sizeof file)==FX_IO && opens==1 && flags_seen[0]==2);
    opens=0; file.mode=FX_FILE_CREATE_EXCLUSIVE;
    CHECK(call(1,card,FX_FILE_OPEN,0,&file,sizeof file)==FX_IO && opens==1 && flags_seen[0]==0x101);
    CHECK(!m3_journal_path("A:\\FENESTRA\\DATA\\probe\\CHECK.BIN"));
    FxFileRequest invalid={.name="a~1",.mode=FX_FILE_WRITE_TRUNCATE};
    CHECK(call(1,card,FX_FILE_OPEN,0,&invalid,sizeof invalid)==FX_ARGUMENT && !removals);
    file.mode=FX_FILE_WRITE_TRUNCATE;
    opens=0;
    remove_error=0x80000007u;
    CHECK(call(1,card,FX_FILE_OPEN,0,&file,sizeof file)==FX_IO && !opens &&
          a.value[3]==remove_error && removals==1);
    remove_error=7;
    CHECK(call(1,card,FX_FILE_OPEN,0,&file,sizeof file)==FX_IO && !opens &&
          a.value[3]==UINT32_MAX && removals==2);
    remove_error=0;
    interrupt_remove=1;
    CHECK(call(1,card,FX_FILE_OPEN,0,&file,sizeof file)==FX_IO && !opens && removals==3);
    interrupt_remove=window=0;
    for (unsigned i=0;i<2;i++) {
        remove_error=i ? Z5_NO_FILE:0;
        first=9;
        opens=0;
        CHECK(call(1,card,FX_FILE_OPEN,0,&file,sizeof file)==FX_OK && opens==1 &&
              flags_seen[0]==0x101 && removals==i+4);
        CHECK(call(1,card,FX_FILE_CLOSE,a.value[0],NULL,0)==FX_OK);
    }
    CHECK(closes==3);
    opens=0; first=(int32_t)0x80000010u; file.mode=FX_FILE_READ_WRITE;
    CHECK(call(1,card,FX_FILE_OPEN,0,&file,sizeof file)==FX_OK && opens==2 &&
          flags_seen[0]==2 && flags_seen[1]==0x102);
    phase=Z5_SHUTDOWN_DRAIN; aborted=true;
    CHECK(call(1,card,FX_FILE_CLOSE,a.value[0],NULL,0)==FX_INTERRUPTED && drops==1 && closes==3);
    CHECK(m3_resource(&owners[1],card,FX_RESOURCE_DETACH,&cookies[1],NULL,NULL,0)==FX_OK);
    CHECK(m3_cleanup(1)==FX_OK);
    aborted=false;
    CHECK(attach(1,card)==FX_BUSY);
    phase=Z5_RUNNING;
    CHECK(attach(1,card)==FX_OK);
    opens=0; eject_on_open=true;
    CHECK(call(1,card,FX_FILE_OPEN,0,&file,sizeof file)==FX_INTERRUPTED && opens==1);
    CHECK(m3_cleanup(1)==FX_OK && card_locks);
    present=true; eject_on_open=false;
    CHECK(attach(1,card)==FX_OK);
    opens=0; first=9;
    CHECK(call(1,card,FX_FILE_OPEN,0,&file,sizeof file)==FX_OK);
    present=false;
    CHECK(call(1,card,FX_FILE_QUERY,0,NULL,0)==FX_INTERRUPTED && drops==2 && closes==3);
    CHECK(m3_cleanup(1)==FX_OK);
    charge=60; start_power();
    CHECK(attach(2,"camera.power.status")==FX_OK);
    CHECK(call(2,"camera.power.status",1,0,NULL,0)==FX_OK && a.bytes==32 && a.data[12]==60);
    charge=42; now=999; tick_power(false);
    CHECK(atomic_load(&z5_power_cache.sequence)==2);
    now=1000; tick_power(false);
    CHECK(call(2,"camera.power.status",1,0,NULL,0)==FX_OK && a.data[12]==42);
    PortPowerFloor floor_request={45,0};
    CHECK(call(2,"camera.power.status",PORT_POWER_FLOOR,0,&floor_request,sizeof floor_request)==FX_OK);
    const struct { unsigned mode,ac,p4,p5; bool external; } cases[]={
        {1,0,0,0,false}, {3,0,0,0,true}, {4,0,0,0,true}, {1,1,0,0,true},
        {1,0,1,0,true}, {1,0,0,1,true}, {1,0,0,0,false}, {0,0,0,0,false}
    };
    for (unsigned i=0;i<sizeof cases/sizeof *cases;i++) {
        source_mode=cases[i].mode; ac=cases[i].ac; p4=cases[i].p4; p5=cases[i].p5;
        now+=1000;
        tick_power(false);
        bool ext=cases[i].external;
        Z5PowerSnapshotV1 snapshot;
        Z5External supply;
        CHECK(z5_power_read_local(&z5_power_cache,&snapshot,&supply));
        CHECK(supply.known && supply.active==ext);
        CHECK(call(2,"camera.power.status",PORT_POWER_READ,0,NULL,0)==FX_OK);
        PortPowerInfo sample;
        memcpy(&sample,a.data,sizeof sample);
        CHECK(sample.source==(ext ? PORT_POWER_EXTERNAL : PORT_POWER_BATTERY));
        CHECK(sample.percent==(ext ? PORT_POWER_NO_PERCENT : 42));
        CHECK(sample.floor==45 && !!(sample.flags&PORT_POWER_HOLD_FILES)==!ext);
        CHECK(m3_power_file_refused(&m3_power)==!ext);
    }
    CHECK(m3_cleanup(2)==FX_OK);
    Worker w={.owner={.owner=1},.owner_id=1};
    CHECK(z5_icon_resource(1,FX_RESOURCE_ATTACH,&icon_cookie,NULL,NULL)==FX_OK);
    CHECK(stop_worker(&w,FX_TIMEOUT)==FX_TIMEOUT && detached==1 && !icon_cookie);
    CHECK(z5_icon_resource(2,FX_RESOURCE_ATTACH,&icon_cookie,NULL,NULL)==FX_OK);
    CHECK(stop_worker(&w,FX_TIMEOUT)==FX_TIMEOUT && icon_cookie==2 && !locked);
    puts("PASS RW/exclusive, abort/eject, cancel drain, split locks, headless power, panic cleanup");
    puts("PASS owner/global caps, copy-only handles, endpoint isolation, queue bounds, timers, cleanup");
    return 0;
}
