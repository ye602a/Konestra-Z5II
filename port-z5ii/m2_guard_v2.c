// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "z5_safe_format_vnvm_v2.h"

_Static_assert(sizeof(uintptr_t) == 8 && offsetof(z5_schema, bytes) == 8, "LP64");
_Static_assert(ATOMIC_INT_LOCK_FREE == 2, "event path requires lock-free word");
enum { PHASE_MASK = 7, USER = 8 };
#define DDR_LO UINT64_C(0xa00000000)
#define DDR_HI UINT64_C(0xa40000000)
#define NOR_LO UINT64_C(0x40160000)
#define NOR_HI UINT64_C(0x45980000)

#if defined(__aarch64__)
static uint64_t native_probe(void *ctx, uintptr_t va, bool write)
{
    (void)ctx;
    uint64_t saved, flags, par;
    __asm__ volatile("mrs %0, daif\n\tmsr daifset, #15\n\tmrs %1, par_el1"
                     : "=r"(flags), "=r"(saved) :: "memory");
    if (write)
        __asm__ volatile("at s1e1w, %0" :: "r"(va) : "memory");
    else
        __asm__ volatile("at s1e1r, %0" :: "r"(va) : "memory");
    __asm__ volatile("isb\n\tmrs %0, par_el1\n\tmsr par_el1, %1\n\tmsr daif, %2"
                     : "=&r"(par) : "r"(saved), "r"(flags) : "memory");
    return par;
}
static void *native_map(void *ctx, uintptr_t va, uint32_t size)
{
    (void)ctx;
    (void)size;
    return (void *)va;
}
static bool native_lock(void *obj)
{
    return ((int (*)(void *))0x40d318f8)(obj) == 1;
}
static void native_unlock(void *obj)
{
    ((void (*)(void *))0x40d318e4)(obj);
}
static int native_read(void *ctx, z5_op op, uint32_t id, uintptr_t x1, uintptr_t x2)
{
    (void)ctx;
    /* R119 U31 original instruction + continuation. Never re-enter a hook. */
    if (op == Z5_READ_BLOCK)
        return ((int (*)(uint32_t, void *, uint32_t))0x401f8270)(id, (void *)x1, (uint32_t)x2);
    return ((int (*)(uint32_t, void *, void *))0x401f82f0)(id, (void *)x1, (void *)x2);
}
static uint32_t native_attr(void *ctx, const char *path, uint32_t attr)
{
    (void)ctx;
    return ((uint32_t (*)(const char *, uint32_t))0x402e70a0)(path, attr);
}
static uint32_t native_unlink(void *ctx, const char *path)
{
    (void)ctx;
    return ((uint32_t (*)(const char *))0x402e6f60)(path);
}
static uint32_t native_rmdir(void *ctx, const char *path)
{
    (void)ctx;
    return ((uint32_t (*)(const char *))0x402e7138)(path);
}
static bool native_path(void *ctx, const char *path)
{
    (void)ctx;
    for (unsigned i = 0; i < 256; ++i) {
        if (!path[i])
            return true;
        if ((unsigned char)path[i] >= 128)
            return false; /* narrow wrapper requires lossless ASCII alias */
    }
    return false;
}
void z5_bind_c120(z5_port *p)
{
    p->probe = native_probe;
    p->map = native_map;
    p->lock = native_lock;
    p->unlock = native_unlock;
    p->stock_read = native_read;
    p->setattr = native_attr;
    p->unlink = native_unlink;
    p->rmdir = native_rmdir;
    p->representable = native_path;
}
#endif

static void *checked(const z5_port *p, uintptr_t a, uint32_t n, bool write, bool drive)
{
    bool nor = drive && !write && a >= NOR_LO && a < NOR_HI;
    uintptr_t hi = nor ? NOR_HI : DDR_HI;
    if (!n || a < (nor ? NOR_LO : DDR_LO) || a >= hi || n > hi - a)
        return NULL;
    for (uintptr_t page = a & ~4095ULL; page < a + n; page += 4096) {
        uint64_t par = p->probe(p->ctx, page, write);
        /* Demand identity on the pinned profile, including interior pages. */
        if ((par & 1) || (par & UINT64_C(0x000ffffffffff000)) != page)
            return NULL;
    }
    return p->map(p->ctx, a, n);
}

z5_phase z5_state(const z5_guard *g)
{
    return (z5_phase)(atomic_load(&g->gate) & PHASE_MASK);
}
unsigned z5_faults(const z5_guard *g)
{
    return atomic_load(&g->faults);
}
static bool transition(z5_guard *g, unsigned from, unsigned to)
{
    unsigned old = atomic_load(&g->gate);
    while ((old & PHASE_MASK) == from) {
        if (atomic_compare_exchange_weak(&g->gate, &old, (old & ~(unsigned)PHASE_MASK) | to))
            return true;
    }
    return false;
}
void z5_event(z5_guard *g, unsigned event, bool unsafe)
{
    if (unsafe || event == 24 || (event >= 26 && event <= 28)) {
        unsigned old = atomic_load(&g->gate);
        while ((old & PHASE_MASK) < Z5_EMERGENCY_ABORT) {
            if (atomic_compare_exchange_weak(&g->gate, &old,
                    (old & ~(unsigned)PHASE_MASK) | Z5_EMERGENCY_ABORT)) {
                atomic_fetch_or(&g->faults, Z5_MEDIA_FAULT);
                break;
            }
        }
    } else if (event == 9 || event == 12) {
        (void)transition(g, Z5_SHUTDOWN_DRAIN, Z5_RUNNING);
    } else if (event == 8 || event == 11) {
        if (!transition(g, Z5_BOOT, Z5_EMERGENCY_ABORT))
            (void)transition(g, Z5_RUNNING, Z5_SHUTDOWN_DRAIN);
    }
}
bool z5_cancelled(const z5_guard *g)
{
    return z5_state(g) >= Z5_EMERGENCY_ABORT;
}
bool z5_slots_ok(const z5_mount pinned[2], const z5_mount current[2])
{
    for (unsigned i = 0; i < 2; ++i) {
        const z5_mount *a = &pinned[i], *b = &current[i];
        if (!a->known || !b->known || a->epoch != b->epoch || a->present != b->present)
            return false;
        if (!a->present) {
            if (!i)
                return false; /* this module owns only A */
            continue;
        }
        if (a->name != (char)('A'+i) || b->name != a->name || a->index >= 2 ||
            b->index != a->index || a->status || b->status || a->state != 2 ||
            b->state != 2 || a->result != 4 || b->result != 4 ||
            !a->markers_clear || !b->markers_clear)
            return false;
    }
    return !current[1].present || current[0].index != current[1].index;
}
bool z5_ready(z5_guard *g)
{
    if (z5_cancelled(g))
        return false;
    if (!g->p->media(g->p->ctx)) {
        if (g->p->same_card && g->p->same_card(g->p->ctx)) return false;
        z5_event(g, 0, true);
    }
    return !z5_cancelled(g);
}
static bool take(z5_guard *g, void *obj)
{
    if (g->p->lock(obj))
        return true;
    atomic_fetch_or(&g->faults, Z5_LOCK_FAULT);
    return false;
}

z5_guard *z5_create(const z5_port *p)
{
    if (!p || (p->drive && p->drive!='A' && p->drive!='B') || !p->features || (p->features & ~3u) || !p->alloc || !p->release ||
        !p->card_lock || !p->lock || !p->unlock || !p->probe || !p->map || !p->media)
        return NULL;
    if ((p->features & Z5_VNVM) && (!p->load || !p->save || !p->stock_read ||
        !p->shadow_lock || !p->allocation_lock || p->card_lock == p->shadow_lock ||
        p->shadow_lock == p->allocation_lock || p->card_lock == p->allocation_lock))
        return NULL;
    if ((p->features & Z5_SAFE_FORMAT) && (!p->stat || !p->list || !p->setattr ||
        !p->unlink || !p->rmdir || !p->representable))
        return NULL;
    z5_guard *g = p->alloc(p->ctx, sizeof *g, 0);
    if (!g)
        return NULL;
    g->p = p;
    atomic_init(&g->gate, Z5_BOOT);
    atomic_init(&g->faults, 0);
    atomic_init(&g->format_step, 0);
    g->retry = 0;
    for (unsigned i = 0; i < Z5_COUNT; ++i) {
        z5_shadow *s = &g->slot[i];
        atomic_init(&s->data, NULL);
        s->active = 1;
        s->generation = s->since = 0;
        s->dirty = s->erased = false;
    }
    atomic_init(&g->scratch, NULL);
    if (p->features & Z5_VNVM) {
        g->scratch = p->alloc(p->ctx, Z5_SCRATCH, 0);
        if (!g->scratch) {
            p->release(p->ctx, g);
            return NULL;
        }
    }
    return g;
}
static void free_buffers(z5_guard *g)
{
    const z5_port *p = g->p;
    for (unsigned i = 0; i < Z5_COUNT; ++i)
        if (g->slot[i].data)
            p->release(p->ctx, g->slot[i].data);
    if (g->scratch)
        p->release(p->ctx, g->scratch);
}
void z5_dispose(z5_guard *g)
{
    free_buffers(g);
    g->p->release(g->p->ctx, g);
}

/* Single publication, no loser allocations, no allocator under shadow_lock. */
static bool ensure(z5_guard *g, unsigned i)
{
    z5_shadow *s = &g->slot[i];
    const z5_port *p = g->p;
    if (s->data)
        return true;
    if (!take(g, p->allocation_lock))
        return false;
    if (!s->data)
        s->data = p->alloc(p->ctx, z5_specs[i].bytes, 0);
    p->unlock(p->allocation_lock);
    return s->data != NULL;
}
static bool restore(z5_guard *g, unsigned i)
{
    const z5_port *p = g->p;
    z5_shadow *s = &g->slot[i];
    bool present = false;
    for (unsigned k = 0; k < 2; ++k) {
        char path[32];
        z5_path(path, i, k);
        if (p->drive) path[0]=p->drive;
        uint32_t n = 0;
        if (!z5_ready(g))
            return false;
        int rc = p->load(p->ctx, g, path, g->scratch, Z5_SCRATCH, &n);
        if (rc == 1)
            continue;
        present = true;
        if (rc == 2)
            continue;
        if (rc || n > Z5_SCRATCH)
            return false; /* uncertain I/O never becomes an absent slot */
        z5_job j;
        if (!z5_decode(g->scratch, n, i, &j) || j.gen <= s->generation)
            continue;
        if (!ensure(g, i))
            return false;
        s->generation = j.gen;
        s->active = (uint8_t)k;
        s->erased = !j.bytes;
        z5_copy(s->data, g->scratch + Z5_HEADER, j.bytes);
    }
    return !present || s->generation;
}

bool z5_boot(z5_guard *g)
{
    const z5_port *p = g->p;
    if (z5_state(g) != Z5_BOOT)
        return false;
    if (g->scratch) {
        void *live[Z5_COUNT];
        /* Reserve both shutdown writers before any optional replay. */
        for (unsigned i = 0; i < Z5_COUNT; ++i)
            if ((z5_specs[i].id == 0x10 || z5_specs[i].id == 0x57) && !ensure(g, i))
                goto fail;
        for (unsigned i = 0; i < Z5_COUNT; ++i) {
            if (!restore(g, i))
                goto fail;
            live[i] = checked(p, z5_specs[i].live, z5_specs[i].bytes, true, false);
            if (!live[i])
                goto fail;
        }
        /* Caller holds the boot barrier, no consumer or hook can observe a
           partial replay. Once copying starts, finish the whole RAM batch. */
        if (!z5_ready(g))
            goto fail;
        for (unsigned i = 0; i < Z5_COUNT; ++i)
            if (g->slot[i].generation && !g->slot[i].erased)
                z5_copy(live[i], g->slot[i].data, z5_specs[i].bytes);
    }
    if (z5_ready(g) && transition(g, Z5_BOOT, Z5_RUNNING))
        return true;
fail:
    atomic_fetch_or(&g->faults, Z5_BOOT_FAULT);
    (void)transition(g, Z5_BOOT, Z5_EMERGENCY_ABORT);
    return false;
}

bool z5_enable_vnvm(z5_guard *g)
{
    const z5_port *p = g->p;
    if (z5_state(g) != Z5_RUNNING || g->scratch || !p->load || !p->save ||
        !p->stock_read || !p->allocation_lock || !p->shadow_lock)
        return false;
    z5_guard staged = {.p = p};
    for (unsigned i = 0; i < Z5_COUNT; ++i)
        staged.slot[i].active = 1;
    staged.scratch = p->alloc(p->ctx, Z5_SCRATCH, 0);
    if (!staged.scratch)
        return false;
    if (!z5_boot(&staged)) {
        free_buffers(&staged);
        return false;
    }
    for (unsigned i = 0; i < Z5_COUNT; ++i)
        g->slot[i] = staged.slot[i];
    atomic_store(&g->scratch, atomic_load(&staged.scratch));
    return true;
}

static int format(z5_guard *g, uintptr_t arg)
{
    const z5_port *p = g->p;
    /* Probe only through the terminator, even at a page boundary. */
    atomic_store(&g->format_step, 1);
    const char *d = checked(p, arg, 2, false, true);
    if (!d) return Z5_FMT_ERROR;
    if (d[1]) {
        if (d[1] != ':') return Z5_FMT_ERROR;
        d = checked(p, arg, 3, false, true);
        if (!d) return Z5_FMT_ERROR;
        if (d[2]) {
            if (d[2] != '\\' && d[2] != '/') return Z5_FMT_ERROR;
            d = checked(p, arg, 4, false, true);
            if (!d || d[3]) return Z5_FMT_ERROR;
        }
    }
    unsigned drive=(unsigned char)d[0] & ~32u;
    if (drive!='A' && drive!='B') return Z5_FMT_ERROR;
    if (drive!=(unsigned)(p->drive ? p->drive : 'A')) return Z5_PASS;
    atomic_store(&g->format_step, 2);
    if (!take(g, p->card_lock))
        return Z5_FMT_ERROR;
    int rc = z5_state(g) == Z5_RUNNING ? z5_safe_format(g) : Z5_FMT_ERROR;
    p->unlock(p->card_lock);
    return rc;
}
static int data(z5_guard *g, unsigned i, z5_op op, uintptr_t x1, uintptr_t x2, uint64_t now)
{
    const z5_port *p = g->p;
    z5_shadow *s = &g->slot[i];
    uint32_t n = z5_specs[i].bytes;
    bool read = op == Z5_READ_BLOCK || op == Z5_READ_SCHEMA;
    bool erase = op == Z5_ERASE_BLOCK;
    void *buf = NULL;
    if (!erase) {
        uintptr_t ptr = x1;
        uint32_t len = (uint32_t)x2;
        if (op == Z5_READ_SCHEMA || op == Z5_WRITE_SCHEMA) {
            z5_schema d;
            const void *desc = checked(p, x1, 12, false, false);
            if (!desc)
                return -1;
            z5_copy(&d, desc, 12);
            ptr = d.ptr;
            len = d.bytes;
        }
        if (len != n || !(buf = checked(p, ptr, n, read, false)))
            return -1;
    }
    if (read) {
        if (!take(g, p->shadow_lock))
            return -1;
        bool erased = s->erased;
        p->unlock(p->shadow_lock);
        if (erased)
            return 0;
        int result = p->stock_read(p->ctx, op, z5_specs[i].id, x1, x2) & 1;
        if (!take(g, p->shadow_lock))
            return -1;
        if (s->erased) {
            result = 0;
        } else if (s->generation) {
            z5_copy(buf, s->data, n);
            result = 1;
        }
        p->unlock(p->shadow_lock);
        return result;
    }
    if (!ensure(g, i) || !take(g, p->shadow_lock))
        return -1;
    int result = -1;
    if (s->generation != UINT64_MAX && !z5_cancelled(g)) {
        if (!erase)
            z5_copy(s->data, buf, n);
        ++s->generation;
        s->since = now;
        s->dirty = true;
        s->erased = erase;
        result = 1;
    }
    p->unlock(p->shadow_lock);
    return result;
}

/* Count admission and phase in a single CAS. Sealing can never overlook a
   writer waiting on allocation or an already admitted blocking lock. */
int z5_dispatch(z5_guard *g, z5_op op, uintptr_t x0, uintptr_t x1, uintptr_t x2, uint64_t now)
{
    unsigned i = 0;
    bool fmt = op == Z5_FORMAT || op == Z5_FORMAT_MBR;
    if (fmt) {
        atomic_store(&g->format_step, 0);
        if (!(g->p->features & Z5_SAFE_FORMAT))
            return Z5_PASS;
    } else {
        if (!g->scratch || (unsigned)op > Z5_ERASE_BLOCK)
            return Z5_PASS;
        while (i < Z5_COUNT && z5_specs[i].id != (uint32_t)x0)
            ++i;
        if (i == Z5_COUNT)
            return Z5_PASS;
    }
    unsigned old = atomic_load(&g->gate);
    for (;;) {
        unsigned phase = old & PHASE_MASK;
        if (phase == Z5_RELEASED)
            return Z5_PASS;
        if ((phase != Z5_RUNNING && phase != Z5_SHUTDOWN_DRAIN) || old > UINT32_MAX - USER) {
            atomic_fetch_or(&g->faults, fmt ? Z5_FORMAT_FAULT : Z5_DATA_FAULT);
            return fmt ? Z5_FMT_ERROR : 0;
        }
        if (atomic_compare_exchange_weak(&g->gate, &old, old + USER))
            break;
    }
    int rc = fmt ? format(g, x0) : data(g, i, op, x1, x2, now);
    if (fmt && rc == Z5_FMT_ERROR)
        atomic_fetch_or(&g->faults, Z5_FORMAT_FAULT);
    if (!fmt && rc < 0) {
        atomic_fetch_or(&g->faults, Z5_DATA_FAULT);
        rc = 0;
    }
    atomic_fetch_sub(&g->gate, USER);
    return rc;
}
bool z5_seal(z5_guard *g)
{
    return transition(g, Z5_SHUTDOWN_DRAIN, Z5_SEALED);
}

static bool flush_one(z5_guard *g, unsigned i, uint64_t now, bool force)
{
    const z5_port *p = g->p;
    z5_shadow *s = &g->slot[i];
    if (!take(g, p->shadow_lock))
        return false;
    if (!s->dirty || (!force && (now < s->since || now - s->since < 300))) {
        p->unlock(p->shadow_lock);
        return true;
    }
    z5_job j = {s->generation, s->erased ? 0 : z5_specs[i].bytes, s->active ^ 1u};
    z5_copy(g->scratch + Z5_HEADER, s->data, j.bytes);
    p->unlock(p->shadow_lock);

    z5_encode(g->scratch, i, &j);
    char path[32];
    z5_path(path, i, j.slot);
    if (p->drive) path[0]=p->drive;
    if (!z5_ready(g) || p->save(p->ctx, g, path, g->scratch, j.bytes + Z5_HEADER) ||
        !z5_ready(g) || !take(g, p->shadow_lock))
        return false;
    s->active = (uint8_t)j.slot;
    s->dirty = s->generation != j.gen;
    p->unlock(p->shadow_lock);
    return true;
}
static z5_progress poll_locked(z5_guard *g, uint64_t now)
{
    unsigned before = atomic_load(&g->gate);
    unsigned phase = before & PHASE_MASK;
    if (phase == Z5_RELEASED)
        return Z5_DRAINED;
    if (phase == Z5_BOOT || phase == Z5_EMERGENCY_ABORT)
        return Z5_IO_ERROR;
    bool force = phase == Z5_SHUTDOWN_DRAIN || phase == Z5_SEALED;
    if ((!force && now < g->retry) || (phase == Z5_SEALED && before != Z5_SEALED))
        return Z5_PENDING;
    if (g->scratch) {
        for (unsigned i = 0; i < Z5_COUNT; ++i) {
            if (z5_cancelled(g) || !flush_one(g, i, now, force)) {
                atomic_fetch_or(&g->faults, Z5_SAVE_FAULT);
                g->retry = now > UINT64_MAX - 1000 ? UINT64_MAX : now + 1000;
                return Z5_IO_ERROR;
            }
        }
    }
    g->retry = 0;
    /* Only a full forced pass begun AFTER the producer fence can release. */
    if (before == Z5_SEALED) {
        unsigned expected = Z5_SEALED;
        if ((z5_faults(g) & (Z5_LOCK_FAULT | Z5_DATA_FAULT)) || !z5_ready(g) ||
            !atomic_compare_exchange_strong(&g->gate, &expected, Z5_RELEASED))
            return Z5_IO_ERROR;
        return Z5_DRAINED;
    }
    return z5_cancelled(g) ? Z5_IO_ERROR : Z5_PENDING;
}
z5_progress z5_flush_task(z5_guard *g, uint64_t now)
{
    if (!take(g, g->p->card_lock))
        return Z5_IO_ERROR;
    z5_progress r = poll_locked(g, now);
    g->p->unlock(g->p->card_lock);
    return r;
}
