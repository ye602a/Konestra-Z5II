/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
/* Clean-room Nikon Z5II (C 1.20) Native Menu Widget & [?] Help ABI.
 * Offline prototype — zero firmware bytes, zero writable global state. */
#ifndef V060_MENU_ABI_H
#define V060_MENU_ABI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Verified Fenestra release/v1.0 (5e19c961) & Z5II C 1.20 constants */
#define V060_NATIVE_ROWS     34u
#define V060_NATIVE_EVENTS   18u
#define V060_STOCK_TEXTS     3015u
#define V060_STOCK_LANGS     29u
#define V060_Z5_SLOTS        256u
#define V060_TITLE_MAX       48u
#define V060_ARENA_LIMIT     250000u

/* Verified Z5II C 1.20 C 1.20 ROM native menu & [?] Help addresses */
#define Z5_C120_PAGE_ROOT           UINT64_C(0xa028f9fc0)
#define Z5_C120_SETUP_PAGE_ID       663u
#define Z5_C120_HELP_PAGE_ID        7u
#define Z5_C120_MAIN_PAGE_ID        1458u
#define Z5_C120_HELLO_PAGE_ID       1588u
#define Z5_C120_LIVEVIEW_PAGE_ID    1590u
#define Z5_C120_STAY_SELECTOR       1762u
#define Z5_C120_BACK_SELECTOR       1763u
#define Z5_C120_NAV_TERMINAL        1015u
#define Z5_C120_NAV_PREFIX_COUNT    14u

#define Z5_C120_EV_RELEASED         677u
#define Z5_C120_EV_HELP             0x02dcu /* 732: physical '?' key & touch 0x008902dc */
#define Z5_C120_HELP_NONE           0xffffu

#define Z5_C120_HELP_CB_NOP         UINT64_C(0x403bc8c8) /* single ret */
#define Z5_C120_HELP_COND_FN        UINT64_C(0x403bc99c) /* checks bit 30 & 0x40394a38()!=1 */
#define Z5_C120_HELP_HAS_ROW_FN     UINT64_C(0x403bee5c) /* row.word[1] != 0xffff */
#define Z5_C120_HELP_BADGE_FN       UINT64_C(0x403bb4d8) /* widget 0xB5 + touch 0x008902dc */
#define Z5_C120_HELP_OPEN_FN        UINT64_C(0x40627688) /* Page 7 callbacks[0] */
#define Z5_C120_HELP_CLOSE_FN       UINT64_C(0x4062793c) /* Page 7 callbacks[1] */
#define Z5_C120_HELP_CACHE_BODY     UINT64_C(0xa0340fcb0)
#define Z5_C120_HELP_CACHE_TITLE    UINT64_C(0xa0340fcb4)
#define Z5_C120_HELP_CACHE_ROWID    UINT64_C(0xa0340fcb8)

#define Z5_C120_WIDGET_PILL_SET     UINT64_C(0x4051d61c)
#define Z5_C120_WIDGET_VALUE_SET    UINT64_C(0x40402fc0)
#define Z5_C120_WIDGET_VALUE_COMMIT UINT64_C(0x40402fe0)
#define Z5_C120_WIDGET_RADIO_SET    UINT64_C(0x403ba900)
#define Z5_C120_WIDGET_ROW_GRAY     UINT64_C(0x403bcb68) /* skips 0xa0340fe00 for row_id > 0x4b0a */
#define Z5_C120_WIDGET_MARK_DIRTY   UINT64_C(0x403fe3cc)

/* Private row control IDs (strictly > 0x4b0a so 0x403bcb68 never writes 0xa0340fe00) */
#define Z5_C120_STOCK_GRAY_MIN      0x27f2u
#define Z5_C120_STOCK_GRAY_MAX      0x4b0au
#define V060_ID_MODULE              0x7f70u
#define V060_ID_ACTION              0x7fa0u
#define V060_ID_BACK                0x7ff3u
#define V060_ID_ENTRY               0x7ffeu

/* Nikon Z5II C 1.20 native row widget classes (FxNativeRow.word[4]) */
enum {
    V060_W_PILL       = 0x20901001u, /* Native ON/OFF toggle pill (w5=0x1259) */
    V060_W_VALUE      = 0x00101008u, /* Right-aligned value column (x=498..608) */
    V060_W_LINK       = 0x00101048u, /* Right-aligned summary + submenu chevron '>' */
    V060_W_LINK_PLAIN = 0x00101040u, /* Submenu chevron '>' only (bit 0x80 cleared!) */
    V060_W_RADIO      = 0x00101000u, /* Radio selection row (w7=0x00020002, yellow check) */
    V060_W_INFO       = 0x00101000u, /* Plain read-only/info row (w5=0xffff, optional gray) */
    V060_W_ACTION     = 0x00101000u, /* Plain action/Back row (w5=0xffff, bit 0x80 cleared) */
    V060_W_BIT80_MASK = 0x00000080u, /* Stock row[48] Firmware Version subtitle shift bit */
};

/* Binary ABI structures matching Nikon Z5II C 1.20 */
typedef struct {
    uint32_t word[11];
} V060NativeRow;

typedef struct {
    uint64_t event;
    uint64_t callback;
    uint64_t condition;
    uint64_t next;
} V060NativeEvent;

typedef struct {
    uint32_t flags, reserved;
    uintptr_t header, rows, events;
    uint16_t count, geometry[15];
} V060NativeDescriptor;

typedef struct {
    uint32_t identity, reserved;
    uintptr_t previous, next, surface, content, callbacks;
    uint16_t count, selected, scroll, other;
    uint64_t unknown[3];
    uintptr_t descriptor, tail;
} V060NativePage;

_Static_assert(sizeof(V060NativeRow) == 44u, "Nikon C120 FxNativeRow == 44 B");
_Static_assert(sizeof(V060NativeEvent) == 32u, "Nikon C120 FxNativeEvent == 32 B");
_Static_assert(sizeof(V060NativeDescriptor) == 64u, "Nikon C120 FxNativeDescriptor == 64 B");
_Static_assert(sizeof(V060NativePage) == 96u, "Nikon C120 FxNativePage == 96 B");

static inline uint32_t v060_page_row_index(const V060NativePage *p) {
    return (uint32_t)p->selected + (uint16_t)p->tail;
}

#endif /* V060_MENU_ABI_H */
