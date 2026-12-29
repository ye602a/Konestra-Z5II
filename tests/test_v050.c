// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "zsp/zsp_catalog.h"
#include "v050/routes.h"

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr,"%s:%d %s\n",__FILE__,__LINE__,#expr); exit(2); } } while (0)

static struct zsp_work work;
static struct zsp_base ref;
static _Alignas(64) uint8_t window[65536];
static uint8_t model[ZSP_MODEL], rank[ZSP_RANK], out[ZSP_MODEL];
static unsigned offset,short_at,reject;
static bool read_file(void *ctx,uint8_t *dst,unsigned n) {
    CHECK(n && n<=4096);
    if (short_at && (unsigned)ftell(ctx)>=short_at) return false;
    return fread(dst,1,n,ctx)==n;
}
static bool stage(unsigned pos,const uint8_t *data,unsigned n) {
    CHECK(data==window && pos==offset && n && n<=sizeof window && pos+n<=ZSP_MODEL);
    if (reject && pos==reject) return false;
    memcpy(out+pos,data,n);
    offset+=n;
    return true;
}
static void test(const char *path,enum zsp_result expected) {
    FILE *f=fopen(path,"rb");
    CHECK(f && !fseek(f,0,SEEK_END));
    long len=ftell(f);
    CHECK(len>0 && !fseek(f,0,SEEK_SET));
    struct zsp_reader reader={f,(uint64_t)len,read_file};
    offset=0;
    work.data.stage=window;
    work.data.chunk=stage;
    enum zsp_result result=zsp_read(&work,&ref,&reader,false);
    if (result!=expected) fprintf(stderr,"%s got %d expected %d\n",path,result,expected);
    CHECK(result==expected);
    if (!expected) {
        uint8_t hash[32];
        zsp_sha(out,sizeof out,hash);
        CHECK(offset==ZSP_MODEL && !memcmp(hash,work.data.digest,32) && ftell(f)==len);
        CHECK(!fseek(f,-ZSP_MODEL,SEEK_END));
        for (unsigned i=0;i<ZSP_MODEL;i++) CHECK(fgetc(f)==out[i]);
    }
    CHECK(zsp_read(&work,&ref,&reader,true)==Z_DENIED);
    CHECK(!fclose(f));
}
int main(void) {
    ref=(struct zsp_base){model,rank};
    FILE *f=fopen("refs","rb");
    CHECK(f && fread(model,1,sizeof model,f)==sizeof model &&
          fread(rank,1,sizeof rank,f)==sizeof rank && !fclose(f));
    test("basic",Z_OK);
    test("rich",Z_OK);
    test("fixed",Z_GRAPH);
    test("fixed-last",Z_GRAPH);
    test("nan",Z_FP16);
    test("inf",Z_FP16);
    test("neg-inf",Z_FP16);
    test("subnormal",Z_FP16);
    test("utf8",Z_TEXT);
    test("tag",Z_FORMAT);
    test("magic",Z_FORMAT);
    test("crc",Z_CRC);
    test("sha",Z_SHA);
    test("cut",Z_FORMAT);
    reject=65536;
    test("basic",Z_CANCELED);
    reject=0;
    short_at=131072;
    test("basic",Z_IO);
    uint8_t m[36];
    CHECK(!v050_matrix(m,45,1920,1080) && !v050_matrix(m,90,32768,1080));
    CHECK(!v050_matrix(m,0,0,1080) && v050_matrix(m,90,1920,1080));
    CHECK(m[5]==1 && m[12]==255 && m[13]==255 && m[24]==4 && m[25]==56 && m[32]==64);
    CHECK(v050_angle((const uint8_t *)"270\n",4)==270);
    CHECK(v050_angle((const uint8_t *)"90\0",3)==UINT32_MAX);
    CHECK(v050_angle((const uint8_t *)" 0",2)==UINT32_MAX);
    CHECK(v050_angle((const uint8_t *)"0",1)==0);
    CHECK(v050_angle((const uint8_t *)"180",3)==180);
    CHECK(v050_angle(NULL,0)==UINT32_MAX);
    puts("v050 sanitized stream and configuration passed");
    return 0;
}
