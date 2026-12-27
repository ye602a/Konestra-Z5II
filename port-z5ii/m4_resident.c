// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* U29. Single EL1 monitor, no EL0 call surface. The observer page is owned
 * for the life of the boot. Its private prefix never crosses either ABI. */
#include "m4.h"
#include "fk_sd_loader.h"

#ifdef Z5_M5A
#include "m5a/state.h"
#endif
typedef struct {
    struct fk_control fk;
    M4Inputs in;
    unsigned accepted, scanned, interrupted;
    uint64_t supervised;
#ifdef Z5_M5A
    M5State m;
#endif
} Resident;
#ifdef Z5_M5A
_Static_assert(offsetof(Resident,m)==0x2840 && offsetof(Resident,m.epoch)==0x2850 &&
               offsetof(Resident,m.bh)==0x2880 && offsetof(Resident,m.diag)==0x3880 &&
               sizeof(Resident)==15064,"M5 layout");
#endif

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
    return word(a+0x758)==1 && !in->stop && !(word(a+4)&4) && !word(a+0x6a8) &&
           in->owner<2 && word(a+0x6a0)==in->owner &&
           !(((word(a+0x6ac)^in->generation)>>(16*in->owner))&0xffffu);
}
static int m4_live(struct fk_control *c) {
    return m4_current(c) && !word(((Resident *)c)->in.alias+0x6d8);
}
static int m4_readable(struct fk_control *c) {
    Resident *r=(Resident *)c;
    if (!m4_current(c)) return 0;
    unsigned tail=fk_pool_tail();
    if (tail && (!c->proc || tail<c->proc)) __atomic_store_n(&c->proc,tail,__ATOMIC_RELEASE);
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

/* Only the running supervisor may enter the writer. The private task
 * descriptor is unused by this port. id=1 pending, 2 read-only, 0 armed.
 * The only transition out of pending is the boot decision under card_lock. */
static int m4_writer(struct fk_control *c) {
    uintptr_t a=((Resident *)c)->in.alias;
    return !c->id && word(a+0x7c4)==1 && word(a+0x758)==1;
}
static int m4_transfer(struct fk_control *c) {
    if (!m4_writer(c)) return 0;
    uintptr_t a=((Resident *)c)->in.alias;
    __atomic_add_fetch((unsigned *)(a+0x7c0),1,__ATOMIC_RELAXED);
    return 1;
}
static void m4_timing(struct fk_control *c,uint64_t begin);
#include "worker.inc"
#ifdef Z5_M5A
#include "m5a/projection.c"
#endif
static void m4_timing(struct fk_control *c,uint64_t begin) {
    Resident *r=(Resident *)c;
    if (word(r->in.alias+0x7c0)!=1) return;
    unsigned *gap=(unsigned *)(r->in.alias+0x774);
    *gap=r->supervised>begin ? elapsed_us(r->supervised-begin) : 0;
    *(unsigned *)(r->in.alias+0x7d0)=elapsed_us(begin-r->supervised);
}

static void m4_sample(struct fk_control *c) {
    unsigned tail=fk_pool_tail();
    unsigned staged=word(((Resident *)c)->in.alias+0x7d4);
    if (staged && staged<tail) tail=staged;
    if (tail && (!c->proc || tail<c->proc)) __atomic_store_n(&c->proc,tail,__ATOMIC_RELEASE);
    uintptr_t a=((Resident *)c)->in.alias;
    unsigned values[]={0x4f52344d,(unsigned)c->id,LOAD(c->ipu.submits),LOAD(c->ipu.completes),
                       LOAD(c->ipu.dma),LOAD(c->ipu.resets),LOAD(c->priority),LOAD(c->proc)};
    __atomic_add_fetch((unsigned *)(a+0x688),1,__ATOMIC_ACQ_REL);
    for (unsigned i=0;i<8;i++) __atomic_store_n((unsigned *)(a+0x7a0+i*4),values[i],__ATOMIC_RELAXED);
    __atomic_add_fetch((unsigned *)(a+0x688),255,__ATOMIC_RELEASE);
}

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
#ifdef Z5_M5A
    if (c->last_err==FK_BUSY_IPU && c->state==FK_WAIT) return;
#endif
    isolate_unhealthy(c,FK_BUSY_IPU);
}
unsigned m4_tick(const M4Inputs *in,M4Status *out) {
    uintptr_t *slot=(uintptr_t *)(in->alias+0x750);
    Resident *r=(Resident *)__atomic_load_n(slot,__ATOMIC_ACQUIRE);
#ifdef Z5_M5A
    if (in->build!=M5_BUILD || (r && !m5_identity(&r->m))) return 0;
#endif
    if (!r) {
        if (in->stop) return 0;
        void *raw=in->allocate(sizeof *r+63,0);
        if (!raw) { out->error=FK_STAGING_FAILED; return 0; }
        r=(Resident *)(((uintptr_t)raw+63)&~(uintptr_t)63);
        for (unsigned i=0;i<sizeof *r;i++) ((uint8_t *)r)[i]=0;
        r->in=*in;
#ifdef Z5_M5A
        r->m.magic=M5_MAGIC; r->m.abi=1; r->m.length=sizeof *r; r->m.build=M5_BUILD;
#endif
        r->fk.id=1;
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
    m4_sample(c);
    if (word(in->alias+0x758)!=1) return 0;
    if (!r->supervised) r->supervised=ticks();
    r->in.no_io=in->no_io;
    r->in.stop |= in->stop;
    if (c->id==1) {
        if (word(in->alias+0x7c4)!=1 || !m4_live(c)) {
            t->proof_flags|=FK_WRITE_DISABLED_BUILD;
            __atomic_store_n(&c->id,2,__ATOMIC_RELEASE);
        } else {
            for (unsigned i=0;i<4 && !fk_boot_ready() && m4_live(c);++i)
                if (fk_api.delay(10)) break;
            if (!fk_boot_ready() || !m4_live(c)) {
                t->proof_flags|=FK_WRITE_DISABLED_BUILD;
                __atomic_store_n(&c->id,2,__ATOMIC_RELEASE);
            } else __atomic_store_n(&c->id,0,__ATOMIC_RELEASE);
        }
        __atomic_store_n((unsigned *)(in->alias+0x764),fk_boot_ready(),__ATOMIC_RELEASE);
    }
    if (c->id) {
        /* Even shutdown, a lost event or an unavailable card cannot close
         * the gate or invoke a rollback on an observation-only boot. */
        t->proof_flags|=FK_WRITE_DISABLED_BUILD;
    } else if (!m4_current(c)
#ifdef Z5_M5A
               || (c->activated && (!m4_live(c) || word(in->alias+0x6ac)!=r->accepted ||
                                    (LOAD(r->m.epoch)&M5_CLOSED)))
#endif
    ) {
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
    }
    m4_sample(c);
    *out=(M4Status){c->state,t->live_754_crc32,LOAD(c->ipu.blocked),LOAD(c->ipu.pending),
                    t->rollback_pending,c->last_err,t->proof_flags};
    return t->rollback_pending && c->state!=FK_FAULT_ISOLATED;
}

/* U31 has no writer role, including on error return from run_worker. */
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
    return (M4Inputs){a,z5_general,exclusive_boot,word(a+0x6c8),word(a+0x6a0),stop
#ifdef Z5_M5A
        ,M5_BUILD
#endif
    };
}
void m4_preflight(uintptr_t a) {
    M4Inputs in=early(a,0);
    M4Status out={0};
    if (!word(a+0x758)) (void)m4_tick(&in,&out);
}
void m4_handoff(uintptr_t a) {
    /* Completion marker only. Never borrow the supervisor's control. */
    __atomic_store_n((unsigned *)(a+0x7c8),1,__ATOMIC_RELEASE);
}
