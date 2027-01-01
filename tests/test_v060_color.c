// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* Use the production post-pack routine with local Y and job memory. */
#ifndef Z5_V060
#define Z5_V060 1
#endif
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "../port-z5ii/v050/emulora_2a.h"
#include "../port-z5ii/v060/emulora_e1_pc.h"
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"failed at %d\n",__LINE__); exit(1); } } while (0)
#define UX_Q(addr) (*(uintptr_t *)(addr))
#define UX_H(addr) (*(uint16_t *)(addr))
#define PTR(x) (&callback)
enum { UXP_STATE=1,UXP_F,UXP_CURVE,UXP_TYPE,UXP_DESC,UXP_OFF,UXP_INVALID,
       UXP_SOURCE,UXP_CONTROL,UXP_RETIRED,UXP_JOB,UXP_ZERO,UXP_BUSY };
static struct { unsigned policy; _Atomic unsigned packed[2]; bool matrix_owned[2]; } v60;
static struct { unsigned stop; } slim;
static struct {
    unsigned valid,dirty[2],last_reject_mask,observed_ctrl;
    _Atomic unsigned calls,overrides[2],restores[2];
    UxTable stock[2],inherited[2];
} ux;
static _Atomic uintptr_t callback;
static _Atomic unsigned grade_count[2],af_preview_refs,em_writer;
static Emulora em;
static UxTable recipe,channel;
static unsigned mode,cleans;
unsigned ux_mode(void) { return mode; }
unsigned ux_options(void) { return em.options; }
static bool ux_live(void) { return true; }
static UxTable *ux_recipe(unsigned i) { CHECK(i<em.count); return i ? &channel:&recipe; }
static bool ux_ddr(uintptr_t a,unsigned len) { return a>4096 && a<=UINTPTR_MAX-len; }
static bool ux_readable(uintptr_t a,unsigned len) { return ux_ddr(a,len); }
static uintptr_t ux_field(uintptr_t a) { uintptr_t p; memcpy(&p,(void *)a,8); return p; }
static void batt_hud_dcache_cvac(const void *p,size_t n) {
    CHECK(p && (n==794 || n==384));
    if (n==794) ++cleans;
}
#include "../port-z5ii/v060/film_shortcut.h"
static _Atomic unsigned film_draft,film_ready;
static UxTable film_table;
#include "../port-z5ii/v060/color_job.inc"
static void identity(UxTable *t) {
    memset(t,0,sizeof *t);
    for (int j=0;j<32;j++) t->h[0][j]=t->h[3][j]=256;
    for (int c=0;c<3;c++) for (int j=0;j<=64;j++) t->rgb[c][j]=j==64 ? 4095:j*64;
}
static void check_tables(uintptr_t *y,const UxTable *table) {
    unsigned pos=20;
    for (unsigned r=0;r<6;r++,pos+=64) {
        uintptr_t q0=y[e1_offsets[1u+r]/8], q1=y[e1_offsets[7u+r]/8];
        CHECK(q0 && !memcmp((void *)q0,(const uint8_t *)table+pos,64));
        CHECK(q1 && !memcmp((void *)q1,(const uint8_t *)table+pos,64));
    }
    for (unsigned c=0;c<3;c++,pos+=130) {
        uintptr_t q=y[e1_offsets[13u+c]/8];
        CHECK(q && !memcmp((void *)q,(const uint8_t *)table+pos,130));
    }
}
int main(void) {
    uintptr_t v[160]={0},y[180]={0},ctx[360]={0},root[180]={0};
    uintptr_t job=(uintptr_t)v,out=(uintptr_t)y;
    UxTable unity,native,tmp;
    identity(&unity);
    recipe=unity;
    recipe.rgb[0][10]+=30;
    recipe.h[0][0]=281;
    channel=unity;
    channel.rgb[1][10]+=40;
    ux.valid=1;
    em.count=2;
    em.channel[8]=2;
    for (unsigned path=0;path<3;path++) {
        bool still=path!=0,be=path==2;
        unsigned e=path==0 ? 1:0;
        memset(v,0,sizeof v);
        v[(still?0x410:0x418)/8]=1;
        v[(be?0x460:0x458)/8]=(uintptr_t)ctx;
        ctx[(be?0x710:0xa58)/8]=(uintptr_t)root;
        uintptr_t pc=(uintptr_t)root+(be?0x300:0x3d0);
        UX_H(pc+0x110)=0x3c2;
        UX_Q(pc+0x118)=0x43f728e0;
        UX_Q(pc+0x120)=0;
        unsigned slot=0;
        CHECK(!color_match(job,still,0,&slot));
        CHECK(!color_match(job,still,1,&slot));
        CHECK(color_match(job,still,2,&slot)==UXP_CURVE);
        UX_Q(pc+0x118)=0;
        CHECK(color_match(job,still,1,&slot)==UXP_DESC);
        UX_Q(pc+0x118)=0x43f728e0;
        for (unsigned k=0;k<9;k++) {
            UX_Q(pc+0x120)=0xa0495412cull+k*0x248;
            CHECK(!color_match(job,still,2,&slot) && slot==k+1);
            CHECK(color_match(job,still,1,&slot)==UXP_CURVE);
        }
        UX_Q(pc+0x120)=0;
        mode=UX_LUT;
        v60.policy=1;
        memset(y,0,sizeof y);
        if (path==2) e1_publish(out,&unity);
        CHECK(!color_pack(job,out,e) && ux.dirty[e]);
        check_tables(y,&recipe);
        /* Preview an uncommitted stock. The two still paths retain the
         * saved choice, and cancelling a draft restores the next LV job. */
        film_table=channel;
        film_ready=2;
        film_draft=film_snapshot(1,UX_LUT,0);
        memset(y,0,sizeof y);
        CHECK(!color_pack(job,out,e));
        check_tables(y,still ? &recipe:&channel);
        film_draft=0;
        memset(y,0,sizeof y);
        CHECK(!color_pack(job,out,e));
        check_tables(y,&recipe);
        unsigned cleaned=cleans;
        for (unsigned i=0;i<10;i++) {
            memset(y,0,sizeof y);
            CHECK(!color_pack(job,out,e));
            check_tables(y,&recipe);
            CHECK(!y[0x318/8] && cleaned==cleans);
        }
        UX_H(pc+0x110)=0x802;
        memset(y,0,sizeof y);
        CHECK(color_pack(job,out,e)==UXP_TYPE && !ux.dirty[e]);
        check_tables(y,&unity);
        memset(y,0,sizeof y);
        CHECK(color_pack(job,out,e)==UXP_TYPE && !y[0x390/8]);

        UX_Q(pc+0x120)=0xa0495412cull+8*0x248;
        v60.policy=2;
        CHECK(!color_pack(job,out,e));
        check_tables(y,&channel);
        em.options=em_pack((EmuOptions){.step=5});
        memset(y,0,sizeof y);
        CHECK(color_pack(job,out,e)==UXP_ZERO && !ux.dirty[e]);
        check_tables(y,&unity);
        em.options=0;

        /* Off submissions feed the snapshot one lane at a time. */
        v60.policy=0;
        mode=0;
        native=unity;
        native.control=99;
        native.rgb[0][10]=672;
        native.h[4][2]=1023;
        for (unsigned i=0;i<16;i++) {
            unsigned pos=i==0?0u:i<=6u?20u+(i-1u)*64u:i<=12u?20u+(i-7u)*64u:404u+(i-13u)*130u;
            memset(y,0,sizeof y);
            y[e1_offsets[i]/8]=(uintptr_t)&native+pos;
            CHECK(color_pack(job,out,e)==UXP_OFF);
        }
        CHECK(ux.observed_ctrl==99);
        memset(y,0,sizeof y);
        mode=UX_LUT;
        CHECK(!color_pack(job,out,e));
        Em15SynthOpts e15o={100u,0u,0,0u,0u,1u};
        em15_synth((Em15Table *)&tmp,(const Em15Table *)&native,(const Em15Table *)&recipe,&e15o);
        CHECK(!y[0x318/8]);
        check_tables(y,&tmp);
        mode=0;
        memset(y,0,sizeof y);
        native.rgb[2][8]=522;
        y[0x408/8]=(uintptr_t)native.rgb[2];
        CHECK(color_pack(job,out,e)==UXP_OFF && !ux.dirty[e]);
        CHECK(y[0x408/8]==(uintptr_t)native.rgb[2]);
        check_tables(y,&native);
        memset(y,0,sizeof y);
        mode=UX_LUT;
        recipe.control=99;
        CHECK(color_pack(job,out,e)==UXP_CONTROL);
        e1_publish(out,&native);
        UxTable other=native;
        for (unsigned lane=0;lane<6;lane++) {
            other.h[lane][7]^=1;
            y[e1_offsets[1+lane]/8]=(uintptr_t)other.h[lane];
        }
        CHECK(!color_pack(job,out,e));
        memset(y,0,sizeof y);
        mode=0;
        CHECK(color_pack(job,out,e)==UXP_OFF && y[0x318/8] &&
              !memcmp((void *)y[0x318/8],&native,sizeof native));
        for (unsigned lane=0;lane<6;lane++) {
            CHECK(!memcmp((void *)y[e1_offsets[1+lane]/8],other.h[lane],64));
            CHECK(!memcmp((void *)y[e1_offsets[7+lane]/8],native.h[lane],64));
        }
        recipe.control=0;
    }
    CHECK(grade_count[0]==16 && grade_count[1]==32);
    v060_e1_mipu_hook(job,out,2);
    CHECK(!af_preview_refs && ux.last_reject_mask==UXP_JOB);
    puts("PASS LV/FE/BE, 3 policies, C1..9, cold MMIO, sparse hold, lane refresh, OFF/0%/PC restore");
}
