// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "m3_display.h"
#include <assert.h>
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
int main(void) {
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
    return 0;
}
