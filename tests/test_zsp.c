/* Native memory-backed VFS + device oracle. Test-only memory is not target RAM. */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "zsp_switcher.h"
#include "ui.h"

static unsigned checks, cases, tests;
#define CHECK(e) do { ++checks; if (!(e)) { fprintf(stderr,"%s:%d: %s\n",__FILE__,__LINE__,#e); exit(1); } } while(0)
#define EXPECT(expr,want) do { int got_=(expr); ++cases; if (got_!=(want)) { \
    fprintf(stderr,"%s:%d: %s -> %d, expected %d\n",__FILE__,__LINE__,#expr,got_,(want));exit(1);} } while(0)
static uint8_t pack[ZSP_MAX],lite[ZSP_MAX],bad[ZSP_MAX],legacy[ZSP_MODEL+64],cfg[48],saved[48],req;
static uint8_t stock[ZSP_MODEL],stockrank[ZSP_RANK],device[ZSP_MODEL],device_rank[ZSP_RANK];
static _Alignas(64) uint8_t stage[ZSP_STAGE];
static struct zsp_work work;
static struct zsp_engine engine;
static struct zsp_base base={stock,stockrank};
static struct zsp_catalog cat;
static struct zsp_choice one={.slot=1},two={.slot=2},zero,old={.slot=9,.request=3};
static unsigned full_n,lite_n;
static struct {
    const uint8_t *bytes;
    unsigned pos,n,reads,fail_at,peak,opens,trigger;
    bool fail_close,missing_cfg,missing_req,bad_cfg,missing_model,bad_model;
    int fail_step,fail_rom,interrupt,low_at,unsafe_at,guards;
    bool deny,stale,held,deny_save,revoke_save,revoke_approve,no_bank,check_busy;
    uint32_t drop;
    bool late,save_corrupt,save_unreadable;
    unsigned count,rom,order,writes,rom_writes,saves,approved,af,icons;
} sim;
static uint32_t le(const uint8_t *p) {
    return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;
}
static void put(uint8_t *p,uint32_t n) {
    for (unsigned i=0;i<4;i++) p[i]=(uint8_t)(n>>(8*i));
}
static void big(uint8_t *p,uint32_t n) {
    for (unsigned i=0;i<4;i++) p[3-i]=(uint8_t)(n>>(8*i));
}
static unsigned input(const char *file, uint8_t *p, size_t n) {
    FILE *f=fopen(file,"rb"); CHECK(f);
    unsigned got=(unsigned)fread(p,1,n,f);
    CHECK(got && fgetc(f)==EOF && !ferror(f)); CHECK(!fclose(f));
    return got;
}
static unsigned offset(const uint8_t *data, unsigned tag) {
    for (unsigned j=64;j<le(data+8);j+=8+le(data+j+4))
        if (le(data+j)==tag) return j+8;
    exit(2);
}
static void head(uint8_t *b) { put(b+60,zsp_crc(b,60)); }
static void repair(uint8_t *b) {
    unsigned n=le(b+8)-64;
    zsp_sha(b+64,n,b+24); put(b+56,zsp_crc(b+64,n)); head(b);
}
static void reset(void) {
    memset(&sim,0,sizeof sim);
    sim.fail_step=sim.interrupt=sim.fail_rom=-1;
    memset(device,0,sizeof device); memset(device_rank,0,sizeof device_rank);
    memset(&work,0,sizeof work); work.data.stage=stage; work.bank=1;
    req='3';
    zsp_init(&engine);
}
void zsp_barrier(unsigned);
static bool read_exact(void *ctx,uint8_t *p,unsigned n) {
    (void)ctx;
    if (n>sim.peak) sim.peak=n;
    sim.reads++;
    if (sim.reads==8) {
        zsp_barrier(6);
        if (atomic_load(&engine.gate)&ZSP_CLOSED) return false;
    }
    if (sim.trigger==sim.reads) { zsp_revoke(&engine); return false; }
    if (sim.fail_at==sim.reads || n>sim.n-sim.pos) return false;
    memcpy(p,sim.bytes+sim.pos,n); sim.pos+=n;
    return true;
}
static struct zsp_reader reader(const uint8_t *p,unsigned n) {
    sim.pos=sim.reads=0; sim.n=n; sim.bytes=p;
    return (struct zsp_reader){NULL,n,read_exact};
}
static enum zsp_result open_mem(void *ctx,const char *path,struct zsp_reader *r) {
    (void)ctx; sim.opens++;
    if (!strcmp(path,"FURRYKON/ACTIVE.CFG")) {
        if (sim.missing_cfg) return Z_ABSENT;
        if (sim.save_unreadable) return Z_IO;
        *r=reader(sim.saves?saved:cfg,sim.bad_cfg?47:48);
    } else if (!strcmp(path,"FURRYKON/Z5II.REQ")) {
        if (sim.missing_req) return Z_ABSENT;
        *r=reader(&req,1);
    } else if (!strcmp(path,"FWEXT/PCNNP754.BIN")) *r=reader(legacy,sizeof legacy);
    else if (!strcmp(path,"FENESTRA/SUBJECT/S01.ZSP")) {
        if (sim.missing_model) return Z_ABSENT;
        *r=reader(pack,full_n);
    } else if (!strcmp(path,"FENESTRA/SUBJECT/S02.ZSP")) *r=reader(lite,sim.bad_model?100:lite_n);
    else if (!strcmp(path,"FENESTRA/SUBJECT/S03.ZSP")) *r=reader(bad,32);
    else if (!strcmp(path,"FENESTRA/SUBJECT/S08.ZSP")) *r=reader(pack,full_n);
    else return Z_ABSENT;
    return Z_OK;
}
static bool close_mem(void *ctx) { (void)ctx; return !sim.fail_close; }
static struct zsp_fs fs={NULL,open_mem,close_mem};
static int parse(const uint8_t *data,unsigned n,bool is_old) {
    struct zsp_reader r=reader(data,n);
    return zsp_read(&work,&base,&r,is_old);
}
static void verify_segments(const uint8_t *data) {
    struct zsp_info *m=&work.candidate;
    CHECK(le(data+offset(data,1)-4)==strlen(m->id));
    CHECK(le(data+offset(data,2)-4)==strlen(m->item.en));
    CHECK(le(data+offset(data,3)-4)==strlen(m->item.zh));
    CHECK(!memcmp(m->id,data+offset(data,1),strlen(m->id)));
    CHECK(!memcmp(m->item.en,data+offset(data,2),strlen(m->item.en)));
    CHECK(!memcmp(m->item.zh,data+offset(data,3),strlen(m->item.zh)));
    CHECK(!memcmp(work.data.stage,data+offset(data,11),ZSP_MODEL));
    CHECK(m->revision==le(data+20) && m->item.id_crc==le(data+16));
    if (m->item.flags) {
        CHECK(!memcmp(m->af,data+offset(data,4),12));
        CHECK(!memcmp(work.data.rank,data+offset(data,5),ZSP_RANK));
        CHECK(!memcmp(work.data.top,data+offset(data,6),ZSP_TOP));
        const unsigned ids[]={0x1693,0x169f,0x16a0,0x16a1};
        unsigned pos=0;
        for (unsigned i=0;i<4;i++) {
            CHECK(!memcmp(work.data.png[work.bank]+pos,data+offset(data,ids[i]),zsp_icon_size(i)));
            pos+=zsp_icon_size(i);
        }
        CHECK(pos==ZSP_ICONS);
    }
}
static void test_valid(void) {
    reset();
    CHECK(zsp_crc((const uint8_t*)"123456789",9)==0xcbf43926);
    uint8_t digest[32];
    static const uint8_t sha56[]={0xb3,0x54,0x39,0xa4,0xac,0x6f,0x09,0x48,0xb6,0xd6,0xf9,0xe3,
        0xc6,0xaf,0x0f,0x5f,0x59,0x0c,0xe2,0x0f,0x1b,0xde,0x70,0x90,0xef,0x79,0x70,0x68,0x6e,0xc6,0x73,0x8a};
    memset(bad,'a',56); zsp_sha(bad,56,digest); CHECK(!memcmp(digest,sha56,32));
    EXPECT(parse(pack,full_n,false),Z_OK); verify_segments(pack);
    CHECK(!memcmp(cfg+8,work.candidate.item.key,32));
    memcpy(one.key,work.candidate.item.key,32);
    EXPECT(parse(lite,lite_n,false),Z_OK); verify_segments(lite);
    memcpy(two.key,work.candidate.item.key,32);
    EXPECT(parse(legacy,sizeof legacy,true),Z_OK);
    CHECK(!memcmp(legacy+64,stage,ZSP_MODEL));
    CHECK(sim.peak==4096);
    EXPECT(zsp_load(&work,&base,&fs,0),Z_FORMAT);
    EXPECT(zsp_load(&work,&base,&fs,10),Z_FORMAT);
    sim.fail_close=true; EXPECT(zsp_load(&work,&base,&fs,3),Z_IO); sim.fail_close=false;
    zsp_scan(&cat,&work,&base,&fs);
    CHECK(!cat.status[0] && !strcmp(cat.slot[0].zh,"原厂飞机") && !cat.status[1] && !cat.status[2]);
    CHECK(cat.status[3]==Z_SIZE && cat.status[4]==Z_ABSENT && cat.status[8]==Z_DUP);
    CHECK(!memcmp(cat.slot[2].key,two.key,32));
    uint8_t marker[48]; zsp_encode(marker,&two);
    FILE *f=fopen("build/from_c.cfg","wb"); CHECK(f);
    CHECK(fwrite(marker,1,48,f)==48); CHECK(!fclose(f));
    /* Reconstruct all triples to independently pin the compiled dictionary. */
    uint8_t rows[10614];
    for (unsigned i=0;i<1769;i++) {
        struct zsp_span row=zsp_geometry[zsp_order[i]];
        unsigned words[]={row.repeat,row.mutable_words,row.fixed_words};
        for (unsigned j=0;j<3;j++) {
            rows[i*6+j*2]=(uint8_t)words[j];
            rows[i*6+j*2+1]=(uint8_t)(words[j]>>8);
        }
    }
    const uint8_t expected[]={0x7d,0x6a,0x5d,0x53,0xab,0x48,0x32,0xce,0x3d,0x94,0x25,0xb9,0xfe,
        0x5d,0xdb,0xb2,0xac,0xf0,0xd0,0xa7,0x5e,0xae,0xeb,0xdb,0xff,0x57,0xd0,0xea,0x2a,0x8b,0xdf,0x20};
    zsp_sha(rows,sizeof rows,digest); CHECK(!memcmp(expected,digest,32));
    printf("interop: all TLVs / two bodies / Z8M1 / key matched; max read=%u\n",sim.peak);
}
static void test_headers(void) {
    reset();
    EXPECT(parse(pack,12,false),Z_SIZE);
    EXPECT(parse(pack,ZSP_MAX+1,false),Z_SIZE);
    struct zsp_reader huge=reader(pack,full_n); huge.size=UINT64_MAX;
    EXPECT(zsp_read(&work,&base,&huge,false),Z_SIZE);
    for (unsigned i=1;i<=3;i++) { sim.fail_at=i; EXPECT(parse(pack,full_n,false),Z_IO); }
    sim.fail_at=2; EXPECT(parse(legacy,sizeof legacy,true),Z_IO); sim.fail_at=0;
    EXPECT(parse(pack,full_n-1,false),Z_FORMAT);
    EXPECT(parse(legacy,sizeof legacy-1,true),Z_FORMAT);
    unsigned hfields[]={0,4,8,12,16,24,28,32,36};
    for (unsigned i=0;i<9;i++) {
        memcpy(bad,legacy,sizeof legacy); bad[hfields[i]]^=1; head(bad);
        EXPECT(parse(bad,sizeof legacy,true),Z_FORMAT);
    }
    memcpy(bad,legacy,sizeof legacy); bad[64]^=1; EXPECT(parse(bad,sizeof legacy,true),Z_CRC);
    memcpy(bad,pack,full_n);
    bad[60]^=1; EXPECT(parse(bad,full_n,false),Z_CRC);
    const unsigned offsets[]={0,4,8,12,20,24,56,16};
    int reasons[]={Z_FORMAT,Z_FORMAT,Z_FORMAT,Z_FORMAT,Z_FORMAT,Z_SHA,Z_CRC,Z_TEXT};
    for (unsigned i=0;i<8;i++) {
        memcpy(bad,pack,full_n); put(bad+offsets[i],i==3?8:0); head(bad);
        EXPECT(parse(bad,full_n,false),reasons[i]);
    }
    memcpy(bad,pack,full_n); put(bad+64,99); EXPECT(parse(bad,full_n,false),Z_FORMAT);
    put(bad+64,1); put(bad+68,0); EXPECT(parse(bad,full_n,false),Z_FORMAT);
    put(bad+68,UINT32_MAX); EXPECT(parse(bad,full_n,false),Z_FORMAT);
    memcpy(bad,pack,full_n); put(bad+offset(pack,4)-4,11); EXPECT(parse(bad,full_n,false),Z_FORMAT);
    memcpy(bad,pack,full_n); put(bad+8,full_n-1); head(bad); EXPECT(parse(bad,full_n-1,false),Z_IO);
    put(bad+8,full_n+1); head(bad); EXPECT(parse(bad,full_n+1,false),Z_SIZE);
}
static void test_semantics(void) {
    reset();
    unsigned id=offset(pack,1),en=offset(pack,2),zh=offset(pack,3),af=offset(pack,4);
    unsigned rank=offset(pack,5),top=offset(pack,6),png=offset(pack,0x1693),body=offset(pack,11);
#define BAD(pos,value,err) do {memcpy(bad,pack,full_n); bad[pos]=(value); EXPECT(parse(bad,full_n,false),err);}while(0)
    BAD(id,'/',Z_TEXT); BAD(en,0,Z_TEXT); BAD(zh,0xe3,Z_TEXT);
    BAD(zh,0xf0,Z_TEXT); BAD(zh+7,0xe6,Z_TEXT); BAD(zh+1,0x7f,Z_TEXT); BAD(zh+2,0xc0,Z_TEXT);
    memcpy(bad,pack,full_n); memcpy(bad+zh,"\xe4\x80\x80",3); EXPECT(parse(bad,full_n,false),Z_TEXT);
    memcpy(bad,pack,full_n); put(bad+zh-4,12); memset(bad+zh,'z',12); EXPECT(parse(bad,full_n,false),Z_TEXT);
    const unsigned invalid[]={0,2,0,4,4,16,1,1,7,0,4};
    BAD(af,65,Z_POLICY);
    for (unsigned i=0;i<11;i++) {
        if (i==9) continue;
        BAD(af+i,invalid[i],Z_POLICY);
    }
    BAD(af+8,9,Z_POLICY);
    base.rank=NULL; EXPECT(parse(pack,full_n,false),Z_RANK); base.rank=stockrank;
    BAD(rank,1,Z_RANK); BAD(rank+48067,2,Z_RANK);
    memcpy(bad,pack,full_n); put(bad+rank+24,0x7fc00001); EXPECT(parse(bad,full_n,false),Z_RANK);
    BAD(rank+48027,0x40,Z_RANK);
    BAD(top,2,Z_TOP); BAD(top+1,31,Z_TOP); BAD(top+200,1,Z_TOP);
    const unsigned corrupt[]={0,19,23,24,28,29,33,37,44,48,2695};
    for (unsigned i=0;i<sizeof corrupt/sizeof *corrupt;i++) {
        memcpy(bad,pack,full_n); bad[png+corrupt[i]]^=1; EXPECT(parse(bad,full_n,false),Z_PNG);
    }
    for (unsigned i=0;i<2;i++) {
        memcpy(bad,pack,full_n); uint8_t *q=bad+png;
        q[48+i]^=1; big(q+48+2628+4,zsp_crc(q+37,2628+15));
        EXPECT(parse(bad,full_n,false),Z_PNG);
    }
    unsigned changes[]={0,58,58,58};
    unsigned word[]={1,0x7e01,0xfc00,0x8001};
    for (unsigned i=0;i<4;i++) {
        memcpy(bad,pack,full_n);
        unsigned j=body+changes[i]; bad[j]=(uint8_t)word[i]; bad[j+1]=(uint8_t)(word[i]>>8);
        repair(bad); EXPECT(parse(bad,full_n,false),i?Z_FP16:Z_GRAPH);
    }
    memcpy(bad,pack,full_n); memset(bad+body+58,0,2); repair(bad); EXPECT(parse(bad,full_n,false),Z_OK);
#undef BAD
}
static void test_config(void) {
    reset();
    struct zsp_choice c;
    uint8_t raw[48];
    zsp_encode(raw,&one); CHECK(!memcmp(cfg,raw,48));
    EXPECT(zsp_boot_choice(&fs,&cat,false,&c),Z_OK); CHECK(c.slot==1 && !memcmp(c.key,one.key,32));
    EXPECT(zsp_boot_choice(&fs,&cat,true,&c),Z_CONFLICT);
    cat.status[1]=Z_DUP; EXPECT(zsp_boot_choice(&fs,&cat,false,&c),Z_STALE);
    cat.status[1]=Z_OK; cat.slot[1].key[0]^=1;
    EXPECT(zsp_boot_choice(&fs,&cat,false,&c),Z_STALE); cat.slot[1].key[0]^=1;
    sim.bad_cfg=true; EXPECT(zsp_boot_choice(&fs,&cat,false,&c),Z_CONFIG); sim.bad_cfg=false;
    sim.fail_close=true; EXPECT(zsp_boot_choice(&fs,&cat,false,&c),Z_IO); sim.fail_close=false;
    sim.missing_cfg=true;
    EXPECT(zsp_boot_choice(&fs,&cat,false,&c),Z_OK); CHECK(c.slot==9 && c.request==3);
    req='1'; EXPECT(zsp_boot_choice(&fs,&cat,false,&c),Z_OK); CHECK(c.request==1);
    req='2'; EXPECT(zsp_boot_choice(&fs,&cat,false,&c),Z_CONFIG);
    req=0; EXPECT(zsp_boot_choice(&fs,&cat,false,&c),Z_CONFIG);
    sim.fail_at=1; EXPECT(zsp_boot_choice(&fs,&cat,false,&c),Z_CONFIG); sim.fail_at=0;
    sim.missing_req=true; EXPECT(zsp_boot_choice(&fs,&cat,false,&c),Z_OK); CHECK(!c.slot);
    zsp_encode(raw,&zero); EXPECT(zsp_resolve(&c,raw,48,'3',false),Z_OK); CHECK(!c.slot);
    unsigned offs[]={0,4,8,40,44};
    for (unsigned i=0;i<5;i++) {
        zsp_encode(raw,&zero); raw[offs[i]]=9;
        if (i!=4) put(raw+44,zsp_crc(raw,44));
        EXPECT(zsp_resolve(&c,raw,48,'1',false),Z_CONFIG);
    }
    EXPECT(zsp_resolve(&c,raw,SIZE_MAX,'3',false),Z_CONFIG);
}

static struct zsp_job job;
static struct zsp_media media;
static enum zsp_result guard(void *ctx,uint64_t owner) {
    (void)ctx; (void)owner;
    sim.guards++;
    if (sim.guards==sim.unsafe_at || sim.stale) return Z_CANCELED;
    return sim.guards==sim.low_at?Z_LOW:zsp_media_guard(&media,owner);
}
static bool spare(void *ctx,unsigned bank) {
    (void)ctx; CHECK(bank!=engine.bank);
    return !sim.no_bank;
}
static bool approve(void *ctx,const struct zsp_image *m) {
    (void)ctx; sim.approved++;
    if (sim.revoke_approve) zsp_revoke(&engine);
    if (m->slot==1) {
        CHECK(m->rank && m->flags201 && m->icons && m->info->af[1]);
        verify_segments(pack);
    }
    if (m->slot==9 && m->request==1) return false; /* synthetic is not allowlisted */
    return !sim.deny;
}
static bool step(void *ctx,enum zsp_phase phase,const struct zsp_image *m,uint64_t attempt,
                 struct zsp_proof_record *proof) {
    static const uint32_t evidence[]={3,60,192,768,7168,24576,229376,786432};
    proof->attempt=attempt-(m && sim.late && phase==Z_ACK);
    proof->bits=evidence[phase] & ~(m?sim.drop:0u);
    (void)ctx;
    if (phase==Z_CLOSE) sim.order=0;
    CHECK(sim.order++==(unsigned)phase && (atomic_load(&engine.gate)&ZSP_CLOSED));
    uint64_t token;
    CHECK(!zsp_enter(&engine,&token));
    if (sim.check_busy) {
        EXPECT(zsp_switch(&engine,&job,&zero),Z_BUSY);
        EXPECT(zsp_service(&engine,job.port),Z_BUSY);
        sim.check_busy=false;
    }
    if (m) sim.count++; else sim.rom++;
    if (phase==Z_DRAIN && sim.held) { sim.held=false; zsp_leave(&engine); }
    if (phase==Z_WRITE) {
        CHECK(!(atomic_load(&engine.gate)&ZSP_REFS));
        if (m) sim.writes++; else sim.rom_writes++;
        memcpy(device,m?m->model:stock,ZSP_MODEL);
        memcpy(device_rank,m&&m->rank?m->rank:stockrank,ZSP_RANK);
        sim.af=!!(m && m->flags201); sim.icons=!!(m && m->icons);
    }
    if (phase==Z_READBACK) {
        CHECK(!memcmp(device,m?m->model:stock,ZSP_MODEL));
        CHECK(!memcmp(device_rank,m&&m->rank?m->rank:stockrank,ZSP_RANK));
    }
    if (m && phase==Z_WRITE) zsp_barrier(7);
    if (m && phase==Z_RESET) zsp_barrier(8);
    if (m && sim.interrupt==(int)phase) zsp_revoke(&engine);
    return (m?sim.fail_step:sim.fail_rom)!=(int)phase;
}
static bool save(void *ctx,const char *name,const uint8_t *p,uint64_t owner,uint64_t epoch) {
    (void)ctx;
    CHECK(!strcmp(name,"FURRYKON/ACTIVE.CFG") && owner==job.owner && epoch==atomic_load(&engine.gate));
    zsp_barrier(9);
    if (atomic_load(&engine.gate)!=epoch) return false;
    if (sim.revoke_save) { zsp_revoke(&engine); return false; }
    if (sim.deny_save) return false;
    memcpy(saved,p,48); sim.saves++;
    if (sim.save_corrupt) saved[47]^=1;
    return true;
}
static struct zsp_port port={NULL,true,guard,spare,approve,step,save};
static void setup(void) {
    reset(); port.m5=true;
    media=(struct zsp_media){.generation=67,.owner=1,.present=3,.mounted=3,.intent=2};
    job=(struct zsp_job){&work,&fs,&base,&port,135,false};
}
#define SWITCH(c) zsp_switch(&engine,&job,&(c))
static void stock_ok(void) {
    CHECK(!engine.slot && !(atomic_load(&engine.gate)&(ZSP_CLOSED|ZSP_ACTIVE)));
    CHECK(!memcmp(device,stock,ZSP_MODEL) && !memcmp(device_rank,stockrank,ZSP_RANK));
    CHECK(!sim.af && !sim.icons && !engine.live.item.flags);
}
static void test_switch(void) {
    setup();
    EXPECT(zsp_service(&engine,&port),Z_NOOP);
    EXPECT(SWITCH(zero),Z_NOOP);
    struct zsp_choice nope={.slot=10}; EXPECT(SWITCH(nope),Z_CONFIG);
    nope.slot=9; EXPECT(SWITCH(nope),Z_CONFIG);
    sim.low_at=1; sim.guards=0; EXPECT(SWITCH(one),Z_LOW);
    sim.no_bank=true; EXPECT(SWITCH(one),Z_BUSY); sim.no_bank=false;
    sim.missing_model=true; EXPECT(SWITCH(one),Z_ABSENT); sim.missing_model=false;
    port.m5=false; EXPECT(SWITCH(one),Z_DENIED);
    /* BH-only policy on M4: use a fully resealed, otherwise valid pack. */
    unsigned pos=offset(lite,11)-8;
    memmove(lite+pos+20,lite+pos,lite_n-pos);
    put(lite+pos,4); put(lite+pos+4,12); memset(lite+pos+8,0,12);
    lite[pos+8]=2; lite[pos+9]=1;
    lite_n+=20; put(lite+8,lite_n); put(lite+12,4); repair(lite);
    nope=two; zsp_sha(lite,64,nope.key); EXPECT(SWITCH(nope),Z_DENIED);
    lite_n=input("build/card/FENESTRA/SUBJECT/S02.ZSP",lite,sizeof lite);
    EXPECT(SWITCH(two),Z_OK); CHECK(engine.slot==2 && sim.writes==1 && !sim.rom_writes);
    port.m5=true;
    unsigned before=sim.opens;
    EXPECT(SWITCH(two),Z_NOOP); CHECK(sim.opens==before && sim.saves==1);
    nope=two; nope.key[0]^=1;
    EXPECT(SWITCH(nope),Z_STALE); CHECK(engine.slot==2);
    sim.deny=true; EXPECT(SWITCH(one),Z_DENIED); sim.deny=false;
    CHECK(engine.slot==2 && sim.writes==1 && !memcmp(device,lite+offset(lite,11),ZSP_MODEL));
    sim.check_busy=true;
    uint64_t token; CHECK(zsp_enter(&engine,&token) && (token&ZSP_ACTIVE)); sim.held=true;
    EXPECT(SWITCH(one),Z_OK);
    CHECK(engine.slot==1 && sim.writes==2 && !sim.rom_writes && sim.saves==2);
    CHECK(!memcmp(saved,cfg,48) && sim.icons && sim.af && !memcmp(device,legacy+64,ZSP_MODEL));
    CHECK(!memcmp(work.data.png[engine.bank],pack+offset(pack,0x1693),2696));
    sim.bad_model=true; EXPECT(SWITCH(two),Z_FORMAT);
    CHECK(engine.slot==1 && !memcmp(device,legacy+64,ZSP_MODEL) && sim.icons);
    EXPECT(SWITCH(zero),Z_OK); stock_ok(); CHECK(sim.saves==3 && !le(saved+4));
    old.request=1; EXPECT(SWITCH(old),Z_DENIED);
    old.request=3; EXPECT(SWITCH(old),Z_OK); CHECK(engine.slot==9 && sim.saves==3);
    EXPECT(SWITCH(old),Z_OK); CHECK(engine.slot==9);
    sim.low_at=sim.guards+2; EXPECT(SWITCH(zero),Z_VOLATILE); stock_ok();
}
static void test_faults(void) {
    for (int phase=0;phase<Z_PHASES;phase++) {
        setup(); EXPECT(SWITCH(two),Z_OK);
        sim.fail_step=phase;
        EXPECT(SWITCH(one),Z_RESTORED); stock_ok();
        CHECK(sim.rom==Z_PHASES && sim.saves==1);
        setup(); sim.interrupt=phase;
        EXPECT(SWITCH(two),Z_RESTORED); stock_ok(); CHECK(!sim.saves);
        setup(); sim.fail_step=Z_ACK; sim.fail_rom=phase;
        EXPECT(SWITCH(two),Z_ISOLATED);
        CHECK((atomic_load(&engine.gate)&ZSP_CLOSED) && engine.isolated);
        EXPECT(SWITCH(one),Z_ISOLATED); EXPECT(zsp_service(&engine,&port),Z_ISOLATED);
    }
    printf("phase faults: %u forward, %u concurrent revocations, %u ROM failures\n",
           Z_PHASES,Z_PHASES,Z_PHASES);
    for (unsigned bit=0;bit<20;bit++) {
        setup(); sim.drop=1u<<bit;
        EXPECT(SWITCH(two),Z_RESTORED); stock_ok(); CHECK(!sim.saves);
    }
    setup(); sim.late=true; EXPECT(SWITCH(two),Z_RESTORED); stock_ok();
    puts("proof faults: all 20 omissions + stale handshake");
    setup(); job.replay=true; EXPECT(SWITCH(two),Z_OK); CHECK(!sim.saves);
    setup(); engine.attempt=UINT64_MAX; zsp_revoke(&engine);
    EXPECT(zsp_service(&engine,&port),Z_ISOLATED);
    setup(); sim.stale=true; EXPECT(SWITCH(one),Z_RESTORED); stock_ok();
    setup(); sim.trigger=8; EXPECT(SWITCH(one),Z_RESTORED); stock_ok();
    setup(); sim.revoke_approve=true; EXPECT(SWITCH(two),Z_RESTORED); stock_ok();
    setup(); sim.low_at=3; EXPECT(SWITCH(two),Z_RESTORED); stock_ok();
    setup(); sim.low_at=10; EXPECT(SWITCH(two),Z_RESTORED); stock_ok();
    setup(); sim.unsafe_at=11; EXPECT(SWITCH(two),Z_RESTORED); stock_ok();
    setup(); sim.revoke_save=true; EXPECT(SWITCH(two),Z_RESTORED); stock_ok();
    setup(); sim.save_corrupt=true; EXPECT(SWITCH(two),Z_VOLATILE); CHECK(engine.slot==2);
    setup(); sim.save_unreadable=true; EXPECT(SWITCH(two),Z_VOLATILE); CHECK(engine.slot==2);
    setup(); sim.deny_save=true; EXPECT(SWITCH(two),Z_VOLATILE); CHECK(engine.slot==2);
    media.owner=0; media.intent=1; job.owner--; EXPECT(SWITCH(two),Z_RESTORED); stock_ok();
    setup(); zsp_revoke(&engine); EXPECT(SWITCH(one),Z_RESTORED); stock_ok();
    setup(); EXPECT(SWITCH(one),Z_OK); unsigned reads=sim.opens;
    zsp_revoke(&engine); zsp_revoke(&engine); EXPECT(zsp_service(&engine,&port),Z_RESTORED);
    stock_ok(); CHECK(sim.opens==reads);
    setup(); atomic_store(&engine.gate,ZSP_REFS); uint64_t token;
    CHECK(!zsp_enter(&engine,&token));
    atomic_store(&engine.gate,1); zsp_revoke(&engine);
    EXPECT(zsp_service(&engine,&port),Z_ISOLATED); CHECK(sim.rom_writes==0);
    setup(); atomic_store(&engine.gate,ZSP_EPOCH); zsp_revoke(&engine);
    EXPECT(zsp_service(&engine,&port),Z_ISOLATED);
    CHECK(atomic_load(&engine.gate)==(ZSP_EPOCH|ZSP_CLOSED));
}

/* Force CAS races with a real second pthread. No mocks for C11 atomics. */
static _Atomic unsigned armed;
static void *peer_thread(void *arg) {
    unsigned id=*(unsigned*)arg;
    if (id==6) media.present=1;
    if (id==7) media.safe=1;
    if (id==8) media.format=2;
    if (id==9) media.generation++;
    zsp_revoke(&engine);
    return NULL;
}
void zsp_barrier(unsigned point) {
    unsigned current=point;
    if (!atomic_compare_exchange_strong(&armed,&current,0)) return;
    pthread_t peer;
    CHECK(!pthread_create(&peer,NULL,peer_thread,&point));
    CHECK(!pthread_join(peer,NULL));
}
static void test_cards(void) {
    setup(); media.low=1; EXPECT(SWITCH(one),Z_LOW);
    media.low=0;
    EXPECT(zsp_media_guard(&media,134),Z_CANCELED);
    struct zsp_media broken=media;
    broken.generation=0; EXPECT(zsp_media_guard(&broken,135),Z_CANCELED);
    broken.generation=UINT64_MAX; EXPECT(zsp_media_guard(&broken,135),Z_CANCELED);
    broken=media; broken.owner=2; EXPECT(zsp_media_guard(&broken,135),Z_CANCELED);
    broken=media; broken.present=7; EXPECT(zsp_media_guard(&broken,135),Z_CANCELED);
    for (unsigned event=0;event<9;event++) {
        setup(); EXPECT(SWITCH(two),Z_OK);
        switch (event) {
        case 0: media.present=1; break; /* owner pulled */
        case 1: media.safe=1; break;    /* SAFE.FLG on A */
        case 2: media.safe=2; break;    /* SAFE.FLAG on B */
        case 3: media.format=1; break;
        case 4: media.observe=2; break;
        case 5: media.mounted=2; break;
        case 6: media.fault=1; break;
        case 7: media.generation++; break;
        default: media.intent=3; break;
        }
        unsigned opens=sim.opens;
        EXPECT(SWITCH(one),Z_RESTORED); stock_ok(); CHECK(sim.opens==opens);
    }
    puts("dual media: owner removal, both SAFE, format, observe, mount, IO, generation, competing intent");
}
static void test_threads(void) {
    uint64_t token;
    setup(); atomic_store(&armed,1); zsp_revoke(&engine);
    CHECK((atomic_load(&engine.gate)&ZSP_EPOCH)==131072);
    for (unsigned i=2;i<=3;i++) {
        setup(); atomic_store(&armed,i); CHECK(!zsp_enter(&engine,&token));
        CHECK(!(atomic_load(&engine.gate)&ZSP_REFS));
    }
    for (unsigned i=4;i<=5;i++) {
        setup(); atomic_store(&armed,i); EXPECT(SWITCH(two),Z_RESTORED); stock_ok();
    }
    setup(); sim.deny=true; sim.revoke_approve=true; EXPECT(SWITCH(one),Z_RESTORED); stock_ok();
    for (unsigned i=6;i<=9;i++) {
        setup(); EXPECT(SWITCH(two),Z_OK);
        atomic_store(&armed,i);
        EXPECT(SWITCH(one),Z_RESTORED); CHECK(!atomic_load(&armed)); stock_ok();
        CHECK(sim.saves==1 && saved[4]==2);
    }
    puts("dual-slot pthread: eject while reading, peer SAFE while writing, format before CAS, replacement at save");
    puts("pthread barriers: revoke vs revoke/entry/snapshot/close/post-publish");
}
static void test_legacy_completion(void) {
    ZspLog log={0};
    zsp_note_legacy(&log,false,true);
    CHECK(!log.active);
    log.ready=1;
    zsp_note_legacy(&log,true,true);
    zsp_note_legacy(&log,false,false);
    CHECK(!log.active);
    log.revoked=1;
    zsp_note_legacy(&log,false,true);
    CHECK(!log.active);
    log.revoked=0;
    log.active=2;
    zsp_note_legacy(&log,false,true);
    CHECK(log.active==2);
    log.active=0;
    zsp_note_legacy(&log,false,true);
    CHECK(log.active==ZSP_LEGACY && !log.request && !log.publishes && !log.saves);
}
int main(void) {
    test_legacy_completion();
    full_n=input("build/card/FENESTRA/SUBJECT/S01.ZSP",pack,sizeof pack);
    lite_n=input("build/card/FENESTRA/SUBJECT/S02.ZSP",lite,sizeof lite);
    CHECK(input("build/card/FWEXT/PCNNP754.BIN",legacy,sizeof legacy)==sizeof legacy);
    CHECK(input("build/card/FURRYKON/ACTIVE.CFG",cfg,48)==48);
    size_t ctrl=ZSP_CONTROL_BYTES;
    printf("stage=%u work=%zu catalog=%zu engine=%zu control=%zu reserve=%zu\n",
           ZSP_STAGE,sizeof work,sizeof cat,sizeof engine,ctrl,65536-ctrl);
    CHECK(ctrl+1792+63<=65536);
#define RUN(f) do { f(); ++tests; } while(0)
    RUN(test_valid); RUN(test_headers); RUN(test_semantics); RUN(test_config);
    RUN(test_switch); RUN(test_faults); RUN(test_cards); RUN(test_threads);
    printf("PASS groups=%u result_checks=%u invariants=%u\n",tests,cases,checks);
    return 0;
}
