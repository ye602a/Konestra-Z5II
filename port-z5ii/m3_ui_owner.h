// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "z5_atomic.h"
/* No stock poll/wait hook. Only the trusted native MAIN page-open
 * callback may capture APPMENU. A worker or a timer can never claim it. */
static _Atomic uintptr_t ui_owner;
static bool m3_ui_matches(uintptr_t task,bool opened_main) {
    uintptr_t owner=atomic_load_explicit(&ui_owner,memory_order_acquire);
    if (task && !owner && opened_main) {
        if (z5_compare64(&ui_owner,&owner,task)) return true;
    }
    return task && owner==task;
}
