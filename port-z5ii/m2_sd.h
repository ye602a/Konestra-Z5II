// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#ifndef Z5_M2_SD_H
#define Z5_M2_SD_H
#include "fenestra_platform.h"
#include "z5_power_status.h"

extern Z5PowerCache z5_power_cache;

/* FX_BIND_CALL, subcommand 0, no arguments or input payload. */
static inline FxResult power_resource(uint32_t op, uint64_t *cookie, const FxServiceRequest *q,
                                      FxServiceReply *a) {
    if (!cookie) return FX_ARGUMENT;
    if (op == FX_RESOURCE_ATTACH) { *cookie = 1; return FX_OK; }
    if (*cookie != 1) return FX_STALE;
    if (op == FX_RESOURCE_DETACH) { *cookie = 0; return FX_OK; }
    if (op == FX_RESOURCE_PANIC) return FX_OK;
    if (op != FX_RESOURCE_CALL || !q || !a || q->arg[2] || q->arg[3] || q->bytes)
        return FX_ARGUMENT;
    Z5PowerSnapshotV1 s;
    if (!z5_power_hud_read_snapshot(&z5_power_cache, &s)) return FX_EMPTY;
#ifdef Z5_DYNAMIC
    memset(s.reserved, 0, sizeof s.reserved);
#endif
    memcpy(a->data, &s, sizeof s);
    a->bytes = sizeof s;
    return FX_OK;
}

static inline void power_title(char *out, size_t cap, const Z5PowerSnapshotV1 *s
#ifdef Z5_DYNAMIC
                               , Z5External ext
#endif
                               ) {
#ifdef Z5_DYNAMIC
    const char prefix[] = "Hello ";
#else
    const char prefix[] = "Hello | ";
#endif
    bool status_ok = s && (s->battery_status == Z5_BATT_OK ||
                           (s->battery_status == Z5_BATT_NONE &&
                            s->active_slot == Z5_BODY && s->usb_charge_state != 0));
    bool valid = status_ok && s->abi == Z5_POWER_ABI && s->bytes == sizeof *s && s->valid == 1 &&
                 s->active_slot < (s->grip_attached == 1 ? 3 : 1) &&
                 s->slot[s->active_slot].valid == 1 && s->slot[s->active_slot].charge_pct <= 100;
    if (!cap) return;
    size_t n = valid ? sizeof prefix - 1 : 5;
    if (n >= cap) n = cap - 1;
    memcpy(out, prefix, n);
    out[n] = 0;
#ifdef Z5_DYNAMIC
    if (valid) {
        char hud[32];
        z5_power_format_hud(s, hud, sizeof hud);
        const char *p = hud;
        if (hud[0] == 'B' && hud[1] == 'o' && hud[2] == 'd' && hud[3] == 'y' && hud[4] == ' ')
            p = hud + 5;
        while (*p && n + 1 < cap) out[n++] = *p++;
        out[n] = 0;
        if (ext.known && ext.active && n + 5 <= cap) memcpy(out + n, " EXT", 5);
    }
#else
    if (valid) z5_power_format_hud(s, out + n, cap - n);
#endif
}
#endif
