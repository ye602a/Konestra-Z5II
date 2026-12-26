// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "z5_icon_host.h"

_Static_assert(sizeof(Z5IconDesc) == 24 && offsetof(Z5IconDesc, size) == 4 &&
               offsetof(Z5IconDesc, data) == 16, "C 1.20 descriptor");

static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static uint64_t aligned(uint64_t bytes)
{
    return (bytes + 127u) & ~UINT64_C(127);
}

static uint32_t pixels(const uint8_t *p, uint32_t bytes)
{
    if (bytes < 33 || be32(p) != 0x89504e47 || be32(p + 4) != 0x0d0a1a0a ||
        be32(p + 8) != 13 || be32(p + 12) != 0x49484452 || p[24] != 8 || p[25] != 0)
        return 0;
    uint64_t size = aligned((uint64_t)be32(p + 16) * be32(p + 20));
    return size <= INT32_MAX ? (uint32_t)size : 0;
}

bool z5_icon_bind(Z5IconHost *h, const Z5IconNative *n,
                  const Z5IconOverride *entries, size_t count)
{
    if (!z5_icon_init(&h->engine, entries, count))
        return false;
    h->native = n;
    atomic_init(&h->busy, 0);
    h->safe_redecodes = 0;
    for (size_t i = 0; i < count; ++i) {
        const Z5IconOverride *e = &entries[i];
        const Z5IconDesc *orig = &n->stock[e->icon_id];
        const uint8_t *stock = orig->data;
        uint32_t cost = pixels(e->png_ptr, e->png_len);
        if (!cost || orig->flags != 0x100 || !stock || pixels(stock, orig->size) != cost ||
            be32(stock + 16) != be32(e->png_ptr + 16) ||
            be32(stock + 20) != be32(e->png_ptr + 20))
            return false;
        h->cost[i] = cost;
        h->outstanding[i] = 0;
    }
    return true;
}

bool z5_icon_by_ptr(Z5IconHost *h, const int32_t *id, Z5IconDesc *out)
{
    Z5IconOverride e;
    if (!id || !out || !z5_icon_lookup_override(&h->engine, *id, *h->native->live, &e))
        return false;
    out->flags = 0x0100;
    out->size = e.png_len;
    out->data = e.png_ptr;
    return true;
}

bool z5_icon_direct(Z5IconHost *h, int32_t id, uint32_t *size, const void **data)
{
    Z5IconOverride e;
    if (!size || !data || !z5_icon_lookup_override(&h->engine, id, *h->native->live, &e))
        return false;
    *size = e.png_len;
    *data = e.png_ptr;
    return true;
}

bool z5_icon_mapped(Z5IconHost *h, uint32_t mapped, uint32_t *size, const void **data)
{
    const int32_t *map = *h->native->map;
    uint32_t i = mapped & 0xfffu;
    return map && i < h->native->map_count && z5_icon_direct(h, map[i], size, data);
}

static uint32_t *key_at(void *ctx, Z5Pool pool, size_t i)
{
    (void)pool;
    return ((Z5IconHost *)ctx)->keys[i];
}

static size_t entry(const Z5IconHost *h, uint32_t id)
{
    size_t j = 0;
    while (j < h->engine.count && h->engine.entries[j].icon_id != id)
        ++j;
    return j;
}

/* Every stale key is still a resident node. A replacement that has not
   appeared yet also needs a reservation. Reconcile by ID, not total bytes. */
static size_t affordable(Z5IconHost *h, size_t count, uint64_t used, unsigned nodes,
                         uint8_t *pending)
{
    for (size_t j = 0; j < h->engine.count; ++j)
        pending[j] = h->outstanding[j];
    uint32_t capacity = *h->native->a_bytes;
    if (!*h->native->a_base || capacity > INT32_MAX || nodes > Z5_POOL_A_LIMIT)
        return 0;
    nodes += (unsigned)count;
    for (size_t j = 0; j < h->engine.count; ++j) {
        for (size_t i = 0; i < count && pending[j]; ++i)
            if (*h->keys[i] == h->engine.entries[j].icon_id)
                --pending[j];
        used += (uint64_t)pending[j] * h->cost[j];
        nodes += pending[j];
    }
    size_t safe = 0;
    for (size_t i = 0; i < count; ++i) {
        size_t j = entry(h, *h->keys[i]);
        if (j == h->engine.count)
            continue;
        used += h->cost[j];
        if (used > capacity || ++nodes > Z5_POOL_A_LIMIT)
            break;
        ++pending[j];
        ++safe;
    }
    return safe;
}

static Z5Refresh refresh(Z5IconHost *h, Z5Pool pool, uint32_t reserve, unsigned nodes)
{
    const Z5IconNative *n = h->native;
    void *list = n->list[pool];
    int32_t count = n->count(list);
    unsigned limit = pool == Z5_POOL_A ? Z5_POOL_A_LIMIT : Z5_POOL_B_LIMIT;
    if ((unsigned)count > limit || n->empty(list) != (uint32_t)(count == 0))
        return Z5_UNAVAILABLE;
    void *iter = n->begin(list);
    uint64_t used = reserve;
    for (int32_t i = 0; i < count; ++i) {
        uint32_t *key = n->next(list, &iter);
        if (!key)
            return Z5_RETRY;
        h->keys[i] = key;
        if (pool == Z5_POOL_A)
            used += aligned(*(const uint32_t *)((const uint8_t *)key + 20));
    }
    if (iter || n->count(list) != count)
        return Z5_RETRY;
    uint8_t pending[Z5_MAX_OVERRIDES] = {0};
    if (pool == Z5_POOL_A)
        h->safe_redecodes = affordable(h, (size_t)count, used, nodes, pending);
    Z5PoolView view = {h, (size_t)count, h->safe_redecodes, key_at};
    Z5Refresh r = z5_icon_refresh(&h->engine, pool, &view);
    if (pool == Z5_POOL_A && r == Z5_INVALIDATED)
        for (size_t i = 0; i < h->engine.count; ++i)
            h->outstanding[i] = pending[i];
    return r;
}

Z5Refresh z5_icon_before_query(Z5IconHost *h, Z5Pool pool, uint32_t reserve, unsigned nodes)
{
    if ((unsigned)pool >= Z5_POOL_COUNT)
        return Z5_UNAVAILABLE;
    uint32_t idle = 0;
    if (!atomic_compare_exchange_strong(&h->busy, &idle, 1))
        return Z5_RETRY;
    Z5Refresh result = atomic_load(&h->engine.seen[pool]) == (atomic_load(&h->engine.desired) >> 1)
                     ? Z5_CURRENT : refresh(h, pool, reserve, nodes);
    atomic_store(&h->busy, 0);
    return result;
}

static bool cleared(Z5IconHost *h)
{
    const Z5IconNative *n = h->native;
    if (*n->a_base || *n->a_bytes || n->count(n->list[Z5_POOL_A]) != 0 ||
        !n->empty(n->list[Z5_POOL_A]) || !z5_icon_on_pool_a_clear(&h->engine))
        return false;
    for (size_t i = 0; i < h->engine.count; ++i)
        h->outstanding[i] = 0;
    h->safe_redecodes = 0;
    return true;
}

bool z5_icon_after_clear(Z5IconHost *h)
{
    uint32_t idle = 0;
    if (!atomic_compare_exchange_strong(&h->busy, &idle, 1))
        return false;
    bool ok = cleared(h);
    atomic_store(&h->busy, 0);
    return ok;
}
