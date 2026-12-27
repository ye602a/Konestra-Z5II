// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* Included only in the disposable full loader. SysC serializes mount start.
 * Never poll a drive or take a sleeping lock on this path. */
#ifdef Z5_M2_FULL
uint64_t fx_card_boot_dispatch(void *message, uint32_t synchronous) {
    const uint8_t *m = message;
    uint32_t event = m ? *(const uint32_t *)(m+FX_BOOT_EVENT_OFFSET) : UINT32_MAX;
    int shutdown = event == 8 || event == 11;
    int cancel = event == 9 || event == 12;
    int card = event >= 23 && event <= 32;
    uint32_t slot = card ? *(const uint32_t *)(m+40) : UINT32_MAX;
    uintptr_t alias = 0;
    if ((shutdown || cancel || card) && fx_card_boot_control_ready() && atomic_load(PHASE_R)) {
        alias = fx_card_boot_active_alias();
        if (!alias || !fx_card_boot_alias_live(FX_BOOT_CONTROL_ADDRESS,alias)) alias = 0;
    }
    if (alias) {
        int emergency = 0;
        if (card) {
            atomic_store(CTRL_W(alias,0x6a4),slot);
            if (slot > 1) emergency = 1;
            else if (atomic_load(CTRL_W(alias,0x6a0)) != slot ||
                     !z5_format_event(CTRL_W(alias,0x6d8),event)) {
                uint16_t prev = atomic_fetch_add((_Atomic uint16_t *)(alias+0x6ac+2*slot),1);
                emergency = prev == UINT16_MAX || (atomic_load(CTRL_W(alias,0x6a0)) == slot &&
                    (event == 24 || (event >= 26 && event <= 28)));
            }
        }
        if (emergency) {
            atomic_fetch_or(CTRL_W(alias,4),FX_BOOT_GATE_ABORT);
            atomic_store((_Atomic uintptr_t *)(alias+0x6b0),0);
        } else if (cancel) {
            uint32_t requested = 1;
            (void)atomic_compare_exchange_strong(CTRL_W(alias,0x6a8),&requested,0);
            atomic_store(CTRL_W(alias,0x6cc),0);
        } else if (shutdown) {
            uint32_t zero = 0;
            (void)atomic_compare_exchange_strong(CTRL_W(alias,0x6a8),&zero,1);
        }
        if (emergency) {
            atomic_store((_Atomic uintptr_t *)(alias+0x680),0);
            atomic_store(CTRL_W(alias,0x6b8),0);
#ifndef Z5_M5A
            atomic_store((_Atomic uintptr_t *)(alias+0x6c0),0);
#endif
        }
    }
    uint64_t result = fx_card_boot_original(message,synchronous);
    /* Diagnostic only. The monitor uses the DataService producer-stop byte. */
    if (alias && event == 11 && atomic_load(CTRL_W(alias,0x6a8)) == 1)
        atomic_store(CTRL_W(alias,0x6cc),1);
    if (!alias && event == 25 && slot <= 1) start(slot);
    return result;
}
#endif
