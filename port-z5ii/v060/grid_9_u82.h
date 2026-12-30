// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include <stdatomic.h>
#include "v060_menu_abi.h"

typedef uint32_t (*Grid9Summary)(uint32_t,const char *,uint32_t,uint32_t,uintptr_t);
typedef struct {
    V060NativeDescriptor d;
    uint64_t trailing[2];
} C120Descriptor;
_Static_assert(sizeof(C120Descriptor)==80,"retain the full native descriptor");
typedef struct {
    V060NativePage *page;
    uintptr_t old_descriptor, old_callbacks;
    uint16_t top, cursor;
    C120Descriptor desc;
    uintptr_t callbacks[5], actions[9];
    V060NativeRow rows[9];
    V060NativeEvent events[16];
} Grid9Shadow;
typedef struct {
    Grid9Shadow shadow[2];
    _Atomic unsigned selection[2], enabled, revision;
    unsigned saved;
} Grid9State;
unsigned grid9_clamp(unsigned video,unsigned value);
bool grid9_publish(Grid9State *,V060NativePage *,V060NativePage *);
bool grid9_unpublish(Grid9State *);
uint32_t grid9_title(V060NativePage *,uint32_t);
uint32_t grid9_summary(Grid9State *,Grid9Summary,unsigned,const char *,unsigned,unsigned,uintptr_t);
uint32_t grid9_read(Grid9State *,unsigned,unsigned);
