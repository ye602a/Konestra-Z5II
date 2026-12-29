// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "z5_atomic.h"
/* C 1.20 only. The pinned WL path batcher runs in the Port, with a
 * restricted viewport and no global, image or text extension service. */
#ifdef Z5_M3_SD
#undef FX_UNIVERSAL_CORE
#include "m3_display.h"
#include "m2_base.h"
#include "bindings.h"
#include "menu.h"
#include "port_worker.h"
#define fx_native_display_profile z5_display
#include "native_display_vg.c"

static bool mapped(uintptr_t p, unsigned bytes) {
    return !(p&7u) && p>=0xa00000000ull && p<=0xa40000000ull-bytes;
}
static FxNativePage *leaf(void) {
    FxNativePage *p=((FxNativePage *(*)(void))ZUI_GUI_CURRENT_PAGE)();
    FxNativePage *visited[16];
    for (unsigned i=0;i<16;i++) {
        if (!mapped((uintptr_t)p,96)) return NULL;
        for (unsigned j=0;j<i;j++) if (visited[j]==p) return NULL;
        visited[i]=p;
        if (!p->next) return p;
        p=(FxNativePage *)p->next;
    }
    return NULL;
}
static void target_enable(unsigned mask,unsigned kind,unsigned target,unsigned on) {
    ((void (*)(unsigned,unsigned,unsigned,unsigned))0x403ff004)(mask,kind,target,on);
    ((void (*)(unsigned))0x403fd664)(mask);
}
_Static_assert(sizeof(FxNativeDisplayProfile)==70*sizeof(uintptr_t),"WL display ABI");
const FxNativeDisplayProfile z5_display={
    .ram_begin=0xa00000000ull,.ram_end=0xa40000000ull,
    .gui_mutex=0xa03421ff8ull,.current_view_pointer=0xa0338a9b8ull,
    .shooting_view_id=3,.global_surface_index=4,.row_children_offset=0x130,
    .draw_utf8_text=0,.native_current_page=(uintptr_t)leaf,
    .native_graphics_target_enable=(uintptr_t)target_enable,
    .native_global_surface=0x403a2a48,
    .native_global_target=0x403fd95c,
    .gui_surface_initialize=0x40334bcc,
    .native_graphics_current_device=0x403fe7f8,
    .native_graphics_target_enabled=0x4034c2d8,
    .native_graphics_backing_rectangle=0x4034c668,
    .native_view_id=0x4039c6a0,
    .native_view_state=0x4039c65c,
    .native_menu_progress=0x403fca14,
    .native_menu_compositor_submit=0x403fca78,
    .native_menu_find_row_by_id=0x403fd6fc,
    .row_draw=0x4032a150,
    .gui_base_initialize=0x4032944c,
    .gui_bind_target=0x40329488,
    .gui_target_dimensions=0x403294b8,
    .gui_draw_body=0x40330d6c,
    .gui_extended_draw_body=0x40334c64,
    .gui_get_visible=0x403fe3e8,
    .gui_set_visible=0x403fe3dc,
    .gui_mark_object_dirty=0x403fe3cc,
    .gui_object_insert=0x403fd6f8,
    .gui_object_remove=0x403fd700,
    .compound_draw=0x4032ec1c,
    .second_compound_draw=0x403342e8,
    .native_constant_paint_rectangle=0x403350f8,
    .native_transparent_clear_rectangle=0x403359d4,
    .native_rgba_float_conversion=0x402f1f14,
    .native_object_dispatch=0x4033158c,
    .native_graphics_acquire=0x40328fbc,
    .native_graphics_release=0x40328fc0,
    .native_mutex_acquire=0x40d31238,
    .native_mutex_release=0x40d311e4,
    .native_list_begin=0x40c7ab18,
    .native_list_count=0x40c7a768,
    .native_list_next=0x40c7a8d4,
    .vgGetError=0x402517fc,
    .vgSeti=0x402518a8,
    .vgSetfv=0x40251908,
    .vgGeti=0x40251a84,
    .vgGetfv=0x40251ae8,
    .vgSetParameteri=0x40251db8,
    .vgSetParameterfv=0x40251f34,
    .vgLoadMatrix=0x40252a68,
    .vgGetMatrix=0x40252ac0,
    .vgClear=0x40252e8c,
    .vgCreatePath=0x40252f0c,
    .vgClearPath=0x40252fb0,
    .vgDestroyPath=0x4025301c,
    .vgAppendPathData=0x4025321c,
    .vgDrawPath=0x402538fc,
    .vgCreatePaint=0x40253998,
    .vgDestroyPaint=0x40253a04,
    .vgSetPaint=0x40253a74,
    .vgGetPaint=0x40253b2c,
    .vgCreateImage=0x40253d10,
    .vgDestroyImage=0x40253e40,
    .vgImageSubData=0x40253f74,
    .vgDrawImage=0x4025449c,
    .vgSetPixels=0x40254534,
    .vgGetPixels=0x40254730,
};

/* A single foreground transaction. No callback is retained across a
 * submit. If removal cannot be verified, quarantine the static node. */
enum { OBJECT_ID=0x7fe0 };
enum { TRIES, LINKED, DRAWS, PRESENTED, WIDTH, HEIGHT,
       X0,Y0,X1,Y1, VG_BEFORE,VG_AFTER, ERROR, READERS, REMOVED, QUADS, SEQ,
       KIND,DEVICE,TARGET, WORDS };
_Atomic unsigned z5_scene_log[WORDS];
#define LOG(i) z5_scene_log[i]
/* Captured on APPMENU immediately after the transaction, before redraw. */
Z5SceneFailure z5_scene_failure(void) {
    return (Z5SceneFailure){LOG(ERROR),LOG(KIND),LOG(DEVICE),LOG(TARGET),LOG(WIDTH),LOG(HEIGHT)};
}
static FxNativeDisplay display;
#ifdef Z5_V050
static _Atomic unsigned gate;
#else
static _Atomic bool gate;
#endif
static unsigned producer;
static FxUiFocus expected;

static bool focused(void) {
    return !z5_aborted() && z5_slot_online(producer) && z5_scene_focused(producer,&expected);
}

void fxi_native_display_bind(FxNativeDisplay *d) {
    FN(gui_bind_target,void (*)(void *))(d->object);
}
uint32_t fxi_native_display_is_current_locked(const FxNativeDisplay *d) {
    FxNativePage *p=leaf();
    return p && p==d->page && p->content==(uintptr_t)d->surface &&
        focused();
}
static void paint(FxNativeDisplay *d) {
    const uint16_t *v=d->viewport;
    const unsigned rgba=(d->scene->commands[0].rgb<<8)|255u;
    const unsigned *t=(const unsigned *)((const uint8_t *)d->surface+0x108);
    FN(native_graphics_acquire,void (*)(void))();
    /* C 1.20: w3 bit 0 denotes caller ownership of the graphics mutex. */
    /* 4034a0fc returns success without binding when the buffer is NULL. */
    unsigned kind=LOG(KIND),device=LOG(DEVICE),target=LOG(TARGET);
    const uint8_t *record=((const uint8_t *(*)(unsigned,unsigned,unsigned))0x403491d0)
        (kind,device,target);
    if (t[0]!=kind || t[1]!=device || t[2]!=target ||
        !record || !*(const uintptr_t *)(record+0x28) ||
        !((unsigned (*)(unsigned,unsigned,unsigned,unsigned))0x4034a04c)(kind,device,target,1)) {
        d->error=1;
        FN(native_graphics_release,void (*)(void))();
        return;
    }
    unsigned before=FN(vgGetError,unsigned (*)(void))();
    z5_or(&LOG(VG_BEFORE),before);
    if (!before) {
        const unsigned keys[]={0x1131,0x1100,0x1101,0x1102,0x1104,0x1105,0x1130,0x1170};
        const unsigned values[]={0,0x1400,0x1901,1,0x2001,0x1f00,0,0};
        enum { STATES=sizeof keys/sizeof *keys };
        unsigned saved[STATES],matrix[9],clear[4],color[4];
        const unsigned unit[]={0x3f800000,0,0,0,0x3f800000,0,0,0,0x3f800000};
        for (unsigned i=0;i<STATES;i++) {
            saved[i]=FN(vgGeti,unsigned (*)(unsigned))(keys[i]);
            FN(vgSeti,void (*)(unsigned,unsigned))(keys[i],values[i]);
        }
        FN(vgGetMatrix,void (*)(void *))(matrix);
        FN(vgLoadMatrix,void (*)(const void *))(unit);
        FN(vgGetfv,void (*)(unsigned,unsigned,void *))(0x1121,4,clear);
        if (d->scene->commands[0].scale==FX_SCENE_CLEAR_TRANSPARENT)
            memset(color,0,sizeof color);
        else FN(native_rgba_float_conversion,void (*)(unsigned,void *))(rgba,color);
        FN(vgSetfv,void (*)(unsigned,unsigned,const void *))(0x1121,4,color);
        FN(vgClear,void (*)(unsigned,unsigned,unsigned,unsigned))
            (v[0],d->height-v[3],v[2]-v[0],v[3]-v[1]);
        draw_scene_commands(d,NULL,0);
        FN(vgSetfv,void (*)(unsigned,unsigned,const void *))(0x1121,4,clear);
        FN(vgLoadMatrix,void (*)(const void *))(matrix);
        for (unsigned i=STATES;i--;) FN(vgSeti,void (*)(unsigned,unsigned))(keys[i],saved[i]);
        d->error|=FN(vgGetError,unsigned (*)(void))();
        z5_or(&LOG(VG_AFTER),d->error);
    } else d->error=before;
    FN(native_graphics_release,void (*)(void))();
}
static unsigned callback(void *obj,void *progress) {
    (void)progress;
    FxNativeDisplay *d=&display;
    if (obj!=d->object || !z5_take(&gate,false)) return 1;
    if (!z5_pin(&LOG(READERS))) return 1;
    if (fxi_native_display_is_current_locked(d)) {
        paint(d);
        z5_add(&LOG(DRAWS),1);
        LOG(QUADS)=d->rectangles;
    } else d->error=1;
    z5_drop(&LOG(READERS),1);
    return !d->error;
}
static void *find(void *parent) {
    return FN(native_menu_find_row_by_id,void *(*)(unsigned,void *))(OBJECT_ID,parent);
}
static int count(void *parent) {
    return FN(native_list_count,int (*)(void *))((uint8_t *)parent+0xc8);
}
static unsigned draw_locked(FxNativeDisplay *d) {
    FxNativePage *page=leaf();
    if (page!=(FxNativePage *)(uintptr_t)(ZUI_ROOT+ZUI_HELLO*sizeof(*page)) ||
        page->identity>>16!=ZUI_HELLO || !mapped(page->descriptor,64) || fx_native_page_modal(page))
        return 1;
    if (!mapped(page->content,0x118)) return 2;
    void *surface=(void *)page->content;
    uintptr_t *root=surface;
    const unsigned *t=(const unsigned *)((uint8_t *)surface+0x108);
    LOG(KIND)=t[0]; LOG(DEVICE)=t[1]; LOG(TARGET)=t[2];
    /* Read the indicated record without binding an unexpected surface.
     * 403491d0 indexes by device unchecked and aliases target >4 to 0. */
    bool legal=t[0]==1 && z5_scene_device(t[1]) && t[2]<=4;
    if (legal) {
        unsigned dim=((unsigned (*)(unsigned,unsigned,unsigned))0x4034c0a0)(t[1],t[0],t[2]);
        LOG(WIDTH)=d->width=dim&65535;
        LOG(HEIGHT)=d->height=dim>>16;
    }
    if (root[0x48/8]!=z5_display.gui_draw_body || root[0xb0/8]!=z5_display.gui_extended_draw_body)
        return 3;
    d->page=page;
    d->surface=surface;
    if (!fxi_native_display_is_current_locked(d)) return 4;
    /* 403b8ce4..403b8d04 assigns logical layer 2 to page->content.
     * Modes 0..3 at 429a95b4 select physical layers 2,3,1,2. */
    if (!legal || t[2]<1 || t[2]>3 ||
        t[2]!=FN(native_global_target,unsigned (*)(unsigned))(2)) return 5;
    int before=count(surface);
    if (before<1 || before>=64 || find(surface)) return 6;
    uint16_t viewport[4];
    if (!z5_scene_viewport(d->width,d->height,viewport)) return 7;
    memset(d->object,0,sizeof d->object);
    memcpy(d->object+0x10,viewport,sizeof viewport);
    unsigned id=OBJECT_ID;
    memcpy(d->object,&id,4);
    memcpy(d->object+0x40,&surface,8);
    FN(gui_base_initialize,void (*)(void *))(d->object);
    uintptr_t cb=(uintptr_t)callback;
    memcpy(d->object+0x48,&cb,8);
    d->object[0x28]=d->object[0x2a]=d->object[0x3c]=1;
    fxi_native_display_bind(d);
    unsigned dim=FN(gui_target_dimensions,unsigned (*)(void *))(surface);
    if ((dim&65535)!=d->width || (dim>>16)!=d->height) {
        LOG(WIDTH)=dim&65535;
        LOG(HEIGHT)=dim>>16;
        return 7;
    }
    for (unsigned i=0;i<4;i++) LOG(X0+i)=d->viewport[i]=viewport[i];
    d->error=d->rectangles=0;
    d->exact_colors=1;
    unsigned calls=LOG(DRAWS);
    unsigned inserted=FN(gui_object_insert,unsigned (*)(void *,void *))(surface,d->object);
    bool valid=inserted && find(surface)==d->object && count(surface)==before+1;
    if (valid) {
        z5_add(&LOG(LINKED),1);
        atomic_store(&gate,true);
        FN(native_object_dispatch,unsigned (*)(void *,void *,void *))(d->object,NULL,NULL);
        atomic_store(&gate,false);
    }
    if (find(surface)==d->object)
        (void)FN(gui_object_remove,unsigned (*)(void *,void *))(surface,d->object);
    if (find(surface) || count(surface)!=before) return 9;
    if (!valid) return 8;
    z5_add(&LOG(REMOVED),1);
    return d->error || LOG(DRAWS)!=calls+1 ? 10 : 0;
}
/* Only the native menu task calls this function, including submission. */
unsigned z5_present(unsigned index,const FxUiFocus *focus,const FxScene *scene) {
    if (LOG(ERROR)==9) return 9;
    producer=index;
    expected=*focus;
    if (!focused()) return 1;
    z5_add(&LOG(TRIES),1);
    display.scene=scene;
    z5_add(&LOG(SEQ),1);
    LOG(ERROR)=LOG(KIND)=LOG(DEVICE)=LOG(TARGET)=LOG(WIDTH)=LOG(HEIGHT)=0;
    FN(native_mutex_acquire,void (*)(uintptr_t))(GUI_LOCK);
    unsigned err=draw_locked(&display);
    FN(native_mutex_release,void (*)(uintptr_t))(GUI_LOCK);
    display.scene=NULL;
    if (!err && !focused()) err=11;
    if (!err) {
        FN(native_menu_compositor_submit,void (*)(uintptr_t,unsigned,unsigned))
            (z5_display.native_menu_progress,3,7);
        z5_add(&LOG(PRESENTED),1);
    } else LOG(ERROR)=err;
    z5_add(&LOG(SEQ),1);
    return err;
}
#endif
