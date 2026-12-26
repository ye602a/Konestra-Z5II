// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* Q3-vnvm only. Called instead of task exit in the disposable QEMU image.
 * Produce two real hooked calls, without requiring a power-off during Menu. */
#include <stdint.h>
typedef struct { uintptr_t ptr; uint32_t size; } Schema;

void fixture(void)
{
    uintptr_t dispatch = *(volatile uintptr_t *)0x401ff6b0;
    if (dispatch && *(volatile unsigned *)(dispatch + DIAG_DELTA) == 3 &&
        *(volatile unsigned *)0x401ff004 == 42) {
        Schema desc = {0xa03e9c3e0, 0x18638};
        int schema = ((int (*)(unsigned, Schema *))0x40d6f958)(0x10, &desc);
        int block = ((int (*)(unsigned, uintptr_t, unsigned))0x40d6f484)(0x57, 0xa03ebca94, 0x317f0);
        uintptr_t alias = *(volatile uintptr_t *)0x401ff028;
        *(volatile unsigned *)(alias + 0x6d4) = (unsigned)schema | ((unsigned)block << 8);
    }
    ((void (*)(void))0x40185d98)();
}
