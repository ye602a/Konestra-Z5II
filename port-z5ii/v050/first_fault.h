// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include "../m5a/state.h"

/* One m5_cycle owner, one boot. Keep the separate observation record out
 * of the frozen M5State ABI. first_fault_phase is published last. */
typedef struct {
    uint32_t first_fault_phase,first_fault_hs,first_fault_elapsed[6];
    uint64_t first_ticket;
    uint32_t first_reset,valid,release_age_us,timeouts;
} V050FirstFault;
_Static_assert(sizeof(V050FirstFault)==56,"fault record ABI");

static inline void v050_first_fault(V050FirstFault *out,const M5State *state,
        unsigned phase,uint64_t ticket,unsigned reset,unsigned elapsed,unsigned age_us) {
    if (!phase || phase>M5_PUBLISH || M5_LOAD(out->first_fault_phase)) return;
    const M5Diag *d=&state->diag;
    out->first_fault_hs=M5_LOAD(d->hs);
    for (unsigned i=0;i<6;i++)
        out->first_fault_elapsed[i]=i+1<phase ? d->elapsed[i] : i+1==phase ? elapsed:0;
    out->first_ticket=ticket;
    out->first_reset=reset;
    out->valid=ticket && (M5_LOAD(state->epoch)&~UINT64_C(65535))==ticket && !M5_LOAD(d->conflict);
    out->release_age_us=age_us;
    out->timeouts=M5_LOAD(d->timeouts);
    M5_STORE(out->first_fault_phase,phase);
}
