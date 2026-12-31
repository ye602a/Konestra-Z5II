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

#include "color_job.inc"
#include "film_shortcut.inc"

typedef struct { uint32_t version,photo,video,crc; } GridCfg;
static void v060_grid_load(void) {
    GridCfg cfg;
    char path[]="A:\\FENESTRA\\GRID9.CFG";
    path[0]=z5_drive;
    unsigned n=0;
    bool ok=ticket() && !v060_cfg_load_zcfg(path,(uint8_t *)&cfg,sizeof cfg,&n) &&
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


static void v060_native_tick(void) {
    v060_save_grid();
    bool grid=ux_live() && v60.extra_cfg.grid9;
    if (grid==!!v60.grid9_dispatch.enabled) return;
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
        ux_pc_leave();
    }
    v60_gui_unlock();
}
