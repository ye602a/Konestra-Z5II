// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "m3_private_files.h"

_Static_assert(sizeof(FxFileRequest) == 80 && sizeof(FxFileInfo) == 32 &&
               sizeof(FxFileSeekRequest) == 24 && M3_CHUNK == 688, "WL card.files v1");

static void copy_bytes(void *to, const void *from, size_t n)
{
    unsigned char *d = to;
    const unsigned char *s = from;
    while (n--) *d++ = *s++;
}

/* Match the DOS device stem even with mixed case, extensions or stem padding. */
static bool reserved(const char *s, unsigned n)
{
    unsigned len = 0;
    while (len < n && s[len] != '.') ++len;
    while (len && s[len - 1] == ' ') --len;
    if (len != 3 && len != 4) return false;
    uint32_t key = 0;
    for (unsigned i = 0; i < 3; ++i)
        key = (key << 8) | ((unsigned char)s[i] | 32u);
    if (len == 3) {
        /* con, prn, aux, nul */
        return key == 0x636f6e || key == 0x70726e || key == 0x617578 || key == 0x6e756c;
    }
    /* com1..9, lpt1..9 */
    return (key == 0x636f6d || key == 0x6c7074) && s[3] >= '1' && s[3] <= '9';
}

static bool valid_id(const char *id)
{
    if (!id || !*id) return false;
    for (unsigned i = 0; i < FX_MODULE_ID_BYTES; ++i) {
        char c = id[i];
        if (!c) return !reserved(id, i);
        if (!(c >= 'a' && c <= 'z') && !(c >= '0' && c <= '9') && c != '_' && c != '-')
            return false;
    }
    return false;
}

#define ROOT ":\\FENESTRA\\DATA\\"
enum { PATH_CAP = sizeof(ROOT) + FX_MODULE_ID_BYTES + M3_NAME };

static bool private_path(char out[PATH_CAP], const M3FileOwner *o, const char *name)
{
    *out++ = o->media.drive;
    copy_bytes(out, ROOT, sizeof(ROOT) - 1);
    out += sizeof(ROOT) - 1;
    for (const char *p = o->id; *p; ++p) *out++ = *p;
    *out++ = '\\';
    unsigned start = 0;
    for (unsigned i = 0; i < M3_NAME; ++i) {
        unsigned char c = (unsigned char)name[i];
        if (!c || c == '/' || c == '\\') {
            /* Also excludes "." and "..". */
            if (i == start || name[i-1] == '.' || name[i-1] == ' ' ||
                reserved(name + start, i - start)) return false;
            if (!c) {
                *out = 0;
                return true;
            }
            *out++ = '\\';
            start = i + 1;
        } else {
            if (c < 32 || c >= 127 || (i == start && c == ' ')) return false;
            for (const char *p = ":*?\"<>|~"; *p; ++p)
                if (c == (unsigned char)*p) return false;
            *out++ = (char)c;
        }
    }
    return false;
}

static M3FileOwner *lookup(M3Files *f, uint64_t owner)
{
    for (unsigned i = 0; i < M3_FILE_OWNERS; ++i)
        if (f->owners[i].owner == owner) return &f->owners[i];
    return NULL;
}

FxResult m3_files_attach(M3Files *f, uint64_t owner, uint32_t caps, const char *id, M3Media media)
{
    if (!(caps & FX_SDK_FILES)) return FX_CAPABILITY;
    if (!owner || !valid_id(id) || (media.drive != 'A' && media.drive != 'B')) return FX_ARGUMENT;
    if (owner > M3_FILE_OWNERS) return FX_BUDGET;
    if (lookup(f, owner)) return FX_BUSY;
    M3FileOwner *o = lookup(f, 0);
    if (!o) return FX_BUDGET;
    if (!f->ops.live(&media)) return FX_INTERRUPTED;
    if (f->ops.busy && f->ops.busy()) return FX_BUSY;
    o->owner = owner;
    o->media = media;
    unsigned i = 0;
    do { o->id[i] = id[i]; } while (id[i++]);
    return FX_OK;
}

static uint32_t release(M3Files *f, M3FileOwner *o, M3Stream *s)
{
    s->handle = 0;
    return f->ops.release(&o->media, s->fd, f->ops.live(&o->media));
}

FxResult m3_files_detach(M3Files *f, uint64_t owner)
{
    M3FileOwner *o = lookup(f, owner);
    if (!owner || !o) return FX_STALE;
    FxResult result = FX_OK;
    for (unsigned i = 0; i < M3_HANDLES; ++i) {
        M3Stream *s = &o->streams[i];
        if (s->handle && release(f, o, s)) result = FX_CLOSE;
    }
    o->owner = 0;
    return result;
}

FxResult m3_files_panic(M3Files *f, uint64_t owner)
{
    return m3_files_detach(f, owner);
}

static M3Stream *stream(M3FileOwner *o, uint64_t handle)
{
    for (unsigned i = 0; i < M3_HANDLES; ++i)
        if (o->streams[i].handle == handle) return &o->streams[i];
    return NULL;
}

static bool refused(const M3Files *f)
{
    return f->ops.write_refused && f->ops.write_refused(f->ops.power_ctx);
}

static FxResult open_file(M3Files *f, M3FileOwner *o, const FxServiceRequest *q, FxServiceReply *a)
{
    FxFileOriginalOpen req;
    if (q->bytes != sizeof req.file && q->bytes != sizeof req) return FX_ARGUMENT;
    copy_bytes(&req, q->data, q->bytes);
    FxFileRequest *r = &req.file;
    if (r->handle || r->bytes) return FX_ARGUMENT;
    static const uint32_t flags[] = {0, 0x101, 0, 0x301, 0x102};
    if (r->mode == FX_FILE_ORIGINAL_FLAGS) {
        if (q->bytes != sizeof req || req.attributes) return FX_ARGUMENT;
        /* No arbitrary native flags in a private portable grant. */
        for (unsigned i = 0; i <= FX_FILE_READ_WRITE; ++i)
            if (flags[i] == req.flags) { r->mode = i; break; }
        if (r->mode == FX_FILE_ORIGINAL_FLAGS) return FX_CAPABILITY;
    } else if (q->bytes != sizeof req.file || r->mode > FX_FILE_READ_WRITE) return FX_ARGUMENT;
    char path[PATH_CAP];
    if (!private_path(path, o, r->name)) return FX_ARGUMENT;
    M3Stream *s = stream(o, 0);
    if (!s || f->serial == UINT64_MAX) return FX_BUDGET;
    if (r->mode != FX_FILE_READ_ONLY && f->written[o->owner-1] >= M3_WRITE_QUOTA) return FX_BUDGET;
    if (r->mode != FX_FILE_READ_ONLY && refused(f)) return FX_STATE;
    if (!f->ops.live(&o->media)) return FX_INTERRUPTED;
    int32_t fd = f->ops.open(&o->media, path, flags[r->mode]);
    if (fd < 0) {
        a->value[3] = (uint32_t)fd;
        return (uint32_t)fd == UINT32_C(0x80000010) ? FX_EMPTY : FX_IO;
    }
    s->position = s->extent = 0;
    s->fd = fd;
    s->mode = r->mode;
    s->handle = ++f->serial;
    a->value[0] = s->handle;
    return FX_OK;
}

static FxResult transfer(M3Files *f, M3FileOwner *o, const FxServiceRequest *q, FxServiceReply *a)
{
    uint64_t op = q->arg[2];
    FxFileRequest r;
    if (q->bytes < sizeof r || q->bytes > FX_SERVICE_BYTES) return FX_ARGUMENT;
    copy_bytes(&r, q->data, sizeof r);
    if (!r.bytes || r.bytes > M3_CHUNK ||
        q->bytes != sizeof r + (op == FX_FILE_WRITE ? r.bytes : 0)) return FX_ARGUMENT;
    M3Stream *s = stream(o, r.handle);
    if (!r.handle || !s) return FX_STALE;
    uint32_t status, done = 0;
    if (op == FX_FILE_READ) {
        if (s->mode == FX_FILE_CREATE_EXCLUSIVE || s->mode == FX_FILE_WRITE_TRUNCATE)
            return FX_ARGUMENT;
        status = f->ops.read(&o->media, s->fd, a->data, r.bytes, &done);
    } else {
        if (s->mode == FX_FILE_READ_ONLY) return FX_ARGUMENT;
        /* Charge actual transfers across all files and leases. A seek past
         * the known extent must not create an unaccounted sparse gap. */
        uint32_t *used = &f->written[o->owner-1];
        uint64_t gap = s->position > s->extent ? s->position - s->extent : 0;
        if (r.bytes > M3_WRITE_QUOTA - *used || gap > M3_WRITE_QUOTA - *used - r.bytes)
            return FX_BUDGET;
        if (refused(f)) return FX_STATE;
        if (!f->ops.live(&o->media)) return FX_INTERRUPTED;
        status = f->ops.write(&o->media, s->fd, q->data + sizeof r, r.bytes, &done);
        if (done) *used += (uint32_t)gap + (done > r.bytes ? r.bytes : done);
    }
    a->value[3] = status;
    if (done > r.bytes || done > UINT64_MAX - s->position) {
        (void)release(f, o, s);
        return FX_INTEGRITY;
    }
    s->position += done;
    if (done && s->position > s->extent) s->extent = s->position;
    a->value[0] = done;
    if (status) return FX_IO;
    if (op == FX_FILE_READ) a->bytes = done;
    return FX_OK;
}

static FxResult dispatch(M3Files *f, M3FileOwner *o, const FxServiceRequest *q, FxServiceReply *a)
{
    uint64_t op = q->arg[2];
    if (op == FX_FILE_CLOSE) {
        uint64_t handle = q->arg[3];
        if (q->bytes) {
            if (handle || q->bytes != sizeof(FxFileRequest)) return FX_ARGUMENT;
            copy_bytes(&handle, q->data, sizeof handle);
        }
        M3Stream *s = stream(o, handle);
        if (!handle || !s) return FX_STALE;
        a->value[3] = release(f, o, s);
        return a->value[3] ? FX_CLOSE : FX_OK;
    }
    if (q->arg[3]) return FX_ARGUMENT;
    if (op == FX_FILE_QUERY) {
        if (q->bytes) return FX_ARGUMENT;
        const FxFileInfo info = {1, sizeof info, 0x7e, M3_CHUNK, M3_WRITE_QUOTA, M3_NAME, {0, 0}};
        copy_bytes(a->data, &info, sizeof info);
        a->bytes = sizeof info;
        return FX_OK;
    }
    if (op == FX_FILE_OPEN) return open_file(f, o, q, a);
    if (op == FX_FILE_SEEK) {
        FxFileSeekRequest r;
        if (q->bytes != sizeof r) return FX_ARGUMENT;
        copy_bytes(&r, q->data, sizeof r);
        if (r.reserved || r.whence > FX_SEEK_END) return FX_ARGUMENT;
        M3Stream *s = stream(o, r.handle);
        if (!r.handle || !s) return FX_STALE;
        a->value[3] = f->ops.seek(&o->media, s->fd, r.offset, r.whence, &a->value[0]);
        if (a->value[3]) return FX_IO;
        s->position = a->value[0];
        if (r.whence == FX_SEEK_END && r.offset <= 0 && s->position > s->extent)
            s->extent = s->position;
        return FX_OK;
    }
    if (op == FX_FILE_READ || op == FX_FILE_WRITE) return transfer(f, o, q, a);
    return FX_CAPABILITY;
}

FxResult m3_files_call(M3Files *f, uint64_t owner, const FxServiceRequest *q, FxServiceReply *a)
{
    M3FileOwner *o = lookup(f, owner);
    if (!owner || !o) return FX_STALE;
    if (!q || !a) return FX_ARGUMENT;
    a->bytes = 0;
    a->value[0] = a->value[3] = 0;
    if (f->ops.live(&o->media)) {
        FxResult result = f->ops.busy && f->ops.busy() ? FX_BUSY : dispatch(f, o, q, a);
        if (f->ops.live(&o->media)) return result;
    }
    /* No stale result may escape, even when the card changed during open. */
    a->bytes = 0;
    a->value[0] = a->value[3] = 0;
    (void)m3_files_detach(f, owner);
    return FX_INTERRUPTED;
}
