// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* U29. Single EL1 monitor, no EL0 call surface. The observer page is owned
 * for the life of the boot. Its private prefix never crosses either ABI. */
#include "m4.h"
#include "fk_sd_loader.h"

typedef struct {
    struct fk_control fk;
    M4Inputs in;
    unsigned accepted, scanned, interrupted;
    uint64_t published;
} Resident;

static unsigned m4_owner(struct fk_control *c) {
    return ((Resident *)c)->in.owner;
}
static void m4_no_io(struct fk_control *c) {
    ((Resident *)c)->in.no_io();
}
static unsigned word(uintptr_t addr) {
    return __atomic_load_n((unsigned *)addr,__ATOMIC_ACQUIRE);
}
static int m4_current(struct fk_control *c) {
    M4Inputs *in=&((Resident *)c)->in;
    uintptr_t a=in->alias;
    return !in->stop && !(word(a+4)&4) && !word(a+0x6a8) &&
           in->owner<2 && word(a+0x6a0)==in->owner &&
           !(((word(a+0x6ac)^in->generation)>>(16*in->owner))&0xffffu);
}
static int m4_live(struct fk_control *c) {
    return m4_current(c) && !word(((Resident *)c)->in.alias+0x6d8);
}
static int m4_readable(struct fk_control *c) {
    Resident *r=(Resident *)c;
    if (!m4_current(c)) return 0;
    if (!m4_live(c) || word(r->in.alias+0x6ac)!=r->accepted) {
        r->interrupted=1;
        return 0;
    }
    return 1;
}
static int m4_retry(struct fk_control *c,int error) {
    Resident *r=(Resident *)c;
    if (!m4_current(c)) return 0;
    if (error==FK_IO || error==FK_MOUNT || r->interrupted) {
        r->scanned=0;
        return 1;
    }
    return 0;
}

#include "worker.inc"

#ifndef FK_SD_HOST_SIM
void *memcpy(void *to,const void *from,size_t bytes) {
    copy(to,from,bytes);
    return to;
}
#endif
static void m4_stop(struct fk_control *c) {
    struct fk_telemetry *t=&c->telemetry;
    if (c->state==FK_FAULT_ISOLATED) return;
    if ((!c->activated && !t->rollback_pending) || noop_matches_rom(c)) {
        c->activated=0;
        if (LOAD(c->ipu.gap) && !(LOAD(c->ipu.gate_word)&CLOSED))
            __atomic_store_n(&c->ipu.gate_word,RETIRED,__ATOMIC_RELEASE);
        if (!c->safe_latched) record(c,FK_SAFE,FK_CHANGED);
        return;
    }
    m4_no_io(c);
    for (unsigned attempt=0;attempt<4 && healthy(c);++attempt) {
        rollback(c,&fk_api,FK_CHANGED,0,0);
        if (!t->rollback_pending || c->state==FK_FAULT_ISOLATED) return;
        if (attempt==3 || fk_api.delay(10)) break;
    }
    isolate_unhealthy(c,FK_BUSY_IPU);
}
unsigned m4_tick(const M4Inputs *in,M4Status *out) {
    uintptr_t *slot=(uintptr_t *)(in->alias+0x750);
    Resident *r=(Resident *)__atomic_load_n(slot,__ATOMIC_ACQUIRE);
    if (!r) {
        if (in->stop) return 0;
        void *raw=in->allocate(sizeof *r+63,0);
        if (!raw) { out->error=FK_STAGING_FAILED; return 0; }
        r=(Resident *)(((uintptr_t)raw+63)&~(uintptr_t)63);
        for (unsigned i=0;i<sizeof *r;i++) ((uint8_t *)r)[i]=0;
        r->in=*in;
        r->fk.raw=(uintptr_t)r; /* permanent, self-authenticating identity */
        r->fk.magic=FK_MAGIC;
        r->fk.hook_hit_count=1;
        r->fk.telemetry.gate_state=FK_OPEN;
        r->fk.telemetry.transition_reason=FK_BOOT_INIT;
        r->fk.telemetry.last_failure_offset=UINT32_MAX;
        r->fk.telemetry.proof_flags=FK_BUILD_PROOF;
        r->fk.version=r->fk.boot_gen=r->fk.started=r->fk.telemetry.boot_gen=1;
        r->fk.ipu.published=FK_MAGIC;
        __atomic_store_n(slot,(uintptr_t)r,__ATOMIC_RELEASE);
    }
    struct fk_control *c=&r->fk;
    struct fk_telemetry *t=&c->telemetry;
    r->in.no_io=in->no_io;
    r->in.stop |= in->stop;
    if (!m4_current(c)) {
        r->in.stop=1;
        __atomic_add_fetch(&t->snapshot_seq,1,__ATOMIC_ACQ_REL);
        m4_stop(c);
        __atomic_add_fetch(&t->snapshot_seq,1,__ATOMIC_RELEASE);
    } else if (!word(in->alias+0x6d8) && word(in->alias+0x6ac)==in->generation) {
        // Only an accepted secondary change requests another card scan.
        if (r->accepted!=in->generation) r->scanned=0;
        r->accepted=in->generation;
        r->interrupted=0;
        struct fk_rom api=fk_api;
        api.alloc=in->allocate;
        fk_poll(c,&api);
        if (!r->published && t->commit_count) r->published=ticks();
    }
    *out=(M4Status){c->state,t->live_754_crc32,LOAD(c->ipu.blocked),LOAD(c->ipu.pending),
                    t->rollback_pending,c->last_err,t->proof_flags};
    return t->rollback_pending && c->state!=FK_FAULT_ISOLATED;
}

/* Before the Port exists, the bootstrap owns the card exclusively. Use
 * the stricter non-VNVM floor and exactly the General pool allocator.
 * No staging survives this call. The pending menu will allocate later. */
static void *z5_general(unsigned bytes,unsigned pool) {
    const unsigned floor=31u*262144u;
    if (pool || fk_pool_tail()<(uint64_t)floor+bytes+128) return NULL;
    void *p=fk_api.alloc(bytes,0);
    if (p && fk_pool_tail()<floor) {
        fk_api.release(p);
        return NULL;
    }
    return p;
}
static void exclusive_boot(void) {}
static M4Inputs early(uintptr_t a,unsigned stop) {
    return (M4Inputs){a,z5_general,exclusive_boot,word(a+0x6c8),word(a+0x6a0),stop};
}
void m4_preflight(uintptr_t a) {
    M4Inputs in=early(a,0);
    M4Status out={0};
    unsigned *stats=(unsigned *)(a+0x760);
    stats[0]=fk_pool_tail();
    for (unsigned i=0;i<4 && !fk_boot_ready() && !(word(a+4)&4) && !word(a+0x6a8);++i)
        if (fk_api.delay(10)) return;
    stats[1]=fk_boot_ready();
    if (!stats[1]) return;
    m4_tick(&in,&out);
    if (out.state==FK_WAIT && !out.error) m4_tick(&in,&out);
    stats[2]=fk_pool_tail();
    stats[3]=out.state;
    stats[4]=out.error;
}
void m4_handoff(uintptr_t a) {
    unsigned owner=0;
    Resident *r=*(Resident **)(a+0x750);
    if (r && r->published) *(unsigned *)(a+0x774)=elapsed_us(ticks()-r->published);
    if ((word(a+4)&12)==8 && word(a+0x6b0) && word(a+0x75c) &&
        __atomic_compare_exchange_n((unsigned *)(a+0x758),&owner,1,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))
        return;
    M4Inputs in=early(a,1);
    M4Status out={0};
    (void)m4_tick(&in,&out);
}
