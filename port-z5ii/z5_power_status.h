// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#ifndef Z5_POWER_STATUS_H
#define Z5_POWER_STATUS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdatomic.h>

/* Distinct from M6GA camera.power.status v1 (32 B) to avoid ABI collision. */
#define Z5_POWER_SERVICE "camera.power.detail"
enum { Z5_POWER_ABI = 1, Z5_BODY = 0, Z5_GRIP_A = 1, Z5_GRIP_B = 2,
       Z5_NO_SLOT = 255, Z5_BATT_NONE = 0, Z5_BATT_OK = 1, Z5_BATT_ERROR = 2 };

typedef struct {
    uint32_t present_or_error, flag_04, auth_valid, coarse_bar, info_valid;
    uint32_t age, unknown_18, shots, charge_pct, gauge;
} Z5RawPowerSlot40;

typedef struct {
    uint8_t valid, pad[3];
    uint32_t usb_charge_state, grip_attached, ac_power, active_slot;
    Z5RawPowerSlot40 slot[3];
} Z5RawPowerInfo140;

_Static_assert(sizeof(Z5RawPowerSlot40) == 40 && sizeof(Z5RawPowerInfo140) == 140,
               "C 1.20 native power layout");
#define Z5_OFFSET(type, field, pos) _Static_assert(offsetof(type, field) == pos, #field)
Z5_OFFSET(Z5RawPowerInfo140, valid, 0);
Z5_OFFSET(Z5RawPowerInfo140, usb_charge_state, 4);
Z5_OFFSET(Z5RawPowerInfo140, grip_attached, 8);
Z5_OFFSET(Z5RawPowerInfo140, ac_power, 12);
Z5_OFFSET(Z5RawPowerInfo140, active_slot, 16);
Z5_OFFSET(Z5RawPowerInfo140, slot[0], 0x14);
Z5_OFFSET(Z5RawPowerInfo140, slot[1], 0x3c);
Z5_OFFSET(Z5RawPowerInfo140, slot[2], 0x64);
Z5_OFFSET(Z5RawPowerSlot40, coarse_bar, 0x0c);
Z5_OFFSET(Z5RawPowerSlot40, age, 0x14);
Z5_OFFSET(Z5RawPowerSlot40, shots, 0x1c);
Z5_OFFSET(Z5RawPowerSlot40, charge_pct, 0x20);

/* Copied LE reply only. The native input, callbacks and cache never cross EL0. */
#if !defined(__BYTE_ORDER__) || __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "Z5PowerSnapshotV1 requires a little-endian target"
#endif

typedef struct {
    uint8_t valid, charge_pct, coarse_bar, age;
    uint32_t shots;
} Z5PowerSlotV1;

typedef struct {
    uint16_t abi, bytes;
    uint8_t valid, grip_attached, active_slot, battery_status;
    uint32_t usb_charge_state, ac_power;
    int32_t temp_c;
    uint8_t temp_valid, reserved[3];
    Z5PowerSlotV1 slot[3];
} Z5PowerSnapshotV1;

_Static_assert(sizeof(Z5PowerSlotV1) == 8 && sizeof(Z5PowerSnapshotV1) == 48,
               "power v1 wire size");
Z5_OFFSET(Z5PowerSnapshotV1, usb_charge_state, 8);
Z5_OFFSET(Z5PowerSnapshotV1, temp_c, 16);
Z5_OFFSET(Z5PowerSnapshotV1, slot, 24);
#undef Z5_OFFSET

typedef struct {
    void *context;
    void (*info)(void *, Z5RawPowerInfo140 *);
    void (*status)(void *, uint32_t *);
    bool (*temperature)(void *, int32_t *);
#ifdef Z5_DYNAMIC
    uint32_t (*property)(void *, uint32_t);
#endif
} Z5PowerSource;

typedef struct {
    atomic_ullong sequence;
    atomic_uchar data[sizeof(Z5PowerSnapshotV1)];
#ifdef Z5_DYNAMIC
    atomic_uchar external;
#endif
} Z5PowerCache;

#ifdef Z5_DYNAMIC
typedef struct { bool known, active; } Z5External;
bool z5_power_read_local(const Z5PowerCache *, Z5PowerSnapshotV1 *, Z5External *);
#endif

/* Initialize before publication. Exactly one normal task may poll. */
#ifdef Z5_M2_FULL
void z5_full_power(uint32_t valid, uint32_t status, uint32_t usb, uint32_t ac, uint32_t p4, uint32_t p5);
#endif
void z5_power_cache_init(Z5PowerCache *cache);
bool z5_power_poll_task_update(Z5PowerCache *cache, const Z5PowerSource *source);
/* Three attempts. On false the caller keeps its previous snapshot. */
bool z5_power_hud_read_snapshot(const Z5PowerCache *cache, Z5PowerSnapshotV1 *out);
/* Returns required bytes excluding NUL. NULL output is a length query. */
size_t z5_power_format_hud(const Z5PowerSnapshotV1 *snapshot, char *out, size_t cap);

#endif
