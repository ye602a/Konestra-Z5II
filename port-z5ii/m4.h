// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include <stdint.h>
typedef struct {
    uintptr_t alias;
    void *(*allocate)(unsigned, unsigned);
    void (*no_io)(void);
    unsigned generation, owner, stop;
} M4Inputs;
typedef struct {
    uint32_t state, crc, blocked, pending, rollback, error, flags;
} M4Status;
M4Status m4_status(void);
