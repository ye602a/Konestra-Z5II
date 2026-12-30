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
#ifdef Z5_V052
#define Z5_QR_MODAL_IMPL 1
#include "v050/qr_modal_ui.h"
/* =========================================================================
 * Route 1 Round 3 (R265 [P1-3]): FPW Atelier Darkroom QR + Live Info Modal (+0U, 0 B Pool 0!)
 *  - Locks to exact visible menu viewport [vx0, vy0, vx1, vy1] via 0x4034c668 so scrolling
 *    NEVER crops the QR under the header bar or leaks menu rows underneath.
 *  - Draws matte #0D0D0E darkroom backdrop, AA-OFF sharp RLE QR on left, and real
 *    Google Sans Flex + 2-bit SourceHanSansSC-Medium typography strips via sABGR8888 (193u)
 *    using a single reusable static BSS strip buffer (0 B Pool 0 heap).
 * ========================================================================= */
static const QrMinMatrix *qr_active_matrix;
static const WdQrCardInfo *qr_active_info;
#ifdef Z5_V060
extern unsigned z5_pool_remaining(void);
typedef struct {
    QrMinRect rle[QR_MIN_MAX_RECTS];
    uint8_t   strip[QRM_STRIP_W * QRM_STRIP_H * 4u];
} QrScratchV060;
static QrMinRect *qr_rle_buf;
static uint8_t   *qr_strip_rgba;
#else
static QrMinRect qr_rle_buf[QR_MIN_MAX_RECTS];
static uint8_t qr_strip_rgba[QRM_STRIP_W * QRM_STRIP_H * 4u];
#endif
static _Atomic unsigned qr_gate;

typedef struct {
    FxNativeDisplay *d;
    int ox, oy;
    int vw, vh;
    uint32_t path;
    uint32_t paint_black;
    uint32_t old_paint;
    unsigned err;
} QrVgCtx;

static void qr_vg_fill_rect(void *vctx, int x, int y, int w, int h, uint32_t rgba_be) {
    QrVgCtx *c = (QrVgCtx *)vctx;
    int rx = c->ox + x;
    int ry = c->oy + y;
    int x1 = rx + w, y1 = ry + h;
    if (rx < 0) rx = 0;
    if (ry < 0) ry = 0;
    if (x1 > (int)c->d->width) x1 = (int)c->d->width;
    if (y1 > (int)c->d->height) y1 = (int)c->d->height;
    if (x1 <= rx || y1 <= ry) return;
    unsigned col[4];
    FN(native_rgba_float_conversion, void (*)(unsigned, void *))(rgba_be, col);
    FN(vgSetfv, void (*)(unsigned, unsigned, const void *))(0x1121, 4, col);
    FN(vgClear, void (*)(unsigned, unsigned, unsigned, unsigned))(
        (unsigned)rx, (unsigned)((int)c->d->height - y1),
        (unsigned)(x1 - rx), (unsigned)(y1 - ry));
}

static void qr_vg_draw_qr(void *vctx, int x, int y, int sz, const QrMinMatrix *m) {
    QrVgCtx *c = (QrVgCtx *)vctx;
    int bx = c->ox + x;
    int by = c->oy + y;
    int16_t scale = 0;
    QrMinRect qz = {0, 0, 0, 0};
    unsigned nrects = (sz >= 80 && bx >= 0 && by >= 0 &&
                       bx + sz <= (int)c->d->width && by + sz <= (int)c->d->height)
        ? qr_min_rle_rects_tight(m, (int16_t)bx, (int16_t)by, (int16_t)sz,
                                 QRM_QR_QUIET_MOD,
                                 qr_rle_buf, QR_MIN_MAX_RECTS, &scale, &qz)
        : 0u;
    if (nrects == 0u || qz.x < 0 || qz.y < 0 ||
        (int)qz.x + (int)qz.w > (int)c->d->width ||
        (int)qz.y + (int)qz.h > (int)c->d->height) {
        c->err = 12u;
        return;
    }
    qr_vg_fill_rect(vctx, qz.x - c->ox, qz.y - c->oy, qz.w, qz.h, QRM_QR_MAT_RGBA);

    if (!c->path || !c->paint_black) { c->err = 13u; return; }
    FN(vgSetPaint, void (*)(uint32_t, uint32_t))(c->paint_black, 2u);
    uint32_t batch = 0u;
    for (unsigned i = 0; i < nrects; i++) {
        uint32_t left   = (uint32_t)qr_rle_buf[i].x;
        uint32_t right  = (uint32_t)((int)qr_rle_buf[i].x + (int)qr_rle_buf[i].w);
        uint32_t top    = (uint32_t)((int)c->d->height - (int)qr_rle_buf[i].y);
        uint32_t bottom = (uint32_t)((int)c->d->height - ((int)qr_rle_buf[i].y + (int)qr_rle_buf[i].h));
        const uint32_t vertices[8] = {
            coordinate(left),  coordinate(bottom),
            coordinate(right), coordinate(bottom),
            coordinate(right), coordinate(top),
            coordinate(left),  coordinate(top),
        };
        const uint8_t commands[5] = {2u, 4u, 4u, 4u, 0u};
        memcpy(c->d->coordinates + batch * 8u, vertices, sizeof(vertices));
        memcpy(c->d->segments + batch * 5u, commands, sizeof(commands));
        if (++batch == 128u) {
            flush_path(c->d, c->path, batch);
            batch = 0u;
        }
    }
    if (batch) flush_path(c->d, c->path, batch);
    FN(vgSetPaint, void (*)(uint32_t, uint32_t))(c->old_paint, 2u);
}

static void qr_vg_blit_strip(void *vctx, int x, int y, unsigned w, unsigned h, const uint8_t *rgba_topdown) {
    QrVgCtx *c = (QrVgCtx *)vctx;
    int rx = c->ox + x;
    int ry = c->oy + y;
    if (w == 0u || h == 0u || rx < 0 || ry < 0 ||
        rx + (int)w > (int)c->d->width || ry + (int)h > (int)c->d->height) return;
    uint32_t img = FN(vgCreateImage, uint32_t (*)(uint32_t, int32_t, int32_t, uint32_t))
        (193u, (int32_t)w, (int32_t)h, 1u);
    if (!img) {
        c->err |= FN(vgGetError, unsigned (*)(void))();
        return;
    }
    uint32_t stride = w * 4u;
    FN(vgImageSubData, void (*)(uint32_t, const void *, int32_t, uint32_t, int32_t, int32_t, int32_t, int32_t))
        (img, rgba_topdown + (size_t)(h - 1u) * stride, -(int32_t)stride,
         193u, 0, 0, (int32_t)w, (int32_t)h);
    uint32_t left = (uint32_t)rx;
    uint32_t bottom = (uint32_t)((int)c->d->height - (ry + (int)h));
    uint32_t prev_m[9], im_m[9] = {
        0x3f800000u, 0u, 0u,
        0u, 0x3f800000u, 0u,
        coordinate(left), coordinate(bottom), 0x3f800000u
    };
    FN(vgSeti, void (*)(unsigned, unsigned))(0x1100u, 0x1401u);
    FN(vgGetMatrix, void (*)(void *))(prev_m);
    FN(vgLoadMatrix, void (*)(const void *))(im_m);
    FN(vgDrawImage, void (*)(uint32_t))(img);
    FN(vgLoadMatrix, void (*)(const void *))(prev_m);
    FN(vgSeti, void (*)(unsigned, unsigned))(0x1100u, 0x1400u);
    FN(vgDestroyImage, void (*)(uint32_t))(img);
}

#ifdef Z5_V060
/* GUI owner only. Retain coordinates and surface identity, never a QR lease. */
static struct {
    uintptr_t surface;
    unsigned kind,dev,target,w,h;
    int x,y,width,height;
    bool erase;
} qr_rect;
#endif
static void paint_qr(FxNativeDisplay *d) {
    const QrMinMatrix *m = qr_active_matrix;
    const WdQrCardInfo *info = qr_active_info;
    if (!m
#ifdef Z5_V060
        && !qr_rect.erase
#endif
        ) { d->error = 1; return; }
    const unsigned *t = (const unsigned *)((const uint8_t *)d->surface + 0x108);
    unsigned kind = LOG(KIND), device = LOG(DEVICE), target = LOG(TARGET);
    FN(native_graphics_acquire, void (*)(void))();
    const uint8_t *record = ((const uint8_t *(*)(unsigned, unsigned, unsigned))0x403491d0)
        (kind, device, target);
    if (t[0] != kind || t[1] != device || t[2] != target ||
        !record || !*(const uintptr_t *)(record + 0x28) ||
        !((unsigned (*)(unsigned, unsigned, unsigned, unsigned))0x4034a04c)(kind, device, target, 1)) {
        d->error = 1;
        FN(native_graphics_release, void (*)(void))();
        return;
    }
    unsigned before = FN(vgGetError, unsigned (*)(void))();
    z5_or(&LOG(VG_BEFORE), before);
    if (!before) {
        int16_t vis[4] = {0, 0, 0, 0};
        bool has_vis = (FN(native_graphics_backing_rectangle, uint32_t (*)(uint32_t, uint32_t, uint32_t, void *))
                            (device, kind, target, vis) & 1u) != 0u;
        QrmRect vrect;
        if (!qrm_intersect_viewport((int)d->width, (int)d->height, has_vis, vis, &vrect)) {
            d->error = 15u;
            FN(native_graphics_release, void (*)(void))();
            return;
        }
        bool full_modal = (info != NULL) && (vrect.w >= QRM_VIS_W) && (vrect.h >= QRM_VIS_H);
        int ox = vrect.x;
        int oy = vrect.y;
        int vw = vrect.w;
        int vh = vrect.h;
        if (full_modal) {
            ox = vrect.x + (vrect.w - QRM_VIS_W) / 2;
            oy = vrect.y + (vrect.h - QRM_VIS_H) / 2;
            vw = QRM_VIS_W;
            vh = QRM_VIS_H;
        }

        const unsigned keys[]   = {0x1131, 0x1100, 0x1101, 0x1102, 0x1103, 0x1104, 0x1105, 0x1130, 0x1170};
        const unsigned values[] = {0,      0x1400, 0x1901, 1,      0x1200, 0x2001, 0x1f00, 0,      0};
        enum { QSTATES = sizeof keys / sizeof *keys };
        unsigned saved[QSTATES], matrix[9], clear[4], black[4];
        const unsigned unit[] = {0x3f800000u, 0, 0, 0, 0x3f800000u, 0, 0, 0, 0x3f800000u};
        for (unsigned i = 0; i < QSTATES; i++) {
            saved[i] = FN(vgGeti, unsigned (*)(unsigned))(keys[i]);
            FN(vgSeti, void (*)(unsigned, unsigned))(keys[i], values[i]);
        }
        FN(vgGetMatrix, void (*)(void *))(matrix);
        FN(vgLoadMatrix, void (*)(const void *))(unit);
        FN(vgGetfv, void (*)(unsigned, unsigned, void *))(0x1121, 4, clear);

        QrVgCtx ctx;
        memset(&ctx, 0, sizeof(ctx));
        ctx.d = d;
        ctx.ox = ox;
        ctx.oy = oy;
        ctx.vw = vw;
        ctx.vh = vh;
#ifdef Z5_V060
        if (qr_rect.erase) {
            if (qr_rect.surface==(uintptr_t)d->surface && qr_rect.kind==kind &&
                qr_rect.dev==device && qr_rect.target==target &&
                qr_rect.w==d->width && qr_rect.h==d->height) {
                FN(vgSeti,void (*)(unsigned,unsigned))(0x1104,0x2000); /* VG_BLEND_SRC */
                ctx.ox=qr_rect.x;
                ctx.oy=qr_rect.y;
                qr_vg_fill_rect(&ctx,0,0,qr_rect.width,qr_rect.height,0);
            }
            goto restore_vg;
        }
        qr_rect.surface=(uintptr_t)d->surface;
        qr_rect.kind=kind; qr_rect.dev=device; qr_rect.target=target;
        qr_rect.w=d->width; qr_rect.h=d->height;
        qr_rect.x=ox; qr_rect.y=oy; qr_rect.width=vw; qr_rect.height=vh;
#endif
        ctx.path = fx_native_vg_create_path(z5_display.vgCreatePath);
        ctx.paint_black = FN(vgCreatePaint, uint32_t (*)(void))();
        if (ctx.paint_black) {
            FN(native_rgba_float_conversion, void (*)(unsigned, void *))(0x000000FFu, black);
            FN(vgSetParameteri, void (*)(uint32_t, uint32_t, int32_t))(ctx.paint_black, 0x1A00u, 0x1B00);
            FN(vgSetParameterfv, void (*)(uint32_t, uint32_t, int32_t, const void *))(ctx.paint_black, 0x1A01u, 4, black);
            ctx.old_paint = FN(vgGetPaint, uint32_t (*)(uint32_t))(2u);
        }

        if (full_modal) {
            const QrmBackend bk = { qr_vg_fill_rect, qr_vg_blit_strip, qr_vg_draw_qr };
            qrm_render_card(&bk, &ctx, m, info, qr_strip_rgba);
        } else {
            int sz = (vw < vh ? vw : vh) - 16;
            if (sz > 278) sz = 278;
            qr_vg_fill_rect(&ctx, 0, 0, vw, vh, 0x0D0D0EFFu);
            if (sz >= 80) qr_vg_draw_qr(&ctx, (vw - sz) / 2, (vh - sz) / 2, sz, m);
        }
        d->error |= ctx.err;

        if (ctx.paint_black) FN(vgDestroyPaint, void (*)(uint32_t))(ctx.paint_black);
        if (ctx.path)        FN(vgDestroyPath, void (*)(uint32_t))(ctx.path);
#ifdef Z5_V060
restore_vg:
#endif

        FN(vgSetfv, void (*)(unsigned, unsigned, const void *))(0x1121, 4, clear);
        FN(vgLoadMatrix, void (*)(const void *))(matrix);
        for (unsigned i = QSTATES; i--;)
            FN(vgSeti, void (*)(unsigned, unsigned))(keys[i], saved[i]);
        d->error |= FN(vgGetError, unsigned (*)(void))();
        z5_or(&LOG(VG_AFTER), d->error);
    } else {
        d->error = before;
    }
    FN(native_graphics_release, void (*)(void))();
}

static unsigned callback_qr(void *obj, void *progress) {
    (void)progress;
    FxNativeDisplay *d = &display;
    if (z5_aborted()) return 1;
    if (obj != d->object || !z5_take(&qr_gate, 0)) return 1;
    if (!z5_pin(&LOG(READERS))) return 1;
    FxNativePage *p = leaf();
    if (p && p == d->page && p->content == (uintptr_t)d->surface) {
        paint_qr(d);
        z5_add(&LOG(DRAWS), 1);
        LOG(QUADS) = d->rectangles;
    } else {
        d->error = 1;
    }
    z5_drop(&LOG(READERS), 1);
    return !d->error;
}

static unsigned draw_qr_locked(FxNativeDisplay *d) {
    if (z5_aborted()) return 1;
    FxNativePage *page = leaf();
    if (page != (FxNativePage *)(uintptr_t)(ZUI_ROOT + ZUI_HELLO * sizeof(*page)) ||
        page->identity >> 16 != ZUI_HELLO || !mapped(page->descriptor, 64) || fx_native_page_modal(page))
        return 1;
    if (!mapped(page->content, 0x118)) return 2;
    void *surface = (void *)page->content;
    uintptr_t *root = surface;
    const unsigned *t = (const unsigned *)((const uint8_t *)surface + 0x108);
    LOG(KIND) = t[0]; LOG(DEVICE) = t[1]; LOG(TARGET) = t[2];
    bool legal = t[0] == 1 && z5_scene_device(t[1]) && t[2] <= 4;
    if (legal) {
        unsigned dim = ((unsigned (*)(unsigned, unsigned, unsigned))0x4034c0a0)(t[1], t[0], t[2]);
        LOG(WIDTH) = d->width = dim & 65535;
        LOG(HEIGHT) = d->height = dim >> 16;
    }
    if (root[0x48 / 8] != z5_display.gui_draw_body || root[0xb0 / 8] != z5_display.gui_extended_draw_body)
        return 3;
    d->page = page;
    d->surface = surface;
    if (!legal || t[2] < 1 || t[2] > 3 ||
        t[2] != FN(native_global_target, unsigned (*)(unsigned))(2)) return 5;
    int before = count(surface);
    if (before < 1 || before >= 64 || find(surface)) return 6;
    uint16_t viewport[4] = {0, 0, (uint16_t)d->width, (uint16_t)d->height};
    memset(d->object, 0, sizeof d->object);
    memcpy(d->object + 0x10, viewport, sizeof viewport);
    unsigned id = OBJECT_ID;
    memcpy(d->object, &id, 4);
    memcpy(d->object + 0x40, &surface, 8);
    FN(gui_base_initialize, void (*)(void *))(d->object);
    uintptr_t cb = (uintptr_t)callback_qr;
    memcpy(d->object + 0x48, &cb, 8);
    d->object[0x28] = d->object[0x2a] = d->object[0x3c] = 1;
    fxi_native_display_bind(d);
    d->error = d->rectangles = 0;
    unsigned calls = LOG(DRAWS);
    unsigned inserted = FN(gui_object_insert, unsigned (*)(void *, void *))(surface, d->object);
    bool valid = inserted && find(surface) == d->object && count(surface) == before + 1;
    if (valid) {
        z5_add(&LOG(LINKED), 1);
        atomic_store(&qr_gate, 1u);
        FN(native_object_dispatch, unsigned (*)(void *, void *, void *))(d->object, NULL, NULL);
        atomic_store(&qr_gate, 0u);
    }
    if (find(surface) == d->object)
        (void)FN(gui_object_remove, unsigned (*)(void *, void *))(surface, d->object);
    if (find(surface) || count(surface) != before) return 9;
    if (!valid) return 8;
    z5_add(&LOG(REMOVED), 1);
    return d->error || LOG(DRAWS) != calls + 1 ? 10 : 0;
}

#ifdef Z5_V060
bool z5_erase_qr(void) {
    if (!qr_rect.surface) return true;
    if (z5_aborted() || LOG(ERROR)==9) return false;
    FN(native_mutex_acquire,void (*)(uintptr_t))(GUI_LOCK);
    qr_rect.erase=true;
    unsigned err=draw_qr_locked(&display);
    qr_rect.erase=false;
    if (!err) qr_rect.surface=0;
    else LOG(ERROR)=err;
    FN(native_mutex_release,void (*)(uintptr_t))(GUI_LOCK);
    return !err;
}
#endif

unsigned z5_present_qr(const QrMinMatrix *qr, const WdQrCardInfo *info) {
    if (z5_aborted()) return 1;
    if (!qr || qr->size < 21u || qr->size > QR_MIN_MAX_SIZE || LOG(ERROR) == 9) return 9;
#ifdef Z5_V060
    extern bool v060_qr_claim(unsigned);
    extern void v060_qr_release(void);
    if (!v060_qr_claim(sizeof(QrScratchV060))) return 8;
    QrScratchV060 *scratch = z5_general((unsigned)sizeof(QrScratchV060), 0u);
    if (!scratch) { v060_qr_release(); return 8; }
    qr_rle_buf = scratch->rle;
    qr_strip_rgba = scratch->strip;
#endif
    z5_add(&LOG(TRIES), 1);
    qr_active_matrix = qr;
    qr_active_info = info;
    z5_add(&LOG(SEQ), 1);
    LOG(ERROR) = LOG(KIND) = LOG(DEVICE) = LOG(TARGET) = LOG(WIDTH) = LOG(HEIGHT) = 0;
    FN(native_mutex_acquire, void (*)(uintptr_t))(GUI_LOCK);
    unsigned err = z5_aborted() ? 1u : draw_qr_locked(&display);
    FN(native_mutex_release, void (*)(uintptr_t))(GUI_LOCK);
    qr_active_matrix = NULL;
    qr_active_info = NULL;
#ifdef Z5_V060
    qr_rle_buf = NULL;
    qr_strip_rgba = NULL;
    ((void (*)(void *))Z5_FREE)(scratch);
    v060_qr_release();
#endif
    if (!err && !z5_aborted()) {
        FN(native_menu_compositor_submit, void (*)(uintptr_t, unsigned, unsigned))
            (z5_display.native_menu_progress, 3, 7);
        z5_add(&LOG(PRESENTED), 1);
    } else if (err) {
        LOG(ERROR) = err;
    }
    z5_add(&LOG(SEQ), 1);
    return err;
}
#endif
#endif
