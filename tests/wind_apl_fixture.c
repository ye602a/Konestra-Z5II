// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// Test image only. The harness replaces the hardware and OS queue, serializes
// all producers, and supplies the completion fence. Never link into a card.
#include "../port-z5ii/v060/film_wind.h"
#include "../port-z5ii/v060/unlocks_cfg.h"
static WindOwner owner;
static WindGate gate;
static uint64_t clock_us;
_Alignas(64) uint8_t test_slot[WIND_FILE];

static void ack(unsigned id,uint64_t generation) {
    const unsigned i=id==W_CFG?0:id==W_DESC?1:id==W_START_APL?2:3;
    const unsigned offsets[]={20,48,4,0};
    const volatile uint8_t *p=(const volatile uint8_t *)owner.msg[i].data;
    (void)wind_reply(&owner,generation,id,p[offsets[i]]==1,clock_us);
}
static void segment(uintptr_t ptr,unsigned length,unsigned index,unsigned flags) {
    // 110 has no generation field. The test adapter only creates ONE
    // generation per fresh emulator. Attaching a new one here would be unsafe.
    if (!index && !flags) (void)wind_segment(&owner,1,ptr,length);
}
#define WORD(x) (*(const volatile unsigned *)(uintptr_t)(x))
static void sample(void) {
    gate.audio=(WindAudio){WORD(0xa03a58774),WORD(0xa03a59328),WORD(0xa03d200d8),WORD(0xa02e68938)};
}
unsigned trial(unsigned n,unsigned crc,uint64_t close) {
    gate=(WindGate){.epoch=7,.shot=4,.percent=99,.enabled=true,.attached=true,
        .awake=true,.emulora=true,.single=true};
    sample();
    unsigned length=wind_decode(test_slot,n,crc,7,7);
    for (unsigned i=0;i<length;i+=64)
        __asm__ volatile("dc cvac, %0"::"r"(test_slot+i):"memory");
    __asm__ volatile("dsb sy":::"memory");
    WindRequest r={.generation=1,.close_us=close,.start_bound_us=5000,
        .epoch=gate.epoch,.shot=gate.shot,.start_us=1000,.end_us=close,.minimum_us=1000,
        .shutter=W_MECHANICAL,.endpoint=W_REAR_SETTLED,
        .pcm=(uintptr_t)test_slot,.ack=(uintptr_t)ack,.segment=(uintptr_t)segment,
        .length=length,.calibrated=true,.exclusive=true};
    clock_us=close+1000;
    return wind_begin(&owner,&gate,&r,clock_us);
}
unsigned pump(uint64_t now) {
    clock_us=now;
    sample();
    WindMessage *m=wind_pending(&owner,&gate,now);
    if (m) ((unsigned (*)(void *))(uintptr_t)0x40c80be4)(m);
    return owner.phase;
}
unsigned retire(unsigned fence) { return wind_retire(&owner,1,fence); }
uint64_t stamp(unsigned done) { return done ? owner.complete_us : owner.submit_us; }
unsigned classify(const WindTrace *trace) {
    uint64_t marks[W_MARKS];
    return wind_candidate(trace,marks);
}
void *memset(void *p,int c,size_t n) {
    for (size_t i=0;i<n;i++) ((uint8_t *)p)[i]=(uint8_t)c;
    return p;
}
void *memcpy(void *p,const void *q,size_t n) {
    for (size_t i=0;i<n;i++) ((uint8_t *)p)[i]=((const uint8_t *)q)[i];
    return p;
}
