// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "m2_dispatch.h"
#ifndef ARM_TEST
#include <stdio.h>
#include "internal/nvm_virtual_codec.h"
#endif

#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)
static unsigned removed, blank, error;
static bool same_path(const char *a,const char *b) {
    while (*a && *a==*b) { ++a; ++b; }
    return *a==*b;
}
static int stat_entry(void *ctx,const char *path,uint64_t *token) {
    (void)ctx;
    if (error==1) return -1;
    if (blank || same_path(path,"A:\\SAFE.FLG") || same_path(path,"A:\\SAFE.FLAG")) return 1;
    *token=42;
    return 0;
}
static int list(void *ctx,const char *path,uint32_t *cursor,z5_dirent *entry) {
    (void)ctx;
    static const z5_dirent root[]={{"FENESTRA",Z5_DIR},{"FWEXT",Z5_DIR},{"FURRYKON",Z5_DIR},
        {"SAPPLED.BIN",Z5_FILE},{"DCIM",Z5_DIR},{"MISC",Z5_DIR},{"PRIVATE",Z5_DIR}};
    if (same_path(path,"A:\\")) {
        if (*cursor>=sizeof root/sizeof *root) return 1;
        *entry=root[(*cursor)++];
        return 0;
    }
    if (!same_path(path,"A:\\DCIM") && !same_path(path,"A:\\MISC")) return -1;
    if ((*cursor)++) return 1;
    *entry=(z5_dirent){error==2 ? ".." : "TEST",Z5_FILE};
    return 0;
}
static int remove_entry(void *ctx,const char *path) {
    (void)ctx;
    if (error==3) return -1;
    if (same_path(path,"A:\\DCIM\\TEST")) removed|=1;
    else if (same_path(path,"A:\\MISC\\TEST")) removed|=2;
    else return -1;
    return 0;
}
static const z5_format_vfs fs={.list=list,.stat=stat_entry,.remove_file=remove_entry,.remove_dir=remove_entry};
static uint8_t source[Z5_VNVM_MAX], dest[Z5_VNVM_MAX], memory[2][Z5_VNVM_TOTAL];
_Alignas(8) static uint8_t records[2][Z5_VNVM_MAX+Z5_FNVM_HEADER];
static z5_vnvm stores[2];
static z5_schema desc;
static bool allowed(uintptr_t ptr,uint32_t bytes,bool write) {
    if (ptr==(uintptr_t)&desc) return !write && bytes==12;
    return ptr==(uintptr_t)(write ? dest : source) && bytes<=sizeof source;
}
static int init(unsigned index) {
    z5_buffer buffers[10];
    uint8_t target[32]={0};
    unsigned pos=0;
    for (unsigned i=0;i<10;++i) {
        buffers[i]=(z5_buffer){memory[index]+pos,z5_vnvm_specs[i].bytes};
        pos+=buffers[i].capacity;
    }
    if (pos!=Z5_VNVM_TOTAL) return 1;
    return z5_vnvm_latch(&stores[index],buffers,10,target);
}
int exercise(void) {
    for (unsigned op=FORMAT;op<=FORMAT_MBR;++op) {
        removed=error=0;
        blank=1;
        CHECK(dispatch_format(op,'A',&fs)==-1 && !removed);
        blank=0;
        CHECK(dispatch_format(op,'B',&fs)==-1 && !removed);
        for (error=1;error<=3;++error) CHECK(dispatch_format(op,'A',&fs)==1 && !removed);
        error=0;
        CHECK(dispatch_format(op,'A',&fs)==0 && removed==3);
    }
    CHECK(!init(0) && !init(1));
    z5_vnvm *v=&stores[0], *reboot=&stores[1];
    CHECK(dispatch_block(v,WRITE_BLOCK,8,0,0,1,allowed)==-1);
    for (unsigned i=0;i<10;++i) {
        unsigned id=z5_vnvm_specs[i].id, n=z5_vnvm_specs[i].bytes;
        source[0]=(uint8_t)id;
        source[n-1]=(uint8_t)(id+1);
        CHECK(dispatch_block(v,READ_BLOCK,id,(uintptr_t)dest,n,1,allowed)==-1);
        CHECK(dispatch_block(v,WRITE_BLOCK,id,1,n,1,allowed)==0);
        CHECK(dispatch_block(v,WRITE_BLOCK,id,(uintptr_t)source,n-1,1,allowed)==0);
        CHECK(dispatch_block(v,WRITE_BLOCK,id,(uintptr_t)source,n,1,allowed)==1);
        desc=(z5_schema){dest,n};
        CHECK(dispatch_block(v,READ_SCHEMA,id,(uintptr_t)&desc,0,1,allowed)==1);
        CHECK(dest[0]==id && dest[n-1]==id+1);
        z5_flush a,b;
        z5_buffer zero={records[0],sizeof records[0]}, one={records[1],sizeof records[1]};
        CHECK(z5_vnvm_begin_flush(v,id,300,false,zero,&a)==0);
        CHECK(z5_vnvm_begin_flush(v,id,301,false,zero,&a)==1 && a.slot==0);
        CHECK(z5_vnvm_finish_flush(v,&a,true));
        desc=(z5_schema){source,n};
        source[0]=0;
        CHECK(dispatch_block(v,WRITE_SCHEMA,id,(uintptr_t)&desc,0,302,allowed)==1);
        CHECK(z5_vnvm_begin_flush(v,id,302,true,one,&b)==1 && b.slot==1);
        CHECK(z5_vnvm_finish_flush(v,&b,false) && v->blocks[i].dirty);
#ifndef ARM_TEST
        FxNvmRecordHeader *h=(FxNvmRecordHeader *)(void *)zero.data;
        CHECK(fxi_nvm_validate_header(h,id,n,v->target)==FX_OK);
        CHECK(h->crc32==fx_nvm_virtual_crc32(h,zero.data+72,n));
        fxi_nvm_encode_header(h,id,3,0,v->target,zero.data+72,n);
#endif
        one.data[b.bytes-1]^=1;
        CHECK(z5_vnvm_restore(reboot,id,(z5_record){zero.data,a.bytes},(z5_record){one.data,b.bytes})==0);
        dest[0]=0;
        CHECK(dispatch_block(reboot,READ_BLOCK,id,(uintptr_t)dest,n,1,allowed)==1 && dest[0]==id);
        CHECK(dispatch_block(reboot,ERASE_BLOCK,id,0,0,303,allowed)==1);
        CHECK(dispatch_block(reboot,READ_BLOCK,id,(uintptr_t)dest,n,1,allowed)==0 && dest[0]==id);
    }
    return 0;
}
#ifdef ARM_TEST
int route(uintptr_t a,uintptr_t b,uint32_t c,uintptr_t spare,unsigned op) {
    (void)spare;
    if (op<=FORMAT_MBR) {
        removed=0;
        int r=dispatch_format(op,(char)a,&fs);
        return r==0 && removed!=3 ? 1 : r;
    }
    return dispatch_block(&stores[0],op,(uint32_t)a,b,c,400,allowed);
}
#else
int main(void) {
    int rc=exercise();
    if (rc) fprintf(stderr,"guard check failed at %d\n",rc);
    return rc!=0;
}
#endif
