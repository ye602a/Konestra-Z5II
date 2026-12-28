#include "zsp_switcher.h"

/* Test barriers force real interleavings without replacing any atomic operation. */
#ifdef ZSP_TEST_BARRIERS
extern void zsp_barrier(unsigned);
#define POINT(i) zsp_barrier(i)
#else
#define POINT(i) ((void)0)
#endif

enum zsp_result zsp_media_guard(const struct zsp_media *m, uint64_t ticket) {
    static const unsigned drive[]={1,2};
    if (m->owner>1 || !m->generation || m->generation>UINT64_MAX/2 ||
        (m->generation*2+m->owner)!=ticket) return Z_CANCELED;
    unsigned owner=drive[m->owner];
    if (!(m->present&owner) || m->present>3 || m->mounted!=m->present ||
        (m->safe|m->observe|m->format|m->fault) || (m->intent&~owner)) return Z_CANCELED;
    return m->low?Z_LOW:Z_OK;
}
static const char cfg_path[]="FURRYKON/ACTIVE.CFG";
static enum zsp_result small(struct zsp_fs *fs, const char *path, uint8_t *p, unsigned n) {
    struct zsp_reader in;
    enum zsp_result r=fs->open(fs->ctx,path,&in);
    if (r) return r;
    if (in.size!=n || !in.read(in.ctx,p,n)) r=Z_CONFIG;
    return fs->finish(fs->ctx)?r:Z_IO;
}
enum zsp_result zsp_boot_choice(struct zsp_fs *fs, const struct zsp_catalog *catalog,
                                bool peer, struct zsp_choice *out) {
    uint8_t cfg[ZSP_CFG], req=0;
    enum zsp_result r=small(fs,cfg_path,cfg,sizeof cfg);
    if (r==Z_OK) {
        r=zsp_resolve(out,cfg,sizeof cfg,0,peer);
        if (r) return r;
        if (catalog->status[out->slot] ||
            !zsp_equal(catalog->slot[out->slot].key,out->key,32)) return Z_STALE;
        return Z_OK;
    }
    if (r!=Z_ABSENT) return r;
    r=small(fs,"FURRYKON/Z5II.REQ",&req,1);
    if (r==Z_ABSENT) return zsp_resolve(out,0,0,0,peer);
    if (r) return r;
    return zsp_resolve(out,0,0,req?req:-1,peer);
}
void zsp_init(struct zsp_engine *e) {
    atomic_init(&e->gate,0);
    atomic_init(&e->busy,false);
    e->bank=0; e->owner=0; e->attempt=0; e->slot=0; e->isolated=false;
    for (unsigned i=0;i<sizeof e->live;i++) ((uint8_t*)&e->live)[i]=0;
}
static uint64_t bump(uint64_t v) {
    uint64_t x=v|ZSP_CLOSED;
    return (v&ZSP_EPOCH)==ZSP_EPOCH ? x:x+65536;
}
void zsp_revoke(struct zsp_engine *e) {
    uint64_t v=atomic_load(&e->gate);
    POINT(1);
    while (!atomic_compare_exchange_weak(&e->gate,&v,bump(v))) { }
}
bool zsp_enter(struct zsp_engine *e, uint64_t *token) {
    uint64_t v=atomic_load(&e->gate);
    if ((v&ZSP_CLOSED) || (v&ZSP_REFS)==ZSP_REFS) return false;
    *token=v&~ZSP_REFS;
    POINT(2);
    if (!atomic_compare_exchange_strong(&e->gate,&v,v+1)) return false;
    POINT(3);
    if ((atomic_load(&e->gate)&~ZSP_REFS)==*token) return true;
    zsp_leave(e);
    return false;
}
void zsp_leave(struct zsp_engine *e) { atomic_fetch_sub(&e->gate,1); }
static uint64_t epoch(struct zsp_engine *e) { return atomic_load(&e->gate)&~ZSP_REFS; }

uint32_t zsp_required(enum zsp_phase k) {
    static const uint32_t need[Z_PHASES]={
        Z_ADMISSION|Z_READY_ZERO,
        Z_READERS|Z_QUEUES|Z_STABLE|Z_NO_GAP,
        Z_HALTED|Z_RELOAD_BLOCKED,
        Z_BOUNDS|Z_VISIBLE,
        Z_BODY_OK|Z_IMAGE_OK|Z_BINDINGS_OK,
        Z_ARGS_OK|Z_RESTARTED,
        Z_TX_RX|Z_FRESH_READY|Z_IDLE_AGAIN,
        Z_EYES_CLEAR|Z_RESULTS_CLEAR
    };
    return need[k];
}
/* The same closed gate spans the whole transaction, including any ROM retry.
   Port steps must be bounded and acknowledge device facts, not merely issue commands. */
static bool transact(struct zsp_engine *e, struct zsp_port *p, uint64_t closed,
                     const struct zsp_image *img, uint64_t owner, unsigned bank) {
    if ((closed&ZSP_EPOCH)==ZSP_EPOCH || e->attempt==UINT64_MAX) return false;
    uint64_t attempt=++e->attempt;
    for (unsigned k=0;k<Z_PHASES;k++) {
        if (epoch(e)!=closed) return false;
        if (img && p->guard(p->ctx,owner)!=Z_OK) return false;
        struct zsp_proof_record proof={0,0};
        if (!p->step(p->ctx,(enum zsp_phase)k,img,attempt,&proof)) return false;
        if (proof.attempt!=attempt || proof.bits!=zsp_required((enum zsp_phase)k)) return false;
        if (k==Z_DRAIN && (atomic_load(&e->gate)&ZSP_REFS)) return false;
    }
    if (img && p->guard(p->ctx,owner)!=Z_OK) return false;
    /* No readers. Install metadata before opening. A lost CAS leaves it private. */
    for (unsigned i=0;i<sizeof e->live;i++)
        ((uint8_t*)&e->live)[i]=img?((const uint8_t*)img->info)[i]:0;
    e->slot=img?img->slot:0;
    e->owner=img?owner:0;
    if (img) e->bank=bank;
    uint64_t published=(closed&ZSP_EPOCH)|(img?ZSP_ACTIVE:0);
    return atomic_compare_exchange_strong_explicit(&e->gate,&closed,published,
                                                     memory_order_release,memory_order_relaxed);
}
static enum zsp_result restore(struct zsp_engine *e, struct zsp_port *p) {
    /* The admission gate has already been revoked. No SD access, even on failure. */
    if (transact(e,p,epoch(e),0,0,0)) return Z_RESTORED;
    e->isolated=true;
    return Z_ISOLATED;
}
enum zsp_result zsp_service(struct zsp_engine *e, struct zsp_port *p) {
    if (atomic_exchange(&e->busy,true)) return Z_BUSY;
    enum zsp_result r=e->isolated ? Z_ISOLATED : (epoch(e)&ZSP_CLOSED)?restore(e,p):Z_NOOP;
    atomic_store(&e->busy,false);
    return r;
}
static enum zsp_result change(struct zsp_engine *e, struct zsp_job *job,
                              const struct zsp_choice *choice) {
    struct zsp_port *p=job->port;
    struct zsp_work *w=job->work;
    const unsigned slot=choice->slot;
    uint64_t initial=epoch(e);
    if (e->isolated) return Z_ISOLATED;
    if (initial&ZSP_CLOSED) return restore(e,p);
    if (slot>ZSP_LEGACY || (slot==ZSP_LEGACY && choice->request!=1 && choice->request!=3))
        return Z_CONFIG;
    enum zsp_result g=p->guard(p->ctx,job->owner);
    if ((g!=Z_OK && g!=Z_LOW) || (e->slot && e->owner!=job->owner)) {
        zsp_revoke(e);
        return restore(e,p);
    }
    if (slot==e->slot && (slot==0 || (slot!=ZSP_LEGACY &&
        zsp_equal(e->live.item.key,choice->key,32)))) return Z_NOOP;
    if (slot && g==Z_LOW) return Z_LOW;
    struct zsp_info *m=&w->candidate;
    struct zsp_image img;
    if (slot) {
        w->bank=1-e->bank;
        if (!p->spare(p->ctx,w->bank)) return Z_BUSY;
        enum zsp_result r=zsp_load(w,job->base,job->fs,slot);
        if (epoch(e)!=initial) return restore(e,p);
        if (r) return r;
        if (slot!=ZSP_LEGACY && !zsp_equal(m->item.key,choice->key,32)) return Z_STALE;
        if (p->m5!=1 && ((m->item.flags&ZSP_HAS_RANK) || m->af[1])) return Z_DENIED;
        img.info=m; img.slot=slot; img.request=choice->request;
        img.model=w->data.stage;
        img.rank=(m->item.flags&1)?w->data.rank:0;
        img.flags201=(m->item.flags&1)?w->data.top:0;
        img.icons=(m->item.flags&2)?w->data.png[w->bank]:0;
        if (!p->approve(p->ctx,&img)) return Z_DENIED;
    }
    /* Retry only reference churn. A changed epoch must never be overwritten. */
    uint64_t v=atomic_load(&e->gate);
    do {
        if ((v&~ZSP_REFS)!=initial) return restore(e,p);
        POINT(4);
    } while (!atomic_compare_exchange_weak(&e->gate,&v,bump(v)));
    uint64_t closed=bump(initial);
    if (!transact(e,p,closed,slot?&img:0,job->owner,w->bank))
        return restore(e,p);
    uint64_t now=(closed&ZSP_EPOCH)|(slot?ZSP_ACTIVE:0);
    POINT(5);
    if (epoch(e)!=now) return restore(e,p);
    /* Persistence is a separate post-publication result. A boot replay of
       legacy intent must never invent a ninth menu slot. */
    if (slot==ZSP_LEGACY || job->replay) return Z_OK;
    g=p->guard(p->ctx,job->owner);
    if (g==Z_LOW) return Z_VOLATILE;
    if (g!=Z_OK) {
        zsp_revoke(e);
        return restore(e,p);
    }
    uint8_t cfg[ZSP_CFG];
    zsp_encode(cfg,choice);
    bool saved=p->save(p->ctx,cfg_path,cfg,job->owner,now);
    if (epoch(e)!=now) return restore(e,p);
    if (!saved) return Z_VOLATILE;
    uint8_t checked[ZSP_CFG];
    if (small(job->fs,cfg_path,checked,ZSP_CFG)!=Z_OK || !zsp_equal(checked,cfg,ZSP_CFG))
        return Z_VOLATILE;
    return Z_OK;
}
enum zsp_result zsp_switch(struct zsp_engine *e, struct zsp_job *job,
                           const struct zsp_choice *choice) {
    if (atomic_exchange(&e->busy,true)) return Z_BUSY;
    enum zsp_result r=change(e,job,choice);
    job->work->bank=1-e->bank;
    if (!e->isolated && (epoch(e)&ZSP_CLOSED)) r=restore(e,job->port);
    atomic_store(&e->busy,false);
    return r;
}
