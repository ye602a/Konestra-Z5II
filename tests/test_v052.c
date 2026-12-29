// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "v052/af.h"
#include "v052/switch.h"

static uint8_t rom[ZSP_MODEL],rank[ZSP_RANK],stage[1588736],file[ZSP_MAX],reference[ZSP_MODEL];
typedef struct { unsigned at,size; } Reader;
static bool take(void *ptr,uint8_t *dst,unsigned n) {
    Reader *r=ptr;
    if (r->at+n>r->size) return false;
    memcpy(dst,file+r->at,n); r->at+=n; return true;
}
static struct zsp_work work;
static int read_slot(unsigned n,bool full) {
    Reader r={0,n};
    struct zsp_base base={rom,rank};
    struct zsp_reader input={&r,n,take};
    memset(&work,0,sizeof work);
    work.data.stage=stage;
    work.data.full=full;
    int rc=zsp_read(&work,&base,&input,false);
    if (!rc) assert(r.at==n);
    return rc;
}
static unsigned load_file(const char *name,uint8_t *dst,size_t cap,long offset) {
    FILE *f=fopen(name,"rb");
    assert(f && !fseek(f,offset,SEEK_SET));
    unsigned bytes=(unsigned)fread(dst,1,cap,f);
    assert(!ferror(f) && !fclose(f));
    return bytes;
}
static void put(unsigned off,uint32_t n) { memcpy(file+off,&n,4); }
static void recalc(unsigned size) {
    put(12,zsp_crc(file+256,size-256));
    put(252,zsp_crc(file,252));
}
static void parser(char **v) {
    assert(load_file(v[1],rom,sizeof rom,0x25f00b0)==sizeof rom);
    assert(load_file(v[1],rank,sizeof rank,0x1f7e3ac)==sizeof rank);
    assert(load_file(v[2],reference,sizeof reference,176)==sizeof reference);
    assert(zsp_crc(reference,sizeof reference)==0x2ad63642);
    AfSubject a;
    for (int k=3;k<=4;k++) {
        unsigned size=load_file(v[k],file,sizeof file,0);
        assert(!read_slot(size,false) && !read_slot(size,true));
        assert(!memcmp(stage,reference,sizeof reference));
        assert(work.candidate.body_crc==0x2ad63642);
        assert(af_subject(&a,&work.candidate,9,1,3) && a.advanced);
        assert(!strcmp(a.package.runtime,"bh-02d") && !strcmp(a.models[1].format,"rank-table-v1"));
        assert(a.models[1].bytes==48068 && !a.models[1].height && !a.models[1].width);
        a.models[1].width=a.models[1].height=8;
        assert(!af_package_ok(&a));
        a.models[1].width=a.models[1].height=0;
        a.models[1].format="executable";
        assert(!af_package_ok(&a));
        assert(af_subject(&a,&work.candidate,10,0,2) && !a.advanced && !strcmp(a.package.runtime,"basic"));
        assert(read_slot(size+1,true) && read_slot(size-1,true));
        file[size-1]^=1;
        assert(read_slot(size,true));
        if (k==4) continue;
        file[size-1]^=1;
        assert(zsp_crc(file+256,size-256)==0x59fe7bc6);
        uint8_t original[24];
        memcpy(original,file+52,sizeof original);
        for (unsigned i=0;i<12;i++) { file[52+2*i]=0x2d; file[53+2*i]=0x4e; }
        recalc(size);
        assert(read_slot(size,true)==Z_TEXT);
        memcpy(file+52,original,sizeof original);
        put(16,0x12345678); recalc(size);
        assert(!read_slot(size,true) && af_subject(&a,&work.candidate,11,0,1) && !a.advanced);
        put(16,0x6fd05601); put(24,0); recalc(size);
        assert(!read_slot(size,true) && af_subject(&a,&work.candidate,12,0,1) && !a.advanced);
        put(24,0x280d0); file[256]^=1; recalc(size);
        assert(!read_slot(size,true) && af_subject(&a,&work.candidate,13,0,1) && a.advanced);
        file[262]^=1; recalc(size); assert(read_slot(size,true)==Z_GRAPH);
        file[262]^=1; file[256]=1; file[257]=0x7e; recalc(size);
        assert(read_slot(size,true)==Z_FP16);
        file[257]=0; recalc(size); assert(read_slot(size,true)==Z_FP16);
        file[23]=1; recalc(size); assert(read_slot(size,true)==Z_FORMAT);
        file[23]=0; assert(read_slot(size,true)==Z_CRC);
    }
    assert(load_file(v[5],file,ZSP_RANK+1,0)==ZSP_RANK && v052_rank_valid(file,rank));
    file[0]^=1; assert(!v052_rank_valid(file,rank));
    file[0]^=1; put(24,0x7f800000); assert(!v052_rank_valid(file,rank));
    if (v[6]) {
        unsigned n=load_file(v[6],file,sizeof file,0);
        assert(!read_slot(n,true) && !memcmp(stage,reference,ZSP_MODEL));
    }
    puts("PASS ZSP2/KSP1/legacy, V4.1 ROM reconstruction, frozen padding, FP16, RANK, binding");
}
static void config(void) {
    for (unsigned i=0;i<=8;i++) for (unsigned j=0;j<4;j++) {
        uint8_t data[16];
        unsigned slot,flags;
        af_encode(data,i,j);
        assert(af_decode(data,16,&slot,&flags) && slot==i && flags==j);
        assert(!af_decode(data,15,&slot,&flags));
        for (unsigned k=0;k<16;k++) {
            data[k]^=1;
            assert(!af_decode(data,16,&slot,&flags));
            data[k]^=1;
        }
    }
    BhProbe p={0};
    BhWire wire;
    assert(bh_begin(&p,1,true));
    for (unsigned i=BHP_ENTRY;i<=BHP_GATE_MISS;i++) bh_tick(&p,i);
    assert(bh_read(&p,&wire) && wire.tag==0x31504842 && wire.active && wire.count==30);
    for (unsigned i=BHP_ENTRY;i<=BHP_GATE_MISS;i++) assert(wire.counts[i]==1);
    p.seq=3; assert(!bh_read(&p,&wire)); p.seq=4;
    assert(bh_begin(&p,2,false)); bh_tick(&p,BHP_HOLD);
    assert(bh_read(&p,&wire) && !wire.active && !wire.counts[BHP_HOLD]);
    puts("PASS AFC1 all slots/options, CRC and size errors, BHP1 seqlock and generation");
}
int main(int argc,char **argv) {
    assert(argc==6 || argc==7);
    parser(argv);
    config();
    return 0;
}
