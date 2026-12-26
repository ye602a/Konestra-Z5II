// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#ifndef Z5_SAFE_FORMAT_VNVM_H
#define Z5_SAFE_FORMAT_VNVM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { Z5_FMT_CMD_STD = 0x18, Z5_FMT_CMD_MBR = 0x1e, Z5_PATH_BYTES = 256 };
typedef enum { Z5_SFMT_PASSTHROUGH, Z5_SFMT_HANDLED_OK,
               Z5_SFMT_HANDLED_ERROR } z5_format_result;
typedef enum { Z5_FILE, Z5_DIR } z5_file_kind;
typedef struct {
    const char *name; /* canonical single NUL-terminated component */
    z5_file_kind kind;
} z5_dirent;

/* list: 0 entry, 1 end, otherwise error. Cursor starts at 0, survives
   deletion of current entry, no open handles. stat: 0 present, 1 absent,
   otherwise error. Token identifies the unchanged protected object. */
typedef struct {
    void *ctx;
    int (*list)(void *, const char *, uint32_t *cursor, z5_dirent *);
    int (*remove_file)(void *, const char *);
    int (*remove_dir)(void *, const char *);
    int (*mkdir)(void *, const char *);
    int (*setattr)(void *, const char *, uint32_t);
    int (*stat)(void *, const char *, uint64_t *token);
} z5_format_vfs;

z5_format_result z5_safe_format_handle(uint32_t cmd, char drive, char boot_drive,
                                       bool enabled, const z5_format_vfs *vfs,
                                       const char *const *media, uint32_t count,
                                       uint32_t *status);

enum { Z5_VNVM_COUNT = 10, Z5_VNVM_TOTAL = 835120, Z5_FNVM_HEADER = 72,
       Z5_VNVM_DELAY_MS = 300, Z5_VNVM_MAX = 0x317f0 };

typedef enum { Z5_VNVM_ERROR = -2, Z5_VNVM_PASSTHROUGH = -1,
               Z5_VNVM_ERASED = 0, Z5_VNVM_OK = 1 } z5_vnvm_result;

typedef struct { uint32_t id, bytes; } z5_block_spec;
extern const z5_block_spec z5_vnvm_specs[Z5_VNVM_COUNT];
extern const uint64_t z5_vnvm_masks[2];
typedef struct { void *ptr; uint32_t bytes; } z5_schema;
typedef struct { uint8_t *data; uint32_t capacity; } z5_buffer;
typedef struct { const uint8_t *data; size_t bytes; } z5_record;

typedef struct {
    uint8_t *data;
    uint64_t generation, dirty_ms, pending;
    uint8_t active;
    bool valid, erased, dirty;
} z5_shadow;

typedef struct {
    z5_shadow blocks[Z5_VNVM_COUNT];
    uint8_t target[32];
    bool latched, failed;
} z5_vnvm;

/* Zero-init once. Supply buffers in spec order. Nonzero aborts load. */
int z5_vnvm_latch(z5_vnvm *v, const z5_buffer *buffers, uint32_t count,
                  const uint8_t target[32]);
z5_vnvm_result z5_vnvm_read_block(const z5_vnvm *, uint32_t id, void *, uint32_t bytes);
z5_vnvm_result z5_vnvm_write_block(z5_vnvm *, uint32_t id, const void *,
                                    uint32_t bytes, uint64_t now_ms);
z5_vnvm_result z5_vnvm_erase_block(z5_vnvm *, uint32_t id, uint64_t now_ms);
z5_vnvm_result z5_vnvm_read_schema(const z5_vnvm *, uint32_t id, const z5_schema *);
z5_vnvm_result z5_vnvm_write_schema(z5_vnvm *, uint32_t id, const z5_schema *,
                                     uint64_t now_ms);

/* Boot only. Returns selected slot 0/1, or -1 if neither can be loaded. */
int z5_vnvm_restore(z5_vnvm *, uint32_t id, z5_record zero, z5_record one);

typedef struct {
    uint64_t generation;
    uint32_t id, slot, bytes;
} z5_flush;

/* Under caller lock: begin snapshots into scratch, returns 1 ready, 0 idle,
   -1 invalid. Write scratch outside lock, finish under lock after durable I/O. */
int z5_vnvm_begin_flush(z5_vnvm *, uint32_t id, uint64_t now_ms, bool force,
                         z5_buffer scratch, z5_flush *job);
bool z5_vnvm_finish_flush(z5_vnvm *, const z5_flush *job, bool committed);

#endif
