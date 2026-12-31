// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include "../v050/emulora_2a.h"

/* One word per snapshot. A zero word always revokes LV immediately.
 * The GUI is the only editor. Neither engine has to wait for the card. */
enum { FILM_STOCK, FILM_PREVIEW, FILM_STRENGTH, FILM_TONE, FILM_WARMTH,
       FILM_POLICY, FILM_NIKON, FILM_ROWS };
enum { FILM_LINES=FILM_ROWS+2, FILM_WIDGETS=FILM_LINES+FILM_NIKON, FILM_LABEL=16 };
enum { FILM_OPEN=1u<<17, FILM_ON=1u<<16, FILM_POLICY_SHIFT=14, FILM_BITS=0x3fffu };
enum FilmIntent { FILM_PASS, FILM_EDIT, FILM_APPLY, FILM_CANCEL, FILM_ESCAPE };
static inline unsigned film_snapshot(unsigned options,unsigned mode,unsigned policy) {
    return FILM_OPEN | (mode&UX_LUT ? FILM_ON:0) | (policy<<FILM_POLICY_SHIFT) | (options&FILM_BITS);
}
static inline unsigned film_policy(unsigned d) { return (d>>FILM_POLICY_SHIFT)&3; }

static inline unsigned film_step(unsigned i,int delta,unsigned n) {
    return (i+n+(unsigned)delta)%n;
}
static inline enum FilmIntent film_input(unsigned *draft,unsigned *row,unsigned count,unsigned event) {
    if (!(*draft&FILM_OPEN) || !count || count>EM_LIMIT) return FILM_PASS;
    switch (event) {
    case 0x1c: return *row==FILM_NIKON ? FILM_ESCAPE:FILM_APPLY;
    case 0x14: case 0x15: case 0x1d: case 0x20: return FILM_CANCEL;
    case 4: case 0x41: *row=film_step(*row,-1,FILM_ROWS); return FILM_EDIT;
    case 5: case 0x42: *row=film_step(*row,1,FILM_ROWS); return FILM_EDIT;
    case 2: case 3: case 0x3f: case 0x40: case 0x48: case 0x49: case 0x4a: case 0x4b: break;
    default: return FILM_PASS;
    }
    int dir=event==3 || event==0x40 || event==0x48 || event==0x4a ? -1:1;
    EmuOptions v=em_unpack(*draft);
    unsigned policy=film_policy(*draft);
    switch (*row) {
    case FILM_STOCK: v.index=film_step(v.index,dir,count); break;
    case FILM_PREVIEW: *draft^=FILM_ON; break;
    case FILM_STRENGTH: v.step=film_step(v.step,dir,6); break;
    case FILM_TONE: v.tone=film_step(v.tone,dir,4); break;
    case FILM_WARMTH:
        /* Wire order is 0,+1,+2,-1,-2. */
        v.warmth=film_step((unsigned)(em_warmth(v.warmth)+2),dir,5);
        v.warmth=v.warmth<2 ? 4-v.warmth:v.warmth-2;
        break;
    case FILM_POLICY: policy=film_step(policy,dir,3); v.bind=policy==2; break;
    default: return FILM_EDIT;
    }
    *draft=film_snapshot(em_pack(v),*draft&FILM_ON ? UX_LUT:0,policy);
    return FILM_EDIT;
}
