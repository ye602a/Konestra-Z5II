// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include <stdatomic.h>
#include <stdint.h>
#include <stdbool.h>

/* This page is initialized by the single winning loader. Once gate/stop
 * closes, no owner may attach again in this boot. The old icon cleanup
 * pointer is NOT an ordinary route and must survive synchronous detachment. */
enum { V050_TOMBSTONE=0x6c0, V050_GENERATION=0x6c8,
       V050_VIDEO=0x760, V051_ROUTE=0x768, V051_RESTORE=0x770, V050_RMW_FAULT=0x778, V050_LIMIT=0x780 };
_Static_assert(sizeof(uintptr_t)==8 && V050_TOMBSTONE+8<=V050_GENERATION &&
               V050_GENERATION+4<=V050_VIDEO && V050_VIDEO+8<=V051_ROUTE &&
               V051_ROUTE+8<=V051_RESTORE && V051_RESTORE+8<=V050_RMW_FAULT &&
               V050_RMW_FAULT+4<=V050_LIMIT && !((V050_TOMBSTONE|V050_VIDEO|V051_ROUTE)&7),
               "control page owners overlap or misaligned");
bool v050_arm(_Atomic uintptr_t *slot,uintptr_t target);
#ifdef V050_PUBLISH_OWNER
static bool v050_closed(void) {
    return (atomic_load_explicit((const _Atomic unsigned *)0x401ff004,memory_order_acquire)&4u) ||
           atomic_load_explicit((const _Atomic unsigned *)0x401ff6a8,memory_order_acquire);
}
/* AArch64 B2.9.5: no ordinary loads, stores or calls inside the pair.
 * There is exactly one publisher per slot. A synchronous revocation may
 * win before LDAXR, during the attempt or after STLXR. Both reader gates
 * stay closed once revoked; the post-check also removes a late store. */
__attribute__((noinline)) bool v050_arm(_Atomic uintptr_t *slot,uintptr_t target) {
    if (!target || v050_closed()) return false;
    uintptr_t value;
    unsigned status, budget;
    __asm__ volatile(
        "mov %w2,#8\n"
        "1: ldaxr %0,[%3]\n"
        "cbnz %0,2f\n"
        "stlxr %w1,%4,[%3]\n"
        "cbz %w1,3f\n"
        "subs %w2,%w2,#1\n"
        "b.ne 1b\n"
        "2: clrex\nmov %w1,#1\n3:"
        : "=&r"(value),"=&r"(status),"=&r"(budget)
        : "r"(slot),"r"(target) : "memory","cc");
    if (status) return false;
    if (!v050_closed()) return true;
    atomic_store_explicit(slot,0,memory_order_release);
    return false;
}
#endif
