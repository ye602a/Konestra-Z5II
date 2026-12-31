// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "film_wind.h"
#include "z5ii_wav_stream.h"

// Resident for this boot, including late marks after the gate is withdrawn.
// There is deliberately no AUDIOAPL submit capability in the card profiles.
static WindTrace wind_log;
static struct {
    unsigned mode;
    _Atomic unsigned reason, bytes, peak_abs, rms_amp;
    _Atomic uint64_t armed;
} wind_sd;

static void wind_disarm(void) {
    atomic_store(&v60.gate.wind_trace,0);
    wind_sd.armed=0;
    wind_sd.mode=WIND_OFF;
    wind_sd.reason=W_DISABLED;
    wind_sd.bytes=0;
    wind_sd.peak_abs=0;
    wind_sd.rms_amp=0;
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

typedef struct {
#ifdef HOST_TEST
    const char *path;
    uint32_t size;
#else
    M3Media media;
    int32_t fd;
#endif
} WindFileCtx;

static int wind_read_at(void *ctx,uint64_t pos,uint8_t *dst,uint32_t len,uint32_t *out_got) {
    *out_got=0u;
    if (!ticket()) return -1;
    WindFileCtx *f=(WindFileCtx *)ctx;
#ifdef HOST_TEST
    return host_wind_read_at(f->path,pos,dst,len,out_got);
#else
    uint64_t at=0u;
    if (private_seek(&f->media,f->fd,(int64_t)pos,FX_SEEK_SET,&at) || at!=pos) return -1;
    if (z5_dma_read(f->fd,dst,len,out_got)) return -1;
    return ticket() ? 0:-1;
#endif
}

// Card mutex held. Uses a 2 KiB streaming window (z5ii_wav_stream) freed right
// after validation: 0 B resident Pool 0 (saves 134,507 B vs legacy WIND_FILE lease)
// and cuts peak staging RAM by 132,459 B (-98.48%).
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
    enum { need=(unsigned)sizeof(Z5iiWavStream)+63u };
    if (!ticket() || z5_pool_remaining()<P0_FLOOR+need+P0_RESERVE ||
        !pool0_claim(&pool0,P0_IDLE,P0_WIND)) return W_PINNED;
    void *raw=FN(Z5_POOL_ALLOC,void *(*)(unsigned,unsigned))(need,0);
    bool ok=raw && z5_pool_remaining()>=P0_FLOOR;
    enum WindWhy why=W_PINNED;
    if (ok) {
        Z5iiWavStream *st=(Z5iiWavStream *)(((uintptr_t)raw+63)&~(uintptr_t)63);
        WindFileCtx fc;
        uint64_t fsz=0u;
#ifdef HOST_TEST
        fc=(WindFileCtx){path,0u};
        bool opened=host_wind_size(path,&fsz)==0;
        fc.size=(uint32_t)fsz;
#else
        fc=(WindFileCtx){m3_media(),-1};
        fc.fd=FN(Z5_OPEN,Open)(path,0,0);
        uint64_t zero=1u;
        bool opened=fc.fd>=0 &&
            !private_seek(&fc.media,fc.fd,0,FX_SEEK_END,&fsz) &&
            !private_seek(&fc.media,fc.fd,0,FX_SEEK_SET,&zero) && !zero;
#endif
        if (!opened) {
            why=W_MEDIA;
        } else if (!ticket() || atomic_load(W(0x6ac))!=epoch) {
            why=W_MEDIA;
        } else {
            Z5iiWavSource src={&fc,wind_read_at};
            Z5iiWavStatus ws=z5ii_wav_open(st,&src,(uint32_t)fsz,true,crc,true,true);
            if (ws==Z5II_WAV_ERR_IO) why=W_MEDIA;
            else if (ws!=Z5II_WAV_OK) why=W_WAV;
            else {
                int16_t pcm[128*2];
                uint32_t got=0u;
                Z5iiWavStatus rs=Z5II_WAV_OK;
                while (rs==Z5II_WAV_OK && ticket() && atomic_load(W(0x6ac))==epoch)
                    rs=z5ii_wav_read_frames(st,&src,pcm,128u,&got);
                if (!ticket() || atomic_load(W(0x6ac))!=epoch) why=W_MEDIA;
                else if (rs!=Z5II_WAV_EOF || st->peak_abs>Z5II_LIM_CEIL) why=W_WAV;
                else {
                    // Note: ticket() checks generation/state/same_card; 128-bit SD CID
                    // binding is enforced separately by v060_cid_live() and z5ii_cfg_atomic.
                    wind_sd.bytes=st->info.total_frames*4u;
                    wind_sd.peak_abs=st->peak_abs;
                    wind_sd.rms_amp=z5ii_wav_rms_amp(st);
                    why=W_OK;
                }
            }
        }
#ifndef HOST_TEST
        if (fc.fd>=0 && same_card(NULL)) (void)FN(Z5_CLOSE,Close)(fc.fd);
#endif
    }
    if (raw) FN(Z5_FREE,void (*)(void *))(raw);
    if (!pool0_claim(&pool0,P0_WIND,P0_IDLE)) {
        atomic_store(&zsp_log.revoked,1);
        return W_PINNED;
    }
    return why;
}

// Only a mode transition, wake, or low-power recovery causes I/O.
static void wind_service(void) {
    unsigned mode=v60.extra_cfg.reserved_audio;
    if (!mode && !wind_sd.mode) return;
    if (!ticket()) { wind_disarm(); return; }
    // L-02: retry automatically once battery/USB-PD rises above the 10% floor.
    if (mode==wind_sd.mode) {
        if (mode==WIND_CHECK && wind_sd.reason==W_POWER && wind_percent()>10u)
            wind_sd.mode=WIND_OFF;
        else return;
    }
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
    out[8]=out[9]=0;
    unsigned status=wind_sd.reason;
    out[10]=status ? status : !out[W_PRESS] ? W_ORDER : why;
    out[11]=out[W_RESULT] ? wind_log.errors : 0;
    out[12]=wind_sd.bytes;
}
#endif
