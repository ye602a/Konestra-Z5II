// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include <stdint.h>
static inline int m4_entry_clear(const uint8_t *record) {
    const char short_name[]="OBSERVE.FLG", long_name[]="OBSERVE.FLAG";
    if (!record[0] && !record[14] && !record[15]) return 0;
    for (unsigned wide=0;wide<2;wide++) {
        unsigned limit=wide ? 256 : 14, suffix=0, n=0, short_ok=1, long_ok=1;
        for (;n<limit;n++) {
            unsigned ch=wide ? record[14+2*n]+256u*record[15+2*n] : record[n];
            if (!ch) break;
            if (ch>='a' && ch<='z') ch-=32;
            if (n>=sizeof short_name-1 || ch!=(unsigned)short_name[n]) short_ok=0;
            if (n>=sizeof long_name-1 || ch!=(unsigned)long_name[n]) long_ok=0;
            suffix=(suffix<<8)|(ch&255u);
        }
        if (n==limit || (short_ok && n==sizeof short_name-1) ||
            (long_ok && n==sizeof long_name-1) || (!wide && suffix==0x2e464c41u)) return 0;
    }
    return 1;
}
typedef struct {
    uintptr_t alias;
    void *(*allocate)(unsigned, unsigned);
    void (*no_io)(void);
    unsigned generation, owner, stop;
#ifdef Z5_M5A
    unsigned build;
#endif
} M4Inputs;
typedef struct {
    uint32_t state, crc, blocked, pending, rollback, error, flags;
} M4Status;
M4Status m4_status(void);
