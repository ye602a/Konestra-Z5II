// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// Exercise the actual card supervisor with in-memory storage and power.
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define Z5_DYNAMIC
#define Z5_DEV
#include "../port-z5ii/z5_power_status.h"
#include "../port-z5ii/v050/pool0_arbiter.h"
#include "../port-z5ii/v060/v060_runtime.h"
#include "../port-z5ii/v060/film_wind.h"

static struct { V060ExtraCfg extra_cfg; UnlocksRuntimeGate gate; } v60;
static struct { _Atomic unsigned revoked; } zsp_log;
static Pool0 pool0;
static _Atomic unsigned card_epoch;
static bool locked, live=true, drift, eject, bad_crc, low_after;
static int flag_rc=1;
static unsigned charge=11, reads, leases, n, free_bytes=P0_FLOOR+WIND_FILE+63+P0_RESERVE;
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
    assert(locked && !leases && pool==0 && bytes==WIND_FILE+63 && pool0.owner==P0_WIND);
    leases++;
    return malloc(bytes);
}
static void release(void *ptr) {
    assert(leases==1 && !v60.gate.wind_trace);
    leases--;
    free(ptr);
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
    assert(!strcmp(path,"B:\\FENESTRA\\EMULORA\\WIND.WAV") && cap>=n && leases==1);
    memcpy(buf,file,n);
    *actual=n;
    if (drift) card_epoch++;
    if (eject) live=false;
    return 0;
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
    uint64_t diag[13];
    v060_wind_diagnostics(diag);
    assert(!diag[8] && !diag[9]);
    assert(diag[10]==(expected==W_OK ? W_ORDER : expected));
    assert(leases==(mode==WIND_CHECK && expected==W_OK));
    assert(diag[12]==(leases ? n-44 : 0));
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
    check(WIND_CHECK,W_POWER,1,true); off();
    charge=11;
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
    check(WIND_CHECK,W_MEDIA,3,false); off();
    drift=false;
    eject=true;
    check(WIND_CHECK,W_DISABLED,3,false);
    eject=false;
    live=true;
    check(WIND_CHECK,W_OK,3,true);
    check(WIND_CHECK,W_OK,0,true);
    live=false;
    check(WIND_CHECK,W_DISABLED,0,false);
    live=true;
    flag_rc=0;
    check(WIND_CHECK,W_KILL,1,false);
    off();
    puts("PASS actual SD observer: NO_WIND_AUDIO.FLG, I/O error, CRC, mount, eject/wake, power, Pool 0 and teardown");
    return 0;
}
