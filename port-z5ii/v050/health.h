// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "../z5_atomic.h"
#pragma once
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

static bool v050_generation(unsigned owner,uint32_t current,unsigned accepted) {
    return owner<2 && ((current>>(owner*16))&65535u)==accepted;
}

/* Only a lone asynchronous format notification may expire. Never clear
 * an overlapping synchronous window, a replaced medium or a new event. */
static bool v050_window(_Atomic uint32_t *window,uint64_t now,uint64_t *since,
                        bool mounted,bool drain) {
    uint32_t state=atomic_load(window);
    if (state!=2 || !mounted) *since=0;
    else {
        if (!*since || now<*since) *since=now;
        if (drain || now-*since>=15000u) {
            *since=0;
            if (z5_compare32(window,&state,0)) return true;
        }
    }
    return false;
}
