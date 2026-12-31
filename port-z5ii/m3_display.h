// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#ifndef Z5_M3_DISPLAY_H
#define Z5_M3_DISPLAY_H
#include <stdbool.h>
#include "fenestra_scene.h"
#include "fenestra_native_display.h"
extern const FxNativeDisplayProfile z5_display;
typedef struct {
    unsigned error,kind,device,target,width,height;
} Z5SceneFailure;
Z5SceneFailure z5_scene_failure(void);

/* Native pixels, half-open. Keep the two menu rows above the scene. */
static inline bool z5_scene_viewport(unsigned w,unsigned h,uint16_t v[4]) {
    if (w<320 || w>1920 || h<240 || h>1280) return false;
    v[0]=(uint16_t)(w*12/640);
    v[1]=(uint16_t)(h*180/422);
    v[2]=(uint16_t)(w*624/640);
    v[3]=(uint16_t)(h*408/422);
    return v[0]+64u<=v[2] && v[2]<=w && v[1]+48u<=v[3] && v[3]<=h;
}
static inline bool z5_scene_device(unsigned device) {
    return device==1 || device==2 || device==4;
}
enum { Z5_SCENE_BYTES=sizeof(FxSceneStore)+2*FX_SCENE_COMMANDS*sizeof(FxSceneCommand) };
void z5_scene_summary(unsigned index,unsigned commands);
/* Reserved only in our scene rows. C 1.20 notification bitmap: 0..675. */
enum { Z5_SCENE_EVENT=634 };
_Static_assert(Z5_SCENE_EVENT<=675, "native notification range");
uint32_t z5_scene_gui_draw(void *event);
bool z5_scene_focused(unsigned index,const FxUiFocus *focus);
unsigned z5_present(unsigned index,const FxUiFocus *focus,const FxScene *scene);
void z5_scene_fallback(unsigned index,unsigned commands);
#ifdef Z5_V052
#include "v050/qr_min.h"
#include "v050/qr_modal_ui.h"
#ifdef Z5_V060
bool z5_erase_qr(void);
#endif
/* FPW Atelier Darkroom QR + Live Info Modal (632x422 visible panel, +0U, temporary scratch).
 * Locks to exact scrolled visible viewport via 0x4034c668, draws matte #0D0D0E backdrop,
 * AA-OFF crisp QR on left + Google Sans Flex / SourceHanSansSC-Medium info panel on right.
 */
unsigned z5_present_qr(const QrMinMatrix *qr, const WdQrCardInfo *info);
#endif
#endif
