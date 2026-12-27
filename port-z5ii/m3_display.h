// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#ifndef Z5_M3_DISPLAY_H
#define Z5_M3_DISPLAY_H
#include "fenestra_scene.h"
#include "fenestra_native_display.h"
extern const FxNativeDisplayProfile z5_display;
enum { Z5_SCENE_BYTES=sizeof(FxSceneStore)+2*FX_SCENE_COMMANDS*sizeof(FxSceneCommand) };
void z5_scene_summary(unsigned index,unsigned commands);
FxResult z5_present(unsigned index,FxPlatformOwner *owner,const FxUiFocus *focus,const FxScene *scene);
#endif
