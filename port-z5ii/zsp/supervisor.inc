// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "device.inc"
ZspLog zsp_log;
struct zsp_catalog zsp_items;
static unsigned accepted;
static bool owns_choice;
static unsigned boot_retry;
static bool ticket(void) {
    return running() && !atomic_load(&format_requested) && !atomic_load(W(0x6d8)) &&
        !atomic_load(&zsp_log.revoked) && !(atomic_load(&settings)&M3_SAFE) &&
        accepted==atomic_load(W(0x6ac)) && accepted==atomic_load(W(0x6c8)) &&
        same_card(NULL) && z5_state(guard)==Z5_RUNNING && !z5_cancelled(guard);
}
bool zsp_select(unsigned slot) {
    unsigned idle=0;
    return atomic_load(&zsp_log.ready) && slot<9 && !zsp_items.status[slot] &&
        !atomic_load(&zsp_log.revoked) &&
        atomic_compare_exchange_strong(&zsp_log.request,&idle,slot+1);
}
/* Marker resolution stays outside CLOSED. Scan all aliases on both drives.
 * A directory error is not absence. Never let the peer select a model. */
static bool markers(void) {
    if (!ticket() || !usable(guard) || !allow754()) return false;
    for (unsigned i=0;i<2;i++) {
        if (!Z5_SLOT_CB[i].present) continue;
        char drive=(char)('A'+i);
        if (drive!=z5_drive) {
            char path[]="A:\\FURRYKON\\ACTIVE.CFG";
            path[0]=drive;
            for (unsigned j=0;j<2;j++) {
                if (!ticket()) return false;
                int fd=FN(Z5_OPEN,Open)(path,0,0);
                if (fd>=0) (void)FN(Z5_CLOSE,Close)(fd);
                if ((uint32_t)fd!=Z5_NO_FILE) return false;
                memcpy(path+12,"Z5II.REQ",9);
            }
        }
        static const char names[][16]={"A:\\","A:\\FWEXT","A:\\FENESTRA","A:\\FURRYKON"};
        for (unsigned j=0;j<4;j++) {
            char dir[16];
            memcpy(dir,names[j],16);
            dir[0]=drive;
            int32_t fd=-1;
            if (!ticket()) return false;
            unsigned rc=FN(Z5_DIR_OPEN,uint32_t (*)(const char *,int32_t *))(dir,&fd);
            if (rc==Z5_NO_FILE && j) continue;
            if (rc || fd<0) return false;
            bool clear=false;
            for (unsigned n=0;n<4096 && ticket();n++) {
                memset(record,0,sizeof record);
                rc=FN(Z5_DIR_NEXT,uint32_t (*)(int32_t,void *))(fd,record);
                if (rc==0x80000030u) { clear=true; break; }
                if (rc) break;
                if (record[0x20e]&8) continue;
                z5_entry e;
                if (!m4_entry_clear(record) || !z5_card_entry(record,false,&e) ||
                    matches(&e,"SAFE.FLG") || matches(&e,"SAFE.FLAG")) break;
            }
            if (FN(Z5_DIR_CLOSE,Close)(fd) || !clear) return false;
        }
    }
    return ticket();
}
typedef struct {
    Control *c;
    int fd;
    struct zsp_work work;
} ZReader;
static bool exact(void *ctx,uint8_t *dst,unsigned n) {
    ZReader *f=ctx;
    while (n) {
        uint32_t got=0;
        if (!ticket() || !usable(guard)) return false;
        z5_sync(f->c->buffer,1);
        unsigned status=Z5_NATIVE_READ(f->fd,f->c->buffer,n,&got);
        z5_sync(f->c->buffer,0);
        if (status || !got || got>n || !ticket()) return false;
        memcpy(dst,f->c->buffer,got);
        dst+=got;
        n-=got;
    }
    return true;
}
static bool finish_file(void *ctx) {
    ZReader *f=ctx;
    uint32_t n=1;
    if (ticket()) {
        z5_sync(f->c->buffer,1);
        if (Z5_NATIVE_READ(f->fd,f->c->buffer,1,&n)) n=1;
        z5_sync(f->c->buffer,0);
    }
    return !FN(Z5_CLOSE,Close)(f->fd) && !n && ticket();
}
#ifdef Z5_M5A
#define STAGE_BYTES M5_STAGE_BYTES
#else
#define STAGE_BYTES ZSP_STAGE
#endif
static enum zsp_result open_subject(void *ctx,const char *name,struct zsp_reader *in) {
    ZReader *f=ctx;
    if (!ticket() || !usable(guard)) return Z_CANCELED;
    char path[40]="A:\\";
    path[0]=z5_drive;
    for (unsigned i=0;name[i];i++) path[3+i]=name[i]=='/' ? '\\' : name[i];
    f->fd=FN(Z5_OPEN,Open)(path,0,0);
    if (f->fd<0) return (uint32_t)f->fd==Z5_NO_FILE ? Z_ABSENT:Z_IO;
    M3Media card=m3_media();
    uint64_t n=0,pos=1;
    enum zsp_result e=Z_IO;
    if (ticket() && !private_seek(&card,f->fd,0,FX_SEEK_END,&n) &&
        ticket() && !private_seek(&card,f->fd,0,FX_SEEK_SET,&pos) && !pos) {
        struct zsp_data *d=&f->work.data;
        if (!d->stage && !d->stream && n>=64 && n<=ZSP_MAX) {
#ifdef Z5_M5A
            /* Allocate the first small icon bank before the large temporary
             * so the allocator can coalesce the entire stage on release. */
            if (!images[1]) images[1]=z5_general(ZSP_ICONS,0);
#endif
            d->stage=z5_general(STAGE_BYTES,0);
            unsigned tail=z5_pool_remaining();
            atomic_store(&zsp_log.low,tail);
            if (!d->stage || tail<z5_general_floor()) {
                if (d->stage) release(NULL,d->stage);
                d->stage=NULL;
                e=Z_LOW;
                goto close;
            }
            if (!atomic_load(W(0x7cc))) atomic_store(W(0x7d4),tail);
#ifdef Z5_M5A
            d->rank=d->stage+M5_BODY_SPACE+4;
#endif
        }
        *in=(struct zsp_reader){f,n,exact};
        return Z_OK;
    }
close:
    (void)FN(Z5_CLOSE,Close)(f->fd);
    return e;
}
static const ZBinding *binding(const struct zsp_info *item) {
    for (unsigned i=0;i<ZSP_APPROVED_COUNT;i++)
        if (zsp_equal(approved[i].key,item->item.key,32)) return &approved[i];
    return NULL;
}
static enum zsp_result subject(ZReader *f,unsigned slot) {
    struct zsp_fs fs={f,open_subject,finish_file};
    const struct zsp_base ref={Z_ROM,(const uint8_t *)0x41f7e3acull};
    enum zsp_result code=zsp_load(&f->work,&ref,&fs,slot);
    if (code) return code;
    return binding(&f->work.candidate) ? Z_OK:Z_DENIED;
}
static void catalogue(ZReader *f) {
    for (unsigned i=1;i<=8;i++) {
        enum zsp_result result=subject(f,i);
        const struct zsp_entry *item=&f->work.candidate.item;
        if (!result) for (unsigned j=1;j<i;j++)
            if (!zsp_items.status[j] && zsp_items.slot[j].id_crc==item->id_crc) result=Z_DUP;
        if (!result) zsp_items.slot[i]=*item;
        zsp_log.status[i]=result;
        zsp_items.status[i]=(uint8_t)result;
    }
}
static int config(char *path,uint8_t *cfg) {
    uint32_t n=0;
    if (!ticket()) return -1;
    path[0]=z5_drive;
    int rc=load(NULL,guard,path,cfg,ZSP_CFG,&n);
    return rc ? rc:n==ZSP_CFG ? 0:-1;
}
static bool persist(unsigned slot,unsigned expected_active) {
    struct zsp_choice choice={.slot=slot};
    uint8_t cfg[ZSP_CFG],readback[ZSP_CFG];
    memcpy(choice.key,zsp_items.slot[slot].key,32);
    zsp_encode(cfg,&choice);
    char tmp[]="A:\\FURRYKON\\ACTIVE.TMP", dst[]="A:\\FURRYKON\\ACTIVE.CFG", dir[]="A:\\FURRYKON";
    tmp[0]=dst[0]=dir[0]=z5_drive;
    if (!file_locked || !markers() || m3_power_file_refused(&m3_power)) return false;
    /* Neither read a stale intent nor truncate somebody else's file. The
     * sole write owner holds exclusion and the VFS lock across creation.
     * Occupied names are left byte-for-byte intact, even after a torn write. */
    for (unsigned i=0;;i++) {
        if (!ticket() || !usable(guard)) return false;
        int prior=FN(Z5_OPEN,Open)(tmp,0,0);
        if ((uint32_t)prior==Z5_NO_FILE) break;
        if (prior<0 || FN(Z5_CLOSE,Close)(prior) || i>=9) return false;
        tmp[sizeof tmp-2]=(char)('1'+i);
    }
    (void)FN(Z5_MKDIR,uint32_t (*)(const char *))(dir);
    if (!ticket() || m3_power_file_refused(&m3_power)) return false;
    int fd=FN(Z5_OPEN,Open)(tmp,0x101,0);
    if (fd<0) return false;
    Control *c=(Control *)atomic_load(PTR(0x750));
    memcpy(c->buffer,cfg,ZSP_CFG);
    z5_sync(c->buffer,1);
    unsigned n=0;
    typedef unsigned (*Write)(int,const void *,unsigned,unsigned *,void *);
    bool ok=ticket() && !FN(Z5_WRITE,Write)(fd,c->buffer,ZSP_CFG,&n,NULL) && n==ZSP_CFG;
    if (FN(Z5_CLOSE,Close)(fd) || !ok || config(tmp,readback) || !zsp_equal(cfg,readback,ZSP_CFG) ||
        !markers() || m3_power_file_refused(&m3_power) || atomic_load(&zsp_log.active)!=expected_active || !ticket()) return false;
    typedef unsigned (*Rename)(const char *,const char *);
    if (FN(ZSP_RENAME,Rename)(tmp,dst)) return false;
    if (config(dst,readback) || !zsp_equal(cfg,readback,ZSP_CFG)) return false;
    atomic_store(&zsp_log.saved_slot,slot);
    atomic_fetch_add(&zsp_log.saves,1);
    return true;
}
static enum zsp_result defer_subject(ZReader *f,unsigned slot) {
    /* Z_LOW while opening a manual selection is the only admission path.
     * The lower half is the native read bounce buffer. The upper half holds
     * each completed chunk, including when a native read returned short. */
    _Static_assert(sizeof f->c->buffer>=8192,"review scratch");
    if (!slot || slot>8 || f->work.data.stage || !file_locked || !markers()) return Z_CANCELED;
    if (m3_power_file_refused(&m3_power)) return Z_IO;
    unsigned active=atomic_load(&zsp_log.active);
    atomic_fetch_add(&zsp_log.low_count,1);
    f->work.data.stream=f->c->buffer+4096;
    enum zsp_result e=subject(f,slot);
    if (e) return e;
    struct zsp_info *m=&f->work.candidate;
    if (!zsp_equal(m->item.key,zsp_items.slot[slot].key,32)) return Z_STALE;
    const ZBinding *row=binding(m);
    if (!row || f->work.data.crc!=row->crc || !zsp_equal(f->work.data.digest,row->model,32))
        return Z_DENIED;
#ifndef Z5_M5A
    if ((m->item.flags&3u) || m->af[1]) return Z_DENIED;
#endif
    atomic_fetch_add(&zsp_log.reviewed,1);
    return persist(slot,active) ? Z_DEFERRED:Z_IO;
}
static enum zsp_result apply_subject(ZReader *f,unsigned slot,bool manual) {
    Control *c=f->c;
    ZTransfer x={.r=(ZResident *)c,.slot=slot};
    if (slot && slot==atomic_load(&zsp_log.active) && c->activated) return markers() ? Z_NOOP:Z_CANCELED;
    if (slot) {
        if (zsp_items.status[slot]) return (enum zsp_result)zsp_items.status[slot];
        enum zsp_result e=subject(f,slot);
        if (e==Z_LOW && manual) return defer_subject(f,slot);
        if (e) return e;
        struct zsp_info *m=&f->work.candidate;
        if (!zsp_equal(m->item.key,zsp_items.slot[slot].key,32)) return Z_STALE;
        x.binding=binding(m);
        x.flags=m->item.flags;
        x.bh=m->af[1];
#ifdef Z5_M5A
        if (x.flags&ZSP_HAS_ICONS) {
            x.bank=1-active_bank;
            if (retired[x.bank]>atomic_load(&icons.engine.seen[Z5_POOL_A]) ||
                retired[x.bank]>atomic_load(&icons.engine.seen[Z5_POOL_B])) return Z_BUSY;
            if (!images[x.bank]) images[x.bank]=z5_general(ZSP_ICONS,0);
            if (!images[x.bank]) return Z_LOW;
            memcpy(images[x.bank],f->work.data.png,ZSP_ICONS);
        }
#else
        if ((x.flags&3u) || x.bh) return Z_DENIED;
#endif
    }
    if (!markers() || c->state==FK_FAULT_ISOLATED || c->safe_latched || c->telemetry.rollback_pending)
        return Z_CANCELED;
    if (!slot && !c->activated) { atomic_store(&zsp_log.active,0); return Z_OK; }
    if (!c->activated) {
        c->baseline_dma=Z_ACQ(c->ipu.dma);
        c->baseline_reset=Z_ACQ(c->ipu.resets);
    }
    if (!admissible(c)) return Z_DENIED;
    if (__atomic_exchange_n(&c->busy,1,__ATOMIC_ACQUIRE)) return Z_BUSY;
    __atomic_add_fetch(&c->telemetry.snapshot_seq,1,__ATOMIC_ACQ_REL);
    enum zsp_result rc=Z_DENIED;
    uint8_t hash[32];
    /* verify_rom has one argument after LLVM constant-propagated ROM_BODY. */
    if (Z_CALL(verify_rom,int (*)(struct fk_telemetry *))(&c->telemetry)) goto done;
    if (c->activated) {
        zsp_sha(Z_LIVE,FK_PAYLOAD,hash);
        if (!zsp_equal(hash,c->verified_sha256,32)) goto done;
    } else if (!zsp_equal(Z_LIVE,Z_ROM,FK_PAYLOAD)) goto done;
#ifdef Z5_M5A
    zsp_sha((const uint8_t *)M5_ROM,0x80000,hash);
    if (!zsp_equal(hash,(const uint8_t *)ZFN_m5_stock_sha,32) || !Z_CALL(headers_ok,int (*)(void))()) goto done;
#else
    if (!Z_CALL(valid_header,int (*)(const uint8_t *))(Z_LIVE)) goto done;
#endif
    if (slot) {
        c->candidate_crc=c->telemetry.candidate_crc32=x.binding->crc;
        memcpy(c->candidate_sha,x.binding->model,32);
        c->telemetry.proof_flags|=FK_STAGED_VALID|FK_SKELETON_VERIFIED;
        c->staging_raw=f->work.data.stage;
    }
    no_io();
    rc=ticket() ? device(&x):Z_CANCELED;
    c->staging_raw=NULL;
done:
    __atomic_add_fetch(&c->telemetry.snapshot_seq,1,__ATOMIC_RELEASE);
    __atomic_store_n(&c->busy,0,__ATOMIC_RELEASE);
    return rc;
}
static unsigned zsp_poll(M4Inputs *input,M4Status *out,bool first) {
    typedef unsigned (*Tick)(const M4Inputs *,M4Status *);
    Tick tick=FN(0x401d0000,Tick);
    if (first && !boot_retry) accepted=input->generation;
    if (!input->stop && (!ticket() || (atomic_load(W(0x7c4))==1 && !markers()))) {
        if (first) atomic_store(W(0x7c4),2);
        else input->stop=1;
    }
    if (input->stop || atomic_load(W(0x7c4))!=1) {
        atomic_store(&zsp_log.revoked,1);
        no_io();
        unsigned pending=tick(input,out);
        if (out->state!=FK_ACTIVE) atomic_store(&zsp_log.active,0);
        return pending;
    }
    /* The very first resident call only initializes ownership and samples
     * volumes. Intercept the second call BEFORE it would scan a legacy REQ. */
    unsigned pending=0;
    ZResident *r=(ZResident *)atomic_load(PTR(0x750));
    unsigned retry=boot_retry;
    if (retry) {
        /* Never pass an unscanned KAC1 owner to fk_poll. Its fallback scan
         * would admit a legacy REQ during the four backoff polls. */
        if (!r || r->in.stop || r->c.id || !file_locked) return 0;
        if (first && r->c.busy_backoff) {
            --r->c.busy_backoff;
            *out=(M4Status){.state=FK_WAIT,.error=FK_BUSY_IPU};
            return 0;
        }
        boot_retry=0;
        r->scanned=1;
        r->c.busy_backoff=0;
        r->c.last_err=FK_OK;
        if (first) atomic_fetch_add(&zsp_log.retries,1);
    }
    if (!first || !retry) {
        pending=tick(input,out);
        r=(ZResident *)atomic_load(PTR(0x750));
        if (r && !r->c.id && !r->in.stop && out->state==FK_ACTIVE)
            zsp_note_legacy(&zsp_log,owns_choice,r->c.activated);
    }
    if (!r || r->c.id || r->in.stop || r->c.state==FK_FAULT_ISOLATED || !file_locked) return pending;
    unsigned request=atomic_load(&zsp_log.request);
    if (!first && !request) return pending;
    ZReader reader={.c=&r->c};
#ifdef Z5_M5A
    reader.work.data.png=(uint8_t (*)[ZSP_ICONS])zsp_icon_scratch;
#endif
    struct zsp_choice choice={0};
    enum zsp_result rc=Z_OK;
    if (first) {
        uint8_t cfg[ZSP_CFG];
        char path[]="A:\\FURRYKON\\ACTIVE.CFG";
        int result=config(path,cfg);
        /* Only the final directory entry expresses intent. Never read TMP here. */
        owns_choice=retry || result!=1;
        if (owns_choice) r->scanned=1;
        if (!retry) catalogue(&reader);
        if (owns_choice) {
            rc=result ? Z_CONFIG:zsp_resolve(&choice,cfg,ZSP_CFG,0,false);
            if (!rc && retry && choice.slot!=retry) rc=Z_STALE;
            if (!rc && choice.slot && !zsp_equal(choice.key,zsp_items.slot[choice.slot].key,32)) rc=Z_STALE;
        }
    } else choice.slot=request-1;
    if (!rc && (!first || (owns_choice && choice.slot))) {
        rc=apply_subject(&reader,choice.slot,!first);
        if (rc==Z_BUSY && first) {
            r->c.state=FK_WAIT;
            r->c.last_err=FK_BUSY_IPU;
            r->c.busy_backoff=4;
            r->scanned=0;
            boot_retry=choice.slot;
        } else if (rc==Z_NOOP) {
            unsigned saved=atomic_load(&zsp_log.saved_slot);
            bool retry_save=atomic_load(&zsp_log.result)==Z_VOLATILE;
            rc=(!first && ((saved && saved!=choice.slot) || retry_save) &&
                !persist(choice.slot,choice.slot)) ? Z_VOLATILE:Z_OK;
        } else if (!rc) {
            owns_choice=true;
            r->scanned=1;
            if (!first) {
                if (!file_locked && ticket()) file_locked=native_take(io.card_lock);
                if (!file_locked || !persist(choice.slot,choice.slot)) rc=Z_VOLATILE;
            }
        }
    }
    if (reader.work.data.stage) release(NULL,reader.work.data.stage);
    if (first && !owns_choice && out->state==FK_WAIT && !out->error && ticket())
        pending=tick(input,out);
    if (!owns_choice && r->c.activated) atomic_store(&zsp_log.active,ZSP_LEGACY);
    if (!ticket() || rc==Z_CANCELED || rc==Z_RESTORED || rc==Z_ISOLATED) {
        input->stop=1;
        atomic_store(&zsp_log.revoked,1);
        no_io();
        pending=tick(input,out);
        atomic_store(&zsp_log.active,0);
    }
    Control *c=&r->c;
    *out=(M4Status){c->state,c->telemetry.live_754_crc32,Z_ACQ(c->ipu.blocked),Z_ACQ(c->ipu.pending),
                    c->telemetry.rollback_pending,c->last_err,c->telemetry.proof_flags};
    atomic_store(&zsp_log.result,rc);
    atomic_store(&zsp_log.request,0);
    atomic_store(&zsp_log.ready,1);
    return pending;
}
