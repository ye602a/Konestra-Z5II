// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* All three pack sites are called AFTER DDF0, before the native submit.
 * The selected S2 payload distinguishes a still job from a Live View job,
 * including initialisation. The site alone does not. */
static unsigned color_match(uintptr_t v,bool still,unsigned policy,unsigned *slot) {
    if (!policy) return 0;
    uintptr_t f=UX_Q(v+0x460),l=UX_Q(v+0x458);
    bool be=still && f;
    uintptr_t ctx=be?f:l;
    unsigned off=be?0x710:0xa58;
    if ((ctx&7) || !ux_ddr(ctx,off+8)) return UXP_STATE;
    uintptr_t p=UX_Q(ctx+off);
    off=be?0x300:0x3d0;
    if ((p&3) || !ux_ddr(p,off+0x128)) return UXP_F;
    p+=off;
    if (policy==2) {
        *slot=em_slot(ux_field(p+0x120));
        return *slot ? 0:UXP_CURVE;
    }
    if (UX_H(p+0x110)!=0x3c2) return UXP_TYPE;
    return ux_field(p+0x118)==0x43f728e0 ? 0:UXP_DESC;
}

static unsigned color_pack(uintptr_t v,uintptr_t y,unsigned e) {
    unsigned options=ux_options(),slot=0;
    EmuOptions opt=em_unpack(options);
    bool dirty=ux.dirty[e],still=UX_Q(v+0x410) || UX_Q(v+0x3f8) ||
        (UX_Q(v+0x460) && !UX_Q(v+0x458));
    unsigned why=!(ux_mode()&UX_LUT) || opt.step>=5 || !ux_live() ? UXP_OFF:
        !ux.valid ? UXP_INVALID:color_match(v,still,v60.policy,&slot);
    unsigned index=slot && em.channel[slot-1] ? em.channel[slot-1]-1u:opt.index;
    if (!why && index>=em.count) why=UXP_INVALID;
    if (why && !dirty) return why;
    const UxTable *film=why ? NULL:ux_recipe(index);
    UxTable *stock=&ux.stock[e];
    uintptr_t src[10];
    /* Y is sparse. Recover a cold lane only from the RAM selector. Until
     * the bank is restored never regard our own RAM image as native. */
    for (unsigned i=0;i<10;i++) {
        src[i]=UX_Q(y+e1_offsets[i]);
        if (i && !src[i] && !dirty) src[i]=ux_prior_lane(e,i);
        if (src[i] && !ux_readable(src[i],e1_bytes(i))) return UXP_SOURCE|(1u<<(22+i));
        if (!src[i] && !dirty && i) return 1u<<(22+i);
    }
    for (unsigned i=0,pos=0;i<10;pos+=e1_bytes(i++))
        if (src[i]) memcpy((uint8_t *)stock+pos,(const void *)src[i],e1_bytes(i));
    /* A wildcard inherits the native WB/matrix even when M is absent.
     * Never manufacture an M pointer for a LUT-only submission. */
    bool matrix=film && film->control;
    if (matrix && ((!src[0] && !v60.matrix_owned[e]) || stock->control!=film->control))
        why=UXP_CONTROL;
    if (!ux_live() || !(ux_mode()&UX_LUT)) why=UXP_RETIRED;
    if (!dirty && why) return why;
    EmuEngine *state=&em.engine[e];
    unsigned gen=state->generation;
    UxTable *dst=(gen&1)?&state->alternate:&ux.inherited[e];
    if (why) *dst=*stock;
    else {
        em_synth(dst,stock,film,100-20*opt.step,opt.tone,em_warmth(opt.warmth));
        state->options=options;
        state->recipe=index;
        state->slot=slot;
    }
    batt_hud_dcache_cvac(dst,sizeof *dst);
    uintptr_t native_m=UX_Q(y+0x318);
    e1_publish(y,dst);
    if ((why || !matrix) && (!v60.matrix_owned[e] || native_m)) UX_Q(y+0x318)=native_m;
    v60.matrix_owned[e]=!why && matrix;
    state->generation=gen+1;
    ux.dirty[e]=!why;
    if (why) z5_add(&ux.restores[e],1);
    else z5_add(&ux.overrides[e],1);
#ifdef Z5_DEV
    ux.observed_ctrl=stock->control;
    if (!why) z5_add(&grade_count[still],1);
#endif
    return why;
}

static void v060_color(uintptr_t v,uintptr_t y,unsigned e) {
    if (em_writer) return;
    unsigned idle=0,why=UXP_JOB;
    if (e<2 && y==0xa03cc1908ull+0xb68u*e && !(v&7) && ux_ddr(v,0x468) &&
        z5_compare32(&v60.packed[e],&idle,1)) {
        why=color_pack(v,y,e);
        v60.packed[e]=0;
        if (slim.stop && !ux.dirty[0] && !ux.dirty[1] && !v60.packed[e^1])
            atomic_store(PTR(V60_CTRL_E1_STILL_2A),0);
    }
#ifdef Z5_DEV
    z5_add(&ux.calls,1);
    if (why && why!=UXP_OFF && why!=UXP_RETIRED) ux.last_reject_mask=why;
#else
    (void)why;
#endif
}
static void v060_e1_mipu_hook(uintptr_t v,uintptr_t y,unsigned e) {
    if (!z5_pin(&af_preview_refs)) return;
    v060_color(v,y,e);
    z5_drop(&af_preview_refs,1);
}
