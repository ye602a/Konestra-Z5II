// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "../z5_atomic.h"
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdatomic.h>

/* The current catalogue streams 64K windows. A future live model swap
 * needs one contiguous model+rank allocation, never a second window.
 * The supervisor owns begin/end. Z7 must also enter through this arbiter.
 * "park" succeeds only after detachment, last reader AND actual free. */
enum { P0_FLOOR=7864320, P0_MODEL=1588736, P0_SCOPE_BYTES=687896, P0_WIRELESS_BYTES=262144,
#ifdef Z5_V060
       P0_EMULORA_BYTES=131072, P0_LONGEXP_BYTES=403200,
#endif
       P0_RESERVE=128, P0_IDLE=0, P0_SCAN, P0_SCOPE, P0_SWAP, P0_TRANSITION, P0_WIRELESS
#ifdef Z5_V060
       , P0_EMULORA_POST, P0_LONGEXP, P0_QR, P0_WIRELESS_QR, P0_WIND
#endif
};
typedef struct {
    _Atomic unsigned owner;
    unsigned epoch;
    void *staging;
    bool parked;
} Pool0;
typedef struct {
    void *ctx;
    bool (*park)(void *);
    bool (*resume)(void *);
    bool (*live)(void *,unsigned);
    unsigned (*remaining)(void *);
    void *(*allocate)(void *,unsigned);
    void (*release)(void *,void *);
} Pool0Ops;
static inline bool pool0_claim(Pool0 *p,unsigned from,unsigned to) {
    return z5_compare32(&p->owner,&from,to);
}
static inline bool pool0_idle_use(Pool0 *p,unsigned use) {
    return (use==P0_SCAN || use==P0_SCOPE || use==P0_WIRELESS
#ifdef Z5_V060
            || use==P0_EMULORA_POST || use==P0_LONGEXP
#endif
           ) && pool0_claim(p,0,use);
}
static inline bool pool0_idle_release(Pool0 *p,unsigned use) {
    return (use==P0_SCAN || use==P0_SCOPE || use==P0_WIRELESS
#ifdef Z5_V060
            || use==P0_EMULORA_POST || use==P0_LONGEXP
#endif
           ) && pool0_claim(p,use,P0_IDLE);
}
#ifdef Z5_V060
#include "../m3_pool.h"
/* A released AF block may sit below other allocations. Consult the
 * locked stock report only when the cheap tail sample cannot admit HIF. */
static inline bool pool0_font_ok(unsigned tail,unsigned bytes) {
    uint64_t need=(uint64_t)bytes+P0_RESERVE;
    M3Pool mp;
    return tail>=P0_FLOOR+need ||
        (m3_read_pool(0,&mp) && mp.total>=P0_FLOOR+need && mp.largest>=need);
}
/* During C120 shell startup the stock task can still take 528,816 bytes
 * while a second model is in flight. Reserve 576 KiB for it, in addition
 * to the 256 KiB AF margin. */
static inline bool pool0_live_model_ok(unsigned remaining,bool settling) {
    return remaining >= P0_FLOOR+P0_MODEL+P0_RESERVE+262144u+(settling ? 576u*1024u:0u);
}
static inline bool pool0_emulora_begin(Pool0 *p,unsigned remaining) {
    if (remaining<P0_FLOOR+P0_EMULORA_BYTES+P0_RESERVE) return false;
    return pool0_idle_use(p,P0_EMULORA_POST);
}
static inline bool pool0_emulora_end(Pool0 *p) {
    return pool0_idle_release(p,P0_EMULORA_POST);
}
static inline bool pool0_longexp_begin(Pool0 *p,unsigned remaining) {
    if (remaining<P0_FLOOR+P0_LONGEXP_BYTES+P0_RESERVE) return false;
    return pool0_idle_use(p,P0_LONGEXP);
}
static inline bool pool0_longexp_end(Pool0 *p) {
    return pool0_idle_release(p,P0_LONGEXP);
}
#endif
static inline bool pool0_wireless_begin(Pool0 *p,unsigned remaining) {
    if (remaining<P0_FLOOR+P0_WIRELESS_BYTES+P0_RESERVE) return false;
    return pool0_idle_use(p,P0_WIRELESS);
}
static inline bool pool0_wireless_end(Pool0 *p) {
#ifdef Z5_V060
    for (;;) {
        unsigned owner=atomic_load(&p->owner);
        if (owner!=P0_WIRELESS && owner!=P0_WIRELESS_QR) return false;
        if (pool0_claim(p,owner,owner==P0_WIRELESS?P0_IDLE:P0_QR)) return true;
    }
#else
    return pool0_idle_release(p,P0_WIRELESS);
#endif
}
#ifdef Z5_V060
static inline bool pool0_qr_begin(Pool0 *p,unsigned remaining,unsigned bytes) {
    if (remaining<P0_FLOOR+P0_RESERVE || bytes>remaining-P0_FLOOR-P0_RESERVE) return false;
    return pool0_claim(p,P0_IDLE,P0_QR) || pool0_claim(p,P0_WIRELESS,P0_WIRELESS_QR);
}
static inline void pool0_qr_end(Pool0 *p) {
    if (!pool0_claim(p,P0_WIRELESS_QR,P0_WIRELESS)) (void)pool0_claim(p,P0_QR,P0_IDLE);
}
#endif
static inline void pool0_restore(Pool0 *p,const Pool0Ops *ops) {
    bool resume=p->parked && ops->live(ops->ctx,p->epoch) &&
        ops->remaining(ops->ctx)>=P0_FLOOR+P0_SCOPE_BYTES+P0_RESERVE && ops->resume(ops->ctx);
    p->parked=false;
    atomic_store(&p->owner,resume ? P0_SCOPE:0);
}
#ifdef Z5_V060
/* Report memory pressure at the failed admission, not by sampling again
 * after release. A busy owner or a stale epoch is never a RAM failure. */
static inline void *pool0_try_begin(Pool0 *p,const Pool0Ops *ops,unsigned epoch,bool *low) {
    if (low) *low=false;
#else
static inline void *pool0_begin(Pool0 *p,const Pool0Ops *ops,unsigned epoch) {
#endif
    unsigned prev=atomic_load(&p->owner);
    if ((prev && prev!=P0_SCOPE) || !ops->live(ops->ctx,epoch) ||
        !pool0_claim(p,prev,P0_TRANSITION)) return 0;
    if (prev==P0_SCOPE && !ops->park(ops->ctx)) {
        atomic_store(&p->owner,P0_SCOPE);
        return 0;
    }
    p->parked=prev==P0_SCOPE;
    p->epoch=epoch;
    void *block=0;
#ifdef Z5_V060
    if (ops->live(ops->ctx,epoch)) {
        unsigned available=ops->remaining(ops->ctx);
        if (available>P0_FLOOR+P0_MODEL+P0_RESERVE)
            block=ops->allocate(ops->ctx,P0_MODEL);
        if (!block && low) *low=true;
    }
    if (block && ops->remaining(ops->ctx)<P0_FLOOR) {
        if (low) *low=true;
        ops->release(ops->ctx,block);
        pool0_restore(p,ops);
        return 0;
    }
    if (!block || !ops->live(ops->ctx,epoch)) {
#else
    if (ops->live(ops->ctx,epoch) && ops->remaining(ops->ctx)>=P0_FLOOR+P0_MODEL+P0_RESERVE)
        block=ops->allocate(ops->ctx,P0_MODEL);
    if (!block || ops->remaining(ops->ctx)<P0_FLOOR || !ops->live(ops->ctx,epoch)) {
#endif
        if (block) ops->release(ops->ctx,block);
        pool0_restore(p,ops);
        return 0;
    }
    p->staging=block;
    atomic_store(&p->owner,P0_SWAP);
    return block;
}
#ifdef Z5_V060
static inline void *pool0_begin(Pool0 *p,const Pool0Ops *ops,unsigned epoch) {
    return pool0_try_begin(p,ops,epoch,0);
}
#endif
static inline bool pool0_end(Pool0 *p,const Pool0Ops *ops,void *block) {
    if (!block || !pool0_claim(p,P0_SWAP,P0_TRANSITION)) return false;
    if (p->staging!=block) { atomic_store(&p->owner,P0_SWAP); return false; }
    p->staging=0;
    ops->release(ops->ctx,block);
    pool0_restore(p,ops);
    return true;
}
