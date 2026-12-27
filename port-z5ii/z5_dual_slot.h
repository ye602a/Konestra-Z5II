// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#ifndef Z5_DUAL_SLOT_H
#define Z5_DUAL_SLOT_H
#include <stdbool.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stddef.h>

#define Z5_NO_FILE UINT32_C(0x80000010)
#define Z5_SLOT_CB ((const volatile Z5CardControl *)(uintptr_t)0xa035b14e0ULL)
#define Z5_DRIVE_INDEX ((uint32_t (*)(const char *))(uintptr_t)0x408d14c8)
#define Z5_DRIVE_STATUS ((uint32_t (*)(uint32_t))(uintptr_t)0x408d1468)

typedef struct {
    uint8_t pad[5], present, skip[0x46];
    uint32_t mount;
    uint8_t tail[0x18];
} Z5CardControl;

typedef struct {
    const volatile Z5CardControl *cards;
    bool (*initialized)(unsigned slot); /* after stock dispatch, no pending transition */
    uint32_t (*drive_index)(const char *name);
    uint32_t (*drive_status)(uint32_t index);
    /* Read-only existence check, including close. Only definitive absence
       may return Z5_NO_FILE. A successful open is normalized to zero. */
    uint32_t (*probe)(const char *path, bool allow_dir_fallback);
    /* Read and authenticate the same BOOT.BIN. Failure is terminal. */
    bool (*verify_boot)(const char *path);
    /* Core, Port and file query ABI must all support this letter. */
    bool (*supports_drive)(uint32_t drive_char);
} Z5SlotIO;

typedef struct {
    _Atomic uint64_t slot_gen[2];
    _Atomic uint32_t drive_char, format_window;
    uint64_t accepted[2]; /* resolver task only */
    unsigned locked_index;
    bool stopped;
} Z5DualSlot;

typedef enum { Z5_SLOT_READY, Z5_SLOT_EMPTY, Z5_SLOT_SAFE_ABORT, Z5_SLOT_PENDING = 3 } Z5SlotResult;
typedef enum { Z5_IGNORE, Z5_RECHECK, Z5_ACTIVE_ABORT } Z5SlotEvent;

void z5_slot_init(Z5DualSlot *s);
Z5SlotEvent z5_slot_event(Z5DualSlot *s, uint32_t cmd, uint32_t slot);
Z5SlotEvent z5_slot_sysc(Z5DualSlot *s, const void *message, size_t bytes);
/* Resolve or recheck on the same task as drive export. A stopped session
   cannot be retried. Only the active epoch invalidates active I/O. */
Z5SlotResult z5_slot_resolve(Z5DualSlot *s, const Z5SlotIO *io);
uint32_t z5_slot_drive(const Z5DualSlot *s);
bool z5_slot_accepts(const Z5DualSlot *s, const char *full_path);
#endif
