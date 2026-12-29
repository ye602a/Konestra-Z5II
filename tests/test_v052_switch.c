// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// Exercise the exact transaction coordinator used by the device Port.
#include <assert.h>
#include <stdio.h>
#include "v052/switch.h"
enum { RESERVE, PREPARE, CLOSE, DRAIN, COMPARE, APPLY, VERIFY, BIND, COMMIT,
       FACTORY, CHECK_ROM, BIND_ROM, COMMIT_ROM, REFRESH };
struct E7Prepared {
    unsigned errors, called, published, reserved, prepared, closed, mutated, match, isolated, gap;
};
typedef struct E7Prepared State;
static int32_t event(State *s,unsigned call) {
    assert(!(s->called&(1u<<call)));
    s->called|=1u<<call;
    return s->errors&(1u<<call) ? E7_BUSY:E7_OK;
}
static int32_t reserve(void *p,E7Plan *plan) {
    State *s=p;
    if (event(s,RESERVE)) return E7_BUSY;
    plan->resources=s->reserved=1;
    plan->stamp.lease=42;
    return E7_OK;
}
static void unreserve(void *p,uint64_t resources) {
    State *s=p;
    assert(resources==1 && s->reserved && !s->prepared);
    s->reserved=0;
}
static int32_t prepare(void *p,const E7Plan *plan,E7Prepared **out) {
    State *s=p;
    assert(s->reserved && plan->stamp.lease==42);
    if (event(s,PREPARE)) return E7_BUSY;
    *out=s;
    s->prepared=1;
    return E7_OK;
}
static void release(void *p,E7Prepared *s) {
    assert(p==s && s->prepared && (!s->closed || s->isolated));
    s->prepared=0;
}
static int32_t close_gate(void *p,E7Prepared *s,uint64_t t,uint64_t *h) {
    assert(p==s && s->prepared && t==20);
    if (event(s,CLOSE)) return E7_BUSY;
    *h=7;
    s->closed=1;
    return E7_OK;
}
static int32_t drain(void *p,E7Prepared *s,uint64_t t,E7Drain *d) {
    assert(p==s && t==20 && s->closed);
    *d=(E7Drain){.health=7,.submitted=1,.completed=1,.gaps=s->gap};
    return event(s,DRAIN);
}
static int32_t compare(void *p,E7Prepared *s,uint64_t t,uint32_t *match) {
    assert(p==s && t==20 && s->closed);
    *match=s->match ? E7_MATCH:E7_DIFFERENT;
    return event(s,COMPARE);
}
static int32_t apply(void *p,E7Prepared *s,uint64_t t) {
    assert(p==s && t==20 && s->closed && !s->match && !s->mutated);
    s->mutated=1;
    return event(s,APPLY);
}
static int32_t restore(void *p,E7Prepared *s,uint64_t t) {
    assert(p==s && t==40 && s->closed);
    s->mutated=1;
    return event(s,FACTORY);
}
static int32_t verify(void *p,E7Prepared *s,uint32_t target,uint64_t t) {
    assert(p==s && t==(target==E7_FACTORY ? 40:20) && s->closed);
    return event(s,target==E7_FACTORY ? CHECK_ROM:VERIFY);
}
static int32_t bind(void *p,E7Prepared *s,uint32_t target,uint64_t t) {
    assert(p==s && t==(target==E7_FACTORY ? 40:20) && s->closed);
    return event(s,target==E7_FACTORY ? BIND_ROM:BIND);
}
static int32_t commit(void *p,E7Prepared *s,const E7Plan *plan,uint64_t h,uint32_t target,uint64_t t) {
    assert(p==s && t==(target==E7_FACTORY ? 40:20) && s->closed && !s->published && h==7);
    assert(plan->stamp.lease==42 && plan->resources==1);
    if (target==E7_PREVIOUS) assert(!s->mutated);
    if (target==E7_FACTORY && plan->target==E7_SELECTED) assert(plan->stamp.activation==2);
    if (event(s,target==E7_FACTORY ? COMMIT_ROM:COMMIT)) return E7_BUSY;
    s->closed=0;
    s->published=target;
    return E7_OK;
}
static int32_t refresh(void *p,E7Stamp stamp,uint64_t t) {
    State *s=p;
    assert(s->published && !s->closed && stamp.lease==42 && t==(s->published==E7_FACTORY ? 40:20));
    return event(s,REFRESH);
}
static void isolate(void *p,uint64_t resources) {
    State *s=p;
    assert(s->closed && resources==1 && !s->published);
    s->isolated=1;
}
int main(void) {
    unsigned n=0;
    for (unsigned i=0;i<=14;i++) for (unsigned j=i;j<=14;j++)
    for (unsigned mode=0;mode<3;mode++) for (unsigned gap=0;gap<2;gap++) {
        State s={.errors=(1u<<i)|(1u<<j),.match=mode==1,.gap=gap};
        E7Plan plan={.request=1,.stamp={1,1,1,0},.mode=E7_PHOTO,
                     .target=mode==2 ? E7_FACTORY:E7_SELECTED,.reason=mode==2 ? E7_EJECT:E7_CHANGE};
        const E7SubjectPortV0 port={E7_PORT_REVISION,sizeof port,E7_PORT_LIVE,&s,
            reserve,unreserve,prepare,release,close_gate,drain,compare,apply,
            restore,verify,bind,commit,refresh,isolate};
        int rc=af_switch(&port,&plan,20,40);
        assert(!s.reserved && !s.prepared && s.closed==s.isolated);
        if (!rc) assert(s.published==plan.target && !s.isolated);
        if (s.isolated) assert(rc==E7_UNCERTAIN);
        if (s.mutated) assert(s.published || s.isolated);
        if (mode==2 || gap) assert(!(s.called&(1u<<APPLY)));
        if (s.published==E7_SELECTED) assert(!gap && (s.match || s.mutated));
        if (s.published==E7_PREVIOUS) assert(!s.mutated && rc);
        if (i==14 && !gap) assert(!rc && s.published==plan.target);
        n++;
    }
    printf("PASS %u Z5II rev5 transactions with injected errors, policy reuse, drain gaps and rollback\n",n);
}
