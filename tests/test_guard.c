// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#define _GNU_SOURCE
#include "z5_safe_format_vnvm_v2.h"
#include "z5_dual_slot.h"
#include "internal/nvm_virtual_codec.h"
#include <assert.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#define A 0x41f1c9f9u
#define B 0x4297c4f9u
#define LIVE 0xa03e90000ull
#define ARG 0xa00000000ull
#define DESC (ARG + 0x40000)
static unsigned char live[0xf0000], arg[0x41000];
static uintptr_t bad_page, alias_page;
static bool online = true;
static const z5_mount mounts[2] = {
    {18, 2, 4, 1, 0, 'A', true, true, true},
    {10, 2, 4, 0, 0, 'B', true, true, true}
};
static z5_mount current[2];
static bool media(void *ctx) { (void)ctx; return online && z5_slots_ok(mounts, current); }
static uint64_t probe(void *ctx, uintptr_t a, bool wr)
{
    (void)ctx;
    if (a < ARG)
        assert(!wr);
    if (a == bad_page)
        return 1;
    return a == alias_page ? 0x40000000u : a;
}
static void *map(void *ctx, uintptr_t a, uint32_t n)
{
    (void)ctx;
    if (a == A || a == B)
        return (void *)a;
    if (a >= LIVE && a+n <= LIVE + sizeof live)
        return live+(a-LIVE);
    if (a >= ARG && a+n <= ARG + sizeof arg)
        return arg+(a-ARG);
    return NULL;
}
static void p0(void)
{
    FILE *f = fopen(getenv("P0"), "rb");
    assert(f);
    for (unsigned a = A;; a = B) {
        void *page = (void *)(uintptr_t)(a & ~4095u);
        assert(mmap(page, 4096, PROT_READ, MAP_PRIVATE | MAP_FIXED_NOREPLACE,
                    fileno(f), (a & ~4095u)-0x40000000u) == page);
        assert(!strcmp((const char *)(uintptr_t)a, a == A ? "A:" : "B:"));
        if (a == B)
            break;
    }
    assert(!fseek(f, 0x3e84a40, SEEK_SET));
    unsigned mask = 0, count = 0, sum = 0;
    for (unsigned row = 0; row < 119; ++row) {
        uint64_t r[4];
        assert(fread(r, 1, 32, f) == 32);
        if (!(uint32_t)r[0])
            continue;
        ++count;
        unsigned i = 0;
        while (i < 10 && z5_specs[i].id != (uint32_t)r[0])
            ++i;
        assert(i < 10 && z5_specs[i].live == r[1] && z5_specs[i].bytes == (uint32_t)r[2]);
        if (!(mask & (1u << i)))
            sum += z5_specs[i].bytes;
        mask |= 1u << i;
    }
    assert(!fclose(f) && count == 85 && mask == 1023 && sum == 835120);
    puts("P0 actual read-only X0 mappings and 119 rows / 85 nonzero / 10 tuples OK");
}

static size_t used, peak;
static unsigned allocs, fail_at;
static void *alloc0(void *ctx, uint32_t n, uint32_t pool)
{
    (void)ctx;
    assert(pool == 0);
    if (++allocs == fail_at)
        return NULL;
    size_t *p = malloc(n+sizeof(size_t));
    assert(p);
    *p = n;
    used += n;
    if (used > peak)
        peak = used;
    return p+1;
}
static void release0(void *ctx, void *ptr)
{
    (void)ctx;
    size_t *p = (size_t *)ptr-1;
    used -= *p;
    free(p);
}
static pthread_mutex_t card = PTHREAD_MUTEX_INITIALIZER, shadow = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t allocation = PTHREAD_MUTEX_INITIALIZER;
static _Atomic unsigned waits;
static void *lock_failure;
static bool lock(void *m)
{
    if (m == lock_failure)
        return false;
    if (!pthread_mutex_trylock(m))
        return true;
    atomic_fetch_add(&waits, 1);
    return !pthread_mutex_lock(m);
}
static void unlock(void *m) { assert(!pthread_mutex_unlock(m)); }

typedef struct { uint32_t len; _Alignas(8) uint8_t b[Z5_SCRATCH]; } record;
static record disk[10][2];
static unsigned saves, loads, stock_calls, callbacks;
static bool fail_save, fail_load, eject;
static z5_guard *g;
static _Atomic bool paused, resume_io, pause_io;
static char expected_drive='A';
static record *lookup(const char *path, unsigned *idx)
{
    for (unsigned i = 0; i < 10; ++i)
        for (unsigned j = 0; j < 2; ++j) {
            char key[64];
            assert(fx_nvm_virtual_path(expected_drive, "D6280B", z5_specs[i].id, j, key));
            if (!strcmp(path, key)) {
                *idx = i;
                return &disk[i][j];
            }
        }
    abort();
}
static int load(void *ctx, const z5_guard *guard, const char *path, uint8_t *b,
                uint32_t cap, uint32_t *actual)
{
    (void)ctx;
    assert(guard->p == g->p && !z5_cancelled(guard) && cap == Z5_SCRATCH);
    ++loads;
    if (fail_load)
        return -1;
    unsigned i;
    record *r = lookup(path, &i);
    if (!r->len)
        return 1;
    if (r->len > cap)
        return 2;
    memcpy(b, r->b, r->len);
    *actual = r->len;
    return 0;
}
static int save(void *ctx, const z5_guard *guard, const char *path,
                const uint8_t *b, uint32_t n)
{
    (void)ctx;
    assert(guard == g && !z5_cancelled(g) && b == g->scratch);
    ++saves;
    unsigned i;
    record *r = lookup(path, &i);
    FxNvmRecordHeader h;
    memcpy(&h, b, sizeof h);
    assert(fxi_nvm_validate_header(&h, z5_specs[i].id, z5_specs[i].bytes, z5_target) == FX_OK);
    assert(n == sizeof h+h.payload_bytes && n <= Z5_SCRATCH);
    assert(h.crc32 == fx_nvm_virtual_crc32(&h, b+72, n-72));
    if (pause_io) {
        paused = true;
        while (!resume_io)
            sched_yield();
        pause_io = false;
    }
    if (fail_save)
        return -1;
    if (eject) {
        memcpy(r->b, b, n/2);
        r->len = n/2;
        z5_event(g, 24, false);
        assert(z5_cancelled(g));
        return -1;
    }
    memcpy(r->b, b, n);
    r->len = n;
    return 0;
}
static void upstream(unsigned i, unsigned slot, uint64_t gen, bool erase, uint8_t val)
{
    record *r = &disk[i][slot];
    uint32_t n = z5_specs[i].bytes;
    memset(r->b+72, val, n);
    FxNvmRecordHeader h;
    fxi_nvm_encode_header(&h, z5_specs[i].id, gen, erase, z5_target, r->b+72, n);
    memcpy(r->b, &h, 72);
    r->len = erase ? 72 : n+72;
}
static int stock(void *ctx, z5_op op, uint32_t id, uintptr_t x1, uintptr_t x2)
{
    (void)ctx;
    ++stock_calls;
    if (op == Z5_READ_SCHEMA) {
        assert(x1 == DESC && x2 == ARG+32);
        memset(arg, 0x5a, 0x18638);
    } else {
        assert(x1 == ARG);
        memset(arg, 0x5a, x2);
        if (id == 79 || (id <= 17 && ((1u << id) & 0x2e080))) {
            assert(*arg == 0x5a);
            ++callbacks;
        }
    }
    return 0; /* stock failure must still receive an overlay on hit */
}

static const char keys[][16] = {"A:\\FENESTRA","A:\\FWEXT","A:\\FURRYKON","A:\\SAPPLED.BIN",
                                "A:\\SAFE.FLG","A:\\SAFE.FLAG","A:\\DCIM","A:\\MISC"};
static uint64_t objects[] = {11,22,33,44,0,0,55,66};
static bool no_protection, fail_attr, fail_delete, deleted[3];
static unsigned scan, attrs, deletes;
static uint32_t photo_attr;
static const uint8_t wide[] = {0xe5,0x65,0x2c,0x67,0x3d,0xd8,0x3a,0xde};
static z5_entry misc = {wide, sizeof wide, 0x20, true};
static int stat_obj(void *ctx, const char *path, uint64_t *token)
{
    (void)ctx;
    ++scan;
    assert(*path==expected_drive);
    for (unsigned i = 0; i < 8; ++i)
        if (!strcmp(keys[i]+1, path+1)) {
            *token = (i < 4 && no_protection) ? 0 : objects[i];
            return !*token;
        }
    abort();
}
static int list(void *ctx, const char *path, uint32_t *cursor, z5_entry *e)
{
    (void)ctx;
    if ((*cursor)++)
        return 1;
    if (!strcmp(path, keys[6]) && !deleted[0])
        *e = (z5_entry){(const uint8_t *)"100相机", 9, 16, false};
    else if (!strcmp(path, "A:\\DCIM\\100相机") && !deleted[1])
        *e = (z5_entry){(const uint8_t *)"保护照片.NEF", 16, (uint8_t)photo_attr, false};
    else if (!strcmp(path, keys[7]) && !deleted[2])
        *e = misc;
    else
        return 1;
    return 0;
}
static uint32_t attr(void *ctx, const char *path, uint32_t v)
{
    (void)ctx;
    assert(!strcmp(path, "A:\\DCIM\\100相机\\保护照片.NEF"));
    ++attrs;
    if (fail_attr)
        return 1;
    assert(v == 0x20 || v == 0x21);
    photo_attr = v;
    return 0;
}
static uint32_t remove_obj(void *ctx, const char *path)
{
    (void)ctx;
    unsigned i;
    if (!strcmp(path, "A:\\DCIM\\100相机")) {
        assert(deleted[1]);
        i = 0;
    } else if (!strcmp(path, "A:\\DCIM\\100相机\\保护照片.NEF")) {
        assert(photo_attr == 0x20);
        i = 1;
    } else {
        assert(!strcmp(path, "A:\\MISC\\日本😺"));
        i = 2;
    }
    if (fail_delete)
        return 1;
    deleted[i] = true;
    ++deletes;
    return 0;
}
static bool unicode_path(void *ctx, const char *path)
{
    (void)ctx;
    return strlen(path) < Z5_PATH;
}
static z5_port port = {
    .alloc=alloc0, .release=release0, .card_lock=&card, .shadow_lock=&shadow,
    .allocation_lock=&allocation, .lock=lock, .unlock=unlock, .probe=probe,
    .map=map, .media=media, .load=load, .save=save, .stock_read=stock,
    .stat=stat_obj, .list=list, .setattr=attr, .unlink=remove_obj,
    .rmdir=remove_obj, .representable=unicode_path
};
static void start(unsigned features, bool ok)
{
    assert(!used);
    port.features = features;
    g = z5_create(&port);
    assert(g && z5_boot(g) == ok);
}
static void stop(void)
{
    z5_dispose(g);
    assert(!used);
}
static int fmt(z5_op op, uintptr_t d)
{
    return z5_dispatch(g, op, d, ARG+16, ARG+32, 0);
}
static int write_i(unsigned i, uint64_t now)
{
    if (i == 4)
        return z5_dispatch(g, Z5_WRITE_SCHEMA, 16, DESC, ARG+32, now);
    return z5_dispatch(g, Z5_WRITE_BLOCK, z5_specs[i].id, ARG, z5_specs[i].bytes, now);
}

static void adapter(void)
{
    uint8_t raw[0x220] = {0};
    memcpy(raw+14, wide, sizeof wide);
    raw[0x20e] = 0x21;
    z5_entry e;
    assert(z5_card_entry(raw, true, &e) && e.attr == 0x21 && e.utf16le &&
           e.bytes == sizeof wide && !memcmp(wide, e.name, e.bytes));
    memcpy(raw, "PHOTO~1.NEF", 12);
    assert(z5_card_entry(raw, true, &e) && !e.utf16le && e.bytes == 11 && e.name == raw);
    assert(z5_card_entry(raw, false, &e) && e.utf16le);
    raw[0x20e] = 8;
    assert(!z5_card_entry(raw, false, &e));
    memset(raw, 0, sizeof raw);
    assert(!z5_card_entry(raw, false, &e));
    memcpy(current, mounts, sizeof current);
    assert(z5_slots_ok(mounts, current));
    current[1].markers_clear = false;
    assert(!z5_slots_ok(mounts, current));
    current[1].markers_clear = true;
    current[1].result = 5;
    assert(!z5_slots_ok(mounts, current));
    current[1].result = 4;
    current[0].index = 0;
    assert(!z5_slots_ok(mounts, current));
    current[0].present = false;
    assert(!z5_slots_ok(current, current));
    memcpy(current, mounts, sizeof current);
    current[1].present = false;
    assert(z5_slots_ok(current, current));
    memcpy(current, mounts, sizeof current);
    start(3, true);
    ++current[1].epoch;
    assert(fmt(Z5_FORMAT, A) == Z5_FMT_ERROR && z5_cancelled(g));
    stop();
    memcpy(current, mounts, sizeof current);
    puts("R117 reversed indices, slot B marker, mount error, B only, epoch invalidation OK");
}
static void formats(void)
{
    uint64_t before[8];
    memcpy(before, objects, sizeof before);
    start(Z5_SAFE_FORMAT, true);
    assert(used == sizeof *g && !g->scratch);
    for (int op = Z5_FORMAT; op <= Z5_FORMAT_MBR; ++op) {
        memset(deleted, 0, sizeof deleted);
        photo_attr = 0x21;
        attrs = deletes = 0;
        unsigned old = scan;
        assert(fmt(op, B) == Z5_PASS && scan == old);
        assert(!fmt(op, A) && deletes == 3 && attrs == 1 && !memcmp(before, objects, sizeof before));
        no_protection = true;
        assert(fmt(op, A) == Z5_FMT_ERROR && z5_state(g) == Z5_RUNNING);
        no_protection = false;
        assert(!fmt(op, A) && z5_state(g) == Z5_RUNNING);
        stop();
        start(Z5_SAFE_FORMAT, true);
        no_protection = false;
        memcpy(arg, "A:", 3);
        assert(!fmt(op, ARG));
        memcpy(arg, "A", 2);
        assert(!fmt(op, ARG));
        memcpy(arg, "A:\\", 4);
        assert(!fmt(op, ARG));
        memcpy(arg, "A:/", 4);
        assert(!fmt(op, ARG));
        memcpy(arg, "A:/x", 5);
        assert(fmt(op, ARG) == Z5_FMT_ERROR);
        memcpy(arg, "b:", 3);
        assert(fmt(op, ARG) == Z5_PASS);
        memcpy(arg, "C:", 3);
        assert(fmt(op, ARG) == Z5_FMT_ERROR);
        bad_page = A & ~4095u;
        assert(fmt(op, A) == (int)0x80005010u);
        bad_page = 0;
        assert(fmt(op, 0x4597ffff) == Z5_FMT_ERROR && fmt(op, 0xa3fffffffull) == Z5_FMT_ERROR);
        assert(fmt(op, UINTPTR_MAX) == Z5_FMT_ERROR);
    }
    memset(deleted, 0, sizeof deleted);
    photo_attr = 0x21;
    deletes = attrs = 0;
    z5_entry valid = misc;
    const char *bad[] = {"..", ".", "/", "\\", "\x1f", "\xc0\xaf", "\xed\xa0\x80",
                         "\xf4\x90\x80\x80", "\xe0\x80\x80", "\xfa", "\xe5\x90", "\xe4xx"};
    for (unsigned i = 0; i < sizeof bad/sizeof *bad; ++i) {
        misc = (z5_entry){(const uint8_t *)bad[i], (uint32_t)strlen(bad[i]), 0, false};
        assert(fmt(Z5_FORMAT, A) == Z5_FMT_ERROR && !deletes && !attrs);
    }
    misc = (z5_entry){(const uint8_t *)"a\0b", 3, 0, false};
    assert(fmt(Z5_FORMAT, A) == Z5_FMT_ERROR);
    misc = (z5_entry){wide, 6, 0, true};
    assert(fmt(Z5_FORMAT, A) == Z5_FMT_ERROR);
    misc.bytes = 1;
    assert(fmt(Z5_FORMAT, A) == Z5_FMT_ERROR);
    memset(arg, 'x', Z5_PATH);
    misc = (z5_entry){arg, Z5_PATH, 0, false};
    assert(fmt(Z5_FORMAT, A) == Z5_FMT_ERROR && !deletes && !attrs);
    misc = valid;
    fail_attr = true;
    assert(fmt(Z5_FORMAT, A) == Z5_FMT_ERROR && !deletes && attrs == 1);
    fail_attr = false;
    fail_delete = true;
    assert(fmt(Z5_FORMAT, A) == Z5_FMT_ERROR && !deletes && attrs == 3 && photo_attr == 0x21);
    fail_delete = false;
    objects[4] = 8;
    assert(fmt(Z5_FORMAT, A) == Z5_FMT_ERROR && z5_cancelled(g));
    assert(g->format_step == 3);
    assert(fmt(Z5_FORMAT, A) == Z5_FMT_ERROR && g->format_step == 0);
    objects[4] = 0;
    stop();
    expected_drive=port.drive='B';
    start(3,true);
    unsigned scanned=scan;
    assert(fmt(Z5_FORMAT,A)==Z5_PASS && scan==scanned);
    objects[4]=8;
    assert(fmt(Z5_FORMAT_MBR,B)==Z5_FMT_ERROR && z5_cancelled(g));
    objects[4]=0;
    stop();
    expected_drive=port.drive='A';
    puts("H1/H2/H6 A+B both commands, bit31, Unicode, protected roots, attribute rollback OK");
}
static void dual_drain(void)
{
    Z5DualSlot slots;
    z5_slot_init(&slots);
    atomic_store(&slots.drive_char, 'A');
    start(Z5_SAFE_FORMAT, true);
    for (unsigned i = 1; i <= 3; ++i) {
        fail_at = allocs+i;
        assert(!z5_enable_vnvm(g) && !g->scratch && used == sizeof *g);
    }
    fail_at = 0;
    assert(z5_enable_vnvm(g) && g->slot[4].data && g->slot[9].data);
    for (unsigned cmd = 8; cmd <= 11; cmd += 3) {
        z5_event(g, cmd, false);
        assert(z5_state(g) == Z5_SHUTDOWN_DRAIN);
        z5_event(g, cmd+1, false);
        assert(z5_state(g) == Z5_RUNNING);
    }
    unsigned before = allocs;
    saves = 0;
    z5_event(g, 8, false);
    assert(write_i(4, 100) && z5_slot_event(&slots, 27, 1) == Z5_RECHECK);
    assert(z5_slot_drive(&slots) == 'A' && z5_flush_task(g, 100) == Z5_PENDING && saves == 1);
    assert(write_i(9, 101) && z5_flush_task(g, 101) == Z5_PENDING && saves == 2);
    assert(allocs == before && !z5_faults(g) && z5_seal(g) && z5_flush_task(g, 102) == Z5_DRAINED);
    stop();
    memset(disk, 0, sizeof disk);
}
static void lifecycle(void)
{
    peak = saves = loads = 0;
    memset(live, 0x55, sizeof live);
    start(3, true);
    assert(used == sizeof *g + Z5_SCRATCH + 99896 + 202736 && loads == 20);
    size_t idle = used;
    assert(!z5_boot(g) && !z5_seal(g));
    assert(z5_dispatch(g, (z5_op)99, 0, 0, 0, 0) == Z5_PASS);
    assert(z5_dispatch(g, Z5_WRITE_BLOCK, 5, ARG, 1, 0) == Z5_PASS);
    assert(z5_dispatch(g, Z5_READ_BLOCK, 7, ARG, 0x800c, 0) == 0 && *arg == 0x5a);
    for (unsigned i = 0; i < 10; ++i) {
        memset(arg, 1+i, z5_specs[i].bytes);
        size_t was = used - (g->slot[i].data ? z5_specs[i].bytes : 0);
        assert(write_i(i, 100) == 1 && used == was + z5_specs[i].bytes);
        assert(write_i(i, 101) == 1 && used == was + z5_specs[i].bytes);
    }
    assert(used == sizeof *g + Z5_SCRATCH + 835120 && used == peak);
    printf("H3 pool0 control=%zu idle=%zu ten=%zu pool1=0\n", sizeof *g, idle, peak);
    assert(z5_flush_task(g, 400) == Z5_PENDING && !saves);
    z5_event(g, 8, false);
    assert(z5_flush_task(g, 400) == Z5_PENDING && saves == 10);
    assert(z5_state(g) == Z5_SHUTDOWN_DRAIN);
    memset(arg, 88, 16);
    assert(write_i(7, 401) == 1);
    z5_event(g, 11, false);
    assert(z5_seal(g) && z5_flush_task(g, 401) == Z5_DRAINED && saves == 11);
    assert(z5_flush_task(g, 402) == Z5_DRAINED);
    assert(!z5_faults(g) && z5_state(g) == Z5_RELEASED && write_i(7, 402) == Z5_PASS);
    stop();

    start(3, true);
    assert(used == peak && !z5_faults(g));
    for (unsigned i = 0; i < 10; ++i) {
        uint8_t *v = map(NULL, z5_specs[i].live, z5_specs[i].bytes);
        for (unsigned j = 0; j < z5_specs[i].bytes; ++j)
            assert(v[j] == (i == 7 ? 88 : 1+i));
    }
    stop();
    for (unsigned i = 0; i < 10; ++i) {
        upstream(i, 0, 4, false, 10+i);
        upstream(i, 1, 0x100000005ull, false, 20+i);
    }
    disk[0][1].b[72] ^= 1;
    disk[1][1].b[16] ^= 1;
    disk[2][1].len = 71;
    disk[3][1].len = Z5_SCRATCH+1;
    memset(live, 0x55, sizeof live);
    alias_page = (z5_specs[9].live & ~4095ull)+4096;
    start(3, false);
    for (unsigned j = 0; j < sizeof live; ++j)
        assert(live[j] == 0x55);
    assert(z5_faults(g) & Z5_BOOT_FAULT);
    stop();
    alias_page = 0;
    start(3, true);
    callbacks = stock_calls = 0;
    for (unsigned i = 0; i < 10; ++i) {
        uint32_t id = z5_specs[i].id;
        uint32_t n = z5_specs[i].bytes;
        uint8_t *v = map(NULL, z5_specs[i].live, n);
        if (id == 16)
            assert(z5_dispatch(g, Z5_READ_SCHEMA, id, DESC, ARG+32, 0) == 1);
        else
            assert(z5_dispatch(g, Z5_READ_BLOCK, id, ARG, n, 0) == 1);
        assert(*v == (i < 4 ? 10+i : 20+i) && !memcmp(v, arg, n));
    }
    assert(callbacks == 6 && stock_calls == 10);
    assert(z5_dispatch(g, Z5_ERASE_BLOCK, 79, 0, 0, 100) == 1);
    assert(z5_dispatch(g, Z5_READ_BLOCK, 79, ARG, 16, 0) == 0 && stock_calls == 10);
    assert(z5_flush_task(g, 400) == Z5_PENDING && disk[7][0].len == 72);
    stop();
    memset(live, 0xaa, sizeof live);
    start(3, true);
    assert(g->slot[7].erased && *(uint8_t *)map(NULL, z5_specs[7].live, 16) == 0xaa);
    stop();
    puts("H4/M3 late commit, 10 live replays, page alias rejection, six callbacks, erased and FNVM interop OK");
}
static void faults(void)
{
    memset(disk, 0, sizeof disk);
    assert(!z5_create(NULL));
    z5_port bad = port;
    bad.features = 3;
    bad.load = NULL;
    assert(!z5_create(&bad));
    bad = port;
    bad.setattr = NULL;
    assert(!z5_create(&bad));
    start(3, true);
    lock_failure = &allocation;
    assert(!write_i(7, 0));
    lock_failure = &shadow;
    assert(!z5_dispatch(g, Z5_READ_BLOCK, 79, ARG, 16, 0));
    assert(z5_flush_task(g, 0) == Z5_IO_ERROR);
    lock_failure = &card;
    assert(z5_flush_task(g, 1) == Z5_IO_ERROR);
    lock_failure = NULL;
    assert(z5_faults(g) & Z5_LOCK_FAULT);
    z5_event(g, 11, false);
    assert(z5_seal(g) && z5_flush_task(g, 2) == Z5_IO_ERROR);
    stop();
    port.features = Z5_VNVM;
    fail_at = allocs+1;
    assert(!z5_create(&port));
    fail_at = allocs+2;
    assert(!z5_create(&port) && !used);
    start(2, true);
    uint8_t *first = g->slot[4].data, *second = g->slot[9].data;
    assert(first && second && !g->slot[7].data);
    *first = 23;
    *second = 45;
    fail_at = allocs+1;
    assert(!write_i(7, 0) && (z5_faults(g) & Z5_DATA_FAULT));
    assert(!g->slot[7].data && !g->slot[7].dirty);
    assert(g->slot[4].data == first && *first == 23 && g->slot[9].data == second && *second == 45);
    assert(!z5_dispatch(g, Z5_WRITE_BLOCK, 7, ARG, 1, 0));
    assert(!z5_dispatch(g, Z5_READ_SCHEMA, 16, UINTPTR_MAX, 0, 0));
    assert(fmt(Z5_FORMAT, A) == Z5_PASS);
    assert(z5_dispatch(g, Z5_ERASE_BLOCK, 79, 0, 0, 0) == 1 && g->slot[7].data);
    stop();
    fail_load = true;
    start(2, false);
    stop();
    fail_load = false;
    disk[0][0].len = 20;
    start(2, false);
    stop();
    disk[0][0].len = 0;
    upstream(7, 1, UINT64_MAX, false, 0);
    start(2, true);
    assert(!write_i(7, 1));
    stop();
    upstream(7, 1, 8, false, 42);
    for (unsigned ev = 24; ev <= 29; ++ev) {
        if (ev == 25)
            continue;
        start(2, true);
        assert(write_i(7, 0) == 1);
        z5_event(g, 11, false);
        assert(z5_seal(g));
        z5_event(g, ev, ev == 29);
        unsigned old = saves;
        assert(z5_flush_task(g, 1) == Z5_IO_ERROR && saves == old);
        assert(z5_cancelled(g) && !write_i(7, 2));
        stop();
    }
    start(2, true);
    assert(write_i(7, 0) == 1);
    eject = true;
    assert(z5_flush_task(g, 300) == Z5_IO_ERROR && z5_cancelled(g) && g->slot[7].dirty);
    eject = false;
    stop();
    start(2, true);
    assert(g->slot[7].generation == 8 && *g->slot[7].data == 42);
    assert(write_i(7, 0) == 1);
    fail_save = true;
    assert(z5_flush_task(g, 300) == Z5_IO_ERROR);
    unsigned old = saves;
    assert(z5_flush_task(g, 301) == Z5_PENDING && saves == old);
    z5_event(g, 11, false);
    assert(z5_seal(g) && z5_flush_task(g, 302) == Z5_IO_ERROR && z5_state(g) == Z5_SEALED);
    fail_save = false;
    assert(z5_flush_task(g, 303) == Z5_DRAINED);
    stop();
    start(2, true);
    online = false;
    assert(write_i(7, 1) && z5_flush_task(g, 400) == Z5_IO_ERROR && z5_cancelled(g));
    online = true;
    stop();
    puts("H4 abort 24/26/27/28/SAFE, torn inactive record, failed drain, backoff, OOM OK");
}
static _Atomic bool done;
static void *writer(void *ctx)
{
    (void)ctx;
    for (unsigned j = 1; j <= 20000; ++j) {
        memset(arg, j, 16);
        assert(write_i(7, j) == 1);
        if (j == 1)
            resume_io = true;
        if (!(j % 100))
            sched_yield();
    }
    done = true;
    return NULL;
}
static void *flusher(void *ctx)
{
    (void)ctx;
    do {
        assert(z5_flush_task(g, 99999) == Z5_PENDING);
        sched_yield();
    } while (!done);
    return NULL;
}
static void *late(void *ctx)
{
    (void)ctx;
    assert(write_i(7, 20001) == 1);
    return NULL;
}
static void contention(void)
{
    memset(disk, 0, sizeof disk);
    start(2, true);
    saves = 0;
    pause_io = true;
    assert(write_i(7, 0) == 1);
    pthread_t w, f;
    assert(!pthread_create(&f, NULL, flusher, NULL));
    while (!paused)
        sched_yield();
    assert(!pthread_create(&w, NULL, writer, NULL));
    assert(!pthread_join(w, NULL) && !pthread_join(f, NULL));
    assert(g->slot[7].generation == 20001);
    z5_event(g, 8, false);
    assert(lock(&shadow));
    unsigned before = waits;
    assert(!pthread_create(&w, NULL, late, NULL));
    while (waits == before)
        sched_yield();
    assert(z5_seal(g) && z5_flush_task(g, 20001) == Z5_PENDING);
    unlock(&shadow);
    assert(!pthread_join(w, NULL));
    assert(z5_flush_task(g, 20001) == Z5_DRAINED && !z5_faults(g));
    assert(g->slot[7].generation == 20002 && !g->slot[7].dirty && saves >= 2);
    stop();
    start(2, true);
    assert(g->slot[7].generation == 20002 && !memcmp(arg, g->slot[7].data, 16));
    printf("H5 20002 captures, dropped=0, flushes=%u, blocking waits=%u, reboot generation=20002\n",
           saves, atomic_load(&waits));
    stop();
}
int main(void)
{
    setbuf(stdout, NULL);
    p0();
    z5_schema d = {ARG, 0x18638};
    memcpy(arg+(DESC-ARG), &d, sizeof d);
    adapter();
    formats();
    dual_drain();
    lifecycle();
    faults();
    contention();
    puts("PASS");
}
