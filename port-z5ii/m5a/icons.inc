// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "state.h"
static M5State *m5_state(void) {
    uintptr_t p=atomic_load(PTR(0x750));
    if ((p&63) || p<0xa1702b000 || p>0xa17b2a000-0x2840-sizeof(M5State)) return NULL;
    M5State *m=(M5State *)(p+0x2840);
    return m5_identity(m) ? m : NULL;
}
static bool m5_active(void) {
    M5State *m=m5_state();
    if (!m || !m5_open(M5_LOAD(m->epoch)) || atomic_load(W(0x758))!=1 ||
        atomic_load(W(0x6a8)) || atomic_load(W(0x6d8)) || (atomic_load(W(4))&4)) return false;
    return atomic_load(W(0x6ac))==m->accepted && atomic_load(W(0x6c8))==m->accepted;
}
static void m5_icons(bool permit) {
    M5State *m=m5_state();
    if (!m || !z5_full_diag[ICON_OK]) return;
    (void)z5_icon_set_enabled(&icons.engine,permit && m5_active());
    M5_STORE(m->diag.wolf,(uint32_t)atomic_load(&icons.engine.desired));
    M5_STORE(m->diag.seen_a,(uint32_t)atomic_load(&icons.engine.seen[Z5_POOL_A]));
    M5_STORE(m->diag.seen_b,(uint32_t)atomic_load(&icons.engine.seen[Z5_POOL_B]));
}
