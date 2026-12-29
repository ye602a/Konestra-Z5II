// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "z5_atomic.h"
#ifdef Z5_M3_SD
#include "fenestra_memory.h"
#include "fenestra_extensions.h"
#include "fenestra_module_bus.h"
#include "m2_base.h"
#include "m3_services.h"
#include "m3_status.h"
#include "bindings.h"

M3Power m3_power={
    .cache=&z5_power_cache,
    .read=z5_power_read_local,
#ifdef Z5_V052
    .users={[M3_POWER_USERS-1]={.owner=UINT64_MAX,.floor=11}},
#endif
};
static M3Files files;
enum { BUFFERS=M3_BUFFERS, OWNER_BYTES=16384, TOTAL_BYTES=M3_MEMORY_BYTES, TIMERS=4, QUEUE=2 };
typedef struct { uint64_t id; unsigned bytes; uint8_t *data; } Buffer;
typedef struct {
    Buffer buffers[BUFFERS];
    FxTimerInfo timers[TIMERS];
    _Atomic unsigned notified;
    unsigned attached;
} Client;
typedef struct {
    FxEndpointInfo info;
    FxModuleMessage queue[QUEUE];
    unsigned head,count;
} Endpoint;
static Client clients[Z5_MODULES];
static Endpoint endpoints[Z5_MODULES];
static uint64_t serial;
static unsigned allocated;
/* Last completed task sample for offline diagnostics. Never an admission input. */
volatile M3Pool z5_pool_sample;

static FxResult reply(FxServiceReply *a,const void *src,unsigned n) {
    memcpy(a->data,src,n);
    a->bytes=n;
    return FX_OK;
}
static void drop(Buffer *b) {
    allocated-=b->bytes;
    ((void (*)(void *))Z5_FREE)(b->data);
    *b=(Buffer){0};
}
static FxResult memory(Client *c,const FxServiceRequest *q,FxServiceReply *a) {
    uint64_t op=q->arg[2];
    unsigned used=0,count=0;
    Buffer *slot=NULL;
    for (unsigned i=0;i<BUFFERS;++i) {
        Buffer *b=c->buffers+i;
        if (!b->id) slot=b;
        else { ++count; used+=b->bytes; }
    }
    if (op==FX_MEMORY_QUERY) {
        if (q->bytes || q->arg[3]) return FX_ARGUMENT;
        FxMemoryInfo info={1,sizeof info,0x1eu|(1u<<FX_MEMORY_QUERY)|(1u<<FX_MEMORY_COPY_ALLOCATE),
                           BUFFERS,OWNER_BYTES,0,count,0};
        return reply(a,&info,sizeof info);
    }
    FxMemoryRequest r;
    if (q->bytes<sizeof r) return FX_ARGUMENT;
    memcpy(&r,q->data,sizeof r);
    if (op==FX_MEMORY_ALLOCATE || op==FX_MEMORY_COPY_ALLOCATE) {
        if (q->bytes!=sizeof r || r.handle || r.offset || !r.bytes || q->arg[3]>1) return FX_ARGUMENT;
        if (r.bytes>OWNER_BYTES) return FX_BOUNDS;
        if (!slot || r.bytes>OWNER_BYTES-used || r.bytes>TOTAL_BYTES-allocated ||
            serial==UINT64_MAX) return FX_BUDGET;
        /* Both forms are copy-only. Never expose a native address, even
         * for ALLOCATE. The pool selector cannot select the camera Heap. */
        uint8_t *p=z5_general(r.bytes,0);
        if (!p) return FX_BUDGET;
        memset(p,0,r.bytes);
        *slot=(Buffer){++serial,r.bytes,p};
        allocated+=r.bytes;
        a->value[0]=slot->id;
        a->value[2]=r.bytes;
        return FX_OK;
    }
    if (q->arg[3]) return FX_ARGUMENT;
    if (op!=FX_MEMORY_READ && op!=FX_MEMORY_WRITE && op!=FX_MEMORY_RELEASE) return FX_CAPABILITY;
    for (unsigned i=0;i<BUFFERS;++i) {
        Buffer *b=c->buffers+i;
        if (!r.handle || b->id!=r.handle) continue;
        if (op==FX_MEMORY_RELEASE) {
            if (q->bytes!=sizeof r || r.bytes || r.offset) return FX_ARGUMENT;
            drop(b);
            return FX_OK;
        }
        if (r.offset>b->bytes || r.bytes>b->bytes-r.offset || r.bytes>FX_SERVICE_BYTES) return FX_BOUNDS;
        if (op==FX_MEMORY_READ && q->bytes==sizeof r) return reply(a,b->data+r.offset,r.bytes);
        if (op!=FX_MEMORY_WRITE || q->bytes!=sizeof r+r.bytes) return FX_ARGUMENT;
        memcpy(b->data+r.offset,q->data+sizeof r,r.bytes);
        return FX_OK;
    }
    return FX_STALE;
}

static bool equal_name(const char *a,const char *b) {
    while (*a && *a==*b) { ++a; ++b; }
    return *a==*b;
}
static FxResult bus(unsigned owner,const FxServiceRequest *q,FxServiceReply *a) {
    uint64_t op=q->arg[2];
    if (q->arg[3]) return FX_ARGUMENT;
    if (op==FX_BUS_QUERY) {
        if (q->bytes) return FX_ARGUMENT;
        FxModuleBusInfo info={1,sizeof info,0x7e,Z5_MODULES,QUEUE,FX_BUS_BYTES,0};
        for (unsigned i=0;i<Z5_MODULES;++i) info.active+=endpoints[i].info.endpoint!=0;
        a->value[0]=1;
        return reply(a,&info,sizeof info);
    }
    if (op==FX_BUS_PUBLISH || op==FX_BUS_LOOKUP) {
        FxEndpointRequest r;
        if (q->bytes!=sizeof r) return FX_ARGUMENT;
        memcpy(&r,q->data,sizeof r);
        if (!fx_service_name(r.name,sizeof r.name,1) || !r.version || r.reserved) return FX_ARGUMENT;
        Endpoint *e=NULL;
        for (unsigned i=0;i<Z5_MODULES;++i) {
            FxEndpointInfo *p=&endpoints[i].info;
            if (p->version==r.version && equal_name(p->name,r.name)) e=&endpoints[i];
        }
        if (!e) {
            if (op==FX_BUS_LOOKUP) return FX_EMPTY;
            e=&endpoints[owner-1];
            if (e->info.endpoint || serial==UINT64_MAX) return FX_BUDGET;
            e->info=(FxEndpointInfo){.endpoint=++serial,.owner=owner,.generation=1,.version=r.version};
            memcpy(e->info.name,r.name,sizeof r.name);
        }
        if (op==FX_BUS_PUBLISH && e->info.owner!=owner) return FX_BUSY;
        a->value[0]=e->info.endpoint;
        a->value[1]=e->info.owner;
        a->value[2]=1;
        return FX_OK;
    }
    if (op!=FX_BUS_SEND && op!=FX_BUS_POLL && op!=FX_BUS_REMOVE) return FX_CAPABILITY;
    FxModuleMessage m;
    if (q->bytes!=sizeof m) return FX_ARGUMENT;
    memcpy(&m,q->data,sizeof m);
    for (unsigned i=0;i<Z5_MODULES;++i) {
        Endpoint *e=&endpoints[i];
        if (!m.endpoint || e->info.endpoint!=m.endpoint) continue;
        if (op==FX_BUS_SEND) {
            if (m.bytes>FX_BUS_BYTES || m.reserved) return FX_BOUNDS;
            if (e->count>=QUEUE) return FX_BUSY;
            m.sender=owner;
            m.generation=1;
            memset(m.data+m.bytes,0,FX_BUS_BYTES-m.bytes);
            e->queue[(e->head+e->count++)%QUEUE]=m;
            atomic_store(&clients[i].notified,1);
            return FX_OK;
        }
        if (e->info.owner!=owner) return FX_CAPABILITY;
        if (op==FX_BUS_REMOVE) { memset(e,0,sizeof *e); return FX_OK; }
        if (!e->count) return FX_EMPTY;
        --e->count;
        unsigned at=e->head;
        e->head=(at+1)%QUEUE;
        return reply(a,&e->queue[at],sizeof m);
    }
    return FX_STALE;
}

/* Only the owning task advances timers. Coalesce missed periods without
 * executing callbacks or spinning on a large elapsed interval. */
static bool pulse(Client *c,uint64_t now) {
    bool wake=false;
    for (unsigned i=0;i<TIMERS;++i) {
        FxTimerInfo *t=&c->timers[i];
        if (!t->armed || now<t->deadline_ms) continue;
        uint64_t n=t->period_ms ? 1+(now-t->deadline_ms)/t->period_ms : 1;
        t->expirations=n>UINT64_MAX-t->expirations ? UINT64_MAX : t->expirations+n;
        if (!t->period_ms || n>(UINT64_MAX-t->deadline_ms)/t->period_ms) t->armed=0;
        else t->deadline_ms+=n*t->period_ms;
        wake=true;
    }
    return wake;
}
bool m3_wake(unsigned index,uint64_t now) {
    Client *c=&clients[index];
    return pulse(c,now) || z5_take(&c->notified,0);
}
static FxResult timers(Client *c,const FxServiceRequest *q,FxServiceReply *a,uint64_t now) {
    uint64_t op=q->arg[2];
    if (op==FX_TIME_QUERY || op==FX_TIME_CREATE) {
        if (q->bytes || q->arg[3]) return FX_ARGUMENT;
        if (op==FX_TIME_QUERY) { a->value[0]=now; a->value[1]=1000; return FX_OK; }
        for (unsigned i=0;i<TIMERS;++i) if (!c->timers[i].token && serial!=UINT64_MAX) {
            a->value[0]=c->timers[i].token=++serial;
            return FX_OK;
        }
        return FX_BUDGET;
    }
    FxTimerRequest r={.token=q->arg[3]};
    if (op==FX_TIME_ARM) {
        if (q->bytes!=sizeof r || q->arg[3]) return FX_ARGUMENT;
        memcpy(&r,q->data,sizeof r);
        if (!r.deadline_ms) return FX_ARGUMENT;
    } else if (q->bytes) return FX_ARGUMENT;
    if (op>FX_TIME_RELEASE) return FX_CAPABILITY;
    if (pulse(c,now)) atomic_store(&c->notified,1);
    for (unsigned i=0;i<TIMERS;++i) {
        FxTimerInfo *t=&c->timers[i];
        if (!r.token || t->token!=r.token) continue;
        if (op==FX_TIME_ARM) *t=(FxTimerInfo){r.token,r.deadline_ms,r.period_ms,0,1,0};
        if (op==FX_TIME_CANCEL || op==FX_TIME_RELEASE) t->armed=0;
        reply(a,t,sizeof *t);
        if (op==FX_TIME_RELEASE) *t=(FxTimerInfo){0};
        return FX_OK;
    }
    return FX_STALE;
}

enum { MEMORY=1, BUS, TIME, SELF, POWER, POOL, FILES };
static FxResult detach(unsigned owner,unsigned kind) {
    Client *c=&clients[owner-1];
    if (!(c->attached&(1u<<kind))) return FX_OK;
    c->attached&=~(1u<<kind);
    if (kind==MEMORY) {
        for (unsigned i=0;i<BUFFERS;++i) if (c->buffers[i].id) drop(c->buffers+i);
    } else if (kind==BUS) memset(&endpoints[owner-1],0,sizeof(Endpoint));
    else if (kind==TIME) memset(c->timers,0,sizeof c->timers);
    else if (kind==POWER) m3_power_detach(&m3_power,owner);
    else if (kind==FILES) return m3_files_detach(&files,owner);
    return FX_OK;
}
FxResult m3_cleanup(unsigned owner) {
    if (!owner || owner>Z5_MODULES) return FX_ARGUMENT;
    if (!m3_lock(false)) return FX_IO;
    FxResult rc=FX_OK;
    for (unsigned k=MEMORY;k<FILES;++k) {
        FxResult r=detach(owner,k);
        if (r!=FX_OK) rc=r;
    }
    m3_unlock(false);
    if (clients[owner-1].attached&(1u<<FILES)) {
        if (!m3_lock(true)) return FX_IO;
        FxResult r=detach(owner,FILES);
        m3_unlock(true);
        if (r!=FX_OK) rc=r;
    }
    return rc;
}
static FxResult handle(FxPlatformOwner *o,unsigned kind,uint32_t op,uint64_t *cookie,
                       const FxServiceRequest *q,FxServiceReply *a,uint64_t now) {
    unsigned id=o->owner;
    Client *c=&clients[id-1];
    if (op==FX_RESOURCE_ATTACH) {
        if (c->attached&(1u<<kind)) return FX_BUSY;
        FxResult r=FX_OK;
        if (kind==FILES) {
            files.ops=m3_native_files;
            r=m3_files_attach(&files,id,o->capabilities,z5_packages[id-1].id,m3_media());
        } else if (kind==POWER) r=m3_power_attach(&m3_power,id);
        if (r==FX_OK) { c->attached|=1u<<kind; *cookie=id; }
        return r;
    }
    if (kind==FILES && !(c->attached&(1u<<FILES)) &&
        (op==FX_RESOURCE_DETACH || op==FX_RESOURCE_PANIC)) {
        *cookie=0;
        return FX_OK;
    }
    if (*cookie!=id || !(c->attached&(1u<<kind))) return FX_STALE;
    if (op==FX_RESOURCE_DETACH || op==FX_RESOURCE_PANIC) {
        *cookie=0;
        return detach(id,kind);
    }
    if (op!=FX_RESOURCE_CALL || !q || !a || q->bytes>FX_SERVICE_BYTES) return FX_ARGUMENT;
    if (kind==FILES) {
        FxResult r=m3_files_call(&files,id,q,a);
        if (r==FX_INTERRUPTED) c->attached&=~(1u<<FILES);
        return r;
    }
    if (kind==POOL) {
        if (q->arg[2]!=PORT_MEMORY_QUERY) return FX_CAPABILITY;
        if (q->bytes || q->arg[3]) return FX_ARGUMENT;
        M3Pool p;
        if (!m3_read_pool(0,&p)) return FX_IO;
        z5_pool_sample=p;
        PortMemoryInfo info=m3_loan_info(p);
        a->value[0]=p.total;
        a->value[1]=p.largest;
        a->value[2]=p.tail;
        return reply(a,&info,sizeof info);
    }
    if (kind==POWER) return m3_power_call(&m3_power,id,q,a);
    if (kind==MEMORY) return memory(c,q,a);
    if (kind==BUS) return bus(id,q,a);
    if (kind==TIME) return timers(c,q,a,now);
    if (q->bytes || q->arg[2] || q->arg[3]) return FX_ARGUMENT;
    FxModuleSelfInfo info={.abi=1,.bytes=sizeof info,.owner=id,.generation=o->generation,
        .purpose=o->kind,.entry_abi=o->module_entry_abi,.image_bytes=o->module_bytes,
        .capabilities=o->capabilities,.image=(uintptr_t)o->module_image};
    memcpy(info.target,o->platform->module_identity,32);
    return reply(a,&info,sizeof info);
}
FxResult m3_resource(FxPlatformOwner *o,const char *name,uint32_t op,uint64_t *cookie,
                     const FxServiceRequest *q,FxServiceReply *a,uint64_t now) {
    if (!o || !o->owner || o->owner>Z5_MODULES || o->generation!=1 || !cookie) return FX_STALE;
    unsigned kind=equal_name(name,"core.memory") ? MEMORY : equal_name(name,"core.services") ? BUS :
                  equal_name(name,"core.time") ? TIME : equal_name(name,"core.self") ? SELF :
                  equal_name(name,PORT_MEMORY_SERVICE) ? POOL :
                  equal_name(name,PORT_POWER_SERVICE) ? POWER : equal_name(name,M3_FILE_SERVICE) ? FILES : 0;
    unsigned required=FX_SDK_BINDING;
    if (kind==MEMORY) required|=FX_SDK_MEMORY;
    else if (kind==FILES) required|=FX_SDK_FILES;
    else if (kind!=BUS) required|=FX_SDK_QUERY;
    if (!kind || (o->capabilities&required)!=required) return FX_CAPABILITY;
    if (!m3_lock(kind==FILES)) return FX_BUSY;
    FxResult result=handle(o,kind,op,cookie,q,a,now);
    m3_unlock(kind==FILES);
    return result;
}
#endif
