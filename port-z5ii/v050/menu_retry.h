// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
/* The boot worker waits outside the GUI mutex. No file side effects. */
enum { V050_MENU_RETRIES=100 };
static FxResult v050_publish_menu(void) {
    for (unsigned retry=0;;retry++) {
        if (z5_aborted()) return FX_INTERRUPTED;
        FxResult status=z5_menu_publish();
        if (status!=FX_BUSY) return status;
        if (z5_aborted()) return FX_INTERRUPTED;
        if (retry==V050_MENU_RETRIES) return FX_BUSY;
        if (((int32_t (*)(uint32_t))Z5_TASK_DELAY)(20)) return FX_IO;
    }
}
