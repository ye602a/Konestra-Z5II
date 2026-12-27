// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#ifndef Z5_M3_DISPLAY_H
#define Z5_M3_DISPLAY_H
#include <stdbool.h>
#include "fenestra_scene.h"
#include "fenestra_native_display.h"
extern const FxNativeDisplayProfile z5_display;
enum { Z5_SCENE_BYTES=sizeof(FxSceneStore)+2*FX_SCENE_COMMANDS*sizeof(FxSceneCommand) };
void z5_scene_summary(unsigned index,unsigned commands);
/* Reserved only in our scene rows. C 1.20 notification bitmap: 0..675. */
enum { Z5_SCENE_EVENT=634 };
_Static_assert(Z5_SCENE_EVENT<=675, "native notification range");
uint32_t z5_scene_gui_draw(void *event);
bool z5_scene_focused(unsigned index,const FxUiFocus *focus);
unsigned z5_present(unsigned index,const FxUiFocus *focus,const FxScene *scene);
void z5_scene_fallback(unsigned index,unsigned commands);
#endif
