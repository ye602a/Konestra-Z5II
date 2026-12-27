// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#ifndef Z5_DYNAMIC_POLICY_H
#define Z5_DYNAMIC_POLICY_H
#include <stdatomic.h>
#include "fenestra.h"

enum { Z5_FLOOR=31u*262144u, Z5_MENU_RESERVE=225000u };
#ifdef Z5_M3_SD
enum { Z5_VNVM_FLOOR=7864320u };
#endif
#ifdef Z5_M4
bool z5_m4_stage_released(void);
static inline unsigned z5_general_floor(void) {
    return z5_m4_stage_released() ? Z5_VNVM_FLOOR : Z5_FLOOR;
}
#endif
enum { STARTING, REGISTERING, TIMED_OUT };

static inline bool admit_session(uint32_t available, uint32_t session, uint32_t package) {
#ifdef Z5_M4
    unsigned floor=z5_general_floor();
#else
    unsigned floor=Z5_FLOOR;
#endif
    return (uint64_t)floor+Z5_MENU_RESERVE+session+package+4096u <= available;
}

/* Serialize registration against the owner's timeout. A worker that loses
 * admission cannot append late to the list of published native pages. */
static inline bool claim_start(_Atomic unsigned *state, unsigned next) {
    unsigned old=STARTING;
    return atomic_compare_exchange_strong(state,&old,next);
}

static inline bool isolate_slot(_Atomic uint32_t *active, unsigned index,
                                FxResult result, volatile uint32_t *status) {
    if (result==FX_OK) return false;
    atomic_fetch_and(active,~(1u<<index));
    __atomic_store_n(status,(uint32_t)result,__ATOMIC_RELEASE);
    return true;
}
#endif
