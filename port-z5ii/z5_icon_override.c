// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "z5_icon_override.h"
#ifdef Z5_M5A
#include "zsp/ui.h"
#endif

_Static_assert(ATOMIC_INT_LOCK_FREE == 2 && ATOMIC_LONG_LOCK_FREE == 2 && ATOMIC_LLONG_LOCK_FREE == 2,
               "icon generations must be lock free");
const uint32_t Z5II_C120_AIRPLANE_ICON_IDS[4] = {0x1693, 0x169f, 0x16a0, 0x16a1};

/* Reserve the last generation for irreversible disable. Publishing this
 * single word closes admission and records the drain target atomically. */
#define DRAIN_EPOCH (UINT64_MAX >> 1)
#define DRAIN_STATE (DRAIN_EPOCH << 1)

static const Z5IconOverride *find_entry(const Z5IconEngine *e, uint32_t id)
{
    for (size_t i = 0; i < e->count; ++i)
        if (e->entries[i].icon_id == id)
            return &e->entries[i];
    return NULL;
}

bool z5_icon_init(Z5IconEngine *e, const Z5IconOverride *entries, size_t count)
{
    if (!e || !entries || !count || count > Z5_MAX_OVERRIDES)
        return false;
    for (size_t i = 0; i < count; ++i) {
        if (entries[i].icon_id >= Z5_ICON_COUNT || !entries[i].png_ptr || !entries[i].png_len)
            return false;
        for (size_t j = 0; j < i; ++j)
            if (entries[j].icon_id == entries[i].icon_id)
                return false;
    }
    for (size_t i = 0; i < count; ++i)
        e->entries[i] = entries[i];
    e->count = count;
    e->pool_a_tombstones = 0;
    e->in_callback = false;
    atomic_init(&e->desired, 0);
    atomic_init(&e->seen[Z5_POOL_B], 0);
    atomic_init(&e->seen[Z5_POOL_A], 0);
    return true;
}

static uint64_t advance(Z5IconEngine *e, bool enabled, bool replace)
{
    if (!e)
        return false;
    uint64_t state = atomic_load(&e->desired);
    for (;;) {
        uint64_t generation = state >> 1;
        if (generation >= DRAIN_EPOCH - 1 || (!replace && (state & 1) == enabled))
            return false;
        uint64_t next = ((generation + 1) << 1) | (uint64_t)enabled;
        if (atomic_compare_exchange_strong(&e->desired, &state, next))
            return next >> 1;
    }
}

bool z5_icon_set_enabled(Z5IconEngine *e, bool enabled)
{
    return advance(e, enabled, false) != 0;
}

uint64_t z5_icon_publish(Z5IconEngine *e, bool enabled)
{
    return advance(e, enabled, true);
}

uint64_t z5_icon_begin_unload(Z5IconEngine *e)
{
    if (!e)
        return 0;
    atomic_store(&e->desired, DRAIN_STATE);
    return DRAIN_EPOCH;
}

bool z5_icon_can_free_buffers(const Z5IconEngine *e)
{
    return e && atomic_load(&e->desired) == DRAIN_STATE &&
           atomic_load(&e->seen[Z5_POOL_B]) >= DRAIN_EPOCH &&
           atomic_load(&e->seen[Z5_POOL_A]) >= DRAIN_EPOCH;
}

bool z5_icon_on_pool_a_clear(Z5IconEngine *e)
{
    if (!e || e->in_callback)
        return false;
    e->pool_a_tombstones = 0;
    atomic_store(&e->seen[Z5_POOL_A], atomic_load(&e->desired) >> 1);
    return true;
}

Z5Refresh z5_icon_refresh(Z5IconEngine *e, Z5Pool pool, const Z5PoolView *view)
{
    if (!e || (unsigned)pool >= Z5_POOL_COUNT)
        return Z5_UNAVAILABLE;
    if (e->in_callback)
        return Z5_RETRY;
    uint64_t target = atomic_load(&e->desired) >> 1;
    if (atomic_load(&e->seen[pool]) == target)
        return Z5_CURRENT;
    size_t limit = pool == Z5_POOL_A ? Z5_POOL_A_LIMIT : Z5_POOL_B_LIMIT;
    if (!view || view->count > limit || (view->count && !view->key_at))
        return Z5_UNAVAILABLE;

    /* Stage key addresses first. No partial edits, even if the last
     * callback fails or the session has insufficient room for the batch. */
    size_t hits = 0;
    e->in_callback = true;
    for (size_t i = 0; i < view->count; ++i) {
        uint32_t *key = view->key_at(view->context, pool, i);
        if (!key) {
            e->in_callback = false;
            return Z5_RETRY;
        }
        if (find_entry(e, *key))
            e->pending[hits++] = key;
    }
    e->in_callback = false;
    if (pool == Z5_POOL_A) {
        if (hits > Z5_POOL_A_BUDGET - e->pool_a_tombstones ||
            hits > limit - view->count || hits > view->safe_redecodes)
            return Z5_WAIT_CLEAR;
        e->pool_a_tombstones += hits;
    }
    for (size_t i = 0; i < hits; ++i)
        *e->pending[i] = UINT32_MAX;
    /* A toggle or unload inside key_at remains pending for the next query. */
    atomic_store(&e->seen[pool], target);
    return Z5_INVALIDATED;
}

bool z5_icon_lookup_override(const Z5IconEngine *e, int32_t id, uint32_t live_count,
                             Z5IconOverride *out)
{
    if (!e || !out || (uint32_t)id >= live_count ||
        !(atomic_load(&e->desired) & 1))
        return false;
    const Z5IconOverride *entry = find_entry(e, (uint32_t)id);
    if (!entry)
        return false;
    *out = *entry;
#ifdef Z5_M5A
    unsigned length=0;
    const uint8_t *image=zsp_icon((unsigned)(entry-e->entries),&length);
    if (image) {
        out->png_ptr=image;
        out->png_len=length;
    } else if (length) return false;
#endif
    return true;
}

