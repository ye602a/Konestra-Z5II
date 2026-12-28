// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include <stdatomic.h>
#include "zsp_catalog.h"
typedef struct {
    _Atomic unsigned ready, active, request, result, revoked, publishes, saves, low;
    unsigned status[9];
} ZspLog;
extern ZspLog zsp_log;
extern struct zsp_catalog zsp_items;
bool zsp_select(unsigned slot);
#ifdef Z5_M5A
const uint8_t *zsp_icon(unsigned index, unsigned *length);
#endif
