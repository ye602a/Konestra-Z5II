// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include <stdint.h>

/* R284. No mapping, cache operation or load/store through either address.
 * The two permissions are translations only. Keep PAR private to this CPU. */
typedef struct { uint64_t read, write; } V060Par;

#if defined(Z5_DEV) && defined(__aarch64__)
static inline V060Par v060_translate(uintptr_t va) {
    uint64_t flags,saved;
    V060Par p;
    __asm__ volatile(
        "mrs %0, daif\n\tmsr daifset, #15\n\tmrs %1, par_el1\n\t"
        "at s1e1r, %4\n\tisb\n\tmrs %2, par_el1\n\t"
        "at s1e1w, %4\n\tisb\n\tmrs %3, par_el1\n\t"
        "msr par_el1, %1\n\tmsr daif, %0"
        : "=&r"(flags), "=&r"(saved), "=&r"(p.read), "=&r"(p.write)
        : "r"(va) : "memory");
    return p;
}
#endif

/* Up to 14 characters per endpoint. F=1 does not carry a PA or Attr.
 * Drop only the page offset (12 bits), never truncate high PA bits. */
static inline unsigned v060_par_text(char *s,V060Par p) {
    static const char hex[]="0123456789ABCDEF";
    uint64_t mask=UINT64_C(0xff00fffffffff000);
    unsigned n=0;
    s[n++]=(p.read&1) ? '-':'R';
    s[n++]=(p.write&1) ? '-':'W';
    if ((p.read&p.write)&1) {
        s[n++]='F';
        s[n++]=hex[(p.read>>5)&3];
        s[n++]=hex[(p.read>>1)&15];
        s[n++]='/';
        s[n++]=hex[(p.write>>5)&3];
        s[n++]=hex[(p.write>>1)&15];
    } else if (!((p.read|p.write)&1) && ((p.read^p.write)&mask)) {
        s[n++]='!';
    } else {
        uint64_t par=(p.read&1) ? p.write:p.read;
        s[n++]=hex[par>>60];
        s[n++]=hex[(par>>56)&15];
        s[n++]='/';
        uint64_t page=(par>>12)&UINT64_C(0xfffffffff);
        for (int shift=32;shift>=0;shift-=4) {
            if (shift<=20 || page>>shift) s[n++]=hex[(page>>shift)&15];
        }
    }
    s[n]=0;
    return n;
}
