// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#ifndef Z5_SAFE_FORMAT_VNVM_V2_H
#define Z5_SAFE_FORMAT_VNVM_V2_H
#include "m2_guard_v2.h"

typedef struct {
    _Atomic(uint8_t *) data;
    uint64_t generation, since;
    bool dirty, erased;
    uint8_t active;
} z5_shadow;
struct z5_guard {
    const z5_port *p;
    _Atomic unsigned gate, faults, format_step;
    uint64_t retry;
    _Atomic(uint8_t *) scratch;
    z5_shadow slot[Z5_COUNT];
};
typedef struct { uint64_t gen; uint32_t bytes; unsigned slot; } z5_job;

bool z5_ready(z5_guard *);
int z5_safe_format(z5_guard *);
void z5_copy(void *, const void *, uint32_t);
void z5_path(char path[32], unsigned index, unsigned slot);
bool z5_decode(const uint8_t *, uint32_t, unsigned index, z5_job *);
void z5_encode(uint8_t *, unsigned index, const z5_job *);
#endif
