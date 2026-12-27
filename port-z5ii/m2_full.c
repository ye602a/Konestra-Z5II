// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#ifdef Z5_M2_FULL
#include "m2_base.h"
#include "port_worker.h"
#include "fenestra_memory.h"
#include "fenestra_resources.h"
#include "dma_card.h"
#include "bindings.h"
#include "z5_dual_slot.h"
#include "z5_safe_format_vnvm_v2.h"
#include "z5_power_status.h"
#include "z5_lang_unlock.h"
#include "z5_icon_host.h"
#include "flight.h"
#ifdef Z5_M4
#include "m4.h"
#endif

#define FN(va,t) ((t)(uintptr_t)(va))
#define W(off) ((_Atomic uint32_t *)(alias+(off)))
#define PTR(off) ((_Atomic uintptr_t *)(alias+(off)))
char z5_drive;
static uintptr_t alias;
static z5_port io;
static z5_guard *guard;
static FxPortTaskScope task;
static int32_t handles[3];
static Z5Lang lang;
static Z5IconHost icons;
static _Atomic unsigned icon_owner;
static _Alignas(8) uint8_t record[0x220]; /* serialized under card_lock */
enum { FEATURES, ERRORS, PHASE, FLAG, LANG_OK, ICON_OK, LOCKS, STEP, FLUSHES, CONFIG, SAVES, COMMIT,
       FORMAT_CALLS, FORMAT_RC, FORMAT_STEP, DIAG_COUNT };
_Atomic uint32_t z5_full_diag[DIAG_COUNT];

/* Scalar mirror only. Never publish the Port address or the native source. */
static void publish_diag(void) {
    static const uint8_t fields[]={FEATURES,ERRORS,PHASE,FLAG,LANG_OK,ICON_OK,
                                   SAVES,COMMIT,FORMAT_CALLS,FORMAT_RC,FORMAT_STEP};
    atomic_fetch_add(W(0x688),1);
    atomic_store(W(0x700),0x3246324du); /* M2F2 */
    for (unsigned i=0;i<sizeof fields;++i)
        atomic_store(W(0x704+4*i),atomic_load(&z5_full_diag[fields[i]]));
    atomic_fetch_add(W(0x688),255);
}
void z5_full_power(uint32_t valid,uint32_t status,uint32_t usb,uint32_t ac,uint32_t p4,uint32_t p5) {
    if (!alias) return;
    uint32_t values[]={valid,status,usb,ac,p4,p5};
    atomic_fetch_add(W(0x688),1);
    atomic_store(W(0x700),0x3246324du);
    for (unsigned i=0;i<6;++i) atomic_store(W(0x730+4*i),values[i]);
    atomic_fetch_add(W(0x688),255);
}

static uint64_t now_ms(void) {
    uint64_t t,f;
    __asm__ volatile("isb; mrs %0,cntpct_el0; mrs %1,cntfrq_el0":"=&r"(t),"=&r"(f));
    return f ? (t/f)*1000+(t%f)*1000/f : 0;
}
static bool same_card(void *ctx) {
    (void)ctx;
    unsigned slot=atomic_load(W(0x6a0));
    if (slot>1 || (uint32_t)z5_drive!='A'+slot || (atomic_load(W(4))&4)) return false;
    uint32_t changed=atomic_load(W(0x6ac))^atomic_load(W(0x6c8));
    return !((changed>>(16*slot))&0xffffu) && Z5_SLOT_CB[slot].present==1;
}
static bool media(void *ctx) {
    (void)ctx;
    return !(atomic_load(W(4))&4) && z5_media_ready() &&
        (uint32_t)z5_drive=='A'+atomic_load(W(0x6a0)) &&
        Z5_SLOT_CB[z5_drive-'A'].present==1 && Z5_SLOT_CB[z5_drive-'A'].mount==4;
}
static bool usable(const z5_guard *g) { return (!g || !z5_cancelled(g)) && media(NULL); }
#ifdef Z5_M3_SD
#include "m3_services.h"
#include "m3_display.h"
/* Card calls share the Safe Format/VNVM lock. RAM services never take it. */
static int32_t m3_svc_lock;
bool m3_lock(bool card) { return guard && io.lock(card ? io.card_lock : &m3_svc_lock); }
void m3_unlock(bool card) { io.unlock(card ? io.card_lock : &m3_svc_lock); }
M3Media m3_media(void) {
    return (M3Media){NULL,(atomic_load(W(0x6c8))>>(16*(z5_drive-'A')))&0xffffu,z5_drive};
}
static bool live(const M3Media *m) {
    if (m->drive!=z5_drive || !same_card(NULL) || z5_aborted() || z5_cancelled(guard) ||
        m->generation!=m3_media().generation) return false;
    return z5_state(guard)==Z5_SHUTDOWN_DRAIN || (z5_state(guard)==Z5_RUNNING && media(NULL));
}
static bool draining(void) { return z5_state(guard)==Z5_SHUTDOWN_DRAIN; }
static int32_t private_open(const M3Media *m,const char *path,uint32_t flags) {
    typedef int32_t (*Open)(const char *,unsigned,unsigned);
    if (flags==0x102u) {
        /* Native CREATE also implies EXCL. Never retry an unrelated error. */
        if (!live(m) || draining()) return -1;
        int32_t fd=FN(Z5_OPEN,Open)(path,0x002u,0);
        if (fd!=(int32_t)0x80000010u) return fd;
    }
    if (flags) {
        /* Only canonical paths from m3_private_files. Make parents lazily
         * after the write floor check. OPEN determines final accessibility. */
        char dir[128];
        for (unsigned i=0;path[i];++i) {
            if (i>=sizeof dir-1) return -1;
            if (i>11 && path[i]=='\\') {
                dir[i]=0;
                if (!live(m) || draining()) return -1;
                (void)FN(Z5_MKDIR,uint32_t (*)(const char *))(dir);
            }
            dir[i]=path[i];
        }
    }
    return live(m) && !draining() ? FN(Z5_OPEN,Open)(path,flags,0) : -1;
}
static uint32_t private_read(const M3Media *m,int32_t fd,void *dst,uint32_t n,uint32_t *got) {
    return live(m) ? z5_dma_read(fd,dst,n,got) : 1;
}
static uint32_t private_write(const M3Media *m,int32_t fd,const void *src,uint32_t n,uint32_t *put) {
    static _Alignas(64) uint8_t bounce[768]; /* serialized by io.card_lock */
    if (n>sizeof bounce) return 1;
    memcpy(bounce,src,n);
    z5_sync_range(bounce,1,(n+63u)&~63u);
    typedef uint32_t (*Write)(int32_t,const void *,uint32_t,uint32_t *,void *);
    return live(m) ? FN(Z5_WRITE,Write)(fd,bounce,n,put,NULL) : 1;
}
static uint32_t private_seek(const M3Media *m,int32_t fd,int64_t offset,uint32_t origin,uint64_t *pos) {
    /* C 1.20 seek64 returns a boolean, unlike read/write status. */
    typedef uint32_t (*Seek)(int32_t,int64_t,uint32_t,uint64_t *);
    return live(m) && FN(Z5_SEEK64,Seek)(fd,offset,origin,pos) ? 0u : 1u;
}
static uint32_t private_close(const M3Media *m,int32_t fd,bool allowed) {
    /* Never issue a stale descriptor on replacement media. */
    return allowed && live(m) ? FN(Z5_CLOSE,uint32_t (*)(int32_t))(fd) : 1;
}
const M3FileOps m3_native_files={
    .live=live,.open=private_open,.read=private_read,.write=private_write,
    .seek=private_seek,.release=private_close,.write_refused=m3_power_file_refused,.power_ctx=&m3_power,.busy=draining
};
#endif
static void *allocate(void *ctx,uint32_t n,uint32_t pool) {
    (void)ctx;
    return guard ? z5_vnvm_alloc(n,pool) : z5_general(n,pool);
}
static void release(void *ctx,void *block) {
    (void)ctx;
    FN(Z5_FREE,void (*)(void *))(block);
}
typedef uint32_t (*Close)(int32_t);
typedef int32_t (*Open)(const char *,unsigned,unsigned);
static int load(void *ctx,const z5_guard *g,const char *path,uint8_t *dst,uint32_t cap,uint32_t *actual) {
    (void)ctx;
    if (path[0]!=z5_drive || !usable(g)) return -1;
    int32_t fd=FN(Z5_OPEN,Open)(path,0,0);
    if (fd<0) return (uint32_t)fd==Z5_NO_FILE && usable(g) ? 1 : -1;
    int rc=-1;
    uint8_t extra;
    uint32_t got=0;
    if (usable(g) && !z5_dma_read(fd,dst,cap,actual) && usable(g) &&
        !z5_dma_read(fd,&extra,1,&got)) rc=got ? 2 : 0;
    return FN(Z5_CLOSE,Close)(fd) || !usable(g) ? -1 : rc;
}
static int save(void *ctx,const z5_guard *g,const char *path,const uint8_t *data,uint32_t n) {
    (void)ctx;
    char dir[]="A:\\FENESTRA\\NVM\\D6280B";
    dir[0]=z5_drive;
    if (path[0]!=z5_drive || !usable(g)) return -1;
    for (unsigned i=0;i<2;i++) {
        dir[15]=i ? '\\' : 0;
        if (!usable(g)) return -1;
        (void)FN(Z5_MKDIR,uint32_t (*)(const char *))(dir);
    }
    if (!usable(g)) return -1;
    int32_t fd=FN(Z5_OPEN,Open)(path,0x301,0);
    if (fd<0) return -1;
    typedef uint32_t (*Write)(int32_t,const void *,uint32_t,uint32_t *,void *);
    /* Only the card-locked monitor writes. Keep DMA off its 8 KiB stack. */
    static _Alignas(64) uint8_t buf[Z5_CHUNK];
    uint32_t done=0;
    while (done<n && usable(g)) {
        uint32_t count=n-done,put=0;
        if (count>Z5_CHUNK) count=Z5_CHUNK;
        memcpy(buf,data+done,count);
        z5_sync(buf,1);
        if (!usable(g) || FN(Z5_WRITE,Write)(fd,buf,count,&put,NULL) || put!=count) break;
        done+=put;
    }
    if (FN(Z5_CLOSE,Close)(fd) || done!=n || !usable(g)) return -1;
    ++z5_full_diag[SAVES];
    return 0;
}

static bool matches(const z5_entry *e,const char *s) {
    unsigned step=e->utf16le ? 2 : 1;
    for (unsigned i=0;i<e->bytes;i+=step) {
        unsigned c=e->name[i];
        if (step==2 && e->name[i+1]) return false;
        if (c>='a' && c<='z') c-=32;
        if (!*s || c!=(uint8_t)*s++) return false;
    }
    return !*s;
}
static int enumerate(const char *dir,uint32_t skip,z5_entry *out,const char *key,uint64_t *token) {
    int32_t fd=-1;
    if (*dir!=z5_drive || !usable(guard) ||
        FN(Z5_DIR_OPEN,uint32_t (*)(const char *,int32_t *))(dir,&fd) || fd<0) return -1;
    int rc=-1;
    for (unsigned i=0;i<65536 && usable(guard);++i) {
        memset(record,0,sizeof record);
        uint32_t err=FN(Z5_DIR_NEXT,uint32_t (*)(int32_t,void *))(fd,record);
        if (err==0x80000030u) { rc=1; break; }
        if (err) break;
        if (record[0x20e]&8) continue;
        z5_entry e;
        if (!z5_card_entry(record,!key,&e)) break;
        if (matches(&e,".") || matches(&e,"..")) continue;
        if (key) {
            if (!matches(&e,key)) continue;
            uint64_t sum=0;
            for (unsigned j=0;j<sizeof record;++j) sum=sum*131+record[j];
            *token=sum;
        } else {
            if (skip) { --skip; continue; }
            *out=e;
        }
        rc=0;
        break;
    }
    return FN(Z5_DIR_CLOSE,Close)(fd) || !usable(guard) ? -1 : rc;
}
static int list(void *ctx,const char *dir,uint32_t *pos,z5_entry *out) {
    (void)ctx;
    return *pos<65536 ? enumerate(dir,(*pos)++,out,NULL,NULL) : -1;
}
static int stat_entry(void *ctx,const char *path,uint64_t *token) {
    (void)ctx;
    char root[]="A:\\";
    root[0]=z5_drive;
    return path[0]==z5_drive ? enumerate(root,0,NULL,path+3,token) : -1;
}

int z5_guard_entry(uintptr_t a,uintptr_t b,uintptr_t c,uintptr_t unused,unsigned op) {
    (void)unused;
    if (!guard) return Z5_PASS;
    if (atomic_load(W(4))&4) z5_event(guard,0,true);
    else z5_event(guard,atomic_load(W(0x6a8)) ? 8 : 9,false);
    int rc=z5_dispatch(guard,(z5_op)op,a,b,c,now_ms());
    if (op<=Z5_FORMAT_MBR) {
        ++z5_full_diag[FORMAT_CALLS];
        z5_full_diag[FORMAT_RC]=(uint32_t)rc;
        z5_full_diag[FORMAT_STEP]=atomic_load(&guard->format_step);
        z5_full_diag[ERRORS]=z5_faults(guard);
        publish_diag();
    }
    return rc;
}
static bool running(void) {
    return !(atomic_load(W(4))&4) && !atomic_load(W(0x6a8));
}
static void whitelist(void) {
    atomic_store(W(0x6b8),1);
    if (running()) Z5_LANG_INIT();
    else atomic_store(W(0x6b8),0);
}
static uint32_t apply(uint32_t prop,uint32_t value) {
    return running() && usable(guard) ? Z5_LANG_SET(prop,value) : 0;
}
static void refresh(void) { if (running()) Z5_LANG_APPLY(); }
static void language(void) {
    static const Z5LangIO native={FN(0x401f8770,uint32_t (*)(uint32_t)),running,whitelist,apply,refresh};
    z5_lang_init(&lang,&native);
    lang.tail=W(0x6b8);
    char cfg[]="A:\\FENESTRA\\LANG.CFG";
    cfg[0]=z5_drive;
    uint8_t data[Z5_LANG_CFG_BYTES];
    uint32_t n=0;
    int r=load(NULL,guard,cfg,data,sizeof data,&n);
    z5_full_diag[CONFIG]=(uint32_t)r;
    if ((r==0 || r==1) && z5_lang_activate(&lang,r ? NULL : data,n) && running()) {
        z5_full_diag[FLAG]=FN(Z5_LANG_GET_VA,uint32_t (*)(uint32_t))(16);
        z5_full_diag[LANG_OK]=1;
    } else atomic_store(W(0x6b8),0);
}

static const Z5IconNative native_icons=Z5_ICON_C120;
static bool bind_icons(void) {
    const Z5IconOverride set[]={
        {0x1693,flight0,sizeof flight0},{0x169f,flight1,sizeof flight1},
        {0x16a0,flight2,sizeof flight2},{0x16a1,flight3,sizeof flight3}
    };
    return z5_icon_bind(&icons,&native_icons,set,4);
}
#ifdef Z5_M5A
#include "m5a/icons.inc"
#endif
/* Only built-in, immutable images are selectable. Wire operations are
 * 0=query, 1=set with scalar 0/1. No address crosses the owner boundary. */
FxResult z5_icon_resource(unsigned owner,uint32_t op,uint64_t *cookie,
                          const FxServiceRequest *q,FxServiceReply *a) {
#ifdef Z5_M5A
    if (op==FX_RESOURCE_ATTACH) return FX_BUSY;
#endif
    if (!cookie || !owner || !z5_full_diag[ICON_OK]) return FX_CAPABILITY;
    if (op==FX_RESOURCE_ATTACH) {
        unsigned free=0;
        if (!atomic_compare_exchange_strong(&icon_owner,&free,owner)) return FX_BUSY;
        *cookie=owner;
        return FX_OK;
    }
    if (*cookie!=owner || atomic_load(&icon_owner)!=owner) return FX_STALE;
    if (op==FX_RESOURCE_DETACH || op==FX_RESOURCE_PANIC) {
        (void)z5_icon_set_enabled(&icons.engine,false);
        *cookie=0;
        atomic_store(&icon_owner,0);
        return FX_OK;
    }
    if (op!=FX_RESOURCE_CALL || !q || !a || q->bytes || q->arg[2]>1 ||
        q->arg[3]>q->arg[2]) return FX_ARGUMENT;
    if (q->arg[2]) (void)z5_icon_set_enabled(&icons.engine,q->arg[3]!=0);
    a->value[0]=atomic_load(&icons.engine.desired)&1;
    a->value[1]=icons.engine.count;
    a->bytes=0;
    return FX_OK;
}
#ifdef Z5_M5A
int z5_icon_entry(uintptr_t,uintptr_t,uintptr_t,uintptr_t,unsigned);
static void m5_retire_icons(bool query) {
    if (!z5_full_diag[ICON_OK]) return;
    (void)z5_icon_set_enabled(&icons.engine,false);
    if (query) (void)z5_icon_before_query(&icons,Z5_POOL_B,UINT32_MAX,UINT32_MAX);
    m5_icons(false);
    uint64_t target=atomic_load(&icons.engine.desired);
    if (!(target&1) && atomic_load(&icons.engine.seen[Z5_POOL_B])==(target>>1)) {
        uintptr_t entry=(uintptr_t)z5_icon_entry;
        (void)atomic_compare_exchange_strong(PTR(0x6c0),&entry,0);
    }
}
#endif
int z5_icon_entry(uintptr_t a,uintptr_t b,uintptr_t c,uintptr_t d,unsigned op) {
#ifdef Z5_M5A
    if (!z5_full_diag[ICON_OK]) return Z5_PASS;
    if (!running()) {
        if (op==3 && (atomic_load(W(4))&4)) m5_retire_icons(true);
        return Z5_PASS;
    }
    m5_icons(true);
#else
    if (!z5_full_diag[ICON_OK] || !running()) return Z5_PASS;
#endif
    if (op==5) {
        /* Displaced clear prologue, then native body, then acknowledge. */
        FN(0x401f86f0,void (*)(uintptr_t,uintptr_t,uintptr_t,uintptr_t))(a,b,c,d);
        (void)z5_icon_after_clear(&icons);
        return 0;
    }
    if (op>=3) {
        /* No certified reservation for unrelated A nodes. Wait for clear. */
        (void)z5_icon_before_query(&icons,op==3 ? Z5_POOL_B : Z5_POOL_A,UINT32_MAX,UINT32_MAX);
        return Z5_PASS;
    }
    if (!(atomic_load(&icons.engine.desired)&1)) return Z5_PASS;
#ifdef Z5_M5A
    if (!m5_active()) return Z5_PASS;
#endif
    bool hit=op==0 ? z5_icon_by_ptr(&icons,(const int32_t *)a,(Z5IconDesc *)b) :
             op==1 ? z5_icon_mapped(&icons,(uint32_t)a,(uint32_t *)b,(const void **)c) :
                     z5_icon_direct(&icons,(int32_t)a,(uint32_t *)b,(const void **)c);
    if (!hit) return Z5_PASS;
    return 0;
}

static void disarm(void) {
    atomic_fetch_or(W(4),4);
    atomic_store(PTR(0x680),0);
    atomic_store(PTR(0x6b0),0);
    atomic_store(W(0x6b8),0);
#ifdef Z5_M5A
    m5_retire_icons(false);
#else
    atomic_store(PTR(0x6c0),0);
#endif
}
#ifdef Z5_M3_SD
/* Single mailbox. The GUI never takes a card lock and the resident
 * consumer never calls GUI code. Only the boot probe may enable VNVM. */
static _Atomic unsigned settings;
enum { REQUEST_SHIFT=8 };
#ifdef Z5_M4
/* Only a complete absence check on every mounted card can arm writes.
 * Native open rejects a four-letter extension. Inspect both directory
 * names instead, including ambiguous short aliases ending in .FLA. */
static bool allow754(void) {
    for (unsigned slot=0;slot<2;slot++) {
        if (!Z5_SLOT_CB[slot].present) continue;
        if (Z5_SLOT_CB[slot].mount!=4 || !usable(guard)) return false;
        char dir[]="A:\\FURRYKON";
        dir[0]+=slot;
        int32_t fd=-1;
        unsigned rc=FN(Z5_DIR_OPEN,uint32_t (*)(const char *,int32_t *))(dir,&fd);
        if (rc==0x80000010u) continue;
        if (rc || fd<0) return false;
        bool clear=false;
        for (unsigned i=0;i<4096 && usable(guard) && !atomic_load(W(0x6a8));i++) {
            memset(record,0,sizeof record);
            rc=FN(Z5_DIR_NEXT,uint32_t (*)(int32_t,void *))(fd,record);
            if (rc==0x80000030u) { clear=true; break; }
            if (rc || !m4_entry_clear(record)) break;
        }
        if (FN(Z5_DIR_CLOSE,Close)(fd) || !clear) return false;
    }
    return atomic_load(W(0x6ac))==atomic_load(W(0x6c8)) && same_card(NULL);
}
#include "m4_monitor.inc"
#include "m4_start.inc"
#endif

unsigned m3_settings_status(void) {
    unsigned s=atomic_load(&settings);
    if (guard && (atomic_load(&z5_full_diag[FEATURES])&Z5_SAFE_FORMAT) &&
        !z5_aborted() && !z5_cancelled(guard) && z5_state(guard)==Z5_RUNNING)
        s|=M3_FORMAT;
    return s;
}
bool m3_settings_request(unsigned marker) {
    unsigned s=atomic_load(&settings);
    if ((marker!=M3_VIRTUAL && marker!=M3_SAFE) || !(s&M3_READY) || (s&M3_PENDING))
        return false;
    unsigned next=(s&~(unsigned)(M3_FAILED|M3_LOW_POWER))|M3_PENDING|(marker<<REQUEST_SHIFT);
    return atomic_compare_exchange_strong(&settings,&s,next);
}
static bool marker_ready(const M3Media *m) {
    return running() && !atomic_load(W(0x6d8)) && live(m) && !draining();
}
static int marker_read(const M3Media *m,const char *path) {
    if (!marker_ready(m)) return -1;
    int32_t fd=FN(Z5_OPEN,Open)(path,0,0);
    if (fd==(int32_t)0x80000010u) return 0;
    return fd>=0 && live(m) && !FN(Z5_CLOSE,Close)(fd) ? 1 : -1;
}
static unsigned marker_change(unsigned s,unsigned bit) {
    char vnvm[]="A:\\FENESTRA\\VNVM.ON", safe[]="A:\\SAFE.FLG";
    char *path=bit==M3_VIRTUAL ? vnvm : safe;
    M3Media m=m3_media();
    path[0]=m.drive;
    int exists=marker_read(&m,path);
    if (exists<0 || !marker_ready(&m)) return s|M3_FAILED;
    /* A card edited out of band must not invert the displayed intention. */
    if (exists!=!!(s&bit)) return (s^bit)|M3_FAILED;
    if (m3_power_file_refused(&m3_power)) return s|M3_LOW_POWER;
    if (!marker_ready(&m)) return s|M3_FAILED;
    bool ok;
    if (exists) ok=!FN(Z5_UNLINK,uint32_t (*)(const char *))(path);
    else {
        int32_t fd=FN(Z5_OPEN,Open)(path,0x301u,0); /* CREATE_EXCLUSIVE */
        ok=fd>=0 && live(&m) && !FN(Z5_CLOSE,Close)(fd);
    }
    int after=marker_read(&m,path);
    if (after==!exists) s^=bit;
    return ok && after==!exists ? s : s|M3_FAILED;
}
static void settings_tick(void) {
    unsigned request=atomic_load(&settings);
    if (!(request&M3_PENDING)) return;
    unsigned s=request&(M3_VIRTUAL|M3_SAFE|M3_READY|M3_LOW_RAM);
    if (!running() || draining() || !m3_lock(true)) s|=M3_FAILED;
    else {
        s=marker_change(s,request>>REQUEST_SHIFT);
        m3_unlock(true);
    }
    atomic_store(&settings,s);
}
#endif

static void flush_task(void *unused) {
    (void)unused;
    unsigned errors=0;
    uint64_t async_since=0;
#ifdef Z5_M3_SD
    uint64_t last_power=now_ms();
#endif
#ifdef Z5_M4
    uint64_t last_model=0;
    /* Wait for task creation to return and the guard to be published. */
    for (unsigned i=0;!atomic_load(W(0x758));i++) {
        if (i==100 || fx_port_task_delay_ticks(1)!=FX_OK) {
            atomic_fetch_or(W(4),4);
            break;
        }
    }
    if (!(atomic_load(W(4))&4) && atomic_load(W(0x758))==1) {
        m4_first_poll();
        atomic_store(W(0x7cc),1);
    }
#endif
    while (!(atomic_load(W(4))&4)) {
        bool drain=atomic_load(W(0x6a8))==1;
        z5_event(guard,drain ? 8 : 9,false);
        unsigned active=atomic_load(W(0x6a0));
        uint32_t changed=atomic_load(W(0x6ac))^atomic_load(W(0x6c8));
        if (active>1 || ((changed>>(16*active))&0xffffu)) break;
#ifdef Z5_M3_SD
        if (!drain && now_ms()-last_power>=1000u) {
            (void)z5_power_poll_task_update(&z5_power_cache,&power_source);
            last_power=now_ms();
        }
#endif
#ifdef Z5_M3_SD
        settings_tick();
#ifdef Z5_M4
        if (drain || (atomic_load(&settings)&M3_SAFE)
#ifdef Z5_M5A
            || changed || atomic_load(W(0x6d8))
#endif
        ) {
            (void)monitor754(true);
        } else if (!changed && !atomic_load(W(0x6d8)) && now_ms()-last_model>=500 && usable(guard)) {
            (void)monitor754(false);
            last_model=now_ms();
        }
#endif
#endif
        /* Native remount can transiently fail the VFS status probe. Do not
         * re-scan either drive, start a write or release the dispatcher. */
        /* Only the async end (32) can be lost. Never expire a live 29..30
         * or clear a new synchronous start racing this sample. */
        uint32_t window=atomic_load(W(0x6d8));
        if (window==2u && usable(guard)) {
            uint64_t now=now_ms();
            if (!async_since) async_since=now;
            if ((drain || now-async_since>=15000u) &&
                atomic_compare_exchange_strong(W(0x6d8),&window,0)) {
                window=0;
                async_since=0;
            }
        } else async_since=0;
        if (window || (!usable(guard) && same_card(NULL))) {
#ifdef Z5_M4
            if (fx_port_task_delay_ticks(10)!=FX_OK) break;
#else
            (void)fx_port_task_delay_ticks(10);
#endif
            continue;
        }
        if (!drain && changed) {
#ifdef Z5_M4
            if (!io.lock(io.card_lock)) break;
#endif
            uint32_t result=FN(0x401f8780,uint32_t (*)(uintptr_t))(alias);
#ifdef Z5_M4
            io.unlock(io.card_lock);
#endif
            /* Pending leaves the old snapshot intact for the next tick. */
            if (result!=Z5_SLOT_PENDING && result!=(uint32_t)z5_drive) break;
        }
        if (!usable(guard)) {
            if (same_card(NULL)) continue;
            break;
        }
        /* Full commit returns to 40d6b11c. The immediately following
         * stop routine publishes this byte, which also inhibits the
         * background producer at 40fe6fac. Never infer it from a delay. */
        if (drain && atomic_load(W(0x6a8))==1 &&
            *(const volatile uint8_t *)0xa03d34711==1 && !(z5_faults(guard)&Z5_DATA_FAULT)) {
            z5_full_diag[COMMIT]=1;
            (void)z5_seal(guard);
        }
        z5_progress r=z5_flush_task(guard,now_ms());
        z5_full_diag[PHASE]=z5_state(guard);
        z5_full_diag[ERRORS]=z5_faults(guard);
        ++z5_full_diag[FLUSHES];
        publish_diag();
        if (r==Z5_DRAINED) {
            atomic_store(PTR(0x6b0),0);
            atomic_store(W(0x6a8),2);
            break;
        }
        errors=r==Z5_IO_ERROR ? errors+1 : 0;
        if (errors>=3) {
#ifdef Z5_M4
            if (z5_vnvm_active()) atomic_store(W(0x748),1);
#else
            /* Failed persistence must never open a path to stock writes. */
            while (!(atomic_load(W(4))&4)) (void)fx_port_task_delay_ticks(1000);
#endif
            break;
        }
        if (fx_port_task_delay_ticks(drain ? 10 : 100)!=FX_OK) break;
    }
#ifdef Z5_M4
    unsigned owner=0;
    if (!atomic_compare_exchange_strong(W(0x758),&owner,2u) && owner==1) {
#ifdef Z5_M5A
        // A pre-stop backoff leaves rollback_pending set. Keep the sole
        // supervisor alive without the card until recovery or isolation.
        while (monitor754(true))
            if (fx_port_task_delay_ticks(100)!=FX_OK) break;
#else
        (void)monitor754(true);
#endif
        atomic_store(W(0x758),2u);
    }
#endif
    if (z5_state(guard)!=Z5_RELEASED) z5_event(guard,0,true);
    z5_full_diag[PHASE]=z5_state(guard);
    z5_full_diag[ERRORS]=z5_faults(guard);
    publish_diag();
    disarm();
    (void)z5_lang_deactivate(&lang);
    FN(0x40185d98,int32_t (*)(void))();
    for (;;) (void)fx_port_task_delay_ticks(1000);
}
FxResult z5_full_start(uintptr_t base) {
    alias=base;
#ifdef Z5_M5A
    if (*(const volatile uint32_t *)0x401daaf0!=M5_BUILD) return FX_STATE;
#endif
    z5_full_diag[STEP]=1;
    if (!running() || !usable(NULL)) return FX_INTERRUPTED;
    const uint32_t descriptor[2]={2,0};
    for (unsigned i=0;i<3;i++) {
        handles[i]=FN(0x4017f8dc,int32_t (*)(const uint32_t *))(descriptor);
        if (handles[i]<1) return FX_IO;
        ++z5_full_diag[LOCKS];
    }
#ifdef Z5_M3_SD
    m3_svc_lock=FN(0x4017f8dc,int32_t (*)(const uint32_t *))(descriptor);
    if (m3_svc_lock<1) return FX_IO;
    ++z5_full_diag[LOCKS];
#endif
    z5_full_diag[STEP]=2;
    io=(z5_port){.features=Z5_SAFE_FORMAT,.drive=z5_drive,.alloc=allocate,.release=release,
        .shadow_lock=&handles[0],.allocation_lock=&handles[1],.card_lock=&handles[2],
        .media=media,.same_card=same_card,.load=load,.save=save,.stat=stat_entry,.list=list};
    z5_bind_c120(&io);
#ifdef Z5_M4
    exclusion=FN(0x4017f8dc,int32_t (*)(const uint32_t *))(descriptor);
    if (exclusion<1) return FX_IO;
    ++z5_full_diag[LOCKS];
    native_take=io.lock;
    native_drop=io.unlock;
    io.lock=take_card;
    io.unlock=drop_card;
#endif
    guard=z5_create(&io);
    if (!guard) return FX_BUDGET;
    z5_full_diag[FEATURES]=io.features;
    z5_full_diag[STEP]=3;
#ifdef Z5_M4
    enum { STACK=16384 };
#else
    enum { STACK=8192 };
#endif
    void *stack=NULL;
    FxResult r=FX_IO;
    if (!z5_boot(guard) || !running()) goto fail;
    stack=z5_general(STACK,0);
    if (!stack) { r=FX_BUDGET; goto fail; }
    z5_full_diag[STEP]=4;
    language();
    bool bound=bind_icons();
    z5_full_diag[STEP]=5;
    if (!running()) { r=FX_INTERRUPTED; goto fail; }
#ifdef Z5_M3_SD
    z5_power_cache_init(&z5_power_cache);
    (void)z5_power_poll_task_update(&z5_power_cache,&power_source);
#endif
    r=fx_port_task_start(&task,flush_task,NULL,stack,STACK);
    if (r!=FX_OK) goto fail;
    /* From here the monitor owns the guard and stack. Never free them
     * while a callback or the native task may still be running. */
    __asm__ volatile("dsb ish" ::: "memory");
    atomic_store(PTR(0x6b0),(uintptr_t)z5_guard_entry);
    if (bound) {
        z5_full_diag[ICON_OK]=1;
        atomic_store(PTR(0x6c0),(uintptr_t)z5_icon_entry);
    }
    if (atomic_load(W(4))&4) { disarm(); return FX_INTERRUPTED; }
#ifdef Z5_M4
    unsigned owner=0;
    if (!atomic_compare_exchange_strong(W(0x758),&owner,1u)) return FX_INTERRUPTED;
    /* Never allocate module/menu memory while staging is live. A timeout
     * cancels the boot, leaving cleanup exclusively to the running task. */
    for (unsigned i=0;!atomic_load(W(0x7cc));i++) {
        if (i==1500 || !running() || atomic_load(W(0x758))!=1 ||
            fx_port_task_delay_ticks(10)!=FX_OK) {
            atomic_fetch_or(W(4),4);
            return FX_INTERRUPTED;
        }
    }
    if (!m4_settle()) return FX_INTERRUPTED;
#endif
    z5_full_diag[STEP]=6;
    publish_diag();
    return FX_OK;
fail:
    disarm();
    if (stack) {
        (void)z5_lang_deactivate(&lang);
        release(NULL,stack);
    }
    z5_dispose(guard);
    guard=NULL;
    return r;
}

bool z5_vnvm_active(void) {
    return (atomic_load(&z5_full_diag[FEATURES])&Z5_VNVM)!=0;
}

void z5_full_post_menu(void) {
    char path[]="A:\\FENESTRA\\VNVM.ON";
    path[0]=z5_drive;
    if (!running() || !usable(guard) || !io.lock(io.card_lock)) return;
    int32_t fd=FN(Z5_OPEN,Open)(path,0,0);
#ifdef Z5_M3_SD
    /* The boot resolver already excludes all supported SAFE aliases. */
    unsigned initial=fd==(int32_t)0x80000010u ? M3_READY : M3_FAILED;
#endif
    if (fd>=0 && !FN(Z5_CLOSE,Close)(fd) && running() && usable(guard)) {
        uint32_t reserve=Z5_SCRATCH+z5_specs[4].bytes+z5_specs[9].bytes+3*128u;
#ifdef Z5_M3_SD
        /* Guaranteed shutdown shadows plus two scene buffers and 32 KiB RAM
         * services. Optional blocks use the same floor on each lazy claim. */
        initial=M3_READY|M3_VIRTUAL;
        reserve+=Z5_SCENE_BYTES+128u;
        reserve+=M3_MEMORY_BYTES+M3_MEMORY_HANDLES*128u;
#ifdef Z5_M4
        /* Native startup clients contend with the first scene long after
         * model staging is freed. Keep a separate 1 MiB admission margin.
         * This is additive to both shadows and all existing M3 reserves. */
        reserve+=1048576u;
        atomic_store(W(0x778),z5_pool_remaining());
        atomic_store(W(0x77c),reserve);
#endif
        if (z5_pool_remaining()<z5_vnvm_floor()+reserve) initial|=M3_LOW_RAM;
#endif
        if (z5_pool_remaining()>=z5_vnvm_floor()+reserve && z5_enable_vnvm(guard))
            z5_full_diag[FEATURES]=Z5_SAFE_FORMAT|Z5_VNVM;
    }
#ifdef Z5_M3_SD
    atomic_store(&settings,initial);
#ifdef Z5_M4
    if (initial&M3_READY) atomic_store(W(0x75c),1);
#endif
#endif
    io.unlock(io.card_lock);
    publish_diag();
}
#endif
