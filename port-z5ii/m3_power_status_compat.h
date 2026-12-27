// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#ifndef M3_POWER_STATUS_COMPAT_H
#define M3_POWER_STATUS_COMPAT_H
#include "fenestra_services.h"
#include "port_power_status.h"
#include "z5_power_status.h"

#ifndef Z5_DYNAMIC
#error "Use the Z5_DYNAMIC cache layout and Z5External"
#endif

enum { M3_POWER_USERS = 8, M3_WRITE_FILE = 0, M3_WRITE_SETTINGS = 1 };

typedef struct {
    const Z5PowerCache *cache;
    /* Inject z5_power_read_local. Failed reads must not reuse old evidence. */
    bool (*read)(const Z5PowerCache *, Z5PowerSnapshotV1 *, Z5External *);
    /* Optional, only for an authoritative exhausted indication for this sample. */
    bool (*exhausted)(const Z5PowerSnapshotV1 *);
    struct {
        uint64_t owner;
        _Atomic uint32_t floor;
    } users[M3_POWER_USERS];
    _Atomic uint32_t refused;
} M3Power;

/* Zero-initialize once per boot. Keep callbacks/cache immutable after publication.
 * Serialize attach/detach/panic/call on the service lane. Write checks may run
 * concurrently with it. The trusted owner token is never taken from EL0 data. */
FxResult m3_power_attach(M3Power *, uint64_t owner);
void m3_power_detach(M3Power *, uint64_t owner);
void m3_power_panic(M3Power *, uint64_t owner);
FxResult m3_power_call(M3Power *, uint64_t owner, const FxServiceRequest *, FxServiceReply *);
bool m3_power_refuses_write(M3Power *, uint32_t kind);
bool m3_power_file_refused(void *ctx);
#endif
