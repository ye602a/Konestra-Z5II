// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* C120 APPLV group 3. 40426830 selects the foreground/outline pair
 * from 429BE200/429BE20C, then 40423900 dereferences entry +0x40.
 * Changing PNG data keeps the same resource id, so 403310B4 skips
 * the dirty writes. Repeat just the native dirty operation, never
 * the APPLV layout, widget allocation or compositor on the SD task. */
typedef struct {
    uint8_t pad0[8];
    uint32_t icon, type;
    uint8_t pad1[0x30];
    uintptr_t parent;
} WolfWidget;
typedef struct {
    uint8_t pad0, visible, pad1[0x3e];
    uintptr_t widget, pad2;
} WolfEntry;
_Static_assert(offsetof(WolfWidget,parent)==0x40 && offsetof(WolfEntry,widget)==0x40 &&
               sizeof(WolfEntry)==0x50, "C120 LiveView widget layout");

typedef bool (*WolfMapped)(uintptr_t);
typedef void (*WolfDirty)(uintptr_t,unsigned);

static inline bool wolf_lv_mark(const volatile WolfEntry *entry,unsigned id,
                                WolfMapped mapped,WolfDirty dirty) {
    uintptr_t addr=entry->widget;
    if (entry->visible!=1 || !mapped(addr)) return false;
    const volatile WolfWidget *w=(const volatile WolfWidget *)addr;
    if (w->type!=1 || w->icon!=id) return false;
    uintptr_t parent=w->parent;
    if (entry->widget!=addr || entry->visible!=1) return false;
    dirty(addr,1);
    if (mapped(parent)) dirty(parent,1);
    return true;
}
static inline bool wolf_lv_dirty(const volatile WolfEntry *group,
                                 WolfMapped mapped,WolfDirty dirty) {
    bool outline=wolf_lv_mark(&group[2],0x16a0,mapped,dirty);
    bool fill=wolf_lv_mark(&group[3],0x169f,mapped,dirty);
    return outline || fill;
}

#ifdef __aarch64__
static inline void wolf_mark_native(uintptr_t widget,unsigned flag) {
    (void)((unsigned (*)(uintptr_t,unsigned))0x403fe708)(widget,flag);
}
static inline bool wolf_lv_request(WolfMapped mapped) {
    /* Group 3 is the fourth entry in the C120 table at 429BE940. */
    if (*(volatile uint8_t *)0xa028357baull!=6 ||
        *(volatile uintptr_t *)0xa028357c0ull!=0xa028361e0ull) return false;
    uintptr_t event=((uintptr_t (*)(void))0x403e6b9c)();
    if (!*(volatile uintptr_t *)event ||
        !wolf_lv_dirty((const volatile WolfEntry *)0xa028361e0ull,mapped,wolf_mark_native)) return false;
    /* Same APPLV update bit as the native timer at 40479774. */
    ((void (*)(uintptr_t,unsigned))0x403e6c68)(event,4);
    return true;
}
#endif
