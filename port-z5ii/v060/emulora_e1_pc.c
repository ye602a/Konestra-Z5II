// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "emulora_e1_pc.h"

const uint16_t e1_offsets[]={0x318,0x390,0x3a0,0x3b0,0x3c0,0x3d0,0x3e0,0x3f8,0x400,0x408};
unsigned e1_bytes(unsigned i) { return !i?20u:i<=6?64u:130u; }
void e1_publish(uintptr_t y,const void *data) {
    uintptr_t p=(uintptr_t)data;
    for (unsigned i=0;i<E1_CHANNELS;i++) {
        *(uintptr_t *)(y+e1_offsets[i])=p;
        p+=e1_bytes(i);
    }
}
static bool lock_tags(EmE1Context *c) {
    unsigned idle=0;
    return z5_compare32(&c->guard,&idle,1);
}
static bool source(uintptr_t lr) {
    return lr==0x40e97f40 || lr==0x40ef6eac || lr==0x40ef6ea4;
}
unsigned e1_begin(EmE1Context *c,uintptr_t rec,uintptr_t lr) {
    /* Contention invalidates every outstanding ticket. No waits in the getter. */
    if (!lock_tags(c)) { z5_add(&c->session,1); return 0; }
    unsigned epoch=c->session;
    unsigned seq=z5_add(&c->serial,1)+1;
    for (unsigned i=0;i<E1_TAGS;i++)
        if (c->tag[i].record==rec) c->tag[i].serial=0;
    if (c->armed && rec && source(lr) && seq) {
        E1Tag *t=&c->tag[seq%E1_TAGS];
        t->record=rec; t->lr=lr; t->serial=seq; t->session=epoch; t->lid=0;
    } else seq=0;
    atomic_store_explicit(&c->guard,0,memory_order_release);
    return seq;
}
bool e1_finish(EmE1Context *c,uintptr_t rec,uintptr_t lr,unsigned seq,unsigned lid,unsigned rc) {
    if (!seq || rc!=1 || !rec || !source(lr) || lid!=(lr==0x40ef6ea4?62u:12u) ||
        !lock_tags(c)) return false;
    E1Tag *t=&c->tag[seq%E1_TAGS];
    bool ok=c->armed && t->serial==seq && t->record==rec && t->lr==lr &&
            t->session==c->session && !t->lid;
    if (ok) {
        __builtin_memcpy(t->pc,(void *)rec,E1_BYTES);
        uint64_t desc;
        __builtin_memcpy(&desc,t->pc+0x118,8);
        ok=t->pc[0x110]==2 && t->pc[0x111]==8 && desc==0x43f73050;
        for (unsigned i=0;i<8;i++) ok &= t->pc[i]==(uint8_t)"MORNING"[i];
        if (ok) t->lid=lid;
    }
    atomic_store_explicit(&c->guard,0,memory_order_release);
    return ok;
}
unsigned e1_match(EmE1Context *c,uintptr_t rec,bool still) {
    if (!rec || !c->armed || !lock_tags(c)) return 0;
    unsigned result=0,epoch=c->session;
    for (unsigned i=0;i<E1_TAGS;i++) {
        E1Tag *t=&c->tag[i];
        if (!t->serial || t->record!=rec || t->session!=epoch || !t->lid ||
            still!=(t->lr==0x40e97f40)) continue;
        unsigned j=0;
        while (j<E1_BYTES && t->pc[j]==((volatile uint8_t *)rec)[j]) j++;
        if (j==E1_BYTES && c->armed && c->session==epoch) result=t->serial;
    }
    atomic_store_explicit(&c->guard,0,memory_order_release);
    return result;
}
