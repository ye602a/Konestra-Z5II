// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* Called only for the active slot. Track both SysC notification pairs.
 * A real removal or media error must still reach the emergency path. */
static inline int z5_format_event(_Atomic uint32_t *window, uint32_t event)
{
    if (event >= 29 && event <= 32) {
        unsigned bit = event < 31 ? 1u : 2u;
        if (event & 1) atomic_fetch_or(window, bit);
        else atomic_fetch_and(window, ~bit);
        return 1;
    }
    return event == 25 && atomic_load(window);
}
