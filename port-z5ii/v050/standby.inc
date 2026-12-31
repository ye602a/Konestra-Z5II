// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* Included by the sole route publisher, flush_task. */
#ifdef Z5_V060
static bool v060_recheck_af;

/* The font consumer and E1 restoration callback may survive event 11.
 * An occupied slot is reusable only by its existing publisher. */
static bool v060_arm_slot(_Atomic uintptr_t *slot,uintptr_t fn) {
    return !v050_closed() && (atomic_load(slot)==fn || v050_arm(slot,fn));
}

static void v060_resume_af(void) {
    /* Keep the resident owner pinned. If DataService restarted, let the
     * normal AF transaction validate the model, translation and lease again.
     * Never take an extra staging allocation or supersede a user request. */
    if (!v060_recheck_af) return;
    unsigned slot=zsp_log.active;
    if (!slot || zsp_log.request || zsp_log.revoked || (atomic_load(&settings)&M3_SAFE)) {
        v060_recheck_af=false;
        return;
    }
    if (!ticket() || !af_owner || !fk_boot_ready() || M5_READY!=1 || (M5_RESET&1) ||
        !m5_open(M5_LOAD(af_owner->m.epoch)) || af_owner->m.diag.hs!=M5_RX5) return;
    v060_recheck_af=false;
    zsp_log.result=af_change(slot,af_options);
}
#else
static bool v050_producer_paused(void) { return false; }
#endif

static bool v050_rearm_routes(void) {
    if (!v050_running() || atomic_load(&slim.live)!=1 || !owner_live()) return false;
    if (atomic_load(PTR(0x6b0))!=(uintptr_t)v050_format &&
        !v050_arm(PTR(0x6b0),(uintptr_t)v050_format)) return false;
    if (atomic_load(PTR(0x748))!=(uintptr_t)v050_format_mbr &&
        !v050_arm(PTR(0x748),(uintptr_t)v050_format_mbr)) return false;
    if (slim.language && atomic_load(PTR(0x6b8))!=(uintptr_t)v050_language &&
        !v050_arm(PTR(0x6b8),(uintptr_t)v050_language)) return false;
    if (slim.angle!=UINT32_MAX && atomic_load(PTR(V050_VIDEO))!=(uintptr_t)v050_copy &&
        !v050_arm(PTR(V050_VIDEO),(uintptr_t)v050_copy)) return false;
    if (!atomic_load(&format_requested) &&
        atomic_load(PTR(V051_ROUTE))!=(uintptr_t)ux_route &&
        !v050_arm(PTR(V051_ROUTE),(uintptr_t)ux_route)) return false;
#ifdef Z5_V060
    if (!v060_rearm_after_wake()) return false;
#endif
    return v050_rearm_menu()!=0;
}

static bool v050_wait_wake(uint64_t *since) {
    uint32_t stop=atomic_load(W(0x6a8));
#ifdef Z5_V060
    /* A producer stop can precede SysC event 11. Close the same reader
     * gate first, without overwriting an eject/terminal transition. */
    bool producer=v050_producer_paused();
    if (!stop && !z5_compare32(W(0x6a8),&stop,1u) && atomic_load(W(0x6a8))!=1u) return false;
    if (atomic_load(W(0x6a8))!=1u) return false;
    atomic_store(PTR(0x680),0);
    atomic_store(PTR(V051_ROUTE),0);
    v060_pause_standby();
#else
    if (stop!=1u) return false;
    batt_hud_wipe();
#endif
    wd_pause_standby();
    if (!v050_producer_paused() && owner_live() && (atomic_load(&settings)&M3_PENDING)) {
        if (v050_window(W(0x6d8),now_ms(),since,usable(guard),true)) z5_add(&slim.recovered,1);
        if (!atomic_load(W(0x6d8))) {
            draining_settings=true;
            settings_tick();
            draining_settings=false;
        }
    }
    uint64_t start=now_ms();
    bool saw_ev11=false, confirmed=false;
    for (;;) {
        uint32_t cc=atomic_load(W(0x6cc));
        if (cc) saw_ev11=true;
#ifdef Z5_V060
        bool paused=v050_producer_paused();
        producer |= paused;
        if (atomic_load(W(V050_RMW_FAULT)) || z5_cancelled(guard)) return false;
#else
        bool paused=*(const volatile uint8_t *)0xa03d34711==1u;
#endif
        int dec=wd_standby_decision(atomic_load(W(0x6a8)),cc,saw_ev11,now_ms()-start,
                                     owner_live(),(atomic_load(W(4))&4) || atomic_load(&slim.stop),
                                     paused);
        if (dec<0) return false;
        bool ready=dec>0 && usable(guard);
        if (ready && confirmed) {
            uint32_t one=1u;
            if (!z5_compare32(W(0x6a8),&one,0u)) return false;
            bool armed=!v050_producer_paused() && !atomic_load(W(0x6cc)) &&
                       v050_rearm_routes();
            if (!owner_live() || atomic_load(&slim.stop)) return false;
            if (!atomic_load(W(0x6a8)) && !atomic_load(W(0x6cc)) && !v050_producer_paused()) {
                if (!armed) return false;
#ifdef Z5_V060
                v060_recheck_af |= producer;
                if (ticket()) af_refresh_icons();
#endif
                z5_add(&slim.wakes,1);
                return true;
            }
            /* A second standby raced route publication. Re-enter the park
             * path from the outer loop, including its quiesce and gates. */
#ifdef Z5_V060
            v060_recheck_af |= producer;
#endif
            uint32_t zero=0;
            return atomic_load(W(0x6a8))==1u || z5_compare32(W(0x6a8),&zero,1u);
        }
        confirmed=ready;
        if (fx_port_task_delay_ticks(10)!=FX_OK) return false;
    }
}
