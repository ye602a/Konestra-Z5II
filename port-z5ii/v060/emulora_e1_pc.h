// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include "../z5_atomic.h"
#include <stddef.h>
enum { E1_BYTES=0x158, E1_CHANNELS=16, E1_TABLE_BYTES=794, E1_TAGS=6 };
typedef struct {
    uintptr_t record, lr;
    unsigned serial, session, lid;
    uint8_t pc[E1_BYTES];
} E1Tag;
typedef struct {
    _Atomic unsigned armed, guard, serial, session;
    E1Tag tag[E1_TAGS];
} EmE1Context;
unsigned e1_begin(EmE1Context *,uintptr_t,uintptr_t);
bool e1_finish(EmE1Context *,uintptr_t,uintptr_t,unsigned,unsigned,unsigned);
unsigned e1_match(EmE1Context *,uintptr_t,bool);
extern const uint16_t e1_offsets[E1_CHANNELS];
void e1_publish(uintptr_t y,const void *data);
unsigned e1_bytes(unsigned lane);
