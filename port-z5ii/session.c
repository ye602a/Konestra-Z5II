// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "z5_atomic.h"
/* Each EL0 package owns a separate native task stack. */
#ifdef Z5_M2_BASE
#include "m2_base.h"
#ifdef Z5_M3_SD
#include "m3_services.h"
#include "m3_status.h"
#include "m3_display.h"
static uint64_t clock_ms(void);
#endif
#include "fenestra_scene.h"
#endif
#include <stdatomic.h>
#include "port_worker.h"
#include "fenestra_memory.h"
#include "fenestra_resources.h"
#include "session.h"
#include "bindings.h"
#ifdef Z5_M1
#include "dma_card.h"
#endif
#ifdef Z5_UI
#include "menu.h"
#endif

typedef struct {
    FxPortModuleSession *session;
    FxPortSessionBuffers buf;
    FxPortTaskScope task;
    FxServiceOwner service;
    FxPlatformOwner owner;
    FxPlatform platform;
    _Atomic uint32_t finished;
#ifdef Z5_M1
    _Atomic uint32_t generation, entered, cancel;
    uint32_t owner_id;
#endif
#ifdef Z5_M2_SD
    uint64_t next_poll_ms;
    uint32_t open_errors;
#endif
#ifdef Z5_M2_BASE
#ifndef Z5_M3_SD
    FxSceneStore *scene;
#endif
    unsigned registered, delivered;
#ifdef Z5_M3_SD
    bool scene_submit, output_mismatch;
#endif
#ifdef Z5_DYNAMIC
    _Atomic unsigned admission;
#endif
#endif
    unsigned index;
    uint32_t length, caps;
    uint8_t pin[32];
    void *allocation;
    volatile SessionTrace *log;
} Worker;
#ifdef Z5_M2_BASE
#ifdef Z5_M3_SD
#include "m3_workers.h"
#include "m3_launch.h"
#else
static Worker workers[Z5_MODULES];
#endif
static struct {
    FxPortCardScope *scope;
    uint32_t crc;
} reads[Z5_MODULES];
#else
static Worker workers[2];
#endif
#ifdef Z5_M1
/* One claim per slot per boot. Neither completion nor RTOS dormancy gives
 * another CPU permission to reuse kernel-stack storage. */
static int cancelled(Worker *w) {
    return w->owner_id != w->index+1u || atomic_load(&w->generation) != 1 ||
           atomic_load(&w->cancel) || z5_aborted();
}
static _Noreturn void exit_task(void) {
    ((int32_t (*)(void))0x40185d98)();
    for (;;) (void)fx_port_task_delay_ticks(1000);
}
#endif
#ifdef Z5_M2_SD
#include "m2_sd.h"
Z5PowerCache z5_power_cache;
#ifndef Z5_M2_BASE
static const char *const native_names[] = {"A:\\FENESTRA\\hello.wlm", "A:\\FENESTRA\\fk754.wlm"};
static const char *const logical_names[] = {"FENESTRA/hello.wlm", "FENESTRA/fk754.wlm"};

#endif
/* C 1.20. All three take one x0 output. Only temperature returns validity.
 * The blocking PowerInfo getter is called without any GUI or service lock. */
static void power_info(void *ctx, Z5RawPowerInfo140 *out) {
    (void)ctx;
    ((void (*)(Z5RawPowerInfo140 *))0x40e87d68)(out);
}
static void battery_status(void *ctx, uint32_t *out) {
    (void)ctx;
    ((void (*)(uint32_t *))0x40e87d4c)(out);
}
static bool battery_temp(void *ctx, int32_t *out) {
    (void)ctx;
    return ((uint32_t (*)(int32_t *))0x40e87e24)(out) != 0;
}
#ifdef Z5_DYNAMIC
static uint32_t property(void *ctx, uint32_t id) {
    (void)ctx;
    return ((uint32_t (*)(uint32_t))0x406af528)(id);
}
#ifndef Z5_M3_SD
static
#endif
const Z5PowerSource power_source = {NULL, power_info, battery_status, battery_temp, property};
#else
static const Z5PowerSource power_source = {NULL, power_info, battery_status, battery_temp};
#endif
#else
static const char *const native_names[] = {"A:\\FENESTRA\\hello.wlm", "A:\\FENESTRA\\furrykon_fenestra_poc.wlm"};
static const char *const logical_names[] = {"FENESTRA/hello.wlm", "FENESTRA/furrykon_fenestra_poc.wlm"};
static int use_alias;
#endif
_Static_assert(offsetof(FxPortExecContext, diagnostics) == 0, "SDK diagnostic prefix");
_Static_assert(offsetof(SessionTrace, path_mask) == 504, "QMP path mask");
static int same(const char *a, const char *b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

/* The SDK validates logical paths before its second, pinned read. Translate
 * the one observed FAT 8.3 alias only in that private catalog scope. */
static int32_t catalog_open(void *ctx, const char *name, uint32_t mode) {
    FxPortCardScope *scope = ctx;
    if (mode != FX_TEXT_READ || !name || scope->fd >= 0 || scope->uncertain) return -1;
#ifdef Z5_M2_BASE
    unsigned i=0;
    while (i<z5_count && !same(name,z5_packages[i].native)) ++i;
    if (i==z5_count) return -1;
    name=z5_packages[i].actual;
#ifdef Z5_M2_FULL
    if (*name!=z5_drive || !z5_media_ready()) return -1;
#endif
    reads[i].scope=scope;
    reads[i].crc=UINT32_MAX;
#elif defined(Z5_M2_SD)
    if (!same(name, native_names[0]) && !same(name, native_names[1])) return -1;
#else
    if (same(name, native_names[1])) {
        if (use_alias) name = "A:\\FENESTRA\\furryk~1.wlm";
    } else if (!same(name, native_names[0])) return -1;
#endif
    typedef int32_t (*Open)(const char *, uint32_t, uint32_t);
    scope->fd = ((Open)(uintptr_t)Z5_OPEN)(name, 0, 0);
    return scope->fd;
}
static uint32_t catalog_read(void *ctx, int32_t fd, void *dst, uint32_t n, uint32_t *got) {
    FxPortCardScope *scope = ctx;
    if (fd < 0 || scope->fd != fd || scope->uncertain || !dst || !n || n > 65536 || !got) return 1;
#ifdef Z5_M1
    uint32_t err = z5_dma_read(fd, dst, n, got);
    if (err) scope->uncertain = 1;
#else
    typedef uint32_t (*Read)(int32_t, void *, uint32_t, uint32_t *);
    *got = 0;
    uint32_t err = ((Read)(uintptr_t)Z5_READ)(fd, dst, n, got);
#endif
    if (*got > n) { scope->uncertain = 1; return 1; }
#ifdef Z5_M2_BASE
    unsigned i=0;
    while (i<z5_count && reads[i].scope!=scope) ++i;
    if (i==z5_count) return 1;
    uint32_t crc=reads[i].crc;
    for (unsigned j=0;j<*got;++j) {
        crc^=((const uint8_t *)dst)[j];
        for (unsigned b=0;b<8;++b) crc=(crc>>1)^((0u-(crc&1u))&0xedb88320u);
    }
    reads[i].crc=crc;
#endif
    return err;
}
static uint32_t catalog_close(void *ctx, int32_t fd) {
    FxPortCardScope *scope = ctx;
    if (fd < 0 || fd != scope->fd) return 1;
    uint32_t err = ((uint32_t (*)(int32_t))(uintptr_t)Z5_CLOSE)(fd);
    if (err) scope->uncertain = 1;
    else scope->fd = -1;
    return err;
}
FxResult fx_port_card_files(FxTextFiles *table, FxPortCardScope *scope) {
    if (!table || !scope || scope->magic) return FX_ARGUMENT;
    *scope = (FxPortCardScope){.magic = 1, .fd = -1};
    *table = (FxTextFiles){scope, catalog_open, 0, catalog_read, catalog_close};
    return FX_OK;
}

/* QEMU's four test layouts have a known, independently checked VFAT map.
 * FK754.REQ and Z5II.REQ are legacy, read-only resources for the pinned
 * fk754.wlm. Neither name starts a v050 subject or a diagnostic mode.
 * Do not generalize this mapping to an uncontrolled physical card. */
static int32_t readonly_open(const char *path, uint32_t mode, uint32_t flags) {
    typedef int32_t (*Open)(const char *, uint32_t, uint32_t);
    if (!path || mode || flags) return -1;
    static const char *const names[] = {
#ifdef Z5_M2_SD
        "A:\\SAFE.FLG", "A:\\FWEXT\\SAFE.FLG", "A:\\FENESTRA\\SAFE.FLG", "A:\\FURRYKON\\SAFE.FLG",
        "A:\\FURRYKON\\FK754.REQ", "A:\\FURRYKON\\Z5II.REQ",
#endif
        "A:\\SAFE.FLAG", "A:\\FWEXT\\SAFE.FLAG", "A:\\FENESTRA\\SAFE.FLAG", "A:\\FURRYKON\\SAFE.FLAG",
        "A:\\FWEXT\\FK754.RLE", "A:\\FWEXT\\PCNNP754.BIN"
    };
#ifndef Z5_M1
    static const char *const short_flags[] = {
        "A:\\SAFE~1.FLA", "A:\\FWEXT\\SAFE~1.FLA", "A:\\FENESTRA\\SAFE~1.FLA", "A:\\FURRYKON\\SAFE~1.FLA"
    };
#endif
    for (unsigned i = 0; i < sizeof names / sizeof *names; ++i) {
#ifdef Z5_M2_FULL
        if (*path!=z5_drive || !same(path+1,names[i]+1)) continue;
#else
        if (!same(path, names[i])) continue;
#endif
#ifdef Z5_M2_BASE
        unsigned j=0;
#ifdef Z5_M3_SD
        if (worker_count!=z5_count) return -1;
        while (j<z5_count && !z5_packages[j].pinned_fk) ++j;
#else
        while (j<z5_count && !(z5_packages[j].allowed & FX_SDK_FILES)) ++j;
#endif
        if (j==z5_count || !workers[j].log) return -1;
        workers[j].log->path_mask |= 1u<<i;
#else
        /* The second worker is the only one granted FX_SDK_FILES. */
        if (!workers[1].log) return -1;
        workers[1].log->path_mask |= 1u << i;
#endif
#ifndef Z5_M1
        if (i < sizeof short_flags / sizeof *short_flags) path = short_flags[i];
#else
        if (!z5_media_ready()) return -1;
#ifndef Z5_M2_SD
        /* The common loader preflight also checks SFN-only volumes. */
        if (i<4) {
            uintptr_t alias=*(const volatile uintptr_t *)0x401ff028;
            if (!((int (*)(uintptr_t))0x401f8008)(alias)) return -1;
            return (int32_t)0x80000010u;
        }
#endif
#endif
        return ((Open)(uintptr_t)Z5_OPEN)(path, 0, 0);
    }
    return -1;
}

#define INTERNAL(name, address) {name, FX_BIND_FUNCTION, FX_CALL_U64_8, 1, 0, FX_SDK_NATIVE, 0, address, {0}}
static const FxNamedBinding named[] = {
    INTERNAL("rtos.memory.allocate", Z5_ALLOC),
    INTERNAL("rtos.memory.release", Z5_FREE),
    INTERNAL("camera.card.open", (uintptr_t)readonly_open),
#ifdef Z5_M1
    INTERNAL("camera.card.read", (uintptr_t)z5_dma_read),
#else
    INTERNAL("camera.card.read", Z5_READ),
#endif
    INTERNAL("camera.card.close", Z5_CLOSE),
#ifdef Z5_M2_SD
#ifdef Z5_M2_FULL
    {Z5_ICON_SERVICE, FX_BIND_DEVICE, FX_CALL_DEVICE, Z5_ICON_ABI, 0,
        FX_SDK_MENU | FX_SDK_QUERY | FX_SDK_BINDING, 0, 1, {0}},
#endif
    {Z5_POWER_SERVICE, FX_BIND_DEVICE, FX_CALL_DEVICE, Z5_POWER_ABI, 0,
        FX_SDK_QUERY | FX_SDK_BINDING, 0, 1, {0}},
#endif
#ifdef Z5_M2_BASE
    {"camera.display.scene", FX_BIND_DEVICE, FX_CALL_DEVICE, 1, 0,
        FX_SDK_MENU | FX_SDK_BINDING, 0, 1, {0}},
#endif
#ifdef Z5_M3_SD
#define DEVICE(name,cap) {name, FX_BIND_DEVICE, FX_CALL_DEVICE, 1, 0, (cap)|FX_SDK_BINDING, 0, 1, {0}}
    DEVICE("core.memory",FX_SDK_MEMORY),
    DEVICE("core.self",FX_SDK_QUERY),
    DEVICE("core.time",FX_SDK_QUERY),
    DEVICE("core.services",0),
    DEVICE(PORT_POWER_SERVICE,FX_SDK_QUERY),
    DEVICE(PORT_MEMORY_SERVICE,FX_SDK_QUERY),
#undef DEVICE
#endif
    {"card.files", FX_BIND_DEVICE, FX_CALL_DEVICE, 1, 0, FX_SDK_FILES, 0, 1, {0}}
};
#ifdef Z5_M2_BASE
#ifdef Z5_M3_SD
static void post_scene(void) {
    /* C 1.20 subscribes from row zero. Notify the menu event group even
     * on coalescing: native dispatch consumes this id at most once. */
    (void)((unsigned (*)(unsigned))0x403ee780)(Z5_SCENE_EVENT);
    atomic_thread_fence(memory_order_seq_cst);
    uintptr_t flag=((uintptr_t (*)(void))0x403e6b9c)();
    ((void (*)(uintptr_t,unsigned))0x403e6c68)(flag,4);
}
#include "m3_scene_mailbox.h"
#endif
/* This menu backend validates page scenes and presents their frame statistics.
 * No framebuffer address is given to a module. */
static FxResult scene_call(Worker *w, uint32_t op, uint64_t *cookie,
                           const FxServiceRequest *q, FxServiceReply *a) {
    if (!cookie) return FX_ARGUMENT;
#ifdef Z5_M3_SD
    uint64_t lease=((uint64_t)atomic_load(&w->generation)<<32)|w->owner_id;
    if (op==FX_RESOURCE_ATTACH) { *cookie=lease; return FX_OK; }
    if (*cookie!=lease) return FX_STALE;
    if (op==FX_RESOURCE_DETACH || op==FX_RESOURCE_PANIC) { scene_detach(w->index); *cookie=0; return FX_OK; }
    if (op!=FX_RESOURCE_CALL || !q || !a || q->arg[3]) return FX_ARGUMENT;
#else
    if (op==FX_RESOURCE_ATTACH) { *cookie=1; return FX_OK; }
    if (op==FX_RESOURCE_DETACH || op==FX_RESOURCE_PANIC) { *cookie=0; return FX_OK; }
    if (*cookie!=1 || op!=FX_RESOURCE_CALL || !q || !a || q->arg[3]) return FX_ARGUMENT;
#endif
    if (q->arg[2]==FX_SCENE_QUERY && !q->bytes) {
        FxSceneInfo info={1,sizeof info,FX_SCENE_COMMANDS,FX_SCENE_EXTENT,0,1,1,FX_SCENE_CAP_PAGE};
        memcpy(a->data,&info,sizeof info);
        a->bytes=sizeof info;
        return FX_OK;
    }
    if (q->arg[2]!=FX_SCENE_SUBMIT || q->bytes!=sizeof(FxSceneSubmission)) return FX_CAPABILITY;
#ifdef Z5_M3_SD
    w->scene_submit=true; /* reached only via a resolved scene lease */
#endif
    FxSceneSubmission s;
    memcpy(&s,q->data,sizeof s);
#ifdef Z5_M3_SD
    if (s.abi!=FX_SCENE_ABI || s.bytes!=sizeof s) return FX_ARGUMENT;
    if (s.page==FX_SCENE_GLOBAL_PAGE) return FX_CAPABILITY;
#endif
    FxUiFocus focus;
    if (fx_ui_focus_read(&w->owner,&focus)!=FX_OK || !focus.foreground ||
        focus.control!=s.page) return FX_STATE;
#ifdef Z5_M3_SD
    return submit_frame(w->index,&w->owner,&focus,&s,&w->output_mismatch);
#else
    if (!w->scene) {
#ifdef Z5_DYNAMIC
        /* Only statistics survive a submission. No renderer retains a
         * command pointer, so the producer needs one staging buffer. */
        unsigned size=sizeof(FxSceneStore)+FX_SCENE_COMMANDS*sizeof(FxSceneCommand);
#else
        unsigned size=sizeof(FxSceneStore)+2*FX_SCENE_COMMANDS*sizeof(FxSceneCommand);
#endif
        w->scene=((void *(*)(uint32_t,uint32_t))Z5_ALLOC)(size,0);
        if (!w->scene) return FX_BUDGET;
        FxSceneCommand *first=(FxSceneCommand *)(w->scene+1);
#if defined(Z5_DYNAMIC) && !defined(Z5_M3_SD)
        fx_scene_init(w->scene,first,first);
#else
        fx_scene_init(w->scene,first,first+FX_SCENE_COMMANDS);
#endif
    }
    FxResult r=fx_scene_stage(w->scene,&w->owner,&s);
    if (r==FX_OK) {
        fx_scene_commit(w->scene);
        z5_scene_frame(w->index,s.count);
    }
    return r;
#endif
}
#endif

#define FILE_OPS ((1u<<FX_FILE_QUERY)|(1u<<FX_FILE_OPEN)|(1u<<FX_FILE_READ)|(1u<<FX_FILE_CLOSE))

static FxResult resource(void *ctx, uint32_t op, const FxNamedBinding *b, FxPlatformOwner *owner,
                         uint64_t token, uint64_t *cookie, const FxServiceRequest *req, FxServiceReply *rep) {
    Worker *w = ctx;
#ifndef Z5_M2_SD
    if (!w || !b || !same(b->name, "card.files") || owner != &w->owner) return FX_CAPABILITY;
#else
    if (!w || !b || owner != &w->owner) return FX_CAPABILITY;
#ifdef Z5_M2_BASE
#ifdef Z5_M2_FULL
    if (same(b->name,Z5_ICON_SERVICE)) {
        const unsigned mask=FX_SDK_MENU | FX_SDK_QUERY | FX_SDK_BINDING;
        if ((w->caps & mask)!=mask || w->owner_id!=w->index+1 ||
#ifdef Z5_M3_SD
            ((op!=FX_RESOURCE_DETACH && op!=FX_RESOURCE_PANIC) &&
             (!z5_slot_online(w->index) || z5_aborted()))) return FX_CAPABILITY;
#else
            !z5_slot_online(w->index) || z5_aborted()) return FX_CAPABILITY;
#endif
        return z5_icon_resource(w->owner_id,op,cookie,req,rep);
    }
#endif
    if (same(b->name,"camera.display.scene")) return scene_call(w,op,cookie,req,rep);
    if (same(b->name,"card.files") && !(w->caps & FX_SDK_FILES)) return FX_CAPABILITY;
#endif
    if (same(b->name, Z5_POWER_SERVICE)) return power_resource(op, cookie, req, rep);
#ifdef Z5_M3_SD
    if (!same(b->name,"card.files") || !z5_packages[w->index].pinned_fk)
        return m3_resource(owner,b->name,op,cookie,req,rep,clock_ms());
#endif
    if (!same(b->name, "card.files")) return FX_CAPABILITY;
#endif
    if (op == FX_RESOURCE_CALL) {
        if (!req || !rep || req->arg[2] >= 32 || !(FILE_OPS & (1u << req->arg[2]))) return FX_CAPABILITY;
        if (req->arg[2] == FX_FILE_OPEN) {
            FxFileRequest open;
            if (req->bytes != sizeof open) return FX_ARGUMENT;
            memcpy(&open, req->data, sizeof open);
            if (open.mode != FX_FILE_READ_ONLY) return FX_CAPABILITY;
            w->log->file_opens++;
        }
    }
    FxResult r = fx_native_resource(ctx, op, b, owner, token, cookie, req, rep);
    if (op == FX_RESOURCE_CALL) {
        if (req->arg[2] == FX_FILE_QUERY && r == FX_OK) {
            FxFileInfo info;
            if (rep->bytes != sizeof info) return FX_INTEGRITY;
            memcpy(&info, rep->data, sizeof info);
            info.operations &= FILE_OPS;
#ifdef Z5_M2_SD
#ifdef Z5_M2_FULL
            info.reserved[0] = (uint8_t)z5_drive;
#else
            info.reserved[0] = 0x41u;
#endif
#endif
            memcpy(rep->data, &info, sizeof info);
        }
        if (req->arg[2] == FX_FILE_OPEN) {
            w->log->open_status = (uint32_t)rep->value[3];
            if (r == FX_EMPTY) w->log->absent++;
#ifdef Z5_M2_SD
            if (r == FX_IO) w->open_errors++;
#endif
        }
        if (req->arg[2] == FX_FILE_CLOSE && r == FX_OK) w->log->closes++;
    }
    return r;
}
static FxResult dispatch(void *ctx, const FxServiceRequest *q, FxServiceReply *a) {
    Worker *w = ctx;
#ifdef Z5_M3_SD
    FxResult r=fx_platform_dispatch(&w->owner,q,a);
    if (r==FX_OK && q->operation==FX_S_UI && q->arg[0]==FX_UI_QUERY && a->bytes==sizeof(FxUiInfo)) {
        FxUiInfo info;
        memcpy(&info,a->data,sizeof info);
        /* No native text editor, document viewer or modal picker. */
        info.capabilities&=FX_UI_CAP_ROOT|FX_UI_CAP_FOCUS|FX_UI_CAP_EVENT_REVISION|
                          FX_UI_CAP_REMOVE|FX_UI_CAP_REORDER|FX_UI_CAP_MOVE|FX_UI_CAP_QUEUE;
        if (info.controls>Z5_CONTROLS) info.controls=Z5_CONTROLS;
        memcpy(a->data,&info,sizeof info);
    }
    return r;
#else
    return fx_platform_dispatch(&w->owner, q, a);
#endif
}
static FxResult stop(void *ctx, uint32_t panic) {
    Worker *w = ctx;
    return fx_platform_stop(&w->owner, panic);
}
static uint64_t clock_ms(void) {
    uint64_t count, freq;
    __asm__ volatile("isb; mrs %0,cntpct_el0; mrs %1,cntfrq_el0":"=r"(count),"=r"(freq));
    return freq ? (count/freq)*1000u + ((count%freq)*1000u)/freq : 0u;
}

/* Export only a closed classification of the final PoC message. */
static uint32_t classify_log(const char *s) {
    if (same(s, "FK754 MISSING")) return 1;
    if (same(s, "FK754 SAFE")) return 2;
    if (same(s, "FK754 NO_MAP")) return 3;
#ifdef Z5_M2_SD
    if (same(s, "FK754 VERIFIED_READONLY")) return 4;
    if (same(s, "FK754 VERIFIED_CUSTOM")) return 5;
    if (same(s, "FK754 UNKNOWN_MODEL")) return 6;
    if (same(s, "FK754 BAD_REQ")) return 7;
    if (same(s, "FK754 IO")) return 8;
    for (const char *p = "FK754 "; *p; ++p)
        if (*p != *s++) return 0;
    if (*s) return 9;
#endif
    return 0;
}

#ifdef Z5_UI
/* The native GUI never enters EL0. Only
 * this task owns the session, exchange and service sequence numbers. */
static FxResult wait_for_input(Worker *w, const FxServiceReply *reply, FxResult poll) {
    volatile SessionTrace *t = w->log;
    const FxPortExecDiagnostics *d = fx_port_session_diagnostics(w->session);
    const FxPortExecContext *x = (const FxPortExecContext *)(const void *)d;
    if (!d || d->faults || d->context_errors || x->user_entries != t->returns ||
        x->user_exits != t->returns || d->context_checks < t->returns || (x->last_spsr & 15u))
        return FX_INTEGRITY;
    t->entries = x->user_entries;
    t->exits = x->user_exits;
    t->checks = d->context_checks;
    t->spsr = (uint32_t)x->last_spsr;
#ifdef Z5_M2_BASE
    if (!w->registered) {
        unsigned count=0;
        FxResult r=z5_register(w->index,&w->owner,&count);
#ifdef Z5_M3_SD
        if (r==FX_EMPTY) return fx_port_task_delay_ticks(5);
#endif
        if (r!=FX_OK) return r;
        t->ui_count=count;
        w->registered=1;
        t->stage=6;
#ifdef Z5_DYNAMIC
        if (!claim_start(&w->admission,REGISTERING)) return FX_TIMEOUT;
#endif
        atomic_store_explicit(&w->finished,2,memory_order_release);
    }
    if (w->delivered) {
        z5_input_consumed(w->index);
        w->delivered=0;
    }
    if (poll==FX_OK) {
        FxUiEvent event;
        if (reply->bytes!=sizeof event) return FX_INTEGRITY;
        memcpy(&event,reply->data,sizeof event);
        if (event.event==FX_INPUT_ACTIVATE || event.event==FX_INPUT_CHANGE
#ifdef Z5_M3_SD
            || event.event==FX_INPUT_CANCEL || event.event==FX_INPUT_ACCEPT
#endif
           ) {
            z5_ui->serial=(uint32_t)event.serial;
            z5_ui->control=event.control;
            z5_ui->event=event.event;
            ++z5_ui->delivered;
            w->delivered=1;
        }
        return FX_OK;
    }
    if (poll!=FX_EMPTY) return poll;
    z5_trace_epoch(255);
    FxResult delay=FX_OK;
#ifdef Z5_M3_SD
    while (!cancelled(w) && z5_menu_pending()>=0) {
#else
    while (!cancelled(w) && z5_menu_pending()>=0 && !z5_wake(w->index)) {
        if (z5_power_owner(w->index) && clock_ms()>=w->next_poll_ms) {
            (void)z5_power_poll_task_update(&z5_power_cache,&power_source);
            w->next_poll_ms=clock_ms()+1000;
        }
#endif
        delay=fx_port_task_delay_ticks(5);
        if (delay!=FX_OK) break;
#ifdef Z5_M3_SD
        /* Even a continuously rearmed timer must yield to the RTOS. */
        if (z5_wake(w->index) || m3_wake(w->index,clock_ms())) break;
#endif
    }
    z5_trace_epoch(1);
    return z5_menu_pending()<0 ? FX_INTERRUPTED : delay;
#else
    /* These are read-only diagnostics of this pinned SDK example. No module
     * pointer, string, or unvalidated value is ever passed to a GUI object. */
    if (w->buf.module->bytes < ZUI_PRESSES + 4u) return FX_BOUNDS;
    const uint8_t *image = w->buf.image;
    uint32_t presses = *(const volatile uint32_t *)(image + ZUI_PRESSES);
    z5_ui->module_stage = *(const volatile uint32_t *)(image + ZUI_STAGE);
    z5_ui->last_seq = t->sequence;
    if (z5_ui->module_stage != 2 || presses != z5_ui->delivered) return FX_INTEGRITY;
    if (z5_ui->consumed != presses) {
        z5_ui->counter = presses;
        z5_menu_refresh(presses);
        z5_ui->consumed = presses;
    }
    if (poll == FX_OK) {
        FxUiEvent event;
        if (reply->bytes != sizeof event) return FX_INTEGRITY;
        memcpy(&event, reply->data, sizeof event);
        if (event.control != 2u || event.event != FX_INPUT_ACTIVATE ||
            event.serial <= z5_ui->serial || event.reserved != z5_ui->revision)
            return FX_INTEGRITY;
        z5_ui->serial = (uint32_t)event.serial;
        z5_ui->control = event.control;
        z5_ui->event = event.event;
        ++z5_ui->delivered;
        return FX_OK;  /* next invocation consumes this reply */
    }
    if (poll != FX_EMPTY) return FX_STATE;
    if (t->sequence == 3) {
        t->stage = 6;
        atomic_store_explicit(&w->finished, 2u, memory_order_release);
    }
#ifdef Z5_M1
    z5_trace_epoch(255);
#endif
    for (;;) {
        int state = z5_menu_pending();
#ifdef Z5_M1
        if (cancelled(w)) state = -1;
        if (state) z5_trace_epoch(1);
#endif
        if (state < 0) return FX_INTERRUPTED;
        if (state > 0) return FX_OK;
#ifdef Z5_M2_SD
        if (clock_ms() >= w->next_poll_ms) {
            if (cancelled(w) || z5_menu_pending() < 0) {
                z5_trace_epoch(1);
                return FX_INTERRUPTED;
            }
            (void)z5_power_poll_task_update(&z5_power_cache, &power_source);
            w->next_poll_ms = clock_ms() + 1000;
        }
#endif
        FxResult r = fx_port_task_delay_ticks(5);
#ifdef Z5_M1
        if (r != FX_OK) z5_trace_epoch(1);
#endif
        if (r != FX_OK) return r;
    }
#endif
}
#endif

static FxResult process(Worker *w) {
    volatile SessionTrace *t = w->log;
    unsigned i = w->index;
    t->stage = 3;
#ifdef Z5_M2_BASE
    FxResult r=fx_port_session_load(w->session,z5_packages[i].native,z5_packages[i].logical,
                                    w->length,w->pin,w->caps);
    if (r==FX_OK && ~reads[i].crc!=z5_packages[i].crc) return FX_INTEGRITY;
#else
    FxResult r = fx_port_session_load(w->session, native_names[i], logical_names[i], w->length, w->pin, w->caps);
#endif
    if (r != FX_OK) return r;
    t->stage = 4;
    if (!w->buf.module->prepared || w->buf.module->entry_abi != FX_MODULE_ENTRY_SERVICES) return FX_INTEGRITY;
    t->base = (uintptr_t)w->buf.image;
    w->platform = (FxPlatform){.abi=FX_PLATFORM_ABI, .count=sizeof named/sizeof *named,
        .model="Z5II", .firmware="C 1.20", .identity=Z5_EG, .module_identity=Z5_EG,
        .bindings=named, .io={.context=w, .resource=resource}};
    r = fx_platform_init(&w->owner, &w->platform, i+1u, 1, w->caps);
    if (r != FX_OK) return r;
    r = fx_platform_bind_module(&w->owner, w->buf.module, w->buf.image, w->buf.image_bytes);
    if (r != FX_OK) return r;
    fx_service_init(&w->service, i+1u, 1, w->caps, (FxServiceBackend){w, dispatch, stop});
    r = fx_service_event(&w->service, FX_EVENT_INIT, 0);
    if (r != FX_OK) return r;

    t->stage = 5;
    FxServiceModule *api = w->buf.api;
    FxServiceExchange *exchange = w->buf.exchange;
    unsigned limit = 128;
#ifdef Z5_M2_SD
#ifdef Z5_M2_BASE
    limit=8192;
#else
    if (i) limit = 8192;
#endif
#endif
#ifdef Z5_M3_SD
    unsigned stalled=0;
#endif
    for (unsigned n = 0; n < limit; ++n) {
#ifdef Z5_M1
        if (cancelled(w)) return FX_INTERRUPTED;
#endif
        if (!fx_port_session_pending(w->session)) {
            uint64_t now = clock_ms();
            w->service.time_ms = now;
            *api = (FxServiceModule){.base = {.abi=FX_ABI, .bytes=sizeof *api},
                .service_abi=FX_SERVICE_ABI, .owner=i+1u, .generation=1, .capabilities=w->caps,
                .time_ms=now, .exchange=exchange, .event=FX_EVENT_TICK};
        }
        int result = -1;
        r = fx_port_session_invoke(w->session, w->buf.module->budget_ms, &result);
        if (r == FX_INTERRUPTED) {
            t->interrupted++;
            continue;
        }
        if (r != FX_OK) return r;
        t->result = (uint32_t)result;
        if (result) return FX_INTEGRITY;
        t->returns++;
        FxServiceRequest q;
        FxServiceReply a = {0};
        memcpy(&q, &exchange->request, sizeof q);
        t->sequence = q.sequence;
        t->last_op = q.operation;
        t->last_sub = (uint32_t)q.arg[0];
#ifdef Z5_M3_SD
        if (q.bytes>FX_SERVICE_BYTES || q.generation!=1 || !q.sequence || q.sequence!=t->returns) return FX_INTEGRITY;
        w->scene_submit=w->output_mismatch=false;
#endif
        r = fx_service_dispatch(&w->service, &q, &a);
        memcpy(&exchange->reply, &a, sizeof a);
        t->last_reply = (uint32_t)r;
        if (q.sequence && q.sequence <= 24u) {
            unsigned at = q.sequence-1u;
            t->requests[at].operation = q.operation;
            t->requests[at].sub = (uint32_t)q.arg[0];
            t->requests[at].sub2 = (uint32_t)q.arg[2];
            t->requests[at].result = (uint32_t)r;
        }
        t->app_phase = atomic_load(&w->owner.phase);
        if (w->service.fault || q.sequence != t->returns || a.sequence != q.sequence) return FX_INTEGRITY;
#ifdef Z5_M2_BASE
#ifdef Z5_M3_SD
        if (a.bytes>FX_SERVICE_BYTES || a.result!=(uint32_t)r) return FX_INTEGRITY;
        if (r==FX_OK || scene_progress(r,w->output_mismatch) || (q.operation==FX_S_UI && q.arg[0]==FX_UI_POLL && r==FX_EMPTY)) {
            stalled=0;
        } else if (++stalled>=256) {
            return FX_TIMEOUT;
        } else if (!(stalled%32) && fx_port_task_delay_ticks(5)!=FX_OK) {
            return FX_INTERRUPTED;
        }
        if (r==FX_ARGUMENT || r==FX_BOUNDS || r==FX_CAPABILITY || r==FX_STALE ||
            r==FX_BUDGET || ((r==FX_BUSY || r==FX_STATE) && !w->scene_submit)) continue;
#endif
        if (q.operation==FX_S_UI && q.arg[0]==FX_UI_POLL) {
            r=wait_for_input(w,&a,r);
            if (r!=FX_OK) return r;
#ifdef Z5_M3_SD
            if (!w->registered) continue; /* keep the startup deadline */
#endif
            n=0;
            continue;
        }
        if (q.operation==FX_S_PLATFORM && q.arg[0]==FX_BIND_CALL &&
#ifdef Z5_M3_SD
            w->scene_submit && (r==FX_OK || r==FX_BUSY || r==FX_STATE)) {
#else
            q.arg[2]==FX_SCENE_SUBMIT && w->scene && (r==FX_OK || r==FX_STATE)) {
#endif
            z5_trace_epoch(255);
            r=fx_port_task_delay_ticks(33);
            z5_trace_epoch(1);
            if (r!=FX_OK) return r;
            n=0;
        }
        if (q.operation==FX_S_LIFECYCLE && q.arg[0]==FX_LIFE_FINISH) {
            t->log_class=classify_log(w->service.last_log);
            if (r!=FX_OK || t->app_phase!=FX_OWNER_FINISHED ||
                t->absent+t->closes+w->open_errors!=t->file_opens) return FX_STATE;
            t->stage=6;
            return FX_OK;
        }
        if (r!=FX_OK && r!=FX_EMPTY && r!=FX_BUSY && r!=FX_IO && r!=FX_STATE) return r;
#else
#ifdef Z5_M2_SD
        /* Let the pinned module consume the actual I/O error and log IO.
         * Never treat an ambiguous long-name failure as absence. */
        if (i && q.operation == FX_S_PLATFORM && q.arg[0] == FX_BIND_CALL &&
            ((r == FX_IO && (q.arg[2] == FX_FILE_OPEN || q.arg[2] == FX_FILE_READ)) ||
             (r == FX_EMPTY && !q.arg[2]))) continue;
#endif
        if (r != FX_OK && !(r == FX_EMPTY &&
            ((!i && q.operation == FX_S_UI && q.arg[0] == FX_UI_POLL) ||
             (i && q.operation == FX_S_PLATFORM && q.arg[0] == FX_BIND_CALL && q.arg[2] == FX_FILE_OPEN)))) return r;
        if (!i && q.operation == FX_S_UI && q.arg[0] == FX_UI_POLL) {
#ifdef Z5_UI
            if (t->sequence != 3u) {
                if (t->stage != 6u) return FX_STATE;
                r = wait_for_input(w, &a, r);
                if (r != FX_OK) return r;
                n = 0;
                continue;
            }
            FxResult poll = r;
#endif
            FxUiControl controls[2];
            uint32_t count = 0, rev = 0;
            r = fx_ui_snapshot(&w->owner, controls, 2, &count, &rev);
            t->ui_count = count;
            if (r != FX_OK || count != 2 || controls[0].kind != FX_UI_PAGE ||
                controls[0].id != 1 || controls[1].kind != FX_UI_ACTION ||
                controls[1].id != 2 || controls[1].parent != 1) return FX_INTEGRITY;
#ifdef Z5_UI
            r = z5_menu_snapshot(&w->owner, controls, rev);
            if (r != FX_OK) return r;
            r = wait_for_input(w, &a, poll);
            if (r != FX_OK) return r;
            n = 0;
            continue;
#else
            t->stage = 6;
            return FX_OK;
#endif
        }
        if (i && q.operation == FX_S_LIFECYCLE && q.arg[0] == FX_LIFE_FINISH) {
            t->log_class = classify_log(w->service.last_log);
            if (r != FX_OK || t->app_phase != FX_OWNER_FINISHED || !t->file_opens ||
                t->absent + t->closes
#ifdef Z5_M2_SD
                + w->open_errors
#endif
                != t->file_opens) return FX_STATE;
#ifdef Z5_M2_SD
            if (!t->log_class || (w->open_errors && t->log_class != 8)) return FX_INTEGRITY;
#endif
            t->stage = 6;
            return FX_OK;
        }
#endif
    }
    return FX_TIMEOUT;
}

#ifdef Z5_M3_SD
static FxResult stop_worker(Worker *w,FxResult r) {
    (void)fx_platform_stop(&w->owner,r!=FX_OK);
    scene_detach(w->index);
    FxResult cleaned=m3_cleanup(w->owner_id);
    return r==FX_OK ? cleaned : r;
}
#endif

static void entry(void *ctx) {
    Worker *w = ctx;
    volatile SessionTrace *t = w->log;
#ifdef Z5_M1
    if (z5_take(&w->entered,1u)) exit_task();
    z5_trace_epoch(1);
    FxResult r = cancelled(w) ? FX_INTERRUPTED : process(w);
#else
    FxResult r = process(w);
#endif
#ifdef Z5_UI
#ifdef Z5_M2_BASE
#ifdef Z5_DYNAMIC
    z5_slot_stopped(w->index);
#ifdef Z5_M3_SD
    r=stop_worker(w,r);
#endif
#else
    if (w->registered) { z5_ui->task_error=(uint32_t)r; z5_menu_cancel(); }
#endif
#else
    if (!w->index) { z5_ui->task_error = (uint32_t)r; z5_menu_cancel(); }
#endif
#endif
    const FxPortExecDiagnostics *d = fx_port_session_diagnostics(w->session);
    const FxPortExecContext *exec = (const FxPortExecContext *)(const void *)d;
    if (d) {
        t->faults = d->faults;
        t->context_errors = d->context_errors;
        t->checks = d->context_checks;
        t->esr = d->esr;
        t->elr = d->elr;
        t->far = d->far;
        t->entries = exec->user_entries;
        t->exits = exec->user_exits;
        t->spsr = (uint32_t)exec->last_spsr;
        if (r == FX_OK && (d->faults || d->context_errors || !t->returns ||
             t->entries != t->exits || t->entries != t->returns || t->checks < t->returns ||
             (t->spsr & 15u))) r = FX_INTEGRITY;
    } else r = FX_STATE;
    FxResult closed = fx_port_session_close(w->session);
    if (r == FX_OK) r = closed;
#ifdef Z5_DYNAMIC
    __atomic_store_n(&t->status,(uint32_t)r,__ATOMIC_RELEASE);
    if (atomic_load(&w->admission)==TIMED_OUT)
        __atomic_store_n(&t->status,FX_TIMEOUT,__ATOMIC_RELEASE);
#else
    t->status = (uint32_t)r;
#endif
    atomic_store_explicit(&w->finished, 1, memory_order_release);
#ifdef Z5_M1
    z5_trace_epoch(255);
    exit_task();
#endif
    /* Session storage includes this stack. Keep it until VM teardown. */
}

FxResult z5_run(unsigned index, uint32_t length, uint32_t caps, const uint8_t *pin,
                const FxModule *module, int short_name, volatile SessionTrace *trace) {
#ifdef Z5_M3_SD
    if (index >= worker_count || !module || !pin || !trace) return FX_ARGUMENT;
#else
    if (index >= sizeof workers / sizeof *workers || !module || !pin || !trace) return FX_ARGUMENT;
#endif
    Worker *w = &workers[index];
#ifdef Z5_M1
    uint32_t fresh = 0;
    if (!z5_compare32(&w->generation,&fresh,1u)) return FX_BUSY;
    w->owner_id = index+1u;
#endif
    if (w->session || w->allocation) return FX_BUSY;
    *trace = (SessionTrace){.stage=1};
    w->index = index;
    w->log = trace;
    w->length = length;
    w->caps = caps;
    memcpy(w->pin, pin, 32);
#ifdef Z5_M2_SD
    if (short_name) return FX_INTEGRITY;
#ifndef Z5_M3_SD
    if (!index) z5_power_cache_init(&z5_power_cache);
#endif
#else
    if (index == 1) use_alias = short_name;
#endif
    FxExecLayout layout;
    FxResult r = fx_port_session_layout_stacks(length, module->bytes, module->stacks, &layout);
    if (r != FX_OK) return r;
    if (layout.bytes > 8u*1024u*1024u) return FX_BUDGET;
    uint32_t size = layout.bytes + 4096u;
#ifdef Z5_DYNAMIC
    if (!admit_session(z5_pool_remaining(),size,length)) return FX_BUDGET;
#endif
#ifdef Z5_M3_SD
    M3Launch *launch=&m3_launch[index];
    *launch=(M3Launch){.bytes=size,.tables=layout.tables,.heap_before=z5_pool_remaining()};
#endif
    w->allocation = ((void *(*)(uint32_t, uint32_t))(uintptr_t)Z5_ALLOC)(size, 0);
    if (!w->allocation) return FX_BUDGET;
    r = fx_port_session_init_stacks(w->allocation, size, length, module->bytes, module->stacks,
                                    &w->session, &w->buf);
    if (r != FX_OK) {
#ifdef Z5_M3_SD
        m3_rollback(w,launch);
#else
        ((void (*)(void *))(uintptr_t)Z5_FREE)(w->allocation);
        w->allocation = 0;
#endif
        return r;
    }
    trace->stage = 2;
    r = fx_port_task_start(&w->task, entry, w, w->buf.kernel_stack, w->buf.stack_bytes);
    trace->task_id = (uint32_t)w->task.id;
#ifdef Z5_M3_SD
    if (r!=FX_OK) m3_rollback(w,launch);
#endif
    if (r != FX_OK) return r;
    unsigned wait_ticks = 3000;
#ifdef Z5_M2_SD
#if defined(Z5_M3_SD)
    wait_ticks = z5_packages[index].pinned_fk ? 60000u : 5000u;
#elif defined(Z5_DYNAMIC)
    wait_ticks = (caps & FX_SDK_FILES) ? 60000u : 12000u;
#elif defined(Z5_M2_BASE)
    wait_ticks = 12000;
#else
    if (index) wait_ticks = 12000;
#endif
#endif
    for (unsigned n = 0; n < wait_ticks; ++n) {
#ifdef Z5_M1
        if (cancelled(w)) {
            atomic_store(&w->cancel,1u);
            return FX_INTERRUPTED;
        }
#endif
        if (atomic_load_explicit(&w->finished, memory_order_acquire)) return (FxResult)trace->status;
        r = fx_port_task_delay_ticks(1);
#ifdef Z5_M1
#ifdef Z5_DYNAMIC
        if (r!=FX_OK) {
            if (!claim_start(&w->admission,TIMED_OUT)) return FX_OK;
            atomic_store(&w->cancel,1u);
            return FX_TIMEOUT;
        }
#else
        if (r != FX_OK) atomic_store(&w->cancel,1u);
#endif
#endif
        if (r != FX_OK) return r;
    }
#ifdef Z5_DYNAMIC
    if (!claim_start(&w->admission,TIMED_OUT)) return FX_OK;
#endif
#ifdef Z5_M1
    atomic_store(&w->cancel,1u);
#endif
    return FX_TIMEOUT;
}
