// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "m3_power_status_compat.h"
#ifdef Z5_V050
#include "z5_atomic.h"
#endif

_Static_assert(offsetof(PortPowerInfo, refused) == 24 && sizeof(PortPowerInfo) == 32,
               "power service v1");

static unsigned find_owner(const M3Power *p, uint64_t owner)
{
    unsigned i = 0;
    while (i < M3_POWER_USERS && p->users[i].owner != owner) ++i;
    return i;
}

FxResult m3_power_attach(M3Power *p, uint64_t owner)
{
    if (!owner) return FX_ARGUMENT;
    if (find_owner(p, owner) != M3_POWER_USERS) return FX_OK;
    unsigned i = find_owner(p, 0);
    if (i == M3_POWER_USERS) return FX_BUDGET;
    p->users[i].owner = owner;
    return FX_OK;
}

void m3_power_detach(M3Power *p, uint64_t owner)
{
    unsigned i = find_owner(p, owner);
    if (i < M3_POWER_USERS) {
        atomic_store_explicit(&p->users[i].floor, 0, memory_order_release);
        p->users[i].owner = 0;
    }
}

void m3_power_panic(M3Power *p, uint64_t owner)
{
    m3_power_detach(p, owner);
}

static uint32_t highest(const M3Power *p)
{
    uint32_t high = 0;
    for (unsigned i = 0; i < M3_POWER_USERS; ++i) {
        uint32_t f = atomic_load_explicit(&p->users[i].floor, memory_order_acquire);
        if (f > high) high = f;
    }
    return high;
}

static void judge(const M3Power *p, PortPowerInfo *info)
{
    Z5PowerSnapshotV1 s;
    Z5External ext;
    info->source = PORT_POWER_UNKNOWN;
    info->percent = PORT_POWER_NO_PERCENT;
    info->flags = 0;
    if (!p->read(p->cache, &s, &ext)) return;
    if (ext.known && ext.active) {
        info->source = PORT_POWER_EXTERNAL;
        return;
    }
    if (s.abi != Z5_POWER_ABI || s.bytes != sizeof s || s.valid != 1 ||
        s.battery_status != Z5_BATT_OK ||
        s.active_slot >= (s.grip_attached == 1 ? 3 : 1)) return;
    const Z5PowerSlotV1 *slot = &s.slot[s.active_slot];
    if (slot->valid != 1 || slot->charge_pct > 100) return;
    info->source = PORT_POWER_BATTERY;
    info->percent = slot->charge_pct;
    bool empty = p->exhausted && p->exhausted(&s);
    if (empty) info->flags = PORT_POWER_EXHAUSTED;
    if (info->floor && (empty || info->percent < info->floor)) {
        info->flags |= PORT_POWER_HOLD_FILES;
        if (empty) info->flags |= PORT_POWER_HOLD_SETTINGS;
    }
}

bool m3_power_refuses_write(M3Power *p, uint32_t kind)
{
    PortPowerInfo info;
    info.floor = highest(p);
    if (!info.floor) return false;
    judge(p, &info);
    uint32_t mask = kind == M3_WRITE_SETTINGS ? PORT_POWER_HOLD_SETTINGS : PORT_POWER_HOLD_FILES;
    if (!(info.flags & mask)) return false;
#ifdef Z5_V050
    z5_add(&p->refused,1);
#else
    atomic_fetch_add_explicit(&p->refused, 1, memory_order_relaxed);
#endif
    return true;
}

bool m3_power_file_refused(void *ctx)
{
    return m3_power_refuses_write(ctx, M3_WRITE_FILE);
}

FxResult m3_power_call(M3Power *p, uint64_t owner, const FxServiceRequest *q, FxServiceReply *a)
{
    unsigned i = find_owner(p, owner);
    if (!owner || i == M3_POWER_USERS) return FX_STALE;
    if (!q || !a || q->arg[3]) return FX_ARGUMENT;
    a->bytes = 0;
    if (q->arg[2] == PORT_POWER_FLOOR) {
        PortPowerFloor want;
        if (q->bytes != sizeof want) return FX_ARGUMENT;
        for (size_t j = 0; j < sizeof want; ++j) ((unsigned char *)&want)[j] = q->data[j];
        if (want.reserved || want.percent > PORT_POWER_FLOOR_MAX) return FX_ARGUMENT;
        atomic_store_explicit(&p->users[i].floor, want.percent, memory_order_release);
    } else if (q->arg[2] != PORT_POWER_READ || q->bytes) return FX_ARGUMENT;
    PortPowerInfo info;
    info.abi = PORT_POWER_VERSION;
    info.bytes = sizeof info;
    info.floor = highest(p);
    judge(p, &info);
    info.refused = atomic_load_explicit(&p->refused, memory_order_relaxed);
    info.reserved = 0;
    for (size_t j = 0; j < sizeof info; ++j) a->data[j] = ((const unsigned char *)&info)[j];
    a->bytes = sizeof info;
    return FX_OK;
}
