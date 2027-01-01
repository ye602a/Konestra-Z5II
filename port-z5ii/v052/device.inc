// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "af.h"
#include "switch.h"
#include "fk_sd_loader.h"
#include "flight.h"

_Static_assert(V52_OWNER==0x780 && V52_ICON+8==V52_END,"Wave 1 overlap");
static void af_drop_ref(uint64_t *value) {
    uintptr_t old=__atomic_load_n(value,__ATOMIC_ACQUIRE);
    for (unsigned i=0;i<8 && (old&65535);i++)
        if (z5_compare64((_Atomic uintptr_t *)value,&old,old-1)) return;
    atomic_store(W(V050_RMW_FAULT),1);
    atomic_store(W(0x6a8),2);
}
// Use the bounded A53 primitives for every RMW in the private projection.
#define __atomic_compare_exchange_n(p,e,n,weak,ok,fail) \
    (sizeof(*(p))==8 ? z5_compare64((_Atomic uintptr_t *)(p),(uintptr_t *)(e),(uintptr_t)(n)) : \
                       z5_compare32((_Atomic unsigned *)(p),(unsigned *)(e),(unsigned)(n)))
#define __atomic_fetch_sub(p,n,order) af_drop_ref(p)
#define __atomic_add_fetch(p,n,order) z5_add((_Atomic unsigned *)(p),n)
#define __atomic_fetch_or(p,n,order) z5_or((_Atomic unsigned *)(p),n)
#define __atomic_exchange_n(p,n,order) z5_take((_Atomic unsigned *)(p),n)
#include "cycle.h"
typedef struct {
    struct fk_control fk;
    uint8_t reserved[64];
    M5State m;
} Resident;
_Static_assert(offsetof(Resident,m.bh)==0x2880 && sizeof(Resident)==15064,"observer ABI");
static Resident *af_owner;
static _Atomic unsigned af_advanced;
static Bh02d af_context;
BhProbe af_probe;
_Atomic unsigned af_options=V52_BH|V52_WOLF;
static Z5IconHost af_icons;

static uint64_t ticks(void) {
    uint64_t t;
    __asm__ volatile("mrs %0,cntpct_el0":"=r"(t));
    return t;
}
static bool af_media(Resident *r) {
    return v050_running() && atomic_load(&slim.live)==1 && !atomic_load(W(0x6d8)) &&
        !atomic_load(&format_requested) && !atomic_load(&zsp_log.revoked) &&
        v050_generation(atomic_load(W(0x6a0)),atomic_load(W(0x6ac)),r->m.accepted);
}
static bool af_enabled(Resident *r) {
    return atomic_load(&af_advanced) && (atomic_load(&af_options)&V52_BH) && af_media(r);
}
int fk_boot_ready(void) {
    return *(const volatile unsigned *)0xa03057e18==20 &&
           *(const volatile unsigned *)0xa02fbd820==15 && *(const volatile unsigned *)0xa028139f4==1;
}
#include "queues.inc"
#include "native.inc"
#include "project.inc"
#undef __atomic_compare_exchange_n
#undef __atomic_fetch_sub
#undef __atomic_add_fetch
#undef __atomic_fetch_or
#undef __atomic_exchange_n

static bool af_close_word(uint32_t *p) {
    uint64_t old=z5_update32((_Atomic unsigned *)p,~0u,CLOSED,0);
    return old<=UINT32_MAX && !(old&(CLOSED|RETIRED));
}
#ifdef Z5_V060
/* Single writer (flush_task), observed by native DMA/reset callbacks. */
static _Atomic unsigned npu10_dirty_mask;
#endif
static int af_dispatch(Resident *r,unsigned op,uintptr_t *x) {
    if (!r || r!=af_owner || !m5_identity(&r->m)) return 0;
    if (op>=68 && op<=77) {
        bh_tick(&af_probe,BHP_ENTRY+op-68);
        return 0;
    }
    if (op==1) bh_tick(&af_probe,BHP_GATE_CALL);
#ifdef Z5_V060
    /* A generic-only activation leaves M5_FURRY clear. Native BA2 reload
     * must still be vetoed until every affected window is back at ROM. */
    bool dirty=atomic_load(&npu10_dirty_mask)!=0;
    if (dirty && op==9) return 1;
    if (dirty && (op==10 || op==17) && !(M5_LOAD(r->m.epoch)&(M5_CLOSED|M5_FURRY)))
        m5_conflict(r);
#endif
    int result=m5_dispatch(r,op,x);
#ifdef Z5_V060
    /* Keep the RX handshake observations but suppress native READY stores. */
    if (dirty && op>=14 && op<=16) return 1;
#endif
    if (op==1 && !result) bh_tick(&af_probe,BHP_GATE_MISS);
    return result;
}
static bool af_snapshot(void *out,unsigned selector) {
    if (selector==0x42485031) return bh_read(&af_probe,out);
    Resident *r=af_owner;
    if (!r || selector!=0x4d354131) return false;
    for (unsigned i=0;i<3;i++) {
        unsigned seq=LOAD(r->fk.telemetry.snapshot_seq),ipu_seq=LOAD(r->fk.ipu.seq);
        for (unsigned pass=0;pass<2;pass++) {
            uint32_t count=0;
            if (!walk_pool(0xa02daf0f8,0xa02daf110,0x38,128,&count)) break;
            uint32_t live[]={M5_RESET,M5_READY,M5_WR,M5_RD,M5_U32(0xa02813728),
                             count,r->fk.telemetry.max_gate_us};
            if (!m5_project(out,&r->m,live,seq,(int)pass)) break;
            atomic_thread_fence(memory_order_seq_cst);
            if (seq!=LOAD(r->fk.telemetry.snapshot_seq) || ipu_seq!=LOAD(r->fk.ipu.seq)) break;
            if (pass) return true;
        }
    }
    return false;
}
static void af_icon_update(void) {
    Resident *r=af_owner;
    bool enabled=r && (af_options&V52_WOLF) && af_media(r) && m5_open(M5_LOAD(r->m.epoch));
    (void)z5_icon_set_enabled(&af_icons.engine,enabled);
    if (r) M5_STORE(r->m.diag.wolf,(unsigned)atomic_load(&af_icons.engine.desired));
}
static int af_icon_entry(uintptr_t a,uintptr_t b,uintptr_t c,uintptr_t d,unsigned op) {
    af_icon_update();
    if (op==5) {
        FN(0x401f02f0,void (*)(uintptr_t,uintptr_t,uintptr_t,uintptr_t))(a,b,c,d);
        (void)z5_icon_after_clear(&af_icons);
        return 0;
    }
    if (op>=3) {
        (void)z5_icon_before_query(&af_icons,op==3 ? Z5_POOL_B:Z5_POOL_A,UINT32_MAX,UINT32_MAX);
        return Z5_PASS;
    }
    if (!(atomic_load(&af_icons.engine.desired)&1) || !af_media(af_owner)) return Z5_PASS;
    bool hit=op==0 ? z5_icon_by_ptr(&af_icons,(const int32_t *)a,(Z5IconDesc *)b) :
        op==1 ? z5_icon_mapped(&af_icons,(uint32_t)a,(uint32_t *)b,(const void **)c) :
                z5_icon_direct(&af_icons,(int32_t)a,(uint32_t *)b,(const void **)c);
    return hit ? 0:Z5_PASS;
}
static __attribute__((noinline)) bool af_install(void) {
    static const Z5IconNative native=Z5_ICON_C120;
    const Z5IconOverride icons[]={
        {0x1693,flight0,sizeof flight0},{0x169f,flight1,sizeof flight1},
        {0x16a0,flight2,sizeof flight2},{0x16a1,flight3,sizeof flight3}};
    if (!z5_icon_bind(&af_icons,&native,icons,4)) return false;
    void *raw=z5_general(sizeof(Resident)+63,0);
    if (!raw) return false;
    Resident *r=(Resident *)(((uintptr_t)raw+63)&~(uintptr_t)63);
    if ((uintptr_t)r<0xa1702b000 || (uintptr_t)r>M5_MAX_R) {
        FN(Z5_FREE,void (*)(void *))(raw);
        return false;
    }
    memset(r,0,sizeof *r);
    r->fk.raw=(uintptr_t)r;
    r->fk.magic=r->fk.ipu.published=FK_MAGIC;
    r->fk.version=r->m.abi=1;
    r->m.magic=M5_MAGIC; r->m.length=sizeof *r; r->m.build=M5_BUILD;
    r->m.accepted=accepted;
    af_owner=r;
    // Permanent observer. Publish data last; never reclaim its pages on eject.
    return v050_arm(PTR(V52_DISPATCH),(uintptr_t)af_dispatch) &&
           v050_arm(PTR(V52_ICON),(uintptr_t)af_icon_entry) &&
           v050_arm(PTR(V52_SNAPSHOT),(uintptr_t)af_snapshot) &&
           v050_arm(PTR(V52_OWNER),(uintptr_t)r);
}
#ifdef Z5_V060
static bool af_ranked;
static uint32_t af_stage_len=FK_PAYLOAD;
static uint32_t af_live_len=FK_PAYLOAD;
static bool af_readback(const volatile uint8_t *dst,const uint8_t *src,unsigned n) {
    for (unsigned i=0;i<n;i++) if (dst[i]!=src[i]) return false;
    return true;
}
static inline uint32_t af_align16(uint32_t n) { return (n+15u)&~15u; }
static inline bool af_len_ok(uint32_t n) {
    return n>=0x20u && n<=FK_PAYLOAD && !(n&1u) && af_align16(FK_HEADER+n)<=0x178280u;
}
static void af_build_header(uint8_t out[FK_HEADER],uint32_t payload_len) {
    const uint8_t *rom_hdr=ROM_BODY-FK_HEADER;
    for (unsigned i=0;i<FK_HEADER;i++) out[i]=rom_hdr[i];
    uint32_t total_len=af_align16(FK_HEADER+payload_len);
    for (unsigned i=0;i<4;i++) {
        out[0x20+i]=(uint8_t)(payload_len>>(8*i));
        out[0x28+i]=(uint8_t)(total_len>>(8*i));
    }
}
static bool headers_match(uint32_t payload_len) {
    if (!af_len_ok(payload_len)) return false;
    uint8_t want[FK_HEADER];
    af_build_header(want,payload_len);
    return af_readback(NC_BODY-FK_HEADER,want,FK_HEADER);
}
static bool headers_ok(void) {
    return headers_match(af_live_len);
}
static int m5_copy(Resident *r,unsigned mode) {
    struct fk_control *c=&r->fk;
    bool on=mode==M5_ON;
    uint32_t target_len=on ? af_stage_len:FK_PAYLOAD;
    const uint8_t *model=on ? c->staging_raw:ROM_BODY;
    const uint8_t *rom=(const uint8_t *)M5_ROM;
    const uint8_t *rank=on && af_ranked ? c->staging_raw+ZSP_STAGE+4:rom+0x3e3ac;
    uint8_t *ba=(uint8_t *)M5_BA;
    uint8_t *nc_hdr=NC_BODY-FK_HEADER;
    if (!model || !af_len_ok(target_len) || (on && !headers_ok()) || !(M5_RESET&1) || M5_READY ||
        M5_LOAD(r->m.diag.owner)!=1 || !quiet(c,LOAD(c->ipu.seq))) return 0;
    uint32_t total_len=af_align16(FK_HEADER+target_len);
    uint32_t aligned_body=total_len-FK_HEADER;
    uint32_t tail_zero=aligned_body-target_len;
    static const uint8_t zeros[16]={0};
    uint8_t hdr[FK_HEADER];
    af_build_header(hdr,target_len);
    m5_write(ba,rom,0x80000);
    if (on && af_ranked) m5_write(ba+0x3e3ac,rank,ZSP_RANK);
    m5_sync(M5_BA,0x80000);
    m5_write(nc_hdr,hdr,FK_HEADER);
    m5_write(NC_BODY,model,target_len);
    if (tail_zero) m5_write(NC_BODY+target_len,zeros,tail_zero);
    m5_sync(M5_MODEL-FK_HEADER,total_len);
    r->m.diag.writes=0x80000+total_len+(on && af_ranked ? ZSP_RANK:0);
    if (!af_readback(nc_hdr,hdr,FK_HEADER) ||
        !af_readback(NC_BODY,model,target_len) ||
        (tail_zero && !af_readback(NC_BODY+target_len,zeros,tail_zero)) ||
        !af_readback(ba,rom,0x3e3ac) || !af_readback(ba+0x3e3ac,rank,ZSP_RANK) ||
        !af_readback(ba+0x3e3ac+ZSP_RANK,rom+0x3e3ac+ZSP_RANK,0x80000-0x3e3ac-ZSP_RANK))
        return 0;
    af_live_len=target_len;
    r->m.diag.model_crc=zsp_crc(NC_BODY,target_len);
    r->m.diag.image_crc=zsp_crc(ba,0x80000);
    M5_DSB();
    return (M5_RESET&1) && (on ? (r->m.diag.model_crc==c->candidate_crc)
                               : (r->m.diag.model_crc==zsp_crc(ROM_BODY,FK_PAYLOAD)));
}
#else
static bool headers_ok(void) {
    return zsp_equal(NC_BODY-FK_HEADER,ROM_BODY-FK_HEADER,FK_HEADER);
}
static bool af_ranked;
static bool af_readback(const volatile uint8_t *dst,const uint8_t *src,unsigned n) {
    for (unsigned i=0;i<n;i++) if (dst[i]!=src[i]) return false;
    return true;
}
static int m5_copy(Resident *r,unsigned mode) {
    struct fk_control *c=&r->fk;
    bool on=mode==M5_ON;
    const uint8_t *model=on ? c->staging_raw:ROM_BODY;
    const uint8_t *rom=(const uint8_t *)M5_ROM;
    const uint8_t *rank=on && af_ranked ? c->staging_raw+ZSP_STAGE+4:rom+0x3e3ac;
    uint8_t *ba=(uint8_t *)M5_BA;
    if (!model || !headers_ok() || !(M5_RESET&1) || M5_READY ||
        M5_LOAD(r->m.diag.owner)!=1 || !quiet(c,LOAD(c->ipu.seq))) return 0;
    // BA is rebuilt from ROM only. The sole optional overlay is the
    // validated calibration table, at its fixed non-executable offset.
    m5_write(ba,rom,0x80000);
    if (on && af_ranked) m5_write(ba+0x3e3ac,rank,ZSP_RANK);
    m5_sync(M5_BA,0x80000);
    m5_write(NC_BODY,model,FK_PAYLOAD);
    m5_sync(M5_MODEL,FK_PAYLOAD);
    r->m.diag.writes=0x80000+FK_PAYLOAD+(on && af_ranked ? ZSP_RANK:0);
    if (!af_readback(NC_BODY,model,FK_PAYLOAD) || !headers_ok() ||
        !af_readback(ba,rom,0x3e3ac) || !af_readback(ba+0x3e3ac,rank,ZSP_RANK) ||
        !af_readback(ba+0x3e3ac+ZSP_RANK,rom+0x3e3ac+ZSP_RANK,0x80000-0x3e3ac-ZSP_RANK))
        return 0;
    r->m.diag.model_crc=zsp_crc(NC_BODY,FK_PAYLOAD);
    r->m.diag.image_crc=zsp_crc(ba,0x80000);
    M5_DSB();
    return (M5_RESET&1) && (!on || r->m.diag.model_crc==c->candidate_crc);
}
#endif
#define __atomic_exchange_n(p,n,order) z5_take((_Atomic unsigned *)(p),n)
#define __atomic_add_fetch(p,n,order) z5_add((_Atomic unsigned *)(p),n)
#include "phases.inc"
#undef __atomic_add_fetch
#undef __atomic_exchange_n
