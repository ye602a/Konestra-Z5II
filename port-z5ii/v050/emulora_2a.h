// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include "ux.h"

/* The SD wire layout has 397 halfwords. Reserved high bits in M/H/RGB
 * must be zero. The 66th halfword of each *RAM* RGB lane is never part of
 * a 2A51 file. C120 writes that zero pad itself during submission. */
#ifdef Z5_V060
enum { EM_LIMIT=32, EM_NAME=48, EM_MAGIC=0x32354d45, EM_VERSION=1,
       EM_SWITCH=UX_HIDE|UX_LUT, EM_CURVES=9 };
#else
enum { EM_LIMIT=16, EM_NAME=48, EM_MAGIC=0x32354d45, EM_VERSION=1,
       EM_SWITCH=UX_HIDE|UX_LUT, EM_CURVES=9 };
#endif
typedef struct { unsigned index, step, tone, warmth, bind; } EmuOptions;
typedef struct { uint32_t magic, version, flags, options, name_crc, crc; } EmuConfig;
_Static_assert(sizeof(EmuConfig)==24, "EM52 file layout");
typedef uint32_t (*EmuCrc)(const uint8_t *,unsigned);

/* A single release store publishes all five settings. The all-zero
 * initial state means recipe 0, full strength, Neutral, no adjustments. */
#ifdef Z5_V060
static inline unsigned em_pack(EmuOptions v) {
    return (v.index&31u) | v.step<<5 | v.tone<<8 | v.warmth<<10 | (v.bind&1u)<<13;
}
static inline EmuOptions em_unpack(unsigned w) {
    return (EmuOptions){w&31u,(w>>5)&7u,(w>>8)&3u,(w>>10)&7u,(w>>13)&1u};
}
static inline EmuConfig em_encode(EmuOptions v,unsigned mode,unsigned name,EmuCrc crc) {
    /* Encode v1 wire options with 4-bit index so older builds still parse cleanly;
     * name_crc resolves full 32-slot index unambiguously on v0.6.0 restore. */
    unsigned w=(v.index&15u) | v.step<<4 | v.tone<<7 | v.warmth<<9 | (v.bind&1u)<<12;
    EmuConfig c={EM_MAGIC,EM_VERSION,mode&EM_SWITCH,w,name,0};
    c.crc=crc((const uint8_t *)&c,sizeof c-4);
    return c;
}
static inline bool em_config_ok(const EmuConfig *c,unsigned n,EmuCrc crc) {
    if (n!=sizeof *c || c->magic!=EM_MAGIC || c->version!=EM_VERSION ||
        (c->flags & ~(unsigned)EM_SWITCH) || c->options>=8192 ||
        c->crc!=crc((const uint8_t *)c,sizeof *c-4)) return false;
    unsigned step=(c->options>>4)&7u, warmth=(c->options>>9)&7u;
    return step<=5 && warmth<=4;
}
static inline EmuOptions em_unpack_wire(unsigned w) {
    return (EmuOptions){w&15u,(w>>4)&7u,(w>>7)&3u,(w>>9)&7u,(w>>12)&1u};
}
#else
static inline unsigned em_pack(EmuOptions v) {
    return v.index | v.step<<4 | v.tone<<7 | v.warmth<<9 | v.bind<<12;
}
static inline EmuOptions em_unpack(unsigned w) {
    return (EmuOptions){w&15,(w>>4)&7,(w>>7)&3,(w>>9)&7,(w>>12)&1};
}
static inline EmuConfig em_encode(EmuOptions v,unsigned mode,unsigned name,EmuCrc crc) {
    EmuConfig c={EM_MAGIC,EM_VERSION,mode&EM_SWITCH,em_pack(v),name,0};
    c.crc=crc((const uint8_t *)&c,sizeof c-4);
    return c;
}
static inline bool em_config_ok(const EmuConfig *c,unsigned n,EmuCrc crc) {
    if (n!=sizeof *c || c->magic!=EM_MAGIC || c->version!=EM_VERSION ||
        (c->flags & ~(unsigned)EM_SWITCH) || c->options>=8192 ||
        c->crc!=crc((const uint8_t *)c,sizeof *c-4)) return false;
    EmuOptions v=em_unpack(c->options);
    return v.step<=5 && v.warmth<=4;
}
#endif
static inline unsigned em_slot(uintptr_t curve) {
    const uintptr_t base=0xa0495412cull;
    if (curve<base || curve>=base+EM_CURVES*0x248 || (curve-base)%0x248) return 0;
    return 1+(unsigned)((curve-base)/0x248);
}
static inline int em_signed(unsigned raw,unsigned sign) {
    return (int)(raw&(sign-1)) - (int)(raw&sign);
}
static inline int em_mix(int a,int b,int strength) {
    int n=a*(100-strength)+b*strength;
    return (n+(n<0 ? -50:50))/100;
}
static inline uint16_t em_signed_mix(unsigned a,unsigned b,unsigned sign,int strength) {
    int v=em_mix(em_signed(a,sign),em_signed(b,sign),strength);
    return (uint16_t)((unsigned)v&(sign*2-1));
}
static inline int em_curve(int v,unsigned channel,unsigned tone,int warmth) {
    /* 0..1023 bell, zero at both ends. Stage the divisions before the
     * cubic term. All intermediates fit signed 32 bits. */
    int bell=v*(4095-v)/4095;
    if (tone==1) v=128+v*3935/4095;
    else if (tone==2) v=220+v*3630/4095;
    else if (tone==3) v+=(v-2048)*bell/4096;
    if (channel!=1) v+=(channel ? -warmth:warmth)*bell/32;
    return v<0 ? 0:v>4095 ? 4095:v;
}
/* Native and film are immutable for the duration of the engine lock.
 * A zero strength bypasses even the strict monotonic projection, so
 * duplicate native knots, low bits and control bytes round-trip exactly. */
static inline void em_synth(UxTable *out,const UxTable *native,const UxTable *film,
                            unsigned pct,unsigned tone,int warmth) {
    if (!pct) { *out=*native; return; }
    int strength=pct>=100 ? 100:(int)pct;
    if (warmth< -2) warmth= -2;
    if (warmth>2) warmth=2;
    out->control=native->control;
    for (unsigned i=0;i<9;i++) out->matrix[i]=film->control ?
        em_signed_mix(native->matrix[i],film->matrix[i],4096,strength):native->matrix[i];
    for (unsigned i=0;i<6;i++) for (unsigned j=0;j<32;j++)
        out->h[i][j]=em_signed_mix(native->h[i][j],film->h[i][j],512,strength);
    for (unsigned i=0;i<3;i++) {
        int previous=-1;
        for (int j=0;j<65;j++) {
            int target=em_curve(film->rgb[i][j]&4095,i,tone,warmth);
            int y=em_mix(native->rgb[i][j]&4095,target,strength);
            /* Reserve one code per remaining knot, even at white. */
            if (y<=previous) y=previous+1;
            if (y>4095-(64-j)) y=4095-(64-j);
            out->rgb[i][j]=(uint16_t)y;
            previous=y;
        }
    }
}
static inline int em_warmth(unsigned preset) {
    return preset<3 ? (int)preset:2-(int)preset;
}
typedef struct {
    _Atomic unsigned generation;
    unsigned options;
    _Atomic unsigned recipe;
    unsigned slot;
    UxTable alternate;
} EmuEngine;
typedef struct {
    _Atomic unsigned options;
    unsigned count;
    uint8_t channel[EM_CURVES]; /* 0=selected recipe, otherwise 1-based index */
    char title[EM_LIMIT][EM_NAME];
    uint32_t key[EM_LIMIT];
#ifndef Z5_V060
    UxTable extra[EM_LIMIT-1];
#endif
    EmuEngine engine[2];
} Emulora;
