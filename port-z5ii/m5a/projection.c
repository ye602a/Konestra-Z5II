// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// Compiled in the M5 resident only. Do not expose any fk_control, BH,
// frame or descriptor bytes. The two scalar ranges contain no pointers.
_Static_assert(sizeof(M5Diag)==216 && offsetof(M5State,bh)==64,"M5A1 wire");
static int m5_project(uint32_t *out,const M5State *m,const uint32_t live[7],
                      uint32_t seq,int verify) {
    const volatile uint8_t *head=(const volatile uint8_t *)m;
    const volatile uint8_t *diag=(const volatile uint8_t *)&m->diag;
    if (seq&1) return 0;
    if (!verify) {
        for (unsigned i=0;i<1024;i++) out[i]=0;
        out[0]=0x3141354d; out[1]=1; out[2]=4096; out[3]=seq;
    } else if (out[3]!=seq) return 0;
    for (unsigned i=0;i<280;i++) {
        uint8_t b=i<64 ? head[i] : diag[i-64];
        uint8_t *p=(uint8_t *)out+16+i;
        if (!verify) *p=b;
        else if (*p!=b) return 0;
    }
    for (unsigned i=0;i<7;i++) {
        if (!verify) out[74+i]=live[i];
        else if (out[74+i]!=live[i]) return 0;
    }
    out[81]=seq;
    return 1;
}
#ifndef M5_PROJECTION_TEST
uint32_t m5_snapshot(uint32_t *out) {
    extern uintptr_t m4_lookup(void);
    Resident *r=(Resident *)m4_lookup();
    if (!r || (uintptr_t)r>M5_MAX_R || !m5_identity(&r->m)) return 0x2019;
    struct fk_control *c=&r->fk;
    for (unsigned retry=0;retry<3;retry++) {
        unsigned seq=M5_LOAD(c->telemetry.snapshot_seq), io=M5_LOAD(c->ipu.seq);
        for (unsigned pass=0;pass<2;pass++) {
            uint32_t count=0;
            if (!walk_pool(0xa02daf0f8,0xa02daf110,0x38,128,&count)) break;
            uint32_t live[]={M5_RESET,M5_READY,M5_WR,M5_RD,M5_U32(0xa02813728),
                             count,c->telemetry.max_gate_us};
            if (!m5_project(out,&r->m,live,seq,pass)) break;
            __atomic_thread_fence(__ATOMIC_SEQ_CST);
            if (seq!=M5_LOAD(c->telemetry.snapshot_seq) || io!=M5_LOAD(c->ipu.seq)) break;
            if (pass) return 0x2001;
        }
    }
    return 0x2019;
}
#endif
