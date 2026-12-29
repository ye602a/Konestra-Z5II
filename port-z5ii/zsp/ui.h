// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include <stdatomic.h>
#include "zsp_catalog.h"
typedef struct {
    _Atomic unsigned ready, active, request, result, revoked, publishes, saves, low;
    unsigned status[9];
    _Atomic unsigned low_count, reviewed, saved_slot, retries, basic;
} ZspLog;
/* A legacy attempt can finish on a later resident poll, after it has
 * dropped the VFS lock. Observe that completion without issuing a new
 * request, changing a KAC1 choice or replacing a published subject. */
static inline void zsp_note_legacy(ZspLog *log,bool owns_choice,bool activated) {
    unsigned idle=0;
    if (activated && !owns_choice && atomic_load(&log->ready) && !atomic_load(&log->revoked))
        (void)atomic_compare_exchange_strong(&log->active,&idle,ZSP_LEGACY);
}
extern ZspLog zsp_log;
extern struct zsp_catalog zsp_items;
bool zsp_select(unsigned slot);
#ifdef Z5_M5A
void zsp_menu_reopen(void);
const uint8_t *zsp_icon(unsigned index, unsigned *length);
#endif
