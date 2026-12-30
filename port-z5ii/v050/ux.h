// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdatomic.h>

#ifdef Z5_V060
enum { UX_KEYS=1, UX_HIDE=2, UX_LUT=4, UX_GUIDE=8, UX_GUIDE_MASK=24, UX_BATT_HUD=32,
       UX_FOCAL_HUD=64, UX_ALL=127, UX_MAGIC=0x31355855, UX_TABLE=0x31354132, UX_CFG_VERSION=1,
       UX_ACT_KEYS=0, UX_ACT_HIDE, UX_ACT_PREVIEW, UX_ACT_GUIDES, UX_ACT_RECIPE,
       UX_ACT_STRENGTH, UX_ACT_TONE, UX_ACT_WARMTH, UX_ACT_BIND, UX_ACT_BATT_HUD,
       UX_ACT_PC_ENTRY, UX_ACT_HALATION, UX_ACT_GRAIN, UX_ACT_DATE, UX_ACT_WAV,
       UX_ACT_FOCAL_HUD, UX_ACT_GRID9, UX_ACT_LONGEXP, UX_ACT_FOCUSBOX,
       UX_ACT_USBC, UX_ACT_NO_DX, UX_ACT_HL_METER, UX_ACT_FN3,
       UX_ACTIONS };
#elif defined(Z5_V052)
enum { UX_KEYS=1, UX_HIDE=2, UX_LUT=4, UX_GUIDE=8, UX_GUIDE_MASK=24, UX_BATT_HUD=32,
       UX_ALL=63, UX_MAGIC=0x31355855, UX_TABLE=0x31354132, UX_CFG_VERSION=1,
       UX_ACT_KEYS=0, UX_ACT_HIDE, UX_ACT_PREVIEW, UX_ACT_GUIDES, UX_ACT_RECIPE,
       UX_ACT_STRENGTH, UX_ACT_TONE, UX_ACT_WARMTH, UX_ACT_BIND, UX_ACT_BATT_HUD,
       UX_ACTIONS };
#else
enum { UX_KEYS=1, UX_HIDE=2, UX_LUT=4, UX_GUIDE=8, UX_ALL=31,
       UX_MAGIC=0x31355855, UX_TABLE=0x31354132, UX_CFG_VERSION=1,
       UX_ROW=6, UX_ROWS=10 };
#endif
typedef struct { uint32_t magic, version, mode, crc; } UxConfig;
typedef struct { uint16_t control,matrix[9],h[6][32],rgb[3][65]; } UxTable;
_Static_assert(sizeof(UxTable)==794 && sizeof(UxConfig)==16,"Wave 1 SD layout");
static inline bool ux_valid_table(const UxTable *t) {
    for (unsigned i=0;i<9;i++) if (t->matrix[i]>8191) return false;
    for (unsigned i=0;i<6;i++) for (unsigned j=0;j<32;j++)
        if (t->h[i][j]>1023) return false;
    for (unsigned i=0;i<3;i++) for (unsigned j=0;j<65;j++)
        if (t->rgb[i][j]>4095 || (j && t->rgb[i][j]<t->rgb[i][j-1])) return false;
    return true;
}
static inline unsigned ux_next(unsigned mode,unsigned row) {
    if (row<3) return mode^(1u<<row);
#ifdef Z5_V060
    if (row==UX_ACT_BATT_HUD) return mode^UX_BATT_HUD;
    if (row==UX_ACT_FOCAL_HUD) return mode^UX_FOCAL_HUD;
    return mode;
#elif defined(Z5_V052)
    if (row==UX_ACT_BATT_HUD) return mode^UX_BATT_HUD;
    return (mode&~(unsigned)UX_GUIDE_MASK)|(((mode&UX_GUIDE_MASK)+UX_GUIDE)&UX_GUIDE_MASK);
#else
    return (mode+UX_GUIDE)&UX_ALL;
#endif
}
/* Only two lines per axis. Golden uses the two phi division points
 * (0.381966, 0.618034); no extra frame or framebuffer traffic. */
typedef struct {
    int16_t x,y;
    uint32_t length;
    uint16_t pitch,count;
} UxLines;
_Static_assert(sizeof(UxLines)==12,"C120 pitch record");
static inline bool ux_guides(UxLines out[2],const int16_t *v,unsigned t,unsigned preset) {
    int l=v[2],top=v[3],w=v[4]-l,h=v[5]-top;
    if (!preset || preset>3 || !t || t>8 || l<0 || top<0 ||
        v[4]>v[0] || v[5]>v[1] || w<64 || h<64) return false;
    unsigned width=(unsigned)w,height=(unsigned)h;
    unsigned x=(unsigned)l,y=(unsigned)top,iw=width-t,ih=height-t;
    unsigned fw=width,fh=height;
    if (preset==3) {
        unsigned dx=(width*382+500)/1000,dy=(height*382+500)/1000;
        iw-=2*dx; ih-=2*dy;
        out[0]=(UxLines){(int16_t)x,(int16_t)(y+dy),fw,(uint16_t)ih,2};
        out[1]=(UxLines){(int16_t)(x+dx),(int16_t)y,fh,(uint16_t)iw,2};
        return iw>=4 && ih>=4;
    }
    unsigned num=preset==1 ? 239:65, den=preset==1 ? 100:24;
    if (width*den>height*num) {
        iw=height*num/den-t;
        fw=iw+t;
        x+=(width-fw)/2;
    } else {
        ih=width*den/num-t;
        fh=ih+t;
        y+=(height-fh)/2;
    }
    if (iw<4 || ih<4 || iw>width || ih>height) return false;
    out[0]=(UxLines){(int16_t)x,(int16_t)y,fw,(uint16_t)ih,2};
    out[1]=(UxLines){(int16_t)x,(int16_t)y,fh,(uint16_t)iw,2};
    return true;
}
#ifdef Z5_DEV
void ux_preview_stats(unsigned values[5]);
#endif
unsigned ux_mode(void);
#ifdef Z5_V052
unsigned ux_options(void);
const char *ux_recipe_name(bool active);
#ifdef Z5_V060
unsigned ux_recipe_count(void);
#endif
void wave_notify(void);
#endif
unsigned ux_pending(void);
unsigned ux_error(void);
bool ux_request(unsigned);
void ux_gui_attach(void);
bool ux_install(void);
bool ux_gui_detach(bool root);
bool ux_pc_busy(uintptr_t page);
void ux_gui_refresh(void);
