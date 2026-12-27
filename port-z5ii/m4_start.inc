// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* Included by the SD Port and its host test. The installed resident consumes
 * four backoff polls before a fifth call can attempt a new transaction. */
static bool m4_start_live(void) {
    return running() && same_card(NULL) && atomic_load(W(0x758))==1;
}
static bool m4_start_busy(void) {
    M4Status s=m4_status();
    return s.state==1 && s.error==17;
}
static void m4_first_poll(void) {
    (void)monitor754(false);
    if (!m4_start_busy() || !m4_start_live()) return;
    /* Consume the first scan-only backoff slot now. Each following call
     * requires a successful delay, including the actual retry at tick 100. */
    (void)monitor754(false);
    for (unsigned i=0;i<4 && m4_start_busy() && m4_start_live();++i) {
        if (fx_port_task_delay_ticks(25)!=FX_OK || !m4_start_live()) break;
        (void)monitor754(false);
    }
}
bool z5_m4_stage_released(void) {
    return alias && atomic_load(W(0x7cc)) && atomic_load(W(0x7d4));
}
static bool m4_settle(void) {
    /* topsize excludes reusable free chunks. Never add the presumed
     * staging size to the tail. Keep checking each actual allocation. */
    for (unsigned i=0;m4_start_live();++i) {
        unsigned tail=z5_pool_remaining();
        if (tail<Z5_VNVM_FLOOR) break;
        if (!z5_m4_stage_released() || tail>=Z5_FLOOR+524288u ||
            tail>=Z5_VNVM_FLOOR+Z5_MENU_RESERVE || i==10) {
            atomic_store(W(0x7dc),tail);
            return true;
        }
        if (fx_port_task_delay_ticks(50)!=FX_OK) break;
        atomic_fetch_add(W(0x7d8),1);
    }
    atomic_fetch_or(W(4),4);
    return false;
}
