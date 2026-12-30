// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "grid_9_u82.h"
#include "../z5_atomic.h"
#define memcpy __builtin_memcpy
#ifdef HOST_TEST
extern const void *grid9_map(uintptr_t);
#else
#define grid9_map(va) ((const void *)(uintptr_t)(va))
#endif

static Grid9State *current;
static const uint16_t ctrl[2][9]={
    {0x3282,0x3283,0x328a,0x328b,0x3284,0x328c,0x3285,0x3286,0x328e},
    {0x3288,0x3289,0x328a,0x328b,0x3284,0x328c,0x328d,0x3286,0x328e}
};
static const uint16_t titles[]={0x6cd,0x6ce,0x706,0x707,0x6cf,0x708,0x6d0,0x6d1,0x709};
typedef uintptr_t (*Native)(uintptr_t,uintptr_t,uintptr_t);
#define CALL3(addr,a,b,c) ((Native)(uintptr_t)(addr))((uintptr_t)(a),(uintptr_t)(b),(uintptr_t)(c))

unsigned grid9_clamp(unsigned video,unsigned v) {
    return v<9 && ((video?0x16fu:0xd3u)&(1u<<v)) ? v:0;
}
static unsigned selected(Grid9State *g,unsigned m) {
    unsigned v=atomic_load(&g->selection[m]);
    return v<9?v:0;
}
uint32_t grid9_read(Grid9State *g,unsigned prop,unsigned stock) {
    if (!g->enabled || (prop!=0x02001801 && prop!=0x02001869)) return stock;
    return selected(g,prop==0x02001869);
}
uint32_t grid9_summary(Grid9State *g,Grid9Summary native,unsigned kind,const char *text,
                       unsigned slot,unsigned limit,uintptr_t widget) {
    if (g->enabled && kind==1 && limit==0x25 && (slot==0x3a || slot==0x3b)) {
        unsigned v=selected(g,slot==0x3b);
        const char *const *table=(const char *const *)(uintptr_t)((v==4||v==7)?0x429e4ec0:0x429e4f60);
        text=v?table[v-1]:(const char *)(uintptr_t)0x42a06e2e;
    }
    return native(kind,text,slot,limit,widget);
}
static Grid9Shadow *owned(V060NativePage *p,unsigned *video) {
    if (!current || !current->enabled || !p) return NULL;
    *video=(p->identity>>16)==0x21f;
    Grid9Shadow *s=&current->shadow[*video];
    return s->page==p && p->descriptor==(uintptr_t)&s->desc &&
           p->callbacks==(uintptr_t)s->callbacks ? s:NULL;
}
static uint32_t activate(uintptr_t ctx) {
    V060NativePage *p=*(V060NativePage **)ctx;
    unsigned m;
    Grid9Shadow *s=owned(p,&m);
    unsigned i=s?v060_page_row_index(p):9;
    if (i>=9 || s->rows[i].word[6]!=ctrl[m][i]) {
        *(uint32_t *)(ctx+12)=0x6e2;
        return 0;
    }
    current->selection[m]=i;
    z5_add(&current->revision,1);
    return 1;
}
uint32_t grid9_title(V060NativePage *p,uint32_t id) {
    unsigned m;
    Grid9Shadow *s=owned(p,&m);
    if (!s || (id!=0x8d3 && id!=0x8d4)) return 0;
    unsigned i=v060_page_row_index(p);
    if (i>=9 || s->rows[i].word[6]!=ctrl[m][i]) return 0;
    uintptr_t w=CALL3(0x403a71ac,id,&p->surface,0);
    if (w) (void)CALL3(0x40403228,w,titles[i],0);
    return 1;
}
static uint32_t populate(V060NativePage *p) {
    unsigned m;
    Grid9Shadow *s=owned(p,&m);
    if (!s) return 0;
    uintptr_t widgets[9];
    for (unsigned j=0;j<9;j++) {
        widgets[j]=CALL3(0x403a280c,p->unknown[2],1,j);
        if (!widgets[j]) return 0;
    }
    unsigned cid=ctrl[m][selected(current,m)];
    if (CALL3(0x403b89fc,0,0,0)!=1) (void)CALL3(0x403ba890,p,cid,0);
    (void)CALL3(0x403ba900,p,cid,1);
    for (unsigned j=0;j<9;j++) {
        if (j==8) {
            (void)CALL3(0x403ff600,0x42a06e71,0x3b,0x25);
            (void)CALL3(0x40402fc0,widgets[j],3,0x3b);
        }
        (void)CALL3(0x40402fe0,widgets[j],0,0);
    }
    uintptr_t preview=CALL3(0x403a71ac,0x8dd,&p->surface,0);
    if (preview) {
        (void)CALL3(0x40403030,preview,0x1000,0x22a);
        (void)CALL3(0x4052d690,p,preview,0);
    }
    return grid9_title(p,m?0x8d4:0x8d3);
}
bool grid9_publish(Grid9State *g,V060NativePage *photo,V060NativePage *video) {
    if (current) return current==g && g->enabled;
    const V060NativeRow *rows[2];
    for (unsigned m=0;m<2;m++) {
        V060NativePage *p=m?video:photo;
        if (!p || (p->identity>>16)!=(m?0x21fu:0x1ccu)) return false;
        Grid9Shadow *s=&g->shadow[m];
        s->page=p; s->old_descriptor=p->descriptor; s->old_callbacks=p->callbacks;
        s->top=p->selected; s->cursor=(uint16_t)p->tail;
        if (p->descriptor!=(m?0xa028bdae0ull:0xa028bc0f0ull) ||
            p->callbacks!=(m?0xa028f0088ull:0xa028eee68ull)) return false;
        memcpy(&s->desc,grid9_map(p->descriptor),sizeof s->desc);
        memcpy(s->callbacks,grid9_map(p->callbacks),sizeof s->callbacks);
        if (s->callbacks[0]!=(m?0x40532d18u:0x4052d5c0u) ||
            s->desc.d.count!=(m?7:5) || s->desc.d.rows!=(m?0x4394df7cu:0x4393b124u) ||
            s->desc.d.events!=(m?0x4394e0b0u:0x4393b200u)) return false;
        rows[m]=grid9_map(s->desc.d.rows);
        uintptr_t base=*(const uintptr_t *)grid9_map(s->desc.d.events);
        if (base!=(m?0x439c2f40u:0x4398c660u)) return false;
        memcpy(s->events,grid9_map(base),sizeof s->events);
        for (unsigned i=0;i<16;i++) if (i==5 || i==6 || i==11) {
            if ((uint32_t)s->events[i].event!=(i==5?0x2b2u:i==6?0x2b7u:0x2dau)) return false;
            s->events[i].callback=(uintptr_t)activate;
        }
        s->callbacks[0]=(uintptr_t)populate;
        s->desc.d.count=9;
        s->desc.d.rows=(uintptr_t)s->rows;
        s->desc.d.events=(uintptr_t)s->actions;
    }
    for (unsigned m=0;m<2;m++) {
        Grid9Shadow *s=&g->shadow[m];
        for (unsigned i=0;i<9;i++) {
            unsigned cid=ctrl[m][i],src=cid>=0x3288;
            s->rows[i]=rows[src][cid-(src?0x3288u:0x3282u)];
            if (s->rows[i].word[6]!=cid) return false;
            s->actions[i]=(uintptr_t)s->events;
        }
    }
    current=g;
    for (unsigned m=0;m<2;m++) {
        Grid9Shadow *s=&g->shadow[m];
        s->page->descriptor=(uintptr_t)&s->desc;
        s->page->callbacks=(uintptr_t)s->callbacks;
    }
    g->enabled=1;
    return true;
}
bool grid9_unpublish(Grid9State *g) {
    g->enabled=0;
    if (!current) return true;
    if (current!=g) return false;
    for (unsigned m=0;m<2;m++) {
        Grid9Shadow *s=&g->shadow[m];
        if (s->page->descriptor!=(uintptr_t)&s->desc ||
            s->page->callbacks!=(uintptr_t)s->callbacks) return false;
    }
    for (unsigned m=0;m<2;m++) {
        Grid9Shadow *s=&g->shadow[m];
        s->page->callbacks=s->old_callbacks;
        s->page->descriptor=s->old_descriptor;
        s->page->selected=s->top;
        s->page->tail=(s->page->tail&~UINT64_C(65535))|s->cursor;
        g->selection[m]=grid9_clamp(m,selected(g,m));
    }
    current=NULL;
    return true;
}
