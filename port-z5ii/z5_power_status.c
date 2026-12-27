// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "z5_power_status.h"

_Static_assert(ATOMIC_LLONG_LOCK_FREE == 2 && ATOMIC_CHAR_LOCK_FREE == 2,
               "HUD requires always lock-free sequence and bytes");

void z5_power_cache_init(Z5PowerCache *cache)
{
    atomic_init(&cache->sequence, 0);
#ifdef Z5_DYNAMIC
    atomic_init(&cache->external, 0);
#endif
    for (size_t i = 0; i < sizeof cache->data / sizeof cache->data[0]; ++i)
        atomic_init(&cache->data[i], 0);
}

bool z5_power_poll_task_update(Z5PowerCache *cache, const Z5PowerSource *src)
{
    if (!cache || !src || !src->info || !src->status || !src->temperature)
        return false;

    /* Native calls finish before the odd sequence, including any mutex wait. */
#ifdef Z5_M2_FULL
    Z5RawPowerInfo140 raw = {0};
    uint32_t status = UINT32_MAX;
#else
    Z5RawPowerInfo140 raw;
    uint32_t status;
#endif
    int32_t temp;
    src->info(src->context, &raw);
#ifdef Z5_DYNAMIC
    uint32_t p4 = src->property ? src->property(src->context, 0x4f00) : UINT32_MAX;
    uint32_t p5 = src->property ? src->property(src->context, 0x5a00) : UINT32_MAX;
#endif
    src->status(src->context, &status);
    bool measured = src->temperature(src->context, &temp);
#ifdef Z5_M2_FULL
    z5_full_power(raw.valid, status, raw.usb_charge_state, raw.ac_power, p4, p5);
#endif

    Z5PowerSnapshotV1 s = {
        .abi = Z5_POWER_ABI, .bytes = sizeof s, .active_slot = Z5_NO_SLOT,
        .battery_status = status <= Z5_BATT_ERROR ? (uint8_t)status : Z5_BATT_NONE
    };
    if (raw.valid) {
        s.valid = 1;
        s.grip_attached = raw.grip_attached == 1;
        s.usb_charge_state = raw.usb_charge_state;
        s.ac_power = raw.ac_power;
        unsigned count = s.grip_attached ? 3 : 1;
        if (s.grip_attached)
            s.active_slot = raw.active_slot < 3 ? (uint8_t)raw.active_slot : Z5_BODY;
        else
            s.active_slot = Z5_BODY;
        /* Body UI (0x405ae87c) reads slot[0] directly; BatteryCheckService
         * (0x40e867e0) writes 0 to slot[0]+0x08 (auth_valid) on normal body
         * batteries, whereas Grip UI (0x405adfe8) requires auth_valid == 1
         * and status == 1 on Grip slots 1..2. */
        bool body_ok = (status == Z5_BATT_OK) ||
                       (status == Z5_BATT_NONE && raw.usb_charge_state != 0);
        if (body_ok) {
            for (unsigned i = 0; i < count; ++i) {
                const Z5RawPowerSlot40 *r = &raw.slot[i];
                if (i > 0 && (status != Z5_BATT_OK || r->auth_valid != 1))
                    continue;
                if (r->present_or_error == 1 || r->charge_pct > 100 || r->coarse_bar > 5)
                    continue;
                uint8_t age = r->age <= 4 ? (uint8_t)r->age : 0;
                s.slot[i] = (Z5PowerSlotV1){1, (uint8_t)r->charge_pct,
                    (uint8_t)r->coarse_bar, age, r->shots};
            }
            if (measured && s.active_slot != Z5_NO_SLOT && temp >= -128 && temp <= 127) {
                s.temp_valid = 1;
                s.temp_c = temp;
            }
        }
    }

    /* All accesses are sequentially consistent, including payload bytes.
     * A rejected read must itself be data-race-free under the C11 model. */
    unsigned long long seq = atomic_load(&cache->sequence);
    atomic_store(&cache->sequence, seq + 1);
    const unsigned char *bytes = (const unsigned char *)&s;
    for (size_t i = 0; i < sizeof s; ++i)
        atomic_store(&cache->data[i], bytes[i]);
#ifdef Z5_DYNAMIC
    bool known = s.valid && p4 <= 2 && p5 <= 1;
#ifdef Z5_M3_SD
    /* Z5RawPowerInfo140 +4 is Nikon power-source mode S (M6GA
     * power_status.c, R117): 1 = body battery, 3/4 = external AC/PD.
     * Keep the legacy usb_charge_state name for ABI/source compatibility. */
    bool mode_ext = (s.usb_charge_state == 3u || s.usb_charge_state == 4u);
    bool active = s.valid && (p4 == 1 || p5 == 1 || mode_ext || s.ac_power != 0);
    atomic_store(&cache->external, active ? 2u : known ? 1u : 0u);
#else
    atomic_store(&cache->external, known ? 1u + (p4 == 1 || p5 == 1) : 0u);
#endif
#endif
    atomic_store(&cache->sequence, seq + 2);
    return true;
}

#ifdef Z5_DYNAMIC
bool z5_power_hud_read_snapshot(const Z5PowerCache *cache, Z5PowerSnapshotV1 *out)
{
    return z5_power_read_local(cache, out, NULL);
}
bool z5_power_read_local(const Z5PowerCache *cache, Z5PowerSnapshotV1 *out, Z5External *ext)
#else
bool z5_power_hud_read_snapshot(const Z5PowerCache *cache, Z5PowerSnapshotV1 *out)
#endif
{
    if (!cache || !out)
        return false;
    for (unsigned attempt = 0; attempt < 3; ++attempt) {
        unsigned long long before = atomic_load(&cache->sequence);
        if (before & 1)
            continue;
        Z5PowerSnapshotV1 copy;
        unsigned char *bytes = (unsigned char *)&copy;
        for (size_t i = 0; i < sizeof copy; ++i)
            bytes[i] = atomic_load(&cache->data[i]);
#ifdef Z5_DYNAMIC
        unsigned power = atomic_load(&cache->external);
#endif
        if (before == atomic_load(&cache->sequence) && copy.abi == Z5_POWER_ABI) {
#ifdef Z5_DYNAMIC
            if (ext) *ext = (Z5External){power != 0, power == 2};
#endif
            *out = copy;
            return true;
        }
    }
    return false;
}

typedef struct { char *out; size_t cap, used; } Text;

static void put(Text *t, char c)
{
    if (t->used + 1 < t->cap)
        t->out[t->used] = c;
    ++t->used;
}

static void append(Text *t, const char *s)
{
    while (*s)
        put(t, *s++);
}

static void number(Text *t, uint32_t n)
{
    char digits[10];
    unsigned count = 0;
    do {
        digits[count++] = (char)('0' + n % 10);
        n /= 10;
    } while (n);
    while (count)
        put(t, digits[--count]);
}

size_t z5_power_format_hud(const Z5PowerSnapshotV1 *s, char *out, size_t cap)
{
    Text t = {out, out ? cap : 0, 0};
    bool wire = s && s->abi == Z5_POWER_ABI && s->bytes == sizeof *s;
    bool valid = wire && s->valid == 1;
    bool body_ok = valid && (s->battery_status == Z5_BATT_OK ||
                             (s->battery_status == Z5_BATT_NONE &&
                              s->active_slot == Z5_BODY && s->usb_charge_state != 0));
    if (wire && s->battery_status == Z5_BATT_ERROR) {
        append(&t, "BAT ERR");
    } else if (!body_ok || s->active_slot >= (s->grip_attached == 1 ? 3 : 1)) {
        append(&t, "BAT --");
    } else {
        const Z5PowerSlotV1 *slot = &s->slot[s->active_slot];
        append(&t, s->active_slot == Z5_BODY ? "Body " :
                   s->active_slot == Z5_GRIP_A ? "GripA " : "GripB ");
        if (slot->valid == 1 && slot->charge_pct <= 100) {
            number(&t, slot->charge_pct);
            put(&t, '%');
        } else {
            append(&t, "--");
        }
        if (s->temp_valid == 1 && s->temp_c >= -128 && s->temp_c <= 127) {
            put(&t, ' ');
            if (s->temp_c < 0)
                put(&t, '-');
            number(&t, (uint32_t)(s->temp_c < 0 ? -s->temp_c : s->temp_c));
            put(&t, 'C');
        }
    }
#ifndef Z5_DYNAMIC
    if (valid && (s->usb_charge_state == 3 || s->usb_charge_state == 4))
        append(&t, " USB-PD");
    if (valid && s->ac_power)
        append(&t, " AC");
#endif
    if (t.cap)
        t.out[t.used < t.cap ? t.used : t.cap - 1] = '\0';
    return t.used;
}
