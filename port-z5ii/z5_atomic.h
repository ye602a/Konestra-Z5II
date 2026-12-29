// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stdatomic.h>

/* Only the fixed A53 Port uses these fallible operations. Keep the
 * historical profiles' C11 operations and code generation unchanged.
 * The caller of a claim can refuse service. A failed release or accounting
 * update must close the boot and leave borrowed memory pinned. */
#if defined(Z5_V050) && defined(__aarch64__)
#define z5_gate_try z5_compare32
bool z5_compare32(volatile _Atomic unsigned *,unsigned *,unsigned);
bool z5_compare64(volatile _Atomic uintptr_t *,uintptr_t *,uintptr_t);
uint64_t z5_update32(volatile _Atomic unsigned *,unsigned,unsigned,unsigned);
const uint16_t *z5_loan(_Atomic(const uint16_t *) *,const uint16_t *);

static inline unsigned z5_add(volatile _Atomic unsigned *p,unsigned n) {
    return (unsigned)z5_update32(p,~0u,0,n);
}
static inline void z5_or(volatile _Atomic unsigned *p,unsigned bits) {
    (void)z5_update32(p,~0u,bits,0);
}
static inline void z5_and(volatile _Atomic unsigned *p,unsigned bits) {
    (void)z5_update32(p,bits,0,0);
}
static inline unsigned z5_take(volatile _Atomic unsigned *p,unsigned next) {
    uint64_t old=z5_update32(p,0,next,0);
    return old>UINT32_MAX ? next:(unsigned)old;
}
static inline bool z5_pin(volatile _Atomic unsigned *p) {
    return z5_update32(p,~0u,0,1)<=UINT32_MAX;
}
static inline void z5_drop(volatile _Atomic unsigned *p,unsigned n) {
    (void)z5_add(p,0u-n);
}

#else
#define z5_compare32 atomic_compare_exchange_strong
#define z5_gate_try atomic_compare_exchange_weak
#define z5_compare64 atomic_compare_exchange_strong
#define z5_take atomic_exchange
#define z5_loan atomic_exchange
#define z5_add atomic_fetch_add
#define z5_drop atomic_fetch_sub
#define z5_or atomic_fetch_or
#define z5_and atomic_fetch_and
#define z5_pin(p) ((void)atomic_fetch_add((p),1),true)
#endif
