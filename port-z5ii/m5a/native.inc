// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "cycle.h"
#include "pair.h"
#define M5_U32(p) (*(volatile uint32_t *)(uintptr_t)(p))
#define M5_PTR(p) (*(volatile uintptr_t *)(uintptr_t)(p))
#define M5_READY (*(volatile uint8_t *)0xa02fbaf64)
#define M5_RESET M5_U32(0x15d80084)
#define M5_WR M5_U32(0xa02daefd8)
#define M5_RD M5_U32(0xa02daefdc)
#define M5_DSB() __asm__ volatile("dsb sy" ::: "memory")
#define M5_SYNC ((void (*)(uintptr_t,unsigned))0x40d30c4c)
#define M5_MAX_R (UINT64_C(0xa17b2a000)-sizeof(Resident))

static int m5_before(uint64_t start,unsigned us) {
    uint64_t hz;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(hz));
    return m5_in_time(start,ticks(),(uint32_t)hz,us);
}
static int m5_sent(void) {
    const uintptr_t tail=0xa02daefc0;
    uintptr_t p=M5_PTR(tail);
    return p>=0xa02daf110 && p<0xa02daf110+128*0x38 && !((p-0xa02daf110)%0x38) &&
           M5_PTR(p)==tail && M5_PTR(p+8)==tail && M5_PTR(tail+8)==p &&
           M5_U32(p+28)==5 && M5_PTR(p+32)==M5_H && M5_U32(p+40)==0xa8 && !M5_PTR(p+48) &&
           empty_head(0xa02daf0e0);
}

static int m5_layout(void) {
    return M5_PTR(0xa02fbd818)==M5_H && M5_PTR(0xa02fbd798)==M5_BA &&
           M5_PTR(0xa02fbaf78)==M5_BA && M5_PTR(0xa02fbaf80)==M5_DATA &&
           M5_PTR(0xa02daefa0)==M5_DATA && M5_U32(M5_H+0xa0)==0 &&
           M5_U32(M5_H+0xa4)==0x80000 && M5_U32(M5_H)==0xe0000 &&
           M5_U32(M5_H+0x80)==0xaec000 && M5_U32(M5_H+0x88)==10;
}
static void m5_conflict(Resident *r) {
    M5_STORE(r->m.diag.conflict,1);
    m5_revoke(&r->m);
    __atomic_fetch_or(&r->fk.ipu.gate_word,CLOSED,__ATOMIC_ACQ_REL);
}

// No dereference of a result until both the native descriptor and the
// request binding match. Seed FI/DM at admission, including rejected jobs.
// Recheck the node epoch before the actual service callback.
#define M5_DDR_MAX UINT64_C(0xa3ff00000)
#define M5_DDR_END UINT64_C(0xa3fffff58)
_Static_assert(M5_DDR_MAX+0x679c0+208<=M5_DDR_END,"VEH descriptor extent");
static int m5_ddr(uintptr_t p) {
    return !(p&7) && p>=0xa00000000 && p<=M5_DDR_MAX;
}
static void m5_request(M5State *m,uintptr_t *x,uint64_t g) {
    unsigned k;
    uintptr_t q;
    switch (x[30]) {
    case 0x40c8a060: k=M5_VEH; q=x[22]; break;
    case 0x40c8950c: k=M5_FI; q=x[21]; break;
    case 0x40c8a648: k=M5_DM; q=x[20]; break;
    case 0x40c8a7ec: k=M5_DM; q=x[19]; break;
    default: return;
    }
    if (!m5_ddr(q)) return;
    uintptr_t desc=M5_PTR(q+8);
    if (m5_ddr(desc)) m5_aux(m,k,q,desc,g,0);
}
static void m5_clear(uintptr_t p,unsigned n) {
    if (!(p&1) && p>=0xa00000000 && p<=M5_DDR_MAX && n<=M5_DDR_END-p)
        for (unsigned i=0;i<n;i++) *(volatile uint8_t *)(p+i)=0;
}
static void m5_node(M5State *m,uintptr_t *x,unsigned op,uint64_t g) {
    uintptr_t n=op==20 ? x[19] : x[26];
    if (n<0xa02fbaae0 || (n-0xa02fbaae0)%0x48 || n>=0xa02fbaae0+16*0x48) return;
    unsigned i=(n-0xa02fbaae0)/0x48;
    uintptr_t cb=M5_PTR(n+0x30), desc=M5_PTR(n+0x20);
    unsigned k=cb==0x40c8a318 ? M5_VEH : cb==0x40c89c4c ? M5_FI : cb==0x40c8aab4 ? M5_DM : 3;
    if (k>2 || !m5_ddr(desc)) return;
    if (op==20) {
        m->node[i].q=desc;
        M5_STORE(m->node[i].epoch,g);
        return;
    }
    uint64_t token=M5_LOAD(m->node[i].epoch);
    int stale=desc!=m->node[i].q || (g&M5_CLOSED) || ((token^g)&~UINT64_C(65535));
    if (stale && x[28]==cb && x[27]==M5_PTR(n+0x38)) {
        ++m->diag.stale;
        // The callback unconditionally posts event 2. Scrub the inputs
        // before the node goes back on the free list, not its return code.
        if (k==M5_VEH) {
            M5_U32(desc+0x40)=0;
            // Even count==0 reads three halfwords or 16 bytes at +d0.
            uintptr_t p=M5_PTR(desc+0x78);
            if (m5_ddr(p)) {
                for (unsigned j=0xc6;j<0xe0;j++) *(volatile uint8_t *)(p+j)=0;
            }
        } else if (k==M5_DM) {
            M5_PTR(desc+0x50)=0;
        } else {
            uintptr_t a=M5_PTR(desc+8), b=M5_PTR(desc+16);
            if (m5_ddr(a)) m5_clear(M5_PTR(a+0x68),6);
            if (m5_ddr(b)) m5_clear(M5_PTR(b+0x88),28);
        }
        M5_DSB();
    }
    if (k==M5_VEH) m5_aux(m,k,desc,desc,token,!stale && M5_U32(desc+0x40));
}

int m5_dispatch(Resident *r,unsigned op,uintptr_t *x) {
    if (!r || (uintptr_t)r>M5_MAX_R || !m5_identity(&r->m) || LOAD(r->fk.id)) return 0;
    M5State *m=&r->m;
    M5Diag *d=&m->diag;
    uint64_t g=M5_LOAD(m->epoch);
    // Another CPU reaching a hook can latch a stuck stop independently of
    // the calling worker. An external watchdog is still required on silicon
    // if the native FIFO loop never returns and no such hook can execute.
    uint64_t stop=M5_LOAD(m->stop_started);
    if (stop && M5_LOAD(d->phase)==M5_STOP && !m5_before(stop,120000) &&
        M5_LOAD(m->stop_started)==stop &&
        !__atomic_exchange_n(&m->stop_timeout,1,__ATOMIC_ACQ_REL)) M5_INC(d->timeouts);
    if (op==30) { m5_release(m); return 0; }
    if (op<9) {
        uintptr_t sp=(uintptr_t)(x+32);
        if (op==5) return m5_frame(m,sp+0x180,1);
        if (!m5_open(g) || !m4_live(&r->fk) || m->accepted!=word(r->in.alias+0x6ac)) return 0;
        if (op==4) return m5_frame(m,sp,0);
        if (!m5_acquire(m)) return 0;
        if (!op) {
            if ((uint32_t)x[29]==2 && x[4]==12) x[9]=2;
            m5_release(m);
        }
        return 1;
    }
    if (op==9) {
        if (!m5_native_claim(m,g)) return 1;
        ++d->native;
    } else if (op==10) {
        if (M5_LOAD(d->owner)==1 || x[1]!=M5_BA || x[2]!=M5_ROM || x[3]!=0x80000) m5_conflict(r);
        ++d->dma;
    } else if (op==22) ++d->completed;
    else if (op==11) {
        ++d->flushed;
        unsigned owner=2;
        (void)__atomic_compare_exchange_n(&d->owner,&owner,0,0,__ATOMIC_RELEASE,__ATOMIC_RELAXED);
    }
    else if (op==17) {
        ++d->reset;
        if (g&(M5_FURRY|M5_CLOSED)) m5_conflict(r);
    } else if (op==18) {
        if (!(uint32_t)x[1]) M5_INC(d->irq);
        else if (g&M5_CLOSED) m5_bad(d);
    } else if (op==19) {
        if (g&M5_CLOSED) x[0]=0;
        if (g&M5_GEN) m5_request(m,x,g);
    } else if (op==20 || op==21) {
        if (g&M5_GEN || d->owner==1) m5_node(m,x,op,g);
    } else if (g&M5_CLOSED) {
        unsigned phase=M5_LOAD(d->phase);
        if ((phase!=M5_COLD && phase!=M5_WAIT) || M5_LOAD(d->hs)<M5_RELEASED ||
            (M5_RESET&1)) m5_bad(d);
        else if (op==12 || op==14) m5_receive(m,g,op,ticks(),(uint32_t)x[28]);
        else if (op==13) {
            d->tx_args=m5_tx_begin(d,x);
            if (!d->tx_args) m5_bad(d);
        } else if (op==23) {
            d->tx_sent=!(uint32_t)x[0] && d->tx_args && m5_sent();
            m5_handshake(m,g,M5_TX5,ticks(),5,M5_H,0xa8,0,d->tx_sent);
        } else m5_bad(d);
        if (M5_LOAD(d->hs)==M5_INVALID && M5_LOAD(d->phase)==M5_PUBLISH) m5_revoke(m);
        return op>=14 && op<=16;
    }
    return 0;
}


static int m5_hash(const uint8_t *p,unsigned n,const uint8_t expected[32]) {
    uint8_t digest[32];
    fk_sha256(p,n,digest);
    return equal(digest,expected,32);
}
// Match the unaligned +3e3ac destination. Both pointers are aligned
// after the four-byte prefix. The combined allocation dies in fk_poll.
static uint8_t *m5_rank(struct fk_control *c) { return c->staging_raw+M5_BODY_SPACE+4; }
static int m5_stage(struct fk_control *c,const struct fk_rom *api) {
    if (!c->staging_raw) return FK_STAGING_FAILED;
    if (c->candidate_crc!=0xeedc884bu || !equal(c->candidate_sha,m5_body_sha,32)) return FK_SHA;
    int fd=open_file(c,api,m4_owner(c),"FURRYKON\\RANK754.BIN");
    if (fd<0) return FK_IO;
    int e=FK_OK;
    for (unsigned i=0;i<48068 && !e;i+=FK_CHUNK) {
        unsigned n=48068-i;
        if (n>FK_CHUNK) n=FK_CHUNK;
        e=read_exact(c,api,fd,n);
        if (!e) copy(m5_rank(c)+i,c->buffer,n);
    }
    if (!e) e=read_exact(c,api,fd,0);
    e=close_file(c,api,fd,e);
    return e ? e : (m5_hash(m5_rank(c),48068,m5_rank_sha) ? FK_OK : FK_SHA);
}

static void m5_sync(uintptr_t p,unsigned n) {
    // D30C4C performs the platform attribute lookup. Keep every operation
    // below its whole-cache threshold and fence the NC fast path as well.
    while (n) {
        unsigned chunk=n>0x40000 ? 0x40000 : n;
        M5_SYNC(p,chunk);
        p+=chunk;
        n-=chunk;
    }
    M5_DSB();
}
typedef uint64_t M5Word __attribute__((may_alias));
static void m5_write(volatile uint8_t *dst,const uint8_t *src,unsigned n) {
    while (n && ((uintptr_t)dst&7)) { *dst++=*src++; --n; }
    while (n>=8 && !((uintptr_t)src&7)) {
        *(volatile M5Word *)dst=*(const M5Word *)src;
        dst+=8; src+=8; n-=8;
    }
    while (n--) *dst++=*src++;
}

// Overlay only the affected bytes of the reference cache line. The NC
// destination is read exactly once for equality, CRC and SHA together.
static int m5_verify(const volatile uint8_t *live,const uint8_t *ref,unsigned n,
                     const uint8_t *rank,const uint8_t *expected,uint32_t *crc_out) {
    struct fk_hash hash;
    uint8_t digest[32];
    uint32_t crc=~0u;
    unsigned j=0;
    uint64_t diff=0;
    begin(&hash);
    for (unsigned pos=0;pos<n;pos+=64) {
        M5Word want[8], got[8];
        unsigned size=n-pos<64 ? n-pos : 64;
        const uint8_t *target=ref+pos;
        if (rank && j<=14) {
            unsigned end=pos+size;
            while (j<=14) {
                unsigned a=j==14 ? 0x3e3ac : m5_parts[j].off;
                if (end<=a) break;
                unsigned b=a+(j==14 ? 48068 : m5_parts[j].n);
                unsigned lo=a>pos ? a : pos, hi=b<end ? b : end;
                if (target==ref+pos) {
                    for (unsigned i=0;i<8;i++) want[i]=((const M5Word *)target)[i];
                    target=(const uint8_t *)want;
                }
                copy((uint8_t *)want+(lo-pos),(j==14 ? rank : m5_parts[j].data)+(lo-a),hi-lo);
                if (b>end) break;
                ++j;
            }
        }
        unsigned k=0;
        for (;k+8<=size;k+=8) {
            M5Word value=*(const volatile M5Word *)(live+pos+k);
            got[k/8]=value;
            diff|=value^*(const M5Word *)(target+k);
#ifdef __clang__
#pragma clang loop unroll(full)
#endif
            for (unsigned i=0;i<8;i++,value>>=8) crc=readback_crc(crc,(uint8_t)value);
        }
        for (;k<size;k++) {
            uint8_t value=live[pos+k];
            ((uint8_t *)got)[k]=value;
            diff|=value^target[k];
            crc=readback_crc(crc,value);
        }
        if (size==64) {
            compress(&hash,(const uint8_t *)got);
            hash.bytes+=64;
        } else update(&hash,(const uint8_t *)got,size);
    }
    finish(&hash,digest);
    *crc_out=~crc;
    return !diff && equal(digest,expected,32);
}
static __attribute__((noinline)) int m5_copy(Resident *r,unsigned mode) {
    struct fk_control *c=&r->fk;
    M5State *m=&r->m;
    uint8_t *ba=(uint8_t *)M5_BA;
    const uint8_t *rom=(const uint8_t *)M5_ROM;
    int on=mode==M5_ON;
    const uint8_t *model=on ? c->staging_raw : ROM_BODY;
    if (!m4_transfer(c) || !headers_ok() || !(M5_RESET&1) || !model) return 0;
    uint64_t start=ticks();
    m4_timing(c,start);
    M5_DSB();
    m5_write(ba,rom,0x80000);
    if (on) {
        m5_write(ba+0x3e3ac,m5_rank(c),48068);
        for (unsigned j=0;j<14;j++) m5_write(ba+m5_parts[j].off,m5_parts[j].data,m5_parts[j].n);
    }
    m5_sync(M5_BA,0x80000);
    int selftest=m->reason==M5_TEST || mode==M5_TEST;
    if (!selftest) {
        m5_write(NC_BODY,model,FK_PAYLOAD);
        m5_sync(M5_MODEL,FK_PAYLOAD);
    }
    c->telemetry.last_copy_us=elapsed_us(ticks()-start);
    c->telemetry.bytes_written=selftest ? 0 : FK_PAYLOAD;
    m->diag.writes=0x80000+c->telemetry.bytes_written+(on ? 48269 : 0);
    int valid=headers_ok() &&
        m5_verify(NC_BODY,model,FK_PAYLOAD,NULL,on ? m5_body_sha : m5_rom_sha,&m->diag.model_crc) &&
        m->diag.model_crc==(on ? 0xeedc884bu : 0xa00b1350u) &&
        m5_verify(ba,rom,0x80000,on ? m5_rank(c) : NULL,
                  on ? m5_ba_sha : m5_stock_sha,&m->diag.image_crc);
    M5_DSB();
    return valid && (M5_RESET&1);
}

static int m5_drain(Resident *r,uint64_t g,unsigned timeout) {
    struct fk_control *c=&r->fk;
    M5Diag *d=&r->m.diag;
    uint32_t irq=M5_LOAD(d->irq), seq=UINT32_MAX, free=0, wr=UINT32_MAX;
    uint64_t start=ticks();
    for (unsigned tries=0;tries<120;tries++) {
        if (!m5_valid(&r->m,g) || !healthy(c)) return 0;
        uint32_t now=LOAD(c->ipu.seq), count=0, pos=M5_WR, event=M5_LOAD(d->irq);
        c->quiet_diag=quiet_check(c,now,&count);
        unsigned pending=(M5_U32(0x15d80014)&M5_U32(0x15d8001c)) | (M5_U32(0x15d8000c)&255);
        unsigned phase=M5_LOAD(d->phase);
        int nodes=m5_nodes(phase,count,empty_head(0xa02daefc0),
                           phase==M5_WAIT && count==127 && m5_sent(),d->tx_sent);
        if (!c->quiet_diag && M5_LOAD(r->m.epoch)==g && nodes &&
            m5_quiet_ring(pos,M5_RD,M5_U32(0xa02813728),event,irq,pending)) {
            if (seq==now && free==count && wr==pos && M5_LOAD(d->irq)==event) {
                if (!m5_before(start,timeout)) break;
                d->ring=pos;
                d->driver=count;
                return 1;
            }
            seq=now; free=count; wr=pos;
        } else seq=UINT32_MAX;
        irq=event;
        if (!m5_before(start,timeout)) break;
        if (phase==M5_STOP && seq!=UINT32_MAX) {
            // Once clean reset is observed, keep the two independent
            // samples 1 ms apart without sleeping the supervisor in reset.
            // IRQs stay enabled. A frozen timer or a late sample fails.
            uint64_t gap=ticks();
            unsigned spins=0;
            while (m5_before(gap,1000) && spins<262144) ++spins;
            if (spins==262144 || !(M5_RESET&1)) break;
            M5_DSB();
        } else if (fk_api.delay(1)) break;
    }
    ++d->timeouts;
    return 0;
}
static unsigned m5_us(void *ctx) {
    (void)ctx;
    uint64_t hz;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(hz));
    return hz ? (unsigned)(ticks()*1000000/hz) : 0;
}

static int m5_step(void *ctx,unsigned phase,unsigned mode,uint64_t g,int *progress) {
    Resident *r=ctx;
    M5State *m=&r->m;
    M5Diag *d=&m->diag;
    struct fk_control *c=&r->fk;
    struct fk_telemetry *t=&c->telemetry;
    if (!m4_writer(c) || !healthy(c) || !m5_layout() || d->owner!=1) return 0;
    if (mode!=M5_STOCK && (!m4_readable(c) || !media_present(c,&fk_api))) return 0;
    switch (phase) {
    case M5_CLOSE:
        // Stock recovery after STOP still owns the original closure.
        if (*progress&M5_DID_CLOSE) return !M5_READY;
        if (M5_READY!=1) return 0;
        __atomic_fetch_or(&c->ipu.gate_word,CLOSED,__ATOMIC_ACQ_REL);
        t->gate_state=FK_DRAINING;
        M5_READY=0;
        *progress|=M5_DID_CLOSE;
        M5_DSB();
        return !M5_READY;
    case M5_DRAIN:
        if (!m5_drain(r,g,120000)) return 0;
        t->gate_state=FK_CLOSED_IDLE;
        return 1;
    case M5_STOP: {
        uint64_t start=ticks();
        unsigned irq=M5_LOAD(d->irq);
        if (M5_READY || M5_WR!=d->ring || M5_RD!=d->ring ||
            (M5_U32(0x15d8000c)&255) || M5_U32(0xa02813728)!=0x2b) return 0;
        *progress|=M5_DID_STOP;
        M5_STORE(m->stop_timeout,0);
        M5_STORE(m->stop_started,start);
        int failed=((int (*)(void))0x40c0c194)();
        M5_DSB();
        M5_STORE(m->stop_started,0);
        if (failed || !m5_valid(m,g)) return 0;
        if (!m5_before(start,120000) &&
            !__atomic_exchange_n(&m->stop_timeout,1,__ATOMIC_ACQ_REL)) M5_INC(d->timeouts);
        return (M5_RESET&1) && M5_WR==d->ring && M5_RD==d->ring && irq==M5_LOAD(d->irq) &&
               m5_drain(r,g,120000) && d->driver==128;
    }
    case M5_COPY:
        t->gate_state=mode==M5_STOCK ? FK_RESTORING : FK_WRITING;
        if (!m5_copy(r,mode) || !healthy(c) || !quiet(c,LOAD(c->ipu.seq))) return 0;
        for (unsigned i=0;i<sizeof m->bh;i++) m->bh[i]=0;
        return 1;
    case M5_COLD:
        if (M5_WR!=M5_RD || !(M5_RESET&1) || M5_READY) return 0;
        d->tx_args=d->tx_sent=0;
        d->release_irq=M5_LOAD(d->irq);
        d->release_tick=ticks();
        M5_STORE(d->hs,M5_RELEASED);
        M5_DSB();
        ((void (*)(uintptr_t,unsigned,uintptr_t,unsigned))0x40c0c218)
            (M5_PTR(0xa02fbaf78),0x80000,M5_PTR(0xa02fbaf80),0x01220000);
        M5_DSB();
        if (M5_RESET&1) return 0;
        ++d->cold;
        return 1;
    case M5_WAIT:
        for (unsigned i=0;i<240;i++) {
            unsigned hs=M5_LOAD(d->hs);
            if (!m5_valid(m,g) || hs==M5_INVALID || M5_READY) return 0;
            if (!m5_before(d->release_tick,250000)) break;
            if (hs==M5_RX5) return m5_drain(r,g,120000) && M5_LOAD(d->hs)==M5_RX5;
            if (fk_api.delay(1)) break;
        }
        ++d->timeouts;
        return 0;
    case M5_PUBLISH:
        if (M5_READY || M5_LOAD(d->hs)!=M5_RX5 || !quiet(c,LOAD(c->ipu.seq))) return 0;
        t->live_754_crc32=d->model_crc;
        m->accepted=r->accepted;
        m->live=t->live_gen+1;
        if (mode==M5_ON) {
            c->verified_crc32=c->candidate_crc;
            copy(c->verified_sha256,c->candidate_sha,32);
        }
        M5_DSB();
        return 1;
    }
    return 0;
}
static int m5_run(struct fk_control *c,unsigned mode) {
    Resident *r=(Resident *)c;
    M5State *m=&r->m;
    struct fk_telemetry *t=&c->telemetry;
    const M5Ops ops={m5_step,m5_us};
    m->reason=mode;
    m4_no_io(c);
    uint64_t start=ticks();
    int progress;
    int result=m5_cycle(m,&ops,r,mode,&progress);
    if (result==M5_BUSY || result==M5_OCCUPIED) {
        if (result==M5_BUSY && (!healthy(c) || (M5_RESET&1) || !m5_layout())) {
            isolate_unhealthy(c,FK_BUSY_IPU);
            return 0;
        }
        if (result==M5_BUSY && (progress&M5_DID_CLOSE)) {
            reopen(c,start);
            M5_READY=1;
            M5_DSB();
        }
        c->busy_backoff=4;
        record(c,FK_WAIT,FK_BUSY_IPU);
        return 0;
    }
    if (result!=M5_DONE || LOAD(m->diag.conflict) || !healthy(c) ||
        LOAD(m->epoch)&M5_CLOSED) {
        isolate_unhealthy(c,FK_READBACK_FAILED);
        return 0;
    }
    unsigned final=m->intent;
    t->rollback_pending=0;
    ++t->live_gen;
    t->proof_flags|=FK_LIVE_READBACK_VALID;
    c->activated=final==M5_ON;
    if (final==M5_ON) {
        ++t->commit_count;
        t->first_new_job_seq=LOAD(c->ipu.submits)+1;
    } else if (final==M5_STOCK) {
        ++t->rollback_count;
        t->proof_flags|=FK_BASE_RESTORED;
        record(c,FK_SAFE,mode==M5_STOCK ? c->rollback_error : FK_READBACK_FAILED);
    }
    reopen(c,start);
    M5_READY=1;
    M5_DSB();
    if (M5_READY!=1 || (M5_LOAD(m->epoch)&M5_CLOSED)) {
        m5_revoke(m);
        isolate_unhealthy(c,FK_BUSY_IPU);
        return 0;
    }
    return final==mode;
}
static void rollback(struct fk_control *c,const struct fk_rom *api,int why,int closed,uint64_t start) {
    (void)api; (void)closed; (void)start;
    c->rollback_error=why;
    c->telemetry.rollback_pending=1;
    (void)m5_run(c,M5_STOCK);
}
static int publish(struct fk_control *c,const struct fk_rom *api,int same) {
    (void)api; (void)same;
    if (!m5_hash((const uint8_t *)M5_ROM,0x80000,m5_stock_sha)) {
        record(c,FK_REJECTED,FK_ROM_MISMATCH);
        return 0;
    }
    return m5_run(c,M5_ON);
}
static int m5_selftest(struct fk_control *c,const struct fk_rom *api) {
    int fd=open_file(c,api,m4_owner(c),"FURRYKON\\BA2_STOCK.FLG");
    if (fd==FK_MISSING) return 0;
    int e=fd<0 ? FK_IO : read_exact(c,api,fd,1);
    unsigned rounds=e ? 1 : m5_rounds(c->buffer[0]);
    if (fd<0 || close_file(c,api,fd,e==FK_SIZE ? FK_OK : e) || resample(c,api) || !m4_readable(c) ||
        verify_rom(ROM_BODY,&c->telemetry) || !headers_ok() || !equal(ROM_BODY,NC_BODY,FK_PAYLOAD) ||
        !m5_hash((const uint8_t *)M5_ROM,0x80000,m5_stock_sha)) {
        record(c,FK_SAFE,FK_ROM_MISMATCH);
    } else {
        c->baseline_dma=LOAD(c->ipu.dma);
        c->baseline_reset=LOAD(c->ipu.resets);
        // A busy pre-stop poll may return to the supervisor. Resume from
        // completed tests, never replay the already accepted prefix.
        M5Diag *d=&((Resident *)c)->m.diag;
        while (d->test<rounds) {
            if (d->test && (api->delay(500) || !m4_readable(c))) {
                record(c,FK_SAFE,FK_CHANGED);
                return 1;
            }
            if (!m5_run(c,M5_TEST)) return 1;
        }
        record(c,FK_SAFE,FK_OK);
    }
    return 1;
}
