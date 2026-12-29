// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "m3_layout.h"
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"line %d %s\n",__LINE__,#x); abort(); } } while (0)

enum { PAGE=4096, MiB=1<<20, GiB=1<<30 };
static const uint64_t lo=UINT64_C(0xa00000000);
static FxExecLayout plan(unsigned size,FxModuleStacks stacks) {
    FxExecLayout p;
    CHECK(fx_exec_layout_stacks(9507,2434,size,PAGE,0,stacks,&p)==FX_OK);
    return p;
}

static void check_layout(FxExecLayout original,FxImageBounds b,uint64_t range,unsigned expect) {
    FxExecLayout p=original;
    m3_compact(&p,&b,lo,lo+range);
    CHECK(p.tables==expect && p.bytes==original.bytes-2*PAGE*(original.tables-expect));
    CHECK(p.user_tables==p.private_tables+expect*PAGE && p.native_stack==p.user_tables+(expect+1)*PAGE);
    CHECK(p.api==p.native_stack+p.native_stack_bytes && p.exchange==p.api+PAGE);
    CHECK(p.extra==p.exchange+PAGE && p.user_stack==p.extra+PAGE);
    CHECK(p.expected==p.user_stack+p.user_stack_bytes+PAGE);
    CHECK(p.staging==p.expected+8*p.image_bytes/PAGE);
    CHECK(p.image>=p.staging+8*p.image_bytes/PAGE && p.bytes==p.image+p.image_bytes);
    CHECK(!p.package && !p.file && !(p.bytes&(PAGE-1)));
    FxExecLayout again=p;
    m3_compact(&again,&b,lo,lo+range);
    CHECK(!memcmp(&p,&again,sizeof p));
}

int main(void) {
    FxModuleStacks v2={65536,65536},v3={32768,8192};
    FxModuleStacks bad[]={{32767,8192},{0,0},{32768,4095},{32769,8192},{32768,4097},
        {8*MiB+PAGE,4096},{32768,8*MiB+PAGE},{UINT32_MAX,UINT32_MAX}};
    for (unsigned i=0;i<sizeof bad/sizeof *bad;i++) {
        FxExecLayout p;
        CHECK(!fx_module_stacks_valid(bad[i]));
        CHECK(fx_exec_layout_stacks(PAGE,2434,PAGE,PAGE,0,bad[i],&p)==FX_ARGUMENT);
    }
    CHECK(fx_module_stacks_valid((FxModuleStacks){32768,4096}));
    CHECK(fx_module_stacks_valid((FxModuleStacks){8*MiB,8*MiB}));
    FxImageBounds b={lo,lo+PAGE,lo+PAGE,lo+2*PAGE,lo+2*PAGE,lo+3*PAGE,lo+3*PAGE,lo+5*PAGE};
    FxExecLayout small=plan(PAGE,v3),big=plan(2*MiB,v3);
    CHECK(plan(PAGE,v2).bytes-small.bytes==88*1024);
    check_layout(small,b,GiB,5);
    check_layout(big,b,GiB,6);
    /* An ordinary-size image can also exceed 2 MiB with legal v3 stacks. */
    FxExecLayout wide=plan(MiB/4,(FxModuleStacks){2*MiB,8192});
    CHECK(wide.bytes>2*MiB && wide.bytes<8*MiB);
    check_layout(wide,b,GiB,6);
    check_layout(plan(6*MiB,v2),b,GiB,8);
    check_layout(plan(8*MiB,v2),b,GiB,9);
    check_layout(small,b,2ull*GiB,6);
    b.port_rx_begin=lo+2*MiB;
    b.port_rx_end=b.port_rw_begin=b.port_rx_begin+PAGE;
    b.port_rw_end=b.port_rx_begin+2*PAGE;
    check_layout(small,b,GiB,6);
    b.port_rx_begin-=PAGE;
    check_layout(small,b,GiB,6);
    b.port_rx_begin=lo+GiB-PAGE;
    b.port_rx_end=b.port_rw_begin=lo+GiB;
    b.port_rw_end=lo+GiB+PAGE;
    check_layout(big,b,2ull*GiB,9);
    /* Exhaust all aligned offsets across one L3 span. Put the session
     * beyond the images so that its first leaf is always distinct. */
    for (unsigned pages=1;pages<=2048;++pages) {
        unsigned max=0;
        for (unsigned start=0;start<512;++start) {
            unsigned leaves=1+(start+pages-1)/512;
            if (leaves>max) max=leaves;
        }
        CHECK(m3_tables(&b,lo,lo+2ull*GiB,pages*PAGE,21)==3+max);
    }
    /* The exact maximum of all 512 page-aligned starts changes at +2 pages. */
    CHECK(m3_tables(&b,lo,lo+2ull*GiB,2*MiB+PAGE,21)==5);
    CHECK(m3_tables(&b,lo,lo+2ull*GiB,2*MiB+2*PAGE,21)==6);
    FxExecLayout p=small;
    m3_compact(&p,&b,lo,lo+GiB);
    CHECK(!memcmp(&p,&small,sizeof p));
    b.port_rw_end=UINTPTR_MAX;
    m3_compact(&p,&b,lo,lo+2ull*GiB);
    CHECK(!memcmp(&p,&small,sizeof p));
    b.port_rw_end=lo;
    m3_compact(&p,&b,lo,lo+2ull*GiB);
    CHECK(!memcmp(&p,&small,sizeof p));
    b.port_rw_end=lo+GiB+PAGE;
    p.bytes=PAGE;
    m3_compact(&p,&b,lo,lo+2ull*GiB);
    CHECK(p.bytes==PAGE && p.tables==small.tables);
    puts("PASS v2/v3 bounds, 5/6 pages, >2 MiB, 1 GiB crossings, fallback, fixed point");
    return 0;
}
