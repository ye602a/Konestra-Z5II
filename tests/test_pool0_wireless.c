// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "v050/pool0_arbiter.h"

typedef struct {
    unsigned remaining;
    unsigned allocs, frees;
    bool alive;
} MockPool;

static bool m_park(void *ctx) { (void)ctx; return false; }
static bool m_live(void *ctx, unsigned epoch) { return ((MockPool *)ctx)->alive && epoch == 7u; }
static unsigned m_rem(void *ctx) { return ((MockPool *)ctx)->remaining; }
static void *m_alloc(void *ctx, unsigned n) {
    MockPool *m = ctx;
    if (m->remaining < n) return NULL;
    m->remaining -= n;
    m->allocs++;
    return malloc(n);
}
static void m_free(void *ctx, void *p) {
    MockPool *m = ctx;
    m->remaining += P0_MODEL;
    m->frees++;
    free(p);
}

int main(void) {
    Pool0 p0 = {0};
    MockPool mp = {.remaining = P0_FLOOR + P0_MODEL + 1024u, .alive = true};
    Pool0Ops ops = {&mp, m_park, m_park, m_live, m_rem, m_alloc, m_free};

    /* 1. Wireless refused if Pool 0 would breach P0_FLOOR + P0_WIRELESS_BYTES + P0_RESERVE */
    assert(!pool0_wireless_begin(&p0, P0_FLOOR + P0_WIRELESS_BYTES));
    assert(atomic_load(&p0.owner) == P0_IDLE);

    /* 2. Wireless claim succeeds cleanly above floor, and blocks P0_SWAP & P0_SCAN! */
    assert(pool0_wireless_begin(&p0, mp.remaining));
    assert(atomic_load(&p0.owner) == P0_WIRELESS);
    assert(!pool0_wireless_begin(&p0, mp.remaining));          /* double claim rejected */
    assert(!pool0_idle_use(&p0, P0_SCAN));                     /* scan blocked */
    assert(pool0_begin(&p0, &ops, 7u) == NULL);                /* AF 1.59 MiB swap blocked! */
    assert(mp.allocs == 0u);
    assert(atomic_load(&p0.owner) == P0_WIRELESS);

    /* 3. Release Wireless -> P0_IDLE -> AF swap succeeds cleanly */
    assert(pool0_wireless_end(&p0));
    assert(atomic_load(&p0.owner) == P0_IDLE);
    void *blk = pool0_begin(&p0, &ops, 7u);
    assert(blk != NULL && atomic_load(&p0.owner) == P0_SWAP);
    assert(mp.remaining >= P0_FLOOR);

    /* 4. While AF swap holds P0_SWAP, Wireless claim MUST fail! */
    assert(!pool0_wireless_begin(&p0, mp.remaining + P0_MODEL));
    assert(!pool0_idle_use(&p0, P0_WIRELESS));
    assert(atomic_load(&p0.owner) == P0_SWAP);

    /* 5. Finish AF swap -> Wireless succeeds again */
    assert(pool0_end(&p0, &ops, blk));
    assert(atomic_load(&p0.owner) == P0_IDLE && mp.allocs == 1u && mp.frees == 1u);
    assert(pool0_wireless_begin(&p0, mp.remaining));
    assert(pool0_wireless_end(&p0));
    assert(atomic_load(&p0.owner) == P0_IDLE);

    printf("PASS test_pool0_wireless (P0_SWAP <-> P0_WIRELESS <-> P0_SCAN mutual exclusion + 7.50 MiB floor)\n");
    return 0;
}
