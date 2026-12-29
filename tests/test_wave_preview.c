// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* Exercise the projected Port logic under sanitizers with a host page
 * protected read-only. P0 job construction and AT are covered in Unicorn. */
#define _GNU_SOURCE
#include <sys/mman.h>
#include <stdio.h>
#include <string.h>
#include "v050/ux.h"
#define REQUIRE(x) do { if (!(x)) { fprintf(stderr,"preview:%d %s\n",__LINE__,#x); return 1; } } while (0)

static struct {
    _Atomic unsigned dirty[2],overrides[2],restores[2],valid;
    _Atomic unsigned calls,neutral_ok,last_reject_mask,observed_ctrl;
    UxTable stock[2],custom,inherited[2];
} ux;
static uintptr_t y[2][0x410/8];
/* Redirect V, S, Y and the recording flag. S must still be in the
 * camera DDR window; mapped F and the ROM identity are read directly. */
#define STATE 0xa04000000ull
#define PARAMS 0x43f73000ull
static uint8_t video;
static uintptr_t addr(uintptr_t a) {
    if (a==0xa03435e28ull) return (uintptr_t)&video;
    if (a-STATE<0xa60) return 0x43f71000+(a-STATE);
    for (unsigned i=0;i<2;i++) {
        uintptr_t d=a-(0xa03cc1908ull+i*0xb68);
        if (d<sizeof y[i]) return (uintptr_t)y[i]+d;
        d=a-(i ? 0xa03cca998ull:0xa03ccae08ull);
        if (d<0x460) return 0x43f70000+d;
    }
    return a;
}
#define UX_Q(a) (*(uintptr_t *)addr(a))
#define UX_B(a) (*(uint8_t *)addr(a))
#define UX_U(a) (*(uint32_t *)addr(a))
#define UX_H(a) (*(uint16_t *)addr(a))
#define zsp_equal(a,b,n) (!memcmp(a,b,n))
#define z5_add atomic_fetch_add
static bool ux_read_page(uintptr_t addr) { (void)addr; return false; }
static unsigned mode=UX_LUT;
unsigned ux_mode(void) { return mode; }
static bool live=true;
static bool ux_live(void) { return live; }
static uint16_t shadow[2][0x418c/2];
static uintptr_t ux_lut_ram(unsigned e) { return (uintptr_t)shadow[e]; }
static uintptr_t ux_prior_lane(unsigned e,unsigned i) { (void)e; (void)i; return 0; }
#include "preview_host.inc"

static void job(uintptr_t v,unsigned flags) {
    UX_B(STATE+0x54)=!!(flags&1);
    UX_B(STATE+0x55)=!!(flags&2);
    UX_B(STATE+0x57)=!!(flags&4);
    UX_Q(v+0x400)=(flags&1) ? 0xa04101bd8ull:0;
    UX_Q(v+0x418)=(flags&2) ? 0xa041020e8ull:0;
    UX_Q(v+0x408)=(flags&4) ? 0xa04105d94ull:0;
}

int main(void) {
    void *base=mmap((void *)0x43f70000,0x6000,PROT_READ|PROT_WRITE,
        MAP_ANONYMOUS|MAP_PRIVATE|MAP_FIXED_NOREPLACE,-1,0);
    REQUIRE(base==(void *)0x43f70000);
    UxTable *native=(UxTable *)((char *)base+0x28fc);
    native->control=0x81;
    for (unsigned i=0;i<9;i++) native->matrix[i]=130+i;
    for (unsigned j=0;j<6;j++) ux.custom.h[j][0]=j+1;
    for (unsigned j=0;j<3;j++) ux.custom.rgb[j][64]=j+2;
    REQUIRE(mprotect((char *)base+0x2000,4096,PROT_READ)==0);
    UX_U(STATE+16)=5;
    UX_Q(STATE+0xa58)=PARAMS;
    UX_H(PARAMS+0x4e0)=0x3c2;
    UX_Q(PARAMS+0x4e8)=0x43f728e0;
    memcpy((void *)(PARAMS+0x3f0),native,80);
    REQUIRE(ux_readable((uintptr_t)native,794) && ux_readable(0xa3fffffecull,20));
    REQUIRE(!ux_readable(0,20) && !ux_readable(UINTPTR_MAX-3,20) && !ux_readable(0x43f728fd,20));
    REQUIRE(!ux_readable(0xa3fffffeeull,20) && !ux_readable(0x30000000,20));
    unsigned off[]={0x318,0x390,0x3a0,0x3b0,0x3c0,0x3d0,0x3e0,0x3f8,0x400,0x408};
    unsigned delta[]={0,20,84,148,212,276,340,404,534,664};
    ux.valid=1;
    for (unsigned i=0;i<2;i++) {
        uintptr_t x[32]={[20]=i,[21]=i ? 0xa03cca998ull:0xa03ccae08ull,
                         [22]=0xa03cc1908ull+i*0xb68,[31]=i ? 0x40e6353c:0x40e63508};
        uintptr_t v=x[21];
        UX_U(v+4)=5;
        UX_Q(v+0x458)=STATE;
        job(v,3);
        for (unsigned n=0;n<10;n++) y[i][off[n]/8]=(uintptr_t)native+delta[n];
        ux.custom.control=1;
        ux_preview(x,UX_LUT);
        REQUIRE(!ux.dirty[i] && ux.last_reject_mask==UXP_CONTROL);
        ux.custom.control=0;
        ux_preview(x,UX_LUT);
        REQUIRE(ux.dirty[i] && ux.last_reject_mask==UXP_CONTROL && ux.observed_ctrl==0x81);
        REQUIRE(!memcmp(&ux.inherited[i],native,20) &&
                !memcmp((char *)&ux.inherited[i]+20,(char *)&ux.custom+20,774));
        for (unsigned n=0;n<10;n++) {
            REQUIRE(y[i][off[n]/8]==(uintptr_t)&ux.inherited[i]+delta[n]);
            if (n) memcpy((void *)ux_lane(ux_lut_ram(i),n),(char *)&ux.custom+delta[n],n>6 ? 130:64);
            y[i][off[n]/8]=n ? 0:(uintptr_t)native;
        }
        for (unsigned f=0;f<60;f++) {
            ux_preview(x,UX_LUT);
            REQUIRE(ux.dirty[i] && ux.overrides[i]==1 && y[i][off[0]/8]==(uintptr_t)native);
            for (unsigned n=1;n<10;n++) REQUIRE(!y[i][off[n]/8]);
        }
        for (unsigned j=1;j<10;j++) {
            uint16_t *lane=(uint16_t *)ux_lane(ux_lut_ram(i),j);
            lane[13]^=1;
            ux_preview(x,UX_LUT);
            REQUIRE(ux.dirty[i] && ux.overrides[i]==1+j && y[i][off[0]/8]==(uintptr_t)native);
            for (unsigned n=1;n<10;n++) {
                REQUIRE(y[i][off[n]/8]==(uintptr_t)&ux.custom+delta[n]);
                y[i][off[n]/8]=0;
            }
            lane[13]^=1;
            ux_preview(x,UX_LUT);
            REQUIRE(ux.overrides[i]==1+j);
        }
        y[i][off[7]/8]=(uintptr_t)native+delta[7];
        ux_preview(x,UX_LUT);
        REQUIRE(ux.overrides[i]==11 && y[i][off[0]/8]==(uintptr_t)native);
        for (unsigned n=0;n<10;n++) {
            if (n) REQUIRE(y[i][off[n]/8]==(uintptr_t)&ux.custom+delta[n]);
            y[i][off[n]/8]=n==1 ? (uintptr_t)native+20:0;
        }
        live=!i;
        ux_preview(x,i ? UX_LUT:0);
        REQUIRE(!ux.dirty[i] && ux.restores[i]==1 && ux.overrides[i]==11);
        for (unsigned n=0;n<10;n++)
            REQUIRE(y[i][off[n]/8]==(n==1 ? (uintptr_t)native:(uintptr_t)&ux.stock[i])+delta[n]);
        REQUIRE(!memcmp(&ux.stock[i],native,794));
        REQUIRE(ux.last_reject_mask==(i ? UXP_RETIRED:0));
        live=true;
    }
    unsigned stats[5];
    ux_preview_stats(stats);
    REQUIRE(stats[0]==164 && stats[1]==163 && stats[2]==22 && stats[3]==UXP_RETIRED && stats[4]==129);
    for (unsigned i=0;i<2;i++) {
        uintptr_t v=i ? 0xa03cca998ull:0xa03ccae08ull;
        uintptr_t x[32]={[20]=i,[21]=v,[22]=0xa03cc1908ull+i*0xb68,
                         [31]=i ? 0x40e6353c:0x40e63508};
        memset(y[i],0,sizeof y[i]);
        mode=0;
        ux_preview(x,mode);
        ux_preview_stats(stats);
        REQUIRE(stats[3]==UXP_OFF && ux.last_reject_mask==0);
        ux.overrides[i]=ux.restores[i]=0;
        mode=UX_LUT;
        job(v,4);
        memset(&ux.stock[i],0xa5,sizeof(UxTable));
        UxTable before=ux.stock[i];
        ux_preview(x,mode);
        REQUIRE(!ux.dirty[i] && !ux.overrides[i] && !ux.restores[i] && !ux.last_reject_mask);
        REQUIRE(!memcmp(&ux.stock[i],&before,794));
        job(v,2);
        y[i][off[1]/8]=(uintptr_t)native+20;
        ux_preview(x,mode);
        REQUIRE(!ux.dirty[i] && !ux.last_reject_mask && !memcmp(&ux.stock[i],&before,794));
        REQUIRE(y[i][off[1]/8]==(uintptr_t)native+20);
        job(v,3);
        for (unsigned n=0;n<10;n++) y[i][off[n]/8]=(uintptr_t)native+delta[n];
        ux_preview(x,mode);
        REQUIRE(ux.dirty[i] && ux.overrides[i]==1 && ux.restores[i]==0);
        for (unsigned n=1;n<10;n++)
            memcpy((void *)ux_lane(ux_lut_ram(i),n),(void *)y[i][off[n]/8],n>6 ? 130:64);
        memset(y[i],0,sizeof y[i]);
        unsigned accepted=ux.neutral_ok;
        for (unsigned k=0;k<60;k++) {
            unsigned flags=1u<<(k%3);
            job(v,flags);
            uintptr_t m1=flags==1 ? (uintptr_t)native:0;
            y[i][off[0]/8]=m1;
            ux_preview(x,mode);
            REQUIRE(ux.dirty[i] && ux.overrides[i]==1 && ux.restores[i]==0);
            REQUIRE(ux.neutral_ok==accepted+k+1 && !ux.last_reject_mask);
            REQUIRE(y[i][off[0]/8]==m1 && !memcmp(&ux.stock[i],native,794));
            for (unsigned n=1;n<10;n++) REQUIRE(!y[i][off[n]/8]);
        }
        /* The same third-only job is an exit if its identity changes. */
        if (i) UX_H(PARAMS+0x4e0)=0x3c0;
        else mode=0;
        ux_preview(x,mode);
        REQUIRE(!ux.dirty[i] && ux.restores[i]==1 && ux.overrides[i]==1);
        for (unsigned n=1;n<10;n++) {
            unsigned bytes=n>6 ? 130:64;
            REQUIRE(y[i][off[n]/8]==(uintptr_t)&ux.stock[i]+delta[n]);
            memcpy((void *)ux_lane(ux_lut_ram(i),n),(void *)y[i][off[n]/8],bytes);
            REQUIRE(!memcmp((void *)ux_lane(ux_lut_ram(i),n),(char *)native+delta[n],bytes));
        }
        memset(y[i],0,sizeof y[i]);
        ux_preview(x,mode);
        ux_preview_stats(stats);
        REQUIRE(stats[3]==(i ? UXP_TYPE:UXP_OFF) && !ux.dirty[i] && ux.restores[i]==1);
        UX_H(PARAMS+0x4e0)=0x3c2;
        mode=UX_LUT;
        ux_preview(x,mode);
        REQUIRE(ux.last_reject_mask==(i ? UXP_TYPE:0) && !ux.dirty[i]);
        for (unsigned n=0;n<10;n++) REQUIRE(!y[i][off[n]/8]);
        /* Flag/pointer disagreements in both directions and bad sources. */
        for (unsigned j=0;j<2;j++) {
            unsigned mask=j ? UXP_T:UXP_M;
            unsigned offset=j ? 0x418:0x400;
            job(v,4);
            UX_Q(v+offset)=0xa04100000ull;
            REQUIRE(ux_neutral(v)==mask);
            job(v,1u<<j);
            UX_Q(v+offset)=0;
            REQUIRE(ux_neutral(v)==mask);
            UX_Q(v+offset)=0x30000000;
            REQUIRE(ux_neutral(v)==mask);
        }
    }
    puts("Wave M/T/third interleaved x60 x2, cold deferred, uploads 1, restores 0 then 1, 0/774 residual");
    REQUIRE(munmap(base,0x6000)==0);
    puts("Wave protected ROM 20+774, mismatch, OFF/revoke, Dev counters x2");
    return 0;
}
