// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "z5_lang_unlock.h"
#include <assert.h>
#include <string.h>

static Z5Lang lang;
static unsigned mode, stage, want;
static uint32_t orig(uint32_t id) { return id ^ 0x12345678u; }
static bool task(void) { return mode != 1; }
static void whitelist(void)
{
    assert(!stage++ && z5_lang_get(&lang, 0x10) == 1);
    assert(z5_lang_get(&lang, 0x551) == orig(0x551));
    if (mode == 2) {
        assert(!z5_lang_deactivate(&lang));
        assert(!z5_lang_deactivate(&lang));
    }
    assert(z5_lang_get(&lang, 0x10) == 1);
}
static uint32_t set(uint32_t prop, uint32_t value)
{
    assert(stage++ == 1 && prop == 0x02001b00 && value == want);
    if (mode == 4)
        assert(z5_lang_deactivate(&lang));
    return mode != 3;
}
static void apply(void)
{
    assert(stage++ == 2);
    if (mode == 5)
        assert(z5_lang_deactivate(&lang));
}
static const Z5LangIO ops = {orig, task, whitelist, set, apply};

void test_lang(void)
{
    uint8_t bytes[21], *p = bytes + 1;
    uint32_t out = 42;
    assert(!z5_lang_encode(NULL, 20, 4) && !z5_lang_encode(p, 21, 4));
    assert(!z5_lang_decode(NULL, 20, &out) && !z5_lang_decode(p, 20, NULL));
    assert(!z5_lang_mapped(UINT32_MAX));
    unsigned n = 0;
    for (want = 0; want <= 40; ++want) {
        bool valid = want < 36 && want != 14 && want != 21 && want != 25 && (want < 31 || want == 35);
        assert(z5_lang_encode(p, 20, want) == valid);
        if (!valid)
            continue;
        ++n;
        assert(z5_lang_decode(p, 20, &out) && out == want);
        z5_lang_init(&lang, &ops);
        stage = 0;
        assert(z5_lang_get(&lang, 16) == orig(16));
        assert(z5_lang_activate(&lang, p, 20) && stage == 3);
        for (unsigned id = 0; id < 4096; ++id)
            assert(z5_lang_get(&lang, id) == (id == 16 ? 1 : orig(id)));
        assert(z5_lang_get(&lang, UINT32_MAX) == orig(UINT32_MAX));
        assert(!z5_lang_activate(&lang, NULL, 0));
        assert(z5_lang_deactivate(&lang) && z5_lang_get(&lang, 16) == orig(16));
        assert(!z5_lang_activate(&lang, NULL, 0));
    }
    assert(n == 29);
    want = 26;
    assert(z5_lang_encode(p, 20, want) && !memcmp(p + 12, "\x1e\x0e\x70\x7c", 4));
    z5_lang_init(&lang, &ops);
    stage = 0;
    for (unsigned i = 0; i < 160; ++i) {
        p[i / 8] ^= 1u << (i % 8);
        assert(!z5_lang_activate(&lang, p, 20));
        p[i / 8] ^= 1u << (i % 8);
    }
    assert(!z5_lang_activate(&lang, NULL, 1));
    assert(!z5_lang_activate(&lang, p, 0));
    assert(!z5_lang_activate(&lang, p, 19));
    assert(!z5_lang_activate(&lang, p, 21));
    memcpy(p + 12, "\xd6\xce\x0b\xa3\x0e\0\0\0", 8); /* valid CRC, unmapped */
    assert(!z5_lang_activate(&lang, p, 20) && !stage);
    assert(z5_lang_activate(&lang, NULL, 0) && stage == 1);
    assert(z5_lang_deactivate(&lang));
    assert(z5_lang_encode(p, 20, want));
    for (mode = 1; mode <= 5; ++mode) {
        stage = 0;
        z5_lang_init(&lang, &ops);
        assert(!z5_lang_activate(&lang, p, 20));
        assert(stage == (mode < 4 ? mode - 1 : mode - 2));
        assert(z5_lang_get(&lang, 16) == orig(16) && z5_lang_deactivate(&lang));
    }
    z5_lang_init(&lang, &ops);
    _Atomic uint32_t tail = 1;
    lang.tail = &tail;
    assert(z5_lang_deactivate(&lang) && !atomic_load(&tail));
}
