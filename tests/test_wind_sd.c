// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// Exercise the actual streaming SD wind observer (z5ii_wav_stream, 2 KiB temp
// Pool 0 buffer freed after validation, 0 B resident) + L-02 low-power retry.
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define Z5_DYNAMIC
#define Z5_DEV
#define HOST_TEST
#include "../port-z5ii/z5_power_status.h"
#include "../port-z5ii/v050/pool0_arbiter.h"
#include "../port-z5ii/v060/v060_runtime.h"
#include "../port-z5ii/v060/film_wind.h"
#include "../port-z5ii/v060/z5ii_wav_stream.h"

static struct { V060ExtraCfg extra_cfg; UnlocksRuntimeGate gate; } v60;
static struct { _Atomic unsigned revoked; } zsp_log;
static Pool0 pool0;
static _Atomic unsigned card_epoch;
static bool locked, live=true, drift, eject, bad_crc, low_after;
static int flag_rc=1;
static unsigned charge=11, reads, leases, peak_leases, n, free_bytes=P0_FLOOR+sizeof(Z5iiWavStream)+63+P0_RESERVE;
static uint8_t file[WIND_FILE];
static char z5_drive='B';
static void *guard;
static bool ticket(void) { return live && !zsp_log.revoked; }
static bool m3_lock(bool on) { assert(on && !locked); locked=true; return true; }
static void m3_unlock(bool on) { assert(on && locked); locked=false; }
static unsigned z5_pool_remaining(void) { return low_after && leases ? P0_FLOOR-1 : free_bytes; }
static bool power(void *cache,Z5PowerSnapshotV1 *s,Z5External *ext) {
    (void)cache;
    *ext=(Z5External){true,true};
    *s=(Z5PowerSnapshotV1){.abi=Z5_POWER_ABI,.bytes=sizeof *s,.valid=1,
        .battery_status=Z5_BATT_OK,.slot={{.valid=1,.charge_pct=charge}}};
    return true;
}
static const struct { bool (*read)(void *,Z5PowerSnapshotV1 *,Z5External *); void *cache; }
    m3_power={power,NULL};
static void *acquire(unsigned bytes,unsigned pool) {
    assert(locked && !leases && pool==0 && bytes==sizeof(Z5iiWavStream)+63 && pool0.owner==P0_WIND);
    leases++;
    if (leases>peak_leases) peak_leases=leases;
    return malloc(bytes);
}
static void release(void *ptr) {
    assert(leases==1 && !v60.gate.wind_trace);
    leases--;
    free(ptr);
}
static int host_wind_size(const char *path,uint64_t *out_sz) {
    assert(!strcmp(path,"B:\\FENESTRA\\EMULORA\\WIND.WAV"));
    *out_sz=n;
    return 0;
}
static int host_wind_read_at(const char *path,uint64_t pos,uint8_t *dst,uint32_t len,uint32_t *out_got) {
    assert(!strcmp(path,"B:\\FENESTRA\\EMULORA\\WIND.WAV") && locked && leases==1 && ticket());
    if (pos==0) reads++;
    if (pos>=n) { *out_got=0; return 0; }
    uint32_t avail=(uint32_t)(n-pos);
    if (avail>len) avail=len;
    memcpy(dst,file+pos,avail);
    *out_got=avail;
    if (pos+avail==n) {
        if (drift) card_epoch++;
        if (eject) live=false;
    }
    return 0;
}
#define Z5_POOL_ALLOC acquire
#define Z5_FREE release
#define FN(f,t) (f)
#define W(o) (assert((o)==0x6ac),&card_epoch)
static int load(void *ctx,void *g,const char *path,uint8_t *buf,unsigned cap,unsigned *actual) {
    assert(!ctx && !g && locked && ticket());
    reads++;
    if (!strcmp(path,"B:\\FENESTRA\\NO_WIND_AUDIO.FLG")) {
        assert(cap==1);
        return flag_rc;
    }
    if (!strcmp(path,"B:\\FENESTRA\\EMULORA\\WIND.CRC")) {
        unsigned crc=unlocks_crc32(file,n)^bad_crc;
        assert(cap==4);
        memcpy(buf,&crc,4);
        *actual=4;
        return 0;
    }
    assert(!"unexpected full-file load of WIND.WAV (must stream via z5ii_wav_stream)");
    return -1;
}
#include "../port-z5ii/v060/wind_observer.inc"

static void check(unsigned mode,unsigned expected,unsigned count,bool armed) {
    v60.extra_cfg.reserved_audio=mode;
    reads=0;
    wind_service();
    if (locked || reads!=count || wind_sd.reason!=expected)
        fprintf(stderr,"mode %u, reads %u/%u, reason %u/%u, locked %u\n",
            mode,reads,count,wind_sd.reason,expected,locked);
    assert(!locked && reads==count && wind_sd.reason==expected);
    assert(!!v60.gate.wind_trace==armed && !pool0.owner);
    assert(leases==0); /* Streaming buffer ALWAYS freed after validation -> 0 B resident! */
    uint64_t diag[13];
    v060_wind_diagnostics(diag);
    assert(!diag[8] && !diag[9]);
    assert(diag[10]==(expected==W_OK ? W_ORDER : expected));
    assert(diag[12]==(mode==WIND_CHECK && expected==W_OK ? n-44 : 0));
    if (mode==WIND_CHECK && expected==W_OK)
        assert(wind_sd.peak_abs<=Z5II_LIM_CEIL);
}
static void off(void) { check(WIND_OFF,W_DISABLED,0,false); }
int main(int argc,char **argv) {
    assert(argc==2);
    FILE *f=fopen(argv[1],"rb"); assert(f);
    n=fread(file,1,sizeof file,f); assert(n && file[22]==2 && fgetc(f)==EOF); fclose(f);
    unlocks_gate_init(&v60.gate);
    for (flag_rc=-1;flag_rc<=2;flag_rc++) {
        if (flag_rc==1) continue;
        check(WIND_TRACE,W_KILL,1,false);
        check(WIND_CHECK,W_KILL,1,false);
        off();
    }
    flag_rc=1;
    check(WIND_TRACE,W_OK,1,true);
    check(WIND_TRACE,W_OK,0,true);
    charge=10;
    check(WIND_CHECK,W_POWER,1,true);
    /* L-02: auto-retry once battery climbs above 10% floor without toggling mode OFF. */
    charge=11;
    check(WIND_CHECK,W_OK,4,true);
    off();
    free_bytes--;
    check(WIND_CHECK,W_PINNED,2,true); off();
    free_bytes++;
    low_after=true;
    check(WIND_CHECK,W_PINNED,2,true); off();
    low_after=false;
    bad_crc=true;
    check(WIND_CHECK,W_WAV,3,true); off();
    bad_crc=false;
    drift=true;
    check(WIND_CHECK,W_MEDIA,4,false); off();
    drift=false;
    eject=true;
    check(WIND_CHECK,W_DISABLED,3,false);
    eject=false;
    live=true;
    check(WIND_CHECK,W_OK,4,true);
    check(WIND_CHECK,W_OK,0,true);
    live=false;
    check(WIND_CHECK,W_DISABLED,0,false);
    live=true;
    flag_rc=0;
    check(WIND_CHECK,W_KILL,1,false);
    off();
    assert(peak_leases==1 && sizeof(Z5iiWavStream)<2600u);
    puts("PASS streaming SD wind observer: 0 B resident, L-02 power retry, CRC, mount, eject/wake, Pool 0");
    return 0;
}
