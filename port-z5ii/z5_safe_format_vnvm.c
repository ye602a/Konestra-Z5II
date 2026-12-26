// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "z5_safe_format_vnvm.h"

static const char protected_names[][12] = {
    "FENESTRA", "FWEXT", "FURRYKON", "SAPPLED.BIN", "SAFE.FLG", "SAFE.FLAG"
};
enum { PROTECTED_COUNT = sizeof protected_names / sizeof protected_names[0] };

static char upper(char c)
{
    return c >= 'a' && c <= 'z' ? (char)(c - 32) : c;
}

static bool same(const char *a, const char *b)
{
    while (upper(*a) == upper(*b)) {
        if (!*a++)
            return true;
        ++b;
    }
    return false;
}

static bool keep(const char *name)
{
    for (unsigned i = 0; i < PROTECTED_COUNT; ++i)
        if (same(name, protected_names[i]))
            return true;
    return false;
}

/* Reject traversal, drive overrides and ambiguous trailing components. */
static unsigned append(char *path, unsigned end, const char *name)
{
    if (!name || !*name)
        return 0;
    if (end > 3)
        path[end++] = '\\';
    while (*name) {
        unsigned char c = (unsigned char)*name++;
        if (end >= Z5_PATH_BYTES - 1 || c < 32 || c == ':' || c == '/' ||
            c == '\\' || c == '*' || c == '?')
            return 0;
        path[end++] = (char)c;
    }
    if (path[end - 1] == '.' || path[end - 1] == ' ')
        return 0;
    path[end] = 0;
    return end;
}

static int verify(const z5_format_vfs *fs, char *path, uint64_t tokens[],
                  int states[], bool after)
{
    int present = 0;
    for (unsigned i = 0; i < PROTECTED_COUNT; ++i) {
        uint64_t token = 0;
        (void)append(path, 3, protected_names[i]);
        int s = fs->stat(fs->ctx, path, &token);
        if ((unsigned)s > 1 || (after && (states[i] != s || tokens[i] != token)))
            return -1;
        if (!s)
            present = 1;
        states[i] = s;
        tokens[i] = token;
    }
    return present;
}

static bool walk(const z5_format_vfs *fs, char *path, unsigned end, unsigned depth,
                 const char *const *media, uint32_t count)
{
    if (depth > 16)
        return false;
    uint32_t cursor = 0;
    for (;;) {
        path[end] = 0;
        z5_dirent e;
        uint32_t prev = cursor;
        int rc = fs->list(fs->ctx, path, &cursor, &e);
        if (rc != 0)
            return rc == 1;
        unsigned len = append(path, end, e.name);
        if (!len || prev == cursor)
            return false;
        if (!depth) {
            if (keep(e.name))
                continue;
            uint32_t i = 0;
            while (i < count && !same(e.name, media[i]))
                ++i;
            if (i == count)
                continue;
        }
        if (e.kind == Z5_DIR) {
            if (!walk(fs, path, len, depth + 1, media, count))
                return false;
            if (depth && fs->remove_dir(fs->ctx, path))
                return false;
        } else if (!depth || e.kind != Z5_FILE || fs->remove_file(fs->ctx, path)) {
            return false;
        }
    }
}

z5_format_result z5_safe_format_handle(uint32_t cmd, char drive, char boot,
                                       bool enabled, const z5_format_vfs *fs,
                                       const char *const *media, uint32_t count,
                                       uint32_t *status)
{
    if (!enabled || drive != boot)
        return Z5_SFMT_PASSTHROUGH;
    if (!status)
        return Z5_SFMT_HANDLED_ERROR;
    uint32_t saved = *status;
    *status = 1;
    if ((cmd != Z5_FMT_CMD_STD && cmd != Z5_FMT_CMD_MBR) ||
        (drive != 'A' && drive != 'B') || !fs || !fs->list ||
        !fs->stat || !fs->remove_dir || !fs->remove_file || (count && !media))
        return Z5_SFMT_HANDLED_ERROR;

    char path[Z5_PATH_BYTES];
    path[0] = drive;
    path[1] = ':';
    path[2] = '\\';
    for (uint32_t i = 0; i < count; ++i)
        if (!append(path, 3, media[i]) || keep(media[i]))
            return Z5_SFMT_HANDLED_ERROR;
    uint64_t tokens[PROTECTED_COUNT];
    int states[PROTECTED_COUNT];
    int pre = verify(fs, path, tokens, states, false);
    if (pre == 0) {
        *status = saved;
        return Z5_SFMT_PASSTHROUGH;
    }
    if (pre < 0 || !walk(fs, path, 3, 0, media, count) ||
        verify(fs, path, tokens, states, true) < 0)
        return Z5_SFMT_HANDLED_ERROR;
    *status = 0;
    return Z5_SFMT_HANDLED_OK;
}

#define BLOCKS(X) \
    X(0x07, 0x800c) X(0x0d, 0xd1ec) X(0x0e, 0x13b6c) X(0x0f, 0x13b6c) \
    X(0x10, 0x18638) X(0x11, 0x23534) X(0x4c, 0xfa70) X(0x4f, 0x10) \
    X(0x55, 0x12784) X(0x57, 0x317f0)
#define SPEC(id, n) {id, n},
#define COUNT(id, n) + 1u
#define TOTAL(id, n) + n
#define LOW(id, n) | ((uint64_t)((id) < 64) << ((id) & 63))
#define HIGH(id, n) | ((uint64_t)((id) >= 64) << ((id) & 63))
const z5_block_spec z5_vnvm_specs[Z5_VNVM_COUNT] = { BLOCKS(SPEC) };
const uint64_t z5_vnvm_masks[2] = { 0 BLOCKS(LOW), 0 BLOCKS(HIGH) };
_Static_assert((0 BLOCKS(COUNT)) == 10u && Z5_VNVM_COUNT == 10, "count");
_Static_assert((0 BLOCKS(TOTAL)) == 835120u && Z5_VNVM_TOTAL == 835120, "size");
_Static_assert((0 BLOCKS(LOW)) == 0x000000000003e080ULL, "low");
_Static_assert((0 BLOCKS(HIGH)) == 0x0000000000a09000ULL, "high");
_Static_assert(offsetof(z5_schema, bytes) == 8, "schema ABI");

static void copy(uint8_t *dst, const uint8_t *src, uint32_t n)
{
    while (n--)
        *dst++ = *src++;
}

static int find(uint32_t id)
{
    for (int i = 0; i < Z5_VNVM_COUNT; ++i)
        if (z5_vnvm_specs[i].id == id)
            return i;
    return -1;
}

int z5_vnvm_latch(z5_vnvm *v, const z5_buffer *buf, uint32_t count,
                  const uint8_t target[32])
{
    if (!v)
        return -1;
    if (v->latched)
        return 0;
    v->failed = true;
    if (!buf || count != Z5_VNVM_COUNT || !target)
        return -1;
    for (unsigned i = 0; i < count; ++i) {
        uintptr_t base = (uintptr_t)buf[i].data;
        uint32_t n = z5_vnvm_specs[i].bytes;
        if (!base || buf[i].capacity < n || base > UINTPTR_MAX - n)
            return -1;
        for (unsigned j = 0; j < i; ++j) {
            uintptr_t other = (uintptr_t)buf[j].data;
            if (base < other + z5_vnvm_specs[j].bytes && other < base + n)
                return -1;
        }
    }
    for (unsigned i = 0; i < count; ++i) {
        v->blocks[i].data = buf[i].data;
        v->blocks[i].active = 1; /* first write goes to .0 */
    }
    copy(v->target, target, 32);
    v->failed = false;
    v->latched = true;
    return 0;
}

static z5_vnvm_result check(const z5_vnvm *v, int i)
{
    if (i < 0)
        return Z5_VNVM_PASSTHROUGH;
    if (!v || v->failed)
        return Z5_VNVM_ERROR;
    return v->latched ? Z5_VNVM_OK : Z5_VNVM_PASSTHROUGH;
}

z5_vnvm_result z5_vnvm_read_block(const z5_vnvm *v, uint32_t id, void *dst, uint32_t n)
{
    int i = find(id);
    z5_vnvm_result r = check(v, i);
    if (r != Z5_VNVM_OK)
        return r;
    const z5_shadow *s = &v->blocks[i];
    if (s->erased)
        return Z5_VNVM_ERASED;
    if (!dst || n != z5_vnvm_specs[i].bytes)
        return Z5_VNVM_ERROR;
    if (!s->valid)
        return Z5_VNVM_PASSTHROUGH;
    copy(dst, s->data, n);
    return Z5_VNVM_OK;
}

static z5_vnvm_result change(z5_vnvm *v, uint32_t id, const void *src,
                              uint32_t n, uint64_t now, bool erase)
{
    int i = find(id);
    z5_vnvm_result r = check(v, i);
    if (r != Z5_VNVM_OK)
        return r;
    z5_shadow *s = &v->blocks[i];
    if (s->generation == UINT64_MAX)
        return Z5_VNVM_ERROR;
    if (!erase) {
        if (!src || n != z5_vnvm_specs[i].bytes)
            return Z5_VNVM_ERROR;
        copy(s->data, src, n);
    }
    ++s->generation;
    s->dirty_ms = now;
    s->dirty = s->valid = true;
    s->erased = erase;
    return Z5_VNVM_OK;
}

z5_vnvm_result z5_vnvm_write_block(z5_vnvm *v, uint32_t id, const void *src,
                                    uint32_t n, uint64_t now)
{
    return change(v, id, src, n, now, false);
}

z5_vnvm_result z5_vnvm_erase_block(z5_vnvm *v, uint32_t id, uint64_t now)
{
    return change(v, id, NULL, 0, now, true);
}

z5_vnvm_result z5_vnvm_read_schema(const z5_vnvm *v, uint32_t id, const z5_schema *d)
{
    z5_vnvm_result r = check(v, find(id));
    if (r != Z5_VNVM_OK)
        return r;
    return d ? z5_vnvm_read_block(v, id, d->ptr, d->bytes) : Z5_VNVM_ERROR;
}

z5_vnvm_result z5_vnvm_write_schema(z5_vnvm *v, uint32_t id, const z5_schema *d, uint64_t now)
{
    z5_vnvm_result r = check(v, find(id));
    if (r != Z5_VNVM_OK)
        return r;
    return d ? z5_vnvm_write_block(v, id, d->ptr, d->bytes, now) : Z5_VNVM_ERROR;
}

/* FNVM v1. Byte access works even on unaligned card input. */
enum { MAGIC = 0x4d564e46, TARGET = 16, GEN = 48, ID = 56, LEN = 60, CRC = 64 };
static uint32_t get(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put(uint8_t *p, uint32_t val)
{
    for (unsigned i = 0; i < 4; ++i)
        p[i] = (uint8_t)(val >> (8 * i));
}

static uint64_t generation(const uint8_t *p)
{
    return get(p + GEN) | (uint64_t)get(p + GEN + 4) << 32;
}

static uint32_t crc32(const uint8_t *p, uint32_t n)
{
    uint32_t c = UINT32_MAX;
    for (uint32_t i = 0; i < n; ++i) {
        if (i >= CRC && i < Z5_FNVM_HEADER)
            continue;
        c ^= p[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            c = (c >> 1) ^ ((0u - (c & 1u)) & 0xedb88320u);
    }
    return ~c;
}

static bool valid(const z5_vnvm *v, int i, z5_record file)
{
    const uint8_t *p = file.data;
    if (!p || file.bytes < Z5_FNVM_HEADER || get(p) != MAGIC || get(p+4) != 1 ||
        get(p+8) != Z5_FNVM_HEADER || get(p+12) > 1 || get(p+68) ||
        !generation(p) || get(p+ID) != z5_vnvm_specs[i].id)
        return false;
    uint32_t n = get(p+12) ? 0 : z5_vnvm_specs[i].bytes;
    if (get(p+LEN) != n || file.bytes != Z5_FNVM_HEADER + n)
        return false;
    for (unsigned j = 0; j < 32; ++j)
        if (p[TARGET+j] != v->target[j])
            return false;
    return get(p+CRC) == crc32(p, Z5_FNVM_HEADER + n);
}

int z5_vnvm_restore(z5_vnvm *v, uint32_t id, z5_record a, z5_record b)
{
    int i = find(id);
    if (check(v, i) != Z5_VNVM_OK || v->blocks[i].valid)
        return -1;
    bool va = valid(v, i, a), vb = valid(v, i, b);
    if (!va && !vb)
        return -1;
    bool use_b = vb && (!va || generation(b.data) > generation(a.data));
    const uint8_t *p = use_b ? b.data : a.data;
    z5_shadow *s = &v->blocks[i];
    s->generation = generation(p);
    s->erased = get(p+12) != 0;
    copy(s->data, p + Z5_FNVM_HEADER, get(p+LEN));
    s->active = use_b;
    s->valid = true;
    return s->active;
}

int z5_vnvm_begin_flush(z5_vnvm *v, uint32_t id, uint64_t now, bool force,
                         z5_buffer scratch, z5_flush *job)
{
    int i = find(id);
    if (check(v, i) != Z5_VNVM_OK || !job)
        return -1;
    z5_shadow *s = &v->blocks[i];
    if (!s->dirty || s->pending ||
        (!force && (now < s->dirty_ms || now - s->dirty_ms < Z5_VNVM_DELAY_MS)))
        return 0;

    uint32_t n = s->erased ? 0 : z5_vnvm_specs[i].bytes;
    uint8_t *p = scratch.data;
    if (!p || scratch.capacity < Z5_FNVM_HEADER + n)
        return -1;
    put(p, MAGIC);
    put(p+4, 1);
    put(p+8, Z5_FNVM_HEADER);
    put(p+12, s->erased);
    copy(p+TARGET, v->target, 32);
    put(p+GEN, (uint32_t)s->generation);
    put(p+GEN+4, (uint32_t)(s->generation >> 32));
    put(p+ID, id);
    put(p+LEN, n);
    put(p+68, 0);
    copy(p+Z5_FNVM_HEADER, s->data, n);
    job->bytes = Z5_FNVM_HEADER + n;
    put(p+CRC, crc32(p, job->bytes));
    job->generation = s->pending = s->generation;
    job->id = id;
    job->slot = s->active ^ 1u;
    return 1;
}

bool z5_vnvm_finish_flush(z5_vnvm *v, const z5_flush *job, bool committed)
{
    if (!job)
        return false;
    int i = find(job->id);
    if (check(v, i) != Z5_VNVM_OK)
        return false;
    z5_shadow *s = &v->blocks[i];
    if (!s->pending || s->pending != job->generation || job->slot != (s->active ^ 1u))
        return false;
    if (committed) {
        s->active = (uint8_t)job->slot;
        s->dirty = s->generation != job->generation;
    }
    s->pending = 0;
    return true;
}
