// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include <stdio.h>
#include <string.h>
#include "fenestra_port_card_shim.h"
#include "fenestra_card_payload.h"
#include "fenestra_sha256.h"
#include "m2_base.h"
#include "fenestra_core_runtime.h"
#include "menu.h"
#include "fenestra_native_menu.h"
#include "fenestra_native_font.h"
#include "z5_slim_menu_text.h"
#define CHECK(c) do { if (!(c)) { fprintf(stderr,"line %d: %s\n",__LINE__,#c); return 1; } } while (0)

#ifdef Z5_M2_FULL
char z5_drive='A';
#endif
static const uint8_t portable[32]=FX_MODULE_PORTABLE_IDENTITY_INIT, identity[32]={0};
static FxModule catalog[8];
Z5Package z5_packages[8];
unsigned z5_count;
#ifdef Z5_M3_SD
static const uint16_t focus[]={0x517d,0x88c5,0x5bf9,0x7126,0x8bbe,0x7f6e,0};
#include "z5_power_status.h"
#include "m3_display.h"
Z5PowerCache z5_power_cache;
static unsigned source_mode,ac,p4,p5;
static void power_info(void *ctx,Z5RawPowerInfo140 *raw) {
    (void)ctx;
    raw->valid=1;
    raw->usb_charge_state=source_mode;
    raw->ac_power=ac;
    raw->slot[0].charge_pct=77;
}
static void power_status(void *ctx,uint32_t *v) { (void)ctx; *v=Z5_BATT_OK; }
static bool power_temp(void *ctx,int32_t *v) { (void)ctx; *v=-3; return true; }
static uint32_t power_prop(void *ctx,uint32_t id) { (void)ctx; return id==0x4f00 ? p4 : p5; }
void z5_full_power(uint32_t a,uint32_t b,uint32_t c,uint32_t d,uint32_t e,uint32_t f) {
    (void)a; (void)b; (void)c; (void)d; (void)e; (void)f;
}
#endif
#include "base_functions.h"
#ifdef Z5_DYNAMIC
static _Atomic uint32_t active;
bool z5_slot_online(unsigned i) { return (atomic_load(&active)&(1u<<i))!=0; }
#endif

static FxResult put(FxPlatformOwner *o,unsigned kind,unsigned id) {
    FxUiControl c={.abi=1,.bytes=sizeof c,.id=id,.parent=id==1 ? 0 : 1,.kind=kind,
                   .flags=FX_UI_VISIBLE|FX_UI_ENABLED,.label="Control"};
#ifdef Z5_M3_SD
    if (kind==FX_UI_DIALOG) memcpy(c.text,"Proceed?",9);
    if (id==9) memcpy(c.text,"Ready",6);
#endif
    FxServiceRequest q={.operation=FX_S_UI,.arg={FX_UI_PUT},.bytes=sizeof c};
    FxServiceReply a={0};
    memcpy(q.data,&c,sizeof c);
    return fx_platform_dispatch(o,&q,&a);
}
static void word(uint8_t *p,uint32_t v) { memcpy(p,&v,4); }
static int packages(void) {
    uint8_t pkg[156]="FENESTRA";
    word(pkg+8,2); word(pkg+12,128); word(pkg+16,1); word(pkg+20,1);
    memcpy(pkg+24,portable,32);
    word(pkg+88,sizeof pkg); word(pkg+92,4); word(pkg+100,1);
    word(pkg+108,FX_SDK_MENU); word(pkg+116,1);
    word(pkg+132,152); word(pkg+136,4); word(pkg+140,4);
    word(pkg+144,FX_READ|FX_EXECUTE); word(pkg+148,4);
    fx_sha256(pkg+128,28,pkg+56);
    uint8_t data[0x220]={0};
#ifdef Z5_M3_SD
    uint16_t u[10]={0};
    CHECK(z5_ascii_utf16(u,10,"ASCII")==10 && u[4]=='I' && !u[5]);
    CHECK(z5_ascii_utf16(u,10,"兽装对焦设置")==12 && !memcmp(u,focus,sizeof focus));
    CHECK(z5_ascii_utf16(u,10,"あア。")==6 && u[0]==0x3042 && u[1]==0x30a2 && u[2]==0x3002);
    CHECK(z5_ascii_utf16(u,10,"A焦é!")==8 && u[1]==0x7126 && u[2]==233 && u[3]=='!');
    u[3]=0xdead;
    CHECK(z5_ascii_utf16(u,3,"兽装对")==4 && u[1]==focus[1] && !u[2] && u[3]==0xdead);
    CHECK(!z5_ascii_utf16(u,1,"焦") && !u[0]);
    CHECK(!z5_ascii_utf16(NULL,0,"x"));
    const char *invalid[]={"\x80","\xc0\x80","\xc1\xbf","\xe0\x80\xbf","\xed\xa0\x80","\xed\xbf\xbf",
                           "\xf0\x9f\x98\x80","\xf4\x90\x80\x80","\xe4","\xe4\xbd","\xff"};
    for (unsigned i=0;i<sizeof invalid/sizeof *invalid;++i)
        CHECK(z5_ascii_utf16(u,10,invalid[i])==2 && u[0]=='?' && !u[1]);
    CHECK(z5_ascii_utf16(u,10,"\xe4X\xa0")==6 && u[0]=='?' && u[1]=='X' && u[2]=='?');
    CHECK(z5_ascii_utf16(u,10,"\xc2\x80\xe0\xa0\x80\xef\xbf\xbf")==6 &&
          u[0]==128 && u[1]==2048 && u[2]==65535);
    Z5Package boundary={0};
    memcpy(data,"BIG.WLM",8);
    word(data+0x218,127);
    CHECK(candidate(&boundary,data,0)==-1);
    word(data+0x218,128);
    CHECK(candidate(&boundary,data,0)==1);
    word(data+0x218,368*1024);
    CHECK(candidate(&boundary,data,1)==1);
    word(data+0x218,1024*1024);
    CHECK(candidate(&boundary,data,1)==1);
    word(data+0x218,1024*1024+1);
    CHECK(candidate(&boundary,data,1)==-1);
    word(data+0x21c,1);
    word(data+0x218,128);
    CHECK(candidate(&boundary,data,1)==-1);
    word(data+0x21c,0);
    static uint8_t padded[368*1024];
    memcpy(padded,pkg,sizeof pkg);
    word(padded+88,sizeof padded);
    fx_sha256(padded+128,sizeof padded-128,padded+56);
    word(data+0x218,sizeof padded);
    CHECK(candidate(&boundary,data,1)==1 && inspect(&boundary,padded,sizeof padded)==FX_OK);
    CHECK(!z5_count);
    const char *aliases[]={"~1.wlm", "a~.wlm", "a~0.wlm", "a~01.wlm", "a~b.wlm",
                           "a~1~2.wlm", "abcd~12b.wlm", "abcdefg~1.wlm", "../a~1.wlm"};
    for (unsigned i=0;i<sizeof aliases/sizeof *aliases;++i) {
        strcpy((char *)data,aliases[i]);
        CHECK(!candidate(&boundary,data,0) && !candidate(&boundary,data,1));
    }
    strcpy((char *)data,"DEBUGB~1.WLM");
    CHECK(candidate(&boundary,data,1)==1 && !strcmp(boundary.id,"debugb~1"));
    strcpy((char *)data,"hello~12.wlm");
    CHECK(candidate(&boundary,data,0)==1 && !strcmp(boundary.id,"hello~12"));
    word(padded+8,3);
    word(padded+120,32768);
    word(padded+124,8192);
    CHECK(inspect(&boundary,padded,sizeof padded)==FX_OK);
    CHECK(catalog[0].stacks.native_bytes==32768 && catalog[0].stacks.user_bytes==8192);
    const uint32_t bad_stacks[][2]={{0,0},{32767,4096},{32768,0},{32768,4097},
                                    {32769,8192},{UINT32_MAX,8192},{32768,8388608+4096}};
    for (unsigned i=0;i<sizeof bad_stacks/sizeof *bad_stacks;i++) {
        word(padded+120,bad_stacks[i][0]);
        word(padded+124,bad_stacks[i][1]);
        CHECK(inspect(&boundary,padded,sizeof padded)!=FX_OK);
    }
    word(padded+120,32768);
    word(padded+124,4096);
    word(padded+8,4);
    CHECK(inspect(&boundary,padded,sizeof padded)!=FX_OK);
    word(padded+8,0x103);
    CHECK(inspect(&boundary,padded,sizeof padded)!=FX_OK);
#endif
    word(data+0x218,sizeof pkg);
    for (;z5_count<Z5_MODULES;++z5_count) {
        Z5Package *p=&z5_packages[z5_count];
        snprintf((char *)data,14,"UI%u.WLM",z5_count);
        CHECK(candidate(p,data,z5_count%2));
        CHECK((strstr(p->actual,"PLUGINS")!=NULL)==(z5_count%2));
        CHECK(inspect(p,pkg,sizeof pkg)==FX_OK);
        CHECK(p->allowed==FX_SDK_MENU && p->crc==fx_card_payload_crc32(pkg,sizeof pkg));
        pkg[152]^=1;
        CHECK(inspect(p,pkg,sizeof pkg)==FX_INTEGRITY);
        pkg[152]^=1;
        word(pkg+116,2);
        CHECK(inspect(p,pkg,sizeof pkg)!=FX_OK);
        word(pkg+116,1);
        word(pkg+108,FX_SDK_NATIVE);
        CHECK(inspect(p,pkg,sizeof pkg)==FX_CAPABILITY);
#ifdef Z5_M3_SD
        word(pkg+108,0x370000);
        CHECK(inspect(p,pkg,sizeof pkg)==FX_OK && !p->pinned_fk && p->allowed==0x370000);
        Z5Package fake={.id="fk754",.package_size=sizeof pkg};
        CHECK(inspect(&fake,pkg,sizeof pkg)==FX_CAPABILITY);
        pkg[24]^=1;
        CHECK(inspect(p,pkg,sizeof pkg)==FX_INTEGRITY);
        pkg[24]^=1;
        uint8_t ext[172]={0};
        memcpy(ext,pkg,128);
        memcpy(ext+144,pkg+128,28);
        word(ext+12,144); word(ext+88,sizeof ext); word(ext+148,168);
        word(ext+108,FX_SDK_MENU); word(ext+128,FX_SDK_MEMORY|FX_SDK_SIMD);
        fx_sha256(ext+128,44,ext+56);
        Z5Package optional={.id="optional",.package_size=sizeof ext};
        CHECK(inspect(&optional,ext,sizeof ext)==FX_OK && optional.allowed==(FX_SDK_MENU|FX_SDK_MEMORY));
        word(ext+128,FX_SDK_NATIVE);
        fx_sha256(ext+128,44,ext+56);
        CHECK(inspect(&optional,ext,sizeof ext)==FX_CAPABILITY);
        word(ext+128,0); word(ext+136,FX_MODULE_HEADER_FLAG_INIT_ARRAY);
        fx_sha256(ext+128,44,ext+56);
        CHECK(inspect(&optional,ext,sizeof ext)!=FX_OK);
        word(ext+136,0); word(ext+160,FX_READ|FX_SEG_NOR_DECL);
        fx_sha256(ext+128,44,ext+56);
        CHECK(inspect(&optional,ext,sizeof ext)!=FX_OK);
#else
        word(pkg+108,FX_SDK_FILES);
        CHECK(inspect(p,pkg,sizeof pkg)==FX_CAPABILITY);
#endif
        word(pkg+108,FX_SDK_MENU);
        word(pkg+92,1);
        CHECK(inspect(p,pkg,sizeof pkg)==FX_BOUNDS);
        word(pkg+92,4);
    }
    Z5Package other;
    CHECK(!candidate(&other,data,1));
    memcpy(data,"../x.wlm",9);
    CHECK(!candidate(&other,data,0));
    return 0;
}
int main(void) {
    CHECK(!packages());
    static Resources storage;
    static Z5MenuLog log;
    ui=&storage;
    z5_ui=&log;
    ui->texts=(z5_slim_text_table){ui->slots,Z5_SLOTS,true};
#ifdef Z5_DYNAMIC
#ifdef Z5_M3_SD
    refresh_power();
    CHECK(!app_count && !strcmp(z5_hud,"Power: N/A"));
    Z5PowerSource source={NULL,power_info,power_status,power_temp,power_prop};
    z5_power_cache_init(&z5_power_cache);
    const struct { unsigned mode,ac,p4,p5; bool external; } cases[]={
        {1,0,0,0,false}, {3,0,0,0,true}, {4,0,0,0,true}, {1,1,0,0,true},
        {1,0,1,0,true}, {1,0,0,1,true}, {1,0,0,0,false}, {0,0,0,0,false}
    };
    for (unsigned i=0;i<sizeof cases/sizeof *cases;i++) {
        source_mode=cases[i].mode; ac=cases[i].ac; p4=cases[i].p4; p5=cases[i].p5;
        CHECK(z5_power_poll_task_update(&z5_power_cache,&source));
        refresh_power();
        CHECK(!strcmp(z5_hud,cases[i].external ? "Body 77% -3C EXT" : "Body 77% -3C"));
    }
#endif
    active=7;
    volatile uint32_t status=0;
    CHECK(isolate_slot(&active,2,FX_TIMEOUT,&status) && status==FX_TIMEOUT && active==3);
    CHECK(isolate_slot(&active,1,FX_INTEGRITY,&status) && status==FX_INTEGRITY && active==1);
    CHECK(!isolate_slot(&active,0,FX_OK,&status) && active==1);
    _Atomic unsigned claim=STARTING;
    CHECK(claim_start(&claim,TIMED_OUT) && !claim_start(&claim,REGISTERING));
    claim=STARTING;
    CHECK(claim_start(&claim,REGISTERING) && !claim_start(&claim,TIMED_OUT));
    CHECK(!admit_session(Z5_FLOOR,1,1) && !admit_session(UINT32_MAX,UINT32_MAX,65536));
    CHECK(admit_session(10000000,250000,2000));
    active=255;
    label(LABEL_ROW,"One");
    const uint16_t *pin,*native;
    unsigned size=0;
    CHECK(z5_slim_text_resolve(&ui->texts,0,LABEL_ROW,&pin,&size,NULL,NULL)==Z5_TEXT_BORROWED);
    label(LABEL_ROW,"Two");
    text(0,LABEL_ROW,&native,&size);
#ifdef Z5_M2_FULL
    CHECK(native==ui->loan[LABEL_ROW-N] && native[0]=='T' && pin[0]=='O' && size==6);
#else
    CHECK(native==ui->rendered[LABEL_ROW-N] && native[0]=='T' && pin[0]=='O' && size==6);
#endif
    z5_slim_text_release(ui->slots[LABEL_ROW-N].dynamic,pin);
#else
    label(3270,"Last");
    const uint16_t *ptr=NULL;
    unsigned bytes=0;
    CHECK(z5_slim_text_resolve(&ui->texts,0,3270,&ptr,&bytes,NULL,NULL)==Z5_TEXT_STATIC && bytes==8);
    CHECK(z5_slim_text_resolve(&ui->texts,0,3271,&ptr,&bytes,NULL,NULL)==Z5_TEXT_FALLBACK);
#endif
    static FxPlatformOwner owners[8];
    FxNamedBinding b={.name="example",.kind=FX_BIND_DEVICE,.version=1,.address=1};
    FxPlatform platform={.abi=FX_PLATFORM_ABI,.count=1,.bindings=&b};
    for (unsigned i=0;i<8;++i) {
        CHECK(fx_platform_init(&owners[i],&platform,i+1,1,FX_SDK_MENU)==FX_OK);
        CHECK(put(&owners[i],FX_UI_PAGE,1)==FX_OK);
        CHECK(put(&owners[i],FX_UI_ACTION,7)==FX_OK);
        CHECK(put(&owners[i],FX_UI_SWITCH,8)==FX_OK);
        unsigned n=0;
        CHECK(z5_register(i,&owners[i],&n)==FX_OK && n==3);
#ifdef Z5_DYNAMIC
        z5_adopt(i);
#endif
    }
#ifdef Z5_M3_SD
    strcpy(z5_packages[0].id,"abcdefghijklmnopqrstuvwxyz12345");
    refresh_power();
    text(0,LABEL_FIRST,&native,&size);
    CHECK(size==62 && native[0]=='A' && native[30]=='5' && !native[31]);
    CHECK(!strcmp(z5_hud,"Body 77% -3C"));
#endif
    for (unsigned i=0;i<8;++i) {
        CHECK(z5_power_owner(i)==(i==0));
        CHECK(project(&apps[i],true)==FX_OK && ui->count==2);
        CHECK(route(&apps[i],0)==FX_OK && route(&apps[i],1)==FX_OK);
        CHECK(project(&apps[i],false)==FX_OK && ui->controls[2].value==1);
        FxUiEvent e;
        CHECK(fx_ui_poll_event(&owners[(i+1)%8],&e)==FX_EMPTY);
        CHECK(fx_ui_poll_event(&owners[i],&e)==FX_OK && e.control==7 && e.event==FX_INPUT_ACTIVATE);
        CHECK(fx_ui_poll_event(&owners[i],&e)==FX_OK && e.control==8 && e.event==FX_INPUT_CHANGE && e.value==1);
        CHECK(route(&apps[i],2)==FX_BOUNDS);
    }
#ifdef Z5_DYNAMIC
#ifdef Z5_M2_FULL
    /* Project no children, just like demo.wlm. Keep a real GUI loan
     * across every projection to exercise the single free half. */
    apps[1].root=1234;
    CHECK(ui->physical_rows==2 && project(&apps[1],false)==FX_OK && ui->scene);
    text(0,LABEL_ROW+1,&native,&size);
    CHECK(native[0]=='-' && !native[1]);
    release_rows();
    CHECK(project(&apps[1],true)==FX_OK && ui->scene);
    text(0,LABEL_ROW,&native,&size);
    for (unsigned i=0;i<6;++i) {
        apps[1].focus=i%2;
        z5_metrics[apps[1].index][0]=i+1;
        CHECK(project(&apps[1],false)==FX_OK && ui->scene);
        text(0,LABEL_ROW,&native,&size);
        CHECK(native[0]=='P' && native[1]==(i%2 ? 'a' : 'l'));
    }
#ifdef Z5_M3_SD
    FxUiControl chinese={.kind=FX_UI_ACTION,.label="兽装对焦设置"};
    row_label(&apps[1],0,&chinese);
    z5_dynamic_text *dyn=&ui->dynamic[LABEL_ROW-N];
    unsigned half=atomic_load(&dyn->active);
    CHECK(!memcmp(dyn->buf[half],focus,sizeof focus));
    row_label(&apps[1],0,&chinese);
    CHECK(atomic_load(&dyn->active)==half);
    release_rows();
    unsigned slot=apps[1].index;
    z5_scene_summary(slot,238);
    failure[slot]=(Z5SceneFailure){5,1,1,2,640,422};
    scene_label(&apps[1]);
    text(0,LABEL_ROW,&native,&size);
    const char expected[]="Pause e5 1/1/2 640x422";
    for (unsigned j=0;j<sizeof expected;++j) CHECK(native[j]==(unsigned)expected[j]);
    failure[slot]=(Z5SceneFailure){10,UINT32_MAX,UINT32_MAX,UINT32_MAX,65535,65535};
    scene_label(&apps[1]);
    text(0,LABEL_ROW,&native,&size);
    CHECK(size==2*(TITLE_MAX-1) && !native[TITLE_MAX-1]);
    z5_scene_summary(slot,0);
    scene_label(&apps[1]);
    text(0,LABEL_ROW,&native,&size);
    CHECK(size==16 && native[7]=='6');
#endif
    release_rows();
    CHECK(project(&apps[7],true)==FX_OK && ui->physical_rows==2);
#endif
    apps[0].queued=3;
    apps[1].queued=1;
    z5_input_consumed(1);
    CHECK(apps[0].consumed==0 && apps[1].queued==apps[1].consumed);
    CHECK(put(&owners[7],FX_UI_ACTION,9)==FX_OK);
    CHECK(project(&apps[7],false)==FX_OK && ui->count==2 && ui->physical_rows==2);
    CHECK(project(&apps[7],true)==FX_OK && ui->count==3 && ui->physical_rows==3);
#ifdef Z5_M3_SD
    text(0,LABEL_ROW+2,&native,&size);
    CHECK(size==26 && native[8]=='R' && native[12]=='y');
    CHECK(put(&owners[7],FX_UI_DIALOG,10)==FX_OK);
    CHECK(project(&apps[7],true)==FX_OK && ui->count==5);
    const char *dialog[]={"Control Proceed? [OK]","[Cancel]"};
    for (unsigned i=0;i<2;++i) {
        text(0,LABEL_ROW+3+i,&native,&size);
        CHECK(size==2*strlen(dialog[i]));
        for (unsigned j=0;j<size/2;++j) CHECK(native[j]==(uint16_t)dialog[i][j]);
        CHECK(route(&apps[7],3+i)==FX_OK);
        FxUiEvent event;
        CHECK(fx_ui_poll_event(&owners[7],&event)==FX_OK && event.control==10 &&
              event.event==(i ? FX_INPUT_CANCEL : FX_INPUT_ACCEPT) && event.value==i);
    }
#endif
    active=127;
    CHECK(route(&apps[7],0)==FX_STATE);
#endif
    for (unsigned i=0;i<8;++i) fx_platform_destroy(&owners[i]);
    return 0;
}
