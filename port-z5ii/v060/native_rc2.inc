// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* C120 APPMENU lock. Never hold across file IO or AF transactions. */
static void v60_gui_lock(void) { FN(0x40d31238,void (*)(uintptr_t))(0xa03421ff8ull); }
static void v60_gui_unlock(void) { FN(0x40d311e4,void (*)(uintptr_t))(0xa03421ff8ull); }
static int v60_font_consumer(void *engine,void *face) {
    if (!ux_live() && atomic_load(W(0x6a8))!=1) (void)font_v060_withdraw(0);
    if (atomic_load(W(0x6a8))==1 && font_v060_is_online())
        return FN(0x40894608,int (*)(void *,void *))(engine,face);
    int rc=font_v060_slot1_router(engine,face);
    if (!font_v060_is_online() && font_v060_withdraw(1)) atomic_store(PTR(V60_CTRL_FONT_U47),0);
    return rc;
}

static uint32_t v060_e1_pc_rec_hook(unsigned *lid,uint8_t *rec,uintptr_t lr,unsigned rc,unsigned seq,unsigned bank,uintptr_t root) {
    uintptr_t a=(uintptr_t)rec;
    if (rc==UINT32_MAX) {
        unsigned off=lr==0x40e97f40?0x300:0x3d0;
        bool source=ux_live() && bank==(lr==0x40ef6ea4) && ux_ddr(root,off+E1_BYTES) &&
                    root+off==a && ux_ddr((uintptr_t)lid,4);
        return e1_begin(&v60.e1,a,source?lr:0);
    }
    if (ux_live() && ux_ddr((uintptr_t)lid,4) && ux_ddr(a,E1_BYTES) && rc==1)
        (void)e1_finish(&v60.e1,a,lr,seq,*lid,rc);
    return rc;
}
static uintptr_t v060_record(uintptr_t v,bool *still) {
    if ((v&7) || !ux_ddr(v,0x46c)) return 0;
    uintptr_t l=UX_Q(v+0x458),f=UX_Q(v+0x460);
    if (!!l==!!f || ((l|f)&7)) return 0;
    *still=f!=0;
    if (!ux_ddr(f?f:l,f?0x718:0xa60)) return 0;
    uintptr_t root=f?UX_Q(f+0x710):UX_Q(l+0xa58);
    unsigned offset=f?0x300:0x3d0;
    return !(root&3) && ux_ddr(root,offset+E1_BYTES)?root+offset:0;
}
static bool v060_e1_pending(void) { return v60.dirty[0] || v60.dirty[1]; }
static void v060_pack(uintptr_t v,uintptr_t y,unsigned e) {
    bool still=false;
    uintptr_t rec=v060_record(v,&still);
    unsigned tag=e1_match(&v60.e1,rec,still);
    bool dirty=v60.dirty[e]!=0;
    EmuOptions opt=em_unpack(ux_options());
    bool apply=tag && ux_live() && !af_parked && ux.valid && opt.step<5 &&
               opt.index<em.count && v060_e1_is_armed();
    if (!dirty && !apply) return;
    bool same=dirty && rec && rec==v60.pc[e] &&
        zsp_equal((const void *)rec,v60.baseline[e],E1_BYTES);
    /* Never recover a missing lane from polluted engine RAM, or from
     * a different PC. Preserve stock sparse submissions until a full
     * trusted baseline arrives. */
    UxTable *native=&ux.stock[e];
    uintptr_t lane[10];
    for (unsigned i=0;i<10;i++) {
        lane[i]=UX_Q(y+e1_offsets[i]);
        if (!lane[i] && !dirty && i) lane[i]=ux_prior_lane(e,i);
        if (!lane[i] && same) continue;
        if (!ux_readable(lane[i],e1_bytes(i))) return;
    }
    unsigned pos=0;
    for (unsigned i=0;i<10;i++) {
        if (lane[i]) memcpy((uint8_t *)native+pos,(const void *)lane[i],e1_bytes(i));
        pos+=e1_bytes(i);
    }
    const UxTable *recipe=apply?ux_recipe(opt.index):NULL;
    if (!recipe || (recipe->control && recipe->control!=native->control)) apply=false;
    EmuEngine *state=&em.engine[e];
    unsigned gen=state->generation;
    UxTable *dst=(gen&1)?&state->alternate:&ux.inherited[e];
    if (apply) {
        em_synth(dst,native,recipe,100-20*opt.step,opt.tone,em_warmth(opt.warmth));
        memcpy(v60.baseline[e],(void *)rec,E1_BYTES);
        apply=ux_live() && tag==e1_match(&v60.e1,rec,still) && !af_parked;
    }
    if (!apply && !dirty) return;
    if (!apply) *dst=*native;
    batt_hud_dcache_cvac(dst,sizeof *dst);
    e1_publish(y,dst);
    state->generation=gen+1;
    v60.pc[e]=rec;
    v60.dirty[e]=apply;
    if (apply) z5_add(&ux.overrides[e],1);
    else z5_add(&ux.restores[e],1);
}
static bool v060_e1_route(uintptr_t v,uintptr_t y,unsigned e) {
    if (e>1 || y!=0xa03cc1908ull+0xb68u*e) return true;
    if (ux.dirty[e]) return false;
    if (!v60.dedicated && !v60.dirty[e]) return false;
    unsigned idle=0;
    if (z5_compare32(&v60.packed[e],&idle,1)) {
        v060_pack(v,y,e);
        v60.packed[e]=0;
        if (slim.stop && !v60.dirty[0] && !v60.dirty[1] && !v60.packed[e^1])
            atomic_store(PTR(V60_CTRL_E1_STILL_2A),0);
    }
    return true;
}
static void v060_e1_mipu_hook(uintptr_t v,uintptr_t y,unsigned e) {
    if (!z5_pin(&af_preview_refs)) return;
    (void)v060_e1_route(v,y,e);
    z5_drop(&af_preview_refs,1);
}

typedef struct { uint32_t version,photo,video,crc; } GridCfg;
static void v060_grid_load(void) {
    GridCfg cfg;
    char path[]="A:\\FENESTRA\\GRID9.CFG";
    path[0]=z5_drive;
    unsigned n=0;
    bool ok=ticket() && !load(NULL,guard,path,(uint8_t *)&cfg,sizeof cfg,&n) &&
        n==sizeof cfg && cfg.version==1 && cfg.photo<9 && cfg.video<9 &&
        cfg.crc==unlocks_crc32(&cfg,12);
    for (unsigned m=0;m<2;m++) {
        unsigned stock=FN(0x403f8d44,unsigned (*)(unsigned))(m?0x02001869:0x02001801);
        v60.grid9.selection[m]=ok?(m?cfg.video:cfg.photo):grid9_clamp(m,stock);
    }
}
static void v060_save_grid(void) {
    unsigned seq=v60.grid9.revision;
    if (seq==v60.grid9.saved || !ticket() || !m3_lock(true)) return;
    GridCfg cfg={1,v60.grid9.selection[0],v60.grid9.selection[1],0};
    cfg.crc=unlocks_crc32(&cfg,12);
    bool committed=false;
    bool ok=ux_atomic_save("A:\\FENESTRA\\GRID9.CFG","A:\\FENESTRA\\GRID9.TMP",
                           sizeof("A:\\FENESTRA\\GRID9.TMP")-1,(const uint8_t *)&cfg,sizeof cfg,&committed);
    m3_unlock(true);
    v60.grid9.saved=seq;
    if (!ok) { ux.error=committed?3u:1u; wave_notify(); }
}
static uint32_t v060_g9_u71_prop(uint32_t id) {
    unsigned stock=FN(0x403f8d44,unsigned (*)(unsigned))(id);
    return ux_live()?grid9_read(&v60.grid9,id,stock):stock;
}
static uint32_t v060_g9_summary(uint32_t a,const char *b,uint32_t c,uint32_t d,uintptr_t widget) {
    Grid9Summary native=FN(0x40392d14,Grid9Summary);
    return ux_live()?grid9_summary(&v60.grid9,native,a,b,c,d,widget):native(a,b,c,d,widget);
}
static uint32_t v060_g9_u82_title(V060NativePage *p,uint32_t id) {
    return ux_live()?grid9_title(p,id):0;
}

#include "pc_pages.inc"
#include "audio_rc2.inc"

static void v060_native_tick(void) {
    v060_save_grid();
    bool grid=ux_live() && v60.extra_cfg.grid9;
    bool pc=v060_e1_is_armed() && ux_live();
    if (grid==!!v60.grid9_dispatch.enabled && pc==v060_pc_owned(0)) return;
    v60_gui_lock();
    uintptr_t page=FN(0x403e6fcc,uintptr_t (*)(void))();
    if (page!=0xa02904c40ull && page!=0xa02906b60ull && page!=Z5_C120_PAGE_ROOT+7*96 &&
        !ux_pc_busy(page) && ux_pc_enter()) {
        if (grid && !v60.grid9_dispatch.enabled) {
            if (grid9_publish(&v60.grid9,(void *)0xa02904c40ull,(void *)0xa02906b60ull))
                v60.grid9_dispatch.enabled=1;
        } else if (!grid && v60.grid9_dispatch.enabled) {
            v60.grid9_dispatch.enabled=0;
            (void)grid9_unpublish(&v60.grid9);
        }
        if (pc!=v060_pc_owned(0)) {
            ux_reset_visibility();
            if (!v060_pc_switch(pc)) ux.error=3;
        }
        ux_pc_leave();
    }
    v60_gui_unlock();
}
