// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../port-z5ii/v060/film_wind.h"
#include "../port-z5ii/v060/v060_runtime.h"

static _Alignas(64) uint8_t slot[WIND_FILE];
static WindGate permit(void) {
    return (WindGate){.epoch=1,.shot=2,.percent=11,.attached=true,.awake=true,
        .emulora=true,.enabled=true,.single=true,.audio.apl=1};
}
static WindRequest request(void) {
    return (WindRequest){.generation=3,.close_us=2000100,.start_bound_us=5000,
        .epoch=1,.shot=2,.start_us=50,.end_us=2000050,.minimum_us=2000000,
        .shutter=W_MECHANICAL,.endpoint=W_REAR_SETTLED,
        .exclusive=true,.calibrated=true,.length=134400,.pcm=(uintptr_t)slot,.ack=1,.segment=2};
}
static void tests(void) {
    for (unsigned version=1; version<=3; version++)
        for (unsigned mode=0;mode<10;mode++) {
            V060ExtraCfg c={.magic=V060_EXTRA_MAGIC,.version=version,.pc_entry=1,.reserved_audio=mode};
            c.crc32=unlocks_crc32(&c,16);
            V060ExtraCfg bad=c; bad.reserved_audio^=1;
            assert(!v060_extra_decode(&bad));
            bool ok=v060_extra_decode(&c);
            assert(ok==(mode<=(version<3?8u:2u)));
            if (ok) assert(c.version==3 && c.pc_entry==(version==1?2:1) &&
                           c.reserved_audio==(version<3?0:mode));
        }
    WindGate g=permit();
    WindRequest r=request();
    WindOwner o={0};
    uint64_t t=r.close_us;
#define BLOCK(field,value,why) do { WindGate bad=g; bad.field=value; \
        assert(wind_begin(&o,&bad,&r,t)==why && o.phase==W_IDLE); } while (0)
    BLOCK(silent,true,W_MODE); BLOCK(video,true,W_MODE); BLOCK(single,false,W_MODE);
    BLOCK(playback,true,W_MODE); BLOCK(kill,true,W_KILL); BLOCK(awake,false,W_MEDIA);
    BLOCK(attached,false,W_MEDIA); BLOCK(safe,true,W_DISABLED); BLOCK(emulora,false,W_DISABLED);
    BLOCK(enabled,false,W_DISABLED); BLOCK(percent,10,W_POWER); BLOCK(percent,101,W_POWER);
    BLOCK(audio.manager,1,W_AUDIO); BLOCK(audio.d8,1,W_AUDIO); BLOCK(audio.voice,1,W_AUDIO);
    for (unsigned a=0;a<=7;a++) if (a!=1) BLOCK(audio.apl,a,W_AUDIO);
#undef BLOCK
    for (unsigned shutter=0;shutter<=W_ELECTRONIC;shutter++) {
        for (unsigned source=0;source<=W_READOUT_DONE;source++) {
            WindOwner test={0};
            WindRequest trial=r;
            trial.shutter=shutter; trial.endpoint=source;
            bool ok=(shutter==W_ELECTRONIC && source==W_READOUT_DONE) ||
                    ((shutter==W_MECHANICAL || shutter==W_EFCS) && source==W_REAR_SETTLED);
            assert(wind_begin(&test,&g,&trial,t)==(ok ? W_OK : W_UNCALIBRATED));
        }
    }
    for (unsigned i=0;i<5;i++) {
        WindRequest bad=r;
        if (i==0) bad.end_us--;
        if (i==1) bad.epoch++;
        if (i==2) bad.shot++;
        if (i==3) bad.close_us=bad.end_us-1;
        if (i==4) bad.errors=0x80000;
        assert(wind_begin(&o,&g,&bad,t)==(i==4 ? W_ERROR : W_ORDER));
    }
    r.calibrated=false;
    assert(wind_begin(&o,&g,&r,t)==W_UNCALIBRATED);
    r.calibrated=true; r.exclusive=false;
    assert(wind_begin(&o,&g,&r,t)==W_NO_PRIORITY);
    r.exclusive=true;
    assert(wind_begin(&o,&g,&r,t-1)==W_LATE && wind_begin(&o,&g,&r,t+35001)==W_LATE);
    for (unsigned reason=0;reason<7;reason++) {
        o=(WindOwner){0};g=permit();
        assert(wind_begin(&o,&g,&r,t)==W_OK);
        for (unsigned j=0;j<3;j++) {
            const unsigned order[]={W_CFG,W_DESC,W_START_APL};
            WindMessage *m=wind_pending(&o,&g,t);
            assert(m && m->id==order[j] && m->cookie==r.generation && !wind_pending(&o,&g,t));
            assert(!wind_reply(&o,1,m->id,true,t) && !wind_reply(&o,3,W_STOP,true,t));
            assert(wind_reply(&o,3,m->id,true,t+10));
            assert(!wind_reply(&o,3,m->id,true,t+11));
            g.audio.apl=j==2 ? 3 : 2;
        }
        assert(o.phase==W_PLAY);
        assert(!wind_segment(&o,2,r.pcm,r.length) && !wind_segment(&o,3,r.pcm+64,r.length));
        if (reason==0) assert(wind_segment(&o,3,r.pcm,r.length));
        if (reason==1) g.shot++;
        if (reason==2) g.attached=false;
        if (reason==3) g.epoch++;
        if (reason==4) g.kill=true;
        if (reason==5) g.audio.d8=1;
        if (reason==6) g.video=true;
        WindMessage *stop=wind_pending(&o,&g,t+10000);
        assert(stop && stop->id==W_STOP && !wind_cancel(&o,3));
        g=permit();g.shot++;
        WindRequest newer=r;newer.generation++;newer.shot=g.shot;
        for (unsigned i=0;i<1000;i++) {
            assert(!wind_pending(&o,&g,t+100000+i));
            assert(wind_begin(&o,&g,&newer,t)==W_PINNED);
            assert(!wind_retire(&o,3,31) && o.pcm==r.pcm && o.phase==W_STOPPING);
        }
        assert(wind_reply(&o,3,W_STOP,true,t+900000) && o.phase==W_HOLD);
        for (unsigned mask=0;mask<=32;mask++) if (mask!=31) assert(!wind_retire(&o,3,mask));
        assert(!wind_retire(&o,4,31) && wind_retire(&o,3,31));
        assert(wind_begin(&o,&g,&r,t)==W_PINNED);
        assert(wind_begin(&o,&g,&newer,t)==W_OK);
        assert(!wind_reply(&o,3,W_STOP,true,t+10));
    }
    o=(WindOwner){0};g=permit();
    assert(!wind_begin(&o,&g,&r,t));
    g.audio.d8=1;
    assert(!wind_pending(&o,&g,t) && o.phase==W_IDLE);
    g=permit();o=(WindOwner){0};
    assert(!wind_begin(&o,&g,&r,t) && wind_pending(&o,&g,t));
    g.attached=false;
    assert(!wind_pending(&o,&g,t) && o.cancel);
    assert(wind_reply(&o,3,W_CFG,true,t+1));
    g.audio.apl=2;
    assert(wind_pending(&o,&g,t+2)->id==W_STOP);
    assert(wind_reply(&o,3,W_STOP,false,t+3) && !wind_retire(&o,3,31));
    uint64_t stamps[W_MARKS];
    WindTrace trace={.us={1,100,2000100,110,2000200,2000300,2000400,2000500},
                     .state=7,.apl=1};
    assert(wind_candidate(&trace,stamps)==W_UNCALIBRATED);
    trace.errors=8;
    assert(wind_candidate(&trace,stamps)==W_ERROR);
    trace.errors=0;trace.us[W_B]=0;
    assert(wind_candidate(&trace,stamps)==W_ORDER);
    puts("PASS KV60 migration, bypass matrix, 2 s, reshot, eject, stale ACK, lost 114, one STOP and fence");
}

int main(int argc,char **argv) {
    tests();
    assert(argc>=2);
    for (int i=1;i<argc;i++) {
        FILE *f=fopen(argv[i],"rb"); assert(f);
        unsigned n=(unsigned)fread(slot,1,sizeof slot,f);
        assert(fgetc(f)==EOF);fclose(f);
        unsigned crc=unlocks_crc32(slot,n),channels=slot[22];
        assert(!wind_decode(slot,n,crc^1,1,1) && !wind_decode(slot,n,crc,1,2));
        assert(!wind_decode(slot,n-1,crc,1,1) && !wind_decode(slot,WIND_FILE+1,crc,1,1));
        for (unsigned j=0;j<44;j++) {
            slot[j]^=1;
            assert(!wind_decode(slot,n,unlocks_crc32(slot,n),1,1));
            slot[j]^=1;
        }
        unsigned bytes=wind_decode(slot,n,crc,1,1);
        assert(bytes==(n-44)*2/channels);
        for (unsigned k=0;k<bytes;k+=2) {
            int16_t sample;memcpy(&sample,slot+k,2);
            assert(sample>=-8192 && sample<=8191);
            if (channels==1 && !(k&3)) assert(!memcmp(slot+k,slot+k+2,2));
        }
        printf("PASS %u channels, %u PCM bytes\n",channels,bytes);
    }
    return 0;
}
