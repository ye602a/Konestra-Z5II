// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include "v050/wave_menu.h"
#include "v050/pool0_arbiter.h"
#define CHECK(v) do { if (!(v)) { fprintf(stderr,"line %d %s\n",__LINE__,#v); abort(); } } while (0)

typedef enum { FX_OK,FX_BUSY,FX_INTERRUPTED,FX_IO,FX_STATE } FxResult;
static unsigned attempts,delays,fail_at,abort_at,error_at;
static bool z5_aborted(void) { return abort_at && attempts==abort_at; }
static FxResult z5_menu_publish(void) {
    ++attempts;
    return attempts==fail_at ? FX_STATE:attempts==error_at ? FX_OK:FX_BUSY;
}
static int32_t delay(uint32_t t) { CHECK(t==20); ++delays; return fail_at==1000; }
#define Z5_TASK_DELAY delay
#include "v050/menu_retry.h"
static void boot(void) {
    for (unsigned n=0;n<7;n++) {
        attempts=delays=0;
        abort_at=n==1 ? 4:0;
        fail_at=n==2 ? 10:n==3 ? 1000:0;
        error_at=n==4 ? 101:n==5 ? 1:n==6 ? 4:0;
        FxResult result=v050_publish_menu();
        CHECK(result==(n==1 ? FX_INTERRUPTED:n==2 ? FX_STATE:n==3 ? FX_IO:n>=4 ? FX_OK:FX_BUSY));
        CHECK(attempts==(n==1 ? 4:n==2 ? 10:n==3 ? 1:n==5 ? 1:n==6 ? 4:101));
        CHECK(delays==attempts-(n!=3));
    }
}
struct mock {
    Pool0 p;
    unsigned epoch,left,low,parks,resumes,allocs,frees;
    bool z7,reader,pinned,fragmented,changed,drop;
};
static bool park(void *ctx) {
    struct mock *m=ctx;
    CHECK(m->z7 && !m->pinned && !pool0_idle_use(&m->p,P0_SCAN));
    m->parks++;
    if (m->reader) return false;
    m->z7=false;
    m->left+=687896;
    return true;
}
static bool resume(void *ctx) {
    struct mock *m=ctx;
    CHECK(!m->z7 && !m->pinned);
    m->resumes++;
    m->z7=true;
    m->left-=687896;
    return true;
}
static bool valid(void *ctx,unsigned e) { return ((struct mock *)ctx)->epoch==e; }
static unsigned left(void *ctx) { return ((struct mock *)ctx)->left; }
static void *alloc(void *ctx,unsigned n) {
    struct mock *m=ctx;
    CHECK(n==1588736 && !m->z7 && !m->pinned && m->left>=n+P0_FLOOR+128);
    m->allocs++;
    if (m->fragmented) return NULL;
    m->left-=n+64;
    if (m->changed) m->epoch++;
    if (m->drop) m->left-=600000;
    m->low=m->left;
    m->pinned=true;
    return malloc(n);
}
static void release(void *ctx,void *ptr) {
    struct mock *m=ctx;
    CHECK(m->pinned && !m->z7 && !pool0_idle_use(&m->p,P0_SCOPE));
    m->pinned=false;
    m->left+=P0_MODEL+64;
    m->frees++;
    free(ptr);
}
static void *contender(void *ctx) {
    struct mock *m=ctx;
    for (unsigned i=0;i<20000;i++) CHECK(!pool0_idle_use(&m->p,i%2 ? P0_SCOPE:P0_SCAN));
    return NULL;
}
static void arbitration(void) {
    for (unsigned i=0;i<10;i++) {
        struct mock m={.epoch=5,.left=9899712,.reader=i==1,.fragmented=i==2,.changed=i==3,.drop=i==4};
        Pool0Ops ops={&m,park,resume,valid,left,alloc,release};
        if (i==5) m.left=P0_FLOOR+P0_MODEL+127;
        if (i==6) {
            CHECK(pool0_idle_use(&m.p,P0_SCAN) && !pool0_begin(&m.p,&ops,5));
            CHECK(!pool0_idle_release(&m.p,P0_SCOPE) && m.p.owner==P0_SCAN);
            CHECK(pool0_idle_release(&m.p,P0_SCAN) && !pool0_idle_release(&m.p,P0_SCAN));
            continue;
        }
        if (i!=7) {
            CHECK(pool0_idle_use(&m.p,P0_SCOPE));
            m.z7=true; m.left-=687896;
            CHECK(m.left-P0_MODEL<P0_FLOOR);
        }
        void *block=pool0_begin(&m.p,&ops,5);
        if (!i || i>=7) {
            CHECK(block && !m.z7 && m.low>=P0_FLOOR && !pool0_begin(&m.p,&ops,5));
            CHECK(!pool0_end(&m.p,&ops,&m) && m.pinned);
            CHECK(!pool0_idle_release(&m.p,P0_SCAN) && !pool0_idle_release(&m.p,P0_SWAP));
            CHECK(m.p.owner==P0_SWAP);
            pthread_t t;
            CHECK(!pthread_create(&t,NULL,contender,&m) && !pthread_join(t,NULL));
            if (i==8) ++m.epoch;
            if (i==9) m.left=P0_FLOOR+P0_SCOPE_BYTES-P0_MODEL;
            CHECK(pool0_end(&m.p,&ops,block) && !pool0_end(&m.p,&ops,NULL));
        } else CHECK(!block);
        CHECK(!m.pinned && m.z7==(i!=3 && i!=7 && i!=8 && i!=9));
        CHECK(m.resumes==(i==0 || i==2 || i==4 || i==5));
        CHECK(m.allocs==(i!=1 && i!=5) && m.frees==(i!=1 && i!=2 && i!=5));
    }
}
#include "z5_slim_menu_text.h"
enum { TITLE_MAX=48 };
#include "v050/sc_name.h"

static void subject_names(void) {
    /* Validate the linked lookup for every printable Latin input, even
     * when an unavailable glyph is between two available characters. */
    const char missing[]="$&'<=@QY\\^_`jq{|}~";
    CHECK(strlen(missing)==18 && !wave_sc_name(""));
    for (unsigned c=32;c<127;c++) {
        char name[]="卫 国";
        name[3]=(char)c;
        CHECK(wave_sc_name(name)==(strchr(missing,(int)c)==NULL));
    }
    CHECK(wave_sc_name("卫国") && wave_sc_name("黄") && wave_sc_name("PC 2"));
    CHECK(!wave_sc_name("黄金") && !wave_sc_name("鑰") && !wave_sc_name("QWERTY"));
    CHECK(!wave_sc_name("旧") && !wave_sc_name("厂") && !wave_sc_name("刷") && !wave_sc_name("撤"));
    puts("F2 subject names: 77 ASCII accepted, 18 rejected, CJK fallback OK");
}
static void offscreen(void) {
    z5_dynamic_text row;
    uint16_t storage[Z5_TEXT_BANKS*24];
    z5_slim_text_slot slot={.dynamic=&row};
    z5_slim_text_table table={&slot,1,true};
    CHECK(z5_slim_text_init(&row,storage,24) && z5_slim_text_update(&row,"默认"));
    const uint16_t *held,*latest;
    uint32_t bytes;
    CHECK(z5_slim_text_resolve(&table,8,3015,&held,&bytes,NULL,NULL)==Z5_TEXT_BORROWED);
    for (unsigned n=0;n<128;n++) {
        CHECK(z5_slim_text_update(&row,n%2 ? "保存失败":"构图参考线 开"));
        CHECK(held[0]==0x9ed8 && held[1]==0x8ba4);
    }
    CHECK(z5_slim_text_resolve(&table,8,3015,&latest,&bytes,NULL,NULL)==Z5_TEXT_BORROWED);
    CHECK(bytes==8 && latest!=held && latest[0]==0x4fdd);
    z5_slim_text_release(&row,held);
    z5_slim_text_release(&row,latest);
    for (unsigned n=0;n<Z5_TEXT_BANKS;n++) CHECK(!row.readers[n]);
}
static void categories(void) {
#ifdef Z5_DEV
    CHECK(W_HOME_COUNT==7 && !strcmp(wave_home(true,6,0),"开发与测试") && wave_rows(6)==9);
#else
    CHECK(W_HOME_COUNT==6 && !*wave_home(false,6,0) && !wave_rows(6));
#endif
    unsigned counts[]={11,4,4,2,0,6,9};
    for (unsigned i=0;i<W_HOME_COUNT;i++) {
        CHECK(wave_rows(i)==counts[i]);
        for (unsigned zh=0;zh<2;zh++) {
            CHECK(*wave_home(zh,i,0) && *wave_home(zh,i,1));
            for (unsigned j=0;j<wave_rows(i);j++) {
                unsigned action=wave_action(i,j);
                CHECK(action==(i==W_SHOOT && j<3 ? 3-j:i==W_SYSTEM && !j ? 0:W_BACK));
                if ((i==W_ABOUT || i==W_COLOR) && j+1<wave_rows(i))
                    CHECK(*wave_readonly(zh,i,j));
            }
        }
    }
    CHECK(!strcmp(wave_toggle(true,3,3*UX_GUIDE),"0.618 比例"));
    CHECK(!strcmp(wave_toggle(false,3,3*UX_GUIDE),"Golden ratio"));
    CHECK(!strcmp(wave_toggle(true,0,0),"PC 英文输入 关"));
    CHECK(!strcmp(wave_toggle(true,0,1),"PC 英文输入 开"));
    CHECK(!strcmp(wave_toggle(false,0,0),"QWERTY Input OFF"));
    CHECK(!strcmp(wave_toggle(false,0,1),"QWERTY Input ON"));
    CHECK(!strcmp(wave_home(true,4,1),"安全模式 开"));
    CHECK(!strcmp(wave_home(false,4,0),"Safe Mode OFF"));
    CHECK(!strcmp(wave_home(true,0,0),"主体识别"));
    CHECK(!strcmp(wave_readonly(false,W_ABOUT,4),"github.com/ye602a/Konestra-Z5II"));
    CHECK(!strcmp(wave_notice(true,0,1,1,0),"电量低 未保存"));
    CHECK(!strcmp(wave_notice(false,1,0,0,0),"Saving..."));
    CHECK(!strcmp(wave_notice(true,0,0,0,2),"未找到预览表"));
    CHECK(!wave_notice(true,0,0,0,0));
    for (unsigned zh=0;zh<2;zh++) for (unsigned action=0;action<4;action++) {
        unsigned mode=0;
        for (unsigned i=0;i<(action==3 ? 4u:2u);i++) {
            unsigned next=ux_next(mode,action);
            CHECK(strcmp(wave_toggle(zh,action,mode),wave_toggle(zh,action,next)));
            mode=next;
        }
        CHECK(!mode);
    }
    puts("Wave home and child bindings OK");
}
int main(void) {
    categories();
    subject_names();
    offscreen();
    boot();
    arbitration();
    UxTable lut={0};
    CHECK(ux_valid_table(&lut));
    lut.h[5][31]=1024;
    CHECK(!ux_valid_table(&lut));
    lut.h[5][31]=0;
    lut.matrix[8]=8192;
    CHECK(!ux_valid_table(&lut));
    lut.matrix[8]=0;
    lut.rgb[1][4]=2;
    CHECK(!ux_valid_table(&lut));
    UxLines out[2];
    int16_t rect[6]={1280,854,0,0,1280,854};
    CHECK(!ux_guides(out,rect,2,0));
    CHECK(ux_guides(out,rect,2,1) && out[0].pitch==533 && out[0].y==159 && out[1].length==535);
    CHECK(ux_guides(out,rect,2,2) && out[0].pitch==470 && out[0].y==191 && out[1].length==472);
    int16_t wide[6]={2200,600,0,0,2200,600};
    CHECK(ux_guides(out,wide,2,1) && out[0].length==1434 && out[0].x==383 && out[1].pitch==1432);
    CHECK(ux_guides(out,rect,2,3) && out[0].y==326 && out[1].x==489);
    rect[2]=-1;
    CHECK(!ux_guides(out,rect,2,1));
    unsigned mode=0;
    for (unsigned i=0;i<4;i++) mode=ux_next(mode,i);
    CHECK(mode==15);
    for (unsigned i=0;i<3;i++) mode=ux_next(mode,3);
    CHECK(mode==7);
    puts("Wave1: bounded menu busy, pool exclusion, LUT limits and native guides passed");
    return 0;
}
