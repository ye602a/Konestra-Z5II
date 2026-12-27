// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// Host bindings for the production worker. Only registers, transport,
// cache, clock, and the ROM stop/cold routines are synthetic.
#include "m5a/cycle.h"
#include "pair.h"
static Resident resident;
static _Alignas(64) uint8_t firmware[524288], image[524288];
static unsigned ready, rx_wr, rx_rd, slow, damage, stops, starts, syncs, opened_gate;
#undef M5_BA
#undef M5_ROM
#define M5_BA ((uintptr_t)image)
#define M5_ROM ((uintptr_t)firmware)
#define M5_WR rx_wr
#define M5_RD rx_rd
#define M5_READY ready
#define M5_RESET sim_reset
#define M5_PTR(p) ((p)==0xa02fbaf78 ? M5_BA : M5_DATA)
#define M5_U32(p) ((p)==0xa02813728 ? 0x2bu : 0u)
#define M5_SYNC sim_sync
#define M5_DSB() do { if (ready) { CHECK(!(resident.fk.ipu.gate_word&CLOSED)); ++opened_gate; } } while (0)
static int m5_layout(void) { return !bad_layout; }
static int m5_sent(void) { return 0; }
static int empty_head(uintptr_t p) { CHECK(p==0xa02daefc0); return 1; }
static int m5_before(uint64_t start,unsigned us) {
    (void)start;
    if (us==1000) return 0;
    if (slow && sim_reset && resident.m.diag.phase==M5_STOP) { slow=0; return 0; }
    return 1;
}
static unsigned m5_us(void *p) { (void)p; return 0; }
static void sim_sync(uintptr_t p,unsigned n) {
    CHECK(sim_reset && !ready && n && n<=0x40000);
    ++syncs;
    if (damage && p==M5_BA) { --damage; image[0x3801]^=1; }
}
static int sim_stop(void) {
    CHECK(!ready && rx_wr==rx_rd && resident.m.diag.driver==(sim_reset ? 128u : 127u));
    ++stops;
    sim_reset=1;
    return 0;
}
static void sim_cold(uintptr_t ba,unsigned n,uintptr_t data,unsigned size) {
    M5State *m=&resident.m;
    M5Diag *d=&m->diag;
    CHECK(ba==M5_BA && n==0x80000 && data==M5_DATA && size==0x1220000);
    CHECK(d->phase==M5_COLD && d->hs==M5_RELEASED && !d->tx_args && !d->tx_sent && sim_reset);
    CHECK(d->driver==128 && d->release_irq==d->irq && !ready);
    ++starts;
    sim_reset=0;
    ++d->irq;
    m5_receive(m,m->epoch,12,1,0x12340001);
    uintptr_t x[]={5,M5_H,0xa8,0};
    CHECK(m5_tx_begin(d,x));
    ++d->irq;
    d->tx_args=d->tx_sent=1;
    CHECK(m5_handshake(m,m->epoch,M5_TX5,2,5,M5_H,0xa8,0,1));
    m5_receive(m,m->epoch,14,3,0x12340005);
    CHECK(d->hs==M5_RX5);
}
