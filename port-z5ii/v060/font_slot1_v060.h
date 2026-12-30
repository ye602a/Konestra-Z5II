/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
/* Konestra-Z5II v0.6.0 — U137 Slot 1 Fallback Font Router + SHA-256 Verifier
 * Pack: FONT_V060.HIF (120 glyphs: 62_ 45 dedup + 69_ 71 help CJK + 72_ 7 VF CJK)
 * Exact size: 42,570 B; FontV060Pool total: 49,152 B (48 KiB <= 64 KiB cap)
 * Allocated dynamically AFTER cold-boot initial_slot() AF staging completes!
 * NOR unit delta: +1U (U137: 0x40894608)
 */
#ifndef KONESTRA_FONT_SLOT1_V060_H
#define KONESTRA_FONT_SLOT1_V060_H

#include <stddef.h>
#include <stdint.h>

#define FONT_V060_PACK_BYTES     42570u
#define FONT_V060_SLOT_CAPACITY  48896u /* 64-byte aligned >= 42,570 */
#define FONT_V060_HEADER_BYTES   256u
#define FONT_V060_POOL_BYTES     (FONT_V060_HEADER_BYTES + FONT_V060_SLOT_CAPACITY) /* 49,152 B = 48 KiB */
#define FONT_V060_POOL_LIMIT     65536u
#define FONT_V060_APPROVED_MASK  ((1u << 2) | (1u << 16) | (0xFu << 18))
#define FONT_V060_F2_ONLY_MASK   (1u << 2)

typedef int (*FontBindMainFn)(void *engine, void *face);
typedef int (*FontBindSlotFn)(void *engine, void *face, unsigned slot_index);
typedef void *(*FontOpenFaceFn)(void *engine, unsigned kind, const void *blob, unsigned bytes);
typedef void (*FontForgetCacheFn)(void *cache, void *face);

typedef struct {
    FontBindMainFn    bind_main;    /* Bypass trampoline tramp_font_u137_stock */
    FontBindSlotFn    bind_slot;    /* 0x4089464C */
    FontOpenFaceFn    open_face;    /* 0x4089511C */
    FontForgetCacheFn forget_cache; /* 0x4089DA34 */
} FontV060Api;

typedef struct {
    FontV060Api api;
    void       *engine;
    void       *extra_face;
    void       *owned_main;
    uint32_t    mask;
    uint32_t    pack_bytes;
    uint8_t     online;
    uint8_t     mounted;
    uint8_t     busy;
    uint8_t     retired;
    uint32_t    mount_count;
    uint32_t    detach_count;
} FontV060State;

typedef struct {
    union {
        FontV060State s;
        uint8_t       pad[FONT_V060_HEADER_BYTES];
    } hdr;
    uint8_t blob[FONT_V060_SLOT_CAPACITY];
} FontV060Pool;

_Static_assert(sizeof(FontV060Pool) == FONT_V060_POOL_BYTES, "FontV060Pool must be 49,152 B (48 KiB)");
_Static_assert(sizeof(FontV060Pool) <= FONT_V060_POOL_LIMIT, "FontV060Pool must stay <= 64 KiB");

int font_v060_verify_sha256(const uint8_t *buf, size_t n);
int font_v060_prepare(FontV060Pool *pool, void *engine, const FontV060Api *api,
                      const uint8_t *data, size_t n, uint32_t mask);
int font_v060_prepare_deferred(FontV060Pool *pool, const FontV060Api *api,
                               const uint8_t *data, size_t n, uint32_t mask);
int font_v060_slot1_router(void *engine, void *requested);
int font_v060_withdraw(int drained);
int font_v060_is_online(void);
uint32_t font_v060_mount_count(void);
void font_v060_reset_for_test(void);

#endif /* KONESTRA_FONT_SLOT1_V060_H */
