// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* Called between the stock packer and submit, under the engine lock.
 * All table stores go to private storage. Only the job's ten pointer
 * fields are published, never a writable alias of the input data. */
static bool ux_ddr(uintptr_t addr,unsigned bytes) {
    return addr>=0xa00000000ull && addr<=0xa40000000ull-bytes;
}
static bool ux_read_page(uintptr_t addr) {
    /* External virtual aliases are eligible only with a successful read
     * translation to DDR or ROM. Preserve the interrupted PAR and DAIF. */
    uint64_t flags,saved,par;
    __asm__ volatile("mrs %0,daif; msr daifset,#15; mrs %1,par_el1; "
                     "at s1e1r,%3; isb; mrs %2,par_el1; "
                     "msr par_el1,%1; isb; msr daif,%0; isb"
                     :"=&r"(flags),"=&r"(saved),"=&r"(par):"r"(addr):"memory");
    uintptr_t pa=par&0xfffffffff000ull;
    /* Even a DDR/ROM alias may be Device (ATTR 0x00..0x0f).
     * The packer reads unaligned fields only from Normal memory. */
    return !(par&1u) && ((par>>60)!=0) &&
           (ux_ddr(pa,4096) || (pa>=0x40000000 && pa<0x48000000));
}
static bool ux_readable(uintptr_t addr,unsigned bytes) {
    if (!addr || (addr&1) || addr>UINTPTR_MAX-bytes) return false;
    if (ux_ddr(addr,bytes) || (addr>=0x40160000 && addr<=0x44d96975u-bytes)) return true;
    for (uintptr_t page=addr&~(uintptr_t)4095;;page+=4096) {
        if (!ux_read_page(page)) return false;
        if (addr+bytes-1-page<4096) return true;
    }
}
enum {
    UXP_JOB=1, UXP_OFF=2, UXP_INVALID=4, UXP_CALLER=8,
    UXP_KIND=16, UXP_M=32, UXP_T=64, UXP_DUAL=128,
    UXP_STATE=256, UXP_KIND_PAIR=512,
#ifdef Z5_V060
    UXP_ZERO=1024, UXP_BUSY=2048,
#endif
    UXP_VIDEO=4096, UXP_F=8192, UXP_PAIR=16384, UXP_TYPE=32768,
    UXP_DESC=65536, UXP_CURVE=131072, UXP_TUNED=262144,
    UXP_CONTROL=524288, UXP_RETIRED=1048576, UXP_SOURCE=2097152,
    /* bits 22..31 identify source lanes (v060 only rejects unreadable inputs) */
};
/* Some image parameter records only have word alignment. Do not turn
 * a packed 64-bit descriptor into an aligned uintptr_t lvalue. */
static uintptr_t ux_field(uintptr_t addr) {
    uintptr_t value;
    memcpy(&value,(const void *)addr,sizeof(value));
    return value;
}
#ifndef Z5_V060
/* In live view the native packer often sends only M. With selector 1,
 * 40CA29B4/40C137AC dispatch the remaining stores to the engine's RAM
 * image. Never use an unflagged T lane or read the direct device path.
 * The current packed lane is a lossless baseline only if a round trip
 * through 40C116B0..1850 / 40C11ED0 preserves every bit including pad. */
static uintptr_t ux_lut_ram(unsigned engine) {
    if (UX_U(0xa02fc5788ull+4u*engine)!=1) return 0;
    uintptr_t ram=UX_Q(0xa028086e0ull+24u*engine);
    return !(ram&3) && ux_ddr(ram,0x418c) ? ram:0;
}
static uintptr_t ux_lane(uintptr_t ram,unsigned lane) {
    return ram+(lane>6 ? 0x4000+132*(lane-7):0x3040+128*(lane-1));
}
/* Compare payload only. The other H bank and the RGB pad belong to
 * the native writer. No reads through the direct device selector. */
#ifdef Z5_V052
static bool ux_lut_changed(unsigned engine,const UxTable *active) {
    uintptr_t ram=ux_lut_ram(engine);
    if (!ram) return false;
    for (unsigned i=1;i<=9;i++) {
        const uint16_t *want=i>6 ? active->rgb[i-7]:active->h[i-1];
        const volatile uint16_t *p=(const volatile uint16_t *)ux_lane(ram,i);
        for (unsigned j=0;j<(i>6 ? 65u:32u);j++)
            if (p[j]!=want[j]) return true;
    }
    return false;
}
#else
static bool ux_lut_changed(unsigned engine) {
    uintptr_t ram=ux_lut_ram(engine);
    if (!ram) return false;
    for (unsigned i=1;i<=9;i++) {
        const uint16_t *want=i>6 ? ux.custom.rgb[i-7]:ux.custom.h[i-1];
        const volatile uint16_t *p=(const volatile uint16_t *)ux_lane(ram,i);
        for (unsigned j=0;j<(i>6 ? 65u:32u);j++)
            if (p[j]!=want[j]) return true;
    }
    return false;
}
#endif
static uintptr_t ux_prior_lane(unsigned engine,unsigned lane) {
    if (!lane || lane>9) return 0;
    uintptr_t ram=ux_lut_ram(engine);
    if (!ram) return 0;
    bool rgb=lane>6;
    uintptr_t a=ux_lane(ram,lane);
    for (unsigned j=0;j<(rgb ? 65u:32u);j++) {
        if (UX_H(a+2*j)>(rgb ? 4095u:1023u)) return 0;
    }
    if (rgb && UX_H(a+130)) return 0;
    return a;
}
#ifdef Z5_V052
static unsigned ux_neutral(uintptr_t v,unsigned bind,unsigned *slot) {
#else
static unsigned ux_neutral(uintptr_t v) {
#endif
    unsigned kind=UX_U(v+4),why=0;
    if (kind<5 || kind>11) why|=UXP_KIND;
    if (UX_Q(v+0x420) || UX_Q(v+0x428) || UX_Q(v+0x430) || UX_Q(v+0x438)) why|=UXP_DUAL;
    if (UX_B(0xa03435e28ull)) why|=UXP_VIDEO;
    uintptr_t state=UX_Q(v+0x458);
    if ((state&7) || !ux_ddr(state,0xa60)) return why|UXP_STATE;
    if (kind!=UX_U(state+16)) why|=UXP_KIND_PAIR;
    /* 40E6349C dispatches on M OR T OR the third lane. 40E5A27C
     * and 40E5A2B8 independently omit M/T from a single-path job. */
    uintptr_t m=UX_Q(v+0x400),t=UX_Q(v+0x418);
    if (UX_B(state+0x54) ? !ux_readable(m,0x1fc) : m!=0) why|=UXP_M;
    if (UX_B(state+0x55) ? !ux_readable(t,0x3c84) : t!=0) why|=UXP_T;
    uintptr_t f=UX_Q(state+0xa58);
    if ((f&3) || !ux_readable(f,0x2cc1)) return why|UXP_F;
    if (UX_B(f+0x2cc0)) why|=UXP_PAIR;
#ifdef Z5_V052
    if (bind) {
        /* Curve-less custom slots can share the stock base descriptor.
         * Only an exact C1..C9 curve record identifies a unique slot. */
        *slot=em_slot(ux_field(f+0x4f0));
        return *slot ? why:why|UXP_CURVE;
    }
#endif
    if (UX_H(f+0x4e0)!=0x3c2) why|=UXP_TYPE;
    if (ux_field(f+0x4e8)!=0x43f728e0) why|=UXP_DESC;
    if (ux_field(f+0x4f0)) why|=UXP_CURVE;
    if (!zsp_equal((const uint8_t *)(f+0x3f0),(const uint8_t *)0x43f728fc,80)) why|=UXP_TUNED;
    return why;
}
#endif
#if defined(Z5_DEV) && defined(Z5_V060)
static _Atomic unsigned grade_count[2];
#endif
#ifdef Z5_DEV
__attribute__((noinline)) void ux_preview_stats(unsigned v[5]) {
    v[0]=ux.calls;
#ifdef Z5_V060
    v[1]=grade_count[0];
    v[2]=grade_count[1];
#else
    v[1]=ux.neutral_ok;
    v[2]=ux.overrides[0]+ux.overrides[1];
#endif
    /* Show OFF immediately, even if packing has stopped. At zero
     * strength v060 distinguishes bypass from a disabled switch. */
#ifdef Z5_V060
    v[3]=!(ux_mode()&UX_LUT) ? UXP_OFF:
         em_unpack(ux_options()).step>=5 ? UXP_ZERO:ux.last_reject_mask;
#elif defined(Z5_V052)
    v[3]=(ux_mode()&UX_LUT) && em_unpack(ux_options()).step<5 ? ux.last_reject_mask:UXP_OFF;
#else
    v[3]=(ux_mode()&UX_LUT) ? ux.last_reject_mask:UXP_OFF;
#endif
    v[4]=ux.observed_ctrl;
}
#endif
static void ux_preview(const uintptr_t *x,unsigned mode) {
    unsigned engine=(unsigned)x[20];
    uintptr_t v=x[21],y=x[22];
#ifdef Z5_V060
    (void)mode;
    v060_color(v,y,engine);
#else
#ifdef Z5_DEV
    z5_add(&ux.calls,1);
#endif
    if (engine>1 || y!=0xa03cc1908ull+engine*0xb68u) {
#ifdef Z5_DEV
        if (mode&UX_LUT) ux.last_reject_mask=UXP_JOB;
#endif
        return;
    }
    bool dirty=atomic_load(&ux.dirty[engine])!=0;
    unsigned why=(mode&UX_LUT) ? 0:UXP_OFF;
#ifdef Z5_DEV
    if (why) ux.last_reject_mask=0;
#endif
    if (!dirty && why) return;
    uintptr_t caller=UX_Q((uintptr_t)x+208+40);
    if (!atomic_load(&ux.valid)) why|=UXP_INVALID;
    if (v!=(engine ? 0xa03cca998ull:0xa03ccae08ull)) why|=UXP_JOB;
    if (caller!=(engine ? 0x40e6353c:0x40e63508)) why|=UXP_CALLER;
#ifdef Z5_V052
    unsigned options=ux_options(),slot=0;
    EmuOptions settings_snapshot=em_unpack(options);
    if (settings_snapshot.step==5) why|=UXP_OFF;
    if (!why) why=ux_neutral(v,settings_snapshot.bind,&slot);
    unsigned index=settings_snapshot.index;
    if (slot && em.channel[slot-1]) index=em.channel[slot-1]-1u;
    const UxTable *recipe=ux_recipe(index);
#else
    if (!why) why=ux_neutral(v);
#endif
#ifdef Z5_DEV
    if (!why) z5_add(&ux.neutral_ok,1);
#endif
    static const unsigned offsets[]={0x318,0x390,0x3a0,0x3b0,0x3c0,0x3d0,0x3e0,0x3f8,0x400,0x408};
    /* No M1 yet: leave an uninitialised baseline and the entire job
     * untouched. A later M frame can capture the missing LUTs from RAM. */
    if (!dirty && (why || !UX_Q(y+offsets[0]))) {
#ifdef Z5_DEV
        if (why) ux.last_reject_mask=why;
#endif
        return;
    }
    UxTable *native=&ux.stock[engine];
    unsigned cursor=0;
    bool header=dirty,reload=!dirty;
    for (unsigned i=0;i<10;i++) {
        unsigned bytes=i==0 ? 20:i<=6 ? 64:130;
        uintptr_t src=UX_Q(y+offsets[i]);
        if (i && src) reload=true;
        /* Only a cold missing lane can be recovered from RAM. Once
         * dirty the RAM lane may already contain our own override. */
        if (!src && !dirty && !why && header) src=ux_prior_lane(engine,i);
        if (src && ux_readable(src,bytes)) {
            memcpy((uint8_t *)native+cursor,(const void *)src,bytes);
            if (!i) header=true;
        } else if (src || !dirty) {
            why|=1u<<(22+i);
            if (src) why|=UXP_SOURCE;
        }
        cursor+=bytes;
    }
#ifdef Z5_V052
    if (!why && header && recipe->control && native->control!=recipe->control)
        why|=UXP_CONTROL;
    EmuEngine *state=&em.engine[engine];
    unsigned gen=atomic_load_explicit(&state->generation,memory_order_acquire);
    UxTable *active=(gen&1) ? &ux.inherited[engine]:&state->alternate;
    if (!why && !reload) reload=state->options!=options || state->recipe!=index ||
        state->slot!=slot || ux_lut_changed(engine,active);
    if (!why && (reload || (recipe->control && UX_Q(y+offsets[0])))) {
        /* One writer per engine under C120's pack/submit lock. Neither
         * another engine nor the SD task writes to either half. */
        UxTable *next=(gen&1) ? &state->alternate:&ux.inherited[engine];
        em_synth(next,native,recipe,100-20*settings_snapshot.step,
                 settings_snapshot.tone,em_warmth(settings_snapshot.warmth));
#ifdef Z5_V060
        /* Complete the inactive bank and make its lines visible before
         * publishing the new generation. The second engine switches on
         * its own next pack, retaining the previous film until then. */
        batt_hud_dcache_cvac(next,sizeof *next);
#endif
        state->options=options;
        state->recipe=index;
        state->slot=slot;
        active=next;
        atomic_store_explicit(&state->generation,gen+1,memory_order_release);
    }
    if (!ux_live() || ((mode&UX_LUT) && !(ux_mode()&UX_LUT))) why|=UXP_RETIRED;
#ifdef Z5_DEV
    if (header) ux.observed_ctrl=native->control;
    if (why && !(why&UXP_OFF)) ux.last_reject_mask=why;
#endif
    if (!dirty && why) return;
    /* C120 clears Y before packing. Publishing even one LUT pointer
     * makes 40CA2974 set bit 4 again. Leave sparse jobs sparse. */
    if (!why && !reload) {
        if (recipe->control && UX_Q(y+offsets[0]))
            UX_Q(y+offsets[0])=(uintptr_t)active;
        return;
    }
    const UxTable *chosen=why ? native:active;
    cursor=0;
    for (unsigned i=0;i<10;i++) {
        /* A wildcard refresh never replaces the current M1 pointer.
         * On restore, only backfill omissions, preserving native ROM. */
        if (why ? !UX_Q(y+offsets[i]) : (i || !dirty || recipe->control || !UX_Q(y+offsets[0])))
            UX_Q(y+offsets[i])=(uintptr_t)chosen+cursor;
        cursor+=i==0 ? 20:i<=6 ? 64:130;
    }
#else
    if (header && ux.valid && ux.custom.control && native->control!=ux.custom.control)
        why|=UXP_CONTROL;
    if (!why && !reload) reload=ux_lut_changed(engine);
    if (!ux_live() || ((mode&UX_LUT) && !(ux_mode()&UX_LUT))) why|=UXP_RETIRED;
#ifdef Z5_DEV
    if (header) ux.observed_ctrl=native->control;
    if (why && !(why&UXP_OFF)) ux.last_reject_mask=why;
#endif
    if (!dirty && why) return;
    /* C120 clears Y before packing. Publishing even one LUT pointer
     * makes 40CA2974 set bit 4 again. Leave sparse jobs sparse. */
    if (!why && !reload) {
        if (ux.custom.control && UX_Q(y+offsets[0]))
            UX_Q(y+offsets[0])=(uintptr_t)&ux.custom;
        return;
    }
    const UxTable *chosen=why ? native:&ux.custom;
    if (!dirty && !ux.custom.control) {
        /* Zero is a wildcard for the entire native matrix, not just
         * the first halfword. The SD table remains immutable. */
        UxTable *work=&ux.inherited[engine];
        memcpy(work,native,20);
        memcpy((uint8_t *)work+20,(const uint8_t *)&ux.custom+20,sizeof(*work)-20);
        chosen=work;
    }
    cursor=0;
    for (unsigned i=0;i<10;i++) {
        /* A wildcard refresh never replaces the current M1 pointer.
         * On restore, only backfill omissions, preserving native ROM. */
        if (why ? !UX_Q(y+offsets[i]) : (i || !dirty || ux.custom.control))
            UX_Q(y+offsets[i])=(uintptr_t)chosen+cursor;
        cursor+=i==0 ? 20:i<=6 ? 64:130;
    }
#endif
    atomic_store(&ux.dirty[engine],!why);
    if (!why) z5_add(&ux.overrides[engine],1);
    else z5_add(&ux.restores[engine],1);
#endif
}
