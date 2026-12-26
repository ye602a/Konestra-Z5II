#ifndef Z5_MENU_H
#define Z5_MENU_H
#include <stdatomic.h>
#include "fenestra_platform.h"
#include "ui_profile.h"

/* Numeric measurements only, in a separate part of the emulation control page. */
typedef struct {
    uint32_t magic, publication, reason, stock, labels, languages, arena_bytes, version;
    uint32_t setup_enter, main_open, hello_enter, hello_open, back, close, actions, rejected;
    _Atomic uint32_t queued;
    uint32_t delivered, consumed, counter, module_stage, serial, control, event, revision;
    uint32_t repaint, paint_error, last_route, last_seq, task_error, last_page, stage_offset;
} Z5MenuLog;
_Static_assert(sizeof(Z5MenuLog) == 128, "QMP menu trace size");
extern volatile Z5MenuLog *z5_ui;
void z5_menu_init(uintptr_t address);
FxResult z5_menu_snapshot(FxPlatformOwner *, const FxUiControl *, uint32_t);
FxResult z5_menu_publish(void);
void z5_menu_cancel(void);
int z5_menu_pending(void);
void z5_menu_refresh(uint32_t presses);
#endif
