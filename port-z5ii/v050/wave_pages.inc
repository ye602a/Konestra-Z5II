// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* APPMENU only. The parent owns independent IDs, the one child slot
 * is projected before entry. No GUI re-lock or SD access in a callback. */
#ifdef Z5_V052
#include "../v052/af.h"
#endif
static bool chinese(void) {
    return *(const volatile uint32_t *)0xa03058e28ull==8;
}
static unsigned wave_page;
static unsigned wave_last=W_BACK;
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
            else if (!zh) name=e->en;
            else name=wave_sc_name(e->zh) ? e->zh:"主体";
        }
        append(text,append(text,pos," "),name);
        label(LABEL_ROW+i,text);
    }
    unsigned code=atomic_load(&zsp_log.result);
    char text[TITLE_MAX];
    const char *status;
    if (atomic_load(&zsp_log.revoked)) status=zh ? "已停用":"Disabled";
    else if (atomic_load(&zsp_log.request)) status=zh ? "切换中 按此更新":"Switching / OK to update";
    else if (code==Z_DEFERRED) status=zh ? "已保存 重启生效":"Saved / Restart to apply";
    else if (code==Z_BUSY) status=zh ? "退回取景再试":"Return to live view and retry";
    else if (code==Z_VOLATILE) status=zh ? "本次有效 未保存":"Active / Not saved";
    else if (code) status=zh ? "请检查存储卡":"Check card";
    else if (active==ZSP_LEGACY) status=zh ? "传统主体 754":"Legacy subject 754";
    else {
        number(text,append(text,0,zh ? "当前主体 ":"Current subject "),active);
        status=text;
    }
    label(LABEL_ROW+9,status);
#ifdef Z5_V052
    label(LABEL_ROW+10,(af_options&V52_BH) ? "FurryKON BH-02d ON":"FurryKON BH-02d OFF");
    label(LABEL_ROW+11,(af_options&V52_WOLF) ? "Wolf Icon ON":"Wolf Icon OFF");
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
static void settings_labels(void) {
    bool zh=chinese();
    if (wave_page==W_AF) af_labels(zh);
#ifdef Z5_DEV
    else if (wave_page==W_DEV) dev_labels(zh);
#endif
    else {
        unsigned mode=ux_mode();
        for (unsigned i=0;i<ui->physical_rows;i++) {
            unsigned action=wave_action(wave_page,i);
            const char *s=action==W_BACK ? wave_readonly(zh,wave_page,i):wave_toggle(zh,action,mode);
            const char *notice=NULL;
            if (action!=W_BACK && (action==wave_last || (action==2 && ux_error()==2)))
                notice=wave_notice(zh,ux_pending(),ux_error()==4,false,ux_error());
            label(LABEL_ROW+i,notice ? notice:s);
        }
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
#endif
    if (wave_page==W_AF && row<=8) {
        if (atomic_load(&zsp_log.ready) && !zsp_items.status[row])
            z5_ui->last_route=zsp_select(row) ? FX_OK:FX_BUSY;
        return;
    }
#ifdef Z5_DEV
    if (wave_page==W_DEV && row<2) {
        z5_ui->last_route=dev_activate(row);
        return;
    }
#endif
    unsigned action=wave_action(wave_page,row);
    if (action!=W_BACK) {
        wave_last=action;
        z5_ui->last_route=ux_request(action) ? FX_OK:FX_BUSY;
    }
}
