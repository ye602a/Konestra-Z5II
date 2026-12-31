// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* Actual worker routines, synthetic PrFILE2 records, media and power. */
#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#define Z5_DYNAMIC 1
#include "z5_power_status.h"
#include "m2_guard_v2.h"
#if __has_include("entry.inc")
#include "entry.inc"
#endif
#include "v050/emulora_2a.h"
#define FN(name,type) svc_##name
#define Z5_NO_FILE 0x80000010u
#define zsp_equal(a,b,n) (!memcmp(a,b,n))
#define z5_add(p,n) atomic_fetch_add(p,n)
static uint32_t zsp_crc(const uint8_t *p,unsigned n) {
    uint32_t crc=~0u;
    while (n--) {
        crc^=*p++;
        for (int i=0;i<8;i++) crc=(crc>>1)^((crc&1) ? 0xedb88320:0);
    }
    return ~crc;
}
static Emulora em;
static struct {
    _Atomic unsigned valid,mode,error,request,saves;
    UxTable custom;
    unsigned last_reject_mask;
} ux;
#ifdef Z5_V060
static UxTable channels[9],*em_channel;
static bool refuse_channels;
static void *af_alloc(void *ctx,unsigned n) {
    assert(!ctx && n==sizeof channels);
    return refuse_channels ? NULL:channels;
}
static unsigned policy;
static unsigned film_pending_policy(void) { return policy; }
static void film_restore_policy(unsigned tag) { if (tag) policy=tag-1; }
static _Atomic unsigned af_preview_refs,em_writer,film_draft;
enum { FX_OK=0 };
static int fx_port_task_delay_ticks(unsigned t) { (void)t; return FX_OK; }
static unsigned v060_bind(void) { return 0; }
static void v060_sync_gates(void) {}
static void v060_cfg_restore_all(unsigned *mode);
static int v060_cfg_step_action(unsigned a,unsigned *mode,EmuOptions *o) {
    if (a==UX_ACT_RECIPE) o->index=(o->index+1)%em.count;
    else *mode=ux_next(*mode,a);
    return 1;
}
static bool v060_cfg_save_extra(bool *c) { (void)c; abort(); }
static bool v060_cfg_save_ux2(unsigned m,bool *c) { (void)m; (void)c; abort(); }
#else
static UxTable *ux_recipe(unsigned i) { return i ? &em.extra[i-1]:&ux.custom; }
#endif
unsigned ux_mode(void) { return ux.mode; }
unsigned ux_pending(void) { return ux.request; }
unsigned ux_options(void) { return em.options; }
static unsigned signals;
void wave_notify(void) { signals++; }
static const char z5_drive='A';
static void *guard;
static uint8_t record[0x220];
static bool live=true;
static bool owner_live(void) { return live; }
static bool ticket(void) { return live; }
typedef int M3Media;
static M3Media m3_media(void) { return 0; }
static bool m3_mutable(const M3Media *m) { return !*m && live; }
static bool m3_lock(bool on) { return on; }
static void m3_unlock(bool on) { assert(on); }
static char files[64][EM_NAME];
static unsigned entries,pos,creates,writes,renames,removals;
static bool failed,dir_present=true,bad_readback,all_taken;
static int charge=11,drop;
static uint8_t tmp[24],saved[24],legacy[16];
static unsigned staged,committed_size;
#ifdef Z5_V060
static void v060_cfg_restore_all(unsigned *mode) {
    UxConfig c;
    memcpy(&c,legacy,sizeof c);
    *mode=c.mode;
}
#endif
static int battery_calls;
static bool battery(const Z5PowerCache *c,Z5PowerSnapshotV1 *s,Z5External *x) {
    (void)c;
    *x=(Z5External){true,false};
    ++battery_calls;
    if (charge<0) return false;
    *s=(Z5PowerSnapshotV1){.abi=1,.bytes=48,.valid=1,.battery_status=Z5_BATT_OK};
    s->slot[0]=(Z5PowerSlotV1){.valid=1,.charge_pct=drop==battery_calls ? 10:charge};
    return true;
}
static struct {
    const Z5PowerCache *cache;
    bool (*read)(const Z5PowerCache *,Z5PowerSnapshotV1 *,Z5External *);
    bool (*exhausted)(const Z5PowerSnapshotV1 *);
} m3_power={NULL,battery,NULL};
static bool m3_power_file_refused(void *ctx) { (void)ctx; return false; }
static unsigned svc_Z5_DIR_OPEN(const char *dir,int32_t *fd) {
    assert(!strcmp(dir,"A:\\FENESTRA\\EMULORA"));
    if (!dir_present) return Z5_NO_FILE;
    *fd=5; pos=0; return 0;
}
static unsigned svc_Z5_DIR_NEXT(int32_t fd,uint8_t *r) {
    assert(fd==5);
    if (pos==entries) return 0x80000030u;
    const char *s=files[pos++];
    for (unsigned j=0;s[j];j++) r[14+2*j]=(uint8_t)s[j];
    if (strstr(s,"Long")) memcpy(r,"SHORT.2A",9);
    return 0;
}
static int svc_Z5_DIR_CLOSE(int32_t fd) { assert(fd==5); return 0; }
static int svc_Z5_OPEN(const char *s,unsigned flags,int arg) {
    assert(!arg && strstr(s,"EMULORA.TM"));
    if (!flags) return all_taken || strstr(s,".TMP") ? 23:(int)Z5_NO_FILE;
    assert(flags==0x301 && strstr(s,".TM1"));
    creates++; return 24;
}
static int svc_Z5_CLOSE(int fd) { assert(fd==23 || fd==24); return 0; }
static unsigned private_write(const M3Media *m,int fd,const uint8_t *data,unsigned bytes,unsigned *n) {
    assert(m3_mutable(m) && fd==24 && bytes==24);
    writes++; memcpy(tmp,data,bytes); staged=*n=bytes; return 0;
}
static int svc_0x402e6f10(const char *a,const char *b) {
    assert(strstr(a,"EMULORA.TM1") && strstr(b,"EMULORA.CFG"));
    renames++;
    if (failed) return 1;
    memcpy(saved,tmp,staged);
    committed_size=staged; staged=0; return 0;
}
static int m3_remove(const char *s) {
    assert(strstr(s,"EMULORA.TM1"));
    removals++; staged=0; return 0;
}
static int load(void *,void *,const char *,uint8_t *,unsigned,unsigned *);
#include "v050/emulora_sd.inc"
#include "v050/ux_config.inc"

static int load(void *ctx,void *g,const char *path,uint8_t *out,unsigned cap,unsigned *n) {
    assert(!ctx && !g && live);
    const char *s=strrchr(path,'\\')+1;
    if (!strcmp(s,"UX.CFG")) {
        if (!legacy[0]) return 1;
        assert(cap==16); memcpy(out,legacy,*n=16); return 0;
    }
    if (!strcmp(s,"EMULORA.CFG")) {
        if (!committed_size) return 1;
        assert(cap==24); memcpy(out,saved,*n=24); return 0;
    }
    if (!strcmp(s,"EMULORA.TM1")) {
        assert(cap==staged); memcpy(out,tmp,*n=staged);
        if (bad_readback) out[0]^=1;
        return 0;
    }
    assert(cap==806 && !strchr(s,'/') && !strstr(s,".."));
    if (!strcmp(s,"LongName.2A")) return 1;
    EmuRecord raw={.magic=UX_TABLE,.size=794};
    if (s[0]=='C' && s[1]=='0') raw.table.h[0][0]=s[2]-'0';
    if (s[0]=='0') raw.table.h[0][0]=s[1]-'0';
    if (s[0]=='H') raw.table.h[1][0]=1024;
    if (s[0]=='M') raw.table.matrix[2]=8192;
    if (s[0]=='R') raw.table.rgb[0][64]=4096;
    if (s[0]=='X') raw.magic++;
    if (s[0]=='D') raw.size++;
    raw.crc=zsp_crc((const uint8_t *)&raw.table,sizeof raw.table);
    if (s[0]=='B') raw.crc++;
    memcpy(out,&raw,806); *n=s[0]=='S' && s[1]!='H' ? 805:806;
    return s[0]=='O' ? 2:0;
}
static void reset(void) {
    memset(&em,0,sizeof em);
    memset(&ux,0,sizeof ux);
    entries=0;
}
static void add(const char *s) {
    assert(entries<64 && strlen(s)<EM_NAME);
    strcpy(files[entries++],s);
}
static void apply(unsigned a) {
    ux.request=a+1;
    unsigned before=signals;
    battery_calls=0;
    ux_tick();
    assert(!ux.request && signals==before+1);
}
int main(void) {
    (void)v050_create_temp;
#ifdef Z5_V060
    (void)ux_atomic_save;
#endif
    for (unsigned i=0;i<17;i++) add("Bad.2A");
    for (int i=9;i>=1;i--) {
        char name[]="C01.2A"; name[2]=(char)('0'+i);
        add(name);
    }
    for (unsigned i=0;i<12;i++) {
        char name[]="v00.2a"; name[2]=(char)('a'+i);
        add(name);
    }
#ifdef Z5_V060
    for (unsigned i=0;i<14;i++) {
        char name[]="w00.2a"; name[2]=(char)('a'+i);
        add(name);
    }
    refuse_channels=true;
    assert(!ux_load_lut() && !ux.valid && !em_channel);
    refuse_channels=false;
    assert(ux_load_lut() && em.count==32 && em_channel==channels);
    for (unsigned i=0;i<9;i++) {
        assert(em.channel[i]==i+1 && em_demand_load(i) && em_stage.table.h[0][0]==i+1);
    }
    assert(!em_demand_load(32));
#else
    assert(ux_load_lut() && em.count==16);
    for (unsigned i=0;i<9;i++)
        assert(em.channel[i]==i+1 && ux_recipe(i)->h[0][0]==i+1);
#endif
    reset();
    const char *bad[]={"BadLong.2A","H.2A","M.2A","R.2A","X.2A","D.2A","S.2A","O.2A"};
    for (unsigned i=0;i<sizeof bad/sizeof *bad;i++) add(bad[i]);
    assert(!ux_load_lut() && !em.count);
    reset();
    add("bad/name.2A"); add("..\\evil.2A"); add("A:evil.2A"); add("bad.2a.2A");
    add("03_Vision3_500T.2A"); add("02_Portra400.2A"); add("01_Velvia100.2A");
    add("LongName.2A"); add("Q.2A"); add("Yj.2A");
    ux_restore_cfg();
    assert(em.count==6 && !strcmp(em.title[0],"Velvia 100") && !strcmp(em.title[1],"Portra 400") &&
           !strcmp(em.title[2],"Vision3 500T") && !strcmp(em.title[3],"LongName") &&
           !strcmp(em.title[4],"Film 05") && !strcmp(em.title[5],"yJ"));
#ifdef Z5_V060
    assert(ux.custom.h[0][0]==1 && em_demand_load(3) && !em_stage.table.h[0][0]);
#endif
    ux_tick();
    assert(!creates && !writes && !renames && !removals);
    for (charge=-1;charge<=101;charge++) if (charge<11 || charge>100) {
        apply(UX_ACT_PREVIEW);
        assert(ux.error==4 && !ux.mode && !creates);
    }
    charge=11;
    drop=2;
    apply(UX_ACT_PREVIEW);
    assert(!creates);
    drop=0;
    all_taken=true;
    apply(UX_ACT_PREVIEW);
    assert(!creates && !removals && !ux.mode);
    all_taken=false; failed=true;
    apply(UX_ACT_PREVIEW);
    assert(!ux.mode && ux.error && writes==1 && renames==1 && removals==1);
    failed=false; bad_readback=true;
    apply(UX_ACT_PREVIEW);
    assert(!ux.mode && ux.error && writes==2 && renames==1 && removals==2);
    bad_readback=false;
    apply(UX_ACT_PREVIEW);
    apply(UX_ACT_RECIPE);
    assert(ux.mode==4 && !ux.error && ux.saves==2 && em.options==1 && !staged);
#ifdef Z5_V060
    assert(ux.custom.h[0][0]==2 && !em_writer);
    EmuConfig ec;
    memcpy(&ec,saved,sizeof ec);
    assert(ec.version==2 && ec.options>>13==1 && em_config_ok(&ec,sizeof ec,zsp_crc));
    policy=2;
    reset();
    add("02_Portra400.2A"); add("01_Velvia100.2A");
    ux_restore_cfg();
    assert(em_unpack(em.options).index==1 && ux.custom.h[0][0]==2 && policy==0);
#endif
    reset();
    add("02_Portra400.2A");
    ux_restore_cfg();
    assert(ux.mode==4 && em.options==0 && writes==4);
    reset(); add("01_Velvia100.2A");
    ux_restore_cfg();
    assert(!ux.mode && ux.error==2 && writes==4);
    reset(); saved[23]^=1;
    ux_restore_cfg();
    assert(!ux.mode && ux.error==3 && writes==4);
    reset(); dir_present=false; committed_size=0;
    UxConfig c={UX_MAGIC,1,15,0};
    c.crc=zsp_crc((const uint8_t *)&c,12);
    memcpy(legacy,&c,16);
    ux_restore_cfg();
    assert(ux.mode==15 && em.count==1 && !strcmp(em.title[0],"PHOTO") && writes==4);
    printf("SD worker: %u validated after 17 corrupt, C01..09, alias, zero boot writes, 10/11%% guard, temp/rename and replay\n", EM_LIMIT);
}
