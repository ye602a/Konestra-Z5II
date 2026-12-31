// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "film_wind.h"

// Resident for this boot, including late marks after the gate is withdrawn.
// There is deliberately no AUDIOAPL submit capability in the card profiles.
static WindTrace wind_log;
static struct {
    void *raw;
    unsigned mode;
    _Atomic unsigned reason, bytes;
    _Atomic uint64_t armed;
} wind_sd;

static void wind_disarm(void) {
    atomic_store(&v60.gate.wind_trace,0);
    wind_sd.armed=0;
    wind_sd.mode=WIND_OFF;
    wind_sd.reason=W_DISABLED;
    wind_sd.bytes=0;
    // This observation-only lease never leaves the supervisor. No IRQ,
    // worker or APL message has been given the address.
    if (wind_sd.raw) {
        FN(Z5_FREE,void (*)(void *))(wind_sd.raw);
        wind_sd.raw=NULL;
    }
}

static unsigned wind_percent(void) {
    Z5PowerSnapshotV1 s;
    Z5External ext;
    if (!m3_power.read(m3_power.cache,&s,&ext) || s.abi!=Z5_POWER_ABI ||
        s.bytes!=sizeof s || s.valid!=1 || s.battery_status!=Z5_BATT_OK ||
        s.active_slot>=(s.grip_attached==1 ? 3 : 1) || !s.slot[s.active_slot].valid)
        return 0;
    return s.slot[s.active_slot].charge_pct;
}

// Card mutex held. Do not treat an I/O failure as proof that the flag is absent.
static enum WindWhy wind_prepare(unsigned mode) {
    char flag[]="A:\\FENESTRA\\NO_WIND_AUDIO.FLG";
    char path[]="A:\\FENESTRA\\EMULORA\\WIND.WAV";
    char check[]="A:\\FENESTRA\\EMULORA\\WIND.CRC";
    flag[0]=path[0]=check[0]=z5_drive;
    unsigned epoch=atomic_load(W(0x6ac)),n=0,crc=0;
    uint8_t flag_byte;
    if (!ticket() || load(NULL,guard,flag,&flag_byte,1,&n)!=1) return W_KILL;
    if (mode==WIND_TRACE) return W_OK;
    unsigned battery=wind_percent();
    if (battery<=10 || battery>100) return W_POWER;
    if (!ticket() || load(NULL,guard,check,(uint8_t *)&crc,sizeof crc,&n) || n!=4) return W_WAV;
    enum { need=WIND_FILE+63 };
    if (!ticket() || z5_pool_remaining()<P0_FLOOR+need+P0_RESERVE ||
        !pool0_claim(&pool0,P0_IDLE,P0_WIND)) return W_PINNED;
    wind_sd.raw=FN(Z5_POOL_ALLOC,void *(*)(unsigned,unsigned))(need,0);
    bool ok=wind_sd.raw && z5_pool_remaining()>=P0_FLOOR;
    if (!pool0_claim(&pool0,P0_WIND,P0_IDLE)) {
        atomic_store(&zsp_log.revoked,1);
        return W_PINNED;
    }
    if (!ok) return W_PINNED;
    uint8_t *pcm=(uint8_t *)(((uintptr_t)wind_sd.raw+63)&~(uintptr_t)63);
    if (!ticket() || load(NULL,guard,path,pcm,WIND_FILE,&n) || !ticket() ||
        atomic_load(W(0x6ac))!=epoch) return W_MEDIA;
    // A fresh mount can legitimately have a zero hardware counter. ticket()
    // checks the boot owner's immutable half and CID before and after I/O.
    unsigned bytes=wind_decode(pcm,n,crc,epoch,atomic_load(W(0x6ac)));
    if (!bytes) return W_WAV;
#ifndef HOST_TEST
    for (unsigned i=0;i<bytes;i+=64)
        __asm__ volatile("dc cvac, %0"::"r"(pcm+i):"memory");
    __asm__ volatile("dsb sy":::"memory");
#endif
    if (!ticket() || atomic_load(W(0x6ac))!=epoch) return W_MEDIA;
    wind_sd.bytes=bytes;
    return W_OK;
}

// Only a mode transition or wake causes I/O. No polling file reads on shots.
static void wind_service(void) {
    unsigned mode=v60.extra_cfg.reserved_audio;
    if (!mode && !wind_sd.mode) return;
    if (!ticket()) { wind_disarm(); return; }
    if (mode==wind_sd.mode) return;
    wind_disarm();
    if (!mode || !m3_lock(true)) return;
    enum WindWhy why=wind_prepare(mode);
    m3_unlock(true);
    if (!ticket()) { wind_disarm(); return; }
    if (why!=W_OK) wind_disarm();
    wind_sd.mode=mode;
    wind_sd.reason=why;
    if (why!=W_OK && why!=W_WAV && why!=W_POWER && why!=W_PINNED) return;
#ifdef HOST_TEST
    wind_sd.armed=1;
#else
    uint64_t ticks;
    __asm__ volatile("isb\nmrs %0,cntpct_el0":"=r"(ticks));
    wind_sd.armed=ticks/24;
#endif
    atomic_store(&v60.gate.wind_trace,(uintptr_t)&wind_log);
}

#ifdef Z5_DEV
void v060_wind_diagnostics(uint64_t out[13]) {
    uint64_t armed=wind_sd.armed;
    enum WindWhy why=wind_candidate(&wind_log,out);
    for (unsigned i=0;i<W_MARKS;i++)
        if (!armed || out[i]<armed || out[i]<out[W_PRESS]) out[i]=0;
    out[8]=out[9]=0; // No submit or completion; never infer either from an idle bit.
    unsigned status=wind_sd.reason;
    out[10]=status ? status : !out[W_PRESS] ? W_ORDER : why;
    out[11]=out[W_RESULT] ? wind_log.errors : 0;
    out[12]=wind_sd.bytes;
}
#endif
