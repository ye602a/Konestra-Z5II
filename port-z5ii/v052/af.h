// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include "../zsp/ui.h"
#include "../z5_atomic.h"
#include "e7_zsp2_adapter_v0.h"
#include "e7_subject_port_v0.h"
#include "bh02d.h"

enum { V52_OWNER=0x780, V52_DISPATCH=0x788, V52_SNAPSHOT=0x790, V52_ICON=0x798,
       V52_END=0x7a0, V52_BH=1, V52_WOLF=2, V52_CONFIG=16 };
enum {
    BHP_ADMIT_V, BHP_ADMIT_F, BHP_ADMIT_D, BHP_ADMIT_D2, BHP_MISSING_BIND,
    BHP_ZERO_V, BHP_ZERO_F, BHP_ZERO_D, BHP_CALLBACK_V, BHP_CALLBACK_F, BHP_CALLBACK_D,
    BHP_EMPTY_V, BHP_ENTRY, BHP_CAPTURE, BHP_AREA_OK, BHP_COMPARE, BHP_OPPOSITE,
    BHP_HOLD, BHP_FOURTH, BHP_AUTO_SWAP, BHP_FALLBACK, BHP_PUBLISH,
    BHP_GATE_CALL, BHP_GATE_MISS, BHP_VALID_V, BHP_VALID_F, BHP_VALID_D,
    BHP_BAD_V, BHP_BAD_F, BHP_BAD_D, BHP_COUNT
};
typedef struct { uint32_t tag,version,count,active,counts[BHP_COUNT]; } BhWire;
typedef struct { _Atomic unsigned seq,generation,active,missed,counts[BHP_COUNT]; } BhProbe;
_Static_assert(sizeof(BhWire)==136 && E7_PORT_REVISION==5,"R228 / E7 ABI");
static inline bool bh_lock(BhProbe *p,unsigned *s) {
    *s=atomic_load(&p->seq);
    return !(*s&1) && z5_compare32(&p->seq,s,*s+1);
}
static inline bool bh_begin(BhProbe *p,unsigned generation,bool active) {
    unsigned s;
    if (!bh_lock(p,&s)) return false;
    if (p->generation!=generation) {
        for (unsigned i=0;i<BHP_COUNT;i++) p->counts[i]=0;
        p->missed=0;
    }
    p->generation=generation;
    p->active=active;
    p->seq=s+2;
    return true;
}
static inline void bh_tick(BhProbe *p,unsigned event) {
    if (event>=BHP_COUNT || !atomic_load(&p->active)) return;
    unsigned s;
    if (!bh_lock(p,&s)) { z5_add(&p->missed,1); return; }
    if (p->active) p->counts[event]=atomic_load(&p->counts[event])+1;
    p->seq=s+2;
}
static inline void bh_end(BhProbe *p) {
    // A revocation must win even if a writer was preempted. The generation
    // stays unchanged so the final counts remain available for inspection.
    unsigned s;
    if (bh_lock(p,&s)) {
        p->active=0;
        p->seq=s+2;
    } else p->active=0;
}
static inline bool bh_read(const BhProbe *p,BhWire *wire) {
    for (unsigned i=0;i<3;i++) {
        unsigned s=p->seq,g=p->generation;
        if (s&1) continue;
        BhWire w={.tag=0x31504842,.version=1,.count=BHP_COUNT,.active=p->active};
        for (unsigned j=0;j<BHP_COUNT;j++) w.counts[j]=p->counts[j];
        if (g==p->generation && w.active==p->active && s==p->seq) { *wire=w; return true; }
    }
    return false;
}
static inline void af_encode(uint8_t data[V52_CONFIG],unsigned slot,unsigned flags) {
    uint8_t h[V52_CONFIG]={'A','F','C','1',1,0,V52_CONFIG,0,(uint8_t)slot,
                           (uint8_t)(flags&1),(uint8_t)((flags>>1)&1)};
    uint32_t crc=zsp_crc(h,12);
    for (unsigned i=0;i<12;i++) data[i]=h[i];
    for (unsigned i=0;i<4;i++) data[12+i]=(uint8_t)(crc>>(8*i));
}
static inline bool af_decode(const uint8_t *data,unsigned n,unsigned *slot,unsigned *flags) {
    if (n!=V52_CONFIG || data[8]>8) return false;
    uint8_t h[V52_CONFIG];
    unsigned options=data[9]|((unsigned)data[10]<<1);
    af_encode(h,data[8],options);
    if (!zsp_equal(data,h,V52_CONFIG)) return false;
    *slot=data[8]; *flags=options;
    return true;
}
typedef struct {
    E7Model models[2];
    E7Package package;
    E7Zsp2 source;
    bool advanced;
#ifdef Z5_V060
    bool straight_barrel;
#endif
} AfSubject;
// Only trusted, resolved roles reach this registry. The stream readers
// validate their entire bytes and the role pairing before constructing it.
static inline bool af_text_is(const char *s,const char *value) {
    if (!s) return false;
    while (*s && *s==*value) { s++; value++; }
    return *s==*value;
}
static inline int32_t af_validate_role(void *ctx,const E7Model *m) {
    const AfSubject *a=ctx;
#ifdef Z5_V060
    if (m->engine!=E7_ENGINE_IPU || m->source!=E7_SOURCE_CARD) return E7_REJECT;
    if (m==a->models) {
        if (a->straight_barrel) {
            uint32_t n=a->source.parameter_bytes;
            return m->required && af_text_is(m->role,"main") &&
                af_text_is(m->format,"zsb1-ipu") && af_text_is(m->layout,"pcnnp754-sb-v1") &&
                m->input==E7_IN_GLOBAL && m->width==384 && m->height==256 &&
                n>=0x20u && n<=ZSP_MODEL && !(n&1u) &&
                ((0xB0u+n+15u)&~15u)<=0x178280u && m->bytes==n ? E7_OK:E7_REJECT;
        }
        return m->required && af_text_is(m->role,"main") && af_text_is(m->format,"zsp2-f16") &&
            af_text_is(m->layout,"pcnnp754-v1") && m->input==E7_IN_GLOBAL &&
            m->width==384 && m->height==256 && m->bytes==a->source.parameter_bytes ? E7_OK:E7_REJECT;
    }
    return m==a->models+1 && !m->required && af_text_is(m->role,"rank") &&
        af_text_is(m->format,"rank-table-v1") && af_text_is(m->layout,"pcnnp754-v1") &&
        m->input==E7_IN_NATIVE && !m->width && !m->height && m->bytes==ZSP_RANK ? E7_OK:E7_REJECT;
#else
    if (m->engine!=E7_ENGINE_IPU || m->source!=E7_SOURCE_CARD ||
        !af_text_is(m->layout,"pcnnp754-v1")) return E7_REJECT;
    if (m==a->models)
        return m->required && af_text_is(m->role,"main") && af_text_is(m->format,"zsp2-f16") &&
            m->input==E7_IN_GLOBAL && m->width==384 && m->height==256 &&
            m->bytes==a->source.parameter_bytes ? E7_OK:E7_REJECT;
    return m==a->models+1 && !m->required && af_text_is(m->role,"rank") &&
        af_text_is(m->format,"rank-table-v1") && m->input==E7_IN_NATIVE &&
        !m->width && !m->height && m->bytes==ZSP_RANK ? E7_OK:E7_REJECT;
#endif
}
static inline int32_t af_validate_set(void *ctx,const E7Package *p,uint32_t mode) {
    const AfSubject *a=ctx;
    return (mode==E7_PHOTO || mode==E7_MOVIE) && p->models==a->models && p->model_count==2 &&
        p->presentation==E7_APPEND && p->id_key==a->source.id_key && a->source.model==754 &&
        af_text_is(p->base,"airplane") && af_text_is(p->runtime,a->advanced ? "bh-02d":"basic")
        ? E7_OK:E7_REJECT;
}
static inline bool af_package_ok(AfSubject *a) {
    const E7Validator validator={E7_PACKAGE_REV,sizeof(E7Validator),2,
                                af_validate_role,af_validate_set,a};
    return e7_package_ok(&a->package,E7_PHOTO,&validator);
}
static inline bool af_subject(AfSubject *out,const struct zsp_info *m,uint64_t generation,
                              uint64_t rank,unsigned flags) {
    static const E7Binding registry[]={{0x6fd05601,0x280d0,754,"bh-02d"}}; // ye602a.furrykon
    static const E7Zsp2Layout layouts[]={{754,1506336,384,256,"pcnnp754-v1","airplane"}};
    uint32_t map=0;
    for (unsigned i=0;i<4;i++) map|=(uint32_t)m->af[8+i]<<(8*i);
#ifdef Z5_V060
    out->straight_barrel=m->straight_barrel!=0;
    if (out->straight_barrel) {
        uint32_t n=m->payload_bytes;
        if (n<0x20u || n>ZSP_MODEL || (n&1u) || ((0xB0u+n+15u)&~15u)>0x178280u) return false;
        const E7Zsp2Layout sb_layout={754,n,384,256,"pcnnp754-sb-v1","airplane"};
        out->source=(E7Zsp2){m->item.id_crc,m->header_crc,m->parameter_crc,n,map,754};
        if (!e7_zsp2_package(&out->source,&sb_layout,1,registry,flags&V52_BH,1,1,flags,generation,
                             out->models,&out->package)) return false;
        out->models[0].format="zsb1-ipu";
    } else {
        out->source=(E7Zsp2){m->item.id_crc,m->header_crc,m->parameter_crc,1506336,map,754};
        if (!e7_zsp2_package(&out->source,layouts,1,registry,flags&V52_BH,1,1,flags,generation,
                             out->models,&out->package)) return false;
    }
#else
    out->source=(E7Zsp2){m->item.id_crc,m->header_crc,m->parameter_crc,1506336,map,754};
    if (!e7_zsp2_package(&out->source,layouts,1,registry,flags&V52_BH,1,1,flags,generation,
                         out->models,&out->package)) return false;
#endif
    out->advanced=out->package.runtime==registry[0].runtime;
    out->models[1]=(E7Model){"rank","rank-table-v1","pcnnp754-v1","calibration",
        E7_ENGINE_IPU,E7_IN_NATIVE,0,0,E7_SOURCE_CARD,0,rank,rank ? ZSP_RANK:0};
    out->package.model_count=2;
    out->package.content^=rank*UINT64_C(0x100000001b3);
    return af_package_ok(out);
}
extern BhProbe af_probe;
extern _Atomic unsigned af_options;
bool af_toggle(unsigned bit);
