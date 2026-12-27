// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "z5_dual_slot.h"
#include "m2_format_window.h"

_Static_assert(sizeof(Z5CardControl) == 0x68 && offsetof(Z5CardControl, present) == 5 &&
               offsetof(Z5CardControl, mount) == 0x4c, "C 1.20 card ABI");
_Static_assert(ATOMIC_LLONG_LOCK_FREE == 2 && ATOMIC_LONG_LOCK_FREE == 2 &&
               ATOMIC_INT_LOCK_FREE == 2, "event path must not block");

void z5_slot_init(Z5DualSlot *s)
{
    atomic_init(&s->slot_gen[0], 0);
    atomic_init(&s->slot_gen[1], 0);
    atomic_init(&s->drive_char, 0);
    atomic_init(&s->format_window, 0);
    s->accepted[0] = s->accepted[1] = 0;
    s->locked_index = 2;
    s->stopped = false;
}

Z5SlotEvent z5_slot_event(Z5DualSlot *s, uint32_t cmd, uint32_t slot)
{
    if (cmd < 23 || cmd > 32)
        return Z5_IGNORE;
    if (slot > 1) {
        atomic_fetch_add(&s->slot_gen[0], 1);
        atomic_fetch_add(&s->slot_gen[1], 1);
        return Z5_ACTIVE_ABORT;
    }
    bool active = atomic_load(&s->drive_char) == 'A' + slot;
    if (active && z5_format_event(&s->format_window, cmd))
        return Z5_IGNORE;
    if (atomic_fetch_add(&s->slot_gen[slot], 1) >= UINT16_MAX ||
        (active && (cmd == 24 || (cmd >= 26 && cmd <= 28))))
        return Z5_ACTIVE_ABORT;
    return Z5_RECHECK;
}

static uint32_t le32(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

Z5SlotEvent z5_slot_sysc(Z5DualSlot *s, const void *message, size_t bytes)
{
    const uint8_t *p = message;
    if (!p || bytes < 0x38)
        return z5_slot_event(s, 24, UINT32_MAX);
    return z5_slot_event(s, le32(p + 0x20), le32(p + 0x28));
}

static bool stable(const Z5DualSlot *s, const uint64_t gen[2])
{
    return atomic_load(&s->slot_gen[0]) == gen[0] && atomic_load(&s->slot_gen[1]) == gen[1];
}

uint32_t z5_slot_drive(const Z5DualSlot *s)
{
    unsigned drive = atomic_load(&s->drive_char);
    unsigned i = drive - 'A';
    return i < 2 && atomic_load(&s->slot_gen[i]) == s->accepted[i] ? drive : 0;
}

bool z5_slot_accepts(const Z5DualSlot *s, const char *p)
{
    /* Drive gate on a canonical, separately allowlisted path. */
    return p && p[0] && p[1] == ':' && p[2] == '\\' && p[0] == (int)z5_slot_drive(s);
}

enum { ABSENT = 2, UNKNOWN = 3 };

static unsigned binding(const Z5SlotIO *io, unsigned slot)
{
    if (!io->initialized(slot))
        return UNKNOWN;
    const volatile Z5CardControl *c = &io->cards[slot];
    uint8_t present = c->present;
    if (!present)
        return ABSENT;
    if (present != 1 || c->mount != 4)
        return UNKNOWN;
    uint32_t i = io->drive_index(slot ? "B:" : "A:");
    if (i >= 2u || io->drive_status(i) != 0)
        return UNKNOWN;
    return i;
}

static bool snapshot(const Z5SlotIO *io, const Z5DualSlot *s, const uint64_t gen[2],
                     unsigned idx[2])
{
    for (unsigned i = 0; i < 2; ++i) {
        idx[i] = binding(io, i);
        if (idx[i] == UNKNOWN || !stable(s, gen))
            return false;
    }
    return idx[0] == ABSENT || idx[0] != idx[1];
}

static bool confirmed(const Z5SlotIO *io, const Z5DualSlot *s, const uint64_t gen[2],
                      const unsigned idx[2])
{
    unsigned after[2];
    return snapshot(io, s, gen, after) && after[0] == idx[0] && after[1] == idx[1];
}

static Z5SlotResult resolve(Z5DualSlot *s, const Z5SlotIO *io)
{
    static const char flags[][24] = {
        "A:\\SAFE.FLG", "A:\\FWEXT\\SAFE.FLG", "A:\\FENESTRA\\SAFE.FLG", "A:\\FURRYKON\\SAFE.FLG",
        "A:\\SAFE.FLAG", "A:\\FWEXT\\SAFE.FLAG", "A:\\FENESTRA\\SAFE.FLAG", "A:\\FURRYKON\\SAFE.FLAG"
    };
    uint64_t gen[2] = {atomic_load(&s->slot_gen[0]), atomic_load(&s->slot_gen[1])};
    unsigned idx[2], drive = atomic_load(&s->drive_char);
    if (drive && !z5_slot_drive(s))
        return Z5_SLOT_SAFE_ABORT;
    for (unsigned i = 0; i < 2; ++i)
        if (drive != 'A' + i && io->cards[i].present == 1 && io->cards[i].mount != 4)
            return Z5_SLOT_PENDING;
    if (!snapshot(io, s, gen, idx) || !confirmed(io, s, gen, idx)) {
        if (drive && binding(io, drive-'A') == s->locked_index && z5_slot_drive(s))
            return Z5_SLOT_PENDING;
        return Z5_SLOT_SAFE_ABORT;
    }
    if (drive) {
        unsigned active = drive - 'A';
        if (idx[active] != s->locked_index || gen[active] != s->accepted[active])
            return Z5_SLOT_SAFE_ABORT;
    }
    for (unsigned i = 0; i < 2; ++i) {
        if (idx[i] == ABSENT)
            continue;
        for (unsigned j = 0; j < sizeof flags / sizeof flags[0]; ++j) {
            char path[sizeof flags[0]];
            path[0] = (char)('A' + i);
            for (unsigned k = 1; k < sizeof path; ++k)
                path[k] = flags[j][k];
            uint32_t status = io->probe(path, j >= 4);
#ifdef Z5_M4
            if (drive && status && status != Z5_NO_FILE)
                return Z5_SLOT_PENDING;
#else
            if (drive && drive != 'A' + i && status && status != Z5_NO_FILE)
                return Z5_SLOT_PENDING;
#endif
            if (status != Z5_NO_FILE || !stable(s, gen))
                return Z5_SLOT_SAFE_ABORT;
        }
    }
    /* Rechecks never select a new package, even if A has just appeared. */
    for (unsigned i = 0; !drive && i < 2; ++i) {
        if (idx[i] == ABSENT)
            continue;
        const char *path = i ? "B:\\FENESTRA\\BOOT.BIN" : "A:\\FENESTRA\\BOOT.BIN";
        uint32_t rc = io->probe(path, false);
        if (!stable(s, gen))
            return Z5_SLOT_SAFE_ABORT;
        if (rc == Z5_NO_FILE)
            continue;
        if (rc || !io->verify_boot(path))
            return Z5_SLOT_SAFE_ABORT;
        drive = 'A' + i;
    }
    if (!confirmed(io, s, gen, idx) || (drive && !io->supports_drive(drive)))
        return Z5_SLOT_SAFE_ABORT;
    s->accepted[0] = gen[0];
    s->accepted[1] = gen[1];
    if (drive)
        s->locked_index = idx[drive - 'A'];
    atomic_store(&s->drive_char, drive);
    if (!stable(s, gen))
        return Z5_SLOT_SAFE_ABORT;
    return drive ? Z5_SLOT_READY : Z5_SLOT_EMPTY;
}

Z5SlotResult z5_slot_resolve(Z5DualSlot *s, const Z5SlotIO *io)
{
    if (s->stopped)
        return Z5_SLOT_SAFE_ABORT;
    Z5SlotResult result = resolve(s, io);
    if (result == Z5_SLOT_SAFE_ABORT) {
        s->stopped = true;
        atomic_store(&s->drive_char, 0);
    }
    return result;
}
