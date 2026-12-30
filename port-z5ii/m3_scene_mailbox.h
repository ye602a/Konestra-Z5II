// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "z5_atomic.h"
/* One foreground store. No pointer into the worker or its stack crosses
 * the task boundary. The GUI never waits for the submitting task. */
#ifndef Z5_M3_SCENE_MAILBOX_H
#define Z5_M3_SCENE_MAILBOX_H
enum { IDLE_FRAME, STAGING_FRAME, QUEUED_FRAME, DRAWING_FRAME, DONE_FRAME, ABANDONED_FRAME };
static struct {
    _Atomic unsigned state;
    FxSceneStore *store;
    FxUiFocus focus;
    unsigned index, error;
} frame;

static bool transition(unsigned from,unsigned to) {
    return z5_compare32(&frame.state,&from,to);
}
static void discard_frame(void) {
    if (frame.store) {
        ((void (*)(void *))(uintptr_t)Z5_FREE)(frame.store);
        frame.store=NULL;
    }
    atomic_store(&frame.state,IDLE_FRAME);
}
static void scene_detach(unsigned index) {
    if (!transition(IDLE_FRAME,STAGING_FRAME)) return;
    if (frame.index==index) discard_frame();
    else atomic_store(&frame.state,IDLE_FRAME);
}
#ifdef Z5_V052
bool z5_scene_has_queued(void) {
    return atomic_load(&frame.state)==QUEUED_FRAME;
}
#endif
uint32_t z5_scene_gui_draw(void *event) {
    (void)event;
    if (!z5_ui_owner() || !transition(QUEUED_FRAME,DRAWING_FRAME)) return 1;
    const FxScene *s=fx_scene_candidate(frame.store);
    unsigned index=frame.index;
    frame.error=z5_present(index,&frame.focus,s);
    if (!frame.error) {
        fx_scene_commit(frame.store);
        z5_scene_frame(index,s->count);
    } else if (frame.error!=9 && z5_scene_focused(index,&frame.focus)) {
        z5_scene_fallback(index,s->count);
    }
    /* A timed-out producer cannot reclaim a borrowed snapshot. */
    if (!transition(DRAWING_FRAME,DONE_FRAME)) discard_frame();
    return 1;
}
static FxResult submit_frame(unsigned index,FxPlatformOwner *owner,const FxUiFocus *focus,
                             const FxSceneSubmission *s,bool *mismatch) {
    if (!transition(IDLE_FRAME,STAGING_FRAME)) return FX_BUSY;
    if (!frame.store) {
        /* Only the shared scene store uses the M3 runtime floor here.
         * The stricter startup floor can reject the first Play with
         * VNVM off even when the full scene and menu reserve fit. */
#ifdef Z5_V050
        frame.store=z5_general(Z5_SCENE_BYTES,0);
#else
        frame.store=z5_vnvm_alloc(Z5_SCENE_BYTES,0);
#endif
        if (!frame.store) {
            atomic_store(&frame.state,IDLE_FRAME);
            return FX_BUDGET;
        }
        frame.index=Z5_MODULES;
    }
    if (frame.index!=index || focus->epoch!=frame.focus.epoch) {
        FxSceneCommand *first=(FxSceneCommand *)(frame.store+1);
        fx_scene_init(frame.store,first,first+FX_SCENE_COMMANDS);
    }
    frame.focus=*focus;
    frame.index=index;
    FxResult r=fx_scene_stage(frame.store,owner,s);
    if (r!=FX_OK) {
        atomic_store(&frame.state,IDLE_FRAME);
        return r;
    }
    atomic_store(&frame.state,QUEUED_FRAME);
    for (unsigned i=0;i<200;i++) {
        if (atomic_load(&frame.state)==DONE_FRAME) break;
        FxUiFocus now;
        if (z5_aborted() || !z5_slot_online(index) || fx_ui_focus_read(owner,&now)!=FX_OK ||
            !now.foreground || now.epoch!=focus->epoch || now.control!=focus->control) break;
        /* A view transition may clear a coalesced flag. Re-signal while
         * pending, never synthesize a key or invoke the handler inline. */
        if (!(i%20) && atomic_load(&frame.state)==QUEUED_FRAME) post_scene();
        if (fx_port_task_delay_ticks(5)!=FX_OK) break;
    }
    if (transition(QUEUED_FRAME,IDLE_FRAME) || transition(DRAWING_FRAME,ABANDONED_FRAME))
        return FX_STATE;
    *mismatch=frame.error==5 || frame.error==7;
    r=frame.error ? FX_STATE : FX_OK;
    atomic_store(&frame.state,IDLE_FRAME);
    return r;
}
static bool scene_progress(FxResult result,bool mismatch) {
    return result==FX_STATE && mismatch;
}
#endif
