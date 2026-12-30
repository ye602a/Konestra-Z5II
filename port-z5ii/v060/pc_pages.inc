// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
typedef struct {
    C120Descriptor desc;
    V060NativeRow rows[54];
    uintptr_t actions[54];
    V060NativeEvent events[16];
    uint16_t top, cursor;
    bool installed;
} PcPage;
static PcPage pc_pages[2];

static bool v060_pc_owned(unsigned m) {
    return m<2 && pc_pages[m].installed &&
           UX_Q(scenes[m].page+80)==(uintptr_t)&pc_pages[m].desc;
}
static uint32_t pc_open(uintptr_t ctx) {
    uintptr_t page=UX_Q(ctx);
    unsigned m=page==scenes[1].page;
    unsigned event=UX_U(ctx+8);
    UX_U(ctx+12)=0x6e2;
    if (page!=scenes[m].page || !ux_live() || !v060_e1_is_armed() || !v060_pc_owned(m) ||
        UX_H(page+50)+UX_H(page+88)!=3u+m || (event!=0x2b2 && event!=0x2cb && event!=0x2da))
        return 0;
    if (event==0x2da) {
        UX_U(ctx+12)=0x6e3;
        FN(m?0x40579df0:0x40615600,void (*)(uintptr_t))(ctx);
        UX_U(ctx+12)=0x6e2;
    }
    return v060_enter_color(ctx);
}
static uintptr_t pc_q(unsigned m) { return m?0xa028325b0ull:0xa02832270ull; }
static unsigned pc_original(unsigned i) { return i==3?12:i>=4 && i<=12?i-1:i; }
static bool pc_q_valid(unsigned m,bool installed) {
    for (unsigned i=0;i<49;i++)
        if (UX_U(pc_q(m)+16*i+4)!=50*m+(installed?pc_original(i):i)) return false;
    return true;
}
static void pc_move_q(unsigned m,bool install) {
    /* Rotate live records, so changes in presence and user visibility survive. */
    uint8_t (*q)[16]=(void *)pc_q(m);
    uint8_t saved[16];
    unsigned from=install?12:3,to=install?3:12;
    memcpy(saved,q[from],16);
    for (unsigned i=from;i!=to;) {
        unsigned next=install?i-1:i+1;
        memcpy(q[i],q[next],16);
        i=next;
    }
    memcpy(q[to],saved,16);
}
static bool pc_prepare(unsigned m) {
    const UxScene *s=&scenes[m];
    PcPage *b=&pc_pages[m];
    if (UX_Q(s->page+80)!=s->desc || UX_Q(s->desc+16)!=s->rows || UX_H(s->desc+32)!=s->n ||
        UX_Q(s->desc+24)!=(m?0x43aa5a18u:0x43c998b8u)) return false;
    unsigned to=3+m,from=13+m;
    memcpy(&b->desc,(void *)s->desc,sizeof b->desc);
    const V060NativeRow *rows=(void *)s->rows;
    const uintptr_t *actions=(void *)b->desc.d.events;
    if (actions[from]!=(m?0x43af40c0u:0x43d10d30u) || rows[from].word[0]!=0x552 ||
        rows[from].word[6]!=(m?0x2efdu:0x2b4fu) || rows[to-1].word[0]!=0x356 ||
        rows[to-1].word[6]!=(m?0x2d7au:0x29a1u)) return false;
    for (unsigned i=0;i<s->n;i++) {
        unsigned j=i==to?from:i>to && i<=from?i-1:i;
        b->rows[i]=rows[j];
        b->actions[i]=actions[j];
    }
    memcpy(b->events,(void *)actions[from],sizeof b->events);
    unsigned hits=0;
    for (unsigned i=0;i<16;i++) {
        unsigned event=(unsigned)b->events[i].event;
        if (event==0x2b2 || event==0x2cb || event==0x2da) {
            b->events[i].callback=(uintptr_t)pc_open;
            b->events[i].next=0x6e2;
            hits++;
        }
    }
    b->rows[to].word[0]=V060_E1_LABEL;
    b->actions[to]=(uintptr_t)b->events;
    b->desc.d.rows=(uintptr_t)b->rows;
    b->desc.d.events=(uintptr_t)b->actions;
    b->top=UX_H(s->page+50); b->cursor=UX_H(s->page+88);
    return hits==3;
}
static bool v060_pc_switch(bool on) {
    if (pc_pages[0].installed==on) return true;
    for (unsigned m=0;m<2;m++) {
        if (on?!pc_prepare(m):!v060_pc_owned(m)) return false;
        if (!pc_q_valid(m,!on)) return false;
    }
    for (unsigned m=0;m<2;m++) {
        PcPage *b=&pc_pages[m];
        const UxScene *s=&scenes[m];
        pc_move_q(m,on);
        UX_Q(s->page+80)=on?(uintptr_t)&b->desc:s->desc;
        if (!on) { UX_H(s->page+50)=b->top; UX_H(s->page+88)=b->cursor; }
        b->installed=on;
    }
    return true;
}
