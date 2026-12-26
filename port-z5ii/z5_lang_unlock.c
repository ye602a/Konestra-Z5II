// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "z5_lang_unlock.h"

_Static_assert(ATOMIC_INT_LOCK_FREE == 2, "flag path must not block");
enum { OFF = 0, INITIALIZING = 1, ON = 2, STOPPED = 4 };

void z5_lang_init(Z5Lang *l, const Z5LangIO *io)
{
    l->io = io;
    l->tail = NULL;
    atomic_init(&l->phase, OFF);
}

bool z5_lang_mapped(uint32_t v)
{
    const uint64_t holes = (1ULL << 14) | (1ULL << 21) | (1ULL << 25) | (15ULL << 31);
    return v < 36 && !(holes & (1ULL << v));
}

static uint32_t get32(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put32(uint8_t *p, uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i)
        p[i] = (uint8_t)(value >> (8 * i));
}

/* CRC-32/ISO-HDLC over bytes 0..11 and 16..19, skipping the CRC itself. */
static uint32_t checksum(const uint8_t *p)
{
    uint32_t crc = UINT32_MAX;
    for (unsigned i = 0; i < 16; ++i) {
        crc ^= p[i < 12 ? i : i + 4];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((0u - (crc & 1u)) & 0xedb88320u);
    }
    return ~crc;
}

#define MAGIC UINT32_C(0x474e414c) /* LANG */
bool z5_lang_encode(uint8_t *out, size_t bytes, uint32_t value)
{
    if (!out || bytes != Z5_LANG_CFG_BYTES || !z5_lang_mapped(value))
        return false;
    put32(out, MAGIC);
    put32(out + 4, 1);
    put32(out + 8, 4);
    put32(out + 16, value);
    put32(out + 12, checksum(out));
    return true;
}

bool z5_lang_decode(const uint8_t *cfg, size_t bytes, uint32_t *out)
{
    if (!cfg || !out || bytes != Z5_LANG_CFG_BYTES || get32(cfg) != MAGIC ||
        get32(cfg + 4) != 1 || get32(cfg + 8) != 4 || get32(cfg + 12) != checksum(cfg))
        return false;
    uint32_t value = get32(cfg + 16);
    if (!z5_lang_mapped(value))
        return false;
    *out = value;
    return true;
}

uint32_t z5_lang_get(const Z5Lang *l, uint32_t id)
{
    unsigned phase = atomic_load(&l->phase);
    if (id == 0x10u && ((phase & INITIALIZING) || phase == ON))
        return 1;
    return l->io->original_get(id);
}

bool z5_lang_activate(Z5Lang *l, const uint8_t *cfg, size_t bytes)
{
    uint32_t value = 0;
    if (!l->io->normal_task())
        return false;
    if ((cfg || bytes) && !z5_lang_decode(cfg, bytes, &value))
        return false;
    unsigned expected = OFF;
    if (!atomic_compare_exchange_strong(&l->phase, &expected, INITIALIZING))
        return false;
    /* Do not drop the override between the selector and the second
       flag read in prop_lang_validate: stock may then set an NVM default. */
    l->io->whitelist_init();
    expected = INITIALIZING;
    if (!atomic_compare_exchange_strong(&l->phase, &expected, ON)) {
        atomic_store(&l->phase, STOPPED);
        return false;
    }
    if (cfg) {
        if (l->io->prop_set_u32(Z5_LANG_PROPERTY, value) != 1u) {
            atomic_store(&l->phase, STOPPED);
            return false;
        }
        if (atomic_load(&l->phase) != ON)
            return false;
        l->io->menu_lang_apply();
    }
    return atomic_load(&l->phase) == ON;
}

bool z5_lang_deactivate(Z5Lang *l)
{
    unsigned old = atomic_fetch_or(&l->phase, STOPPED);
    if (l->tail) atomic_store(l->tail, 0);
    return !(old & INITIALIZING);
}
