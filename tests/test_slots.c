// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "z5_dual_slot.h"
#include <assert.h>
#include <string.h>

static Z5DualSlot s;
static Z5CardControl cards[2];
static unsigned idx[2], calls[2], boot[2], status, status_calls, fault_path, fault_rc;
static unsigned unready, corrupt, verified, inject;
static bool initialized(unsigned i) { return i != unready; }

static uint32_t index_of(const char *name)
{
    assert(!strcmp(name, "A:") || !strcmp(name, "B:"));
    return idx[name[0] - 'A'];
}

static uint32_t state(uint32_t index)
{
    assert(index < 2);
    ++status_calls;
    if (inject == 1 || (inject == 9 && status_calls == 3))
        z5_slot_event(&s, 25, 0);
    return status;
}

static uint32_t probe(const char *path, bool fallback)
{
    static const char *const suffix[] = {
        ":\\SAFE.FLG", ":\\FWEXT\\SAFE.FLG", ":\\FENESTRA\\SAFE.FLG", ":\\FURRYKON\\SAFE.FLG",
        ":\\SAFE.FLAG", ":\\FWEXT\\SAFE.FLAG", ":\\FENESTRA\\SAFE.FLAG", ":\\FURRYKON\\SAFE.FLAG",
        ":\\FENESTRA\\BOOT.BIN"
    };
    unsigned i = path[0] - 'A';
    assert(i < 2 && cards[i].present == 1);
    unsigned j = calls[i]++ % 9;
    assert(!strcmp(path + 1, suffix[j]) && fallback == (j >= 4 && j < 8));
    if (j == 8) {
        assert(!cards[1].present || calls[1] >= 8);
        if (inject == 3)
            z5_slot_event(&s, 24, i);
        return boot[i];
    }
    if (inject == 2) {
        z5_slot_event(&s, 24, 1);
        z5_slot_event(&s, 23, 1);
    }
    return fault_path == 8 * i + j ? fault_rc : Z5_NO_FILE;
}

static bool verify(const char *path)
{
    verified = path[0];
    assert(!strcmp(path + 1, ":\\FENESTRA\\BOOT.BIN"));
    if (inject == 4)
        z5_slot_event(&s, 27, 0);
    if (inject == 5)
        idx[0] ^= 1;
    if (inject == 6)
        idx[1] ^= 1;
    return !corrupt;
}

static bool accepts(uint32_t drive)
{
    if (inject == 7)
        z5_slot_event(&s, 29, 1);
    return drive == 'A' || inject != 8;
}

static const Z5SlotIO io = {cards, initialized, index_of, state, probe, verify, accepts};

static void setup(unsigned mask)
{
    z5_slot_init(&s);
    for (unsigned i = 0; i < 2; ++i) {
        cards[i].present = (mask >> i) & 1;
        cards[i].mount = 4;
        cards[i].skip[2] = 2; /* C+8, deliberately uninformative */
        idx[i] = 1 - i;
        calls[i] = boot[i] = 0;
    }
    status = status_calls = corrupt = verified = inject = 0;
    fault_path = unready = UINT32_MAX;
}

static void stop(void)
{
    assert(z5_slot_resolve(&s, &io) == Z5_SLOT_SAFE_ABORT);
    assert(!z5_slot_drive(&s));
    assert(z5_slot_resolve(&s, &io) == Z5_SLOT_SAFE_ABORT);
}

static void ready(unsigned letter)
{
    assert(z5_slot_resolve(&s, &io) == Z5_SLOT_READY);
    assert(z5_slot_drive(&s) == letter && verified == letter);
    assert(z5_slot_accepts(&s, "A:\\FENESTRA\\BOOT.BIN") == (letter == 'A'));
    assert(z5_slot_accepts(&s, "B:\\FENESTRA\\BOOT.BIN") == (letter == 'B'));
}

void test_slots(void)
{
    setup(0);
    assert(z5_slot_resolve(&s, &io) == Z5_SLOT_EMPTY && !status_calls);
    assert(!z5_slot_accepts(&s, NULL) && !z5_slot_accepts(&s, "") &&
           !z5_slot_accepts(&s, "A") && !z5_slot_accepts(&s, "A:") &&
           !z5_slot_accepts(&s, "A:\\LANG.CFG"));
    setup(1); ready('A');
    setup(2); ready('B');
    setup(3); ready('A');
    assert(calls[0] == 9 && calls[1] == 8);
    setup(3); boot[0] = Z5_NO_FILE; ready('B');
    assert(calls[0] == 9 && calls[1] == 9);
    setup(3); boot[0] = boot[1] = Z5_NO_FILE;
    assert(z5_slot_resolve(&s, &io) == Z5_SLOT_EMPTY);
    setup(3); boot[0] = 0x80001001; stop(); assert(!verified && calls[1] == 8);
    setup(3); corrupt = 1; stop(); assert(verified == 'A' && calls[1] == 8);
    setup(2); corrupt = 1; stop();
    setup(1); unready = 1; stop();
    setup(3); cards[0].present = 2; stop();
    setup(3); cards[1].mount = 5;
    for (unsigned ms=0; ms<200; ms+=50)
        assert(z5_slot_resolve(&s, &io) == Z5_SLOT_PENDING && !calls[0]);
    cards[1].mount = 4; ready('A');
    cards[1].present = 0;
    assert(z5_slot_event(&s, 27, 1) == Z5_RECHECK && z5_slot_drive(&s) == 'A');
    calls[0] = 0; ready('A');
    cards[1].present = 1; cards[1].mount = 2;
    assert(z5_slot_event(&s, 23, 1) == Z5_RECHECK);
    assert(z5_slot_resolve(&s, &io) == Z5_SLOT_PENDING && z5_slot_drive(&s) == 'A');
    cards[1].mount = 4; calls[0] = calls[1] = 0; ready('A');
    s.slot_gen[1] = UINT16_MAX;
    assert(z5_slot_event(&s, 23, 1) == Z5_ACTIVE_ABORT);
    for (unsigned i=0; i<2; ++i) {
        setup(1u << i); ready('A'+i);
        for (unsigned j=0; j<2; ++j) {
            assert(z5_slot_event(&s,29,i)==Z5_IGNORE);
            assert(z5_slot_event(&s,31,i)==Z5_IGNORE);
            assert(z5_slot_event(&s,25,i)==Z5_IGNORE);
            assert(z5_slot_event(&s,30,i)==Z5_IGNORE);
            assert(z5_slot_event(&s,32,i)==Z5_IGNORE);
            assert(!s.slot_gen[i] && !s.format_window);
        }
        assert(z5_slot_event(&s,25,i)==Z5_RECHECK && !z5_slot_drive(&s));
        setup(1u << i); ready('A'+i);
        assert(z5_slot_event(&s,29,i)==Z5_IGNORE);
        assert(z5_slot_event(&s,24,i)==Z5_ACTIVE_ABORT);
    }
    setup(3); ready('A'); cards[0].mount = 3; stop();
    setup(3); idx[0] = 0x80001003; stop(); assert(!status_calls);
    setup(3); idx[0] = 2; stop(); assert(!status_calls);
    setup(3); status = 0x88000105; stop();
    setup(3); idx[1] = idx[0]; stop();
    for (unsigned i = 0; i < 16; ++i) {
        setup(3); fault_path = i; fault_rc = 0; stop(); assert(!verified);
        setup(3); fault_path = i; fault_rc = 0x80001001; stop(); assert(!verified);
    }
    for (unsigned j = 1; j <= 9; ++j) {
        setup(j == 5 ? 1 : (j == 6 || j == 8) ? 2 : 3);
        inject = j;
        stop();
    }
    for (unsigned active = 0; active < 2; ++active)
        for (unsigned slot = 0; slot < 2; ++slot)
            for (unsigned cmd = 23; cmd <= 32; ++cmd) {
                setup(1u << active);
                ready('A' + active);
                uint8_t msg[0x39] = {0};
                msg[0x21] = (uint8_t)cmd;
                msg[0x29] = (uint8_t)slot;
                bool loss = cmd == 24 || cmd == 26 || cmd == 27 || cmd == 28;
                if (slot == active && cmd >= 29) {
                    assert(z5_slot_sysc(&s, msg+1, 0x38) == Z5_IGNORE);
                    assert(!s.slot_gen[slot] && z5_slot_drive(&s) == 'A'+active);
                    continue;
                }
                assert(z5_slot_sysc(&s, msg + 1, 0x38) ==
                       (loss && slot == active ? Z5_ACTIVE_ABORT : Z5_RECHECK));
                assert(s.slot_gen[slot] == 1 && !s.slot_gen[1 - slot] &&
                       z5_slot_drive(&s) == (slot == active ? 0 : 'A'+active));
                if (active == slot)
                    stop();
                else {
                    calls[active] = 0;
                    cards[slot].present = cmd == 23;
                    ready('A' + active);
                    assert(calls[active] == 8);
                }
            }
    setup(3); ready('A'); cards[0].present = 0; stop();
    setup(2); ready('B'); idx[1] = 1; stop();
    setup(1); ready('A'); calls[0] = 0;
    cards[1].present = 1; z5_slot_event(&s, 23, 1); fault_path = 15; fault_rc = 0; stop();
    setup(1);
    assert(z5_slot_event(&s, 22, 2) == Z5_IGNORE && z5_slot_event(&s, 33, 0) == Z5_IGNORE);
    assert(!s.slot_gen[0] && !s.slot_gen[1]);
    assert(z5_slot_event(&s, 25, 2) == Z5_ACTIVE_ABORT);
    assert(z5_slot_sysc(&s, NULL, 56) == Z5_ACTIVE_ABORT);
    assert(z5_slot_sysc(&s, "x", 1) == Z5_ACTIVE_ABORT);
    assert(s.slot_gen[0] == 3 && s.slot_gen[1] == 3);
}
