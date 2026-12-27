// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#ifndef M3_PRIVATE_FILES_H
#define M3_PRIVATE_FILES_H
#include <stdbool.h>
#include "fenestra_resources.h"

#define M3_FILE_SERVICE "card.files"
enum { M3_FILE_OWNERS = 8, M3_HANDLES = 4, M3_NAME = 64,
#ifdef Z5_M3_SD
       M3_WRITE_QUOTA = 8u * 1024u * 1024u,
#else
       M3_WRITE_QUOTA = 1024u * 1024u,
#endif
       M3_CHUNK = FX_SERVICE_BYTES - sizeof(FxFileRequest) };

typedef struct {
    void *ctx;
    uint64_t generation;
    char drive;
} M3Media;

/* Operations are synchronous. Backend pins/rechecks the accepted epoch at native
 * submission, including close. release consumes the reference even on error:
 * when live=false, retire/quarantine it without touching a new card or stale fd.
 * open returns a nonnegative descriptor or a signed native error. Other methods
 * return native status (zero for success). */
typedef struct {
    bool (*live)(const M3Media *);
    int32_t (*open)(const M3Media *, const char *, uint32_t flags);
    uint32_t (*read)(const M3Media *, int32_t, void *, uint32_t, uint32_t *);
    uint32_t (*write)(const M3Media *, int32_t, const void *, uint32_t, uint32_t *);
    uint32_t (*seek)(const M3Media *, int32_t, int64_t, uint32_t, uint64_t *);
    uint32_t (*release)(const M3Media *, int32_t, bool live);
    bool (*write_refused)(void *ctx);
    void *power_ctx;
    bool (*busy)(void); /* optional cancellable drain, preserve the epoch and fds */
} M3FileOps;

typedef struct {
    uint64_t handle, position, extent;
    int32_t fd;
    uint32_t mode;
} M3Stream;

typedef struct {
    uint64_t owner;
    M3Media media;
    char id[FX_MODULE_ID_BYTES];
    M3Stream streams[M3_HANDLES];
} M3FileOwner;

/* One zero-initialized table per service. Set ops before use. All entries except
 * write_refused/power_ctx/busy required. Serialize operations including teardown.
 * Only trusted loader grants (stable module ID, unique owner token) may attach. */
typedef struct {
    M3FileOps ops;
    uint64_t serial;
    /* Stable boot slot, independent of detachable leases and file handles. */
    uint32_t written[M3_FILE_OWNERS];
    M3FileOwner owners[M3_FILE_OWNERS];
} M3Files;

FxResult m3_files_attach(M3Files *, uint64_t owner, uint32_t caps, const char *id, M3Media);
FxResult m3_files_detach(M3Files *, uint64_t owner);
FxResult m3_files_panic(M3Files *, uint64_t owner);
FxResult m3_files_call(M3Files *, uint64_t owner, const FxServiceRequest *, FxServiceReply *);
#endif
