// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* Use the production post-pack routine with local Y and job memory. */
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
       UXP_SOURCE,UXP_CONTROL,UXP_RETIRED,UXP_JOB };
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
static UxTable recipe;
static unsigned mode,cleans;
unsigned ux_mode(void) { return mode; }
unsigned ux_options(void) { return em.options; }
static bool ux_live(void) { return true; }
static UxTable *ux_recipe(unsigned i) { CHECK(i<em.count); return &recipe; }
static bool ux_ddr(uintptr_t a,unsigned len) { return a>4096 && a<=UINTPTR_MAX-len; }
static bool ux_readable(uintptr_t a,unsigned len) { return ux_ddr(a,len); }
static uintptr_t ux_field(uintptr_t a) { uintptr_t p; memcpy(&p,(void *)a,8); return p; }
static uintptr_t ux_prior_lane(unsigned e,unsigned i) { (void)e; (void)i; return 0; }
static void batt_hud_dcache_cvac(const void *p,size_t n) { CHECK(p && n==794); ++cleans; }
#include "../port-z5ii/v060/color_job.inc"
int main(void) {
    uintptr_t v[160]={0},y[180],ctx[360]={0},root[180]={0};
    UxTable native={.control=99};
    uintptr_t job=(uintptr_t)v,out=(uintptr_t)y;
    ux.valid=em.count=1;
    recipe.h[0][0]=5;
    recipe.rgb[0][10]=1478;
    for (unsigned still=0;still<2;still++) {
        memset(v,0,sizeof v);
        v[(still?0x410:0x418)/8]=1;
        v[(still?0x460:0x458)/8]=(uintptr_t)ctx;
        ctx[(still?0x710:0xa58)/8]=(uintptr_t)root;
        uintptr_t pc=(uintptr_t)root+(still?0x300:0x3d0);
        UX_H(pc+0x110)=0x3c2;
        UX_Q(pc+0x118)=0x43f728e0;
        unsigned slot=0;
        CHECK(!color_match(job,still,1,&slot));
        UX_H(pc+0x110)=0x802;
        CHECK(color_match(job,still,1,&slot)==UXP_TYPE);
        UX_Q(pc+0x120)=0xa0495412cull+8*0x248;
        CHECK(!color_match(job,still,2,&slot) && slot==9);
        v60.policy=0;
        mode=UX_LUT;
        memset(y,0,sizeof y);
        e1_publish(out,&native);
        y[0x318/8]=0;
        CHECK(!color_pack(job,out,still) && ux.dirty[still] && !y[0x318/8]);
        CHECK(UX_H(y[0x390/8])==5 && UX_H(y[0x3f8/8]+20)==1478);
        memset(y,0,sizeof y);
        mode=0;
        CHECK(color_pack(job,out,still)==UXP_RETIRED && !ux.dirty[still]);
        CHECK(!y[0x318/8] && y[0x390/8] && !UX_H(y[0x390/8]) && !UX_H(y[0x3f8/8]+20));
        mode=UX_LUT;
        recipe.control=99;
        e1_publish(out,&native);
        CHECK(!color_pack(job,out,still));
        memset(y,0,sizeof y);
        mode=0;
        CHECK(color_pack(job,out,still)==UXP_RETIRED && y[0x318/8] &&
              !memcmp((void *)y[0x318/8],&native,sizeof native));
        recipe.control=0;
    }
    CHECK(cleans==8 && grade_count[0]==2 && grade_count[1]==2);
    v060_e1_mipu_hook(job,out,2);
    CHECK(!af_preview_refs && ux.last_reject_mask==UXP_JOB);
    puts("PASS R3 LV/still global, Neutral, C9, sparse restore");
}
