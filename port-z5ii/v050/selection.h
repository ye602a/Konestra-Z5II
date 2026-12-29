// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "../z5_atomic.h"
#pragma once
#include <stdatomic.h>
#include <stdint.h>
#include <stdbool.h>

enum { MODEL_CHUNKS=(ZSP_MODEL+65535u)/65536u };
struct selection {
    uint8_t page[MODEL_CHUNKS][32], hash[32], key[32];
    unsigned slot, generation;
};
_Static_assert(sizeof(struct selection)==840,"selection ABI");
static struct selection records[2];
static _Atomic unsigned record_pin[2];

/* One producer. Do not rely on a racing memcpy followed by an epoch
 * comparison: a non-atomic read of a reused payload would itself be a
 * data race. Both a reader and the producer must pin before touching it. */
static bool v050_claim(unsigned i) {
    unsigned idle=0;
    return i<2 && z5_compare32(&record_pin[i],&idle,1);
}
static void v050_release(unsigned i) { atomic_store(&record_pin[i],0); }

static bool v050_snapshot(const _Atomic uintptr_t *live,const _Atomic unsigned *sequence,
                          struct selection *out) {
    unsigned gen=atomic_load(sequence);
    uintptr_t ptr=atomic_load(live);
    unsigned i=ptr==(uintptr_t)&records[1];
    if (!gen || ptr!=(uintptr_t)&records[i] || !v050_claim(i)) return false;
    bool ok=atomic_load(live)==ptr && atomic_load(sequence)==gen && records[i].generation==gen;
    if (ok) {
        *out=records[i];
        ok=atomic_load(live)==ptr && atomic_load(sequence)==gen;
    }
    v050_release(i);
    return ok;
}
