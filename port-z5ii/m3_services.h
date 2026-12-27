// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#ifndef Z5_M3_SERVICES_H
#define Z5_M3_SERVICES_H
#include "fenestra_platform.h"
#include "m3_private_files.h"
#include "m3_power_status_compat.h"

enum { M3_MEMORY_BYTES=32768, M3_BUFFERS=4, M3_MEMORY_HANDLES=8*M3_BUFFERS };
extern Z5PowerCache z5_power_cache;
extern const Z5PowerSource power_source;
bool m3_lock(bool card);
void m3_unlock(bool card);
M3Media m3_media(void);
extern const M3FileOps m3_native_files;
extern M3Power m3_power;
FxResult m3_resource(FxPlatformOwner *,const char *,uint32_t,uint64_t *,
                     const FxServiceRequest *,FxServiceReply *,uint64_t);
FxResult m3_cleanup(unsigned);
bool m3_wake(unsigned,uint64_t);
#endif
