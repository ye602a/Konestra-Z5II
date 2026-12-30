// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "../z5_atomic.h"
/* The Port owns every policy. The fixed veneers never execute SD code
 * before release publication. No runtime code editor or host mailbox. */
#include "routes.h"
#define V050_PUBLISH_OWNER
#include "publish.h"
#include "health.h"
#include "zsp/ui.h"
#include "slim_keys.h"
/* Keep pass-through register arguments intact. All decisions and saved
 * registers are in the PIE, including the return to the relocated word. */
#define FORMAT_ROUTE(name,op,stock) \
".global " #name "\n" #name ":\n" \
"stp x29,x30,[sp,#-80]!\n" \
"stp x0,x1,[sp,#16]\nstp x2,x3,[sp,#32]\n" \
"stp x4,x5,[sp,#48]\nstp x6,x7,[sp,#64]\n" \
"mov w4,#" #op "\nbl z5_guard_entry\n" \
"ldp x6,x7,[sp,#64]\nldp x4,x5,[sp,#48]\nldp x2,x3,[sp,#32]\n" \
"cmn w0,#1\nb.ne 1f\nldp x0,x1,[sp,#16]\nldp x29,x30,[sp],#80\n" \
"mov x16,#" #stock "\nmovk x16,#0x401f,lsl #16\nbr x16\n" \
"1: ldp x29,x30,[sp],#80\nret\n"
extern void v050_format(void),v050_format_mbr(void),v050_language(void);
__asm__(
".text\n"
FORMAT_ROUTE(v050_format,0,0x80a0)
FORMAT_ROUTE(v050_format_mbr,1,0x80e0)
".global v050_language\nv050_language:\n"
"cmp w0,#16\nb.ne 1f\nmov w0,#1\nret\n"
"1: mov x16,#0x8120\nmovk x16,#0x401f,lsl #16\nbr x16\n"
".global v050_probe\nv050_probe:\n"
"stp x19,x30,[sp,#-16]!\nmov x19,x0\nadd x0,x19,#0x12c\nmov w2,#36\n"
"mov x16,#0x8140\nmovk x16,#0x401f,lsl #16\nblr x16\n"
"ldp x19,x30,[sp],#16\nret\n");

struct {
    _Atomic unsigned prepared, live, stopped, language, angle, menu_tail, languages, flag;
    _Atomic unsigned pending, ack, busy, restored, video_count, generation, menu_down, stop;
    _Atomic uintptr_t stage;
    uint8_t model_sha[32], readback_sha[32];
    _Atomic unsigned ptp, slider_off, slider_on, help, slider_state, origin, ready_tail;
    uint8_t probe[36];
    _Atomic unsigned offset, bytes, chunk, received;
    _Atomic unsigned rescans, recovered, cleanup, cleanup_errors, owner_changes;
#ifdef Z5_V052
    _Atomic unsigned wakes;
#endif
} slim;
ZspLog zsp_log;
struct zsp_catalog zsp_items;
/* Compare the owner's half of live SysC counters with the immutable
 * boot generation. A peer re-scan updates 0x6c8, never this reference. */
static unsigned accepted;
bool v050_running(void) { return running() && !atomic_load(&slim.stop); }
static bool owner_live(void) {
    return v050_generation(atomic_load(W(0x6a0)),atomic_load(W(0x6ac)),accepted) &&
           same_card(NULL);
}
static bool ticket(void) {
    return running() && !atomic_load(&slim.stop) && atomic_load(&slim.live)==1 &&
        !atomic_load(&format_requested) && !(atomic_load(&settings)&M3_SAFE) &&
        !atomic_load(W(0x6d8)) && owner_live() && usable(guard) &&
        z5_state(guard)==Z5_RUNNING && !atomic_load(&zsp_log.revoked);
}
FxResult z5_icon_resource(unsigned owner,uint32_t op,uint64_t *cookie,
                          const FxServiceRequest *q,FxServiceReply *a) {
    (void)owner; (void)op; (void)cookie; (void)q; (void)a;
    return FX_CAPABILITY;
}
/* Replace only the BL that copies the video tkhd's 36 bytes. Do not change
 * the input stack matrix or the matrices of mvhd, audio and timecode. */
uintptr_t v050_copy(uint8_t *dst,const uint8_t *src,unsigned n,const uint8_t *ctx) {
    typedef uintptr_t (*Copy)(uint8_t *,const uint8_t *,unsigned);
    uint8_t m[36], id[36];
    unsigned angle=atomic_load(&slim.angle);
    bool installed=atomic_load(&slim.live)==1 && running() && !atomic_load(&slim.stop);
    if (installed && n==36 && dst==ctx+0x12c && zsp_equal(ctx+0xfc,"\0\0\0\134tkhd",8) &&
        v050_matrix(id,0,1,1) && zsp_equal(id,src,n) &&
        v050_matrix(m,angle,*(const uint32_t *)(ctx+0x518),*(const uint32_t *)(ctx+0x51c))) {
        src=m;
        z5_add(&slim.video_count,1);
    }
    return FN(0x40ce6680,Copy)(dst,src,n);
}
unsigned v050_slider(unsigned value) {
    _Alignas(16) uint8_t holder[0x130]={0};
    uint32_t icon[64]={0};
    uintptr_t obj=(uintptr_t)icon;
    memcpy(holder+0x120,&obj,sizeof obj);
    FN(0x4051d61c,void (*)(void *,unsigned))(holder,value);
    unsigned id=(value&1) ? 0x1259 : 0x125b;
    if (icon[2]!=id || icon[52]!=id || icon[53]!=id+1 || icon[54]!=id+1 ||
        icon[55]!=id || icon[56]) return 0;
    atomic_store(&slim.slider_state,id);
    return id;
}
unsigned v050_help(void *ctx) {
    (void)ctx;
    if (!running() || atomic_load(&slim.live)!=1) return 0;
    z5_add(&slim.help,1);
    return 1;
}
unsigned v050_help_visible(void) { return atomic_load(&slim.help)&1; }
#ifdef Z5_DEV
static bool test_lookup(void) {
    typedef const uintptr_t *(*Lookup)(unsigned);
    typedef int (*Check)(const void *,const void *);
    const uintptr_t *d=FN(0x40803f68,Lookup)(0x94f0);
    if ((uintptr_t)d<0x401f8000 || (uintptr_t)d>0x401fd000-64 ||
        d[0]!=0x1000094f0ull || d[5]<0x401f8000 || d[5]>=0x401fd000 ||
        d[6]<0x401f8000 || d[6]>=0x401fd000) return false;
    uint32_t request[]={16,0x94f00001,1,0x46583130};
    if (((Check)d[5])(d,request)!=1) return false;
    request[3]++;
    if (((Check)d[5])(d,request)!=1) return false;
    slim.ptp=0x94f0;
    return true;
}
#endif
#ifdef Z5_V060
#include "emulora_2a.h"
#include "../v060/v060_runtime.h"
static bool v060_e1_is_armed(void);
static bool v060_e1_route(uintptr_t,uintptr_t,unsigned);
static unsigned v060_bind(void);
static bool v060_pc_owned(unsigned);
static unsigned pc_original(unsigned);
static void v060_sync_gates(void);
static void v060_cfg_restore_all(unsigned *mode_io);
static int  v060_cfg_step_action(unsigned action, unsigned *mode_io, EmuOptions *v_io);
static bool v060_cfg_save_ux2(unsigned mode, bool *committed);
static bool v060_cfg_save_extra(bool *committed);
static bool v060_boot_init(void);
static void v060_boot_mount_font(void);
static void v060_du1_tick_1hz(void);
static void v060_supervisor_tick(void);
static void v060_pause_standby(void);
static bool v060_rearm_after_wake(void);
static void v060_shutdown_retire(void);
#endif
#ifdef Z5_WAVE1
#include "wave.inc"
#endif
#ifdef Z5_V052
static bool af_install(void);
#endif
static bool configure(void) {
    accepted=(unsigned)m3_media().generation;
    char lang[]="A:\\FENESTRA\\LANG.CFG", video[]="A:\\FENESTRA\\VORIENT.CFG";
    lang[0]=video[0]=z5_drive;
    uint8_t data[Z5_LANG_CFG_BYTES];
    uint32_t n=0, value=0;
    int r=load(NULL,guard,lang,data,sizeof data,&n);
    /* Explicit CRC-checked request only. Do not persist a camera property. */
    slim.language=!r && z5_lang_decode(data,n,&value);
    r=load(NULL,guard,video,data,sizeof data,&n);
    slim.angle=r ? UINT32_MAX:v050_angle(data,n);
    slim.origin=z5_pool_remaining();
    atomic_store(&slim.prepared,1);
    atomic_store(&slim.live,1);
    if (!ticket()) return false;
    atomic_store(W(0x750),1);
#ifdef Z5_V052
    if (!af_install()) return false;
#endif
#ifdef Z5_V060
    if (!v060_boot_init()) return false;
#endif
#if defined(Z5_WAVE1) && !defined(Z5_V052)
    /* Read only. The GUI publishes both routes after it owns the pages. */
    ux_restore_cfg();
    if (!ticket()) return false;
#endif
    if (slim.language) {
        if (!v050_arm(PTR(0x6b8),(uintptr_t)v050_language)) return false;
        Z5_LANG_INIT();
        slim.flag=FN(Z5_LANG_GET_VA,uint32_t (*)(uint32_t))(16);
        for (unsigned i=0;i<36;i++) if (z5_lang_mapped(i)) z5_add(&slim.languages,1);
        if (slim.flag!=1 || slim.languages!=29) return false;
    }
#ifdef Z5_DEV
    if (!test_lookup()) return false;
#endif
    slim.slider_off=v050_slider(0);
    slim.slider_on=v050_slider(1);
    if (!slim.slider_on || !slim.slider_off) return false;
    if (slim.angle!=UINT32_MAX) {
        if (!v050_arm(PTR(V050_VIDEO),(uintptr_t)v050_copy)) return false;
        /* Exercise the installed C120 BL target and the native copy routine
         * with an isolated video context. No encoder or movie is started. */
        _Alignas(16) uint8_t ctx[0x520]={0};
        memcpy(ctx+0xfc,"\0\0\0\134tkhd",8);
        uint32_t size[]={1920,1080};
        memcpy(ctx+0x518,size,sizeof size);
        uint8_t matrix[36];
        (void)v050_matrix(matrix,0,1920,1080);
        extern void v050_probe(void *,void *);
        uint32_t word=*(const volatile uint32_t *)0x40cf2304;
        if (word!=(0x94000000u|(((0x401f8140u-0x40cf2304u)>>2)&0x03ffffffu))) return false;
        v050_probe(ctx,matrix);
        memcpy(slim.probe,ctx+0x12c,36);
        if (slim.video_count!=1) return false;
    }
    return ticket();
}

#ifdef Z5_V060
/* Only flush_task starts AF transactions, after menu publication. */
static uint64_t cold_until, shell_settle_until;
static bool cold_expired(void) { return cold_until && now_ms()>=cold_until; }
static bool v060_e1_pending(void);
#endif
struct file { int fd; };
static bool exact(void *ptr,uint8_t *dst,unsigned n) {
    struct file *f=ptr;
    uint32_t got=0;
    while (n) {
#ifdef Z5_V060
        if (cold_expired()) return false;
#endif
        if (!ticket() || z5_dma_read(f->fd,dst,n,&got) || !got || got>n || !ticket()) return false;
        dst+=got;
        n-=got;
    }
    return true;
}
static bool finish_file(void *ptr) {
    struct file *f=ptr;
    unsigned n=1;
    uint8_t extra;
    bool end=ticket() && !z5_dma_read(f->fd,&extra,1,&n) && !n;
    return same_card(NULL) && !FN(Z5_CLOSE,Close)(f->fd) && end && ticket();
}
static enum zsp_result open_subject(void *ptr,const char *name,struct zsp_reader *in) {
    struct file *f=ptr;
    char path[40]="A:\\";
    path[0]=z5_drive;
    for (unsigned i=0;name[i];i++) {
        if (i>=sizeof path-4) return Z_FORMAT;
        path[i+3]=name[i]=='/' ? '\\' : name[i];
    }
    if (!ticket()) return Z_CANCELED;
    f->fd=FN(Z5_OPEN,Open)(path,0,0);
    if (f->fd<0) return (uint32_t)f->fd==Z5_NO_FILE ? Z_ABSENT:Z_IO;
    M3Media card=m3_media();
    uint64_t n=0,pos=1;
    if (private_seek(&card,f->fd,0,FX_SEEK_END,&n) ||
        private_seek(&card,f->fd,0,FX_SEEK_SET,&pos) || pos) {
        if (same_card(NULL)) (void)FN(Z5_CLOSE,Close)(f->fd);
        return Z_IO;
    }
    *in=(struct zsp_reader){f,n,exact};
    return Z_OK;
}
static enum zsp_result load_slot(struct zsp_work *work,unsigned slot) {
    struct file file;
    struct zsp_fs fs={&file,open_subject,finish_file};
    const struct zsp_base ref={(const uint8_t *)0x425f00b0,(const uint8_t *)0x41f7e3ac};
    enum zsp_result r=zsp_load(work,&ref,&fs,slot);
    if (r) return r;
#if V050_STRICT
    {
        for (unsigned i=0;i<V050_KEYS;i++)
            if (zsp_equal(keys[i],work->candidate.item.key,32)) return Z_OK;
        return Z_DENIED;
    }
#else
    (void)keys;
    return Z_OK;
#endif
}
#include "pool0_arbiter.h"
static Pool0 pool0;
static void release_stage(struct zsp_work *work) {
    if (!pool0_claim(&pool0,P0_SCAN,P0_TRANSITION)) return;
    FN(Z5_FREE,void (*)(void *))(work);
    (void)pool0_claim(&pool0,P0_TRANSITION,P0_IDLE);
}
static struct zsp_work *reserve_stage(void) {
    if (!pool0_idle_use(&pool0,P0_SCAN)) return NULL;
    struct zsp_work *work=z5_general(sizeof *work+65536u+63,0);
    if (!work) { (void)pool0_idle_release(&pool0,P0_SCAN); return NULL; }
    memset(work,0,sizeof *work);
    work->data.stage=(uint8_t *)(((uintptr_t)(work+1)+63)&~(uintptr_t)63);
#ifdef Z5_V060
    if (!zsp_log.low)
#endif
    atomic_store(&zsp_log.low,z5_pool_remaining());
    return work;
}
static void catalogue(void) {
    struct zsp_work *work=reserve_stage();
    for (unsigned slot=1;slot<=8;slot++) {
        unsigned code=work ? load_slot(work,slot):Z_LOW;
        if (!code) {
            struct zsp_entry *e=&work->candidate.item;
            for (unsigned j=1;j<slot;j++)
#ifdef Z5_V052
                if (!zsp_items.status[j] && zsp_equal(e->key,zsp_items.slot[j].key,32)) code=Z_DUP;
#else
                if (!zsp_items.status[j] && e->id_crc==zsp_items.slot[j].id_crc) code=Z_DUP;
#endif
            if (!code) zsp_items.slot[slot]=*e;
        }
        zsp_log.status[slot]=zsp_items.status[slot]=(uint8_t)code;
    }
    if (work) release_stage(work);
#ifdef Z5_V060
    if (!ticket()) return; /* Never publish an interrupted scan. */
#endif
    atomic_store(&zsp_log.ready,1);
}
bool zsp_select(unsigned slot) {
    unsigned idle=0;
    return atomic_load(&zsp_log.ready) && slot<=8 && !zsp_items.status[slot] &&
        !atomic_load(&zsp_log.revoked) &&
        z5_compare32(&zsp_log.request,&idle,slot+1);
}
#ifdef Z5_V052
#include "../v052/service.inc"
#else
/* An SD-backed selection. Re-open the file and independently validate it
 * twice before publishing its immutable page digests. Only the inactive
 * record changes on failure. No staging buffer is kept over UI activity.
 * This is a catalogue consumer, not a DMA binding to a live IPU. */
#include "selection.h"
static struct selection *candidate;
static unsigned consumed;
static void withdraw(void) {
    atomic_store(&slim.stage,0);
    atomic_store(&zsp_log.active,0);
}
static bool stage_chunk(unsigned offset,const uint8_t *data,unsigned bytes) {
    if (!ticket() || !candidate || offset!=consumed || (offset&65535u) ||
        offset>=ZSP_MODEL || bytes!=(ZSP_MODEL-offset>65536u ? 65536u:ZSP_MODEL-offset)) return false;
    zsp_sha(data,bytes,candidate->page[offset/65536u]);
    consumed+=bytes;
    return ticket();
}
static unsigned apply_slot(unsigned slot) {
    if (slot>8 || zsp_items.status[slot]) return Z_DENIED;
    if (!ticket()) return Z_CANCELED;
    if (!slot) {
        withdraw();
        z5_add(&zsp_log.publishes,1);
        return Z_OK;
    }
    struct zsp_work *work=reserve_stage();
    if (!work) return Z_LOW;
    unsigned index=atomic_load(&slim.stage)==(uintptr_t)records;
    if (atomic_load(&slim.generation)==UINT32_MAX || !v050_claim(index)) {
        release_stage(work);
        return Z_BUSY;
    }
    slim.pending=slot;
    candidate=&records[index];
    unsigned code=load_slot(work,slot);
    if (!code && !zsp_equal(work->candidate.item.key,zsp_items.slot[slot].key,32)) code=Z_STALE;
    if (!code) {
        memcpy(candidate->hash,work->data.digest,32);
        memcpy(candidate->key,work->candidate.item.key,32);
        consumed=0;
        work->data.chunk=stage_chunk;
        code=load_slot(work,slot);
    }
    if (!code && (consumed!=ZSP_MODEL ||
                  !zsp_equal(work->candidate.item.key,candidate->key,32) ||
                  !zsp_equal(work->data.digest,candidate->hash,32))) code=Z_STALE;
    if (!code && !ticket()) code=Z_CANCELED;
    if (!code) {
        candidate->slot=slot;
        candidate->generation=z5_add(&slim.generation,1)+1;
        memcpy(slim.readback_sha,work->data.digest,32);
        slim.offset=consumed;
        slim.bytes=consumed&65535u;
        slim.chunk=MODEL_CHUNKS;
        atomic_store(&slim.stage,(uintptr_t)candidate);
    }
    v050_release(index);
    if (!code) {
        struct selection view;
        if (ticket() && v050_snapshot(&slim.stage,&slim.generation,&view) &&
            view.slot==slot && zsp_equal(view.hash,work->data.digest,32)) {
            memcpy(slim.model_sha,view.hash,32);
            atomic_store(&zsp_log.active,slot);
            z5_add(&zsp_log.publishes,1);
        } else { withdraw(); code=Z_CANCELED; }
    }
    slim.pending=0;
    candidate=NULL;
    release_stage(work);
    return code;
}
#include "persist.inc"
static void initial_slot(void) {
    uint8_t data[ZSP_CFG];
    char path[]="A:\\FURRYKON\\ACTIVE.CFG";
    path[0]=z5_drive;
    unsigned n=0;
    int rc=load(NULL,guard,path,data,sizeof data,&n);
    struct zsp_choice c;
    if (rc==1) return;
    if (rc || n!=ZSP_CFG || zsp_resolve(&c,data,n,0,false) || c.slot>8 ||
        zsp_items.status[c.slot] || !zsp_equal(c.key,zsp_items.slot[c.slot].key,32)) {
        zsp_log.result=Z_CONFIG;
        return;
    }
    if (c.slot) zsp_log.result=apply_slot(c.slot);
}
#endif
#ifdef Z5_DEV
/* Read both the 8.3 and UTF-16 names on every present socket. A native
 * open of the four-letter extension is not a reliable absence test. */
static bool dev_clear(void) {
    uint32_t epoch=atomic_load(W(0x6ac));
    for (unsigned slot=0;slot<2;slot++) {
        if (!Z5_SLOT_CB[slot].present) continue;
        if (Z5_SLOT_CB[slot].mount!=4 || !owner_live()) return false;
        char path[]="A:\\FURRYKON";
        path[0]+=(char)slot;
        int32_t fd=-1;
        unsigned rc=FN(Z5_DIR_OPEN,uint32_t (*)(const char *,int32_t *))(path,&fd);
        if (rc==Z5_NO_FILE) continue;
        if (rc || fd<0) return false;
        bool clear=false;
        for (unsigned n=0;n<4096 && running() && atomic_load(W(0x6ac))==epoch;n++) {
            memset(record,0,sizeof record);
            rc=FN(Z5_DIR_NEXT,uint32_t (*)(int32_t,void *))(fd,record);
            if (rc==0x80000030u) { clear=true; break; }
            if (rc || !m4_entry_clear(record)) break;
        }
        if (epoch!=atomic_load(W(0x6ac)) || FN(Z5_DIR_CLOSE,Close)(fd) || !clear) return false;
    }
    return epoch==atomic_load(W(0x6ac)) && owner_live();
}
#endif
#ifdef Z5_V052
#include "batt_hud.inc"
#include "webdrop.inc"
#ifdef Z5_V060
#include "../v060/v060_runtime.inc"
#endif
extern unsigned v050_unpublish(void);
extern unsigned v050_rearm_menu(void);
static bool v050_rearm_routes(void) {
    if (!v050_running() || atomic_load(&slim.live)!=1 || !owner_live()) return false;
    if (atomic_load(PTR(0x6b0))!=(uintptr_t)v050_format &&
        !v050_arm(PTR(0x6b0),(uintptr_t)v050_format)) return false;
    if (atomic_load(PTR(0x748))!=(uintptr_t)v050_format_mbr &&
        !v050_arm(PTR(0x748),(uintptr_t)v050_format_mbr)) return false;
    if (slim.language && atomic_load(PTR(0x6b8))!=(uintptr_t)v050_language &&
        !v050_arm(PTR(0x6b8),(uintptr_t)v050_language)) return false;
    if (slim.angle!=UINT32_MAX && atomic_load(PTR(V050_VIDEO))!=(uintptr_t)v050_copy &&
        !v050_arm(PTR(V050_VIDEO),(uintptr_t)v050_copy)) return false;
    if (!atomic_load(&format_requested) &&
        atomic_load(PTR(V051_ROUTE))!=(uintptr_t)ux_route &&
        !v050_arm(PTR(V051_ROUTE),(uintptr_t)ux_route)) return false;
#ifdef Z5_V060
    if (!v060_rearm_after_wake()) return false;
#endif
    return v050_rearm_menu()!=0;
}
#else
extern unsigned v050_unpublish(void);
#endif
#ifdef Z5_V060
/* The catalogue lock is already released. initial_slot and af_prepare
 * take it only for their own reads, never across the IPU transaction. */
static void v060_cold_slot(void) {
    if (zsp_log.active) return; /* stand-by after a successful commit */
    cold_until=now_ms()+12000u;
    if (ticket()) initial_slot();
    if (cold_expired() && !zsp_log.active && !zsp_log.result) zsp_log.result=Z_BUSY;
    cold_until=0;
}
#endif
static void flush_task(void *unused) {
    (void)unused;
    uint64_t last=now_ms(), since=0;
    bool started=false;
#ifdef Z5_V052
    while (!(atomic_load(W(4))&4) && !atomic_load(&slim.stop)) {
        if (!owner_live()) { z5_add(&slim.owner_changes,1); break; }
        uint32_t stop_req=atomic_load(W(0x6a8));
        if (stop_req==2u) break;
        if (stop_req==1u) {
#ifdef Z5_V060
            v060_pause_standby();
#else
            batt_hud_wipe();
#endif
            wd_pause_standby();
            if (atomic_load(&settings)&M3_PENDING) {
                if (v050_window(W(0x6d8),now_ms(),&since,usable(guard),true)) z5_add(&slim.recovered,1);
                if (!atomic_load(W(0x6d8))) {
                    draining_settings=true;
                    settings_tick();
                    draining_settings=false;
                }
            }
            bool saw_ev11=atomic_load(W(0x6cc))!=0u;
            uint64_t pause_t0=now_ms();
            bool recovered=false;
            for (;;) {
                uint32_t cur_stop=atomic_load(W(0x6a8));
                uint32_t cc=atomic_load(W(0x6cc));
                if (cc!=0u) saw_ev11=true;
                uint8_t prod_stop=*(const volatile uint8_t *)0xa03d34711;
                int dec=wd_standby_decision(cur_stop,cc,saw_ev11,now_ms()-pause_t0,
                                            owner_live(),
                                            !!(atomic_load(W(4))&4) || atomic_load(&slim.stop)!=0,
                                            prod_stop);
                if (dec<0) break;
                if (dec>0) {
                    if (fx_port_task_delay_ticks(10)!=FX_OK) break;
                    if ((atomic_load(W(4))&4) || atomic_load(&slim.stop) || !owner_live() ||
                        atomic_load(W(0x6a8))!=1u || atomic_load(W(0x6cc))!=0u ||
                        *(const volatile uint8_t *)0xa03d34711==1u) {
                        saw_ev11=atomic_load(W(0x6cc))!=0u;
                        pause_t0=now_ms();
                        continue;
                    }
                    uint32_t one=1u;
                    if (z5_compare32(W(0x6a8),&one,0u)) {
                        if (v050_rearm_routes()) {
                            z5_add(&slim.wakes,1);
                            recovered=true;
                            break;
                        }
                        if (atomic_load(W(0x6a8))==1u && !(atomic_load(W(4))&4) && owner_live()) {
                            saw_ev11=atomic_load(W(0x6cc))!=0u;
                            pause_t0=now_ms();
                            continue;
                        }
                    }
                    break;
                }
                if (fx_port_task_delay_ticks(10)!=FX_OK) break;
            }
            if (recovered) {
                last=now_ms();
                continue;
            }
            break;
        }
#else
    while (running() && !atomic_load(&slim.stop)) {
        if (!owner_live()) { z5_add(&slim.owner_changes,1); break; }
#endif
        uint64_t now=now_ms();
        if (now-last>=1000u) {
            (void)z5_power_poll_task_update(&z5_power_cache,&power_source);
#ifdef Z5_V060
            v060_du1_tick_1hz();
#elif defined(Z5_V052)
            batt_hud_tick_1hz();
#endif
            last=now;
        }
        if (v050_window(W(0x6d8),now,&since,usable(guard),false)) z5_add(&slim.recovered,1);
        /* A transient format notification suspends new IO, not ownership.
         * In particular do not consume pending requests or permanently
         * revoke the catalogue while waiting for a lost event 32. */
        if (atomic_load(W(0x6d8)) || !atomic_load(&settings)) {
            if (fx_port_task_delay_ticks(10)!=FX_OK) break;
            continue;
        }
        if (atomic_load(W(0x6ac))!=atomic_load(W(0x6c8))) {
            if (!m3_lock(true)) break;
            unsigned result=FN(0x401f8240,uint32_t (*)(uintptr_t))(alias);
            z5_add(&slim.rescans,1);
#ifdef Z5_DEV
            if (result==(unsigned)z5_drive && !dev_clear()) zsp_log.revoked=1;
#endif
            m3_unlock(true);
            if (result==Z5_SLOT_PENDING) {
                if (fx_port_task_delay_ticks(25)!=FX_OK) break;
                continue;
            }
            if (result!=(unsigned)z5_drive || !owner_live()) break;
        }
        if (!started && m3_lock(true)) {
#ifdef Z5_V060
#ifdef Z5_DEV
            if (ticket() && !dev_clear()) {
                if (!running()) { m3_unlock(true); continue; }
                atomic_store(&zsp_log.revoked,1);
            }
#endif
            if (ticket() && !zsp_log.ready) catalogue();
            if (ticket()) ux_restore_cfg();
            m3_unlock(true);
            if (ticket()) v060_cold_slot();
            if (ticket()) v060_boot_mount_font();
            if (atomic_load(W(0x6a8))) continue;
            shell_settle_until=now_ms()+12000u;
            wave_notify();
#else
#ifdef Z5_DEV
            if (!dev_clear()) atomic_store(&zsp_log.revoked,1);
#endif
#ifdef Z5_V052
            if (ticket()) ux_restore_cfg();
#endif
            if (ticket()) catalogue();
#ifdef Z5_V052
            m3_unlock(true);
            if (ticket()) initial_slot();
#else
            if (ticket()) initial_slot();
            m3_unlock(true);
#endif
#endif
            slim.ready_tail=z5_pool_remaining();
            started=true;
        }
#ifdef Z5_V052
        bool repaint=(atomic_load(&settings)&M3_PENDING)!=0;
#endif
        settings_tick();
#ifdef Z5_V052
        if (repaint) wave_notify();
#endif
#ifdef Z5_WAVE1
        ux_tick();
#endif
#ifdef Z5_V052
        wd_tick();
#endif
#ifdef Z5_V060
        v060_supervisor_tick();
#endif
        if (atomic_load(W(0x6d8))) continue;
        if (!ticket()) {
#ifdef Z5_V060
            /* A standby request during startup belongs to the wake loop. */
            if (atomic_load(W(0x6a8))==1u) continue;
#endif
            atomic_store(&zsp_log.revoked,1);
            withdraw();
        }
        unsigned req=atomic_load(&zsp_log.request);
#ifdef Z5_V052
        if (af_refresh_pending) (void)af_refresh(NULL,af_stamp,af_clock()+25000);
        if (req && ticket()) {
            af_request(req);
            wave_notify();
        }
#else
        if (req && m3_lock(true)) {
            unsigned result=apply_slot(req-1);
            if (!result && !save_slot(req-1)) result=Z_VOLATILE;
            zsp_log.result=result;
            zsp_log.request=0;
            m3_unlock(true);
        }
#endif
        if (fx_port_task_delay_ticks(25)!=FX_OK) break;
    }
    atomic_store(&slim.stop,1);
#ifdef Z5_V060
    v060_shutdown_retire();
    wd_shutdown_drain();
#elif defined(Z5_V052)
    batt_hud_wipe();
    wd_shutdown_drain();
#endif
#ifdef Z5_WAVE1
    ux_retire();
#endif
    /* No VFS in SysC. An accepted marker operation may finish under the
     * card lock; a removed owner or synchronous format always prevents it. */
    if (atomic_load(W(0x6a8))==1 && owner_live()) {
        if (v050_window(W(0x6d8),now_ms(),&since,usable(guard),true)) z5_add(&slim.recovered,1);
        if (!atomic_load(W(0x6d8))) {
            ++m3_sd_log.early;
            draining_settings=true;
            settings_tick();
            draining_settings=false;
            if (atomic_load(&settings)&(M3_FAILED|M3_PENDING|M3_LOW_POWER)) ++m3_sd_log.early_errors;
        }
    }
    zsp_log.revoked=1;
    withdraw();
    slim.live=0;
    atomic_store(PTR(0x680),0);
    atomic_store(PTR(0x6b0),0);
    atomic_store(PTR(0x748),0);
    atomic_store(PTR(0x6b8),0);
    atomic_store(PTR(V050_VIDEO),0);
    atomic_store(W(0x750),0);
    /* The GUI can remain on an extension page indefinitely. Keep the
     * backing store pinned, service no VFS calls, and retry only once per
     * scheduling interval. Never restore a page while the GUI owns it. */
#ifdef Z5_V060
    while (v60.le_bridge.clear_pending) {
        if (fx_port_task_delay_ticks(2)!=FX_OK) break;
        v060_drain();
    }
#endif
    while (!(slim.menu_down=v050_unpublish()))
        if (fx_port_task_delay_ticks(50)!=FX_OK) break;
    if (slim.language && slim.menu_down) Z5_LANG_INIT();
    if (slim.menu_down && !atomic_load(W(0x6d8)) && !slim.pending) {
        if (atomic_load(W(0x6a8))==1) atomic_store(W(0x6a8),2);
        atomic_store(&slim.stopped,1);
    }
    FN(0x40185d98,int32_t (*)(void))();
}
