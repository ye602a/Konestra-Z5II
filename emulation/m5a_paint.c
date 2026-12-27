// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// Synthetic icon draw requests in the anonymous guest. Use only after alias installation.
#include <stdint.h>
typedef struct {
    const void *src;
    unsigned n, color;
    unsigned char opt, pad[3];
    unsigned style, other, flags, clip[4];
} Params;
typedef void (*Draw)(unsigned,int,int,int,int,void *,const Params *,void *);
typedef struct {unsigned id, pad; uintptr_t decoded; uint16_t w,h; unsigned n,format,alpha;} Slot;
typedef int (*Query)(unsigned,Slot *);
void paint(unsigned id,int x,int y,int w,int h,void *p, const Params *args,void *extra) {
    Draw draw=(Draw)0x402fa424;
    draw(id,x,y,w,h,p,args,extra);
    uintptr_t alias=*(volatile uintptr_t *)0x401ff028;
    if (alias!=0x70000000 || !*(volatile unsigned *)(alias+0x800)) return;
    unsigned phase=*(volatile unsigned *)(alias+0x804);
    if (phase==1) return;
    unsigned offset=phase==2 ? 0xc00 : 0x900;
    volatile unsigned *log=(volatile unsigned *)(alias+offset);
    ++log[0];
    if (log[0]!=1 && log[0]%4) return;
    unsigned ids[]={0x1693,0x169f,0x16a0,0x16a1};
    for (unsigned i=0;i<4;i++) {
        Params req;
        for (unsigned j=0;j<sizeof req;j++) ((unsigned char *)&req)[j]=0;
        unsigned k=ids[i];
        ((void (*)(unsigned,unsigned *, const void **))0x40339164)(k,&req.n,&req.src);
        if (!req.src) continue;
        req.color=0xffffffffu;
        const unsigned char *src=req.src;
        unsigned width=src[17]*65536+src[18]*256+src[19];
        unsigned height=src[21]*65536+src[22]*256+src[23];
        draw(k,140+160*i,300,width,height,0,&req,0);
        Slot *slot=(Slot *)(alias+offset+32+32*i);
        log[i+1]=((Query)0x402fb5f0)(k,slot)?1:((Query)0x402fbbcc)(k,slot)?2:0;
    }
    if (!log[5] && log[1]==1 && log[2]==1 && log[3]==1 && log[4]==1)
        log[5]=*(volatile unsigned *)(alias+0x800);
}
