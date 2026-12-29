// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* Z5II C 1.20, isolated QEMU card experiment. See NOTICE.md. */
#include <stdatomic.h>
#include "fenestra_boot_control.h"
#include "fenestra_core_port.h"
#include "fenestra_port_services.h"
#include "fenestra_port_card_shim.h"
#include "fenestra_services.h"
#include "bindings.h"
#include "session.h"
#ifdef Z5_UI
#include "menu.h"
#endif

_Static_assert(FX_BOOT_LOADER_ABI == 3 && FX_CORE_PORT_ABI == 3, "wrong boot ABI");
_Static_assert(FX_PORT_SERVICES_ABI == 3 && FX_SERVICE_ABI == 1, "wrong service ABI");
_Static_assert(sizeof(FxCardPayloadBoot) == 144, "Loader v3");
_Static_assert(sizeof(FxCorePort) == 144, "Port v3");
_Static_assert(FX_MODULE_ENTRY_SERVICES == 1, "portable entry kind");

#ifdef Z5_M2_BASE
#include "m2_base.h"
#include "fenestra_memory.h"
Z5Package z5_packages[Z5_MODULES];
unsigned z5_count;
SessionTrace z5_extra[Z5_MODULES-2];
enum { COUNT = Z5_MODULES, PAGE = 4096u };
#else
enum { COUNT = 2, MASK = (1u << COUNT) - 1, LIMIT = 65536u, PAGE = 4096u };
typedef struct {
    const char *name, *id;
    uint32_t package_size, allowed;
    uint8_t digest[32];
} Pin;
static const Pin pins[COUNT] = {
    {"hello.wlm", "hello", Z5_HELLO_BYTES, FX_SDK_MENU, Z5_HELLO_DIGEST},
#ifdef Z5_M2_SD
    {"fk754.wlm", "fk754", Z5_FK_BYTES,
#else
    {"furrykon_fenestra_poc.wlm", "furrykon_fenestra_poc", Z5_FK_BYTES,
#endif
        FX_SDK_QUERY | FX_SDK_FILES | FX_SDK_BINDING, Z5_FK_DIGEST}
};
#ifndef Z5_M2_SD
static const char alias_poc[] = "furryk~1.wlm";
#endif
#endif
static const uint8_t portable[32] = FX_MODULE_PORTABLE_IDENTITY_INIT;
static const uint8_t identity[32] = Z5_EG;
typedef struct {
    uint32_t magic, version, phase, result, dir_count, seen, prepared, current;
    uint32_t native_error, fault, drive, loader_flags;
    uint64_t core, port;
    struct {
        uint32_t size, image, entry, entry_kind, caps, prepared;
        uint64_t base;
    } item[2];
    uint32_t short_alias, inspected;
} Trace;
_Static_assert(sizeof(Trace) == 136 && 256 + sizeof(Trace) < FX_BOOT_PAGE, "trace offsets");
static FxModule catalog[COUNT];
static _Atomic uint32_t active;
static volatile Trace *trace;
static _Atomic uint32_t *gate;
#include "z5_atomic.h"
#if defined(Z5_V050) && defined(__aarch64__)
#include "v050/rmw.inc"
#endif
#ifdef Z5_V050
#include "dma_card.h"
_Alignas(64) uint8_t v050_bounce[Z5_CHUNK];
_Atomic unsigned v050_dma_busy;
#endif
static const FxCardPayloadBoot *borrowed;
#ifdef Z5_M1
int z5_aborted(void) {
#ifdef Z5_V050
    if (atomic_load((const _Atomic uint32_t *)0x401ff6a8)) return 1;
#elif defined(Z5_M2_FULL)
    /* A cancellable drain must not permanently stop WLM workers. */
    if (atomic_load((const _Atomic uint32_t *)0x401ff6a8)==2) return 1;
#endif
    return !!(atomic_load(gate) & FX_BOOT_GATE_ABORT);
}
void z5_trace_epoch(uint32_t delta) {
    z5_add((_Atomic uint32_t *)((uintptr_t)gate + 0x684), delta);
}
#endif

static int equal(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}
static int same32(const uint8_t *a, const uint8_t *b) {
    for (unsigned i = 0; i != 32; ++i) if (a[i] != b[i]) return 0;
    return 1;
}
#ifdef Z5_DYNAMIC
/* General and Heap counters are diagnostic scalars only. No heap handle
 * enters the control page. The stock allocator owns both pool descriptors. */
_Atomic uint32_t z5_pools[8];
#ifdef Z5_M3_SD
#include "m3_status.h"
/* C 1.20 stock 88-byte report. Only used by a task on explicit QUERY. */
bool m3_read_pool(unsigned i,M3Pool *out) {
    return i<2 && m3_sample_pool((const volatile uintptr_t *)(0xa033664e0ull+32*i),
                                (M3ReadStats)0x4016e038,out);
}
#endif
static uint32_t pool_remaining(unsigned i) {
    const volatile uintptr_t *d=(const volatile uintptr_t *)(0xa033664e0ull+32*i);
    uintptr_t h=d[0], base=d[2];
    uint32_t size=(uint32_t)d[1];
    if (base<0xa00000000ull || base>=0xb00000000ull || size<24 || size>0xb00000 ||
        h<base || h-base>size-24 || (h&7)) return 0;
    uint64_t left=*(const volatile uint64_t *)(h+16);
    return h==d[0] && left<=size ? (uint32_t)left : 0;
}
uint32_t z5_pool_remaining(void) {
    uint32_t now=pool_remaining(0), low=atomic_load(&z5_pools[2]);
#ifdef Z5_V050
    for (unsigned i=0;i<8 && now<low;i++)
        if (z5_compare32(&z5_pools[2],&low,now)) break;
#else
    while (now<low && !atomic_compare_exchange_weak(&z5_pools[2],&low,now)) {}
#endif
    return now;
}
#if defined(Z5_M2_FULL) && !defined(Z5_V050)
static void *pool_allocate(unsigned bytes,unsigned pool,unsigned floor) {
    if (pool || (uint64_t)bytes+floor+128u>z5_pool_remaining()) {
#else
void *z5_general(unsigned bytes,unsigned pool) {
    if (pool || (uint64_t)bytes+Z5_FLOOR+128u>z5_pool_remaining()) {
#endif
        z5_add(&z5_pools[6],1);
        return NULL;
    }
    void *ptr=((void *(*)(unsigned,unsigned))Z5_POOL_ALLOC)(bytes,0);
    if (ptr) z5_add(&z5_pools[4],bytes);
    (void)z5_pool_remaining();
    return ptr;
}
#if defined(Z5_M2_FULL) && !defined(Z5_V050)
void *z5_general(unsigned bytes,unsigned pool) {
    /* The menu still requests its render buffer after publication. */
#ifdef Z5_M4
    return pool_allocate(bytes,pool,z5_vnvm_active() ? Z5_VNVM_FLOOR : z5_general_floor());
#else
    return pool_allocate(bytes,pool,z5_vnvm_active() ? Z5_VNVM_FLOOR : Z5_FLOOR);
#endif
}
static _Atomic unsigned menu_reserve;
unsigned z5_vnvm_floor(void) {
    return Z5_VNVM_FLOOR+atomic_load(&menu_reserve);
}
void *z5_vnvm_alloc(unsigned bytes,unsigned pool) {
    return pool_allocate(bytes,pool,z5_vnvm_floor());
}
#endif
void *z5_package_temp(unsigned bytes,unsigned requested) {
#ifdef Z5_M3_SD
    /* WL retains one extra byte to detect an overlong read. */
    if (requested!=1 || bytes>Z5_PACKAGE_LIMIT+1u) return NULL;
#else
    if (requested!=1 || bytes>65537) return NULL;
#endif
    z5_add(&z5_pools[5],bytes);
    return z5_general(bytes,0);
}
void z5_slot_stopped(unsigned index) { z5_and(&active,~(1u<<index)); }
bool z5_slot_online(unsigned index) { return !!(atomic_load(&active)&(1u<<index)); }
#endif
static void *allocate(uint32_t n, uint32_t flags) {
    return ((void *(*)(uint32_t, uint32_t))(uintptr_t)Z5_ALLOC)(n, flags);
}
static void release(void *ptr) {
    if (ptr) ((void (*)(void *))(uintptr_t)Z5_FREE)(ptr);
}
static void fault(FxPlatformOwner *owner, FxResult error) {
    (void)owner;
    if (trace) trace->fault = (uint32_t)error;
}
static uint32_t loaded(const char *id) {
#ifdef Z5_M2_BASE
    for (unsigned i = 0; i < z5_count; ++i)
        if (equal(z5_packages[i].id, id) && (atomic_load(&active) & (1u << i))) return 1;
#else
    for (unsigned i = 0; i < COUNT; ++i)
        if (equal(pins[i].id, id) && (atomic_load(&active) & (1u << i))) return 1;
#endif
    return 0;
}
static FxResult no_ui(void) { return FX_CAPABILITY; }
static FxResult no_owner_ui(FxPlatformOwner *owner) { (void)owner; return FX_CAPABILITY; }

/* No hardware GUI/IPC services in the headless bring-up. Required immutable
 * profile objects are present in RX with all unimplemented members absent. */
#ifdef Z5_M3_SD
#include "m3_display.h"
#else
_Alignas(8) static const FxNativeDisplayProfile display = {0};
#endif
_Alignas(8) static const FxNativeUiDispatchProfile ui = {0};
_Alignas(8) static const FxNativeFontProfile font = {0};
_Alignas(8) static const FxNativePtpProfile ptp = {0};
_Alignas(8) static const FxNativeLinuxProfile ipc = {0};
_Alignas(8) static const FxNativeRtosProfile rtos = {0};
_Alignas(8) static const FxStartupFileProfile startup = {0};
static const FxPortServicesV3 services = {
    .abi = FX_PORT_SERVICES_ABI, .bytes = sizeof(FxPortServicesV3),
    .callbacks = {.allocate = allocate, .release = release, .module_fault = fault,
        .module_loaded = loaded, .apps_flush_native = no_ui, .ui_flush_owner = no_owner_ui},
#ifdef Z5_M3_SD
    .display_ui = {.display = &z5_display, .ui_dispatch = &ui, .font = &font},
#else
    .display_ui = {.display = &display, .ui_dispatch = &ui, .font = &font},
#endif
    .comm = {.ptp = &ptp, .linux_ipc = &ipc, .rtos = &rtos, .startup_files = &startup}
};

#ifdef Z5_M2_BASE
#ifdef Z5_M2_FULL
#include "dma_card.h"
#endif
#ifdef Z5_M4
#include "fenestra_core_runtime.h"
#endif
#include "m2_catalog.h"
#else
static FxResult discover(void) {
    typedef uint32_t (*Open)(const char *, int32_t *);
    typedef uint32_t (*Next)(int32_t, void *);
    typedef uint32_t (*Close)(int32_t);
    int32_t fd = -1;
    uint32_t err = ((Open)(uintptr_t)Z5_DIR_OPEN)("A:\\FENESTRA", &fd);
    if (err || fd < 0) { trace->native_error = err; return FX_IO; }
    FxResult result = FX_BOUNDS;
    for (unsigned i = 0; i < 128; ++i) {
        _Alignas(8) uint8_t data[0x220] = {0};
        char name[64];
        err = ((Next)(uintptr_t)Z5_DIR_NEXT)(fd, data);
        if (err == UINT32_C(0x80000030)) {
#ifdef Z5_M1
            result = (trace->seen & 1u) ? FX_OK : FX_EMPTY;
#else
            result = trace->seen == MASK ? FX_OK : FX_EMPTY;
#endif
            break;
        }
        if (err) { trace->native_error = err; result = FX_IO; break; }
        trace->dir_count++;
        if (data[0x20e] & 0x18u) continue;
        fx_port_decode_module_dirent_name(data, name, sizeof name);
        for (unsigned j = 0; j < COUNT; ++j) {
            if (!equal(name, pins[j].name)) {
#ifdef Z5_M2_SD
                continue;
#else
                /* The virtual card has one fixed 8.3 alias. A match is only
                 * a candidate; the entire file must still match its pin. */
                if (j != 1 || !equal(name, alias_poc)) continue;
                trace->short_alias |= 1u << j;
#endif
            }
            uint64_t n = 0;
            for (unsigned k = 0; k < 8; ++k)
                n |= (uint64_t)data[0x218u + k] << (k * 8u);
            if ((trace->seen & (1u << j)) || n != pins[j].package_size) {
                result = FX_INTEGRITY;
                goto done;
            }
            trace->seen |= 1u << j;
        }
    }
done:
    err = ((Close)(uintptr_t)Z5_DIR_CLOSE)(fd);
    if (err) { trace->native_error = err; return FX_CLOSE; }
    return result;
}

static FxResult accept_package(void *ctx, const void *file, uint32_t n) {
    unsigned i = *(const unsigned *)ctx;
    const uint8_t *bytes = file;
    if (i >= COUNT || n != pins[i].package_size || n < 128u ||
        bytes[8] != 2 || !same32(bytes + 24, portable)) return FX_INTEGRITY;
    uint8_t digest[32];
    FxModule *m = &catalog[i];
    FxResult r = fx_module_inspect_digest(bytes, n, identity, pins[i].allowed, LIMIT, m, digest);
    if (r != FX_OK) return r;
    if (!same32(digest, pins[i].digest)) return FX_INTEGRITY;
    if (m->prepared || m->entry_abi != FX_MODULE_ENTRY_SERVICES ||
        m->required_capabilities != pins[i].allowed) return FX_CAPABILITY;
    trace->item[i].size = n;
    trace->item[i].image = m->bytes;
    trace->item[i].entry = m->entry_offset;
    trace->item[i].entry_kind = m->entry_abi;
    trace->item[i].caps = (uint32_t)m->required_capabilities;
    trace->inspected |= 1u << i;
    return FX_OK;
}

static FxResult load_all(void) {
    trace->phase = 2;
    FxResult r = discover();
    if (r != FX_OK) return r;
    trace->phase = 3;
    for (unsigned i = 0; i < COUNT; ++i) {
#ifdef Z5_M1
        if (!(trace->seen & (1u << i))) continue;
#endif
        trace->current = i;
        if (atomic_load(gate) & FX_BOOT_GATE_ABORT) return FX_INTERRUPTED;
        char path[64] = "A:\\FENESTRA\\";
        unsigned k = sizeof("A:\\FENESTRA\\") - 1;
#ifdef Z5_M2_SD
        const char *leaf = pins[i].name;
#else
        const char *leaf = trace->short_alias & (1u << i) ? alias_poc : pins[i].name;
#endif
        for (const char *p = leaf; *p; ++p) {
            if (k >= sizeof(path) - 1u) return FX_BOUNDS;
            path[k++] = *p;
        }
        path[k] = '\0';
        r = fx_card_boot_read(borrowed->io, path, 128u, pins[i].package_size,
                              25u, 5000u, accept_package, &i);
        if (r != FX_OK) return r;
    }
#ifdef Z5_M1
    if (trace->inspected != trace->seen) return FX_STATE;
#else
    if (trace->inspected != MASK) return FX_STATE;
#endif
    trace->phase = 4;
    for (unsigned i = 0; i < COUNT; ++i) {
#ifdef Z5_M1
        if (!(trace->seen & (1u << i))) continue;
#endif
        trace->current = i;
        volatile SessionTrace *log = (volatile SessionTrace *)(borrowed->alias_address + 512u + i * 512u);
        if (atomic_load(gate) & (FX_BOOT_GATE_ABORT | FX_BOOT_GATE_BARRIER_EXPIRED))
            return FX_INTERRUPTED;
        atomic_store(&active, 1u << i);
        r = z5_run(i, pins[i].package_size, pins[i].allowed, pins[i].digest, &catalog[i],
                   !!(trace->short_alias & (1u << i)), log);
        atomic_store(&active, 0u);
        if (r != FX_OK) return r;
        trace->item[i].base = log->base;
        trace->item[i].prepared = 1;
        trace->prepared |= 1u << i;
    }
    trace->phase = 5;
    return FX_OK;
}

#endif

FxResult z5_install(const FxCardPayloadBoot *b) {
    if (!b || b->abi != FX_CARD_PAYLOAD_ABI || b->bytes < sizeof *b ||
        b->loader_abi != FX_BOOT_LOADER_ABI || !b->alias_address ||
        (b->alias_address & (PAGE - 1u)) || !b->io || !b->application ||
        !same32(b->application, identity) || !equal(b->target, Z5_TAG) ||
#ifdef Z5_M2_FULL
        (b->boot_drive != 'A' && b->boot_drive != 'B') ||
        b->boot_drive != 'A'+atomic_load((_Atomic uint32_t *)(b->alias_address+0x6a0)))
        return FX_ARGUMENT;
    z5_drive=(char)b->boot_drive;
#else
        b->boot_drive != 'A') return FX_ARGUMENT;
#endif
    FxImageBounds bounds;
    fx_core_image_bounds(&bounds);
    if (!bounds.port_rx_begin || bounds.core_rx_begin != b->image_base) return FX_STATE;
    volatile Trace *t = (volatile Trace *)(b->alias_address + 256u);
    *t = (Trace){.magic = UINT32_C(0x5135535a), .version = 2, .phase = 1,
        .drive = b->boot_drive, .loader_flags = b->loader_flags,
        .core = bounds.core_rx_begin, .port = bounds.port_rx_begin};
    gate = (_Atomic uint32_t *)(b->alias_address + 4u);
    trace = t;
#ifdef Z5_UI
    z5_menu_init(b->alias_address + 1536u);
#endif
    uint32_t old = atomic_load(gate);

#ifdef Z5_V050
    unsigned budget_committed=8;
#endif
    do {
#ifdef Z5_V050
        if (!budget_committed--) return FX_BUSY;
#endif
        if (old & (FX_BOOT_GATE_ABORT | FX_BOOT_GATE_BARRIER_EXPIRED)) return FX_INTERRUPTED;
        if (old & (FX_BOOT_GATE_COMMITTING | FX_BOOT_GATE_COMMITTED)) return FX_BUSY;
    } while (!z5_gate_try(gate, &old, old | FX_BOOT_GATE_COMMITTED));
    borrowed = b;
    return FX_OK;
}

#ifdef Z5_V050
#include "v050/menu_retry.h"
#endif
static FxResult z5_attach(void) {
    if (!borrowed) return FX_STATE;
    uint32_t old = atomic_load(gate);
    const uint32_t abort = FX_BOOT_GATE_ABORT | FX_BOOT_GATE_BARRIER_EXPIRED;

#ifdef Z5_V050
    unsigned budget_attached=8;
#endif
    do {
#ifdef Z5_V050
        if (!budget_attached--) return FX_BUSY;
#endif
        if (old & abort) return FX_INTERRUPTED;
        if (old & FX_BOOT_GATE_ATTACHED) return FX_BUSY;
    } while (!z5_gate_try(gate, &old, old | FX_BOOT_GATE_ATTACHED));
#ifdef Z5_DYNAMIC
    z5_pools[0]=pool_remaining(0);
    z5_pools[1]=pool_remaining(1);
    z5_pools[2]=z5_pools[0];
#endif
#ifdef Z5_M4
    FxResult r=z5_full_start(borrowed->alias_address);
    if (r==FX_OK) r=fx_core_runtime_init(&services);
    if (r==FX_OK) r=load_all();
#else
    FxResult r = load_all();
#endif
#ifdef Z5_M3_SD
    z5_workers_release_unused();
#endif
    borrowed = 0;
#ifndef Z5_DYNAMIC
    if (r == FX_OK && trace->fault) r = FX_STATE;
#endif
#ifdef Z5_UI
    if (r == FX_OK && !(atomic_load(gate) & abort)) {
#ifndef Z5_M2_BASE
        atomic_store(&active, 1u);
#endif
#ifdef Z5_DYNAMIC
#ifdef Z5_V050
        r=v050_publish_menu();
        if (r==FX_OK && !z5_aborted()) z5_full_post_menu();
#else
        for (unsigned tries=0;;++tries) {
            r=z5_menu_publish();
#ifdef Z5_M2_FULL
            /* Place permanent buffers before the stock startup peak. Keep
             * room for a later menu swap, including during optional replay. */
            if (!tries && (r==FX_OK || r==FX_BUSY) && !z5_aborted()) {
                if (r==FX_BUSY) atomic_store(&menu_reserve,Z5_MENU_RESERVE);
                z5_full_post_menu();
            }
#endif
            if (r!=FX_BUSY || z5_aborted()) break;
            if (tries==100) { z5_ui->reason=FX_BUSY; r=FX_OK; break; }
            ((int32_t (*)(uint32_t))Z5_TASK_DELAY)(20);
        }
#ifdef Z5_M2_FULL
        atomic_store(&menu_reserve,0);
#endif
#endif
        z5_pools[3]=pool_remaining(1);
        z5_pools[7]=z5_pool_remaining();
#else
        r = z5_menu_publish();
#endif
    }
    if (r != FX_OK || (atomic_load(gate) & abort)) {
        z5_menu_cancel();
        atomic_store(&active, 0u);
    }
#endif
    if (r == FX_OK) {
        old = atomic_load(gate);

#ifdef Z5_V050
        unsigned budget_ready=8;
#endif
        do {
#ifdef Z5_V050
            if (!budget_ready--) { r=FX_BUSY; break; }
#endif
            if (old & abort) { r = FX_INTERRUPTED; break; }
        } while (!z5_gate_try(gate, &old, old | FX_BOOT_GATE_READY));
    }
#ifdef Z5_M2_BASE
    if (r != FX_OK) z5_or(gate, FX_BOOT_GATE_ABORT);
#endif
#if defined(Z5_M3_SD) && !defined(Z5_V050)
    if (r==FX_OK) m3_boot_complete();
#endif
    trace->result = (uint32_t)r;
    return r;
}

/* No firmware event hook is installed. This entry is deliberately dormant. */
#ifdef Z5_M2_FULL
#define z5_dispatch z5_port_dispatch
#endif
static uint64_t z5_dispatch(void *message, uint32_t sync) {
    (void)message; (void)sync;
    return FX_CAPABILITY;
}

__attribute__((used, section(".fx_card_header")))
const FxCorePort z5_header = {
    .magic = FX_CORE_PORT_MAGIC, .abi = FX_CORE_PORT_ABI, .header_bytes = sizeof(FxCorePort),
    .application = Z5_EG, .core_abi = Z5_CORE_ABI,
    .install = (uintptr_t)z5_install, .attach = (uintptr_t)z5_attach,
    .dispatch = (uintptr_t)z5_dispatch, .services = (uintptr_t)&services
};
