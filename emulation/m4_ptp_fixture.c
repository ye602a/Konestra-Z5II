// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* Anonymous guest-only PTP transport, never linked into the NOR profile.
 * Run the actual descriptor check and exec on the bootstrap worker stack. */
#include <stdint.h>
#include "../port-z5ii/m4.h"
#define CONTROL (*(volatile uintptr_t *)0x401ff028)
#define RESULT ((volatile uint32_t *)(CONTROL+0x800))
#define BUFFER (*(volatile uintptr_t *)(CONTROL+0x7f8))
typedef struct { uint32_t length; uint16_t type, opcode; uint32_t tid, p1; } Request;
typedef struct { uint64_t header[5]; int (*check)(void *,Request *), (*exec)(void *,Request *); } Descriptor;

__asm__(".section .fixture,\"ax\"\n"
        ".global vectors\nvectors:\n"
        "b probe\nb buffer\nb capacity\nb send_data\nb response\n.previous");
void *buffer(void) { return (void *)BUFFER; }
uint32_t capacity(void) { return 4096; }
int send_data(Request *r,uint32_t *p,unsigned n,unsigned mode) {
    if (p!=buffer() || n!=4096 || mode!=UINT32_MAX || r->tid>=5) return 0;
    volatile uint32_t *out=RESULT+6*r->tid;
    out[0]=p[0];
    out[1]=p[1];
    out[2]=p[2];
    out[3]=p[3];
    unsigned leaked=0;
    for (unsigned j=0;j<1024;j++) {
        if (p[0]==0x33424b46u ?
            ((j>=50 && j<52) || (j>=96 && j<256) || j>=512) : j>=466) leaked|=p[j];
    }
    out[4]=leaked;
    return 1;
}
void response(Request *r,unsigned status,unsigned n,void *data,unsigned mode) {
    if (r->tid<5 && !n && !data && !mode) RESULT[6*r->tid+5]=status;
}
static void already_exclusive(void) {}
void probe(uintptr_t alias) {
    /* Request supervisor stop before the handoff, with no filesystem or
     * allocation callbacks available. No other M4 poller is active yet. */
    M4Inputs stop={.alias=alias,.stop=1,.no_io=already_exclusive};
    M4Status status;
    ((unsigned (*)(M4Inputs *,M4Status *))0x401d0000)(&stop,&status);
    ((void (*)(uintptr_t))ORIGINAL)(alias);
    Descriptor *d=((Descriptor *(*)(unsigned,unsigned))0x40803f68)(0x94f0,1);
    uint32_t words[1024];
    BUFFER=(uintptr_t)words;
    unsigned params[]={0x46583130,0,0x46583131,0x464b4233,0x464b5344};
    for (unsigned i=0;i<5;++i) {
        Request r={16,1,0x94f0,i,params[i]};
        if (!d || !d->check(d,&r) || !d->exec(d,&r)) break;
    }
    BUFFER=0;
}
