// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include "state.h"

// PORT has already dropped the filesystem lock. Only this supervisor can
// claim owner 1. Owner 2 covers B5FC through return from D30C4C.
typedef struct {
    int (*step)(void *,unsigned,unsigned,uint64_t,int *);
    unsigned (*us)(void *);
} M5Ops;

// Strict deadline, including the last successful poll. Convert the bounded
// budget to ticks so even extreme elapsed values cannot overflow to zero.
static inline int m5_in_time(uint64_t start,uint64_t now,uint32_t hz,uint32_t limit_us) {
    return hz && limit_us && now>=start && now-start<=((uint64_t)hz*limit_us-1)/1000000;
}
static inline int m5_quiet_ring(unsigned wr,unsigned rd,unsigned tail,unsigned irq,
                                unsigned prior,unsigned pending) {
    return wr<16 && wr==rd && tail==0x2b && irq==prior && !pending;
}
static inline int m5_valid(M5State *m,uint64_t g) {
    return g && (M5_LOAD(m->epoch)&~UINT64_C(65535))==g && !M5_LOAD(m->diag.conflict);
}
// quiet_check has already walked EFC0 and checked the boot node budget.
static inline int m5_nodes(unsigned phase,unsigned count,int empty,int pending,int sent) {
    if (phase==M5_DRAIN) return count>=126 && count<=128;
    if (phase==M5_STOP) return count==128 && empty;
    return count==128 || (count==127 && (pending || (sent && empty)));
}
enum { M5_FAILED, M5_DONE, M5_BUSY, M5_OCCUPIED };
enum { M5_DID_CLOSE=1, M5_DID_STOP=2 };
static inline int m5_cycle(M5State *m,const M5Ops *ops,void *ctx,unsigned mode,int *progress) {
    *progress=0;
    M5Diag *d=&m->diag;
    unsigned empty=0;
    if (!__atomic_compare_exchange_n(&d->owner,&empty,1,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) {
        // No ownership, no CLOSED store. Leave the native reload's
        // READY and gate alone until its cache tail releases owner 2.
        d->last_fault=M5_CLOSE;
        return M5_OCCUPIED;
    }
    uint64_t prior=M5_LOAD(m->epoch);
    for (;;) {
        uint64_t g=m5_revoke(m);
        M5_STORE(d->hs,M5_DISARMED);
        d->hs_epoch=g;
        m->intent=mode;
        unsigned phase;
        for (phase=M5_CLOSE;phase<=M5_WAIT;phase++) {
            M5_STORE(d->phase,phase);
            unsigned start=ops->us(ctx);
            int ok=m5_valid(m,g) && ops->step(ctx,phase,mode,g,progress);
            d->elapsed[phase-1]=ops->us(ctx)-start;
            if (!ok || !m5_valid(m,g) || (phase>=M5_DRAIN && M5_LOAD(m->epoch)!=g)) break;
            // A late return in clean reset still needs a complete stock wake.
            if (phase==M5_STOP && M5_LOAD(m->stop_timeout)) {
                d->last_fault=M5_STOP;
                if (mode!=M5_STOCK) ++d->rejected;
                m->intent=mode=M5_STOCK;
            }
        }
        if (phase==M5_PUBLISH && M5_LOAD(d->hs)==M5_RX5) {
            M5_STORE(d->phase,phase);
            m->profile=mode==M5_ON;
            m->proof=7;
            if (ops->step(ctx,phase,mode,g,progress) && m5_valid(m,g) && M5_LOAD(d->hs)==M5_RX5 &&
                m5_commit(m,g,mode)) {
                if (mode==M5_ON) ++d->commits;
                else if (mode==M5_TEST) ++d->test;
                else ++d->restores;
                d->phase=M5_IDLE;
                M5_STORE(d->owner,0);
                return 1;
            }
        }
        d->last_hs=M5_LOAD(d->hs);
        d->last_fault=phase;
        ++d->rejected;
        if (!(*progress&M5_DID_STOP) && !M5_LOAD(d->conflict) && g) {
            // No DMA, reset or payload write took place. Keep the current
            // reference count and never resurrect a concurrently revoked AF.
            uint64_t now=M5_LOAD(m->epoch), next;
            do {
                next=(now&M5_GEN) | (now&65535);
                if (mode!=M5_STOCK && (now&~UINT64_C(65535))==g && !(prior&M5_CLOSED))
                    next|=prior&M5_FURRY;
            } while (!__atomic_compare_exchange_n(&m->epoch,&now,next,0,__ATOMIC_RELEASE,__ATOMIC_RELAXED));
            m->intent=m->profile;
            M5_STORE(d->phase,M5_IDLE);
            M5_STORE(d->owner,0);
            return M5_BUSY;
        }
        m->proof=0;
        if (mode==M5_STOCK || !g || d->conflict) break;
        // Never resume a partial attempt. Reclaim a fresh generation and
        // repeat the entire stop, clean rebuild and handshake from ROM.
        mode=M5_STOCK;
    }
    m5_revoke(m);
    M5_STORE(d->phase,M5_FAULT);
    return 0;
}
