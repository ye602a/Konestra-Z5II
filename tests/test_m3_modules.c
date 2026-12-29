// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "m3_power_status_compat.h"
#include "m3_private_files.h"

static bool available = true, empty;
static Z5External external;
static Z5PowerSnapshotV1 snapshot;
static Z5PowerCache cache;

static bool sample(const Z5PowerCache *p, Z5PowerSnapshotV1 *out, Z5External *ext)
{
    assert(p == &cache);
    if (!available) return false;
    *out = snapshot;
    *ext = external;
    return true;
}

static bool exhausted(const Z5PowerSnapshotV1 *s)
{
    assert(s->valid == 1);
    return empty;
}

static M3Power power = {.cache = &cache, .read = sample, .exhausted = exhausted};
static FxServiceRequest q;
static FxServiceReply a;

static void request(uint64_t op, const void *payload, uint32_t n)
{
    q = (FxServiceRequest){.bytes = n, .arg = {0, 0, op, 0}};
    a = (FxServiceReply){0};
    if (n) memcpy(q.data, payload, n);
}

static FxResult power_call(uint64_t user)
{
    return m3_power_call(&power, user, &q, &a);
}

static PortPowerInfo info(uint64_t user)
{
    PortPowerInfo result;
    assert(power_call(user) == FX_OK && a.bytes == 32);
    memcpy(&result, a.data, sizeof result);
    assert(result.abi == 1 && result.bytes == 32 && !result.reserved);
    return result;
}

static PortPowerInfo reading(void)
{
    request(PORT_POWER_READ, NULL, 0);
    return info(1);
}

static PortPowerInfo set_floor(uint64_t user, uint32_t pct)
{
    PortPowerFloor want = {pct, 0};
    request(PORT_POWER_FLOOR, &want, sizeof want);
    return info(user);
}

static void unknown(void)
{
    PortPowerInfo r = reading();
    assert(r.source == PORT_POWER_UNKNOWN && r.percent == UINT32_MAX && !r.flags);
    assert(!m3_power_file_refused(&power));
}

static void test_power(void)
{
    assert(m3_power_attach(&power, 0) == FX_ARGUMENT);
    assert(power_call(0) == FX_STALE && power_call(1) == FX_STALE);
    for (unsigned i = 1; i <= 8; ++i) assert(m3_power_attach(&power, i) == FX_OK);
    assert(m3_power_attach(&power, 9) == FX_BUDGET);
    assert(m3_power_attach(&power, 3) == FX_OK);
    m3_power_detach(&power, 9);
    assert(m3_power_call(&power, 1, NULL, &a) == FX_ARGUMENT);
    assert(m3_power_call(&power, 1, &q, NULL) == FX_ARGUMENT);
    q.arg[3] = 1;
    assert(power_call(1) == FX_ARGUMENT);
    request(UINT64_C(0x100000001), NULL, 0);
    assert(power_call(1) == FX_ARGUMENT);
    q.arg[2] = PORT_POWER_READ;
    q.bytes = 1;
    assert(power_call(1) == FX_ARGUMENT);
    q.arg[2] = PORT_POWER_FLOOR;
    assert(power_call(1) == FX_ARGUMENT);
    PortPowerFloor bad = {51, 0};
    request(PORT_POWER_FLOOR, &bad, sizeof bad);
    assert(power_call(1) == FX_ARGUMENT);
    bad = (PortPowerFloor){20, 1};
    request(PORT_POWER_FLOOR, &bad, sizeof bad);
    assert(power_call(1) == FX_ARGUMENT && !reading().floor);
    assert(!m3_power_refuses_write(&power, M3_WRITE_FILE));
    assert(set_floor(1, 1).floor == 1 && set_floor(7, 50).floor == 50);
    assert(set_floor(3, 30).floor == 50);
    m3_power_detach(&power, 2);
    assert(m3_power_attach(&power, 3) == FX_OK);
    m3_power_panic(&power, 7);
    assert(reading().floor == 30 && power_call(7) == FX_STALE);
    assert(m3_power_attach(&power, 9) == FX_OK);
    assert(reading().floor == 30);
    available = false;
    unknown();
    available = true;
    unknown();
    snapshot.abi = 1;
    unknown();
    snapshot.bytes = sizeof snapshot;
    unknown();
    snapshot.valid = 1;
    snapshot.usb_charge_state = 1;
    snapshot.ac_power = 1;
    unknown();
    snapshot.battery_status = Z5_BATT_ERROR;
    unknown();
    snapshot.battery_status = Z5_BATT_OK;
    snapshot.active_slot = Z5_NO_SLOT;
    unknown();
    snapshot.active_slot = Z5_GRIP_B;
    unknown();
    snapshot.grip_attached = 1;
    unknown();
    snapshot.slot[2].valid = 1;
    snapshot.slot[2].charge_pct = 101;
    unknown();
    snapshot.slot[2].charge_pct = 30;
    external = (Z5External){false, true};
    PortPowerInfo r = reading();
    assert(r.source == PORT_POWER_BATTERY && r.percent == 30 && !r.flags);
    assert(!m3_power_file_refused(&power));
    snapshot.slot[2].charge_pct = 29;
    external = (Z5External){true, true};
    r = reading();
    assert(r.source == PORT_POWER_EXTERNAL && r.percent == UINT32_MAX && !r.flags);
    assert(!m3_power_file_refused(&power));
    external.active = false;
    assert(reading().flags == PORT_POWER_HOLD_FILES);
    assert(m3_power_file_refused(&power));
    assert(!m3_power_refuses_write(&power, M3_WRITE_SETTINGS));
    snapshot.active_slot = Z5_BODY;
    snapshot.grip_attached = 0;
    snapshot.slot[0] = (Z5PowerSlotV1){.valid=1, .charge_pct=100};
    empty = true;
    assert(reading().flags == 7);
    assert(m3_power_refuses_write(&power, M3_WRITE_SETTINGS));
    assert(m3_power_file_refused(&power));
    assert(set_floor(3, 0).floor == 1);
    assert(set_floor(1, 0).flags == PORT_POWER_EXHAUSTED);
    assert(reading().refused == 3);
    power.exhausted = NULL;
    snapshot.slot[0].charge_pct = 0;
    assert(!reading().flags);
    empty = false;
    power.exhausted = exhausted;
}

typedef struct {
    uint64_t epoch;
    bool abort, swap, overrun, fail_close;
    uint32_t status, limit, flags, opens, closes, retired, writes, pos, used;
    int32_t error;
    char path[160];
    uint8_t data[M3_CHUNK];
} Card;

static Card card = {.epoch = 22, .limit = M3_CHUNK};
static M3Media media = {&card, 22, 'B'};

static bool live(const M3Media *m)
{
    Card *c = m->ctx;
    return !c->abort && m->generation == c->epoch;
}

static int32_t card_open(const M3Media *m, const char *path, uint32_t flags)
{
    assert(live(m) && strlen(path) < sizeof card.path);
    strcpy(card.path, path);
    card.flags = flags;
    card.opens++;
    card.pos = 0;
    if (card.swap) card.epoch++;
    return card.error ? card.error : (int32_t)card.opens;
}

static uint32_t card_read(const M3Media *m, int32_t fd, void *dest, uint32_t n, uint32_t *done)
{
    assert(live(m) && fd > 0);
    *done = card.used - card.pos;
    if (*done > n) *done = n;
    memcpy(dest, card.data+card.pos, *done);
    card.pos += *done;
    if (card.overrun) *done = n+1;
    return card.status;
}

static uint32_t card_write(const M3Media *m, int32_t fd, const void *src, uint32_t n, uint32_t *done)
{
    assert(live(m) && fd > 0);
    card.writes++;
    *done = n > card.limit ? card.limit : n;
    assert(*done <= M3_CHUNK - card.pos);
    memcpy(card.data+card.pos, src, *done);
    card.pos += *done;
    card.used = card.pos;
    return card.status;
}

static uint32_t card_seek(const M3Media *m, int32_t fd, int64_t off, uint32_t where, uint64_t *pos)
{
    assert(live(m) && fd > 0);
    int64_t base = where == FX_SEEK_SET ? 0 : where == FX_SEEK_END ? card.used : card.pos;
    if (off < -base || off > INT64_MAX - base) return 123;
    *pos = (uint64_t)(base + off);
    if (*pos <= card.used) card.pos = (uint32_t)*pos;
    return 0;
}

static uint32_t card_release(const M3Media *m, int32_t fd, bool online)
{
    assert(fd > 0 && online == live(m));
    if (online) card.closes++;
    else card.retired++;
    return card.fail_close ? 7u : 0u;
}

static bool interrupt_floor(void *ctx)
{
    assert(ctx == &power);
    card.abort = true;
    return false;
}

static M3Files files = {.ops = {live, card_open, card_read, card_write, card_seek, card_release,
                                m3_power_file_refused, &power, NULL}};

static FxResult call(uint64_t owner)
{
    return m3_files_call(&files, owner, &q, &a);
}

static FxResult attach(uint64_t owner, const char *id)
{
    return m3_files_attach(&files, owner, FX_SDK_FILES, id, media);
}

static FxResult open_as(uint64_t owner, const char *name, uint32_t mode)
{
    FxFileRequest r = {.mode = mode};
    assert(strlen(name) <= sizeof r.name);
    memcpy(r.name, name, strlen(name));
    request(FX_FILE_OPEN, &r, sizeof r);
    return call(owner);
}

static FxResult io(uint64_t op, uint64_t h, uint32_t n)
{
    FxFileRequest r = {.handle=h, .bytes=n};
    request(op, &r, sizeof r);
    if (op == FX_FILE_WRITE && n <= M3_CHUNK) {
        for (uint32_t i = 0; i < n; ++i) q.data[sizeof r + i] = (uint8_t)i;
        q.bytes += n;
    }
    return call(1);
}

static FxResult close_as(uint64_t user, uint64_t h)
{
    request(FX_FILE_CLOSE, NULL, 0);
    q.arg[3] = h;
    return call(user);
}

static void test_attach(void)
{
    assert(m3_files_attach(&files, 1, FX_SDK_QUERY, "id", media) == FX_CAPABILITY);
    assert(attach(0, "id") == FX_ARGUMENT);
    const char *bad[] = {NULL, "", "nul", "aux", "com1", "lpt9", "x.x", "a/b", "A", "{", "debugb~1",
                         "01234567890123456789012345678901"};
    for (size_t i = 0; i < sizeof bad / sizeof *bad; ++i) assert(attach(1, bad[i]) == FX_ARGUMENT);
    media.drive = 'C';
    assert(attach(1, "id") == FX_ARGUMENT);
    media.drive = 'A';
    card.abort = true;
    assert(attach(1, "id") == FX_INTERRUPTED);
    card.abort = false;
    assert(attach(1, "alpha-9_mod") == FX_OK);
    assert(attach(1, "different") == FX_BUSY);
    media.drive = 'B';
    assert(attach(2, "0123456789012345678901234567890") == FX_OK);
    for (unsigned i = 3; i <= M3_FILE_OWNERS; ++i) {
        char id[2] = {(char)('a'+i), 0};
        assert(attach(i, id) == FX_OK);
    }
    assert(attach(9, "full") == FX_BUDGET);
    assert(m3_files_detach(&files, 9) == FX_STALE && m3_files_panic(&files, 0) == FX_STALE);
    assert(call(0) == FX_STALE && call(9) == FX_STALE);
    assert(m3_files_call(&files, 1, NULL, &a) == FX_ARGUMENT);
    assert(m3_files_call(&files, 1, &q, NULL) == FX_ARGUMENT);
    request(FX_FILE_QUERY, NULL, 0);
    assert(call(1) == FX_OK);
    FxFileInfo info;
    memcpy(&info, a.data, sizeof info);
    assert(a.bytes == 32 && info.abi == 1 && info.bytes == 32 && info.operations == 0x7e);
    assert(info.max_chunk == 688 && info.path_bytes == 64 && info.max_module_bytes == 8u*1024u*1024u);
    assert(!info.reserved[0] && !info.reserved[1]);
    q.bytes = 1;
    assert(call(1) == FX_ARGUMENT);
    q.arg[3] = 1;
    assert(call(1) == FX_ARGUMENT);
    request(UINT64_C(0x100000001), NULL, 0);
    assert(call(1) == FX_CAPABILITY);
}

static void test_paths(void)
{
    const char *bad[] = {""," x", "x/ y", "x\\ z", "/x", "\\x", "a:", "C:\\x", ".", "..", "x/../a", "x\\.\\a",
        "folder/", "dir//x", "d.\\x", "d \\x", "a*", "a?", "a\"", "a<", "a>", "a|",
        "\x01", "\x7f", "\xc0", "a~1", "CON", "PRN.ext", "Aux", "NuL .txt", "nUL/hi",
        "cOm1.jpg", "COM9", "a/LPT1/hi", "lpt9.txt", "abc.", "abc "};
    for (size_t i = 0; i < sizeof bad / sizeof *bad; ++i)
        assert(open_as(1, bad[i], 0) == FX_ARGUMENT);
    char long_path[65];
    memset(long_path, 'x', 64);
    long_path[64] = 0;
    assert(open_as(1, long_path, 0) == FX_ARGUMENT && !card.opens);
    long_path[63] = 0;
    assert(open_as(2, long_path, 0) == FX_OK);
    assert(strlen(card.path) == 112 && card.path[0] == 'B');
    assert(close_as(2, a.value[0]) == FX_OK);
    assert(open_as(1, "com0/.hidden/LPTA/com10\\a.txt", 0) == FX_OK);
    assert(!strcmp(card.path, "A:\\FENESTRA\\DATA\\alpha-9_mod\\com0\\.hidden\\LPTA\\com10\\a.txt"));
    assert(close_as(1, a.value[0]) == FX_OK);
    card.error = (int32_t)UINT32_C(0x80000010);
    assert(open_as(1, "x", 0) == FX_EMPTY && a.value[3] == UINT32_C(0x80000010));
    card.error = -1;
    assert(open_as(1, "x", 0) == FX_IO && a.value[3] == UINT32_MAX);
    card.error = 0;
}

static void test_modes(void)
{
    assert(open_as(1, "z", 5) == FX_ARGUMENT);
    q.bytes = 1;
    assert(call(1) == FX_ARGUMENT);
    FxFileOriginalOpen r = {.file = {.name="t", .handle=7}};
    request(FX_FILE_OPEN, &r, sizeof r.file);
    assert(call(1) == FX_ARGUMENT);
    r.file.handle = 0;
    r.file.bytes = 1;
    request(FX_FILE_OPEN, &r, sizeof r.file);
    assert(call(1) == FX_ARGUMENT);
    r.file.bytes = 0;
    request(FX_FILE_OPEN, &r, sizeof r);
    assert(call(1) == FX_ARGUMENT);
    assert(open_as(1, "t", FX_FILE_ORIGINAL_FLAGS) == FX_ARGUMENT);
    r.file.mode = FX_FILE_ORIGINAL_FLAGS;
    r.attributes = 1;
    request(FX_FILE_OPEN, &r, sizeof r);
    assert(call(1) == FX_ARGUMENT);
    r.attributes = 0;
    r.flags = 0xffff;
    request(FX_FILE_OPEN, &r, sizeof r);
    assert(call(1) == FX_CAPABILITY);
    r.flags = 0x301;
    request(FX_FILE_OPEN, &r, sizeof r);
    assert(call(1) == FX_OK && card.flags == 0x301);
    uint64_t h = a.value[0];
    assert(io(FX_FILE_READ, h, 1) == FX_ARGUMENT);
    assert(close_as(1, h) == FX_OK);
    files.ops.write_refused = NULL;
    assert(open_as(1, "t", FX_FILE_CREATE_EXCLUSIVE) == FX_OK && card.flags == 0x101);
    h = a.value[0];
    assert(io(FX_FILE_READ, h, 1) == FX_ARGUMENT);
    assert(close_as(1, h) == FX_OK);
    files.ops.write_refused = m3_power_file_refused;
    assert(open_as(1, "t", FX_FILE_READ_ONLY) == FX_OK && !card.flags);
    h = a.value[0];
    assert(io(FX_FILE_WRITE, h, 1) == FX_ARGUMENT);
    assert(close_as(2, h) == FX_STALE && close_as(1, 0) == FX_STALE);
    q.bytes = 3;
    assert(call(1) == FX_ARGUMENT);
    q.arg[3] = h;
    assert(call(1) == FX_ARGUMENT);
    FxFileRequest c = {.handle=h};
    request(FX_FILE_CLOSE, &c, sizeof c);
    card.fail_close = true;
    assert(call(1) == FX_CLOSE && a.value[3] == 7);
    card.fail_close = false;
    assert(call(1) == FX_STALE);
}

static void test_io(void)
{
    assert(open_as(1, "state", FX_FILE_READ_WRITE) == FX_OK && card.flags == 0x102);
    uint64_t h = a.value[0];
    assert(io(FX_FILE_READ, h, 0) == FX_ARGUMENT);
    assert(io(FX_FILE_READ, h, M3_CHUNK+1) == FX_ARGUMENT);
    assert(io(FX_FILE_WRITE, h, M3_CHUNK+1) == FX_ARGUMENT);
    q.bytes = 0;
    assert(call(1) == FX_ARGUMENT);
    q.bytes = FX_SERVICE_BYTES + 1;
    assert(call(1) == FX_ARGUMENT);
    assert(io(FX_FILE_READ, 0, 2) == FX_STALE);
    assert(io(FX_FILE_WRITE, h+1, 2) == FX_STALE);
    q.bytes--;
    assert(call(1) == FX_ARGUMENT);
    assert(io(FX_FILE_WRITE, h, M3_CHUNK) == FX_OK && a.value[0] == M3_CHUNK);
    assert(call(2) == FX_STALE);
    FxFileSeekRequest s = {.handle=h, .whence=FX_SEEK_END, .offset=-(int64_t)M3_CHUNK};
    request(FX_FILE_SEEK, &s, sizeof s);
    assert(call(1) == FX_OK && !a.value[0]);
    assert(io(FX_FILE_READ, h, M3_CHUNK) == FX_OK && a.bytes == M3_CHUNK);
    for (unsigned i = 0; i < M3_CHUNK; ++i) assert(a.data[i] == (uint8_t)i);
    assert(io(FX_FILE_READ, h, 1) == FX_OK && !a.bytes);
    s.whence = FX_SEEK_CURRENT;
    s.offset = 0;
    request(FX_FILE_SEEK, &s, sizeof s);
    assert(call(1) == FX_OK && a.value[0] == M3_CHUNK);
    s.whence = FX_SEEK_SET;
    s.offset = INT64_C(0x100000001);
    request(FX_FILE_SEEK, &s, sizeof s);
    assert(call(1) == FX_OK && a.value[0] == UINT64_C(0x100000001));
    s.offset = -1;
    request(FX_FILE_SEEK, &s, sizeof s);
    assert(call(1) == FX_IO && a.value[3] == 123);
    s.offset = 0;
    request(FX_FILE_SEEK, &s, sizeof s);
    assert(call(1) == FX_OK && call(2) == FX_STALE);
    s.handle = 0;
    request(FX_FILE_SEEK, &s, sizeof s);
    assert(call(1) == FX_STALE);
    s.whence = 3;
    request(FX_FILE_SEEK, &s, sizeof s);
    assert(call(1) == FX_ARGUMENT);
    s.reserved = 1;
    request(FX_FILE_SEEK, &s, sizeof s);
    assert(call(1) == FX_ARGUMENT);
    q.bytes--;
    assert(call(1) == FX_ARGUMENT);
    card.limit = 3;
    assert(io(FX_FILE_WRITE, h, 10) == FX_OK && a.value[0] == 3);
    card.status = 99;
    card.limit = 0;
    assert(io(FX_FILE_WRITE, h, 10) == FX_IO && a.value[3] == 99 && !a.value[0]);
    assert(io(FX_FILE_READ, h, 10) == FX_IO && a.value[3] == 99 && !a.bytes);
    card.status = 0;
    card.overrun = true;
    assert(io(FX_FILE_READ, h, 1) == FX_INTEGRITY && !a.bytes);
    card.overrun = false;
    assert(close_as(1, h) == FX_STALE);
}

static void test_floor_and_abort(void)
{
    uint32_t before = card.writes;
    assert(open_as(1, "cfg", FX_FILE_READ_WRITE) == FX_OK);
    uint64_t h = a.value[0];
    assert(set_floor(1, 20).flags == PORT_POWER_HOLD_FILES);
    assert(open_as(1, "cfg", FX_FILE_WRITE_TRUNCATE) == FX_STATE);
    assert(io(FX_FILE_WRITE, h, 3) == FX_STATE && card.writes == before);
    assert(open_as(1, "cfg", FX_FILE_READ_ONLY) == FX_OK);
    assert(close_as(1, a.value[0]) == FX_OK);
    assert(io(FX_FILE_READ, h, 5) == FX_OK && a.bytes == 3);
    assert(reading().refused == 5);
    m3_power_panic(&power, 1);
    assert(!m3_power_file_refused(&power));
    files.ops.write_refused = interrupt_floor;
    uint32_t prior = card.retired;
    assert(io(FX_FILE_WRITE, h, 1) == FX_INTERRUPTED && card.retired == prior+1);
    assert(call(1) == FX_STALE);
    card.abort = false;
    assert(attach(1, "alpha-9_mod") == FX_OK);
    assert(open_as(1, "cfg", FX_FILE_CREATE_EXCLUSIVE) == FX_INTERRUPTED);
    card.abort = false;
    files.ops.write_refused = m3_power_file_refused;
    assert(attach(1, "alpha-9_mod") == FX_OK);
    card.swap = true;
    assert(open_as(1, "swap", 0) == FX_INTERRUPTED && !a.value[0] && card.retired == prior+2);
    card.swap = false;
    assert(call(2) == FX_INTERRUPTED);
    media.generation = card.epoch;
    assert(attach(1, "a") == FX_OK && attach(2, "b") == FX_OK);
    assert(open_as(1, "read", 0) == FX_OK);
    h = a.value[0];
    card.abort = true;
    assert(io(FX_FILE_READ, h, 1) == FX_INTERRUPTED && card.retired == prior+3);
    card.abort = false;
    assert(attach(1, "a") == FX_OK);
    assert(close_as(1, h) == FX_STALE);
}

static void test_teardown(void)
{
    uint32_t n = card.closes;
    for (unsigned i = 0; i < M3_HANDLES; ++i) assert(open_as(1, "one", 0) == FX_OK);
    assert(open_as(1, "extra", 0) == FX_BUDGET);
    assert(open_as(2, "two", 0) == FX_OK);
    assert(!strcmp(card.path, "B:\\FENESTRA\\DATA\\b\\two"));
    uint64_t h = a.value[0];
    card.fail_close = true;
    assert(m3_files_panic(&files, 1) == FX_CLOSE && card.closes == n+M3_HANDLES);
    card.fail_close = false;
    assert(close_as(2, h) == FX_OK);
    assert(open_as(2, "two", 0) == FX_OK);
    assert(m3_files_detach(&files, 2) == FX_OK && card.closes == n+M3_HANDLES+2);
    assert(open_as(3, "old", 0) == FX_INTERRUPTED);
    assert(attach(3, "d") == FX_OK);
    files.serial = UINT64_MAX;
    assert(open_as(3, "never", 0) == FX_BUDGET);
    assert(card.opens == card.closes + card.retired + 2); /* two failed opens */
}

static void test_quota(void)
{
    files = (M3Files){.ops=files.ops};
    files.ops.write_refused = NULL;
    card = (Card){.epoch=22, .limit=3};
    media = (M3Media){&card, 22, 'A'};
    assert(attach(1, "quota") == FX_OK && attach(2, "other") == FX_OK);
    assert(open_as(1, "first", FX_FILE_READ_WRITE) == FX_OK);
    uint64_t first = a.value[0];
    assert(io(FX_FILE_WRITE, first, 10) == FX_OK && a.value[0] == 3);
    assert(close_as(1, first) == FX_OK);
    assert(open_as(1, "second", FX_FILE_READ_WRITE) == FX_OK);
    uint64_t second = a.value[0];
    FxFileSeekRequest seek = {.handle=second, .whence=FX_SEEK_SET, .offset=M3_WRITE_QUOTA};
    request(FX_FILE_SEEK, &seek, sizeof seek);
    assert(call(1) == FX_OK && io(FX_FILE_WRITE, second, 1) == FX_BUDGET && card.writes == 1);
    seek.offset = 0;
    card.limit = M3_CHUNK;
    for (unsigned left = M3_WRITE_QUOTA - 4; left;) {
        uint32_t n = left < M3_CHUNK ? left : M3_CHUNK;
        request(FX_FILE_SEEK, &seek, sizeof seek);
        assert(call(1) == FX_OK && io(FX_FILE_WRITE, second, n) == FX_OK);
        left -= n;
    }
    request(FX_FILE_SEEK, &seek, sizeof seek);
    assert(call(1) == FX_OK);
    unsigned before = card.writes;
    assert(io(FX_FILE_WRITE, second, 2) == FX_BUDGET && card.writes == before);
    assert(io(FX_FILE_WRITE, second, 1) == FX_OK && files.written[0] == M3_WRITE_QUOTA);
    assert(io(FX_FILE_WRITE, second, 1) == FX_BUDGET && card.writes == before+1);
    assert(m3_files_detach(&files, 1) == FX_OK && attach(1, "quota") == FX_OK);
    assert(open_as(1, "third", FX_FILE_WRITE_TRUNCATE) == FX_BUDGET);
    assert(open_as(1, "second", FX_FILE_READ_ONLY) == FX_OK);
    assert(open_as(2, "first", FX_FILE_READ_WRITE) == FX_OK);
    FxFileRequest r = {.handle=a.value[0], .bytes=1};
    request(FX_FILE_WRITE, &r, sizeof r);
    q.data[q.bytes++] = 1;
    assert(call(2) == FX_OK && files.written[1] == 1);
    assert(m3_files_detach(&files, 1) == FX_OK && m3_files_detach(&files, 2) == FX_OK);
}

#ifdef M3_COMPARE_POWER
#include "power_status.h"

/* Only the host reference build links M6GA core/power_status.c. */
static PowerReading reference;
void power_status_read(PowerReading *out) { *out = reference; }
void *fx_memcpy(void *d, const void *s, size_t n) { return memcpy(d, s, n); }

static void differential(void)
{
    M3Power local = {.cache=&cache, .read=sample, .exhausted=exhausted};
    assert(m3_power_attach(&local, 101) == FX_OK && power_status_attach(101) == FX_OK);
    assert(m3_power_attach(&local, 202) == FX_OK && power_status_attach(202) == FX_OK);
    available = false;
    empty = false;
    external = (Z5External){0};
    snapshot = (Z5PowerSnapshotV1){.abi=1, .bytes=sizeof snapshot, .valid=1,
        .battery_status=Z5_BATT_OK, .active_slot=Z5_BODY, .slot={{.valid=1}}};
    unsigned compared = 0;
    for (uint32_t f = 0; f <= 50; ++f) {
        PortPowerFloor want = {f, 0};
        request(PORT_POWER_FLOOR, &want, sizeof want);
        FxServiceReply ref = {0};
        assert(m3_power_call(&local, 101, &q, &a) == FX_OK);
        assert(power_status_call(101, PORT_POWER_FLOOR, &q, &ref) == FX_OK);
        assert(a.bytes == ref.bytes && !memcmp(a.data, ref.data, 32));
        request(PORT_POWER_READ, NULL, 0);
        for (uint32_t k = 0; k < 204; ++k) {
            available = k != 203;
            external = (Z5External){true, k == 202};
            empty = k >= 101 && k < 202;
            snapshot.slot[0].charge_pct = (uint8_t)(k % 101);
            reference = (PowerReading){!available ? PORT_POWER_UNKNOWN :
                external.active ? PORT_POWER_EXTERNAL : PORT_POWER_BATTERY,
                k % 101, empty};
            assert(m3_power_refuses_write(&local, M3_WRITE_FILE) ==
                   (power_status_refuses(POWER_WRITE_FILE) != 0));
            assert(m3_power_refuses_write(&local, M3_WRITE_SETTINGS) ==
                   (power_status_refuses(POWER_WRITE_SETTINGS) != 0));
            assert(m3_power_call(&local, 202, &q, &a) == FX_OK);
            assert(power_status_call(202, PORT_POWER_READ, &q, &ref) == FX_OK);
            assert(a.bytes == 32 && ref.bytes == 32 && !memcmp(a.data, ref.data, 32));
            ++compared;
        }
    }
    power_status_detach(101);
    power_status_detach(202);
    printf("M6GA differential %u READ pairs + 51 FLOOR pairs passed\n", compared);
}
#endif

int main(void)
{
    test_power();
    test_attach();
    test_paths();
    test_modes();
    test_io();
    test_floor_and_abort();
    test_teardown();
    test_quota();
#ifdef M3_COMPARE_POWER
    differential();
#endif
    printf("PASS power, paths, files, floor, media, teardown | M3Power=%zu M3Files=%zu\n",
           sizeof power, sizeof files);
    return 0;
}
