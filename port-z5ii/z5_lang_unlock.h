// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#ifndef Z5_LANG_UNLOCK_H
#define Z5_LANG_UNLOCK_H
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define Z5_LANG_CFG_BYTES 20u
#define Z5_LANG_PROPERTY UINT32_C(0x02001b00)
#define Z5_LANG_GET_VA UINT32_C(0x40d74230)
#define Z5_LANG_INIT ((void (*)(void))(uintptr_t)0x410bcfbc)
#define Z5_LANG_SET ((uint32_t (*)(uint32_t, uint32_t))(uintptr_t)0x403f8d48)
#define Z5_LANG_APPLY ((void (*)(void))(uintptr_t)0x403fb0e4)

typedef struct {
    uint32_t (*original_get)(uint32_t); /* stock continuation, never patched VA */
    bool (*normal_task)(void);
    void (*whitelist_init)(void);
    uint32_t (*prop_set_u32)(uint32_t, uint32_t);
    void (*menu_lang_apply)(void);
} Z5LangIO;

typedef struct {
    const Z5LangIO *io;
    _Atomic unsigned phase;
    _Atomic uint32_t *tail;
} Z5Lang;

void z5_lang_init(Z5Lang *l, const Z5LangIO *io);
bool z5_lang_mapped(uint32_t value);
bool z5_lang_encode(uint8_t *out, size_t bytes, uint32_t value);
bool z5_lang_decode(const uint8_t *cfg, size_t bytes, uint32_t *out);
uint32_t z5_lang_get(const Z5Lang *l, uint32_t flag_id);
/* Once per load. NULL + zero bytes denotes confirmed absence only. */
bool z5_lang_activate(Z5Lang *l, const uint8_t *cfg, size_t bytes);
/* False means initialization is draining. Keep hooks resident until the
   activation task returns and all hook invocations have exited. */
bool z5_lang_deactivate(Z5Lang *l);
#endif
