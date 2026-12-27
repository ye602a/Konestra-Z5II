// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* QEMU-only menu calibration. Coordinates in the logical content box. */
#include "fenestra_scene_sdk.h"
enum { OPEN, PAGE, POLL, FOCUS, FRAME };
static FxSdkClient sdk;
static uint64_t binding;
static unsigned phase, frame;
static const FxSceneCommand pattern[]={
    {FX_SCENE_CLEAR,0,0,0,0,0x182038},
    {FX_SCENE_RECT,12,12,24,18,0xf03020},
    {FX_SCENE_RECT,576,12,24,18,0x18de44},
    {FX_SCENE_RECT,12,198,24,18,0x2460ef},
    {FX_SCENE_RECT,576,198,24,18,0xeab414},
    {FX_SCENE_RECT,24,21,45,24,0xb030c0},
    {FX_SCENE_RECT,90,60,54,24,0x12ccee},
    {FX_SCENE_RECT,111,48,18,48,0x12ccee},
    {FX_SCENE_GLYPH,282,81,'A',9,0xffffff}
};
static const FxSceneCommand baseline={FX_SCENE_CLEAR,0,0,0,FX_SCENE_CLEAR_TRANSPARENT,0};
int fenestra_module_entry(const FxModuleServices *base) {
    const FxServiceModule *api=(const FxServiceModule *)base;
    if (sdk.pending) {
        FxServiceReply a;
        if (fx_sdk_take(&sdk,api,&a)!=FX_OK) return 1;
        if (a.result==FX_BUSY) { /* keep current phase */ }
        else if (phase==FRAME && a.result==FX_STATE) phase=POLL;
        else if (phase==POLL && (a.result==FX_EMPTY || a.result==FX_OK)) phase=FOCUS;
        else if (a.result!=FX_OK) return 2;
        else if (phase==OPEN) { binding=a.value[0]; phase=PAGE; }
        else if (phase==PAGE) phase=POLL;
        else if (phase==FOCUS) {
            FxUiFocus f;
            if (a.bytes!=sizeof f) return 3;
            __builtin_memcpy(&f,a.data,sizeof f);
            phase=f.foreground ? FRAME : POLL;
        } else ++frame;
    }
    FxResult r;
    if (phase==OPEN) r=fx_sdk_open(&sdk,api,"camera.display.scene",1);
    else if (phase==PAGE) {
        FxUiControl page={.abi=1,.bytes=sizeof page,.id=1,.kind=FX_UI_PAGE,
            .flags=FX_UI_VISIBLE|FX_UI_ENABLED|FX_UI_ROOT,.label="Calibration"};
        r=fx_sdk_ui(&sdk,api,&page);
    } else if (phase==POLL) r=fx_sdk_events(&sdk,api);
    else if (phase==FOCUS) r=fx_sdk_ui_query(&sdk,api,1);
    else r=fx_sdk_scene_submit(&sdk,api,binding,1,612,228,frame<14 ? &baseline : pattern,
                               frame<14 ? 1 : sizeof pattern/sizeof pattern[0]);
    return r==FX_OK ? 0 : 4;
}
