// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* C120 shortcut controller. The original object is shared, including its
 * +0 callback and last registered slot. Publish a complete immutable clone
 * per atomic pointer switch. Nothing in this file edits a Nikon PC row. */
#ifndef PC_ORIGINAL
#define PC_ORIGINAL UINT64_C(0xa02848360)
#define PC_TABLE ((_Atomic uintptr_t *)UINT64_C(0xa0345fd38))
#define PC_CURRENT UX_U(0xa0345fe58ull)
#define PC_CONTEXT UX_U(0xa0346cb24ull)
#define PC_KEY UX_U(0xa02848410ull)
#define PC_PRIMARY UINT64_C(0xa0346cd48)
#define PC_AUX UINT64_C(0xa0346ccd8)
#define PC_OBJECTS UINT64_C(0xa028321d0)
#endif
typedef void (*PcVoid)(void);
typedef void (*PcOne)(unsigned);
typedef void (*PcPair)(unsigned,unsigned);
typedef void (*PcPtr)(uintptr_t);
typedef void (*PcLink)(uintptr_t,uintptr_t);
static uintptr_t pc_proxy[10];
static const uintptr_t pc_native[10]={
    0x40415210,33,0x404b6940,0x404b6944,0x404b7610,0x404b7854,
    0x404b910c,0x404b99f4,0x404b9ba0,0x404b9ba4
};
static struct {
    _Atomic unsigned armed,slot;
    unsigned row,prior_context;
    unsigned failed_idx, staged_idx;
} film_ui __attribute__((used));
extern bool film_labels(unsigned d,unsigned row,const char *name);
static bool pc_live(void) {
    return film_enabled && ux_live() && !(atomic_load(&settings)&M3_SAFE) &&
           !zsp_log.revoked && ux.valid && em.count;
}
/* 403A2628 loops forever on exhaustion. Both panels share this native
 * widget arena. Count free entries while holding the GUI mutex. */
static bool pc_capacity(void) {
    unsigned need=2*FILM_WIDGETS,n=UX_H(PC_OBJECTS);
    uintptr_t used=UX_Q(PC_OBJECTS+16);
    if (!used || z5_pool_remaining()<P0_FLOOR+65536u) return false;
    while (n) if (!UX_B(used+(--n)) && !--need) return true;
    return false;
}

/* Use the C120 window pair, not the strip constructor: 404BE32C would
 * select a native PC even before the first key. Pool owns every child
 * through its destructor. No raw vg* calls and no global dynamic slots. */
static void pc_paint(void) {
    if (PC_CONTEXT) {
        FN(0x40483b34,PcVoid)();
        FN(0x40487750,PcVoid)();
    } else {
        FN(0x40434a70,PcVoid)();
        FN(0x40424404,PcVoid)();
    }
    FN(0x404bcd48,PcVoid)();
    if (PC_CONTEXT) FN(0x4048750c,PcVoid)();
    else FN(0x4041ff0c,PcVoid)();
}
static void pc_draw(bool first) {
    unsigned d=film_draft;
    if (!d || !film_labels(d,film_ui.row,em.title[d&31])) return;
    for (unsigned aux=0;aux<2;aux++) {
        uintptr_t view=aux ? PC_AUX:PC_PRIMARY;
        uintptr_t pool=UX_Q(view+0x48),root=UX_Q(view+0x18);
        if (!pool || !root) return; /* M-03: guard partial 0x404be724 failure */
        for (unsigned i=0;i<FILM_WIDGETS;i++) {
            uintptr_t w=FN(0x403a280c,uintptr_t (*)(uintptr_t,unsigned,unsigned))(pool,0,i);
            if (!w) return;
            unsigned id=V060_LABEL_ROW+FILM_LABEL+i;
            bool value=i>=FILM_LINES;
            unsigned line=value ? i-FILM_LINES+1:i;
            bool active=line==film_ui.row+1;
            /* Native inline RGBA pairs, with the LCD and EVF sharing a 720x480 layout. */
            UX_U(w+0x2c)=UX_U(w+0x34)=2;
            UX_U(w+0x30)=active || !line ? 0xffdc47ff:line==FILM_LINES-1 ? 0xcccfd3ff:0xffffffff;
            UX_U(w+0x38)=active ? 0x423718f0:!line ? 0x0d0e10f8:0x15171be0;
            if (first) {
                UX_U(w)=0x7ea0u+i;
                UX_U(w+8)=id;
                UX_U(w+12)=2;
                unsigned x=aux ? 280:0,y=(aux ? 240:0)+12+line*50;
                unsigned right=(!line || line>=FILM_ROWS || value) ? 696:348;
                UX_U(w+16)=UX_U(w+0xc0)=x+(value ? 348:24)+(y<<16);
                UX_U(w+20)=UX_U(w+0xc4)=x+right+((y+47)<<16);
                UX_B(w+0x28)=UX_B(w+0x3c)=1;
                UX_Q(w+0x40)=root;
                FN(0x403fe724,PcPtr)(w);
                FN(0x403fd6f8,PcLink)(root,w);
            } else FN(0x403fe43c,void (*)(uintptr_t,unsigned,unsigned))(w,id,2);
            FN(0x403fe62c,void (*)(uintptr_t,unsigned,unsigned))(w,1,0xff);
        }
    }
    pc_paint();
}
static bool pc_swap(unsigned slot,uintptr_t from,uintptr_t to) {
    return atomic_load(&PC_TABLE[slot])==to || z5_compare64(&PC_TABLE[slot],&from,to);
}
static void pc_close_ex(bool keep_draft) {
    if (!atomic_load(&film_ui.slot)) { FN(0x404b7610,PcVoid)(); return; }
    if (!keep_draft) film_draft=0;
    else atomic_store(&film_draft, atomic_load(&film_draft) & ~(unsigned)FILM_OPEN);
    atomic_store(&film_ui.slot,0);
    FN(0x404bce4c,PcVoid)();
    PC_CONTEXT=film_ui.prior_context;
    if (!atomic_load(&film_ui.armed)) {
        uintptr_t p=(uintptr_t)pc_proxy;
        (void)pc_swap(2,p,PC_ORIGINAL);
        (void)pc_swap(33,p,PC_ORIGINAL);
    }
}
static void pc_close(void) {
    /* L-01: real C120 EXIT (0x4046FE98) calls pc_proxy[4] == pc_close() right after
     * FILM_APPLY triggers 0x40415210. Preserve film_draft (minus FILM_OPEN) while
     * UX_ACT_FILM_SAVE is in flight and the controller remains armed. */
    pc_close_ex(atomic_load(&film_ui.armed) && ux_pending()==UX_ACT_FILM_SAVE+1u);
}
/* H-04: terminal shutdown fallback when APPLV stops dispatching pc_refresh(). */
static void pc_force_close_shutdown(void) {
    uintptr_t p=(uintptr_t)pc_proxy;
    atomic_store(&film_ui.armed,0);
    film_draft=0;
    film_ui.failed_idx=film_ui.staged_idx=0;
    (void)pc_swap(2,p,PC_ORIGINAL);
    (void)pc_swap(33,p,PC_ORIGINAL);
    atomic_store(&film_ui.slot,0);
}
static void pc_open(void) {
    unsigned s=PC_CURRENT;
    if (film_ui.slot) return;
    if (!film_ui.armed || !pc_live() || ux_pending() || (s!=2 && s!=33) ||
        PC_TABLE[s]!=(uintptr_t)pc_proxy || UX_U(UX_PC_STATE) || PC_KEY!=0xf3 ||
        UX_Q(PC_PRIMARY+0x48) || UX_Q(PC_AUX+0x48) ||
        !pc_capacity() || !film_labels(0,0,NULL)) {
        FN(0x404b6944,PcVoid)();
        return;
    }
    uintptr_t page=FN(0x403e68ac,uintptr_t (*)(unsigned,unsigned))(s==2 ? 5:4,0x67a);
    FN(0x403e6e0c,void (*)(uintptr_t *))(&page);
    film_ui.prior_context=PC_CONTEXT;
    PC_CONTEXT=s==2 ? 0:2;
    FN(0x403ee718,PcVoid)();
    FN(0x40394888,PcVoid)();
    FN(0x403b88b8,PcVoid)();
    if (!PC_CONTEXT) FN(0x403fd2e8,PcPair)(0xff,1);
    FN(0x404be724,PcVoid)();
    film_ui.row=0;
    film_ui.slot=s;
    film_draft=film_snapshot(ux_options(),ux_mode(),v60.policy);
    pc_draw(true);
}
static void pc_dismiss_ex(unsigned request,bool keep_draft) {
    if (!keep_draft) film_draft=0;
    else atomic_store(&film_draft, atomic_load(&film_draft) & ~(unsigned)FILM_OPEN);
    /* The same parent request as C120's half-release path 404BA1F0.
     * If the page has already gone away do not close its successor. */
    if (film_ui.slot==PC_CURRENT)
        FN(0x40415210,PcPair)(4,PC_CONTEXT ? 0x108000:request);
    if (film_ui.slot) pc_close_ex(keep_draft);
}
static void pc_dismiss(unsigned request) { pc_dismiss_ex(request,false); }
static void pc_event(unsigned event) {
    if (!atomic_load(&film_ui.slot)) { FN(0x404b7854,PcOne)(event); return; }
    unsigned d=film_draft;
    if (!atomic_load(&film_ui.armed) || !pc_live()) { pc_dismiss(0x100000); return; }
    switch (film_input(&d,&film_ui.row,em.count,event)) {
    case FILM_EDIT:
        if ((d&31)!=(film_draft&31)) film_ui.failed_idx=0;
        film_draft=d;
        pc_draw(false);
        return;
    case FILM_ESCAPE:
        pc_close();
        FN(0x404b6944,PcVoid)();
        return;
    case FILM_APPLY:
        /* L-01: keep film_draft alive (minus FILM_OPEN) until ux_tick() publishes em.options
         * so LiveView does not flash back to the previous stock for <=250 ms. */
        film_commit=d;
        if (!ux_request(UX_ACT_FILM_SAVE)) return;
        pc_dismiss_ex(0x100000,true);
        return;
    case FILM_CANCEL:
        pc_dismiss(0x100000);
        return;
    case FILM_PASS:
        if (FN(0x404adcb4,unsigned (*)(unsigned))(event)) {
            pc_dismiss(0x100000);
        }
        return;
    }
}
static void pc_action(unsigned a,unsigned b) {
    if (!film_ui.slot) { FN(0x404b910c,PcPair)(a,b); return; }
    if (a!=6 && a!=9 && a!=10) pc_dismiss(0x100000);
}
static void pc_refresh(void) {
    if (!atomic_load(&film_ui.slot)) { FN(0x404b99f4,PcVoid)(); return; }
    if (!atomic_load(&film_ui.armed) || !pc_live()) pc_dismiss(0x100000);
    else pc_paint();
}
static void pc_cancel(void) {
    if (film_ui.slot) pc_dismiss(0x100000);
    else FN(0x404b9ba4,PcVoid)();
}
/* Under the GUI mutex. Leave a replacement owner alone. The Core retains
 * the RX mapping and BSS for this boot, even after SysC 27. A late caller
 * which has already fetched the proxy can still reach native callbacks. */
static void pc_install(bool enable) {
    uintptr_t p=(uintptr_t)pc_proxy;
    if (enable && !memcmp((const void *)PC_ORIGINAL,pc_native,sizeof pc_native)) {
        if (!pc_proxy[0]) {
            memcpy(pc_proxy,pc_native,sizeof pc_proxy);
            pc_proxy[3]=(uintptr_t)pc_open;
            pc_proxy[4]=(uintptr_t)pc_close;
            pc_proxy[5]=(uintptr_t)pc_event;
            pc_proxy[6]=(uintptr_t)pc_action;
            pc_proxy[7]=(uintptr_t)pc_refresh;
            pc_proxy[9]=(uintptr_t)pc_cancel;
        }
        if (pc_swap(2,PC_ORIGINAL,p) && pc_swap(33,PC_ORIGINAL,p)) {
            film_ui.armed=1;
            return;
        }
    }
    atomic_store(&film_ui.armed,0);
    film_draft=0;
    film_ui.failed_idx=film_ui.staged_idx=0;
    /* Never call Nikon GUI teardown (0x40415210 / 0x404bce4c) from flush_task:
     * poke APPLV's own update event flag (bit 4, same as timer 40479774) so
     * the GUI task runs pc_refresh() -> pc_dismiss() -> pc_close() on its own
     * thread and restores PC_TABLE cleanly. */
    if (!atomic_load(&film_ui.slot)) {
        (void)pc_swap(2,p,PC_ORIGINAL);
        (void)pc_swap(33,p,PC_ORIGINAL);
    } else {
        uintptr_t ev=FN(0x403e6b9c,uintptr_t (*)(void))();
        if (ev && *(const volatile uintptr_t *)ev)
            FN(0x403e6c68,void (*)(uintptr_t,unsigned))(ev,4u);
    }
}
static void pc_tick(void) {
    bool on=pc_live();
    if (on!=!!film_ui.armed || (on && (PC_TABLE[2]!=(uintptr_t)pc_proxy ||
                                        PC_TABLE[33]!=(uintptr_t)pc_proxy))) {
        v60_gui_lock();
        pc_install(on && pc_live());
        v60_gui_unlock();
    }
    unsigned d=film_draft;
    unsigned index=d&31;
    if (!d) { film_ui.failed_idx=film_ui.staged_idx=0; return; }
    if (!(d&FILM_ON) || film_ready==index+1 || index==(ux_options()&31) ||
        film_ui.failed_idx==index+1 || !ticket()) return;
    /* M-03: reuse em_stage.table if a prior tick loaded it while af_preview_refs was busy. */
    bool loaded=(film_ui.staged_idx==index+1);
    if (!loaded) {
        if (!m3_lock(true)) return;
        loaded=em_demand_load(index);
        m3_unlock(true);
        if (!loaded) { film_ui.failed_idx=index+1; return; }
        film_ui.staged_idx=index+1;
    }
    if (loaded && d==film_draft && ticket()) {
        em_writer=1;
        if (!af_preview_refs) {
            film_table=em_stage.table;
            film_ready=index+1;
            film_ui.staged_idx=0;
        }
        em_writer=0;
    }
}
