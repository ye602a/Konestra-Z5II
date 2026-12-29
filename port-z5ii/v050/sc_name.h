// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include "v050/sc_map.h"

/* C120 language 8 uses one F2 slot even for Latin characters. The KSP
 * decoder already limits names to 11 validated BMP characters. */
static bool wave_sc_name(const char *s) {
    uint16_t title[TITLE_MAX];
    z5_ascii_utf16(title,TITLE_MAX,s);
    const unsigned count=sizeof wave_sc_codes/sizeof wave_sc_codes[0];
    for (unsigned i=0;title[i];i++) {
        unsigned lo=0,hi=count;
        while (lo<hi) {
            unsigned mid=(lo+hi)/2;
            if (wave_sc_codes[mid]<title[i]) lo=mid+1;
            else hi=mid;
        }
        if (lo==count || wave_sc_codes[lo]!=title[i]) return false;
    }
    return title[0]!=0;
}
