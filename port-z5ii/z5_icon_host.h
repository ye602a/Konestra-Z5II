// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#ifndef Z5_ICON_HOST_H
#define Z5_ICON_HOST_H
#include "z5_icon_override.h"

#define Z5_LOOKUP_PTR_VA    0x40339094u
#define Z5_LOOKUP_MAP_VA    0x403390fcu
#define Z5_LOOKUP_DIRECT_VA 0x40339164u
#define Z5_QUERY_B_VA       0x402fb5f0u
#define Z5_QUERY_A_VA       0x402fbbccu
#define Z5_CLEAR_A_VA       0x402fb368u

typedef struct {
    uint16_t flags, pad;
    uint32_t size;
    uint64_t unknown;
    const void *data;
} Z5IconDesc;

typedef struct {
    void *list[Z5_POOL_COUNT];
    uint32_t (*empty)(void *);
    void *(*begin)(void *);
    int32_t (*count)(void *);
    void *(*next)(void *, void **);
    const volatile uintptr_t *a_base;
    const volatile uint32_t *a_bytes;
    const volatile uint32_t *live;
    const int32_t *volatile const *map;
    size_t map_count;
    const Z5IconDesc *stock;
} Z5IconNative;

/* Construct in host-owned memory on bind, after firmware initialization. */
#define Z5_ICON_C120 { \
    { (void *)(uintptr_t)0xa02fba678ULL, (void *)(uintptr_t)0xa02fba6c8ULL }, \
    (uint32_t (*)(void *))(uintptr_t)0x40c7a680, \
    (void *(*)(void *))(uintptr_t)0x40c7ab18, \
    (int32_t (*)(void *))(uintptr_t)0x40c7a768, \
    (void *(*)(void *, void **))(uintptr_t)0x40c7a8d4, \
    (const volatile uintptr_t *)(uintptr_t)0xa02fba6b8ULL, \
    (const volatile uint32_t *)(uintptr_t)0xa02fba6c0ULL, \
    (const volatile uint32_t *)(uintptr_t)0xa02822518ULL, \
    (const int32_t *volatile const *)(uintptr_t)0xa03058e40ULL, 4096, \
    (const Z5IconDesc *)(uintptr_t)0x4316beb8 }

typedef struct {
    Z5IconEngine engine;
    const Z5IconNative *native;
    uint32_t cost[Z5_MAX_OVERRIDES];
    uint8_t outstanding[Z5_MAX_OVERRIDES];
    uint32_t *keys[Z5_POOL_B_LIMIT];
    size_t safe_redecodes; /* last A preflight: affordable matching prefix */
    _Atomic uint32_t busy;
} Z5IconHost;

/* Host certifies full PNG validity, lifetime and permanent image storage. */
bool z5_icon_bind(Z5IconHost *h, const Z5IconNative *n,
                  const Z5IconOverride *entries, size_t count);
bool z5_icon_by_ptr(Z5IconHost *h, const int32_t *id, Z5IconDesc *out);
bool z5_icon_mapped(Z5IconHost *h, uint32_t mapped, uint32_t *size, const void **data);
bool z5_icon_direct(Z5IconHost *h, int32_t id, uint32_t *size, const void **data);
/* Query prelude. Always continue the native query with original arguments.
   reserve is additional capacity required for unrelated stock allocations. */
Z5Refresh z5_icon_before_query(Z5IconHost *h, Z5Pool pool, uint32_t reserve,
                               unsigned reserve_nodes);
bool z5_icon_after_clear(Z5IconHost *h);
#endif
