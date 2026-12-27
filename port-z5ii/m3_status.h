// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#ifndef Z5_M3_STATUS_H
#define Z5_M3_STATUS_H
#include <stdbool.h>
#include <stdint.h>
#include "port_module_memory.h"

typedef struct { unsigned total,largest,tail; } M3Pool;
bool m3_read_pool(unsigned,M3Pool *);

/* The stock report computes all three fields inside one RTOS lock.
 * Only demand requests from a worker may walk the pool. */
typedef int32_t (*M3ReadStats)(uintptr_t,uint64_t *);
static inline bool m3_sample_pool(const volatile uintptr_t *d,M3ReadStats query,M3Pool *out) {
    if (!d || !query || !out) return false;
    uintptr_t h=d[0],base=d[2];
    unsigned n=(uint32_t)d[1];
    if (base<UINT64_C(0xa00000000) || base>=UINT64_C(0xb00000000) || n<1024 || n>0xb00000 ||
        n>UINT64_C(0xb00000000)-base || h<base || h-base>n-1024u || (h&7)) return false;
    uint64_t values[11]={0};
    if (query(h,values) || h!=d[0] || n!=(uint32_t)d[1] || base!=d[2] ||
        !values[0] || values[0]>n || values[8]>values[0] ||
        values[9]>values[8] || values[10]>values[8]) return false;
    *out=(M3Pool){(unsigned)values[8],(unsigned)values[10],(unsigned)values[9]};
    return true;
}

static inline unsigned m3_pages(unsigned n,unsigned reserve) {
    const unsigned overhead=PORT_MEMORY_PAGE+32u;
    return n>reserve+overhead ? (n-reserve-overhead)&~(PORT_MEMORY_PAGE-1u) : 0;
}
static inline PortMemoryInfo m3_loan_info(M3Pool p) {
    unsigned all=m3_pages(p.total,PORT_MEMORY_RESERVE);
    unsigned one=m3_pages(p.largest,PORT_MEMORY_RESERVE_PIECE);
    if (one>all) one=all;
    if (one>PORT_MEMORY_PIECE_MAX) one=PORT_MEMORY_PIECE_MAX;
    /* M6 v1 statistics describe the pool. BORROW remains unsupported by
     * the frozen Core. No allocation path uses this theoretical budget. */
    return (PortMemoryInfo){PORT_MEMORY_VERSION,sizeof(PortMemoryInfo),all,one,0,0,0,0};
}
#endif
