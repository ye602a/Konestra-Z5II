// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#ifndef M2_GUARD_V2_H
#define M2_GUARD_V2_H
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdatomic.h>

enum { Z5_PASS = -1, Z5_COUNT = 10, Z5_HEADER = 72, Z5_SCRATCH = 0x317f0 + 72,
       Z5_PATH = 1024, Z5_SAFE_FORMAT = 1, Z5_VNVM = 2 };
#define Z5_FMT_ERROR ((int)0x80005010u)
typedef enum { Z5_FORMAT, Z5_FORMAT_MBR, Z5_WRITE_BLOCK, Z5_READ_BLOCK,
               Z5_READ_SCHEMA, Z5_WRITE_SCHEMA, Z5_ERASE_BLOCK } z5_op;
typedef enum { Z5_BOOT, Z5_RUNNING, Z5_SHUTDOWN_DRAIN, Z5_SEALED,
               Z5_EMERGENCY_ABORT, Z5_RELEASED } z5_phase;
typedef enum { Z5_IO_ERROR = -1, Z5_PENDING, Z5_DRAINED } z5_progress;
typedef struct { uint32_t id, bytes; uintptr_t live; } z5_spec;
extern const z5_spec z5_specs[Z5_COUNT];
extern const uint8_t z5_target[32];
typedef struct { uintptr_t ptr; uint32_t bytes; } z5_schema;
typedef struct {
    const uint8_t *name; /* counted, excluding terminator, valid until next list */
    uint32_t bytes;
    uint8_t attr;
    bool utf16le;
} z5_entry;
/* Decode a PrFILE2 entry. Prefer a verified short alias for narrow VFS. */
bool z5_card_entry(const uint8_t raw[0x220], bool prefer_alias, z5_entry *out);

/* Stable samples taken before/after the two-slot marker scan. status must
   only be queried after the caller has range-checked the dynamic index. */
typedef struct {
    uint64_t epoch;
    uint32_t state, result, index, status;
    char name;
    bool known, present, markers_clear;
} z5_mount;
bool z5_slots_ok(const z5_mount pinned[2], const z5_mount current[2]);

typedef struct z5_guard z5_guard;
typedef struct {
    void *ctx;
    unsigned features;
    char drive; /* Zero retains the host fixture default A. */
    void *(*alloc)(void *, uint32_t bytes, uint32_t pool);
    void (*release)(void *, void *);
    void *card_lock, *shadow_lock, *allocation_lock; /* distinct initialized objects */
    bool (*lock)(void *);
    void (*unlock)(void *);
    /* Probe one page, return PAR_EL1. Map returns contiguous CPU view. */
    uint64_t (*probe)(void *, uintptr_t, bool write);
    void *(*map)(void *, uintptr_t, uint32_t);
    /* Both slots stable, owner mounted, names/index/epoch pinned, markers absent. */
    bool (*media)(void *);
    bool (*same_card)(void *); /* pinned identity despite a transient VFS outage */
    /* Check z5_cancelled before each primitive, including within a transfer. */
    int (*load)(void *, const z5_guard *, const char *, uint8_t *, uint32_t cap,
                uint32_t *actual); /* 0 complete incl EOF, 1 missing, 2 oversize, else error */
    int (*save)(void *, const z5_guard *, const char *, const uint8_t *, uint32_t);
    int (*stock_read)(void *, z5_op, uint32_t, uintptr_t, uintptr_t);
    /* Explicitly absent = 1, success = 0, everything else error. */
    int (*stat)(void *, const char *, uint64_t *token);
    int (*list)(void *, const char *, uint32_t *cursor, z5_entry *); /* 1 end */
    uint32_t (*setattr)(void *, const char *, uint32_t);
    uint32_t (*unlink)(void *, const char *);
    uint32_t (*rmdir)(void *, const char *);
    /* Must validate lossless round-trip and native limits before deletion. */
    bool (*representable)(void *, const char *);
} z5_port;

/* Port lifetime extends past dispose. Publish event sink after create, and
   traps only after boot under the DataService quiescence barrier. */
z5_guard *z5_create(const z5_port *);
bool z5_boot(z5_guard *);
/* Called once under card_lock. Publish the VNVM data path only after replay. */
bool z5_enable_vnvm(z5_guard *);
void z5_dispose(z5_guard *); /* only after all tasks and hooks joined */
int z5_dispatch(z5_guard *, z5_op, uintptr_t x0, uintptr_t x1, uintptr_t x2,
                uint64_t now_ms);
void z5_event(z5_guard *, unsigned event, bool unsafe_media);
bool z5_seal(z5_guard *); /* call after final successful commit + producer fence */
z5_progress z5_flush_task(z5_guard *, uint64_t now_ms); /* one worker iteration */
z5_phase z5_state(const z5_guard *);
bool z5_cancelled(const z5_guard *);
unsigned z5_faults(const z5_guard *);
enum { Z5_LOCK_FAULT = 1, Z5_DATA_FAULT = 2, Z5_SAVE_FAULT = 4,
       Z5_BOOT_FAULT = 8, Z5_FORMAT_FAULT = 16, Z5_MEDIA_FAULT = 32 };

#if defined(__aarch64__)
/* Installs C 1.20 EL1 probes, RTOS locks, stock read continuations and
   narrow ASCII card primitives. Override path operations for wide names. */
void z5_bind_c120(z5_port *);
#endif
#endif
