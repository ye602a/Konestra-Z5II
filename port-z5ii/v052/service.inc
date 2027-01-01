// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "device.inc"
#include "v050/pool0_arbiter.h"
#ifdef Z5_V060
#include "../v060/z5ii_npu10_slot.h"
#include "../v060/z5ii_npu10_cfg.h"
static Npu10Cfg npu10_cfg;
static uint32_t npu10_active_mask;
#endif

struct E7Prepared {
    unsigned slot, options, token;
    int progress;
    bool rebind;
    uint64_t epoch, previous, started;
    AfSubject subject;
    struct zsp_work work;
};
static struct E7Prepared af_tx;
static struct zsp_info af_loaded;
static uint64_t af_loaded_rank;
static uint64_t af_lease;
static E7Stamp af_stamp;
static bool af_refresh_pending;
static bool af_reserved;
#ifdef Z5_V060
_Static_assert(P0_MODEL<=AF_DRAM_BYTES,"model exceeds DRAM lease");
static _Atomic unsigned af_stage_owner;
static E7Stamp af_lv_stamp;
static unsigned af_lv_attempts;
static void af_refresh_icons(void) {
    af_icon_update();
    if (!ticket()) return;
    /* Invalidate only affordable matching keys. Never destroy a live pool. */
    v60_gui_lock();
    if (ticket()) {
        (void)z5_icon_before_query(&af_icons,Z5_POOL_A,0,0);
        (void)z5_icon_before_query(&af_icons,Z5_POOL_B,0,0);
        af_lv_stamp=af_stamp;
        af_lv_attempts=e7_same_stamp(af_lv_stamp,af_stamp) ? 48u:0u; /* At most 12 seconds of visible LiveView. */
    }
    v60_gui_unlock();
}
#else
#define af_refresh_icons af_icon_update
#endif
static uint64_t af_clock(void) {
    uint64_t hz;
    __asm__ volatile("mrs %0,cntfrq_el0":"=r"(hz));
    uint64_t t=ticks();
    return hz ? t/hz*1000000+t%hz*1000000/hz:UINT64_MAX;
}
static bool af_live(void *ctx,unsigned gen) {
    (void)ctx;
    return ticket() && accepted==gen;
}
static unsigned af_remaining(void *ctx) { (void)ctx; return z5_pool_remaining(); }
static void *af_alloc(void *ctx,unsigned n) {
    (void)ctx;
    if (z5_pool_remaining()<=P0_FLOOR+n+P0_RESERVE) return NULL;
    return FN(Z5_POOL_ALLOC,void *(*)(unsigned,unsigned))(n,0);
}
static void af_free(void *ctx,void *ptr) { (void)ctx; FN(Z5_FREE,void (*)(void *))(ptr); }
// Wave 1 has no Z7 owner. Refuse a scope claim until a real detach/drain
// callback is available. Never free another consumer's allocation.
static bool af_scope(void *ctx) { (void)ctx; return false; }
static const Pool0Ops af_ops={NULL,af_scope,af_scope,af_live,af_remaining,af_alloc,af_free};

static unsigned af_sidecar(unsigned slot,struct zsp_work *work,uint64_t *rank) {
    uint8_t *table=work->data.stage+ZSP_STAGE+4;
    char path[]="FENESTRA/SUBJECT/S01.RNK";
    path[19]=(char)('0'+slot);
    struct file f;
    struct zsp_reader reader;
    unsigned rc=open_subject(&f,path,&reader);
    if (rc==Z_ABSENT) {
        if (work->candidate.item.flags&ZSP_HAS_RANK) *rank=1u+(uint64_t)zsp_crc(table,ZSP_RANK);
        return Z_OK;
    }
    if (rc) return rc;
    bool ok=reader.size==ZSP_RANK && !(work->candidate.item.flags&ZSP_HAS_RANK) &&
            exact(&f,table,ZSP_RANK);
    if (!finish_file(&f) || !ok || !v052_rank_valid(table,(const uint8_t *)0x41f7e3ac)) return Z_RANK;
    memcpy(path+21,"CRC",3);
    uint32_t crc[2];
    if (open_subject(&f,path,&reader)) return Z_RANK;
    ok=reader.size==sizeof crc && exact(&f,(uint8_t *)crc,sizeof crc);
    if (!finish_file(&f) || !ok || crc[0]!=work->candidate.body_crc ||
        crc[1]!=zsp_crc(table,ZSP_RANK)) return Z_CRC;
    *rank=1u+(uint64_t)crc[1];
    return Z_OK;
}
static int32_t af_reserve(void *ctx,E7Plan *p) {
    (void)ctx;
    if (af_reserved || !af_owner || af_lease==UINT64_MAX) return E7_BUSY;
    af_reserved=true;
    p->resources=1;
    p->stamp.lease=++af_lease;
    return E7_OK;
}
static void af_unreserve(void *ctx,uint64_t resources) {
    (void)ctx;
    if (resources==1) af_reserved=false;
}
static void af_release(void *ctx,E7Prepared *t) {
    (void)ctx;
    if (t->work.data.stage) {
        af_owner->fk.staging_raw=NULL;
#ifdef Z5_V060
        if ((uintptr_t)t->work.data.stage==AF_DRAM_BASE) {
            memset(t->work.data.stage,0,AF_DRAM_BYTES);
            batt_hud_dcache_cvac(t->work.data.stage,AF_DRAM_BYTES);
            atomic_store(&af_stage_owner,0);
        } else
#endif
        if (!pool0_end(&pool0,&af_ops,t->work.data.stage)) zsp_log.revoked=1;
        t->work.data.stage=NULL;
    }
    af_parked=0;
}
#ifdef Z5_V060
/* Retain the catalogue's first-slot-wins duplicate policy, using the same
 * validated buffer for each predecessor. No second 1.5 MiB allocation. */
static unsigned cold_candidate(struct zsp_work *w,unsigned slot) {
    for (unsigned j=1;j<=slot;j++) {
        if (cold_expired() || !ticket()) return Z_BUSY;
        unsigned code=load_slot(w,j);
        if (!code) {
            for (unsigned k=1;k<j;k++)
                if (!zsp_items.status[k] && zsp_equal(w->candidate.item.key,zsp_items.slot[k].key,32))
                    code=Z_DUP;
            if (!code) zsp_items.slot[j]=w->candidate.item;
        }
        zsp_log.status[j]=zsp_items.status[j]=(uint8_t)code;
    }
    return zsp_items.status[slot];
}
#endif
static int32_t af_prepare(void *ctx,const E7Plan *plan,E7Prepared **out) {
    E7Prepared *t=ctx;
    *out=t;
    if (plan->target==E7_FACTORY) return E7_OK;
    if (t->rebind) {
        // A policy change keeps the already committed image. No SD handle
        // and no second 1.5 MiB copy while live view owns the remaining RAM.
        if (!ticket() || !t->slot || t->slot!=zsp_log.active || af_stamp.media!=accepted ||
            !m5_open(M5_LOAD(af_owner->m.epoch)) || af_owner->m.diag.hs!=M5_RX5)
            return E7_STALE;
        t->work.candidate=af_loaded;
        return af_subject(&t->subject,&af_loaded,plan->stamp.activation,
                          af_loaded_rank,t->options) ? E7_OK:E7_REJECT;
    }
#ifndef Z5_V060
    af_parked=1;
    for (unsigned i=0;i<64 && (af_preview_refs || ux.dirty[0] || ux.dirty[1]);i++)
        if (!ticket() || fx_port_task_delay_ticks(1)!=FX_OK) break;
    if (atomic_load(&af_preview_refs) || ux.dirty[0] || ux.dirty[1]) {
        af_parked=0;
        return E7_BUSY;
    }
#else
    /* The R3 composer owns only its two independent color banks. A
     * running LUT never blocks an AF swap or borrows the model lease. */
    unsigned before=z5_pool_remaining();
    enum AfStageResult location=af_stage_claim(&af_stage_owner,v060_translate);
    if (location==AF_STAGE_BUSY) { af_parked=0; return E7_BUSY; }
    if (location==AF_STAGE_POOL && !cold_until && !pool0_live_model_ok(z5_pool_remaining(),now_ms()<shell_settle_until)) {
        t->token=Z_DEFERRED;
        af_parked=0;
        return E7_BUSY;
    }
#endif
#ifdef Z5_V060
    bool low=false;
    void *stage=location==AF_STAGE_DRAM ? (void *)AF_DRAM_BASE:
                pool0_try_begin(&pool0,&af_ops,accepted,&low);
    if (location==AF_STAGE_DRAM) z5_add(&zsp_log.low_count,1);
#else
    void *stage=pool0_begin(&pool0,&af_ops,accepted);
#endif
    if (!stage) {
        af_parked=0;
#ifdef Z5_V060
        if (low && ticket()) t->token=cold_until ? Z_BOOT_LOW_MEM:Z_DEFERRED;
#endif
        return E7_BUSY;
    }
    t->work.data.stage=stage;
    t->work.data.full=true;
    unsigned tail=z5_pool_remaining();
    zsp_log.low=tail;
#ifdef Z5_V060
    /* V060 does not use the legacy review counter. Record the signed
     * change at acquisition (the platform may allocate concurrently). */
    zsp_log.reviewed=before-tail;
#endif
    if (tail<=P0_FLOOR || ((uintptr_t)stage&7) || !m3_lock(true)) {
#ifdef Z5_V060
        if (tail<=P0_FLOOR) t->token=cold_until ? Z_BOOT_LOW_MEM:Z_DEFERRED;
#endif
        af_release(ctx,t);
        return E7_BUSY;
    }
    unsigned rc=
#ifdef Z5_V060
        cold_until && !zsp_log.ready ? cold_candidate(&t->work,t->slot):
#endif
        load_slot(&t->work,t->slot);
    struct zsp_info *m=&t->work.candidate;
    if (!rc && !zsp_equal(m->item.key,zsp_items.slot[t->slot].key,32)) rc=Z_STALE;
    uint64_t rank=0;
    if (!rc) rc=af_sidecar(t->slot,&t->work,&rank);
    m3_unlock(true);
    if (!rc && !af_subject(&t->subject,m,plan->stamp.activation,rank,t->options)) rc=Z_POLICY;
    if (!rc && !ticket()) rc=Z_CANCELED;
    if (rc) { t->token=rc; af_release(ctx,t); return E7_REJECT; }
    af_ranked=rank!=0;
#ifdef Z5_V060
    af_stage_len=m->payload_bytes ? m->payload_bytes:ZSP_MODEL;
    af_owner->fk.staging_raw=stage;
    af_owner->fk.candidate_crc=m->body_crc;
    slim.offset=af_stage_len;
#else
    af_owner->fk.staging_raw=stage;
    af_owner->fk.candidate_crc=m->body_crc;
    slim.offset=ZSP_MODEL;
#endif
    memcpy(slim.model_sha,t->work.data.digest,32);
    return E7_OK;
}
static bool af_phase(E7Prepared *t,unsigned phase,unsigned mode,uint64_t deadline) {
    M5State *m=&af_owner->m;
    M5_STORE(m->diag.phase,phase);
    uint64_t start=af_clock();
    bool ok=start<deadline && m5_valid(m,t->epoch) &&
        m5_step(af_owner,phase,mode,t->epoch,&t->progress);
    uint64_t end=af_clock();
    if (phase>=M5_CLOSE && phase<=M5_WAIT) m->diag.elapsed[phase-1]=(unsigned)(end-start);
    if (!ok || end>=deadline || !m5_valid(m,t->epoch) ||
        (mode==M5_ON && (M5_LOAD(m->stop_timeout) || !af_media(af_owner)))) {
        m->diag.last_fault=phase;
        return false;
    }
    return true;
}
static int32_t af_close(void *ctx,E7Prepared *t,uint64_t deadline,uint64_t *health) {
    (void)ctx;
    M5State *m=&af_owner->m;
    struct fk_control *c=&af_owner->fk;
    unsigned idle=0;
    if (!fk_boot_ready() || !m5_layout() || !headers_ok() || M5_READY!=1 ||
        (M5_RESET&1) || LOAD(c->ipu.gap) || af_clock()>=deadline ||
        !z5_compare32((_Atomic unsigned *)&m->diag.owner,&idle,1)) return E7_BUSY;
    // The observer is installed after native boot DMA. Reservations
    // and pending jobs are still drained before touching either buffer.
    c->baseline_dma=LOAD(c->ipu.dma);
    c->baseline_reset=LOAD(c->ipu.resets);
    t->started=af_clock();
    t->previous=M5_LOAD(m->epoch);
    if (!(t->previous&M5_CLOSED) && !m->diag.conflict &&
        af_close_word(&c->ipu.gate_word)) {
        z5_add((_Atomic unsigned *)&c->telemetry.snapshot_seq,1);
        M5_READY=0;
        M5_DSB();
        t->epoch=m5_revoke(m);
        *health=t->epoch;
        t->progress=M5_DID_CLOSE;
        if (!t->rebind) m->diag.hs=M5_DISARMED;
        m->diag.hs_epoch=t->epoch;
        return E7_OK;
    }
    M5_STORE(m->diag.owner,0);
    return E7_BUSY;
}
static int32_t af_drain(void *ctx,E7Prepared *t,uint64_t deadline,E7Drain *out) {
    (void)ctx;
    struct fk_ipu *p=&af_owner->fk.ipu;
    if (!af_phase(t,M5_DRAIN,M5_STOCK,deadline)) return E7_BUSY;
    *out=(E7Drain){t->epoch,LOAD(p->submits),LOAD(p->completes),LOAD(p->pending),
        LOAD(p->gate_word)&~CLOSED,LOAD(p->service),0,(unsigned)(M5_LOAD(af_owner->m.epoch)&65535),
        LOAD(p->gap)};
    return E7_OK;
}
static int32_t af_compare(void *ctx,E7Prepared *t,uint64_t deadline,uint32_t *result) {
    (void)ctx;
    if (af_clock()>=deadline || !af_media(af_owner) || !m5_valid(&af_owner->m,t->epoch))
        return E7_STALE;
    // Only an explicit policy change can reuse the existing verified model.
    // Compare both role buffers under the drained gate. A mismatch must
    // restore ROM, never attempt apply() with a missing staging allocation.
    if (t->rebind) {
        M5State *m=&af_owner->m;
#ifdef Z5_V060
        uint32_t live_n=af_loaded.payload_bytes ? af_loaded.payload_bytes:FK_PAYLOAD;
        if (!(t->previous&M5_FURRY) || m->diag.hs!=M5_RX5 || !m->profile ||
            af_loaded.body_crc!=m->diag.model_crc || !headers_match(live_n) ||
            zsp_crc(NC_BODY,live_n)!=af_loaded.body_crc ||
            zsp_crc((const uint8_t *)M5_BA,0x80000)!=m->diag.image_crc ||
            !m5_valid(m,t->epoch) || af_clock()>=deadline) return E7_UNCERTAIN;
#else
        if (!(t->previous&M5_FURRY) || m->diag.hs!=M5_RX5 || !m->profile ||
            af_loaded.body_crc!=m->diag.model_crc || !headers_ok() ||
            zsp_crc(NC_BODY,FK_PAYLOAD)!=af_loaded.body_crc ||
            zsp_crc((const uint8_t *)M5_BA,0x80000)!=m->diag.image_crc ||
            !m5_valid(m,t->epoch) || af_clock()>=deadline) return E7_UNCERTAIN;
#endif
    }
    *result=t->rebind ? E7_MATCH:E7_DIFFERENT;
    return E7_OK;
}
#ifdef Z5_V060
static bool npu10_restore_generic(void);
#endif
static int32_t af_transfer(E7Prepared *t,unsigned mode,uint64_t deadline) {
    M5State *m=&af_owner->m;
    m->intent=mode;
    m->diag.hs=M5_DISARMED;
    m->diag.hs_epoch=t->epoch;
    for (unsigned phase=M5_STOP;phase<=M5_WAIT;phase++) {
#ifdef Z5_V060
        /* The reset window belongs to this transaction. Restore generic
         * slots before the 754 copy and before releasing reset. */
        if (phase==M5_COPY && mode==M5_STOCK && !npu10_restore_generic())
            return E7_UNCERTAIN;
#endif
        if (!af_phase(t,phase,mode,deadline)) return E7_UNCERTAIN;
    }
    return E7_OK;
}
#ifdef Z5_V060
/* R296 BA2 / PR #40-equivalent rollback guard for all 10 stock PCNNP slots.
 * Keeps Slot 9 (754) on full 5-layer FurryKON; enables +0U pure-SD hot-swap on
 * Slots 0..8 (e.g. Slot 8 / 744 Birds) with single-writer dirty_slot_mask and
 * verified ROM rollback before re-arming M5_READY=1. */
static bool npu10_rom_rollback_slot(unsigned slot) {
    const Npu10SlotDesc *d = npu10_get_slot(slot);
    if (!d || M5_READY || !(M5_RESET & 1u)) return false;
    /* An old successful activation cannot vouch for a partial rewrite. */
    npu10_active_mask &= ~(1u << slot);
    if (slot == 9u) {
        if (!af_owner || !m5_copy(af_owner, M5_STOCK)) return false;
        atomic_store(&npu10_dirty_mask, atomic_load(&npu10_dirty_mask) & ~(1u << 9u));
        npu10_active_mask &= ~(1u << 9u);
        return true;
    }
    const uint8_t *rom = (const uint8_t *)(uintptr_t)d->rom_va;
    uint8_t *dst = (uint8_t *)(uintptr_t)npu10_slot_dram_va(d);
    uint32_t pad = d->total_len - ((uint32_t)d->hdr_size + d->payload_len);
    static const uint8_t zeros[16] = {0};
    m5_write(dst, rom, d->hdr_size);
    m5_write(dst + d->hdr_size, rom + d->hdr_size, d->payload_len);
    if (pad) m5_write(dst + d->hdr_size + d->payload_len, zeros, pad);
    m5_sync((uintptr_t)dst, d->total_len);
    if (!af_readback(dst, rom, d->hdr_size) ||
        unlocks_crc32(dst + d->hdr_size, d->payload_len) != d->stock_payload_crc32)
        return false;
    M5_DSB();
    atomic_store(&npu10_dirty_mask, atomic_load(&npu10_dirty_mask) & ~(1u << slot));
    npu10_active_mask &= ~(1u << slot);
    return true;
}
static bool npu10_restore_generic(void) {
    bool ok = true;
    for (unsigned s = 0u; s < 9u; s++) {
        if (npu10_dirty_mask & (1u << s)) {
            if (!npu10_rom_rollback_slot(s)) ok = false;
        }
    }
    return ok;
}
static bool npu10_apply_slot(unsigned slot, const uint8_t *buf, size_t len,
                             const Npu10ValidationReport *validated) {
    if (slot >= 9u || !buf || !validated || M5_READY || !(M5_RESET & 1u)) return false;
    const Npu10SlotDesc *d = npu10_get_slot(slot);
    Npu10ValidationReport rep = *validated;
    if (!d || rep.z5ii_slot != slot || rep.payload_off + rep.payload_len > len) return false;
    Npu10StagePlan plan;
    if (npu10_plan_stage(slot, rep.payload_len, false, &plan) != NPU10_OK) return false;
    uint8_t hdr[NPU10_MAX_HDR_BYTES];
    const uint8_t *rom_hdr = (const uint8_t *)(uintptr_t)d->rom_va;
    if (npu10_build_pcnnp_hdr(d, rom_hdr, d->hdr_size, rep.payload_len, hdr, sizeof hdr) != NPU10_OK)
        return false;
    uint8_t *dst = (uint8_t *)(uintptr_t)npu10_slot_dram_va(d);
    uint32_t pad = rep.total_len - ((uint32_t)d->hdr_size + rep.payload_len);
    static const uint8_t zeros[16] = {0};
    /* Fail-closed: mark dirty BEFORE mutating DRAM so BA2/PR#40 guard blocks re-arm on fault. */
    npu10_active_mask &= ~(1u << slot);
    atomic_store(&npu10_dirty_mask, atomic_load(&npu10_dirty_mask) | (1u << slot));
    m5_write(dst, hdr, d->hdr_size);
    m5_write(dst + d->hdr_size, buf + rep.payload_off, rep.payload_len);
    if (pad) m5_write(dst + d->hdr_size + rep.payload_len, zeros, pad);
    m5_sync((uintptr_t)dst, rep.total_len);
    bool ok = af_readback(dst, hdr, d->hdr_size) &&
              unlocks_crc32(dst + d->hdr_size, rep.payload_len) == rep.payload_crc32;
    M5_DSB();
    if (!ok) { (void)npu10_rom_rollback_slot(slot); return false; }
    npu10_active_mask |= (1u << slot);
    return true;
}
static void npu10_cfg_path(char out[28], Npu10CfgFile which) {
    const char *base = which == NPU10_FILE_COPY0 ? "A:\\FURRYKON\\NPU0.CFG"
                     : which == NPU10_FILE_COPY1 ? "A:\\FURRYKON\\NPU1.CFG"
                                                 : "A:\\FURRYKON\\NPUCFG.NEW";
    unsigned i = 0u;
    while (base[i] && i < 27u) { out[i] = base[i]; i++; }
    out[i] = '\0';
    out[0] = z5_drive;
}
static int npu10_io_read(void *ctx, Npu10CfgFile which, uint8_t *buf, size_t cap, size_t *out_len) {
    (void)ctx;
    *out_len = 0u;
    if (!ticket()) return -1;
    char p[28];
    npu10_cfg_path(p, which);
    uint32_t got = 0u;
    int rc = load(NULL, guard, p, buf, (uint32_t)cap, &got);
    if (rc == 1) return 1;
    if (rc == 0) *out_len = got;
    return rc == 0 ? 0 : -1;
}
static int npu10_io_write(void *ctx, Npu10CfgFile which, const uint8_t *buf, size_t len) {
    (void)ctx;
    if (!ticket()) return -1;
    char p[28];
    npu10_cfg_path(p, which);
    M3Media m = m3_media();
    if (!m3_mutable(&m) || m3_power_file_refused(&m3_power)) return -1;
    int fd = FN(Z5_OPEN, Open)(p, 0x301u, 0);
    if (fd < 0) return -1;
    unsigned n = 0u;
    bool ok = ticket() && !private_write(&m, fd, buf, (uint32_t)len, &n) && n == (uint32_t)len;
    if (!owner_live()) return -1;
    return (FN(Z5_CLOSE, Close)(fd) || !ok) ? -1 : 0;
}
static int npu10_io_remove(void *ctx, Npu10CfgFile which) {
    (void)ctx;
    if (!ticket()) return -1;
    char p[28];
    npu10_cfg_path(p, which);
    return m3_remove(p) ? -1 : 0;
}
static bool af_open(Resident *r,E7Prepared *t);
static void af_isolate(void *ctx,uint64_t resources);
static void npu10_boot_check(void) {
    if (!ticket() || !af_owner || !m3_lock(true)) return;
    Npu10CfgIo nio = { NULL, npu10_io_read, npu10_io_write, npu10_io_remove };
    Npu10CfgStatus st = npu10_cfg_load(&nio, &npu10_cfg);
    if ((st != NPU10_CFG_OK && st != NPU10_CFG_RECOVERED_NEW && st != NPU10_CFG_DROPPED_BAD_NEW) ||
        !npu10_cfg.master_enable) {
        m3_unlock(true);
        return;
    }
    Z5iiCardId card;
    v060_read_card_id(&card);
    if (!card.cid_valid) { m3_unlock(true); return; }
    for (unsigned s = 0u; s < 9u; s++) {
        const Npu10SlotCfg *sc = &npu10_cfg.slots[s];
        if (!sc->enabled || !sc->filename[0]) continue;
        char path[32] = "A:\\FURRYKON\\";
        path[0] = z5_drive;
        unsigned k = 0u;
        while (sc->filename[k] && k < NPU10_CFG_NAME_MAX - 1u) { path[12u + k] = sc->filename[k]; k++; }
        path[12u + k] = '\0';
        enum AfStageResult loc = af_stage_claim(&af_stage_owner, v060_translate);
        if (loc != AF_STAGE_DRAM) continue; /* +0U cave staging only (0 B Pool 0) */
        uint8_t *stage = (uint8_t *)(uintptr_t)AF_DRAM_BASE;
        uint32_t got = 0u;
        int rc = load(NULL, guard, path, stage, NPU10_STAGE_BUDGET, &got);
        /* Reject stale/invalid input before closing the live IPU gate.
         * Use the same owner, DMA baseline and epoch checks as Slot 9. */
        Npu10ValidationReport rep;
        E7Prepared *t = &af_tx;
        uint64_t health = 0;
        uint64_t deadline = af_clock()+12000000;
        if (rc == 0 && ticket() && !zsp_log.active && !(npu10_dirty_mask & (1u << s)) &&
            npu10_validate_container(stage, got, (int)s, &rep) == NPU10_OK &&
            sc->format == rep.format &&
            npu10_cfg_slot_runnable(&npu10_cfg, s, card.cid, rep.payload_crc32, rep.payload_len) &&
            ticket()) {
            *t = (E7Prepared){0};
            if (af_close(NULL,t,deadline,&health)==E7_OK) {
                M5State *m = &af_owner->m;
                m->intent = M5_STOCK;
                bool stopped = af_phase(t,M5_DRAIN,M5_STOCK,deadline) &&
                               af_phase(t,M5_STOP,M5_STOCK,deadline);
                if (stopped && ticket() && !M5_LOAD(m->stop_timeout))
                    (void)npu10_apply_slot(s, stage, got, &rep);
                bool reopened = stopped && (ticket() || npu10_restore_generic()) &&
                    !(npu10_dirty_mask & ~npu10_active_mask) &&
                    af_phase(t,M5_COLD,M5_STOCK,deadline) &&
                    af_phase(t,M5_WAIT,M5_STOCK,deadline) &&
                    m5_commit(m,health,0u) && af_open(af_owner,t);
                if (!reopened) {
                    af_isolate(NULL,1);
                    M5_STORE(m->diag.owner,0u);
                }
            }
        }
        memset(stage, 0, NPU10_STAGE_BUDGET);
        batt_hud_dcache_cvac(stage, NPU10_STAGE_BUDGET);
        atomic_store(&af_stage_owner, 0u);
    }
    m3_unlock(true);
}
#endif
static int32_t af_apply(void *ctx,E7Prepared *t,uint64_t deadline) {
    (void)ctx;
#ifdef Z5_V060
    npu10_active_mask &= ~(1u << 9u);
    atomic_store(&npu10_dirty_mask, atomic_load(&npu10_dirty_mask) | (1u << 9u));
#endif
    return af_transfer(t,M5_ON,deadline);
}
static int32_t af_restore(void *ctx,E7Prepared *t,uint64_t deadline) {
    (void)ctx;
#ifdef Z5_V060
    int32_t rc=af_transfer(t,M5_STOCK,deadline);
    if (rc==E7_OK) { atomic_store(&npu10_dirty_mask, atomic_load(&npu10_dirty_mask) & ~(1u << 9u)); npu10_active_mask &= ~(1u << 9u); }
    return rc;
#else
    return af_transfer(t,M5_STOCK,deadline);
#endif
}
static int32_t af_verify(void *ctx,E7Prepared *t,uint32_t target,uint64_t deadline) {
    (void)ctx;
    Resident *r=af_owner;
    if (M5_READY || (M5_RESET&1) || r->m.intent!=(unsigned)(target==E7_SELECTED) ||
        M5_LOAD(r->m.diag.hs)!=M5_RX5 || M5_LOAD(r->m.epoch)!=t->epoch ||
        !quiet(&r->fk,LOAD(r->fk.ipu.seq)) || af_clock()>=deadline) return E7_UNCERTAIN;
    return E7_OK;
}
static int32_t af_bind(void *ctx,E7Prepared *t,uint32_t target,uint64_t deadline) {
    (void)ctx;
    if (af_clock()>=deadline) return E7_TIMEOUT;
    bool advanced=target==E7_SELECTED && t->subject.advanced;
#ifdef Z5_V060
    if (advanced) bh02d.on_deactivate(&af_context,E7_STOP_SWITCH);
#endif
    if (advanced) {
        if (!e7_af_revision_ok(&bh02d)) return E7_REJECT;
        E7Zsp2 *z=&t->subject.source;
        E7Session s={.epoch=(unsigned)af_lease,.subject_id=z->id_key,.model=z->model,
            .enabled=bh02d.capabilities,.min_eye_px=bh02d.requested_min_eye_px,
            .header_crc=z->header_crc,.parameter_crc=z->parameter_crc,.scene=t->work.candidate.af[3],
            .style=t->work.candidate.af[4],.options=t->work.candidate.af[5]};
        for (unsigned i=0;i<6;i++) s.source[i]=(int8_t)((int)((z->parts>>(3*i))&7)-1);
        if (bh02d.on_activate(&af_context,&s)) return E7_REJECT;
    } else bh02d.on_deactivate(&af_context,E7_STOP_SWITCH);
    if (!bh_begin(&af_probe,(unsigned)af_lease,advanced)) return E7_BUSY;
    af_advanced=advanced;
    return E7_OK;
}
static bool af_open(Resident *r,E7Prepared *t) {
#ifdef Z5_V060
    /* PR #40 / BA2 reset guard: never re-arm M5_READY=1 with un-rolled-back dirty slots. */
    if (M5_LOAD(r->m.diag.conflict) || (npu10_dirty_mask & ~npu10_active_mask) != 0u) {
        M5_STORE(r->m.diag.phase,M5_FAULT);
        M5_STORE(r->m.diag.owner,0);
        return false;
    }
#endif
    uint64_t elapsed=af_clock()-t->started;
    if (elapsed>r->fk.telemetry.max_gate_us) r->fk.telemetry.max_gate_us=(uint32_t)elapsed;
    M5_STORE(r->m.diag.phase,M5_IDLE);
    M5_DSB();
    M5_READY=1;
    M5_DSB();
    z5_and((_Atomic unsigned *)&r->fk.ipu.gate_word,~CLOSED);
    M5_STORE(r->m.diag.owner,0);
    z5_add((_Atomic unsigned *)&r->fk.telemetry.snapshot_seq,1);
    return true;
}
static int32_t af_commit(void *ctx,E7Prepared *t,const E7Plan *p,uint64_t health,
                         uint32_t target,uint64_t deadline) {
    (void)ctx;
    Resident *r=af_owner;
    M5State *m=&r->m;
    if (!health || health!=t->epoch || !healthy(&r->fk) || M5_RESET&1 ||
        M5_READY || !m5_valid(m,health) || af_clock()>=deadline) return E7_UNCERTAIN;
    if (target!=E7_FACTORY && (!af_media(r) || p->stamp.media!=accepted ||
        p->stamp.lease!=af_lease)) return E7_STALE;
    if (target==E7_PREVIOUS) {
        if (t->progress&M5_DID_STOP) return E7_REJECT;
        uintptr_t old=M5_LOAD(m->epoch);
        if ((old&~UINT64_C(65535))!=health ||
            !z5_compare64((_Atomic uintptr_t *)&m->epoch,&old,
                          (old&~(M5_CLOSED|M5_FURRY))|(t->previous&M5_FURRY))) return E7_BUSY;
        return af_open(r,t) ? E7_OK:E7_UNCERTAIN;
    }
    unsigned on=target==E7_SELECTED;
    if (af_verify(ctx,t,target,deadline)) return E7_UNCERTAIN;
    M5_STORE(m->diag.phase,M5_PUBLISH);
#ifndef Z5_V060
    if (on && t->rebind)
#endif
        memset(m->bh,0,sizeof m->bh);
    if (!m5_commit(m,health,on)) return E7_UNCERTAIN;
    if (on) {
        af_loaded=t->work.candidate;
        af_loaded_rank=t->subject.models[1].asset;
#ifdef Z5_V060
        npu10_active_mask |= (1u << 9u);
#endif
    }
    m->profile=on; m->proof=7; m->live++;
    if (on) ++m->diag.commits; else ++m->diag.restores;
    af_stamp=p->stamp;
    af_refresh_pending=true;
    af_options=t->options;
    zsp_log.active=on ? t->slot:0;
    zsp_log.basic=on && !af_advanced;
    slim.generation=(unsigned)af_stamp.activation;
    z5_add(&zsp_log.publishes,1);
    return af_open(r,t) ? E7_OK:E7_UNCERTAIN;
}
static int32_t af_refresh(void *ctx,E7Stamp stamp,uint64_t deadline) {
    (void)ctx;
    if (af_clock()>=deadline || !e7_same_stamp(stamp,af_stamp)) return E7_STALE;
    af_refresh_icons();
    af_refresh_pending=false;
    return E7_OK;
}
static void af_isolate(void *ctx,uint64_t resources) {
    (void)ctx; (void)resources;
    Resident *r=af_owner;
    z5_or((_Atomic unsigned *)&r->fk.ipu.gate_word,CLOSED);
    M5_READY=0;
    (void)m5_revoke(&r->m);
#ifdef Z5_V060
    if ((M5_RESET & 1u) && M5_LOAD(r->m.diag.owner)==1 && quiet(&r->fk,LOAD(r->fk.ipu.seq))) {
        (void)npu10_restore_generic();
        if (npu10_dirty_mask & (1u << 9u)) (void)npu10_rom_rollback_slot(9u);
    }
#endif
    M5_STORE(r->m.diag.phase,M5_FAULT);
    af_advanced=0;
    bh_end(&af_probe);
    zsp_log.active=0;
    zsp_log.revoked=1;
    af_stamp=(E7Stamp){0};
#ifdef Z5_V060
    af_lv_attempts=0;
#endif
    af_icon_update();
}
static const E7SubjectPortV0 af_port={
    E7_PORT_REVISION,sizeof(E7SubjectPortV0),E7_PORT_LIVE,&af_tx,
    af_reserve,af_unreserve,af_prepare,af_release,af_close,af_drain,af_compare,af_apply,
    af_restore,af_verify,af_bind,af_commit,af_refresh,af_isolate};
static unsigned af_change(unsigned slot,unsigned options) {
    if (slot>8 || (slot && zsp_items.status[slot])) return Z_DENIED;
    if (slot && !ticket()) return Z_CANCELED;
    if (!slot && !zsp_log.active
#ifdef Z5_V060
        && !(zsp_log.revoked && npu10_dirty_mask)
#endif
    ) { af_options=options; return Z_OK; }
    bool same=slot && slot==zsp_log.active && ((options^af_options)&V52_BH);
    af_tx=(E7Prepared){.slot=slot,.options=options,.rebind=same};
    E7Plan plan={.request=af_lease+1,.stamp={af_stamp.activation+1,1,accepted,0},
        .mode=E7_PHOTO,.target=slot ? E7_SELECTED:E7_FACTORY,.reason=E7_CHANGE,
        .package=slot ? &af_tx.subject.package:NULL};
    uint64_t now=af_clock();
    int32_t rc=af_switch(&af_port,&plan,now+12000000,now+18000000);
    if (!rc) return Z_OK;
    if (af_tx.token) return af_tx.token;
    if (af_owner->m.diag.phase==M5_FAULT) return Z_ISOLATED;
    return rc==E7_BUSY ? Z_BUSY:rc==E7_STALE ? Z_CANCELED:Z_RESTORED;
}
static void withdraw(void) {
    if (!af_owner) return;
    af_icon_update();
    bool modified=zsp_log.active!=0;
#ifdef Z5_V060
    modified |= npu10_dirty_mask!=0;
#endif
    if (modified && af_change(0,af_options)) {
        if (af_owner->m.diag.phase!=M5_FAULT) af_isolate(NULL,1);
        zsp_log.result=Z_ISOLATED;
    }
    bh_end(&af_probe);
}
bool af_toggle(unsigned bit) {
    unsigned empty=0;
    return (bit==V52_BH || bit==V52_WOLF) && zsp_log.ready && !zsp_log.revoked &&
           z5_compare32(&zsp_log.request,&empty,16+bit);
}
#include "v050/persist.inc"
static void af_request(unsigned request) {
    unsigned slot=zsp_log.active,options=af_options,rc=Z_OK;
    if (request<=9) slot=request-1;
    else options^=request-16;
    if (request==16+V52_WOLF) { af_options=options; af_refresh_icons(); }
    else rc=af_change(slot,options);
    if (!rc) {
        if (m3_lock(true)) {
            if (!save_slot(slot)) rc=Z_VOLATILE;
            m3_unlock(true);
        } else rc=Z_VOLATILE;
    }
#ifdef Z5_V060
    else if (rc==Z_DEFERRED) {
        /* Preserve the selected slot and policy under Pool 0 pressure so
         * the next cold boot applies it cleanly before LiveView/U47 allocates. */
        if (m3_lock(true)) {
            if (!save_selection(slot,options)) rc=Z_IO;
            m3_unlock(true);
        } else rc=Z_BUSY;
    }
#endif
    zsp_log.result=rc;
    zsp_log.request=0;
}
static void initial_slot(void) {
    uint8_t data[V52_CONFIG];
    char path[]="A:\\FURRYKON\\AF.CFG";
    path[0]=z5_drive;
    unsigned n=0,slot,options;
    if (!m3_lock(true)) { zsp_log.result=Z_BUSY; return; }
#ifdef Z5_V060
    int rc=v060_cfg_load_zcfg(path,data,sizeof data,&n);
#else
    int rc=load(NULL,guard,path,data,sizeof data,&n);
#endif
    m3_unlock(true);
#ifdef Z5_V060
    npu10_boot_check();
#endif
    if (rc==1) return;
    if (rc || !af_decode(data,n,&slot,&options)) { zsp_log.result=Z_CONFIG; return; }
    af_options=options;
#ifdef Z5_V060
    if (slot && zsp_items.status[slot]==Z_LOW) { zsp_log.result=Z_BOOT_LOW_MEM; return; }
#endif
    zsp_log.result=af_change(slot,options);
}
