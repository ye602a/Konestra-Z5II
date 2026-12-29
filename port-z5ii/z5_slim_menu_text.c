// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "z5_atomic.h"
#include "z5_slim_menu_text.h"
#include <stddef.h>

#if __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error UTF-16LE requires a little-endian target
#endif

uint64_t z5_slim_text_budget_bytes(uint32_t n, uint32_t chars, uint32_t dynamic)
{
    if (dynamic > n || n > INT32_MAX - Z5_STOCK_TEXT_COUNT + 1u ||
        chars >= UINT32_MAX / 2u)
        return UINT64_MAX;
    return sizeof(z5_slim_text_table) + (uint64_t)n * sizeof(z5_slim_text_slot)
         + (uint64_t)dynamic * (sizeof(z5_dynamic_text) + 2ull * Z5_TEXT_BANKS * (chars + 1u));
}

uint32_t z5_ascii_utf16(uint16_t *dst, uint32_t cap, const char *s)
{
#ifdef Z5_M3_SD
    if (!dst || !cap) return 0;
    dst[0]=0;
    if (!s || cap>UINT32_MAX/2u) return 0;
    const unsigned char *p=(const unsigned char *)s;
    uint32_t i=0;
    while (i<cap-1u && *p) {
        unsigned c=*p++;
        if (c>=128) {
            unsigned n=c<0xc0 || c>=0xf8 ? 0 : c<0xe0 ? 1 : c<0xf0 ? 2 : 3;
            unsigned value=c & (0x3fu>>n);
            unsigned j=0;
            while (j<n && (*p&0xc0u)==0x80u) {
                value=(value<<6) | (*p++&63u);
                ++j;
            }
            /* One replacement for a truncated sequence or a complete
             * non-BMP scalar. Never consume a following ASCII byte. */
            c=(j==n && ((n==1 && value>=128) ||
               (n==2 && value>=2048 && (value<0xd800 || value>0xdfff)))) ? value : '?';
        }
        dst[i++]=(uint16_t)c;
    }
#else
    if (!dst || !s || !cap || cap > UINT32_MAX / 2u)
        return 0;
    uint32_t i = 0;
    while (i < cap - 1u && s[i]) {
        unsigned char c = (unsigned char)s[i];
        dst[i++] = c < 128 ? c : '?';
    }
#endif
    dst[i] = 0;
    return 2u * i;
}

bool z5_slim_text_init(z5_dynamic_text *d, uint16_t *storage, uint32_t cap)
{
    if (!d || !storage || !cap || cap > UINT32_MAX / 2u)
        return false;
    d->capacity = cap;
    for (unsigned i = 0; i < Z5_TEXT_BANKS; ++i) {
        d->buf[i] = storage + i * cap;
        d->buf[i][0] = 0;
        d->bytes[i] = 0;
        atomic_init(&d->readers[i], 0);
    }
    atomic_init(&d->active, 0);
    return true;
}

bool z5_slim_text_update(z5_dynamic_text *d, const char *s)
{
    if (!d || !s)
        return false;
#ifdef Z5_WAVE1
    unsigned active = atomic_load(&d->active);
    unsigned next = (active+1u)%Z5_TEXT_BANKS;
    if (atomic_load(&d->readers[next])) next = (next+1u)%Z5_TEXT_BANKS;
#else
    unsigned next = atomic_load_explicit(&d->active, memory_order_relaxed) ^ 1u;
#endif
    if (atomic_load(&d->readers[next]))
        return false;
    d->bytes[next] = z5_ascii_utf16(d->buf[next], d->capacity, s);
    atomic_store(&d->active, next);
    return true;
}

void z5_slim_text_release(z5_dynamic_text *d, const uint16_t *ptr)
{
#ifdef Z5_WAVE1
    for (unsigned i=0;i<Z5_TEXT_BANKS;i++)
        if (ptr==d->buf[i]) { z5_drop(&d->readers[i],1); return; }
#else
    z5_drop(&d->readers[ptr == d->buf[1]], 1);
#endif
}

z5_text_result z5_slim_text_resolve(const z5_slim_text_table *tbl, int32_t lang,
                                    int32_t id, const uint16_t **ptr,
                                    uint32_t *bytes, z5_stock_text_get_fn stock,
                                    void *ctx)
{
    static const uint16_t empty_u16[] = {0};
    if (!ptr || !bytes)
        return Z5_TEXT_FALLBACK;
    *ptr = empty_u16;
    *bytes = 0;
    if (id < 0)
        return Z5_TEXT_FALLBACK;
    if (id < Z5_STOCK_TEXT_COUNT) {
        if (!stock)
            return Z5_TEXT_FALLBACK;
        stock(lang, id, ptr, bytes, ctx);
        return Z5_TEXT_STOCK;
    }
    uint32_t index = (uint32_t)id - Z5_STOCK_TEXT_COUNT;
    if (!tbl || !tbl->attached || !tbl->slots || index >= tbl->capacity)
        return Z5_TEXT_FALLBACK;

    const z5_slim_text_slot *slot = &tbl->slots[index];
    z5_dynamic_text *d = slot->dynamic;
    if (!d) {
        if (!slot->label || !slot->bytes || (slot->bytes & 1u) || !slot->label[0])
            return Z5_TEXT_FALLBACK;
        *ptr = slot->label;
        *bytes = slot->bytes;
        return Z5_TEXT_STATIC;
    }
    /* Sequential consistency orders pin/recheck against flip/reuse across
       distinct atomics. A losing reader never touches the unpublished data. */
#ifdef Z5_V050
    for (unsigned retry=0;retry<8;retry++) {
#else
    for (;;) {
#endif
        unsigned i = atomic_load(&d->active);
        if (!z5_pin(&d->readers[i])) return Z5_TEXT_FALLBACK;
        if (i == atomic_load(&d->active)) {
            if (d->bytes[i]) {
                *ptr = d->buf[i];
                *bytes = d->bytes[i];
                return Z5_TEXT_BORROWED;
            }
            z5_drop(&d->readers[i], 1);
            return Z5_TEXT_FALLBACK;
        }
        z5_drop(&d->readers[i], 1);
    }
#ifdef Z5_V050
    return Z5_TEXT_FALLBACK;
#endif
}
