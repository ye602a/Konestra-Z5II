// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* Native APPMENU owns all scene, row and desktop changes. No property
 * writes, no editing the user's display mask or processed RAW originals. */
typedef struct {
    uintptr_t page,dispatch,init,desc,rows;
    unsigned n,first,count,standard;
} UxScene;
static const UxScene scenes[]={
    {0xa028fbee0ull,0xa028eb6a0ull,0x405fa9e8,0xa028d1950ull,0x43c98f98,53,11,21,1},
    {0xa02901280ull,0xa028ed838ull,0x405818a0,0xa028c43e0ull,0x43aa50d0,54,12,21,2},
    {0xa0290d1c0ull,0xa028f3080ull,0x405608f8,0xa028bf1b0ull,0x43a14588,50,12,20,2},
};
#define UX_Q(a) (*(uintptr_t *)(uintptr_t)(a))
#define UX_U(a) (*(uint32_t *)(uintptr_t)(a))
#define UX_H(a) (*(uint16_t *)(uintptr_t)(a))
#define UX_B(a) (*(uint8_t *)(uintptr_t)(a))
static unsigned ux_control(const UxScene *s,unsigned row) {
    return UX_U(s->rows+44*row+24);
}
static bool ux_scene_valid(const UxScene *s) {
#ifdef Z5_V060
    if (v060_pc_owned((unsigned)(s-scenes))) return true;
#endif
    return UX_Q(s->page+80)==s->desc && UX_Q(s->desc+16)==s->rows &&
        UX_H(s->desc+32)==s->n && UX_Q(s->dispatch)==s->init;
}
/* APPMENU owns native row construction. A second, non-blocking gate
 * protects the projection from the independent supervisor. 0 = available,
 * 1 = writer owns the state, 2 = terminal. Never spin in a GUI callback. */
static bool ux_pc_enter(void) {
    unsigned free=0;
    return z5_compare32(&ux.pc_guard,&free,1);
}
static void ux_pc_leave(void) { atomic_store_explicit(&ux.pc_guard,0,memory_order_release); }
static void ux_scene_locked(unsigned idx,uintptr_t ctx) {
    if (idx>=3 || ctx!=scenes[idx].page || !ux_scene_valid(&scenes[idx])) return;
    const UxScene *s=&scenes[idx];
    unsigned selected=(unsigned)UX_H(ctx+50)+UX_H(ctx+88);
    if (selected>=s->n) return;
    bool enabled=ux_live() && (ux_mode()&UX_HIDE);
#ifdef Z5_V060
    if (v060_pc_owned(idx)) selected=selected==3+idx?13+idx:
        selected>3+idx && selected<=13+idx?selected-1:selected;
#endif
    bool replace=selected>=s->first && selected<s->first+s->count;
#ifdef Z5_V060
    if (v060_pc_owned(idx) && selected==13+idx) replace=false;
#endif
    uint8_t *mask=(uint8_t *)0xa0340fe00ull;
    unsigned target=ux_control(s,s->standard);
    if (target<0x27f2 || target>0x4b0a ||
        (enabled && replace && mask[target-0x27f2])) return;
    uint32_t ids[21],n=0,owned=0;
    for (unsigned i=0;i<s->count;i++) {
        unsigned id=ux_control(s,s->first+i);
        if (id<0x27f2 || id>0x4b0a) return;
#ifdef Z5_V060
        /* E1 dedicated Picture Control (Morning, ctrl 0x2B4F/0x2EFD) stays visible under UX_HIDE */
        if ((id==0x2b4fu || id==0x2efdu) && v060_e1_is_armed()) continue;
#endif
        if (enabled ? !mask[id-0x27f2] : !!(ux.hidden[idx]&(1u<<i))) {
            ids[n++]=id;
            owned|=1u<<i;
        }
    }
    if (n) FN(0x403bcd58,void (*)(uintptr_t,const uint32_t *,unsigned,unsigned))(ctx,ids,n,!enabled);
    ux.hidden[idx]=enabled ? ux.hidden[idx]|owned:0;
    if (enabled && replace) {
        typedef void (*Mark)(uintptr_t,unsigned,unsigned);
        FN(0x403ba900,Mark)(ctx,ux_control(s,selected),0);
        FN(0x403ba900,Mark)(ctx,target,1);
        FN(0x403ba890,void (*)(uintptr_t,unsigned))(ctx,target);
    }
}
__attribute__((noinline)) void ux_apply_scene(unsigned idx,uintptr_t ctx) {
    if (!ux_pc_enter()) return;
    if (ux_live()) ux_scene_locked(idx,ctx);
    ux_pc_leave();
}
typedef uintptr_t (*SceneFn)(uintptr_t,uintptr_t,uintptr_t,uintptr_t);
static uintptr_t ux_init(unsigned idx,uintptr_t ctx,uintptr_t b,uintptr_t c,uintptr_t d) {
    const UxScene *s=&scenes[idx];
    /* A fresh native pass defines availability. Never resurrect an item
     * which was hidden by the native pass (including RAW/HLG pruning). */
    if (!ux_pc_enter()) return FN(s->init,SceneFn)(ctx,b,c,d);
    if (ctx==s->page && ux.hidden[idx]) {
        uint32_t ids[21],n=0;
        for (unsigned i=0;i<s->count;i++) if (ux.hidden[idx]&(1u<<i))
            ids[n++]=ux_control(s,s->first+i);
        if (ux_scene_valid(s))
            FN(0x403bcd58,void (*)(uintptr_t,const uint32_t *,unsigned,unsigned))(ctx,ids,n,1);
        ux.hidden[idx]=0;
    }
    ux_pc_leave();
    uintptr_t result=FN(s->init,SceneFn)(ctx,b,c,d);
    if (ux_live() && (ux_mode()&UX_HIDE)) ux_apply_scene(idx,ctx);
    return result;
}
#define UX_SCENE(index) \
static uintptr_t ux_scene_##index(uintptr_t ctx,uintptr_t b,uintptr_t c,uintptr_t d) { \
    return ux_init(index,ctx,b,c,d); \
}
UX_SCENE(0)
UX_SCENE(1)
UX_SCENE(2)
static const SceneFn ux_scene[]={ux_scene_0,ux_scene_1,ux_scene_2};

static const uintptr_t panel_desc[]={0xa028e3148ull,0xa028e3198ull,0xa028e3228ull,0xa028e3278ull};
#define UX_ROWS_BASE 0xa028e2898ull
#define UX_PC_STATE 0xa0346cb20ull
#define UX_PC_CACHE 0xa0346cb38ull
#define UX_MODEL 0xa03416d48ull
static void ux_panel_restore(void) {
    if (!ux.projected) return;
    for (unsigned i=0;i<4;i++) {
        uintptr_t d=panel_desc[i];
        if (UX_Q(d+16)==(uintptr_t)ux.compact && UX_H(d+32)==ux.projected) {
            UX_Q(d+16)=UX_ROWS_BASE;
            UX_H(d+32)=49;
        }
    }
    ux.projected=0;
    UX_B(UX_PC_CACHE+0x168)=0;
}
static void ux_unproject(void) {
    ux_panel_restore();
    if (ux.model) {
        for (unsigned i=11;i<=30;i++)
            if (ux.visible[i] && UX_B(ux.model+16*i+10)) UX_B(ux.model+16*i+11)=1;
        ux.model=0;
    }
}
/* Called only from publication and retirement under the native GUI mutex. */
void ux_gui_attach(void) {
    for (unsigned i=0;i<3;i++) {
        const UxScene *s=&scenes[i];
        _Atomic uintptr_t *cb=(_Atomic uintptr_t *)(s->page+40);
        if (!ux_scene_valid(s) || atomic_load(cb)!=s->dispatch) continue;
        memcpy(ux.callbacks[i],(const void *)s->dispatch,sizeof ux.callbacks[i]);
        ux.callbacks[i][0]=(uintptr_t)ux_scene[i];
        atomic_store(cb,(uintptr_t)ux.callbacks[i]);
        z5_or(&ux.scene_mask,1u<<i);
    }
}
/* APPMENU, outside a PC scene. Restore only the entries this session
 * removed, leaving the native HLG/RAW and personal availability intact. */
static void ux_reset_visibility(void) {
    ux_unproject();
    for (unsigned i=0;i<3;i++) {
        const UxScene *s=&scenes[i];
        for (unsigned j=0;j<s->count;j++) if (ux.hidden[i]&(1u<<j)) {
            unsigned id=ux_control(s,s->first+j);
            if (id>=0x27f2 && id<=0x4b0a) UX_B(0xa0340fe00ull+id-0x27f2)=0;
        }
        ux.hidden[i]=0;
    }
}
void ux_gui_refresh(void) {
    if (!(ux_mode()&UX_HIDE) && ux_pc_enter()) {
        if (ux_live()) ux_reset_visibility();
        ux_pc_leave();
    }
    z5_add(&ux.draws,1);
}
bool ux_pc_busy(uintptr_t page) {
    for (unsigned i=0;i<3;i++) if (page==scenes[i].page) return true;
    return UX_U(UX_PC_STATE)==1;
}
/* The GUI mutex stabilizes the current page and native stack. Recheck
 * every projection under the writer gate, including before first Setup. */
bool ux_gui_detach(bool root) {
    if (atomic_load(&ux.pc_guard)==2) return true;
    if (!ux_pc_enter()) return false;
    if (UX_U(UX_PC_STATE)==1 || (!root && (ux.projected || ux.model ||
        ux.hidden[0] || ux.hidden[1] || ux.hidden[2]))) {
        ux_pc_leave();
        return false;
    }
    ux_reset_visibility();
    for (unsigned i=0;i<3;i++) {
        const UxScene *s=&scenes[i];
        _Atomic uintptr_t *cb=(_Atomic uintptr_t *)(s->page+40);
        if (atomic_load(cb)==(uintptr_t)ux.callbacks[i]) atomic_store(cb,s->dispatch);
    }
    ux.scene_mask=0;
    atomic_store_explicit(&ux.pc_guard,2,memory_order_release);
    return true;
}
/* U60 exit, after native visibility for ALL 49 rows. This lets us
 * decline the entire projection if Standard was excluded by the user. */
static void ux_project_locked(uintptr_t *x,unsigned site,bool enabled) {
    uintptr_t q=x[site==4 ? 19:0];
    if (q!=UX_MODEL) return;
    uintptr_t model=UX_Q(q);
    /* SysC may close the gate before the last frame of an existing
     * panel. Until the GUI reaches its root, preserve the exact visible
     * set paired with compact, including native unavailable rows. */
    if (!enabled && !ux_live() && ux.projected && ux.model==model && UX_U(q+8)==49) {
        if (site==4) {
            for (unsigned i=0;i<49;i++)
                UX_B(model+16*i+11)=i>=11 && i<=30 ? 0:ux.visible[i];
            z5_add(&ux.pc_held,1);
            return;
        }
        enabled=true;
    }
    if (site==4) {
        ux_panel_restore();
        ux.model=0;
    }
    if (!enabled || UX_U(q+8)!=49 || (model!=0xa02832270ull && model!=0xa028325b0ull)) return;
    unsigned base=model==0xa02832270ull ? 0:50;
    if (!UX_B(model+26) || !UX_B(model+27)) return;
    if (site==4) {
        uintptr_t caller=UX_Q((uintptr_t)x+208+40);
        if (caller==0x403c0aec) caller=UX_Q((uintptr_t)x+208+0x1e8);
        bool panel=caller==0x404ba530 || caller==0x404b70c8;
        if (caller==0x404b7d10 || caller==0x404c03a0 || UX_U(UX_PC_STATE)==2) return;
        if (panel) {
            if (UX_U(UX_PC_STATE)!=1 || !UX_B(model+11)) return;
            for (unsigned i=0;i<4;i++)
                if (UX_Q(panel_desc[i]+16)!=UX_ROWS_BASE || UX_H(panel_desc[i]+32)!=49) return;
        }
        unsigned n=0;
        for (unsigned i=0;i<49;i++) {
            uintptr_t row=model+16*i;
#ifdef Z5_V060
            unsigned orig=v060_pc_owned(base!=0)?pc_original(i):i;
#else
            unsigned orig=i;
#endif
            if (UX_U(row+4)!=base+orig) return;
            ux.visible[i]=UX_B(row+11);
#ifdef Z5_V060
            bool hide_row=(orig>=11 && orig<=30) && !(orig==12 && v060_e1_is_armed());
            if (!panel || hide_row || !ux.visible[i]) continue;
#else
            if (!panel || (i>=11 && i<=30) || !ux.visible[i]) continue;
#endif
            if (UX_U(row)!=UX_U(UX_ROWS_BASE+44*orig+24)) return;
            memcpy(ux.compact[n++],(const void *)(UX_ROWS_BASE+44*orig),44);
        }
        for (unsigned i=11;i<=30;i++) {
#ifdef Z5_V060
            unsigned lid=UX_U(model+16*i+4)-base;
            if (lid<11 || (lid==12 && v060_e1_is_armed())) continue;
#endif
            UX_B(model+16*i+11)=0;
        }
        ux.model=model;
        if (panel) {
            for (unsigned i=0;i<4;i++) {
                UX_Q(panel_desc[i]+16)=(uintptr_t)ux.compact;
                UX_H(panel_desc[i]+32)=(uint16_t)n;
            }
            ux.projected=n;
            UX_B(UX_PC_CACHE+0x168)=0;
        }
    } else if (ux.model==model && (unsigned)x[1]-base-11u<20u &&
               (site==5 ? x[24]==0x404be1f4 : (unsigned)x[2]==0)) {
#ifdef Z5_V060
        if ((unsigned)x[1]==base+12 && v060_e1_is_armed()) return;
#endif
        x[1]=base+1;
    }
}
static void ux_project(uintptr_t *x,unsigned site) {
    if (!ux_pc_enter()) return;
    /* Recheck inside the gate. A callback that borrowed the pinned route
     * before the last detach cannot start a new projection afterwards. */
    ux_project_locked(x,site,ux_live() && (ux_mode()&UX_HIDE));
    ux_pc_leave();
}
