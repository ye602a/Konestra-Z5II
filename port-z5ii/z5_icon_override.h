// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#ifndef Z5_ICON_OVERRIDE_H
#define Z5_ICON_OVERRIDE_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdatomic.h>

#define Z5_ICON_SERVICE "camera.ui.icon_override"
enum {
    Z5_ICON_ABI = 1, Z5_MAX_OVERRIDES = 8, Z5_ICON_COUNT = 0x19f0,
    Z5_POOL_B_LIMIT = 300, Z5_POOL_A_LIMIT = 40, Z5_POOL_A_BUDGET = 16
};
extern const uint32_t Z5II_C120_AIRPLANE_ICON_IDS[4];

typedef enum { Z5_POOL_B, Z5_POOL_A, Z5_POOL_COUNT } Z5Pool;
typedef enum {
    Z5_CURRENT, Z5_INVALIDATED, Z5_RETRY, Z5_UNAVAILABLE, Z5_WAIT_CLEAR
} Z5Refresh;

/* Native provider objects only. No pointer is accepted from a wire message. */
typedef struct {
    uint32_t icon_id;
    const uint8_t *png_ptr;
    uint32_t png_len;
} Z5IconOverride;

typedef struct {
    void *context;
    size_t count;
    /* Pool A only. Certified spare aligned pixel capacity in worst-case
     * replacement images, after all other reservations. Unknown means 0. */
    size_t safe_redecodes;
    /* One ordered traversal. Keys stay writable and stable through commit.
     * Return NULL on failure. Never change a key in the callback. */
    uint32_t *(*key_at)(void *context, Z5Pool pool, size_t index);
} Z5PoolView;

typedef struct {
    _Atomic uint64_t desired;             /* generation << 1 | enabled */
    _Atomic uint64_t seen[Z5_POOL_COUNT]; /* generations, one UI writer */
    Z5IconOverride entries[Z5_MAX_OVERRIDES];
    size_t count, pool_a_tombstones;
    bool in_callback;
    uint32_t *pending[Z5_POOL_B_LIMIT];   /* avoid a large UI stack frame */
} Z5IconEngine;

/* Initialize once before publication. PNG storage stays pinned through drain. */
bool z5_icon_init(Z5IconEngine *engine, const Z5IconOverride *entries, size_t count);
/* Control threads. Unload is terminal and idempotent. */
bool z5_icon_set_enabled(Z5IconEngine *engine, bool enabled);
/* A replacement advances once even when the enabled bit stays set.
 * Return its retirement epoch, or zero if the terminal fence won. */
uint64_t z5_icon_publish(Z5IconEngine *engine, bool enabled);
uint64_t z5_icon_begin_unload(Z5IconEngine *engine);
bool z5_icon_can_free_buffers(const Z5IconEngine *engine);

/* Host CAS serializes refresh and clear acknowledgement. */
Z5Refresh z5_icon_refresh(Z5IconEngine *engine, Z5Pool pool, const Z5PoolView *view);
bool z5_icon_on_pool_a_clear(Z5IconEngine *engine);
/* All three sites pass resolved ID and live count. Read-only lookup of permanent Port data.
 * A miss leaves out untouched. */
bool z5_icon_lookup_override(const Z5IconEngine *engine, int32_t id, uint32_t live_count,
                             Z5IconOverride *out);
#endif
