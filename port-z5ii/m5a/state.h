// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include <stdint.h>
#include <stddef.h>

#define M5_BODY_SPACE 1540608u
#define M5_STAGE_BYTES (M5_BODY_SPACE+48128u)
#define M5_MAGIC 0x41355352u
#define M5_CLOSED (UINT64_C(1)<<63)
#define M5_FURRY (UINT64_C(1)<<62)
#define M5_GEN (M5_FURRY-65536)
#define M5_H UINT64_C(0xa009e0000)
#define M5_BA UINT64_C(0xa00200000)
#define M5_DATA UINT64_C(0xa002e0000)
#define M5_MODEL UINT64_C(0xa013cc0b0)
#define M5_ROM UINT64_C(0x41f40000)
#define M5_LOAD(x) __atomic_load_n(&(x),__ATOMIC_ACQUIRE)
#define M5_STORE(x,v) __atomic_store_n(&(x),(v),__ATOMIC_RELEASE)
#define M5_INC(x) __atomic_add_fetch(&(x),1,__ATOMIC_ACQ_REL)
enum { M5_STOCK, M5_ON, M5_TEST };
enum { M5_IDLE, M5_CLOSE, M5_DRAIN, M5_STOP, M5_COPY, M5_COLD, M5_WAIT, M5_PUBLISH, M5_FAULT };
enum { M5_DISARMED, M5_RELEASED, M5_RX1, M5_TX5, M5_RX5, M5_INVALID };
enum { M5_FRAME_SLOTS=16, M5_NODE_SLOTS=16 };
typedef struct {
    uint32_t phase, cold, hs, blocked, rx1, tx5, rx5, native;
    uint32_t irq, elapsed[6], restores, commits, rejected, drops[3], test;
    uint32_t ring, driver, owner, stale, conflict, wolf, seen_a, seen_b;
    uint32_t reset, dma, flushed, last_fault, last_hs, timeouts, isr_seq;
    uint32_t tx_args, tx_sent, completed, image_crc, model_crc, release_irq, writes;
    uint64_t hs_epoch, release_tick, rx1_tick, tx5_tick, rx5_tick;
} M5Diag;
typedef struct {
    uint32_t magic, abi, length, build;
    uint64_t epoch;
    uint32_t accepted, live, profile, proof;
    uint32_t cancel, intent, reason, stop_timeout;
    uint64_t stop_started;
    uint8_t bh[4096];
    M5Diag diag;
    uintptr_t frames[M5_FRAME_SLOTS];
    struct { uintptr_t q; uint64_t epoch; } node[M5_NODE_SLOTS];
} M5State;

static inline int m5_identity(const M5State *m) {
    return m->magic==M5_MAGIC && m->abi==1 && m->build==M5_BUILD &&
           m->length==0x2840+sizeof *m;
}
static inline int m5_open(uint64_t g) {
    return (g&(M5_CLOSED|M5_FURRY))==M5_FURRY && (g&M5_GEN);
}
static inline uint64_t m5_revoke(M5State *m) {
    uint64_t g=M5_LOAD(m->epoch), next;
    do {
        uint64_t n=g&M5_GEN;
        next=M5_CLOSED | (g&65535) | (n==M5_GEN ? n : n+65536);
    } while (!__atomic_compare_exchange_n(&m->epoch,&g,next,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE));
    M5_INC(m->cancel);
    return (next&M5_GEN)==M5_GEN ? 0 : next&~UINT64_C(65535);
}
static inline int m5_commit(M5State *m,uint64_t expect,unsigned mode) {
    if (!expect || !(expect&M5_CLOSED) || (expect&65535) || (expect&M5_GEN)==M5_GEN) return 0;
    uint64_t next=(expect&M5_GEN) | (mode==M5_ON ? M5_FURRY : 0);
    return __atomic_compare_exchange_n(&m->epoch,&expect,next,0,__ATOMIC_RELEASE,__ATOMIC_RELAXED);
}
static inline int m5_acquire(M5State *m) {
    unsigned cancel=M5_LOAD(m->cancel);
    uint64_t g=M5_LOAD(m->epoch);
    if (!m5_open(g)) return 0;
    if ((g&65535)==65535) { m5_revoke(m); return 0; }
    if (!__atomic_compare_exchange_n(&m->epoch,&g,g+1,1,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED)) return 0;
    if (!((M5_LOAD(m->epoch)^g)&~UINT64_C(65535)) && cancel==M5_LOAD(m->cancel)) return 1;
    __atomic_fetch_sub(&m->epoch,1,__ATOMIC_RELEASE);
    return 0;
}
static inline void m5_release(M5State *m) {
    __atomic_fetch_sub(&m->epoch,1,__ATOMIC_RELEASE);
}
static inline int m5_frame(M5State *m,uintptr_t sp,int leave) {
    // Original frame stack, independent of the register-save stack in the bridge.
    if (!sp || (!leave && !m5_acquire(m))) return 0;
    for (unsigned i=0;i<M5_FRAME_SLOTS;i++) {
        uintptr_t old=leave ? sp : 0;
        if (__atomic_compare_exchange_n(&m->frames[i],&old,leave ? 0 : sp,0,
                                        __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) return 1;
        if (!leave && old==sp) break;
    }
    if (!leave) m5_release(m);
    return 0;
}
static inline void m5_bad(M5Diag *d) {
    M5_INC(d->blocked);
    M5_STORE(d->hs,M5_INVALID);
}
static inline unsigned m5_rounds(unsigned ch) {
    return ch=='A' ? 10 : ch>='1' && ch<='9' ? ch-'0' : 1;
}
static inline int m5_native_claim(M5State *m,uint64_t g) {
    unsigned none=0;
    return !(g&(M5_FURRY|M5_CLOSED)) &&
           __atomic_compare_exchange_n(&m->diag.owner,&none,2,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
}
static inline int m5_tx_begin(M5Diag *d,uintptr_t *x) {
    return M5_LOAD(d->hs)==M5_RX1 && M5_LOAD(d->irq)==d->isr_seq &&
           x[0]==5 && x[1]==M5_H && x[2]==0xa8 && !x[3];
}
static inline int m5_handshake(M5State *m,uint64_t g,unsigned step,uint64_t tick,
                               unsigned cmd,uintptr_t h,unsigned n,uintptr_t assoc,int sent) {
    M5Diag *d=&m->diag;
    unsigned prev=M5_LOAD(d->hs);
    unsigned irq=M5_LOAD(d->irq);
    if (d->hs_epoch!=g || M5_LOAD(m->epoch)!=g || !(g&M5_CLOSED) ||
        prev<M5_RELEASED || prev>=M5_RX5 || step!=prev+1 ||
        (step==M5_RX1 && (cmd!=1 || irq<=d->release_irq || tick<d->release_tick)) ||
        (step==M5_TX5 && (cmd!=5 || h!=M5_H || n!=0xa8 || assoc || !sent ||
                         tick<d->rx1_tick || irq<d->isr_seq)) ||
        (step==M5_RX5 && (cmd!=5 || irq<=d->isr_seq || tick<d->tx5_tick))) {
        m5_bad(d);
        return 0;
    }
    if (step==M5_RX1) { d->rx1_tick=tick; ++d->rx1; d->isr_seq=irq; }
    if (step==M5_TX5) { d->tx5_tick=tick; ++d->tx5; }
    if (step==M5_RX5) { d->rx5_tick=tick; ++d->rx5; }
    if (__atomic_compare_exchange_n(&d->hs,&prev,step,0,__ATOMIC_RELEASE,__ATOMIC_RELAXED)) return 1;
    m5_bad(d);
    return 0;
}

static inline void m5_receive(M5State *m,uint64_t g,unsigned op,uint64_t tick,uint32_t raw) {
    if (raw&0x2000u) m5_bad(&m->diag);
    else m5_handshake(m,g,op==12 ? M5_RX1 : M5_RX5,tick,raw&0x1fffu,0,0,0,0);
}

// A failed native admission leaves the auxiliary buffers live. Only touch
// the exact per-request work block that matches the C 1.20 AF binding.
enum { M5_VEH, M5_FI, M5_DM };
static inline void m5_aux(M5State *m, unsigned kind, uintptr_t q, uintptr_t desc,
                          uint64_t token,int count) {
    if (kind>M5_DM || !q || !desc) return;
    if (count && !(token&M5_CLOSED) && !((token^M5_LOAD(m->epoch))&~UINT64_C(65535))) return;
    if (kind==M5_VEH) {
        if (*(uintptr_t *)(desc+0x88)!=desc+0x679c0) return;
        for (unsigned i=0;i<208;i++) *(uint8_t *)(desc+0x679c0+i)=0;
    } else {
        if (*(uintptr_t *)(q+16)!=q+0x58) return;
        for (unsigned i=0;i<(kind==M5_FI ? 52u : 8u);i++) *(uint8_t *)(q+0x58+i)=0;
    }
    M5_INC(m->diag.drops[kind]);
}
