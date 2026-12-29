// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include <stdint.h>
#include <stdbool.h>

/* QuickTime stores a,b,c,d,x,y as big-endian 16.16 and w as 2.30.
 * Keep tkhd track dimensions intact. Reject translation overflow. */
static inline bool v050_matrix(uint8_t out[36],unsigned angle,unsigned w,unsigned h) {
    if (!w || !h || w>32767 || h>32767) return false;
    int a=0,b=0,c=0,d=0;
    unsigned x=0,y=0;
    switch (angle) {
    case 0: a=d=1; break;
    case 90: b=1; c=-1; x=h; break;
    case 180: a=d=-1; x=w; y=h; break;
    case 270: b=-1; c=1; y=w; break;
    default: return false;
    }
    uint32_t m[]={ (unsigned)a<<16,(unsigned)b<<16,0,(unsigned)c<<16,
                   (unsigned)d<<16,0,x<<16,y<<16,1u<<30 };
    for (unsigned i=0;i<9;i++)
        for (unsigned j=0;j<4;j++) out[i*4+j]=(uint8_t)(m[i]>>(24-j*8));
    return true;
}
static inline unsigned v050_angle(const uint8_t *p,unsigned n) {
    if (n && p[n-1]=='\n') n--;
    if (n==1 && p[0]=='0') return 0;
    if (n==2 && p[0]=='9' && p[1]=='0') return 90;
    if (n==3 && p[0]=='1' && p[1]=='8' && p[2]=='0') return 180;
    if (n==3 && p[0]=='2' && p[1]=='7' && p[2]=='0') return 270;
    return UINT32_MAX;
}
