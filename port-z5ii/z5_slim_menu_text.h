// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#ifndef Z5_SLIM_MENU_TEXT_H
#define Z5_SLIM_MENU_TEXT_H

#include <stdbool.h>
#include <stdint.h>
#include <stdatomic.h>

enum { Z5_STOCK_TEXT_COUNT = 3015 };
#ifdef Z5_WAVE1
/* One native offscreen loan may survive any number of GUI releases. */
enum { Z5_TEXT_BANKS=3 };
#else
enum { Z5_TEXT_BANKS=2 };
#endif
typedef enum { Z5_TEXT_FALLBACK, Z5_TEXT_STOCK, Z5_TEXT_STATIC,
               Z5_TEXT_BORROWED } z5_text_result;

typedef void (*z5_stock_text_get_fn)(int32_t lang, int32_t text_id,
                                    const uint16_t **ptr, uint32_t *bytes, void *ctx);

typedef struct {
    uint16_t *buf[Z5_TEXT_BANKS];
    uint32_t capacity;  /* code units per half, including terminator */
    uint32_t bytes[Z5_TEXT_BANKS];
    _Atomic uint32_t active, readers[Z5_TEXT_BANKS];
} z5_dynamic_text;

typedef struct {
    const uint16_t *label;
    uint32_t bytes;
    z5_dynamic_text *dynamic; /* when set, overrides label */
} z5_slim_text_slot;

typedef struct {
    const z5_slim_text_slot *slots;
    uint32_t capacity;
    bool attached;
} z5_slim_text_table;

/* Before attach, provide Z5_TEXT_BANKS contiguous buffers of capacity units each. */
bool z5_slim_text_init(z5_dynamic_text *d, uint16_t *storage, uint32_t capacity);
/* Single publisher. False on busy or invalid input. Truncates to capacity-1. */
bool z5_slim_text_update(z5_dynamic_text *d, const char *ascii);
/* Actual bytes excluding NUL. Non-ASCII bytes become '?'. */
uint32_t z5_ascii_utf16(uint16_t *dst, uint32_t capacity, const char *ascii);

z5_text_result z5_slim_text_resolve(const z5_slim_text_table *tbl, int32_t lang,
                                    int32_t text_id, const uint16_t **out_ptr,
                                    uint32_t *out_bytes, z5_stock_text_get_fn stock_get,
                                    void *stock_ctx);
/* Exactly once per BORROWED result after the last consumer has finished. */
void z5_slim_text_release(z5_dynamic_text *d, const uint16_t *ptr);
/* Overlay only. max_chars excludes NUL. Invalid dimensions return UINT64_MAX. */
uint64_t z5_slim_text_budget_bytes(uint32_t num_ext_slots, uint32_t max_chars,
                                   uint32_t num_dynamic_slots);

#endif
