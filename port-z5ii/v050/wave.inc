// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* The single SD worker owns the request and all VFS operations. The UI
 * only enqueues. Hook consumers never wait for card or GUI services. */
#ifdef Z5_V052
#include "emulora_2a.h"
#else
#include "ux.h"
#endif

typedef struct {
    _Atomic unsigned mode,request,error,valid,saves,draws,scene_mask;
    _Atomic unsigned dirty[2],overrides[2],restores[2];
    _Alignas(16) UxTable custom,stock[2];
    uintptr_t callbacks[3][5];
    uint8_t visible[49];
    _Atomic uintptr_t model;
    uint32_t hidden[3];
    uint8_t compact[49][44];
    _Atomic unsigned projected,pc_guard,pc_held;
    /* Each native engine serializes its packer through submission. */
    _Alignas(16) UxTable inherited[2];
#ifdef Z5_DEV
    _Atomic unsigned calls,neutral_ok,last_reject_mask,observed_ctrl;
#endif
} UxRuntime;
static UxRuntime ux;
#ifdef Z5_V052
static Emulora em;
static _Atomic unsigned af_parked,af_preview_refs;
unsigned ux_options(void) { return atomic_load(&em.options); }
const char *ux_recipe_name(bool active) {
    if (!atomic_load(&ux.valid)) return NULL;
    EmuOptions v=em_unpack(ux_options());
    /* The selector edits the fallback. Home reflects a C01..C09 override
     * already submitted by a live engine, preferring the primary path. */
    if (active && v.bind) for (unsigned i=0;i<2;i++)
        if (atomic_load(&ux.dirty[i])) return em.title[atomic_load(&em.engine[i].recipe)];
    return em.title[v.index];
}
#ifdef Z5_V060
unsigned ux_recipe_count(void) { return atomic_load(&ux.valid) ? em.count:0u; }
/* C01..C09 are optional. Allocate once on first validated channel and
 * pin, like the catalogue, for the lifetime of the PORT and ISP readers. */
static UxTable *em_channel;
static void *af_alloc(void *ctx,unsigned bytes);
static _Atomic unsigned em_writer;
static UxTable *ux_recipe(unsigned index) {
    for (unsigned i=0;i<EM_CURVES;i++)
        if (em.channel[i]==index+1) return &em_channel[i];
    return &ux.custom;
}
#else
static UxTable *ux_recipe(unsigned index) {
    return index ? &em.extra[index-1]:&ux.custom;
}
#endif
#endif

unsigned ux_mode(void) { return atomic_load(&ux.mode); }
unsigned ux_pending(void) { return atomic_load(&ux.request); }
unsigned ux_error(void) {
    unsigned error=atomic_load(&ux.error);
    return error==1 && m3_power_file_refused(&m3_power) ? 4:error;
}
bool ux_request(unsigned row) {
    unsigned empty=0;
#ifdef Z5_V052
    return row<UX_ACTIONS && v050_running() && atomic_load(&slim.live)==1 &&
        z5_compare32(&ux.request,&empty,row+1);
#else
    return row<4 && v050_running() && atomic_load(&slim.live)==1 &&
        z5_compare32(&ux.request,&empty,row+1);
#endif
}

#ifdef Z5_V052
#include "emulora_sd.inc"
#else
/* Immutable for this boot after successful validation. Never overwrite
 * a live table. CRC32 covers all 794 bytes including the control word. */
__attribute__((noinline)) bool ux_load_lut(void) {
    if (atomic_load(&ux.valid)) return true;
    char path[]="A:\\FENESTRA\\PHOTO.2A";
    path[0]=z5_drive;
    _Alignas(4) uint8_t data[12+sizeof(UxTable)];
    unsigned n=0;
    if (!ticket() || load(NULL,guard,path,data,sizeof data,&n) || n!=sizeof data ||
        !ticket()) return false;
    uint32_t h[3];
    memcpy(h,data,sizeof h);
    if (h[0]!=UX_TABLE || h[1]!=sizeof(UxTable) || h[2]!=zsp_crc(data+12,sizeof(UxTable))) return false;
    memcpy(&ux.custom,data+12,sizeof(UxTable));
    if (!ux_valid_table(&ux.custom)) return false;
    atomic_store(&ux.valid,1);
    return true;
}
#endif
#include "ux_config.inc"
static bool ux_live(void) {
    return v050_running() && atomic_load(&slim.live)==1 &&
        v050_generation(atomic_load(W(0x6a0)),atomic_load(W(0x6ac)),accepted) &&
        !atomic_load(W(0x6d8)) && !atomic_load(&format_requested);
}

#include "picture.inc"
#ifdef Z5_V060
static void batt_hud_dcache_cvac(const void *,size_t);
#endif
#include "preview.inc"

/* Layout of the saved integer state in veneers.S. The surrounding
 * functions are compiled without SIMD/FPU register use. */
void ux_route(uintptr_t *x,unsigned site) {
    unsigned mode=ux_live() ? ux_mode():0;
    if (site==7) {
#ifdef Z5_V052
        if (!z5_pin(&af_preview_refs)) return;
        ux_preview(x,af_parked ? 0:mode);
        z5_drop(&af_preview_refs,1);
#else
        ux_preview(x,mode);
#endif
        return;
    }
    if (site<4 && (mode&UX_KEYS)) {
        static const char layout[2][39]={
            "0123456789QWERTYUIOPASDFGHJKL_ZXCVBNM ",
            "0123456789qwertyuiopasdfghjkl_zxcvbnm "};
        unsigned type=*(const volatile uint8_t *)0xa03515998ull;
        unsigned base=site==0 ? 9:site==1 ? 8:10;
        uintptr_t page=x[site==0 ? 8:site==1 ? 10:9];
        if (type>=1 && type<=4 && page<(type==2 ? 1u:2u) && x[base]==0x42a06262 &&
            x[site==0 ? 10:site==1 ? 11:8]==39) x[base]=(uintptr_t)layout;
    } else if (site>=4 && site<=6) {
        ux_project(x,site);
    }
#ifndef Z5_V060
    else if (site==8 &&
#ifdef Z5_V052
               ((mode&UX_GUIDE_MASK)>=UX_GUIDE) &&
#else
               mode>=UX_GUIDE &&
#endif
               x[19]<=2 && x[22]==6 &&
               x[20]==0xa0338c650ull && x[0]==0xa034607d4ull && x[21]==x[0] &&
               !*(const volatile uint8_t *)0xa03435e28ull) {
        const int16_t *v=(const int16_t *)(x[20]+(x[19]==1 ? 16:4));
        UxLines line[2];
        unsigned thick=*(const uint16_t *)(x[0]+26);
#ifdef Z5_V052
        unsigned gpreset=(mode&UX_GUIDE_MASK)/UX_GUIDE;
        if (ux_guides(line,v,thick,gpreset)) memcpy((void *)x[0],line,sizeof line);
#else
        if (ux_guides(line,v,thick,mode/UX_GUIDE)) memcpy((void *)x[0],line,sizeof line);
#endif
    }
#endif
}
/* Under the same GUI mutex as installed. No card access or waiting. */
bool ux_install(void) {
    if (!ux_live() || !v050_arm(PTR(V051_ROUTE),(uintptr_t)ux_route)) return false;
    if (!v050_arm(PTR(V051_RESTORE),(uintptr_t)ux_route)) {
        atomic_store(PTR(V051_ROUTE),0);
        return false;
    }
    ux_gui_attach();
    return true;
}
__attribute__((noinline)) void ux_retire(void) {
    ux.mode=0;
    ux.request=0;
    atomic_store(PTR(V051_ROUTE),0);
    /* Keep the PC/2A cleanup channel pinned. No new override can start on
     * a closed gate, even when a frame already holds the route. */
}
