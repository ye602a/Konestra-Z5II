// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "publish.h"
/* A53 lacks LSE. No irreversible operation is emulated by a plain store
 * to the protected object on exhaustion. Use the separate terminal stop,
 * observed by both the static entry guards and the supervisor. */
static void z5_exhausted(void) {
    if (gate) {
        uintptr_t base=(uintptr_t)gate-4;
        atomic_store((_Atomic unsigned *)(base+V050_RMW_FAULT),1);
        atomic_store((_Atomic unsigned *)(base+0x6a8),2);
    }
}
#define Z5_COMPARE(bits,type,r) \
__attribute__((noinline)) bool z5_compare##bits(volatile _Atomic type *p,type *expected,type next) { \
    unsigned status,budget; \
    type old; \
    __asm__ volatile( \
        "mov %w2,#8\n1: ldaxr %" r "0,[%3]\n" \
        "cmp %" r "0,%" r "4\nb.ne 2f\n" \
        "stlxr %w1,%" r "5,[%3]\ncbz %w1,3f\n" \
        "subs %w2,%w2,#1\nb.ne 1b\n2: clrex\nmov %w1,#1\n3:" \
        : "=&r"(old),"=&r"(status),"=&r"(budget) \
        : "r"(p),"r"(*expected),"r"(next) : "cc","memory"); \
    if (status) *expected=old; \
    return !status; \
}
Z5_COMPARE(32,unsigned,"w")
Z5_COMPARE(64,uintptr_t,"")
#undef Z5_COMPARE

/* The high half of the return is nonzero only on exhaustion. */
__attribute__((noinline)) uint64_t z5_update32(volatile _Atomic unsigned *p,
                                                unsigned keep,unsigned set,unsigned add) {
    unsigned old,status,budget,next;
    __asm__ volatile(
        "mov %w2,#8\n1: ldaxr %w0,[%4]\n"
        "and %w3,%w0,%w5\norr %w3,%w3,%w6\nadd %w3,%w3,%w7\n"
        "stlxr %w1,%w3,[%4]\ncbz %w1,2f\n"
        "subs %w2,%w2,#1\nb.ne 1b\nclrex\n2:"
        : "=&r"(old),"=&r"(status),"=&r"(budget),"=&r"(next)
        : "r"(p),"r"(keep),"r"(set),"r"(add) : "cc","memory");
    if (!status) return old;
    z5_exhausted();
    return UINT64_MAX;
}
__attribute__((noinline)) const uint16_t *z5_loan(_Atomic(const uint16_t *) *p,
                                                   const uint16_t *next) {
    const uint16_t *old;
    unsigned status,budget;
    __asm__ volatile(
        "mov %w2,#8\n1: ldaxr %0,[%3]\nstlxr %w1,%4,[%3]\n"
        "cbz %w1,2f\nsubs %w2,%w2,#1\nb.ne 1b\nclrex\n2:"
        : "=&r"(old),"=&r"(status),"=&r"(budget)
        : "r"(p),"r"(next) : "cc","memory");
    if (!status) return old;
    z5_exhausted();
    return 0; /* never release a reader on an unsuccessful exchange */
}
