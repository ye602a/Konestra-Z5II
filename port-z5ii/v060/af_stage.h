// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include "../z5_atomic.h"
#include <stdbool.h>
#include "at_probe.h"

#define AF_DRAM_BASE UINT64_C(0xa162d4000)
#define AF_DRAM_BYTES (1600u*1024u)

static inline bool v60_wb_page(V060Par p, uintptr_t pa) {
    const uint64_t mask=UINT64_C(0xff00fffffffff001);
    uint64_t want=UINT64_C(0xff00000000000000)|(pa&UINT64_C(0xfffffffff000));
    return (p.read&mask)==want && (p.write&mask)==want;
}

/* The lease covers the last 300 pages of one L2 block and 100 of
 * the next. A busy lease never starts a parallel Pool 0 transaction. */
enum AfStageResult { AF_STAGE_POOL, AF_STAGE_DRAM, AF_STAGE_BUSY };
static inline enum AfStageResult af_stage_claim(_Atomic unsigned *owner,
                                               V060Par (*translate)(uintptr_t)) {
    static const uintptr_t pages[]={AF_DRAM_BASE,UINT64_C(0xa16400000),
                                    AF_DRAM_BASE+AF_DRAM_BYTES-4096};
    unsigned idle=0;
    if (!z5_compare32(owner,&idle,1)) return AF_STAGE_BUSY;
    for (unsigned i=0;i<3;i++) {
        if (!v60_wb_page(translate(pages[i]),pages[i])) {
            atomic_store(owner,0);
            return AF_STAGE_POOL;
        }
    }
    return AF_STAGE_DRAM;
}
