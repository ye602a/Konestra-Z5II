// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* All three pack sites are called AFTER DDF0, before the native submit.
 * The selected S2 payload distinguishes a still job from a Live View job,
 * including initialisation. The site alone does not. */
static unsigned color_match(uintptr_t v,bool still,unsigned policy,unsigned *slot) {
    *slot=0;
    if (!policy) return 0;
    if (policy>2) return UXP_STATE;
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
    /* A custom curve may share the Neutral base descriptor. */
    if (em_slot(ux_field(p+0x120))) return UXP_CURVE;
    if (UX_H(p+0x110)!=0x3c2) return UXP_TYPE;
    return ux_field(p+0x118)==0x43f728e0 ? 0:UXP_DESC;
}

/* Engine 0 also handles LV. Do not seed a sparse JPEG from an LV
 * snapshot, or use a selector left over from the previous submission:
 * CA2048 does not select this job's destination until AFTER the hook.
 * The private output banks and dirty bit follow the physical engine. */
/* Both FE (E64C84) and BE (E77874/E774D8) use engine zero.
 * Only that engine needs a second logical snapshot. */
static UxTable still_stock;
static bool color_initialized[2][2],color_has_m[2][2];
static bool color_last_still[2];

static unsigned color_pack(uintptr_t v,uintptr_t y,unsigned e) {
    bool still=UX_Q(v+0x410) || UX_Q(v+0x3f8) ||
        (UX_Q(v+0x460) && !UX_Q(v+0x458));
    bool dirty=ux.dirty[e];
    UxTable *stock=still && !e ? &still_stock:&ux.stock[e];
    if (e) color_initialized[e][!still]=color_has_m[e][!still]=false;
    bool init=color_initialized[e][still];
    uintptr_t src[E1_CHANNELS];
    unsigned supplied=0;
    for (unsigned i=0;i<E1_CHANNELS;i++) {
        src[i]=UX_Q(y+e1_offsets[i]);
        if (!src[i]) continue;
        if (!ux_readable(src[i],e1_bytes(i))) return UXP_SOURCE|(1u<<(22+i));
        supplied|=1u<<i;
    }
    /* Capture even while disabled or on a different PC. Only the
     * first omission of a lane needs a synthetic identity. Never turn
     * an identity into a claim that a native matrix was observed. */
    for (unsigned i=0,pos=0;i<E1_CHANNELS;pos+=e1_bytes(i++)) {
        if (src[i]) memcpy((uint8_t *)stock+pos,(const void *)src[i],e1_bytes(i));
        else if (!init && i) {
            if (i<=6) {
                for (unsigned k=0;k<32;k++) stock->h[i-1][k]=(i==1 || i==4) ? 256:0;
            } else {
                for (unsigned k=0;k<65;k++) stock->rgb[i-7][k]=(uint16_t)(k==64 ? 4095:k*64);
            }
        }
    }
    color_initialized[e][still]=true;
    if (src[0]) color_has_m[e][still]=true;
#ifdef Z5_DEV
    if (src[0]) ux.observed_ctrl=stock->control;
#endif
    unsigned options=ux_options(),slot=0;
    unsigned mode=ux_mode(),policy=v60.policy;
    unsigned draft=still ? 0:atomic_load(&film_draft);
    if (draft) {
        mode=draft&FILM_ON ? UX_LUT:0;
        options=draft&FILM_BITS;
        policy=film_policy(draft);
    }
    EmuOptions opt=em_unpack(options);
    unsigned why=!(mode&UX_LUT) ? UXP_OFF:opt.step>=5 ? UXP_ZERO:
        !ux_live() ? UXP_RETIRED:!ux.valid ? UXP_INVALID:color_match(v,still,policy,&slot);
    unsigned index=slot && em.channel[slot-1] ? em.channel[slot-1]-1u:opt.index;
    if (!why && index>=em.count) why=UXP_INVALID;
    bool alternate=draft && index!=em_unpack(ux_options()).index && index==opt.index;
    if (alternate && film_ready!=index+1u) why=UXP_INVALID;
    const UxTable *film=why ? NULL:alternate ? &film_table:ux_recipe(index);
    bool matrix=film && film->control;
    if (matrix && ((!src[0] && (!v60.matrix_owned[e] || color_last_still[e]!=still)) ||
                   stock->control!=film->control)) why=UXP_CONTROL;
    if (!why && (!ux_live() || (draft ? draft!=film_draft:!(ux_mode()&UX_LUT)))) why=UXP_RETIRED;
    if (why && !dirty) return why;

    EmuEngine *state=&em.engine[e];
    unsigned gen=state->generation;
    UxTable *dst=(gen&1)?&state->alternate:&ux.inherited[e];
    /* Reuse a fully cleaned bank on stable sparse jobs. A fresh
     * native LUT, physical pipe switch or settings edit invalidates it. */
    bool reuse=!why && dirty && !matrix && !v60.matrix_owned[e] &&
        !(supplied&0x3feu) && color_last_still[e]==still &&
        state->options==options && state->recipe==index && state->slot==slot;
    bool release_m=v60.matrix_owned[e] && (!matrix || why) && !src[0];
    if (reuse) dst=(gen&1)?&ux.inherited[e]:&state->alternate;
    else if (why) *dst=*stock;
    else {
        em_synth(dst,stock,film,100-20*opt.step,opt.tone,em_warmth(opt.warmth));
        state->options=options;
        state->recipe=index;
        state->slot=slot;
    }
    if (release_m && color_last_still[e]!=still && !color_has_m[e][still]) {
        const UxTable *old=still || e ? &ux.stock[e]:&still_stock;
        memcpy(dst,old,e1_bytes(0));
    }
    /* FE50 has already consumed the flags. CA2974 checks these pointers
     * directly and sets 0x10. Re-publish on sparse frames too. Leave
     * Nikon's other bank, M1/WB and any fresh stock restore lanes alone. */
    if (draft && film_draft!=draft) return UXP_RETIRED;
    if (!reuse) batt_hud_dcache_cvac(dst,sizeof *dst);
    e1_publish(y,dst);
    if ((!matrix || why) && !release_m) UX_Q(y+e1_offsets[0])=src[0];
    if (why) for (unsigned i=1;i<E1_CHANNELS;i++)
        if (src[i]) UX_Q(y+e1_offsets[i])=src[i];
    v60.matrix_owned[e]=!why && matrix;
    color_last_still[e]=still;
    if (!reuse) state->generation=gen+1;
    ux.dirty[e]=!why;
    if (why) z5_add(&ux.restores[e],1);
    else z5_add(&ux.overrides[e],1);
#ifdef Z5_DEV
    if (!why) z5_add(&grade_count[still],1);
#endif
    return why;
}

static void v060_color(uintptr_t v,uintptr_t y,unsigned e) {
    unsigned idle=0,why=UXP_JOB;
    if (e<2 && y==0xa03cc1908ull+0xb68u*e && !(v&7) && ux_ddr(v,0x468) &&
        z5_compare32(&v60.packed[e],&idle,1)) {
        why=em_writer ? UXP_BUSY:color_pack(v,y,e);
        v60.packed[e]=0;
        if (slim.stop && !ux.dirty[0] && !ux.dirty[1] && !v60.packed[e^1])
            atomic_store(PTR(V60_CTRL_E1_STILL_2A),0);
    }
#ifdef Z5_DEV
    z5_add(&ux.calls,1);
    /* Sticky within an enabled run so a following good LV frame does
     * not erase a JPEG rejection. The settings worker clears on edits. */
    if (why && why!=UXP_OFF && why!=UXP_ZERO) ux.last_reject_mask=why;
#else
    (void)why;
#endif
}
static void v060_e1_mipu_hook(uintptr_t v,uintptr_t y,unsigned e) {
    if (!z5_pin(&af_preview_refs)) return;
    v060_color(v,y,e);
    z5_drop(&af_preview_refs,1);
}
