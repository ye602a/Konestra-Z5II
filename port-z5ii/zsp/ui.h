// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include <stdatomic.h>
#include "zsp_catalog.h"
typedef struct {
    _Atomic unsigned ready, active, request, result, revoked, publishes, saves, low;
    unsigned status[9];
    _Atomic unsigned low_count, reviewed, saved_slot, retries, basic;
} ZspLog;
extern ZspLog zsp_log;
extern struct zsp_catalog zsp_items;
bool zsp_select(unsigned slot);
#ifdef Z5_M5A
void zsp_menu_reopen(void);
const uint8_t *zsp_icon(unsigned index, unsigned *length);
#endif
