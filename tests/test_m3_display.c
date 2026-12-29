// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "m3_display.h"
#include <assert.h>
#include <stdlib.h>
#include <stdatomic.h>
#include <pthread.h>
#include <sched.h>
#include <string.h>

static FxSceneCommand source[]={
    {FX_SCENE_CLEAR,0,0,0,0,0}, {FX_SCENE_RECT,0,0,612,228,0xffffff},
    {FX_SCENE_GLYPH,567,165,'A',9,0xff00}
};
FxResult fx_platform_module_transfer(FxPlatformOwner *owner,uint64_t addr,void *out,
                                     uint32_t bytes,uint32_t write) {
    (void)owner;
    if (addr!=(uintptr_t)source || bytes>sizeof source || write) return FX_ARGUMENT;
    memcpy(out,source,bytes);
    return FX_OK;
}
enum { Z5_MODULES=8 };
#define Z5_FREE free
static unsigned allocations, mode, ticks, draws, callbacks;
static FxUiFocus active={.epoch=1,.foreground=1,.control=1};
static atomic_bool reading, finish;
static pthread_t gui;
#include "m3_ui_owner.h"
static bool z5_ui_owner(void) { return m3_ui_matches(7,false); }
static bool z5_aborted(void) { return false; }
static bool z5_slot_online(unsigned i) { return i<8; }
static unsigned available;
static void *z5_vnvm_alloc(unsigned n,unsigned pool) {
    assert(!pool && n==131168);
    if (available<7864320u+n+128u) return NULL;
    ++allocations;
    return malloc(n);
}
FxResult fx_ui_focus_read(const FxPlatformOwner *o,FxUiFocus *f) {
    (void)o;
    *f=active;
    return FX_OK;
}
bool z5_scene_focused(unsigned i,const FxUiFocus *f) { return i<8 && f->epoch==active.epoch; }
void z5_scene_fallback(unsigned i,unsigned n) { assert(i<8 && n==3); }
static void z5_scene_frame(unsigned i,unsigned n) { assert(i<8 && n==3); ++draws; }
unsigned z5_present(unsigned i,const FxUiFocus *f,const FxScene *s) {
    assert(z5_scene_focused(i,f) && s && s->count==3);
    ++callbacks;
    if (mode==1) {
        atomic_store(&reading,true);
        while (!atomic_load(&finish)) sched_yield();
        assert(s->commands[1].rgb==123);
    }
    return mode==5 || mode==7 ? mode : 0;
}
static void *draw(void *ptr) { z5_scene_gui_draw(ptr); return NULL; }
static void post_scene(void) {
    if (mode==1) {
        assert(!pthread_create(&gui,NULL,draw,NULL));
        while (!atomic_load(&reading)) sched_yield();
    } else if (mode==2) ++active.epoch;
    else if (mode!=3) z5_scene_gui_draw(NULL);
}
static FxResult fx_port_task_delay_ticks(unsigned n) { assert(n==5); ++ticks; return FX_OK; }
#include "m3_scene_mailbox.h"

static void transactions(FxSceneSubmission *s) {
    bool mismatch=false;
    FxPlatformOwner owners[8]={0};
    assert(!z5_ui_owner() && !m3_ui_matches(0,true));
    atomic_store(&frame.state,QUEUED_FRAME);
    assert(z5_scene_gui_draw(NULL)==1 && atomic_load(&frame.state)==QUEUED_FRAME && !callbacks);
    atomic_store(&frame.state,IDLE_FRAME);
    assert(m3_ui_matches(7,true) && !m3_ui_matches(9,true) && !m3_ui_matches(9,false) && z5_ui_owner());
    available=7864320u+Z5_SCENE_BYTES+127u;
    assert(submit_frame(0,&owners[0],&active,s,&mismatch)==FX_BUDGET);
    assert(!frame.store && !allocations && !callbacks && atomic_load(&frame.state)==IDLE_FRAME);
    available=8229552u; /* First hardware FX10 sample, VNVM off. */
    for (unsigned i=0;i<8;i++) {
        FxUiFocus f=active;
        assert(submit_frame(i,&owners[i],&f,s,&mismatch)==FX_OK);
        assert(frame.store->frames==1 && draws==i+1 && allocations==1);
        scene_detach((i+1)%8);
    }
    for (mode=5;mode<=7;mode+=2) {
        assert(submit_frame(7,&owners[7],&active,s,&mismatch)==FX_STATE);
        assert(scene_progress(FX_STATE,mismatch) && draws==8);
    }
    mode=2;
    FxUiFocus old=active;
    assert(submit_frame(7,&owners[7],&old,s,&mismatch)==FX_STATE);
    z5_scene_gui_draw(NULL);
    mode=3;
    ticks=0;
    assert(submit_frame(7,&owners[7],&active,s,&mismatch)==FX_STATE && ticks==200);
    assert(callbacks==10 && allocations==1);
    mode=1;
    assert(submit_frame(7,&owners[7],&active,s,&mismatch)==FX_STATE);
    source[1].rgb=666;
    scene_detach(7);
    assert(submit_frame(0,&owners[0],&active,s,&mismatch)==FX_BUSY);
    atomic_store(&finish,true);
    assert(!pthread_join(gui,NULL));
    assert(!frame.store && atomic_load(&frame.state)==IDLE_FRAME);
    mode=0;
    assert(submit_frame(0,&owners[0],&active,s,&mismatch)==FX_OK && allocations==2);
    scene_detach(0);
    assert(!frame.store);
}

static void viewports(void) {
    const uint16_t cases[][6]={
        {640,422,12,180,624,408},{720,480,13,204,702,464},
        {960,640,18,272,936,618},{1024,682,19,290,998,659}
    };
    uint16_t v[4];
    for (unsigned i=0;i<sizeof cases/sizeof *cases;i++) {
        assert(z5_scene_viewport(cases[i][0],cases[i][1],v));
        assert(!memcmp(v,cases[i]+2,sizeof v));
    }
    assert(z5_scene_viewport(320,240,v) && z5_scene_viewport(1920,1280,v));
    assert(!z5_scene_viewport(319,240,v) && !z5_scene_viewport(320,239,v));
    assert(!z5_scene_viewport(1921,1280,v) && !z5_scene_viewport(1920,1281,v));
    assert(!z5_scene_viewport(UINT32_MAX,UINT32_MAX,v));
    for (unsigned i=0;i<9;i++) assert(z5_scene_device(i)==(i==1 || i==2 || i==4));
}

int main(void) {
    viewports();
    static FxSceneStore store;
    static FxSceneCommand pages[2][FX_SCENE_COMMANDS];
    _Static_assert(sizeof pages + sizeof store == Z5_SCENE_BYTES,"scene reserve");
    FxSceneSubmission sub={1,sizeof sub,1,612,228,3,(uintptr_t)source};
    fx_scene_init(&store,pages[0],pages[1]);
    assert(fx_scene_stage(&store,NULL,&sub)==FX_OK);
    const FxScene *first=fx_scene_candidate(&store);
    assert(first && first->commands!=source);
    fx_scene_commit(&store);
    source[1].rgb=123;
    assert(fx_scene_stage(&store,NULL,&sub)==FX_OK);
    assert(fx_scene_candidate(&store)->commands!=first->commands);
    assert(first->commands[1].rgb==0xffffff && store.frames==1);
    /* A failed transaction never advances front. */
    source[2].x++;
    assert(fx_scene_stage(&store,NULL,&sub)==FX_BOUNDS && !fx_scene_candidate(&store));
    source[2].x--;
    source[2].glyph=127;
    assert(fx_scene_stage(&store,NULL,&sub)==FX_BOUNDS);
    source[2].glyph='A';
    source[1].kind=FX_SCENE_IMAGE;
    assert(fx_scene_stage(&store,NULL,&sub)==FX_BOUNDS);
    source[1].kind=FX_SCENE_CLEAR;
    assert(fx_scene_stage(&store,NULL,&sub)==FX_INTEGRITY);
    source[1].kind=FX_SCENE_RECT;
    source[0].scale=FX_SCENE_CLEAR_TRANSPARENT;
    source[0].rgb=1;
    assert(fx_scene_stage(&store,NULL,&sub)==FX_INTEGRITY);
    source[0].rgb=0;
    sub.count=0;
    assert(fx_scene_stage(&store,NULL,&sub)==FX_BOUNDS);
    sub.count=FX_SCENE_COMMANDS+1;
    assert(fx_scene_stage(&store,NULL,&sub)==FX_BOUNDS);
    sub.count=3;
    assert(fx_scene_stage(&store,NULL,&sub)==FX_OK);
    assert(first->commands[1].rgb==0xffffff && store.frames==1);
    fx_scene_commit(&store);
    assert(store.frames==2 && store.scene[store.front].commands[1].rgb==123);
    transactions(&sub);
    return 0;
}
