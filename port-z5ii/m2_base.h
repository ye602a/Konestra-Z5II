// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#ifndef Z5_M2_BASE_H
#define Z5_M2_BASE_H
#include <stdbool.h>
#include "fenestra_platform.h"
#include "session.h"
#ifdef Z5_DYNAMIC
#include "dynamic_policy.h"
#ifdef Z5_M2_FULL
#include "z5_icon_override.h"
extern char z5_drive;
FxResult z5_full_start(uintptr_t alias);
void z5_full_post_menu(void);
bool z5_vnvm_active(void);
#ifdef Z5_M3_SD
enum { M3_VIRTUAL=1, M3_SAFE=2, M3_PENDING=4, M3_LOW_RAM=8, M3_FAILED=16,
       M3_LOW_POWER=32, M3_READY=64, M3_FORMAT=128 };
bool z5_ui_owner(void);
bool m3_boot_arm(void);
void m3_boot_complete(void);
FxResult z5_workers_start(unsigned count);
void z5_workers_release_unused(void);
unsigned m3_settings_status(void);
bool m3_settings_request(unsigned marker);
enum { Z5_PACKAGE_LIMIT=1024u*1024u };
#else
enum { Z5_VNVM_FLOOR=7u*1024u*1024u };
#endif
unsigned z5_vnvm_floor(void);
void *z5_vnvm_alloc(unsigned bytes,unsigned pool);
FxResult z5_icon_resource(unsigned owner, uint32_t op, uint64_t *cookie,
                          const FxServiceRequest *q, FxServiceReply *a);
#endif
uint32_t z5_pool_remaining(void);
void z5_slot_stopped(unsigned index);
void z5_adopt(unsigned index);
bool z5_slot_online(unsigned index);
#endif

enum { Z5_MODULES=8, Z5_CONTROLS=34, Z5_SLOTS=256 };
typedef struct {
    char name[64], id[64], native[80], logical[80], actual[96];
    uint32_t package_size, allowed, crc;
    uint8_t digest[32];
#ifdef Z5_M3_SD
    bool pinned_fk;
#endif
} Z5Package;
extern Z5Package z5_packages[Z5_MODULES];
extern unsigned z5_count;
FxResult z5_guard_start(uintptr_t alias);
FxResult z5_register(unsigned index, FxPlatformOwner *owner, unsigned *count);
bool z5_wake(unsigned index);
bool z5_power_owner(unsigned index);
void z5_input_consumed(unsigned index);
void z5_scene_frame(unsigned index, unsigned commands);
#endif
