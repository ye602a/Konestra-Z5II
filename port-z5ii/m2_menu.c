// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "z5_atomic.h"
/* Two verified dormant native page slots. Rebuild the child only while the
 * parent is active. All projected labels have GUI-owned stable storage. */
#include "m2_base.h"
#ifdef Z5_M3_SD
#include "m3_display.h"
#endif
#include "fenestra_memory.h"
#include "fenestra_native_menu.h"
#include "fenestra_native_font.h"
#include "bindings.h"
#include "menu.h"
#include "m2_sd.h"
static void refresh_power(void);
#include "session.h"
#include "z5_slim_menu_text.h"
#ifdef Z5_V060
#include "v060/v060_runtime.h"
#undef Z5_SLOTS
#define Z5_SLOTS 93u
#endif
static _Atomic uintptr_t *callback;

#define READ(a) (*(volatile uintptr_t *)(uintptr_t)(a))
#define CALL(a, ret, ...) ((ret (*)(__VA_ARGS__))(uintptr_t)(a))
#define SLOT(id) ((FxNativePage *)(uintptr_t)(ZUI_ROOT + sizeof(FxNativePage) * (id)))

enum {
    N = ZUI_STOCK_TEXT_COUNT, L = ZUI_STOCK_LANGUAGE_COUNT, S = ZUI_SETUP_STOCK_ROW_COUNT,
    LABEL_MAIN=N, LABEL_BACK,
#ifdef Z5_M3_SD
    LABEL_HUD, LABEL_SETTINGS, ID_SETTINGS=0x7ff1, ID_HUD=0x7ff2, LABEL_FIRST=LABEL_SETTINGS+1,
#else
    LABEL_FIRST,
#endif
    LABEL_ROW=LABEL_FIRST+Z5_MODULES,
    ID_ENTRY=0x7ffe, ID_MODULE=0x7f70, ID_BACK=0x7ff3, ID_ACTION=0x7fa0,
#if defined(Z5_WAVE1) && defined(Z5_V060)
    LABEL_VALUE=LABEL_ROW+FX_NATIVE_ROWS,
    LABEL_HOME=LABEL_VALUE+FX_NATIVE_ROWS,
    LABEL_AF_VAL=LABEL_HOME+8,
    LABEL_FILM=LABEL_AF_VAL+1,
    LABEL_SHOOT_VAL=LABEL_FILM+1,
    LABEL_WD_VAL=LABEL_SHOOT_VAL+1,
    LABEL_SYS_VAL=LABEL_WD_VAL+1,
    LABEL_END=LABEL_SYS_VAL+1,
#elif defined(Z5_WAVE1) && defined(Z5_V052)
    LABEL_VALUE=LABEL_ROW+FX_NATIVE_ROWS,
    LABEL_HOME=LABEL_VALUE+FX_NATIVE_ROWS,
    LABEL_FILM=LABEL_HOME+8,
    LABEL_AF_VAL=LABEL_FILM+1,
    LABEL_WD_VAL=LABEL_AF_VAL+1,
    LABEL_END=LABEL_WD_VAL+1,
#elif defined(Z5_WAVE1)
    LABEL_HOME=LABEL_ROW+FX_NATIVE_ROWS, LABEL_END=LABEL_HOME+7,
#else
    LABEL_END=LABEL_ROW+FX_NATIVE_ROWS,
#endif
    TITLE_MAX=48
};
#ifdef Z5_M3_SD
static _Atomic unsigned summary[Z5_MODULES];
static Z5SceneFailure failure[Z5_MODULES]; /* APPMENU only */
#endif
typedef struct {
    FxPlatformOwner *owner;
    unsigned index, root;
    _Atomic unsigned presses;
#ifdef Z5_DYNAMIC
    _Atomic unsigned queued, consumed;
#endif
    uint64_t focus;
} App;
typedef struct {
    FxNativeDescriptor setup;
    FxNativeRow rows[S+1];
    uintptr_t events[S+1];
    FxNativeEvent nav[FX_NATIVE_EVENTS],entry[FX_NATIVE_EVENTS];
    FxNativeMenu main,child;
    FxNativeMenuProfile profile;
    FxNativeTextBank *bank;
    z5_slim_text_table texts;
    z5_slim_text_slot slots[Z5_SLOTS];
#ifdef Z5_DYNAMIC
    /* Only these IDs have publishers. The remaining reserved slots resolve
     * to the slim table's empty string until a page uses them. */
    z5_dynamic_text dynamic[LABEL_END-N];
    uint16_t halves[LABEL_END-N][Z5_TEXT_BANKS*TITLE_MAX];
#ifdef Z5_M2_FULL
    uint16_t titles[Z5_MODULES][TITLE_MAX];
    _Atomic(const uint16_t *) loan[LABEL_END-N];
#else
    uint16_t rendered[LABEL_END-N][TITLE_MAX];
#endif
    unsigned physical_rows;
#else
    uint16_t labels[Z5_SLOTS][TITLE_MAX];
#endif
    FxUiControl controls[Z5_CONTROLS];
    uint32_t map[Z5_CONTROLS], count,revision,selected;
#ifdef Z5_M3_SD
    bool settings;
    bool cancel_row[FX_NATIVE_ROWS];
#endif
    unsigned terminal;
    bool scene;
} Resources;
static Resources *ui;
static App apps[Z5_MODULES];
static unsigned app_count;
#ifdef Z5_DYNAMIC
static struct { FxPlatformOwner *owner; unsigned root,revision; } pending[Z5_MODULES];
static _Atomic unsigned power_owner;
#endif
#ifdef Z5_WAVE1
/* Keep the observer's scalar layout while omitting the HUD row. */
__attribute__((used,retain))
#endif
char z5_hud[TITLE_MAX];
static _Atomic unsigned wake[Z5_MODULES];
bool z5_wake(unsigned index) { return z5_take(&wake[index],0)!=0; }
static _Atomic uint32_t cancelled;
volatile Z5MenuLog *z5_ui;
/* Per-owner scalars for the isolated QMP harness, outside the FX10 page. */
_Atomic uint32_t z5_metrics[Z5_MODULES][4];

void z5_menu_init(uintptr_t address) {
    callback = (_Atomic uintptr_t *)(address + sizeof(Z5MenuLog));
    z5_ui = (volatile Z5MenuLog *)address;
    *z5_ui = (Z5MenuLog){.magic=0x35554946u, .version=1u, .stage_offset=ZUI_STAGE};
}

static void *reserve(void *ctx, uint32_t bytes) {
    (void)ctx;
    return CALL(Z5_ALLOC, void *, uint32_t, uint32_t)(bytes, 0u);
}

static void drop(void *ctx, void *block) {
    (void)ctx;
    if (block) CALL(Z5_FREE, void, void *)(block);
}

static void lock(void) {
    CALL(ZUI_GUI_LOCK_FN, void, void *)((void *)(uintptr_t)ZUI_GUI_MUTEX);
}

static void unlock(void) {
    CALL(ZUI_GUI_UNLOCK_FN, void, void *)((void *)(uintptr_t)ZUI_GUI_MUTEX);
}

void z5_menu_cancel(void) {
    atomic_store(&cancelled, 1u);
    atomic_store(callback, 0);
}

int z5_menu_pending(void) { return atomic_load(&cancelled) ? -1 : 0; }
static bool stopped(void) { return atomic_load(&cancelled) || z5_aborted(); }

FxResult z5_register(unsigned i,FxPlatformOwner *owner,unsigned *count) {
#ifdef Z5_DYNAMIC
    if (i>=Z5_MODULES || !owner || !count) return FX_ARGUMENT;
#else
    if (app_count>=Z5_MODULES || i>=Z5_MODULES || !owner || !count) return FX_ARGUMENT;
#endif
    FxUiControl snapshot[Z5_CONTROLS];
    uint32_t revision=0;
    FxResult r=fx_ui_snapshot(owner,snapshot,Z5_CONTROLS,count,&revision);
    if (r!=FX_OK) return r;
    for (unsigned k=0;k<*count;++k) {
        FxUiControl *c=&snapshot[k];
        if (c->kind!=FX_UI_PAGE || c->parent || !(c->flags&FX_UI_VISIBLE)) continue;
#ifdef Z5_DYNAMIC
        pending[i].owner=owner;
        pending[i].root=c->id;
        pending[i].revision=revision;
#else
        apps[app_count++]=(App){.owner=owner,.index=i,.root=c->id};
        z5_ui->revision=revision;
#endif
        return FX_OK;
    }
    return FX_EMPTY;
}

/* Registration is serialized before the next worker starts. A headless
 * package can precede the first resident UI task in directory order. */
#ifdef Z5_DYNAMIC
/* Only the loader appends to the publication list, never a late worker. */
void z5_adopt(unsigned i) {
    if (i>=Z5_MODULES || app_count>=Z5_MODULES || !pending[i].root) return;
    apps[app_count++]=(App){.owner=pending[i].owner,.index=i,.root=pending[i].root};
    z5_ui->revision=pending[i].revision;
    if (app_count==1) atomic_store(&power_owner,i+1);
}
bool z5_power_owner(unsigned i) { return atomic_load(&power_owner)==i+1; }
#else
bool z5_power_owner(unsigned i) { return apps[0].index==i; }
#endif

#ifdef Z5_M3_SD
void z5_scene_summary(unsigned i,unsigned commands) {
    atomic_store(&summary[i],commands);
}
#endif
void z5_scene_frame(unsigned i,unsigned commands) {
#ifdef Z5_M3_SD
    atomic_store(&summary[i],0);
#endif
    atomic_store(&z5_metrics[i][1],commands);
    z5_add(&z5_metrics[i][0],1);
}

void z5_input_consumed(unsigned i) {
    for (unsigned j=0;j<app_count;++j) if (apps[j].index==i) {
        unsigned presses=z5_add(&apps[j].presses,1)+1;
        z5_ui->counter=presses;
#ifdef Z5_DYNAMIC
        z5_add(&apps[j].consumed,1);
#ifdef Z5_V050
        z5_add((volatile _Atomic unsigned *)&z5_ui->consumed,1);
#else
        __atomic_fetch_add(&z5_ui->consumed,1,__ATOMIC_RELAXED);
#endif
#else
        z5_ui->consumed++;
#endif
        break;
    }
}

#ifdef Z5_V060
static const char *stock_font_label(const char *s) {
    static const char *const replacements[][2]={
        /* F2 has uppercase J but no lowercase j, Q or Y. */
        {"Subject Detection","SUBJECT DETECTION"},{"QWERTY","PC"},
        {"兽装专属图标","专属图标"},{"快捷校准替换为胶片","Shortcut PC -> Film"},
        {"Emulora 物理胶片","Emulora Film"},{"物理胶片","Film Stock"},{"原厂优化校准","Stock Picture Controls"},
        {"原厂 9 档网格","9 种网格"},{"长曝光游标样式","长曝光显示"},
        {"2B 暗房","2B 暗色"},{"2C 暗房","2C 暗色"},
        {"原厂红","红色"},{"高亮青","蓝绿色"},{"原厂 0","默认 0"},
        {"Wi-Fi 未就绪","无 Wi-Fi"},
#ifdef Z5_DEV
        {"系统诊断","系统状态"},
#endif
        {"原厂飞机","默认飞机"}
    };
    if (s && !v060_font_online()) {
        for (unsigned i=0;i<sizeof replacements/sizeof *replacements;i++) {
            const char *a=replacements[i][0],*b=s;
            while (*a && *a==*b) { a++; b++; }
            if (!*a && !*b) return replacements[i][1];
        }
    }
    return s;
}
#endif
static void label(unsigned id,const char *s) {
#ifdef Z5_V060
    s=stock_font_label(s);
#endif
    unsigned i=id-N;
    if (i>=Z5_SLOTS) return;
#ifdef Z5_DYNAMIC
    if (i>=sizeof ui->dynamic/sizeof *ui->dynamic) return;
#ifdef Z5_M2_FULL
    if (id>=LABEL_FIRST && id<LABEL_ROW) {
        uint16_t *title=ui->titles[id-LABEL_FIRST];
        ui->slots[i].label=title;
        ui->slots[i].bytes=z5_ascii_utf16(title,TITLE_MAX,s);
        return;
    }
#endif
    z5_dynamic_text *d=&ui->dynamic[i];
    if (!ui->slots[i].dynamic) {
        if (!z5_slim_text_init(d,ui->halves[i],TITLE_MAX)) return;
        ui->slots[i].dynamic=d;
    }
#ifdef Z5_M2_FULL
    /* Skip unchanged projections so an entry key release cannot consume
     * the only unpinned half before the first real edit. */
    const uint16_t *current=d->buf[atomic_load(&d->active)];
#ifdef Z5_M3_SD
    uint16_t tmp[TITLE_MAX];
    unsigned bytes=z5_ascii_utf16(tmp,TITLE_MAX,s);
    if (memcmp(tmp,current,bytes+2u)) (void)z5_slim_text_update(d,s);
#else
    unsigned k=0;
    while (k<TITLE_MAX-1 && s[k] && current[k]==(unsigned char)s[k]) ++k;
    if (current[k] || s[k]) (void)z5_slim_text_update(d,s);
#endif
#else
    const uint16_t *src;
    uint32_t bytes;
    if (!z5_slim_text_update(d,s) ||
        z5_slim_text_resolve(&ui->texts,0,(int32_t)id,&src,&bytes,NULL,NULL)!=Z5_TEXT_BORROWED) return;
    /* Only pre-publication or GUI callbacks write this native render copy.
     * Workers publish scalar metrics, never a native pointer or string. */
    memcpy(ui->rendered[i],src,bytes+2u);
    z5_slim_text_release(d,src);
#endif
#else
    ui->slots[i].label=ui->labels[i];
    ui->slots[i].bytes=z5_ascii_utf16(ui->labels[i],TITLE_MAX,s);
#endif
}

#ifdef Z5_V050
#include "v050/publish.h"
#ifdef Z5_WAVE1
#include "v050/ux.h"
#endif
extern bool v050_running(void);
static bool installed; /* protected by the native GUI mutex */
#endif
static void text(int32_t language,int32_t id,const uint16_t **p,uint32_t *n) {
#ifdef Z5_V050
    if ((unsigned)id<N) {
        ((void (*)(int32_t,int32_t,const uint16_t **,uint32_t *))0x401f8048)(language,id,p,n);
        return;
    }
#ifdef Z5_V060
    if (v060_help_resolve(v060_font_online()?language:0,id,!stopped() && v050_running(),p,n)) return;
#endif
    if ((unsigned)id-N>=Z5_SLOTS || stopped() || !v050_running()) {
        static const uint16_t blank;
        if (p) *p=&blank;
        if (n) *n=0;
        return;
    }
#endif
#ifdef Z5_DYNAMIC
    if (z5_slim_text_resolve(&ui->texts,language,id,p,n,NULL,NULL)==Z5_TEXT_BORROWED) {
        unsigned i=(unsigned)id-N;
#ifdef Z5_M2_FULL
        /* Native UI holds this half until its next resolve of the same ID. */
        const uint16_t *prev=z5_loan(&ui->loan[i],*p);
        if (prev) z5_slim_text_release(ui->slots[i].dynamic,prev);
#else
        z5_slim_text_release(ui->slots[i].dynamic,*p);
        *p=ui->rendered[i];
#endif
    }
#else
    (void)z5_slim_text_resolve(&ui->texts,language,id,p,n,NULL,NULL);
#endif
}

static unsigned append(char *dst,unsigned pos,const char *s) {
    while (*s && pos<TITLE_MAX-1) {
        unsigned char c=(unsigned char)*s++;
#ifdef Z5_M3_SD
        dst[pos++]=(c<32 || c==127) ? '?' : (char)c;
#else
        dst[pos++]=(c<32 || c>126) ? '?' : (char)c;
#endif
    }
    dst[pos]=0;
    return pos;
}
static unsigned number(char *dst,unsigned pos,unsigned value) {
    char digits[11]={0};
    unsigned j=10;
    do { digits[--j]=(char)('0'+value%10); value/=10; } while (value);
    return append(dst,pos,digits+j);
}
#ifdef Z5_WAVE1
#include "v050/wave_menu.h"
static void home_labels(void);
#ifdef Z5_V052
static void wave_widgets(FxNativePage *page);
static uint32_t wave_scene_or_repaint(void *);
extern void wd_clear_qr_overlay(void);
extern void wd_gui_paint_qr_if_active(void);
extern void wd_gui_check_qr_repaint(void);
extern bool wd_qr_is_active(void);
extern bool z5_scene_has_queued(void);
#endif
static void refresh_power(void) { home_labels(); }
#else
static void refresh_power(void) {
    for (unsigned j=0;j<app_count;++j) {
        char name[TITLE_MAX];
#ifdef Z5_M3_SD
        append(name,0,z5_packages[apps[j].index].id);
#else
        unsigned n=append(name,0,z5_packages[apps[j].index].id);
#endif
        if (name[0]>='a' && name[0]<='z') name[0]-=32;
#ifndef Z5_M3_SD
        Z5PowerSnapshotV1 s;
#ifdef Z5_DYNAMIC
        Z5External ext;
        if (!j && z5_power_read_local(&z5_power_cache,&s,&ext)) {
            char title[48];
            power_title(title,sizeof title,&s,ext);
#else
        if (!j && z5_power_hud_read_snapshot(&z5_power_cache,&s)) {
            char title[48];
            power_title(title,sizeof title,&s);
#endif
            if (title[5]) append(name,n,title+5);
        }
        if (!j) append(z5_hud,0,name);
#endif
        label(LABEL_FIRST+j,name);
    }
#ifdef Z5_M3_SD
    Z5PowerSnapshotV1 sample;
    Z5External ext;
    if (z5_power_read_local(&z5_power_cache,&sample,&ext) && sample.valid) {
        size_t used=z5_power_format_hud(&sample,z5_hud,sizeof z5_hud);
        if (ext.known && ext.active && used<TITLE_MAX) append(z5_hud,(unsigned)used," EXT");
    } else append(z5_hud,0,"Power: N/A");
    label(LABEL_HUD,z5_hud);
    label(LABEL_SETTINGS,"Settings");
#endif
}
#endif
static FxResult text_resources(void) {
    const uintptr_t *attrs=(const uintptr_t *)ZUI_OLD_ATTRS;
    const uint8_t *font=(const uint8_t *)ZUI_OLD_FONTS;
    ui->texts=(z5_slim_text_table){ui->slots,Z5_SLOTS,true};
    label(LABEL_MAIN,"Fenestra");
    label(LABEL_BACK,"Back");
    refresh_power();
    z5_ui->languages=L;
    z5_ui->labels=Z5_SLOTS;
#ifdef Z5_V060
    enum { capacity=N+256, roots=sizeof(FxNativeTextBank)+L*sizeof(uintptr_t),
           bytes=roots+21*capacity };
    _Static_assert(bytes==68979, "C120 text bank layout");
    if (font[ZUI_SETUP_TEMPLATE_TEXT_ID] || ((const uint8_t *)attrs[1])[ZUI_SETUP_FIRST_TEXT_ID])
        return FX_INTEGRITY;
    /* The ROM font suffix and five unique attribute rows are read-only.
     * 0,8,9,10 are identical. No grow or per-row free is permitted. */
    for (unsigned j=0;j<capacity;j++) {
        if (j>=N && font[j]) return FX_INTEGRITY;
        for (unsigned i=0;i<L;i++) {
            if (attrs[i]<0x40160000 || attrs[i]>0x44d96975u-capacity) return FX_INTEGRITY;
            if (j<N && (i==0 || i==9 || i==10) &&
                ((const uint8_t *)attrs[i])[j]!=((const uint8_t *)attrs[8])[j]) return FX_INTEGRITY;
            if (j>=N && (i==7 || i==8 || i==11 || i==24 || i==27) &&
                ((const uint8_t *)attrs[i])[j]) return FX_INTEGRITY;
        }
    }
    FxNativeTextBank *bank=reserve(NULL,bytes);
    if (!bank) return FX_BUDGET;
    memset(bank,0,bytes);
    bank->stock=N; bank->capacity=capacity; bank->languages=L;
    bank->retained_bytes=bank->bytes=bytes;
    bank->attributes=(uintptr_t *)(bank+1);
    bank->fonts=(uint8_t *)font;
    uint8_t *row=(uint8_t *)bank+roots;
    for (unsigned i=0;i<L;i++) {
        if (i==0 || i==9 || i==10) bank->attributes[i]=attrs[8];
        else if (i==7 || i==8 || i==11 || i==24 || i==27) bank->attributes[i]=attrs[i];
        else {
            memcpy(row,(const void *)attrs[i],N);
            bank->attributes[i]=(uintptr_t)row;
            row+=capacity;
        }
    }
    ui->bank=bank;
    return FX_OK;
#else
    return fx_native_text_bank_create((FxIndexMemory){NULL,reserve,drop},font,attrs,
            N,L,N+Z5_SLOTS,font[ZUI_SETUP_TEMPLATE_TEXT_ID],
            ((const uint8_t *)attrs[1])[ZUI_SETUP_FIRST_TEXT_ID],&ui->bank);
#endif
}

#ifdef Z5_M3_SD
#include "m3_ui_owner.h"
static bool gui_task(bool opened_main) {
    uintptr_t ctx;
    __asm__ volatile("mrs %0,tpidr_el1":"=r"(ctx));
    return m3_ui_matches(ctx ? *(const volatile uintptr_t *)ctx:0,opened_main);
}
bool z5_ui_owner(void) {
    return !stopped() && gui_task(false);
}
#endif

static uint32_t idle(void *p) { (void)p; return 1; }
static uint32_t opened(void *p) {
    if (stopped()) return 1;
#ifdef Z5_M3_SD
    if (!gui_task(p==SLOT(ZUI_MAIN))) return 1;
#endif
    refresh_power();
#if defined(Z5_WAVE1) && defined(Z5_V052)
    wave_widgets(p);
#endif
    if (p==SLOT(ZUI_MAIN)) ++z5_ui->main_open;
    if (p==SLOT(ZUI_HELLO)) ++z5_ui->hello_open;
    return 1;
}
static void blur(App *app) {
    if (app->focus) {
        (void)fx_ui_focus_close(app->owner,app->focus);
        app->focus=0;
        atomic_store(&wake[app->index],1);
    }
}
#ifdef Z5_M2_FULL
static void release_rows(void) {
    for (unsigned i=LABEL_ROW-N;i<LABEL_ROW-N+FX_NATIVE_ROWS;++i) {
        const uint16_t *old=z5_loan(&ui->loan[i],NULL);
        if (old) z5_slim_text_release(ui->slots[i].dynamic,old);
    }
#if defined(Z5_WAVE1) && defined(Z5_V052)
    for (unsigned i=LABEL_VALUE-N;i<LABEL_VALUE-N+FX_NATIVE_ROWS;++i) {
        const uint16_t *old=z5_loan(&ui->loan[i],NULL);
        if (old) z5_slim_text_release(ui->slots[i].dynamic,old);
    }
#endif
}
#endif
#ifdef Z5_V060
static void qr_navigation(bool on);
extern bool z5_erase_qr(void);
#endif
static uint32_t closed(void *p) {
#ifdef Z5_M3_SD
    if (!z5_ui_owner()) return 1;
#endif
#if defined(Z5_WAVE1) && defined(Z5_V052)
    if (p==SLOT(ZUI_HELLO)) {
        wd_clear_qr_overlay();
#ifdef Z5_V060
        qr_navigation(false);
#endif
    }
#endif
#ifdef Z5_M2_FULL
    if (p==SLOT(ZUI_HELLO)) release_rows();
#endif
    if (p==SLOT(ZUI_HELLO) && !stopped()
#ifdef Z5_M3_SD
#ifdef Z5_WAVE1
        && ui->scene && ui->selected<app_count
#else
        && !ui->settings && ui->selected<app_count
#endif
#endif
       ) blur(&apps[ui->selected]);
    ++z5_ui->close;
    return 1;
}
static uint32_t enter_main(void *p) {
    (void)p;
    if (!stopped()) refresh_power();
    ++z5_ui->setup_enter;
    return 1;
}
static uint32_t go_back(void *p) {
    (void)p;
#if defined(Z5_WAVE1) && defined(Z5_V052)
    wd_clear_qr_overlay();
#endif
    if (!stopped() && app_count) blur(&apps[ui->selected]);
    ++z5_ui->back;
    return 1;
}
static uint32_t released(void *);
static uint32_t activate(void *);
#ifdef Z5_M3_SD
bool z5_scene_focused(unsigned index,const FxUiFocus *focus) {
    if (stopped() ||
#ifndef Z5_WAVE1
        ui->settings ||
#endif
        !ui->scene || ui->selected>=app_count) return false;
    App *app=&apps[ui->selected];
    return app->index==index && app->focus && (app->focus>>33)==focus->epoch &&
        app->root==focus->control && z5_slot_online(index);
}
void z5_scene_fallback(unsigned index,unsigned commands) {
    Z5SceneFailure current=z5_scene_failure();
    bool changed=memcmp(&failure[index],&current,sizeof current)!=0;
    failure[index]=current;
    if (!z5_take(&summary[index],commands) || changed) (void)released(NULL);
}
#endif
static const uintptr_t callbacks[]={(uintptr_t)opened,(uintptr_t)closed,(uintptr_t)idle,
                                    (uintptr_t)idle,(uintptr_t)idle};
static void navigation(FxNativeMenu *m,unsigned back,bool child) {
    unsigned n=ui->terminal;
    for (unsigned row=0;row<m->descriptor.count;++row) {
        FxNativeEvent *events=m->handlers[row];
        if (child) {
#ifdef Z5_M3_SD
#if defined(Z5_WAVE1) && defined(Z5_V052)
            events[n+2]=events[n];
            events[n+1]=(FxNativeEvent){Z5_SCENE_EVENT,(uintptr_t)wave_scene_or_repaint,0,ZUI_MENU_STAY_SELECTOR};
#else
            if (ui->scene
#ifndef Z5_WAVE1
                && !ui->settings
#endif
                ) {
                events[n+2]=events[n];
                events[n+1]=(FxNativeEvent){Z5_SCENE_EVENT,(uintptr_t)z5_scene_gui_draw,0,ZUI_MENU_STAY_SELECTOR};
            } else
            events[n+1]=events[n];
#endif
#else
            events[n+1]=events[n];
#endif
            events[n]=(FxNativeEvent){677,(uintptr_t)released,0,ZUI_MENU_STAY_SELECTOR};
        }
        for (unsigned i=0;i<n;++i) {
            FxNativeEvent *e=&events[i];
            if (e->event==682 || e->event==689 || e->event==716) {
                e->condition=0;
                e->callback=(uintptr_t)go_back;
                e->next=back;
            }
        }
    }
}
static void row_label(App *app,unsigned row,const FxUiControl *c) {
    char buf[TITLE_MAX];
    unsigned n=append(buf,0,c->label);
#ifdef Z5_M3_SD
    if (c->kind==FX_UI_DIALOG) {
        if (c->text[0]) n=append(buf,append(buf,n," "),c->text);
        append(buf,n<TITLE_MAX-6 ? n : TITLE_MAX-6," [OK]");
    }
    else
#endif
    if (c->kind==FX_UI_SWITCH) append(buf,n,c->value ? " On" : " Off");
    else if (c->kind==FX_UI_CHOICE && c->value<FX_UI_OPTIONS && c->value<c->option_count)
        append(buf,append(buf,n," "),c->options[c->value]);
    else if (c->text[0]) append(buf,append(buf,n," "),c->text);
    else if (c->kind==FX_UI_ACTION && app->index<z5_count &&
             !memcmp(z5_packages[app->index].digest,(const uint8_t[])Z5_HELLO_DIGEST,32))
        number(buf,append(buf,n," "),atomic_load(&app->presses));
    label(LABEL_ROW+row,buf);
}
static void scene_label(App *app) {
    char buf[TITLE_MAX];
    unsigned frames=atomic_load(&z5_metrics[app->index][0]);
    unsigned n=append(buf,0,app->focus ? "Pause" : "Play");
#ifdef Z5_M3_SD
    const Z5SceneFailure *f=&failure[app->index];
    if (atomic_load(&summary[app->index]) && f->error) {
        n=number(buf,append(buf,n," e"),f->error);
        n=number(buf,append(buf,n," "),f->kind);
        n=number(buf,append(buf,n,"/"),f->device);
        n=number(buf,append(buf,n,"/"),f->target);
        n=number(buf,append(buf,n," "),f->width);
        number(buf,append(buf,n,"x"),f->height);
    } else
#endif
    if (frames) n=number(buf,append(buf,n," #"),frames);
    label(LABEL_ROW,buf);
}
static FxResult project(App *app,bool build) {
    unsigned count=0,rev=0;
    FxResult r=fx_ui_snapshot(app->owner,ui->controls,Z5_CONTROLS,&count,&rev);
    if (r!=FX_OK) return r;
    unsigned n=0;
    for (unsigned i=0;i<count;++i) {
        FxUiControl *c=&ui->controls[i];
        if (!(c->flags&FX_UI_VISIBLE) || c->parent!=app->root) continue;
        if (n>=FX_NATIVE_ROWS-1) return FX_BOUNDS;
#ifndef Z5_DYNAMIC
        if (!build && (n>=ui->count || c->id!=ui->map[n])) return FX_STALE;
#endif
#ifdef Z5_M3_SD
        if (c->kind==FX_UI_DIALOG && n+2>=FX_NATIVE_ROWS) return FX_BOUNDS;
        ui->cancel_row[n]=false;
#endif
        ui->map[n]=c->id;
        row_label(app,n++,c);
#ifdef Z5_M3_SD
        if (c->kind==FX_UI_DIALOG) {
            ui->cancel_row[n]=true;
            ui->map[n]=c->id;
            label(LABEL_ROW+n++,"[Cancel]");
        }
#endif
    }
#ifdef Z5_DYNAMIC
    /* The current surface still owns its original number of rows. Rebind
     * visible rows now, retire deleted rows, rebuild geometry on re-entry. */
    if (build) ui->physical_rows=n ? n : 1;
    else {
#ifdef Z5_M2_FULL
        /* Scene row zero is still live. Leave its free half for scene_label. */
        for (unsigned j=n ? n : 1;j<ui->physical_rows;++j) label(LABEL_ROW+j,"-");
#else
        for (unsigned j=n;j<ui->physical_rows;++j) label(LABEL_ROW+j,"-");
#endif
        if (n>ui->physical_rows) {
            n=ui->physical_rows;
            label(LABEL_FIRST+(unsigned)(app-apps),"Updated | Reopen for more");
        }
    }
#else
    if (!build && n!=ui->count) return FX_STALE;
#endif
    ui->revision=rev;
    ui->count=n;
    ui->scene=!n;
    if (!n) scene_label(app);
    return FX_OK;
}
#ifdef Z5_M3_SD
#if defined(Z5_M4) || defined(Z5_V050)
#ifdef Z5_V050
#include "v050/sc_name.h"
unsigned v050_slider(unsigned value);
unsigned v050_help(void *);
unsigned v050_help_visible(void);
#endif
#include "m4.h"
#include "zsp/ui.h"
#include "zsp/vnvm.h"
#ifdef Z5_WAVE1
#include "v050/wave_pages.inc"
#else
/* C120 offers only two dormant pages. Project both levels into the
 * existing Settings child. Only its release callback refreshes live text. */
enum { SETTINGS_ROWS=11 };
static bool subjects;
static unsigned subject_rows;
static uint8_t subject_slot[9];
static bool chinese(void) {
    /* C120 GUI language bank, not the whitelist enable flag. The existing
     * Chinese display fixture checks bank 8 after applying LANG value 26. */
    return *(const volatile uint32_t *)0xa03058e28ull==8;
}
static void subject_labels(void) {
#ifdef Z5_V050
    const char *airplane="默认飞机", *disabled="已停用";
    const char *switching="切换中 按此更新", *legacy="传统主体 754";
#else
    const char *airplane="原厂飞机", *disabled="已停用";
    const char *switching="切换中 按此刷新", *legacy="旧卡主体 754";
#endif
    unsigned active=atomic_load(&zsp_log.active);
    bool zh=chinese();
    for (unsigned i=0;i<subject_rows;i++) {
        unsigned slot=subject_slot[i];
        char title[TITLE_MAX];
        unsigned n=number(title,append(title,0,active==slot ? "* " : "  "),slot);
        const struct zsp_entry *e=&zsp_items.slot[slot];
        const char *name=zh ? e->zh:e->en;
        if (!slot) name=zh ? airplane:"Stock Airplane";
#ifdef Z5_V050
        else if (zh && !wave_sc_name(name)) name="主体";
#endif
        append(title,append(title,n," "),name);
        label(LABEL_ROW+i,title);
    }
    for (unsigned i=subject_rows;i<ui->physical_rows-2;i++) label(LABEL_ROW+i," ");
    unsigned code=atomic_load(&zsp_log.result);
    char detail[TITLE_MAX];
    if (atomic_load(&zsp_log.revoked)) append(detail,0,zh ? disabled:"Disarmed");
    else if (atomic_load(&zsp_log.request)) append(detail,0,zh ? switching:"Switching / OK here to refresh");
    else if (code==Z_DEFERRED) append(detail,0,zh ? "已保存 重启生效":"Saved - reboot to apply");
    else if (code==Z_BUSY) append(detail,0,zh ? "退回取景再试":"Exit menu & retry");
    else if (code==Z_VOLATILE) append(detail,0,zh ? "本次有效 未保存":"Active / not saved");
    else if (code) number(detail,append(detail,0,zh ? "错误 ":"Error "),code);
    else if (active==ZSP_LEGACY) append(detail,0,zh ? legacy:"Legacy 754");
    else number(detail,append(detail,0,zh ? "当前主体 ":"Active subject "),active);
    label(LABEL_ROW+ui->physical_rows-2,detail);
    label(LABEL_ROW+ui->physical_rows-1,zh ? "返回设置":"Return to Settings");
}
#endif
#else
enum { SETTINGS_ROWS=4 };
#endif
_Static_assert(Z5_MODULES+3<=FX_NATIVE_ROWS && LABEL_ROW-N+FX_NATIVE_ROWS<=Z5_SLOTS,
               "settings menu capacity");
#ifndef Z5_WAVE1
static void settings_labels(void) {
#if defined(Z5_M4) || defined(Z5_V050)
    if (subjects) { subject_labels(); return; }
#endif
    unsigned s=m3_settings_status();
    label(LABEL_ROW,s&M3_FORMAT ? "Safe Format: Active" : "Safe Format: Off");
    /* Only one half may be writable while the GUI still owns the other.
     * Resolve the winning status before updating the cached row once. */
#ifdef Z5_V050
    const char *runtime="Konestra v0.5.0";
    for (unsigned i=6;i<ui->physical_rows;i++) label(LABEL_ROW+i," ");
    label(LABEL_ROW+2,v050_help_visible() ? "SAFE.FLG blocks startup" : "Safe Mode help (?)");
    label(LABEL_ROW+3,s&M3_SAFE ? "Safe Mode: ON" : "Safe Mode: OFF");
    label(LABEL_ROW+4,subject_rows>1 ? "Subjects >" : "No valid subjects");
    label(LABEL_ROW+5,atomic_load(&zsp_log.revoked) ? "Stock only" : "Select a subject");
#else
    const char *runtime=z5_vnvm_active() ? "Virtual NVM: Active" :
          s&M3_LOW_RAM ? "Virtual NVM: Declined (Low RAM)" : "Virtual NVM: Standby (Off)";
    label(LABEL_ROW+2,s&M3_VIRTUAL ? "VNVM: On (Next Boot)" : "VNVM: Off (Next Boot)");
    label(LABEL_ROW+3,s&M3_SAFE ? "Safe Mode: Armed (SAFE.FLG)" : "Safe Mode: Off");
#ifdef Z5_M4
    for (unsigned i=6;i<ui->physical_rows;i++) label(LABEL_ROW+i," ");
    char deficit[TITLE_MAX];
    if (s&M3_LOW_RAM) {
        unsigned pos=number(deficit,append(deficit,0,"VNVM Low RAM - short "),
                            __atomic_load_n(&z5_admission.deficit[0],__ATOMIC_ACQUIRE));
        append(deficit,pos," B");
        runtime=deficit;
    }
    M4Status m=m4_status();
    char model[TITLE_MAX], counts[TITLE_MAX];
    unsigned pos=append(model,0,(m.flags&256) ? "754 Observe (RO)" : m.state==8 ? "754 Isolated" : m.rollback ? "754 Restoring" :
                        m.state==7 ? (atomic_load(&zsp_log.active)==ZSP_LEGACY ? "Legacy 754 Active":"754 Active") : m.state==5 ? "754 Safe" :
                        m.state==6 ? "754 Rejected" : (m.state==3 || m.error==17) ? "754 Busy" : "754 Stock");
    if (m.flags&2) {
        pos=append(model,pos," CRC ");
        for (unsigned i=0;i<8;i++) model[pos++]="0123456789ABCDEF"[(m.crc>>(28-4*i))&15];
        model[pos]=0;
    }
    if (subject_rows>1 && atomic_load(&zsp_log.ready) && !atomic_load(&zsp_log.revoked)) {
        char entry[TITLE_MAX];
        append(entry,append(entry,0,chinese() ? "主体 > ":"Subjects > "),model);
        label(LABEL_ROW+4,entry);
    } else label(LABEL_ROW+4,model);
    pos=number(counts,append(counts,0,"Blocked "),m.blocked);
    unsigned n=0;
    for (unsigned bits=m.pending;bits;bits&=bits-1) ++n;
    pos=number(counts,append(counts,pos," Inflight "),n);
    append(counts,pos,m.rollback ? " ROM pending" : m.flags&8 ? " ROM restored" :
           m.flags&128 ? " ROM OK" : " ROM ?");
    label(LABEL_ROW+5,counts);
#endif
#endif
    if (s&M3_PENDING) runtime="Saving - reopen to check";
    else if (s&M3_LOW_POWER) runtime="Low battery - no change";
    else if (s&M3_FAILED) runtime="Check card - settings error";
    label(LABEL_ROW+1,runtime);
}
#endif
#endif
static FxResult child_page(unsigned index) {
#ifdef Z5_WAVE1
    unsigned rows=wave_rows(index);
    if (rows<2 || rows>FX_NATIVE_ROWS) return FX_BOUNDS;
    release_rows();
    ui->settings=true;
    wave_page=index;
    wave_last=W_BACK;
    ui->scene=false;
#if defined(Z5_DEV) && !defined(Z5_V060)
    if (index==W_DEV && wave_app(0)<app_count) {
        ui->selected=wave_app(0);
        ui->scene=true;
    }
#endif
    ui->physical_rows=rows-1;
    settings_labels();
    FxNativeEntry entries[FX_NATIVE_ROWS];
    for (unsigned j=0;j<rows-1;j++)
        entries[j]=(FxNativeEntry){LABEL_ROW+j,ID_ACTION+j,0,0,(uintptr_t)activate,ZUI_MENU_STAY_SELECTOR};
    entries[rows-1]=(FxNativeEntry){LABEL_BACK,ID_BACK,0,0,(uintptr_t)go_back,ZUI_MAIN};
    memset(&ui->child,0,sizeof ui->child);
    FxResult r=fx_native_menu_build(&ui->child,&ui->profile,ZUI_HELLO,LABEL_HOME+index,entries,rows,callbacks);
#ifdef Z5_V060
    if (r==FX_OK) {
        navigation(&ui->child,ZUI_MAIN,true);
        wave_descriptors(&ui->child,index);
    }
#elif defined(Z5_V052)
    if (r==FX_OK) {
        wave_descriptors(&ui->child,index);
        navigation(&ui->child,ZUI_MAIN,true);
    }
#else
    if (r==FX_OK) navigation(&ui->child,ZUI_MAIN,true);
#endif
    return r;
#else
#ifdef Z5_M3_SD
    ui->settings=index==app_count;
    if (ui->settings) {
        release_rows();
#if defined(Z5_M4) || defined(Z5_V050)
#ifdef Z5_M5A
        zsp_menu_reopen();
#endif
        subjects=false;
        subject_rows=1;
        if (atomic_load(&zsp_log.ready))
            for (unsigned i=1;i<=8;i++) if (!zsp_items.status[i])
                subject_slot[subject_rows++]=(uint8_t)i;
        ui->physical_rows=subject_rows>4 ? subject_rows+2 : 6;
#else
        ui->physical_rows=SETTINGS_ROWS;
#endif
        settings_labels();
        unsigned rows=ui->physical_rows;
        FxNativeEntry entries[SETTINGS_ROWS+1];
        for (unsigned j=0;j<rows;++j)
            entries[j]=(FxNativeEntry){LABEL_ROW+j,ID_ACTION+j,0,0,
#if defined(Z5_M4) || defined(Z5_V050)
                (uintptr_t)activate,ZUI_MENU_STAY_SELECTOR};
#else
                (uintptr_t)(j==2 || j==3 ? activate : idle),ZUI_MENU_STAY_SELECTOR};
#endif
        entries[rows]=(FxNativeEntry){LABEL_BACK,ID_BACK,0,0,(uintptr_t)go_back,ZUI_MAIN};
        memset(&ui->child,0,sizeof ui->child);
        FxResult r=fx_native_menu_build(&ui->child,&ui->profile,ZUI_HELLO,LABEL_SETTINGS,
                                       entries,rows+1,callbacks);
        if (r==FX_OK) navigation(&ui->child,ZUI_MAIN,true);
#ifdef Z5_V050
        if (r==FX_OK) {
            /* Only the private Settings row. Do not copy a stock property setter. */
            unsigned k=ui->terminal+1;
            if (k+1>=FX_NATIVE_EVENTS) return FX_BOUNDS;
            FxNativeEvent *ev=ui->child.handlers[3];
            ev[k+1]=ev[k];
            ev[k]=(FxNativeEvent){0x2dc,(uintptr_t)v050_help,0,ZUI_MENU_STAY_SELECTOR};
            unsigned slider=v050_slider(!!(m3_settings_status()&M3_SAFE));
            if (!slider) return FX_INTEGRITY;
            ui->child.rows[3].word[2]=slider;
        }
#endif
        return r;
    }
#endif
    if (index>=app_count) return FX_BOUNDS;
    App *app=&apps[index];
    ui->selected=index;
#ifdef Z5_M2_FULL
    release_rows();
#endif
    FxResult r=project(app,true);
    if (r!=FX_OK) return r;
    FxNativeEntry entries[FX_NATIVE_ROWS];
    unsigned n=ui->count ? ui->count : 1;
    for (unsigned j=0;j<n;++j)
        entries[j]=(FxNativeEntry){LABEL_ROW+j,ID_ACTION+j,0,0,(uintptr_t)activate,ZUI_MENU_STAY_SELECTOR};
    entries[n]=(FxNativeEntry){LABEL_BACK,ID_BACK,0,0,(uintptr_t)go_back,ZUI_MAIN};
    memset(&ui->child,0,sizeof ui->child);
    r=fx_native_menu_build(&ui->child,&ui->profile,ZUI_HELLO,LABEL_FIRST+index,entries,n+1,callbacks);
    if (r==FX_OK) navigation(&ui->child,ZUI_MAIN,true);
    return r;
#endif
}
#ifdef Z5_V060
uint32_t v060_enter_color(uintptr_t ctx) {
    if (stopped()) return 0;
    uintptr_t page=READ(ctx);
    unsigned parent=*(const uint16_t *)(page+2);
    /* The native APPMENU dispatch can precede the very first Setup
     * visit. Bind the UI owner only for a verified foreground PC event. */
    if ((parent!=0x53 && parent!=0x132) || page!=(uintptr_t)SLOT(parent) ||
        page!=(uintptr_t)CALL(ZUI_GUI_CURRENT_PAGE,FxNativePage *,void)() || !gui_task(true) ||
        child_page(W_COLOR)!=FX_OK) return 0;
    for (unsigned i=0;i<ui->child.descriptor.count;i++)
        for (unsigned j=0;j<FX_NATIVE_EVENTS;j++) {
            FxNativeEvent *event=&ui->child.handlers[i][j];
            if (event->callback==(uintptr_t)go_back && event->next==ZUI_MAIN)
                event->next=parent;
        }
    *SLOT(ZUI_HELLO)=ui->child.page;
    *(uint32_t *)(ctx+12)=ZUI_HELLO;
    return 1;
}
#endif
static uint32_t enter_child(void *p) {
    (void)p;
    if (stopped()) return 0;
#ifdef Z5_M3_SD
    if (!z5_ui_owner()) return 0;
#endif
    unsigned index=fx_native_page_row_index(SLOT(ZUI_MAIN));
    FxResult r=child_page(index);
    z5_ui->last_route=r;
    if (r!=FX_OK) { ++z5_ui->rejected; return 0; }
    *SLOT(ZUI_HELLO)=ui->child.page;
    ++z5_ui->hello_enter;
#ifdef Z5_M3_SD
    if (ui->settings) return 1;
#endif
    z5_add(&z5_metrics[apps[index].index][2],1);
    return 1;
}
static FxResult route(App *app,unsigned row) {
#ifdef Z5_DYNAMIC
    if (!z5_slot_online(app->index)) return FX_STATE;
#endif
    if (ui->scene && !row) {
        if (app->focus) { blur(app); return FX_OK; }
        return fx_ui_focus_open(app->owner,app->root,&app->focus);
    }
    if (row>=ui->count) return FX_BOUNDS;
    FxUiControl c;
    FxResult r=fx_ui_get_control_v2(app->owner,ui->map[row],&c);
    if (r!=FX_OK) return r;
    if (c.parent!=app->root || !(c.flags&FX_UI_ENABLED)) return FX_STALE;
    unsigned event=FX_INPUT_ACTIVATE,value=0;
    if (c.kind==FX_UI_SWITCH || c.kind==FX_UI_CHOICE) {
        unsigned options=c.kind==FX_UI_SWITCH ? 2 : c.option_count;
        if (!options) return FX_BOUNDS;
        event=FX_INPUT_CHANGE;
        value=(c.value+1)%options;
#ifdef Z5_M3_SD
    } else if (c.kind==FX_UI_DIALOG) {
        value=ui->cancel_row[row];
        event=value ? FX_INPUT_CANCEL : FX_INPUT_ACCEPT;
#endif
    } else if (c.kind!=FX_UI_ACTION) return FX_CAPABILITY;
    return fx_ui_route_observed(app->owner,&c,ui->revision,event,value);
}
#ifdef Z5_V060
static uint32_t qr_key_ok(void *p) {
    if (!stopped() && z5_ui_owner() && wd_qr_is_active()) wd_qr_ok_action();
    return released(p);
}
static uint32_t qr_key_back(void *p) {
    if (!stopped() && z5_ui_owner()) wd_clear_qr_overlay();
    return released(p);
}
static uint32_t qr_key_ignore(void *p) { (void)p; return 1; }
static void qr_navigation(bool on) {
    /* One immutable native table for the entire modal. The original row
     * programs remain byte-exact, including their native next selectors. */
#define QR_KEY(n,f) {n,(uintptr_t)(f),0,ZUI_MENU_STAY_SELECTOR}
    static const FxNativeEvent modal[]={
        QR_KEY(682,qr_key_back), QR_KEY(683,qr_key_ignore),
        QR_KEY(687,qr_key_ignore), QR_KEY(688,qr_key_ignore),
        QR_KEY(689,qr_key_back), QR_KEY(690,qr_key_ignore), QR_KEY(695,qr_key_ok),
        QR_KEY(713,qr_key_ignore), QR_KEY(714,qr_key_ignore),
        QR_KEY(715,qr_key_ignore), QR_KEY(716,qr_key_back), QR_KEY(730,qr_key_ok),
        QR_KEY(685,qr_key_ignore), QR_KEY(819,qr_key_back),
        QR_KEY(677,released), QR_KEY(Z5_SCENE_EVENT,released), {1015,0,0,0}};
#undef QR_KEY
    static uintptr_t saved[FX_NATIVE_ROWS];
    static bool bound;
    if (bound==on) return;
    if (on && wave_page!=W_WIRELESS) return;
    for (unsigned i=0;i<ui->child.descriptor.count;i++) {
        uintptr_t *entry=&ui->child.events[i];
        if (on) { saved[i]=*entry; *entry=(uintptr_t)modal; }
        else if (*entry==(uintptr_t)modal) *entry=saved[i];
    }
    bound=on;
    if (!on) (void)z5_erase_qr();
}
#endif
static uint32_t activate(void *p) {
    (void)p;
    if (stopped()) return 1;
#ifdef Z5_M3_SD
    if (!z5_ui_owner()) return 1;
#endif
    App *app=&apps[ui->selected];
    unsigned row=fx_native_page_row_index(SLOT(ZUI_HELLO));
#ifdef Z5_M3_SD
    if (ui->settings) {
#ifdef Z5_WAVE1
        wave_activate(row);
#ifdef Z5_V060
        if (wave_page==W_WIRELESS && wd_qr_is_active()) qr_navigation(true);
#endif
#else
#if defined(Z5_M4) || defined(Z5_V050)
        if (subjects) {
            if (row==ui->physical_rows-1) subjects=false;
            else if (row<subject_rows)
                z5_ui->last_route=zsp_select(subject_slot[row]) ? FX_OK:FX_BUSY;
            return 1;
        }
        if (row==4 && subject_rows>1 && atomic_load(&zsp_log.ready) && !atomic_load(&zsp_log.revoked)) subjects=true;
#endif
#ifdef Z5_V050
        if (row==3) z5_ui->last_route=m3_settings_request(M3_SAFE) ? FX_OK : FX_BUSY;
#else
        if (row==2 || row==3)
            z5_ui->last_route=m3_settings_request(row==2 ? M3_VIRTUAL : M3_SAFE) ? FX_OK : FX_BUSY;
#endif
#endif
        return 1;
    }
#endif
    FxResult r=route(app,row);
    z5_ui->last_route=r;
    if (r==FX_OK) {
        z5_add(&z5_metrics[app->index][3],1);
#ifdef Z5_DYNAMIC
        if (!ui->scene) z5_add(&app->queued,1);
#endif
        atomic_store(&wake[app->index],1);
        if (!ui->scene) { ++z5_ui->actions; z5_add(&z5_ui->queued,1); }
    } else ++z5_ui->rejected;
    return 1;
}
#ifdef Z5_M2_FULL
/* C120 caches the text twice. Only the GUI release callback, between
 * draws, may move an existing row from its own pinned half to the next. */
static void refresh_row(void *row,unsigned i) {
    uintptr_t cache=READ((uintptr_t)row+0x68);
    unsigned idx=LABEL_ROW-N+i;
    if (i>=LABEL_END-LABEL_ROW || (cache&7) || cache<0xa1702b000ull ||
        cache>0xa17b2b000ull-0x88 || READ(cache)!=(uintptr_t)row) return;
    z5_dynamic_text *d=ui->slots[idx].dynamic;
    const uint16_t *old=atomic_load(&ui->loan[idx]);
#ifdef Z5_WAVE1
    if (!d || !old) return;
    unsigned held=0;
    while (held<Z5_TEXT_BANKS && old!=d->buf[held]) ++held;
    if (held==Z5_TEXT_BANKS ||
#else
    if (!d || !old || (old!=d->buf[0] && old!=d->buf[1]) ||
#endif
        READ(cache+0x28)!=(uintptr_t)old || READ(cache+0x80)!=(uintptr_t)old) return;
    uint32_t *length=(uint32_t *)(cache+0x30);
#ifdef Z5_WAVE1
    uint32_t n=d->bytes[held];
#else
    uint32_t n=d->bytes[old==d->buf[1]];
#endif
    if (length[0]!=n || length[1]!=n) return;
    const uint16_t *src;
    if (z5_slim_text_resolve(&ui->texts,0,LABEL_ROW+(int32_t)i,&src,&n,NULL,NULL)
        !=Z5_TEXT_BORROWED) return;
#ifdef Z5_V050
    /* C120 keeps item->text and a second render pointer. Swap the
     * validated pair in place without rebuilding a page or touching
     * the selected row and scroll origin. */
    typedef struct {
        uint8_t prefix[0x28];
        uintptr_t text;
        uint32_t bytes,capacity;
        uint8_t reserved[0x48];
        uintptr_t render;
    } Item;
    _Static_assert(__builtin_offsetof(Item,render)==0x80,"C120 row cache");
    volatile Item *item=(volatile Item *)cache;
    item->text=item->render=(uintptr_t)src;
#else
    READ(cache+0x28)=(uintptr_t)src;
    READ(cache+0x80)=(uintptr_t)src;
#endif
    length[0]=length[1]=n;
    old=z5_loan(&ui->loan[idx],src);
    if (old) z5_slim_text_release(d,old);
}
#endif
#ifdef Z5_WAVE1
static uint32_t wave_safe_released(void *arg) {
    (void)arg;
    if (!z5_ui_owner()) return 1;
#ifndef Z5_V052
    for (unsigned i=0;i<40 && (m3_settings_status()&M3_PENDING) && !stopped();i++)
        CALL(Z5_TASK_DELAY,int32_t,uint32_t)(5);
#endif
    FxNativePage *page=SLOT(ZUI_MAIN);
    if (stopped() || !page->content || page->descriptor!=(uintptr_t)&ui->main.descriptor) return 1;
    home_labels();
#ifdef Z5_V052
    wave_widgets(page);
    for (unsigned j=0;j<W_HOME_COUNT;j++) {
        void *row=CALL(ZUI_GUI_FIND_ROW,void *,uint32_t,void *)(ID_MODULE+j,(void *)page->content);
        if (row && READ((uintptr_t)row+0x48)==ZUI_ROW_DRAW) {
            refresh_row(row,LABEL_HOME+j-LABEL_ROW);
            CALL(ZUI_GUI_MARK_DIRTY,void,void *,uint32_t)(row,1);
        }
    }
    CALL(ZUI_REDRAW_PAGE,void,FxNativePage *)(page);
    CALL(ZUI_GUI_COMPOSITOR_SUBMIT,void,void *,uint32_t,uint32_t)((void *)ZUI_GUI_COMPOSITOR_CTX,3,7);
#else
    ui->main.rows[W_SAFE].word[2]=v050_slider(!!(m3_settings_status()&M3_SAFE));
    void *row=CALL(ZUI_GUI_FIND_ROW,void *,uint32_t,void *)(ID_MODULE+W_SAFE,(void *)page->content);
    if (row && READ((uintptr_t)row+0x48)==ZUI_ROW_DRAW) {
        refresh_row(row,LABEL_HOME+W_SAFE-LABEL_ROW);
        CALL(ZUI_GUI_MARK_DIRTY,void,void *,uint32_t)(row,1);
        CALL(ZUI_REDRAW_PAGE,void,FxNativePage *)(page);
        CALL(ZUI_GUI_COMPOSITOR_SUBMIT,void,void *,uint32_t,uint32_t)((void *)ZUI_GUI_COMPOSITOR_CTX,3,7);
    }
#endif
    return 1;
}
#ifdef Z5_V052
/* Unified Z5_SCENE_EVENT dispatcher for all Wave pages: serves demo.wlm scene
 * frames, W_WIRELESS QR auto-flip modal repaints, and native widget refreshes
 * without starving any consumer. */
static uint32_t wave_scene_or_repaint(void *arg) {
    if (stopped() || !z5_ui_owner()) return 1;
    FxNativePage *page=CALL(ZUI_GUI_CURRENT_PAGE,FxNativePage *,void)();
    if (page==SLOT(ZUI_MAIN)) return wave_safe_released(arg);
    if (page==SLOT(ZUI_HELLO)) {
#if defined(Z5_DEV) && !defined(Z5_V060)
        if (ui->scene && wave_page==W_DEV && z5_scene_has_queued())
            return z5_scene_gui_draw(arg);
#endif
        if (wave_page==W_WIRELESS && wd_qr_is_active()) {
            wd_gui_check_qr_repaint();
            return 1;
        }
        return released(arg);
    }
    return 1;
}
#endif
#endif
static uint32_t released(void *arg) {
    (void)arg;
    if (stopped()) return 1;
#ifdef Z5_M3_SD
    if (!z5_ui_owner()) return 1;
    if (ui->settings) {
#ifdef Z5_V060
        if (wave_page==W_WIRELESS) {
            bool modal=wd_qr_is_active();
            qr_navigation(modal);
            if (modal) { wd_gui_check_qr_repaint(); return 1; }
            (void)z5_erase_qr();
        }
#endif
#if !defined(Z5_WAVE1) || !defined(Z5_V052)
        /* Allow one 100-tick flush interval. Never wait for a card lock. */
        for (unsigned i=0;i<40 && (m3_settings_status()&M3_PENDING);++i)
            CALL(Z5_TASK_DELAY,int32_t,uint32_t)(5);
#ifdef Z5_WAVE1
        for (unsigned i=0;i<40 && ux_pending() && !stopped();i++)
            CALL(Z5_TASK_DELAY,int32_t,uint32_t)(5);
#endif
#endif
        if (stopped()) return 1;
        settings_labels();
#if defined(Z5_V050) && !defined(Z5_WAVE1)
        ui->child.rows[3].word[2]=subjects ? 0:v050_slider(!!(m3_settings_status()&M3_SAFE));
#endif
    } else {
#endif
    App *app=&apps[ui->selected];
#ifdef Z5_DYNAMIC
    unsigned wanted=atomic_load(&app->queued);
    for (unsigned i=0;i<12 && wanted!=atomic_load(&app->consumed);++i)
#else
    unsigned wanted=atomic_load(&z5_ui->queued);
    for (unsigned i=0;i<12 && wanted!=z5_ui->consumed;++i)
#endif
        CALL(Z5_TASK_DELAY,int32_t,uint32_t)(1);
    if (stopped() || project(app,false)!=FX_OK) return 1;
#ifdef Z5_M3_SD
    }
#endif
    FxNativePage *page=SLOT(ZUI_HELLO);
    if (!page->content) return 1;
#ifdef Z5_DYNAMIC
    for (unsigned i=0;i<ui->physical_rows;++i) {
#else
    for (unsigned i=0;i<(ui->count ? ui->count : 1);++i) {
#endif
        void *row=CALL(ZUI_GUI_FIND_ROW,void *,uint32_t,void *)(ID_ACTION+i,(void *)page->content);
        if (row && READ((uintptr_t)row+0x48)==ZUI_ROW_DRAW) {
#ifdef Z5_M2_FULL
            refresh_row(row,i);
#endif
            CALL(ZUI_GUI_MARK_DIRTY,void,void *,uint32_t)(row,1);
        }
    }
#ifdef Z5_WAVE1
    if (ui->settings) {
#ifdef Z5_V052
        wave_widgets(page);
#endif
        ux_gui_refresh();
    }
#endif
    CALL(ZUI_REDRAW_PAGE,void,FxNativePage *)(page);
    CALL(ZUI_GUI_COMPOSITOR_SUBMIT,void,void *,uint32_t,uint32_t)((void *)ZUI_GUI_COMPOSITOR_CTX,3,7);
#if defined(Z5_WAVE1) && defined(Z5_V052)
    if (ui->settings && wave_page==W_WIRELESS) wd_gui_paint_qr_if_active();
#endif
#ifdef Z5_M3_SD
    if (ui->settings) return 1;
#endif
    if (!ui->scene) z5_ui->repaint=z5_ui->consumed;
    return 1;
}

static int roots_ok(void) {
    return READ(ZUI_PAGE_ROOTS + 16u) == ZUI_ROOT &&
        READ(ZUI_TEXT_POOL_ROOT) == ZUI_OLD_POOLS && READ(ZUI_TEXT_OFFSETS_ROOT) == ZUI_OLD_OFFSETS &&
        READ(ZUI_FONT_MAP_ROOT) == ZUI_OLD_FONTS && READ(ZUI_TEXT_ATTR_ROOT) == ZUI_OLD_ATTRS &&
        *(volatile uint32_t *)(uintptr_t)ZUI_TEXT_COUNT_ADDR == 65535u &&
        SLOT(ZUI_SETUP_PAGE_ID)->identity == ((ZUI_SETUP_PAGE_ID<<16)|2u) &&
        SLOT(ZUI_SETUP_PAGE_ID)->descriptor == ZUI_SETUP_DESCRIPTOR;
}

static int free_slot(FxNativePage *p) {
    const volatile unsigned char *s = (const volatile unsigned char *)p;
    for (unsigned i=0; i<sizeof(*p); ++i) if (s[i]) return 0;
    return 1;
}

static FxResult build_pages(void) {
    const FxNativeDescriptor *d = (const FxNativeDescriptor *)ZUI_SETUP_DESCRIPTOR;
    if (d->count != S || d->header != ZUI_SETUP_HEADER || d->rows != ZUI_SETUP_ROWS ||
        d->events != ZUI_SETUP_EVENTS) return FX_INTEGRITY;
    const FxNativeRow *rows = (const FxNativeRow *)d->rows;
    const FxNativeRow *tmpl = rows + ZUI_SETUP_TEMPLATE_ROW_INDEX;
    const uintptr_t *events = (const uintptr_t *)d->events;
    if (rows[0].word[0] != ZUI_SETUP_FIRST_TEXT_ID || tmpl->word[0] != ZUI_SETUP_TEMPLATE_TEXT_ID ||
        events[ZUI_SETUP_TEMPLATE_ROW_INDEX] != ZUI_MENU_NAV_TABLE) return FX_INTEGRITY;
    const FxNativeEvent *nav = (const FxNativeEvent *)ZUI_MENU_NAV_TABLE;
    static const unsigned prefix[] = ZUI_PREFIX;
    unsigned n = 0;
    for (; n<sizeof(prefix)/sizeof(*prefix); ++n) {
        if (nav[n].event != prefix[n]) return FX_INTEGRITY;
        ui->nav[n] = nav[n];
    }
    if (nav[ZUI_TERM].event != 1015u) return FX_INTEGRITY;
    ui->nav[n] = nav[ZUI_TERM];
    FxNativeMenuProfile profile = {
        .page=SLOT(ZUI_SETUP_PAGE_ID), .row=tmpl, .navigation=ui->nav, .terminal=1015u,
        .back_event=689, .select_events={690,695,715,730}, .stay=ZUI_MENU_STAY_SELECTOR,
        .back=ZUI_SETUP_PAGE_ID
    };
#ifdef Z5_V060
    _Static_assert(LABEL_END==V060_LABEL_DYN_END,"v0.6.0 dynamic text slot alignment");
    if (n+3>=FX_NATIVE_EVENTS) return FX_BOUNDS;
#elif defined(Z5_M3_SD)
    if (n+2>=FX_NATIVE_EVENTS) return FX_BOUNDS;
#else
    if (n+1>=FX_NATIVE_EVENTS) return FX_BOUNDS;
#endif
    ui->terminal=n;
#ifdef Z5_WAVE1
#ifdef Z5_V052
    _Static_assert(W_HOME_COUNT<=8 && LABEL_END-N<=Z5_SLOTS,"Wave text budget");
#else
    _Static_assert(W_HOME_COUNT<=7 && LABEL_END-N<=Z5_SLOTS,"Wave text budget");
#endif
    FxNativeEntry entries[W_HOME_COUNT];
    for (unsigned j=0;j<W_HOME_COUNT;j++) {
        bool leaf=j==W_SAFE;
        entries[j]=(FxNativeEntry){LABEL_HOME+j,ID_MODULE+j,!leaf,0,
            (uintptr_t)(leaf ? wave_safe:enter_child),leaf ? ZUI_MENU_STAY_SELECTOR:ZUI_HELLO};
    }
    unsigned main_count=W_HOME_COUNT;
#else
#ifdef Z5_M3_SD
    FxNativeEntry entries[Z5_MODULES+3];
#else
    FxNativeEntry entries[Z5_MODULES+1];
#endif
    for (unsigned j=0;j<app_count;++j)
        entries[j]=(FxNativeEntry){LABEL_FIRST+j,ID_MODULE+j,1,0,(uintptr_t)enter_child,ZUI_HELLO};
    unsigned main_count=app_count;
#ifdef Z5_M3_SD
    entries[main_count++]=(FxNativeEntry){LABEL_SETTINGS,ID_SETTINGS,1,0,(uintptr_t)enter_child,ZUI_HELLO};
    entries[main_count++]=(FxNativeEntry){LABEL_HUD,ID_HUD,0,0,(uintptr_t)idle,ZUI_MENU_STAY_SELECTOR};
#endif
    entries[main_count++]=(FxNativeEntry){LABEL_BACK,ID_BACK,0,0,(uintptr_t)go_back,ZUI_SETUP_PAGE_ID};
#endif
    FxResult r=fx_native_menu_build(&ui->main,&profile,ZUI_MAIN,LABEL_MAIN,entries,main_count,callbacks);
    if (r!=FX_OK) return r;
    navigation(&ui->main,ZUI_SETUP_PAGE_ID,false);
#ifdef Z5_WAVE1
#ifdef Z5_V060
    for (unsigned j=0;j<main_count;j++) {
        FxNativeEvent *ev=ui->main.handlers[j];
        ev[n+1]=ev[n];
        ev[n]=(FxNativeEvent){Z5_SCENE_EVENT,(uintptr_t)wave_scene_or_repaint,0,ZUI_MENU_STAY_SELECTOR};
        if (j==W_SAFE) {
            ev[n+2]=ev[n+1];
            ev[n+1]=(FxNativeEvent){677,(uintptr_t)wave_safe_released,0,ZUI_MENU_STAY_SELECTOR};
        }
    }
    wave_descriptors(&ui->main,V060_HOME_COUNT);
#elif defined(Z5_V052)
    wave_descriptors(&ui->main,W_HOME_COUNT);
    for (unsigned j=0;j<main_count;j++) {
        FxNativeEvent *ev=ui->main.handlers[j];
        ev[n+1]=ev[n];
        ev[n]=(FxNativeEvent){Z5_SCENE_EVENT,(uintptr_t)wave_scene_or_repaint,0,ZUI_MENU_STAY_SELECTOR};
        if (j==W_SAFE) {
            ev[n+2]=ev[n+1];
            ev[n+1]=(FxNativeEvent){677,(uintptr_t)wave_safe_released,0,ZUI_MENU_STAY_SELECTOR};
        }
    }
#else
    FxNativeEvent *ev=ui->main.handlers[W_SAFE];
    ev[n+1]=ev[n];
    ev[n]=(FxNativeEvent){677,(uintptr_t)wave_safe_released,0,ZUI_MENU_STAY_SELECTOR};
    ui->main.rows[W_SAFE].word[2]=v050_slider(!!(m3_settings_status()&M3_SAFE));
    if (!ui->main.rows[W_SAFE].word[2]) return FX_INTEGRITY;
#endif
#endif
    ui->profile=profile;
    ui->profile.back=ZUI_MAIN;
#ifdef Z5_M3_SD
    if ((r=child_page(0))!=FX_OK) return r;
#else
    if (app_count && (r=child_page(0))!=FX_OK) return r;
#endif
    r = fx_native_menu_link(ui->entry, ui->nav, profile.terminal, profile.select_events,
                             (uintptr_t)enter_main, ZUI_MAIN);
    if (r != FX_OK) return r;
    ui->setup = *d;
    memcpy(ui->rows+1, rows, S*sizeof(*rows));
    memcpy(ui->events+1, events, S*sizeof(*events));
    ui->rows[0] = *tmpl;
    ui->rows[0].word[0] = LABEL_MAIN;
#ifdef Z5_V060
    v060_clear_template_bit80((V060NativeRow *)&ui->rows[0]);
    v060_set_row_help((V060NativeRow *)&ui->rows[0], (uint32_t)V060_LABEL_HELP_BASE + (uint32_t)V060_H_SETUP_ENTRY);
    (void)v060_append_help_event((V060NativeEvent *)ui->entry, ui->terminal,
                                 (uintptr_t)v060_menu_help_cond_setup);
#else
    ui->rows[0].word[2] = 65535u;
#endif
    ui->rows[0].word[6] = ID_ENTRY;
    ui->events[0] = (uintptr_t)ui->entry;
    ui->setup.rows = (uintptr_t)ui->rows;
    ui->setup.events = (uintptr_t)ui->events;
    ui->setup.count = S+1;
    z5_ui->stock = S;
    return FX_OK;
}

#ifdef Z5_M2_FULL
static uint32_t publication_busy(FxNativePage *setup,FxNativePage *cur) {
    return (!roots_ok() ? 1u : 0u) |
           (!free_slot(SLOT(ZUI_MAIN)) ? 2u : 0u) |
           (!free_slot(SLOT(ZUI_HELLO)) ? 4u : 0u) |
           (setup->content ? 8u : 0u) |
           (setup->surface ? 16u : 0u) |
           ((cur == setup || cur == SLOT(ZUI_MAIN) || cur == SLOT(ZUI_HELLO)) ? 32u : 0u);
}
#endif

#ifdef Z5_V050
static FxNativePage old_main,old_child;
/* C120 keeps shared APPMENU surface and content pointers after returning
 * to preview. Never free that storage. Detach dormant descriptors only
 * under the GUI mutex and with sole APPLV ownership of the live stack. */
static bool v050_root(FxNativePage *cur) {
    if (cur!=SLOT(1590) || READ(0xa0338a9b8ull)!=0xa028342c8ull) return false;
    uintptr_t stack=READ(0xa0341aea8ull);
    if ((stack&7) || stack<0xa00000000ull || stack>0xa40000000ull-24 ||
        *(volatile uint32_t *)(stack+8)!=1) return false;
    uintptr_t top=READ(stack+16);
    return !(top&7) && top>=0xa00000000ull && top<=0xa40000000ull-8 &&
        READ(top)==(uintptr_t)cur;
}
static bool v050_dormant(FxNativePage *cur,FxNativePage *setup) {
    FxNativePage *main=SLOT(ZUI_MAIN),*child=SLOT(ZUI_HELLO);
#ifdef Z5_V060
    if (v060_dormant_blocks_unpublish((const V060NativePage *)cur,
                                      (const V060NativePage *)setup,
                                      (const V060NativePage *)main,
                                      (const V060NativePage *)child,
                                      (const V060NativePage *)SLOT(Z5_C120_HELP_PAGE_ID)))
        return false;
#else
    if (cur==setup || cur==main || cur==child) return false;
#endif
#ifdef Z5_WAVE1
    if (ux_pc_busy((uintptr_t)cur)) return false;
#endif
    if (!setup->content && !setup->surface && !main->content && !main->surface &&
        !child->content && !child->surface) return true;
    return v050_root(cur) && setup->surface==0xa0338cab8ull && setup->content==0xa0338cf18ull &&
        (!main->surface || main->surface==setup->surface) && (!main->content || main->content==setup->content) &&
        (!child->surface || child->surface==setup->surface) && (!child->content || child->content==setup->content);
}
unsigned v050_unpublish(void) {
    lock();
    atomic_store(&cancelled,1);
    /* No Wave route or clone can be installed before this flag. */
    if (!installed) { unlock(); return 1; }
    FxNativePage *setup=SLOT(ZUI_SETUP_PAGE_ID);
    FxNativePage *cur=CALL(ZUI_GUI_CURRENT_PAGE,FxNativePage *,void)();
    unsigned ok=0;
    if (ui && v050_dormant(cur,setup) &&
        SLOT(ZUI_MAIN)->descriptor==(uintptr_t)&ui->main.descriptor &&
        SLOT(ZUI_HELLO)->descriptor==(uintptr_t)&ui->child.descriptor &&
        setup->descriptor==(uintptr_t)&ui->setup && READ(ZUI_FONT_MAP_ROOT)==(uintptr_t)ui->bank->fonts &&
        READ(ZUI_TEXT_ATTR_ROOT)==(uintptr_t)ui->bank->attributes) {
#ifdef Z5_WAVE1
        if (!ux_gui_detach(v050_root(cur))) { unlock(); return 0; }
#endif
#ifdef Z5_V060
        if (!v060_gui_on_unpublish()) { unlock(); return 0; }
#endif
        setup->descriptor=ZUI_SETUP_DESCRIPTOR;
        *SLOT(ZUI_MAIN)=old_main;
        *SLOT(ZUI_HELLO)=old_child;
        READ(ZUI_FONT_MAP_ROOT)=ZUI_OLD_FONTS;
        READ(ZUI_TEXT_ATTR_ROOT)=ZUI_OLD_ATTRS;
        atomic_store(callback,0);
#if defined(Z5_WAVE1) && defined(Z5_V052)
        /* All pages are dormant under the GUI mutex. Retire outstanding
         * title and right-value borrows, including offscreen ones. */
        for (unsigned i=0;i<LABEL_END-N;i++) {
            const uint16_t *old=z5_loan(&ui->loan[i],NULL);
            if (old) z5_slim_text_release(ui->slots[i].dynamic,old);
        }
#endif
        installed=false;
        ok=1;
    }
    unlock();
    return ok;
}
#ifdef Z5_V052
unsigned v050_rearm_menu(void) {
    lock();
    unsigned ok=0;
    if (installed && !stopped() && v050_running() && ui &&
        SLOT(ZUI_SETUP_PAGE_ID)->descriptor==(uintptr_t)&ui->setup) {
        ok=(atomic_load(callback)==(uintptr_t)text) ||
           v050_arm(callback,(uintptr_t)text);
    }
    unlock();
    return ok;
}
#endif
#endif

/* Publish only while the setup page is dormant, on an otherwise empty GUI
 * stack. Previous stock indices resolve to identical bytes on either side of
 * the swap. Publish the expanded descriptor last. */
FxResult z5_menu_publish(void) {
    z5_ui->publication = 1;
    if (atomic_load(&cancelled)) return FX_STATE;
    for (unsigned i=0; !roots_ok(); ++i) {
        if (z5_aborted() || atomic_load(&cancelled)) return FX_INTERRUPTED;
        if (i == 500u) return FX_TIMEOUT;
        if (CALL(Z5_TASK_DELAY, int32_t, uint32_t)(1)) return FX_IO;
    }
#ifdef Z5_M2_FULL
    /* A stock Setup surface can stay live for the entire retry window.
     * Avoid building a text bank on every busy poll. Recheck at the swap. */
    lock();
    FxNativePage *current = CALL(ZUI_GUI_CURRENT_PAGE, FxNativePage *, void)();
    uint32_t busy = publication_busy(SLOT(ZUI_SETUP_PAGE_ID),current);
    if (busy) {
        z5_ui->publication = 4;
        z5_ui->last_route = busy;
        z5_ui->last_page = current ? (current->identity >> 16) : 0u;
        z5_ui->reason = FX_BUSY;
    }
    unlock();
    if (busy) return FX_BUSY;
    z5_ui->reason = FX_OK;
#endif
    ui = reserve(0, sizeof(*ui));
    if (!ui) return FX_BUDGET;
    memset(ui, 0, sizeof(*ui));
    z5_ui->publication = 2;
#ifdef Z5_DYNAMIC
    ui->texts=(z5_slim_text_table){ui->slots,Z5_SLOTS,true};
#endif
    FxResult r = build_pages();
    if (r == FX_OK) {
        z5_ui->publication = 3;
        r = text_resources();
    }
    const size_t arena=sizeof(*ui)+sizeof apps+sizeof z5_metrics+sizeof wake+sizeof z5_hud
#ifdef Z5_DYNAMIC
        +sizeof pending+sizeof power_owner
#endif
        ;
    if (r==FX_OK && arena+ui->bank->bytes>=250000u) r=FX_BUDGET;
    if (r == FX_OK) {
        z5_ui->publication = 4;
        lock();
        FxNativePage *setup = SLOT(ZUI_SETUP_PAGE_ID);
        FxNativePage *cur = CALL(ZUI_GUI_CURRENT_PAGE, FxNativePage *, void)();
#ifdef Z5_M2_FULL
        uint32_t busy_mask = publication_busy(setup,cur);
#else
        uint32_t busy_mask = (!roots_ok() ? 1u : 0u) |
                             (!free_slot(SLOT(ZUI_MAIN)) ? 2u : 0u) |
                             (!free_slot(SLOT(ZUI_HELLO)) ? 4u : 0u) |
                             (setup->content ? 8u : 0u) |
                             (setup->surface ? 16u : 0u) |
                             ((cur == setup || cur == SLOT(ZUI_MAIN) || cur == SLOT(ZUI_HELLO)) ? 32u : 0u);
#endif
#ifdef Z5_V050
        if (!v050_running() || stopped()) r=FX_INTERRUPTED;
        else if (!busy_mask && !v050_arm(callback,(uintptr_t)text)) r=FX_INTERRUPTED;
#else
        if (z5_aborted() || atomic_load(&cancelled)) r=FX_INTERRUPTED;
#endif
        else if (busy_mask) {
            /* Physical Z5II boots straight into LiveView page 1590 (stack depth 1).
             * Only reject when Setup/Fenestra/Hello itself is active or roots/slots are dirty. */
            z5_ui->last_route = busy_mask;
            z5_ui->last_page = cur ? (cur->identity >> 16) : 0u;
            r = FX_BUSY;
        } else {
            z5_ui->last_page = cur ? (cur->identity >> 16) : 0u;
            z5_ui->arena_bytes = (uint32_t)arena + ui->bank->bytes;
#ifdef Z5_V050
            old_main=*SLOT(ZUI_MAIN);
            old_child=*SLOT(ZUI_HELLO);
#endif
            READ(ZUI_FONT_MAP_ROOT) = (uintptr_t)ui->bank->fonts;
            READ(ZUI_TEXT_ATTR_ROOT) = (uintptr_t)ui->bank->attributes;
#ifndef Z5_V050
            atomic_store_explicit(callback,(uintptr_t)text,memory_order_release);
#endif
            *SLOT(ZUI_MAIN) = ui->main.page;
#ifdef Z5_M3_SD
            *SLOT(ZUI_HELLO) = ui->child.page;
#else
            if (app_count) *SLOT(ZUI_HELLO) = ui->child.page;
#endif
            atomic_thread_fence(memory_order_release);
            *(volatile uintptr_t *)&setup->descriptor = (uintptr_t)&ui->setup;
#ifdef Z5_V050
            installed=true;
            /* If SysC won during the descriptor stores, undo under this
             * mutex before any native draw. Retain the now-exposed bank. */
            if (!v050_running() || stopped()
#ifdef Z5_WAVE1
                || !ux_install()
#endif
                ) {
                atomic_store(callback,0);
                setup->descriptor=ZUI_SETUP_DESCRIPTOR;
                *SLOT(ZUI_MAIN)=old_main;
                *SLOT(ZUI_HELLO)=old_child;
                READ(ZUI_FONT_MAP_ROOT)=ZUI_OLD_FONTS;
                READ(ZUI_TEXT_ATTR_ROOT)=ZUI_OLD_ATTRS;
                installed=false;
                z5_ui->reason=FX_INTERRUPTED;
                unlock();
                return FX_INTERRUPTED;
            }
#endif
            z5_ui->publication = 5;
        }
        unlock();
    }
    if (r != FX_OK) {
        if (ui->bank) fx_native_text_bank_destroy((FxIndexMemory){0,reserve,drop}, ui->bank);
        drop(0, ui);
        ui = 0;
        z5_ui->reason = r;
    }
    return r;
}
