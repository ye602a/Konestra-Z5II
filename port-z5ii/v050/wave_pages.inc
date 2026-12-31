// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* APPMENU only. The parent owns independent IDs, the one child slot
 * is projected before entry. No GUI re-lock or SD access in a callback. */
#ifdef Z5_V052
#include "../v052/af.h"
#ifdef Z5_V060
#include "../v060/v060_runtime.h"
#endif
#include "wd_view.h"
extern void wd_view(WdView *out);
extern void wd_request_toggle(void);
extern void wd_request_stop(void);
extern void wd_cycle_cfg_mode(void);
extern void wd_toggle_p2f_pill(void);
extern void wd_toggle_prefer_raw(void);
extern void wd_toggle_qr_stage(void);
extern void wd_request_switch_ap(void);
extern void wd_request_push_peer(uint32_t one_based_idx);
extern void wd_qr_ok_action(void);
#endif
static bool chinese(void) {
    return *(const volatile uint32_t *)0xa03058e28ull==8;
}
static unsigned wave_page;
static unsigned wave_last=W_BACK;
#ifdef Z5_V052
/* C120 constructs a different object graph for each row class. These
 * descriptors belong exclusively to the two private pages. */
enum { W_PILL=0x20901001, W_VALUE=0x00101008, W_LINK=0x00101048, W_RADIO=0x00101000 };
#ifdef Z5_V060
static bool wd_state_is_running(unsigned st);
static uint32_t v060_menu_help_cond(void) {
    FxNativePage *cur=CALL(ZUI_GUI_CURRENT_PAGE,FxNativePage *,void)();
    return v060_help_cond((const V060NativePage *)cur,
                          (const V060NativePage *)SLOT(ZUI_MAIN),
                          (const V060NativePage *)SLOT(ZUI_HELLO),
                          stopped(),
                          (uint32_t (*)(void))(uintptr_t)Z5_C120_HELP_COND_FN);
}
static uint32_t v060_menu_help_cond_setup(void) {
    FxNativePage *cur=CALL(ZUI_GUI_CURRENT_PAGE,FxNativePage *,void)();
    if (stopped() || cur!=SLOT(ZUI_SETUP_PAGE_ID)) return 0u;
    if (fx_native_page_row_index(cur)!=0u) return 0u;
    return CALL(Z5_C120_HELP_COND_FN,uint32_t,void)();
}
static void v060_snapshot_state(V060State *st) {
    memset(st,0,sizeof *st);
    unsigned mode=ux_mode();
    EmuOptions v=em_unpack(ux_options());
    const UxUnlocksCfg *uc=v060_unlocks_cfg();
    const V060ExtraCfg *ec=v060_extra_cfg();
    WdView wv;
    wd_view(&wv);
    st->safe_mode=(m3_settings_status()&M3_SAFE)!=0u;
    st->af_bh02d=(af_options&V52_BH)!=0u;
    st->af_wolf_icon=(af_options&V52_WOLF)!=0u;
    st->af_active_slot=(uint8_t)atomic_load(&zsp_log.active);
    st->af_slot_present[0]=1u;
    bool ready=atomic_load(&zsp_log.ready)!=0;
    for (unsigned i=1u;i<=8u;i++) st->af_slot_present[i]=(ready && !zsp_items.status[i]) ? 1u:0u;
    st->emu_live_preview=(mode&UX_LUT)!=0u;
    st->emu_hide_c20=(mode&UX_HIDE)!=0u;
    st->emu_stock_count=(uint8_t)ux_recipe_count();
    st->emu_stock_idx=(uint8_t)v.index;
    st->emu_strength_idx=(uint8_t)v.step;
    st->emu_tone_idx=(uint8_t)v.tone;
    st->emu_warmth_idx=(uint8_t)v.warmth;
    st->emu_pc_entry_idx=ec->pc_entry;
    st->shoot_batt_hud=(mode&UX_BATT_HUD)!=0u;
    st->shoot_focal_hud=(mode&UX_FOCAL_HUD)!=0u;
    st->shoot_grid9=ec->grid9!=0u;
    st->shoot_longexp_idx=ec->longexp;
    st->shoot_focusbox_idx=uc->focus_box_color;
    st->wd_running=wd_state_is_running(wv.state);
    st->wd_wifi_ready=(wv.state==5 || wv.state==12 || wv.state==11);
    st->wd_p2f=wv.p2f_mode!=0u;
    st->wd_prefer_raw=wv.prefer_raw!=0u;
    st->wd_mode_idx=(uint8_t)(wv.cfg_mode>2 ? 2:wv.cfg_mode);
    st->sys_qwerty=(mode&UX_KEYS)!=0u;
    st->sys_usbc_unlock=uc->usb_c_unlock!=0u;
    st->sys_hl_meter_idx=v060_hl_sixths_to_idx(uc->hl_extra_sixths);
    st->sys_fn3=uc->fn3_action!=0u;
}
static const char *v060_value_text(bool zh,unsigned action,unsigned mode,EmuOptions v,const char *name) {
    static const char *const pc_entry[][3]={
        {"All PCs","Neutral only","C1-C9"},{"全局生效","仅自然","C1-C9"}};
    static const char *const longexp[][5]={
        {"Off","2B Dark","2B Astro","2C Dark","2C Astro"},
        {"关","2B 暗房","2B 星野","2C 暗房","2C 星野"}};
    static const char *const fbox[][3]={
        {"Stock","White","Cyan"},{"原厂红","纯白黑边","高亮青"}};
    static const char *const hl_s[][9]={
        {"Stock 0","+0.5 EV","+1.0 EV","+1.5 EV","+2.0 EV","-2.0 EV","-1.5 EV","-1.0 EV","-0.5 EV"},
        {"原厂 0","+0.5 EV","+1.0 EV","+1.5 EV","+2.0 EV","-2.0 EV","-1.5 EV","-1.0 EV","-0.5 EV"}};
    const UxUnlocksCfg *uc=v060_unlocks_cfg();
    const V060ExtraCfg *ec=v060_extra_cfg();
    switch (action) {
    case UX_ACT_WIND: {
        static const char *const modes[][3]={{"Off","Trace","Check WAV"},{"关","仅记录","检查 WAV"}};
        return modes[zh][ec->reserved_audio%3u];
    }
    case UX_ACT_PC_ENTRY: return pc_entry[zh][ec->pc_entry%3u];
    case UX_ACT_LONGEXP:  return longexp[zh][ec->longexp%5u];
    case UX_ACT_FOCUSBOX: return fbox[zh][uc->focus_box_color%3u];
    case UX_ACT_HL_METER: return hl_s[zh][v060_hl_sixths_to_idx(uc->hl_extra_sixths)];
    default: return wave_value(zh,action,mode,v,name);
    }
}
#include "../v060/film_shortcut.h"
/* The two private menus use at most 15 rows. Reserve the following
 * dynamic labels exclusively for the shortcut's native text objects. */
bool film_labels(unsigned d,unsigned row,const char *name) {
    if (!ui || !installed || stopped()) return false;
    if (!d) return true;
    bool zh=chinese() && v060_font_online();
    EmuOptions v=em_unpack(d);
    const unsigned base=LABEL_ROW+FILM_LABEL;
    label(base,zh ? "Emulora 物理胶片":"Emulora Film");
    static const unsigned char actions[]={UX_ACT_RECIPE,UX_ACT_PREVIEW,UX_ACT_STRENGTH,
                                         UX_ACT_TONE,UX_ACT_WARMTH,UX_ACT_PC_ENTRY};
    for (unsigned i=0;i<FILM_ROWS;i++) {
        char line[TITLE_MAX];
        unsigned n=append(line,0,i==row ? ">  ":"");
        if (i==FILM_NIKON) append(line,n,zh ? "原厂优化校准":"Stock Picture Controls");
        else {
            unsigned action=actions[i];
            append(line,n,i==FILM_STOCK && zh ? "物理胶片":wave_control(zh,action));
            const char *value=wave_value(zh,action,0,v,name);
            if (i==FILM_PREVIEW) value=d&FILM_ON ? "ON":"OFF";
            if (i==FILM_POLICY) value=film_policy(d)==0 ? (zh ? "全局生效":"All PCs"):
                                       film_policy(d)==1 ? (zh ? "仅自然":"Neutral only"):"C1-C9";
            label(base+FILM_LINES+i,value);
        }
        label(base+1+i,line);
    }
    label(base+1+FILM_ROWS,zh ? "左右调整   OK 保存   半按取消":"L/R   OK Save   Half press Cancel");
    return true;
}
static __attribute__((noinline)) void wave_descriptors(FxNativeMenu *m,unsigned page) {
    v060_apply_page_descriptors((V060NativeRow *)m->rows,
                                (V060NativeEvent (*)[V060_NATIVE_EVENTS])m->handlers,
                                page,m->descriptor.count,ui->terminal,
                                (uintptr_t)v060_menu_help_cond);
    if (page==W_AF) {
        bool ready=atomic_load(&zsp_log.ready)!=0;
        for (unsigned i=1u;i<=8u && i<m->descriptor.count;i++) {
            if (!ready || zsp_items.status[i]) {
                v060_set_row_help((V060NativeRow *)&m->rows[i],
                                  (uint32_t)V060_LABEL_HELP_BASE+(uint32_t)V060_H_AF_SLOT_EMPTY);
            }
        }
    }
}
#else
static __attribute__((noinline)) void wave_descriptors(FxNativeMenu *m,unsigned page) {
    for (unsigned i=0;i<m->descriptor.count;i++) {
        unsigned *w=m->rows[i].word,action=wave_action(page,i);
        if (page==W_AF && i<9) {
            w[4]=W_RADIO;
            w[5]=0;
            w[7]=0x20002;
        } else if (page==W_AF && (i==10 || i==11)) {
            w[4]=W_PILL;
            w[5]=0x1259;
        } else if (page==W_WIRELESS && (i==0 || i==2 || i==3)) {
            w[4]=W_PILL;
            w[5]=0x1259;
        } else if (page==W_WIRELESS && (i==1 || i==4)) {
            w[4]=W_VALUE;
            w[5]=0;
        } else if ((page==W_HOME_COUNT && i==W_SAFE) ||
                   (action!=W_BACK && wave_action_is_pill(action))) {
            w[4]=W_PILL;
            w[5]=0x1259;
        } else if ((page==W_HOME_COUNT && (i==W_AF || i==W_COLOR || i==W_WIRELESS)) ||
                   action!=W_BACK) {
            w[4]=page==W_HOME_COUNT ? W_LINK:W_VALUE;
            w[5]=0;
        }
    }
}
#endif
static bool wave_ram(uintptr_t p,unsigned bytes) {
    return !(p&7u) && p>=0xa00000000ull && p<=0xa40000000ull-bytes;
}
/* P0 403A280C/403A2880 cache one row and nine child slots per
 * descriptor. Only use the already constructed objects. */
static __attribute__((noinline)) void wave_row(FxNativePage *page,unsigned i,unsigned value) {
    const FxNativeDescriptor *d=(const FxNativeDescriptor *)page->descriptor;
    uintptr_t arena=page->unknown[2];
    if (i>=d->count || !wave_ram(arena,24)) return;
    const uint32_t *w=((const FxNativeRow *)d->rows)[i].word;
    if (w[4]==W_RADIO) {
        uintptr_t rows=READ(arena+8);
        unsigned base=*(const uint16_t *)(arena+4);
        if (wave_ram(rows,8*(base+i+1)) && wave_ram(READ(rows+8*(base+i)),0x130))
            CALL(0x403ba900,void,FxNativePage *,unsigned,unsigned)(page,w[6],value);
        return;
    }
    if (w[4]!=W_PILL && w[4]!=W_LINK && w[4]!=W_VALUE) return;
    uintptr_t children=READ(arena+16);
    if (!wave_ram(children,(i+1)*0x48)) return;
    uintptr_t child=READ(children+i*0x48);
    if (!wave_ram(child,0x128) || *(const uint32_t *)child!=0x4b19) return;
    if (w[4]==W_PILL) {
        uintptr_t icon=READ(child+0x120);
        if (!wave_ram(icon,0xe8) || *(const uint32_t *)icon!=0x4b3e) return;
        CALL(0x4051d61c,void,uintptr_t,unsigned)(child,value);
        CALL(ZUI_GUI_MARK_DIRTY,void,uintptr_t,unsigned)(icon,1);
    } else {
        CALL(0x40402fc0,unsigned,uintptr_t,unsigned,unsigned)(child,2,value);
        CALL(0x40402fe0,void,uintptr_t,unsigned)(child,2);
    }
    CALL(ZUI_GUI_MARK_DIRTY,void,uintptr_t,unsigned)(child,1);
}
static bool wd_state_is_running(unsigned st) {
    return st==1 || st==2 || st==3 || st==5 || st==9 || st==10 || st==11 || st==12;
}
static void wave_widgets(FxNativePage *page) {
    if (page==SLOT(ZUI_MAIN) && page->descriptor==(uintptr_t)&ui->main.descriptor) {
        wave_row(page,W_SAFE,!!(m3_settings_status()&M3_SAFE));
        wave_row(page,W_AF,LABEL_AF_VAL);
        wave_row(page,W_COLOR,LABEL_FILM);
#ifdef Z5_V060
        wave_row(page,W_SHOOT,LABEL_SHOOT_VAL);
        wave_row(page,W_WIRELESS,LABEL_WD_VAL);
        wave_row(page,W_SYSTEM,LABEL_SYS_VAL);
        if (CALL(ZUI_GUI_CURRENT_PAGE,FxNativePage *,void)()==page)
            CALL(Z5_C120_HELP_BADGE_FN,void,FxNativePage *)(page);
#else
        wave_row(page,W_WIRELESS,LABEL_WD_VAL);
#endif
    } else if (page==SLOT(ZUI_HELLO) && page->descriptor==(uintptr_t)&ui->child.descriptor) {
        unsigned mode=ux_mode(),selected=atomic_load(&zsp_log.active);
        if (wave_page==W_AF) {
            for (unsigned i=0;i<9;i++) wave_row(page,i,i==selected);
            wave_row(page,10,!!(af_options&V52_BH));
            wave_row(page,11,!!(af_options&V52_WOLF));
        } else if (wave_page==W_WIRELESS) {
            WdView wv;
            wd_view(&wv);
            wave_row(page,0,wd_state_is_running(wv.state));
            wave_row(page,1,LABEL_VALUE+1);
            wave_row(page,2,wv.p2f_mode!=0u);
            wave_row(page,3,wv.prefer_raw!=0u);
            wave_row(page,4,LABEL_VALUE+4);
        } else {
#ifdef Z5_V060
            const UxUnlocksCfg *uc=v060_unlocks_cfg();
            const V060ExtraCfg *ec=v060_extra_cfg();
#endif
            for (unsigned i=0;i<ui->physical_rows;i++) {
                unsigned action=wave_action(wave_page,i);
                if (action==W_BACK) continue;
                if (action==UX_ACT_BATT_HUD) wave_row(page,i,!!(mode&UX_BATT_HUD));
#ifdef Z5_V060
                else if (action==UX_ACT_FOCAL_HUD) wave_row(page,i,!!(mode&UX_FOCAL_HUD));
                else if (action==UX_ACT_SHORTCUT) wave_row(page,i,ec->shortcut!=0u);
                else if (action==UX_ACT_GRID9) wave_row(page,i,ec->grid9!=0u);
                else if (action==UX_ACT_USBC) wave_row(page,i,uc->usb_c_unlock!=0u);
                else if (action==UX_ACT_FN3) wave_row(page,i,uc->fn3_action!=0u);
#endif
                else if (action<=UX_ACT_PREVIEW) wave_row(page,i,(mode>>action)&1);
                else wave_row(page,i,LABEL_VALUE+i);
            }
        }
#ifdef Z5_V060
        /* Apply Nikon C120 native W_GRAY coloring (exact 0x403bccac..0x403bcd18 path:
         * sub-widgets 0x4b19/4b1a/4b1b/4b1d -> 0x40403028(child, 0x1000, 0x22a) when gray,
         * or (0x4000, 0x406ab4d0(row.word[3])>>32) when active). Avoids 0x403bcb68's
         * bit-31==0 hide branch (0x403fe41c) so rows never collapse/stack, never writes
         * 0xA0340FE00, and keeps gray rows focusable so users can press [?] to read Help! */
        V060State st;
        v060_snapshot_state(&st);
        const FxNativeDescriptor *d=(const FxNativeDescriptor *)page->descriptor;
        uintptr_t arena=page->unknown[2];
        if (d && d->rows && wave_ram(arena,24)) {
            static const uint16_t k_sub[4]={0x4b19u,0x4b1au,0x4b1bu,0x4b1du};
            const FxNativeRow *rows=(const FxNativeRow *)d->rows;
            for (unsigned i=0;i<d->count;i++) {
                if (!v060_row_id_skips_global_gray_table(rows[i].word[6])) continue;
                uintptr_t row_obj=CALL(0x403a280c,uintptr_t,uintptr_t,uint32_t,uint32_t)(arena,1u,i);
                if (!wave_ram(row_obj,0x130)) continue;
                bool gray=v060_row_is_gray(wave_page,i,&st);
                uint32_t attr=gray ? 0x1000u:0x4000u;
                uint32_t col=gray ? 0x22au:(uint32_t)(CALL(0x406ab4d0,uint64_t,uint32_t)(rows[i].word[3])>>32);
                for (unsigned k=0;k<4u;k++) {
                    uintptr_t ch=CALL(0x403fe63c,uintptr_t,uintptr_t,uint32_t)(row_obj,k_sub[k]);
                    if (ch) CALL(0x40403028,void,uintptr_t,uint32_t,uint32_t)(ch,attr,col);
                }
                CALL(ZUI_GUI_MARK_DIRTY,void,uintptr_t,unsigned)(row_obj,1);
            }
        }
        if (CALL(ZUI_GUI_CURRENT_PAGE,FxNativePage *,void)()==page)
            CALL(Z5_C120_HELP_BADGE_FN,void,FxNativePage *)(page);
#endif
    }
}
/* SD task posts the existing coalesced APPMENU notification. It never
 * reads a live widget, waits for key-up, or takes the GUI mutex. */
void wave_notify(void) {
    if (stopped()) return;
    CALL(0x403ee780,unsigned,unsigned)(Z5_SCENE_EVENT);
    atomic_thread_fence(memory_order_seq_cst);
    uintptr_t flag=CALL(0x403e6b9c,uintptr_t,void)();
    CALL(0x403e6c68,void,uintptr_t,unsigned)(flag,4);
}
static void wd_ip_text(char *dst,unsigned ip,unsigned port) {
    unsigned n=0;
    for (unsigned i=0;i<4;i++) {
        if (i) n=append(dst,n,".");
        n=number(dst,n,(ip>>(24-8*i))&255u);
    }
    if (port) number(dst,append(dst,n,":"),port);
}
static void home_labels(void) {
    bool zh=chinese();
    unsigned s=m3_settings_status();
    for (unsigned i=0;i<W_HOME_COUNT;i++) {
        const char *name=wave_home(zh,i);
        const char *notice=i==W_SAFE ?
            wave_notice(zh,s&M3_PENDING,s&M3_LOW_POWER,s&M3_FAILED,0):NULL;
        label(LABEL_HOME+i,notice ? notice:name);
    }
    /* Home W_AF live summary */
    unsigned active=atomic_load(&zsp_log.active);
    const char *af_sum=zh ? "默认":"Default";
    if (active>=1 && active<=8 && atomic_load(&zsp_log.ready) && !zsp_items.status[active]) {
        const struct zsp_entry *e=&zsp_items.slot[active];
        af_sum=zh ? (wave_sc_name(e->zh) ? e->zh:"主体") : (wave_sc_name(e->en) ? e->en:"AF");
    }
    label(LABEL_AF_VAL,af_sum);
    /* Home W_COLOR live summary */
    const char *name=ux_recipe_name(true);
    bool film_on=(ux_mode()&UX_LUT) && em_unpack(ux_options()).step<5;
#ifdef Z5_V060
    /* The longer SpektraFilm label leaves eleven Latin cells at right.
     * Preserve the full stock name on its own settings row. */
    char compact[12];
    if (film_on && name) {
        unsigned n=0;
        while (n<sizeof compact && name[n]) n++;
        if (n==sizeof compact) {
            n=0;
            for (;*name;name++) {
                if (*name==' ') continue;
                if (n==sizeof compact-1) {
                    memcpy(compact+n-3,"...",3);
                    break;
                }
                compact[n++]=*name;
            }
            compact[n]=0;
            name=compact;
        }
    }
#endif
    label(LABEL_FILM,film_on && name ? name:(zh ? "关":"Off"));
    /* Home W_WIRELESS live summary */
    WdView wv;
    wd_view(&wv);
    const char *wd_sum=zh ? "关":"Off";
    if (wv.state==5 || wv.state==12) wd_sum=zh ? "等待扫码":"Ready";
    else if (wv.state==11) wd_sum="LocalSend";
    else if (wd_state_is_running(wv.state)) wd_sum=zh ? "启动中":"Active";
    else if (wv.p2f_mode) wd_sum="P2F";
    label(LABEL_WD_VAL,wd_sum);
#ifdef Z5_V060
    /* Home W_SHOOT live summary */
    const UxUnlocksCfg *uc=v060_unlocks_cfg();
    const V060ExtraCfg *ec=v060_extra_cfg();
    unsigned mode=ux_mode();
    unsigned sh_cnt=!!(mode&UX_BATT_HUD)+!!(mode&UX_FOCAL_HUD)+
                    !!ec->grid9+!!ec->longexp+!!uc->focus_box_color;
    if (!sh_cnt) label(LABEL_SHOOT_VAL,zh ? "默认":"Default");
    else if (sh_cnt>1) {
        char buf[TITLE_MAX];
        unsigned n=number(buf,append(buf,0,zh ? "已开 ":"On "),sh_cnt);
        if (zh) append(buf,n," 项");
        label(LABEL_SHOOT_VAL,buf);
    } else if (mode&UX_BATT_HUD) label(LABEL_SHOOT_VAL,zh ? "电量 %":"Batt %");
    else if (mode&UX_FOCAL_HUD) label(LABEL_SHOOT_VAL,zh ? "焦距":"Focal");
    else if (ec->grid9) label(LABEL_SHOOT_VAL,zh ? "9 网格":"9-Grid");
    else if (ec->longexp) label(LABEL_SHOOT_VAL,zh ? "长曝":"LongExp");
    else label(LABEL_SHOOT_VAL,v060_value_text(zh,UX_ACT_FOCUSBOX,mode,em_unpack(ux_options()),NULL));
    /* Home W_SYSTEM live summary */
    unsigned sy_cnt=!!(mode&UX_KEYS)+!!uc->usb_c_unlock+
                    !!uc->hl_extra_sixths+!!uc->fn3_action;
    if (!sy_cnt) label(LABEL_SYS_VAL,zh ? "默认":"Default");
    else if (sy_cnt>1) {
        char buf[TITLE_MAX];
        unsigned n=number(buf,append(buf,0,zh ? "已开 ":"On "),sy_cnt);
        if (zh) append(buf,n," 项");
        label(LABEL_SYS_VAL,buf);
    } else if (mode&UX_KEYS) label(LABEL_SYS_VAL,"QWERTY");
    else if (uc->usb_c_unlock) label(LABEL_SYS_VAL,"USB-C");
    else if (uc->hl_extra_sixths) label(LABEL_SYS_VAL,v060_value_text(zh,UX_ACT_HL_METER,mode,em_unpack(ux_options()),NULL));
    else label(LABEL_SYS_VAL,"Fn3");
#endif
}
static void wireless_labels(bool zh) {
    WdView wv;
    wd_view(&wv);
    char text[TITLE_MAX];
    bool serving=(wv.state==5 || wv.state==12);
    /* Row 0: transfer service power */
#ifdef Z5_V060
    label(LABEL_ROW+0,zh ? "无线快传":"Wireless Transfer");
#else
    label(LABEL_ROW+0,zh ? "无线快传":"WebDrop");
#endif
    /* Row 1: QR Modal Trigger W_VALUE */
#ifdef Z5_V060
    if (serving && !wv.qr_two_stage)
        label(LABEL_ROW+1,zh ? "先连相机Wi-Fi再扫码":"Join camera Wi-Fi first");
    else
#endif
    label(LABEL_ROW+1,zh ? "扫码传输":"Transfer Code");
    if (serving) {
        label(LABEL_VALUE+1,wv.qr_overlay_on ? (zh ? "显示中":"Showing")
                           : (wv.qr_stage==1u ? (zh ? "第1步":"Step 1")
                                              : (zh ? "打开":"Open")));
    } else if (wv.state==4) {
        label(LABEL_VALUE+1,zh ? "无 Wi-Fi":"No Wi-Fi");
    } else {
        label(LABEL_VALUE+1,zh ? "待机":"Idle");
    }
    /* Row 2: Protect-to-Fly W_PILL */
    label(LABEL_ROW+2,zh ? "保护即飞":"Protect-to-Fly");
    /* Row 3: Prefer RAW W_PILL */
    label(LABEL_ROW+3,zh ? "优先 RAW":"Prefer RAW");
    /* Row 4: Mode W_VALUE */
    label(LABEL_ROW+4,zh ? "连接模式":"Mode");
    if (wv.state==11) label(LABEL_VALUE+4,zh ? "切扫码":"AP Mode");
    else if (serving && wv.qr_two_stage) label(LABEL_VALUE+4,wv.qr_stage==1u ? "1/2":"2/2");
    else label(LABEL_VALUE+4,wv.cfg_mode==2 ? (zh ? "扫码":"AP"):
                             wv.cfg_mode==3 ? (zh ? "门户":"Portal"):
                                              (zh ? "自动":"Auto"));
    /* Row 5: Status line */
    if (wv.state==0) {
        label(LABEL_ROW+5,zh ? "自动开启 Wi-Fi":"Auto Wi-Fi");
    } else if (wv.state==1) {
        label(LABEL_ROW+5,zh ? "无线快传 启动中":"Wireless Starting");
    } else if (wv.state==2) {
        unsigned n=number(text,append(text,0,zh ? "校验中 ":"Coh "),wv.coh_rounds);
        append(text,n,"...");
        label(LABEL_ROW+5,text);
    } else if (wv.state==3) {
        label(LABEL_ROW+5,zh ? "无线快传 准备中":"Wireless Staging");
    } else if (wv.state==4) {
        label(LABEL_ROW+5,zh ? "Wi-Fi 未就绪":"Wi-Fi not ready");
    } else if (serving) {
        if (wv.wlan_ip) wd_ip_text(text,wv.wlan_ip,wv.port);
        else append(text,0,wv.ap_ssid[0] ? wv.ap_ssid:(zh ? "等待扫码":"Ready"));
        label(LABEL_ROW+5,text);
    } else if (wv.state==11) {
        if (wv.peer_count && wv.peer_alias[0][0]) {
            append(text,append(text,0,"-> "),wv.peer_alias[0]);
            label(LABEL_ROW+5,text);
        } else label(LABEL_ROW+5,zh ? "搜索中...":"Searching peers...");
    } else if (wv.state==6) {
        number(text,append(text,0,zh ? "已完成 ":"Done "),wv.sessions_ok);
        label(LABEL_ROW+5,text);
    } else if (wv.state==7) {
        label(LABEL_ROW+5,zh ? "停止中...":"Stopping...");
    } else if (wv.state==9 || wv.state==10) {
        label(LABEL_ROW+5,zh ? "连接中...":"Connecting...");
    } else {
        number(text,append(text,0,zh ? "错误 ":"Error "),wv.last_err);
        label(LABEL_ROW+5,text);
    }
    /* Row 6: Progress / P2F line */
    if (wv.photo_name[0]) {
#ifdef Z5_V060
        if (!v060_font_online())
            for (unsigned i=0;i<sizeof wv.photo_name && wv.photo_name[i];i++)
                if (wv.photo_name[i]=='_') wv.photo_name[i]='-';
#endif
        unsigned n=append(text,0,wv.photo_name);
        if (wv.bytes_sent) {
            n=append(text,n," ");
            n=number(text,n,wv.bytes_sent/1024u);
            append(text,n,"K");
        }
        label(LABEL_ROW+6,text);
    } else if (wv.p2f_mode || wv.p2f_sent) {
        unsigned n=append(text,0,"P2F ");
        n=number(text,n,wv.p2f_queued);
        n=append(text,n," / ");
        number(text,n,wv.p2f_sent);
        label(LABEL_ROW+6,text);
    } else {
        label(LABEL_ROW+6,wv.pin[0] ? wv.pin:(zh ? "无传输任务":"No active transfer"));
    }
    /* Row 7: Stop action */
#ifdef Z5_V060
    label(LABEL_ROW+7,zh ? "立即停止":"Stop Transfer");
#else
    label(LABEL_ROW+7,wd_state_is_running(wv.state) ? (zh ? "立即停止":"Stop WebDrop")
                                                    : (zh ? "待机":"Standby"));
#endif
}
#else
static void home_labels(void) {
    bool zh=chinese();
    unsigned s=m3_settings_status();
    for (unsigned i=0;i<W_HOME_COUNT;i++) {
        const char *name=wave_home(zh,i,s&M3_SAFE);
        const char *notice=i==W_SAFE ?
            wave_notice(zh,s&M3_PENDING,s&M3_LOW_POWER,s&M3_FAILED,0):NULL;
        label(LABEL_HOME+i,notice ? notice:name);
    }
}
#endif
static void af_labels(bool zh) {
    unsigned active=atomic_load(&zsp_log.active);
    bool ready=atomic_load(&zsp_log.ready);
    for (unsigned i=0;i<=8;i++) {
        char text[TITLE_MAX];
        unsigned pos=number(text,0,i);
        const char *name=zh ? "默认飞机":"Default Airplane";
        if (i) {
            const struct zsp_entry *e=&zsp_items.slot[i];
            if (!ready || zsp_items.status[i]) name=zh ? "未安装":"Empty";
#ifdef Z5_V052
            else if (!zh) name=wave_sc_name(e->en) ? e->en:"AF";
#else
            else if (!zh) name=e->en;
#endif
            else name=wave_sc_name(e->zh) ? e->zh:"主体";
        }
#ifdef Z5_V060
        if (atomic_load(&zsp_log.request)==i+1)
            name=zh ? "切换中":"Switching";
        else if (!i && zsp_log.result==Z_DEFERRED && !active)
            name=zh ? "默认飞机 已保存 重启生效":"Airplane / Saved / Restart";
#endif
        append(text,append(text,pos," "),name);
        label(LABEL_ROW+i,text);
    }
    unsigned code=atomic_load(&zsp_log.result);
    char text[TITLE_MAX];
    const char *status;
    if (atomic_load(&zsp_log.revoked)) status=zh ? "已停用":"Disabled";
#ifdef Z5_V060
    else if (atomic_load(&zsp_log.request)) status=zh ? "切换中":"Switching";
#else
    else if (atomic_load(&zsp_log.request)) status=zh ? "切换中 按此更新":"Switching / OK to update";
#endif
#ifdef Z5_V060
    else if (code==Z_BOOT_LOW_MEM) status=zh ? "内存不足 未应用":"Low RAM / Stock AF";
#endif
    else if (code==Z_DEFERRED) status=zh ? "已保存 重启生效":"Saved / Restart to apply";
    else if (code==Z_BUSY) status=zh ? "退回取景再试":"Return to live view and retry";
    else if (code==Z_VOLATILE) status=zh ? "本次有效 未保存":"Active / Not saved";
    else if (code) status=zh ? "请检查存储卡":"Check card";
#ifdef Z5_V052
    else if (active==ZSP_LEGACY) status=zh ? "传统主体 754":"Legacy AF 754";
    else {
        number(text,append(text,0,zh ? "当前主体 ":"Current AF "),active);
        status=text;
    }
#else
    else if (active==ZSP_LEGACY) status=zh ? "传统主体 754":"Legacy subject 754";
    else {
        number(text,append(text,0,zh ? "当前主体 ":"Current subject "),active);
        status=text;
    }
#endif
#ifdef Z5_V060
    if (!code && !active && !zsp_log.request && !zsp_log.revoked)
        status=zh ? "当前主体 飞机":"Current AF Airplane";
#endif
    label(LABEL_ROW+9,status);
#ifdef Z5_V052
#ifdef Z5_V060
    /* Stock F2 lacks 兽. Preserve the feature name via its English translation. */
    label(LABEL_ROW+10,zh && v060_font_online() ? "兽装强化 (BH-02d)" : "Fursuit Enhance (BH-02d)");
    label(LABEL_ROW+11,zh ? "兽装专属图标":"Wolf Icon");
#else
    label(LABEL_ROW+10,"FurryKON BH-02d");
    label(LABEL_ROW+11,"Wolf Icon");
#endif
    BhWire w;
    if (bh_read(&af_probe,&w)) {
        unsigned n=append(text,0,w.active ? "BHP1 ON E":"BHP1 OFF E");
        n=number(text,n,w.counts[BHP_ENTRY]);
        n=number(text,append(text,n," P"),w.counts[BHP_PUBLISH]);
        number(text,append(text,n," H"),w.counts[BHP_HOLD]);
        label(LABEL_ROW+12,text);
    } else label(LABEL_ROW+12,"BHP1 Wait");
#endif
}
#ifdef Z5_DEV
#ifdef Z5_V060
#include "../v060/at_probe.h"
extern void v060_diagnostics(unsigned *);
static void dev_labels(bool zh) {
    (void)zh;
    static const char *const title[]={"Pool 0 ","AF slot / result ","AF low / options ",
        "BHP1 E / P / H ","2A calls ","2A LV ","2A Still ", "Last mask ","Native ctrl ",
        "LV OK / page ", "HUD unit / err ","Format / LV app ","Collisions / paints "};
    static const unsigned offset[]={0,1,3,5,8,9,10,11,12,13,15,17,19,21};
    unsigned value[21]={z5_pool_remaining()},diag[12];
    v060_diagnostics(diag);
    memcpy(value+1,diag,4*sizeof(unsigned));
    memcpy(value+13,diag+4,8*sizeof(unsigned));
    BhWire wire;
    bool bh=bh_read(&af_probe,&wire);
    if (bh) {
        value[5]=wire.counts[BHP_ENTRY];
        value[6]=wire.counts[BHP_PUBLISH];
        value[7]=wire.counts[BHP_HOLD];
    }
    ux_preview_stats(value+8);
    for (unsigned i=0;i<13;i++) {
        char text[TITLE_MAX];
        unsigned n=append(text,0,title[i]);
        for (unsigned j=offset[i];j<offset[i+1];j++) {
            if (j>offset[i]) n=append(text,n," / ");
            if (i==7 || i==8) {
                n=append(text,n,"0x");
                for (unsigned k=8;k;k--) text[n++]="0123456789ABCDEF"[(value[j]>>(4*(k-1)))&15];
                text[n]=0;
            } else n=number(text,n,value[j]);
        }
        label(LABEL_ROW+i,i==3 && !bh ? "BHP1 Wait":text);
    }
    _Static_assert(TITLE_MAX>=33,"AT row capacity");
    char at[TITLE_MAX]="AT ";
    unsigned n=3+v060_par_text(at+3,v060_translate(UINT64_C(0xa162d4000)));
    at[n++]=' ';
    v060_par_text(at+n,v060_translate(UINT64_C(0xa165ff000)));
    label(LABEL_ROW+13,at);
    static const char *const names[]={"Press us ","Start us ","End us ","A us ","B us ",
        "Timer us ","Count us ","Op9 us ","Submit us ","Done us ","Skip ","Error ","WAV bytes "};
    uint64_t marks[13];
    v060_wind_diagnostics(marks);
    for (unsigned i=0;i<13;i++) {
        char text[TITLE_MAX], digits[20];
        unsigned k=append(text,0,names[i]), len=0;
        uint64_t x=marks[i];
        do { digits[len++]=(char)('0'+x%10); x/=10; } while (x);
        while (len) text[k++]=digits[--len];
        text[k]=0;
        label(LABEL_ROW+14+i,text);
    }
}
#else
static unsigned wave_app(unsigned row) {
    for (unsigned i=0;i<app_count;i++) {
        const char *id=z5_packages[apps[i].index].id;
        if ((row==0 ? !memcmp(id,"demo",5):!memcmp(id,"hello",6)) &&
            z5_slot_online(apps[i].index)) return i;
    }
    return app_count;
}
static void dev_labels(bool zh) {
    static const char *const names[][5]={
        {"2A calls ","Neutral OK ","Overrides ","Last mask ","Native ctrl "},
        {"2A 调用 ","自然命中 ","已替换 ","状态位 ","原始控制 "}};
    unsigned demo=wave_app(0),hello=wave_app(1);
    label(LABEL_ROW,demo==app_count ? (zh ? "屏幕测试 未安装":"Demo not loaded"):
          apps[demo].focus ? (zh ? "暂停 (Demo)":"Pause (Demo)"):(zh ? "屏幕测试 (Demo)":"Screen test (Demo)"));
    char text[TITLE_MAX];
    if (hello==app_count) append(text,0,zh ? "Hello 测试 未安装":"Hello not loaded");
    else number(text,append(text,0,zh ? "Hello 测试 ":"Hello test "),atomic_load(&apps[hello].presses));
    label(LABEL_ROW+1,text);
    label(LABEL_ROW+2,atomic_load(&zsp_log.revoked) ? (zh ? "已停用":"Disabled"):
          (zh ? "运行中 / 按此更新":"Running / OK to update"));
    unsigned values[5];
    ux_preview_stats(values);
    for (unsigned i=0;i<5;i++) {
        unsigned n=append(text,0,names[zh][i]);
        if (i<3) number(text,n,values[i]);
        else {
            n=append(text,n,"0x");
            for (unsigned j=8;j;j--) text[n++]="0123456789ABCDEF"[(values[i]>>(4*(j-1)))&15];
            text[n]=0;
        }
        label(LABEL_ROW+3+i,text);
    }
}
static FxResult dev_activate(unsigned row) {
    unsigned index=wave_app(row);
    if (index==app_count) return FX_EMPTY;
    App *app=&apps[index];
    if (!row) {
        ui->selected=index;
        ui->scene=true;
        if (app->focus) { blur(app); return FX_OK; }
        FxResult r=fx_ui_focus_open(app->owner,app->root,&app->focus);
        if (r==FX_OK) {
            /* The module may be asleep in poll with no timer armed.
             * Publish focus before waking the worker, just like Play. */
            z5_add(&z5_metrics[app->index][3],1);
            atomic_store(&wake[app->index],1);
        }
        return r;
    }
    unsigned count=0,revision=0;
    FxResult r=fx_ui_snapshot(app->owner,ui->controls,Z5_CONTROLS,&count,&revision);
    if (r!=FX_OK) return r;
    for (unsigned i=0;i<count;i++) {
        FxUiControl *c=&ui->controls[i];
        if (c->parent!=app->root || c->kind!=FX_UI_ACTION ||
            (c->flags&(FX_UI_ENABLED|FX_UI_VISIBLE))!=(FX_UI_ENABLED|FX_UI_VISIBLE)) continue;
        r=fx_ui_route_observed(app->owner,c,revision,FX_INPUT_ACTIVATE,0);
        if (r==FX_OK) {
            z5_add(&app->queued,1);
            z5_add(&z5_ui->queued,1);
            ++z5_ui->actions;
            atomic_store(&wake[app->index],1);
        }
        return r;
    }
    return FX_EMPTY;
}
#endif
#endif
static void settings_labels(void) {
    bool zh=chinese();
    if (wave_page==W_AF) af_labels(zh);
#ifdef Z5_V052
    else if (wave_page==W_WIRELESS) wireless_labels(zh);
#endif
#ifdef Z5_DEV
    else if (wave_page==W_DEV) dev_labels(zh);
#endif
    else {
        unsigned mode=ux_mode();
#ifdef Z5_V052
        EmuOptions v=em_unpack(ux_options());
        const char *name=ux_recipe_name(false);
        for (unsigned i=0;i<ui->physical_rows;i++) {
            unsigned action=wave_action(wave_page,i);
            const char *s=action==W_BACK ? wave_readonly(zh,wave_page,i):wave_control(zh,action);
#ifdef Z5_V060
            const char *value=v060_value_text(zh,action,mode,v,name);
#else
            const char *value=wave_value(zh,action,mode,v,name);
#endif
            if (value) label(LABEL_VALUE+i,value);
            const char *notice=NULL;
            if (action!=W_BACK && (action==wave_last || (action==UX_ACT_PREVIEW && ux_error()==2)))
                notice=wave_notice(zh,ux_pending(),ux_error()==4,false,ux_error());
            label(LABEL_ROW+i,notice ? notice:s);
        }
#else
        for (unsigned i=0;i<ui->physical_rows;i++) {
            unsigned action=wave_action(wave_page,i);
            const char *s=action==W_BACK ? wave_readonly(zh,wave_page,i):wave_toggle(zh,action,mode);
            const char *notice=NULL;
            if (action!=W_BACK && (action==wave_last || (action==2 && ux_error()==2)))
                notice=wave_notice(zh,ux_pending(),ux_error()==4,false,ux_error());
            label(LABEL_ROW+i,notice ? notice:s);
        }
#endif
    }
    label(LABEL_BACK,zh ? "返回上级":"Back");
}
static uint32_t wave_safe(void *p) {
    (void)p;
    if (z5_ui_owner() && fx_native_page_row_index(SLOT(ZUI_MAIN))==W_SAFE)
        z5_ui->last_route=m3_settings_request(M3_SAFE) ? FX_OK:FX_BUSY;
    return 1;
}
static void wave_activate(unsigned row) {
#ifdef Z5_V052
    if (wave_page==W_AF && (row==10 || row==11)) {
        z5_ui->last_route=af_toggle(row==10 ? V52_BH:V52_WOLF) ? FX_OK:FX_BUSY;
        return;
    }
    if (wave_page==W_WIRELESS) {
        WdView wv;
        wd_view(&wv);
        if (row==0) wd_request_toggle();
        else if (row==1) {
            if (wv.state==5 || wv.state==12) wd_qr_ok_action();
            else wd_request_toggle();
        } else if (row==2) wd_toggle_p2f_pill();
        else if (row==3) wd_toggle_prefer_raw();
        else if (row==4) {
            if (wv.state==11) wd_request_switch_ap();
            else if ((wv.state==5 || wv.state==12) && wv.qr_two_stage) wd_toggle_qr_stage();
            else wd_cycle_cfg_mode();
        } else if (row==5 && wv.state==11 && wv.peer_count>0) {
            wd_request_push_peer(1u);
        } else if (row==7) wd_request_stop();
        z5_ui->last_route=FX_OK;
        return;
    }
#endif
    if (wave_page==W_AF && row<=8) {
        if (atomic_load(&zsp_log.ready) && !zsp_items.status[row])
            z5_ui->last_route=zsp_select(row) ? FX_OK:FX_BUSY;
#ifdef Z5_V060
        if (atomic_load(&zsp_log.request)) wave_notify();
#endif
        return;
    }
#ifdef Z5_DEV
#ifdef Z5_V060
    if (wave_page==W_DEV) { wave_notify(); return; }
#else
    if (wave_page==W_DEV && row<2) {
        z5_ui->last_route=dev_activate(row);
        return;
    }
#endif
#endif
    unsigned action=wave_action(wave_page,row);
    if (action!=W_BACK) {
#ifdef Z5_V052
        if (ux_request(action)) {
            wave_last=action;
            z5_ui->last_route=FX_OK;
        } else z5_ui->last_route=FX_BUSY;
#else
        wave_last=action;
        z5_ui->last_route=ux_request(action) ? FX_OK:FX_BUSY;
#endif
    }
}
