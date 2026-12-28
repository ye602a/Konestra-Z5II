// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* Included only by the SD supervisor. Reuse the resident's one control,
 * the observer gate and its ROM rollback. No second admission gate. */
#include "zsp_bind.h"
#include "fk_sd_loader.h"
#define Z_ROM ((const uint8_t *)0x425f00b0ull)
#define Z_LIVE ((const uint8_t *)0xa013cc0b0ull)
#define Z_API ((const struct fk_rom *)ZFN_fk_api)
#define Z_CALL(name,type) FN(ZFN_##name,type)
#define Z_ACQ(x) __atomic_load_n(&(x),__ATOMIC_ACQUIRE)
typedef struct fk_control Control;
typedef struct {
    Control c;
    M4Inputs in;
    unsigned accepted, scanned, interrupted;
    uint64_t supervised;
#ifdef Z5_M5A
    M5State m;
#endif
} ZResident;
_Static_assert(offsetof(ZResident,in)==0x2800,"resident inputs");
#ifndef Z5_M5A
_Static_assert(sizeof(ZResident)==0x2840 && offsetof(ZResident,scanned)==0x282c,"M4 resident");
#endif
typedef struct {
    uint8_t key[32], model[32], image[32];
    uint32_t crc;
} ZBinding;
static const ZBinding approved[]={
#include "approved.inc"
};
typedef struct {
    ZResident *r;
    const ZBinding *binding;
    unsigned slot, flags, bh, bank;
} ZTransfer;
static bool ticket(void);
static bool admissible(Control *c) {
    return !c->id && atomic_load(W(0x7c4))==1 && atomic_load(W(0x758))==1 &&
           Z_CALL(healthy,int (*)(Control *))(c);
}
#ifdef Z5_M5A
static uint64_t stamp(void) {
    uint64_t t;
    __asm__ volatile("isb; mrs %0,cntvct_el0":"=r"(t));
    return t;
}
#endif
static void identity(ZTransfer *x) {
    Control *c=&x->r->c;
    c->verified_crc32=c->candidate_crc;
    memcpy(c->verified_sha256,c->candidate_sha,32);
    c->telemetry.transition_reason=FK_VERIFY_OK;
}
static void commit(ZTransfer *x) {
    Control *c=&x->r->c;
    struct fk_telemetry *t=&c->telemetry;
    t->rollback_pending=0;
    t->proof_flags|=FK_LIVE_READBACK_VALID;
    ++t->live_gen;
    c->activated=!!x->slot;
    c->last_err=FK_OK;
    c->busy_backoff=0;
    if (x->slot) {
        c->state=FK_ACTIVE;
        ++t->commit_count;
        t->first_new_job_seq=Z_ACQ(c->ipu.submits)+1;
    } else {
        c->state=FK_BASE;
        t->proof_flags|=FK_BASE_RESTORED;
        ++t->rollback_count;
    }
    atomic_store(&zsp_log.active,x->slot);
    atomic_fetch_add(&zsp_log.publishes,1);
}
#ifdef Z5_M5A
#include "m5a/cycle.h"
_Static_assert(sizeof(ZResident)==15064 && offsetof(ZResident,m)==0x2840,"M5 resident");
#define Z_READY (*(volatile uint8_t *)0xa02fbaf64ull)
#define Z_RESET (*(volatile uint32_t *)0x15d80084ull)
#define Z_DSB() __asm__ volatile("dsb sy" ::: "memory")
static uint8_t *images[2];
static unsigned active_bank;
static uint64_t retired[2];
const uint8_t *zsp_icon(unsigned index,unsigned *length) {
    uintptr_t base=atomic_load(&current_png);
    if (!base) return NULL; /* legacy pinned wolf */
    *length=zsp_icon_size(index);
    if (base==1) return NULL; /* stock */
    for (unsigned i=0;i<index;i++) base+=zsp_icon_size(i);
    return (const uint8_t *)base;
}
/* GUI thread only. Returning to preview need not dispatch op=5 when
 * Pool A was never allocated. Recheck the native postcondition on entry.
 * With an allocated list the normal zero-budget preflight may acknowledge
 * an empty hit set only. Never force a clear or acknowledge a live hit. */
void zsp_menu_reopen(void) {
    if (!z5_full_diag[ICON_OK] || !running() || atomic_load(&zsp_log.revoked)) return;
    if (!z5_icon_after_clear(&icons))
        (void)z5_icon_before_query(&icons,Z5_POOL_A,UINT32_MAX,UINT32_MAX);
}
static void project_icons(ZTransfer *x) {
    uintptr_t next=(x->flags&ZSP_HAS_ICONS) ? (uintptr_t)images[x->bank] : 1;
    uintptr_t old=atomic_exchange(&current_png,next);
    if (old!=next) {
        uint64_t epoch=z5_icon_publish(&icons.engine,next>1);
        if (!epoch) epoch=z5_icon_begin_unload(&icons.engine);
        if (old>1) retired[active_bank]=epoch;
        if (next>1) active_bank=x->bank;
    }
}
static unsigned microseconds(void *ctx) {
    (void)ctx;
    uint64_t hz;
    __asm__ volatile("mrs %0,cntfrq_el0":"=r"(hz));
    return hz ? (unsigned)(stamp()*1000000/hz) : 0;
}
/* The native COPY has a single built-in digest pair. Use the exact same
 * NC writer, visibility and readback functions, with independently pinned
 * expected images. The Top-32 slices can only come from the installed base. */
static int copy_pair(ZTransfer *x) {
    Control *c=&x->r->c;
    M5State *m=&x->r->m;
    typedef struct { uint16_t off,n; const uint8_t *data; } Part;
    const Part *parts=(const Part *)ZFN_m5_parts;
    uint8_t *ba=(uint8_t *)M5_BA;
    const uint8_t *rom=(const uint8_t *)M5_ROM;
    const uint8_t *rank=(x->flags&ZSP_HAS_RANK) ? c->staging_raw+M5_BODY_SPACE+4 : NULL;
    typedef void (*WriteNC)(volatile uint8_t *,const uint8_t *,unsigned);
    typedef void (*SyncNC)(uintptr_t,unsigned);
    typedef int (*VerifyNC)(const volatile uint8_t *,const uint8_t *,unsigned,
                            const uint8_t *,const uint8_t *,uint32_t *);
    if (!(Z_RESET&1) || Z_READY || !Z_CALL(headers_ok,int (*)(void))() ||
        !Z_CALL(m4_readable,int (*)(Control *))(c) || !Z_CALL(m5_layout,int (*)(void))() ||
        !admissible(c) || m->diag.owner!=1 || !ticket()) return 0;
    c->telemetry.gate_state=FK_WRITING;
    atomic_fetch_add(W(0x7c0),1);
    unsigned start=microseconds(NULL);
    Z_DSB();
    Z_CALL(m5_write,WriteNC)(ba,rom,0x80000);
    if (rank) {
        Z_CALL(m5_write,WriteNC)(ba+0x3e3ac,rank,ZSP_RANK);
        for (unsigned i=0;i<14;i++) Z_CALL(m5_write,WriteNC)(ba+parts[i].off,parts[i].data,parts[i].n);
    }
    Z_CALL(m5_sync,SyncNC)(M5_BA,0x80000);
    Z_CALL(m5_write,WriteNC)((uint8_t *)M5_MODEL,c->staging_raw,FK_PAYLOAD);
    Z_CALL(m5_sync,SyncNC)(M5_MODEL,FK_PAYLOAD);
    c->telemetry.last_copy_us=microseconds(NULL)-start;
    c->telemetry.bytes_written=FK_PAYLOAD;
    m->diag.writes=0x80000u+FK_PAYLOAD+(rank ? 48269u : 0u);
    if (!Z_CALL(headers_ok,int (*)(void))() ||
        !Z_CALL(m5_verify,VerifyNC)(Z_LIVE,c->staging_raw,FK_PAYLOAD,NULL,x->binding->model,&m->diag.model_crc) ||
        m->diag.model_crc!=x->binding->crc ||
        !Z_CALL(m5_verify,VerifyNC)(ba,rom,0x80000,rank,x->binding->image,&m->diag.image_crc)) return 0;
    Z_DSB();
    if (!(Z_RESET&1) || !admissible(c) ||
        !Z_CALL(quiet,int (*)(Control *,unsigned))(c,Z_ACQ(c->ipu.seq))) return 0;
    memset(m->bh,0,sizeof m->bh);
    return 1;
}
static int device_step(void *ctx,unsigned phase,unsigned mode,uint64_t epoch,int *progress) {
    ZTransfer *x=ctx;
    if (mode!=M5_STOCK) {
        if (!ticket()) return 0;
        if (phase==M5_COPY) return copy_pair(x);
    }
    typedef int (*Step)(void *,unsigned,unsigned,uint64_t,int *);
    if (!Z_CALL(m5_step,Step)(x->r,phase,mode,epoch,progress)) return 0;
    if (phase==M5_PUBLISH && mode!=M5_STOCK) identity(x);
    return mode==M5_STOCK || ticket();
}
static enum zsp_result device(ZTransfer *x) {
    Control *c=&x->r->c;
    M5State *m=&x->r->m;
    /* Mode 3 uses the checked 754 path and leaves the BH observer off.
     * The release CAS sets FURRY only for an approved BH-02d policy. */
    unsigned mode=!x->slot ? M5_STOCK : x->bh ? M5_ON : 3u;
    const M5Ops ops={device_step,microseconds};
    m->reason=mode;
    uint64_t start=stamp();
    int progress;
    int rc=m5_cycle(m,&ops,x,mode,&progress);
    if (rc==M5_OCCUPIED) return Z_BUSY;
    if (rc==M5_BUSY && admissible(c) && !(Z_RESET&1) && Z_CALL(m5_layout,int (*)(void))()) {
        if (progress&M5_DID_CLOSE) {
            Z_CALL(reopen,void (*)(Control *,uint64_t))(c,start);
            Z_READY=1;
            Z_DSB();
        }
        return Z_BUSY;
    }
    if (rc==M5_DONE && !Z_ACQ(m->diag.conflict) && admissible(c) && !(Z_ACQ(m->epoch)&M5_CLOSED)) {
        if (m->intent==M5_STOCK) { x->slot=0; x->flags=0; }
        /* Frozen mode 3 is counted as a restore by M5Diag. Track the
         * successful non-BH subset separately, never edit frozen counters. */
        if (x->slot && mode==3u) atomic_fetch_add(&zsp_log.basic,1);
        project_icons(x);
        commit(x);
        Z_CALL(reopen,void (*)(Control *,uint64_t))(c,start);
        Z_READY=1;
        Z_DSB();
        if (Z_READY && !(Z_ACQ(m->epoch)&M5_CLOSED))
            return mode==m->intent ? Z_OK : Z_RESTORED;
    }
    Z_CALL(isolate_unhealthy,void (*)(Control *,int))(c,FK_READBACK_FAILED);
    return Z_ISOLATED;
}
#else
static enum zsp_result device(ZTransfer *x) {
    Control *c=&x->r->c;
    uint64_t start;
    typedef int (*Drain)(Control *,const struct fk_rom *,uint64_t *);
    typedef int (*Transfer)(Control *,const uint8_t *,uint32_t);
    typedef int (*Idle)(Control *,unsigned,unsigned *);
    typedef int (*Media)(Control *,const struct fk_rom *);
    typedef void (*Rollback)(Control *,const struct fk_rom *,int,int,uint64_t);
    int error=Z_CALL(drain,Drain)(c,Z_API,&start);
    if (error) return error==FK_BUSY_IPU ? Z_BUSY:Z_CANCELED;
    unsigned seq=Z_ACQ(c->ipu.seq), free_nodes;
    if (!ticket() || !Z_CALL(media_present,Media)(c,Z_API) ||
        Z_CALL(quiet_check,Idle)(c,seq,&free_nodes)) {
        Z_CALL(reopen,void (*)(Control *,uint64_t))(c,start);
        return Z_BUSY;
    }
    c->telemetry.gate_state=x->slot ? FK_WRITING : FK_RESTORING;
    if (!Z_CALL(transfer,Transfer)(c,x->slot ? c->staging_raw : Z_ROM,
                                  x->slot ? x->binding->crc : c->telemetry.rom_crc32) ||
        Z_CALL(quiet_check,Idle)(c,seq,&free_nodes) || !ticket() || !Z_CALL(media_present,Media)(c,Z_API)) {
        Z_CALL(rollback,Rollback)(c,Z_API,FK_CHANGED,1,start);
        return c->state==FK_FAULT_ISOLATED ? Z_ISOLATED:Z_RESTORED;
    }
    if (x->slot) identity(x);
    commit(x);
    Z_CALL(reopen,void (*)(Control *,uint64_t))(c,start);
    return Z_OK;
}
#endif
