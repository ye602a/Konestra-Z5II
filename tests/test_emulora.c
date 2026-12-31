// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "v050/emulora_2a.h"
#define CHECK(e) do { if (!(e)) { fprintf(stderr,"%d %s\n",__LINE__,#e); abort(); } } while (0)
static uint32_t crc(const uint8_t *s,unsigned n) {
    uint32_t v=~0u;
    for (unsigned i=0;i<n;i++) {
        v^=s[i];
        for (unsigned b=0;b<8;b++) v=(v>>1)^((v&1u) ? 0xedb88320u:0);
    }
    return ~v;
}
static void config(void) {
    for (unsigned i=0;i<16;i++) for (unsigned s=0;s<6;s++)
        for (unsigned t=0;t<4;t++) for (unsigned w=0;w<5;w++) for (unsigned b=0;b<2;b++) {
            EmuOptions o={i,s,t,w,b};
            EmuConfig c=em_encode(o,31,23,crc);
#ifdef Z5_V060
            EmuOptions read=em_unpack_wire(c.options);
            o.index+=16;
            CHECK(em_unpack(em_pack(o)).index==i+16);
#else
            EmuOptions read=em_unpack(c.options);
#endif
            CHECK(em_config_ok(&c,24,crc) && c.flags==6 && c.name_crc==23);
            CHECK(read.index==i && read.step==s && read.tone==t && read.warmth==w && read.bind==b);
        }
    EmuConfig c=em_encode((EmuOptions){0},4,42,crc);
    CHECK(!em_config_ok(&c,23,crc) && !em_config_ok(&c,25,crc));
    for (unsigned bit=0;bit<8*sizeof c;bit++) {
        EmuConfig d=c;
        ((unsigned char *)&d)[bit/8]^=1<<(bit%8);
        CHECK(!em_config_ok(&d,24,crc));
    }
    for (unsigned i=0;i<6;i++) {
        EmuConfig d=c;
        if (!i) d.magic++;
        if (i==1) d.version++;
        if (i==2) d.flags|=1;
        if (i==3) d.options|=6<<4;
        if (i==4) d.options|=5<<9;
        if (i==5) d.options|=1<<13;
        d.crc=crc((const uint8_t *)&d,20);
        CHECK(!em_config_ok(&d,24,crc));
    }
    puts("EM52 3840 roundtrips, 192 bit faults, 2 size and 6 valid-CRC semantic faults");
}
int main(void) {
    config();
    for (unsigned i=0;i<9;i++) {
        uintptr_t a=0xa0495412cull+0x248*i;
        CHECK(em_slot(a)==i+1 && !em_slot(a+1) && !em_slot(a-1));
    }
    CHECK(!em_slot(0) && !em_slot(UINTPTR_MAX) && !em_slot(0xa0495412cull+9*0x248));
    CHECK(em_signed(4096,4096)==-4096 && em_signed(8191,4096)==-1);
    CHECK(em_signed(1023,512)==-1 && em_signed(512,512)==-512);
    CHECK(em_signed_mix(8191,1,4096,50)==0 && em_signed_mix(1023,1,512,50)==0);
    UxTable a={.control=129},b={.control=129},out;
    for (unsigned i=0;i<9;i++) { a.matrix[i]=i%2 ? 4095:4096; b.matrix[i]=i%2 ? 4096:4095; }
    for (unsigned i=0;i<6;i++) for (unsigned j=0;j<32;j++) {
        a.h[i][j]=j%2 ? 511:1023;
        b.h[i][j]=j%2 ? 512:1;
    }
    for (unsigned c=0;c<3;c++) for (unsigned j=0;j<=64;j++) {
        a.rgb[c][j]=j*4095/64;
        b.rgb[c][j]=c==0 ? 0:c==1 ? 4095:j*4095/64;
    }
    for (unsigned s=0;s<=100;s++) for (unsigned t=0;t<4;t++) for (int w=-2;w<=2;w++) {
        em_synth(&out,&a,&b,s,t,w);
        CHECK(ux_valid_table(&out) && out.control==129);
        if (!s) CHECK(!memcmp(&out,&a,sizeof a));
        for (unsigned c=0;c<3;c++) for (unsigned j=1;j<65;j++)
            CHECK(out.rgb[c][j]>out.rgb[c][j-1] && out.rgb[c][j]<=4095);
#ifndef Z5_V060
        CHECK(out.h[0][0]==(unsigned)(em_mix(-1,1,(int)s)&1023));
#endif
        CHECK(out.matrix[0]==(unsigned)(em_mix(-4096,4095,(int)s)&8191));
        b.control=0;
        em_synth(&out,&a,&b,s,t,w);
        CHECK(!memcmp(&out,&a,20));
        b.control=129;
    }
#ifdef Z5_V060
    memset(&b,0,sizeof b);
    for (unsigned c=0;c<3;c++) for (unsigned j=0;j<=64;j++)
        b.rgb[c][j]=j==64 ? 4095:64*j;
    for (unsigned t=0;t<4;t++) for (int w=-2;w<=2;w++) {
        em_synth(&out,&a,&b,100,t,w);
        for (unsigned r=0;r<4;r++) for (unsigned j=0;j<32;j++) CHECK(!out.h[r][j]);
        for (unsigned c=0;c<3;c++) CHECK(!out.rgb[c][0] && out.rgb[c][64]==4095);
    }
    CHECK(em_eval(b.rgb[0],4095)==4095);
#else
    CHECK(em_curve(0,0,1,0)>0 && em_curve(0,0,2,0)>em_curve(0,0,1,0));
#endif
    CHECK(em_curve(1000,0,3,0)<1000 && em_curve(3000,2,3,0)>3000);
    CHECK(em_curve(2048,0,0,2)>2048 && em_curve(2048,2,0,2)<2048);
    for (unsigned i=0;i<5;i++) CHECK((em_warmth(i)==(int[]){0,1,2,-1,-2}[i]));
    puts("C1-C9 exact and 21 rejects, 4040 syntheses, 0% identity, strict RGB, signed M13/H10");
}
