// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* 39-bit VA, 4 KiB translation granule. Allocation happens after planning.
 * Count each image block once and cover every possible aligned heap start.
 * The second pass in session_init must produce the identical layout. */
#ifndef Z5_M3_LAYOUT_H
#define Z5_M3_LAYOUT_H
#include "fenestra_core_port.h"
#include "fenestra_exec.h"

static uint64_t m3_tables(const FxImageBounds *b, uint64_t lo, uint64_t hi,
                          uint64_t bytes, unsigned shift) {
    const uint64_t block=UINT64_C(1)<<shift;
    uint64_t first=b->core_rx_begin>>shift, last=(b->core_rw_end-1)>>shift;
    uint64_t port=b->port_rx_begin>>shift, end=(b->port_rw_end-1)>>shift;
    uint64_t count=last-first+1+end-port+1;
    uint64_t left=first>port ? first:port, right=last<end ? last:end;
    if (left<=right) count-=right-left+1;
    /* At most block-PAGE bytes ahead of an aligned allocation in its
     * first block. Both images and the entire session must lie in DDR. */
    count+=1+((bytes-1+block-FX_EXEC_PAGE)>>shift);
    uint64_t available=((hi-1)>>shift)-(lo>>shift)+1;
    return count<available ? count:available;
}

static void m3_compact(FxExecLayout *p,const FxImageBounds *b,uint64_t lo,uint64_t hi) {
    /* No edits until convergence. Invalid bounds, arithmetic or an
     * unsupported layout keep the SDK's checked conservative allocation. */
    if (!p->tables || p->tables>256 || p->file || p->package ||
        lo>=hi || hi>(UINT64_C(1)<<39) ||
        b->core_rx_begin<lo || b->core_rx_begin>=b->core_rx_end ||
        b->core_rx_end!=b->core_rw_begin || b->core_rw_begin>b->core_rw_end || b->core_rw_end>hi ||
        b->port_rx_begin<lo || b->port_rx_begin>=b->port_rx_end ||
        b->port_rx_end!=b->port_rw_begin || b->port_rw_begin>b->port_rw_end || b->port_rw_end>hi ||
        (b->core_rx_begin<b->port_rw_end && b->port_rx_begin<b->core_rw_end) ||
        ((b->core_rx_begin|b->core_rx_end|b->core_rw_end|b->port_rx_begin|b->port_rx_end|
          b->port_rw_end|lo|hi|p->bytes)&(FX_EXEC_PAGE-1))) return;
    uint32_t original=p->tables*FX_EXEC_PAGE;
    if (p->bytes<=2*original || p->bytes>hi-lo || p->user_tables<original ||
        p->native_stack<2*original || p->api<p->native_stack || p->exchange<p->api ||
        p->extra<p->exchange || p->user_stack<p->extra || p->expected<p->user_stack ||
        p->staging<p->expected || p->image<p->staging || p->image>p->bytes) return;
    uint32_t pages=p->tables;
    for (unsigned i=0;i<16;++i) {
        uint32_t cut=(p->tables-pages)*FX_EXEC_PAGE;
        uint32_t bytes=p->bytes-2*cut;
        uint64_t need=1+m3_tables(b,lo,hi,bytes,30)+m3_tables(b,lo,hi,bytes,21);
        if (need>pages) return;
        if (need==pages) {
            p->tables=pages;
            p->user_tables-=cut;
            cut*=2;
            p->native_stack-=cut;
            p->api-=cut;
            p->exchange-=cut;
            p->extra-=cut;
            p->user_stack-=cut;
            p->expected-=cut;
            p->staging-=cut;
            p->image-=cut;
            p->bytes=bytes;
            return;
        }
        pages=(uint32_t)need;
    }
}
#endif
