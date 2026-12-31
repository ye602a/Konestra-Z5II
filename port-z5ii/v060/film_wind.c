// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "film_wind.h"
#include "unlocks_cfg.h"

enum WindWhy wind_gate(const WindGate *g) {
    if (!g || !g->enabled || !g->emulora || g->safe) return W_DISABLED;
    if (g->kill) return W_KILL;
    if (!g->epoch || !g->attached || !g->awake) return W_MEDIA;
    if (g->percent<=10 || g->percent>100) return W_POWER;
    if (!g->single || g->silent || g->video || g->playback) return W_MODE;
    if (g->audio.manager || g->audio.voice || g->audio.d8 || g->audio.apl!=1) return W_AUDIO;
    return W_OK;
}

// Diagnostic classification only. Latest samples do not prove shot identity,
// physical curtain position, or a completed electronic readout.
enum WindWhy wind_candidate(const WindTrace *t,uint64_t m[W_MARKS]) {
    uint64_t seq=t->us[W_RESULT];
    for (unsigned i=0;i<W_MARKS;i++) m[i]=t->us[i];
    unsigned error=t->errors, variant=t->variant, state=t->state;
    unsigned blocked=t->release | t->subtype | t->silent | t->video | t->exposure | t->hsfc;
    bool busy=t->manager || t->voice || t->d8 || t->apl!=1;
    blocked |= t->mode==11;
    if (!seq || m[W_RESULT]!=seq || t->us[W_RESULT]!=seq || !m[W_PRESS] ||
        t->us[W_PRESS]!=m[W_PRESS] || m[W_PRESS]>seq) return W_ORDER;
    if (error) return W_ERROR;
    if (state!=7 || variant || blocked) return W_MODE;
    if (busy) return W_AUDIO;
    if (m[W_PRESS]>m[W_START] || m[W_START]>=m[W_END] ||
        m[W_END]>m[W_B] || m[W_B]>m[W_TIMER] || m[W_TIMER]>m[W_COUNT] ||
        m[W_COUNT]>seq) return W_ORDER;
    return W_UNCALIBRATED;
}

static unsigned le16(const uint8_t *p) { return p[0] | (unsigned)p[1]<<8; }
static unsigned le32(const uint8_t *p) { return le16(p) | le16(p+2)<<16; }
unsigned wind_decode(uint8_t *p,unsigned n,uint32_t crc,unsigned before,unsigned after) {
    if (!p || ((uintptr_t)p&63) || after!=before || n<44 || n>WIND_FILE ||
        le32(p)!=0x46464952 || le32(p+4)!=n-8 || le32(p+8)!=0x45564157 ||
        le32(p+12)!=0x20746d66 || le32(p+16)!=16 || le16(p+20)!=1 ||
        le32(p+24)!=48000 || le16(p+34)!=16 || le32(p+36)!=0x61746164 ||
        le32(p+40)!=n-44) return 0;
    unsigned channels=le16(p+22), step=2*channels;
    if ((channels!=1 && channels!=2) || le32(p+28)!=48000*step ||
        le16(p+32)!=step || (n-44)%step || unlocks_crc32(p,n)!=crc) return 0;
    unsigned frames=(n-44)/step;
    if (frames<12000 || frames>33600) return 0;
    // Mono expands backwards after shifting the source down. Stereo shrinks
    // the header forwards. Fixed -12 dB peak headroom and a 1 ms taper.
    if (channels==1)
        for (unsigned i=0;i<n-44;i++) p[i]=p[44+i];
    for (unsigned i=0;i<frames;i++) {
        unsigned f=channels==1 ? frames-1-i : i;
        const uint8_t *src=p+(channels==1 ? f*2 : 44+f*4);
        int a=(int16_t)le16(src), b=channels==1 ? a : (int16_t)le16(src+2);
        int gain=(int)(f<48 ? f : frames-1-f<48 ? frames-1-f : 48);
        uint16_t l=(uint16_t)(a*gain/192), r=(uint16_t)(b*gain/192);
        p[f*4]=(uint8_t)l; p[f*4+1]=(uint8_t)(l>>8);
        p[f*4+2]=(uint8_t)r; p[f*4+3]=(uint8_t)(r>>8);
    }
    return 4*frames;
}

// A request is a single owner transaction. Emit once per phase, even when
// the sender reports success for a lost post. Never retry or free on timeout.
enum WindWhy wind_begin(WindOwner *o,const WindGate *g,const WindRequest *r,uint64_t now) {
    enum WindWhy why=wind_gate(g);
    if (why) return why;
    if (!o || !r || o->phase!=W_IDLE || !g->shot || g->shot<=o->shot ||
        r->generation<=o->generation) return W_PINNED;
    if (r->errors) return W_ERROR;
    if (r->epoch!=g->epoch || r->shot!=g->shot || !r->start_us ||
        !r->minimum_us || r->end_us<=r->start_us ||
        r->end_us-r->start_us<r->minimum_us || r->close_us<r->end_us) return W_ORDER;
    bool mechanical=r->shutter==W_MECHANICAL || r->shutter==W_EFCS;
    if (!r->calibrated || !((mechanical && r->endpoint==W_REAR_SETTLED) ||
        (r->shutter==W_ELECTRONIC && r->endpoint==W_READOUT_DONE))) return W_UNCALIBRATED;
    if (!r->exclusive) return W_NO_PRIORITY;
    if (!r->close_us || r->close_us>UINT64_MAX-40000 || now<r->close_us || !r->start_bound_us || r->start_bound_us>40000 ||
        now-r->close_us>40000-r->start_bound_us) return W_LATE;
    if (!r->ack || !r->segment || !r->pcm || (r->pcm&63) ||
        r->length<48000 || r->length>WIND_PCM || r->length%4) return W_WAV;
    *o=(WindOwner){.phase=W_CONFIG,.generation=r->generation,
        .deadline=r->close_us+40000-r->start_bound_us,
        .shot=g->shot,.epoch=g->epoch,.pcm=r->pcm,.length=r->length,.ack=r->ack,.segment=r->segment};
    return W_OK;
}

static unsigned index_for(enum WindPhase phase) {
    return phase==W_STOPPING ? 3u : (unsigned)phase-1u;
}
WindMessage *wind_pending(WindOwner *o,const WindGate *g,uint64_t now) {
    if (!g || o->phase==W_IDLE || o->phase==W_HOLD) return NULL;
    // Revalidate on the worker, including a press, eject or silent toggle
    // between two ACKs. Only the exclusive model may post its own STOP.
    WindGate check=*g;
    if (o->phase!=W_CONFIG && g->audio.apl==2) check.audio.apl=1;
    if (o->phase==W_PLAY && g->audio.apl==3) check.audio.apl=1;
    if (o->phase<W_STOPPING && (wind_gate(&check)!=W_OK ||
        g->epoch!=o->epoch || g->shot!=o->shot ||
        (o->phase<W_PLAY && now>o->deadline))) (void)wind_cancel(o,o->generation);
    unsigned i=index_for(o->phase);
    if (o->phase==W_PLAY || i>=4 || o->msg[i].id) return NULL;
    if (i && g->audio.apl!=2 && !(i==3 && g->audio.apl==3)) {
        o->phase=W_HOLD;
        return NULL;
    }
    if (!i) o->submit_us=now;
    static const unsigned ids[]={W_CFG,W_DESC,W_START_APL,W_STOP};
    WindMessage *m=&o->msg[i];
    m->id=ids[i]; m->ack=o->ack; m->cookie=o->generation; m->params=(uintptr_t)m->data;
    if (!i) {
        m->data[0]=UINT64_C(5)<<32 | 2; m->data[1]=UINT64_C(5)<<32;
    } else if (i==1) {
        m->data[0]=(uint64_t)o->length<<32 | 1;
        m->data[3]=o->pcm; m->data[4]=o->segment;
    } else if (i==2) m->data[0]=2;
    return m;
}

bool wind_reply(WindOwner *o,uint64_t gen,unsigned id,bool ok,uint64_t now) {
    unsigned i=index_for(o->phase);
    if (gen!=o->generation || !id || i>=4 || o->phase==W_PLAY ||
        o->msg[i].id!=id || now<o->submit_us) return false;
    if (!ok || id==W_STOP) {
        o->phase=W_HOLD;
        if (ok) o->complete_us=now;
    } else if (o->cancel) o->phase=W_STOPPING;
    else o->phase=id==W_CFG ? W_DESCRIBE : id==W_DESC ? W_STARTING : W_PLAY;
    return true;
}
bool wind_cancel(WindOwner *o,uint64_t gen) {
    if (gen!=o->generation || o->phase==W_IDLE || o->phase>=W_STOPPING || o->cancel) return false;
    o->cancel=true;
    if (o->phase==W_PLAY || !o->msg[index_for(o->phase)].id)
        o->phase=o->phase==W_CONFIG ? W_IDLE : W_STOPPING;
    return true;
}
bool wind_segment(WindOwner *o,uint64_t gen,uintptr_t pcm,unsigned length) {
    if (gen!=o->generation || o->phase!=W_PLAY || pcm!=o->pcm || length!=o->length) return false;
    o->phase=W_STOPPING;
    return true;
}
bool wind_retire(WindOwner *o,uint64_t gen,unsigned joint_fence) {
    // One authoritative snapshot: DMA, IRQ, queue, readers and DAC drained.
    // APL==1 or a deferred 107 ack alone is never sufficient.
    if (gen!=o->generation || o->phase!=W_HOLD || !o->complete_us || joint_fence!=31) return false;
    o->phase=W_IDLE;
    return true;
}
