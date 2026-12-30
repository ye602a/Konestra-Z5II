// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* Optional v060 extension. Only boot-pinned PORT text may register via
 * v050_arm(PTR(0x7f0), fn). Phase 0 validates the complete request without
 * side effects. Phase 1 owns a single reply, rechecking its own media lease.
 * Never call the slot with a legacy selector, even on malformed lengths. */
static int mr01(const Request *r, unsigned execute) {
    if (r->length!=32 || r->type!=1 || r->opcode!=0x94f0 || r->param!=0x4d523031)
        return 0;
    const volatile uint8_t *p=control();
    if (!p) return 0;
#define MR_WORD(n) atomic_load((const volatile _Atomic uint32_t *)(p+(n)))
    const volatile _Atomic uintptr_t *slot=(const volatile _Atomic uintptr_t *)(p+0x7f0);
    uintptr_t fn=atomic_load(slot);
    if ((fn&3) || fn<0xa1702b000ull || fn>=0xa17b2b000ull || MR_WORD(4)!=42 ||
        MR_WORD(0x6a0)>1 || MR_WORD(0x6a8) || MR_WORD(0x6d8) ||
        MR_WORD(0x6ac)!=MR_WORD(0x6c8) || atomic_load(slot)!=fn) return 0;
#undef MR_WORD
    return ((int (*)(const Request *,unsigned))fn)(r,execute);
}
