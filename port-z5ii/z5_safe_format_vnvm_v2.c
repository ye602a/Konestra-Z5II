// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "z5_safe_format_vnvm_v2.h"

const z5_spec z5_specs[Z5_COUNT] = {
    {0x07, 0x0800c, 0xa03f22b48}, {0x0d, 0x0d1ec, 0xa03f1595c},
    {0x0e, 0x13b6c, 0xa03eee284}, {0x0f, 0x13b6c, 0xa03f01df0},
    {0x10, 0x18638, 0xa03e9c3e0}, {0x11, 0x23534, 0xa03f2ab54},
    {0x4c, 0x0fa70, 0xa03f4e088}, {0x4f, 0x00010, 0xa03f5daf8},
    {0x55, 0x12784, 0xa03f5db08}, {0x57, 0x317f0, 0xa03ebca94}
};
const uint8_t z5_target[32] = {
    0xd6, 0x28, 0x0b, 0x26, 0x78, 0xec, 0x68, 0x88,
    0x31, 0x89, 0x52, 0x0e, 0xbf, 0xb2, 0x4e, 0x03,
    0xf1, 0x37, 0x1a, 0x5b, 0x44, 0x30, 0x3c, 0x01,
    0x5d, 0x9a, 0xe5, 0xa5, 0xd5, 0x56, 0xc4, 0x4c,
};
_Static_assert(Z5_SCRATCH == 202808, "single record budget");

typedef uint64_t alias64 __attribute__((may_alias));
void z5_copy(void *dst, const void *src, uint32_t n)
{
    uint8_t *d = dst;
    const uint8_t *s = src;
    while (n && ((uintptr_t)d & 7)) {
        *d++ = *s++;
        --n;
    }
    while (n >= 8) {
        uint64_t word;
        __builtin_memcpy(&word, s, 8);
        *(alias64 *)d = word;
        d += 8;
        s += 8;
        n -= 8;
    }
    while (n--)
        *d++ = *s++;
}

void z5_path(char path[32], unsigned i, unsigned slot)
{
    static const char base[] = "A:\\FENESTRA\\NVM\\D6280B\\B_00.0";
    static const char hex[] = "0123456789ABCDEF";
    unsigned id = z5_specs[i].id;
    z5_copy(path, base, sizeof base);
    path[sizeof base - 5] = hex[id >> 4];
    path[sizeof base - 4] = hex[id & 15];
    path[sizeof base - 2] = (char)('0' + slot);
}

static uint32_t get(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static void put(uint8_t *p, uint32_t v)
{
    for (unsigned j = 0; j < 4; ++j)
        p[j] = (uint8_t)(v >> (8 * j));
}

/* Reflected IEEE, polynomial 0xedb88320. FNVM excludes CRC and reserved. */
static const uint32_t ieee[256] = {
    0x00000000u, 0x77073096u, 0xee0e612cu, 0x990951bau,
    0x076dc419u, 0x706af48fu, 0xe963a535u, 0x9e6495a3u,
    0x0edb8832u, 0x79dcb8a4u, 0xe0d5e91eu, 0x97d2d988u,
    0x09b64c2bu, 0x7eb17cbdu, 0xe7b82d07u, 0x90bf1d91u,
    0x1db71064u, 0x6ab020f2u, 0xf3b97148u, 0x84be41deu,
    0x1adad47du, 0x6ddde4ebu, 0xf4d4b551u, 0x83d385c7u,
    0x136c9856u, 0x646ba8c0u, 0xfd62f97au, 0x8a65c9ecu,
    0x14015c4fu, 0x63066cd9u, 0xfa0f3d63u, 0x8d080df5u,
    0x3b6e20c8u, 0x4c69105eu, 0xd56041e4u, 0xa2677172u,
    0x3c03e4d1u, 0x4b04d447u, 0xd20d85fdu, 0xa50ab56bu,
    0x35b5a8fau, 0x42b2986cu, 0xdbbbc9d6u, 0xacbcf940u,
    0x32d86ce3u, 0x45df5c75u, 0xdcd60dcfu, 0xabd13d59u,
    0x26d930acu, 0x51de003au, 0xc8d75180u, 0xbfd06116u,
    0x21b4f4b5u, 0x56b3c423u, 0xcfba9599u, 0xb8bda50fu,
    0x2802b89eu, 0x5f058808u, 0xc60cd9b2u, 0xb10be924u,
    0x2f6f7c87u, 0x58684c11u, 0xc1611dabu, 0xb6662d3du,
    0x76dc4190u, 0x01db7106u, 0x98d220bcu, 0xefd5102au,
    0x71b18589u, 0x06b6b51fu, 0x9fbfe4a5u, 0xe8b8d433u,
    0x7807c9a2u, 0x0f00f934u, 0x9609a88eu, 0xe10e9818u,
    0x7f6a0dbbu, 0x086d3d2du, 0x91646c97u, 0xe6635c01u,
    0x6b6b51f4u, 0x1c6c6162u, 0x856530d8u, 0xf262004eu,
    0x6c0695edu, 0x1b01a57bu, 0x8208f4c1u, 0xf50fc457u,
    0x65b0d9c6u, 0x12b7e950u, 0x8bbeb8eau, 0xfcb9887cu,
    0x62dd1ddfu, 0x15da2d49u, 0x8cd37cf3u, 0xfbd44c65u,
    0x4db26158u, 0x3ab551ceu, 0xa3bc0074u, 0xd4bb30e2u,
    0x4adfa541u, 0x3dd895d7u, 0xa4d1c46du, 0xd3d6f4fbu,
    0x4369e96au, 0x346ed9fcu, 0xad678846u, 0xda60b8d0u,
    0x44042d73u, 0x33031de5u, 0xaa0a4c5fu, 0xdd0d7cc9u,
    0x5005713cu, 0x270241aau, 0xbe0b1010u, 0xc90c2086u,
    0x5768b525u, 0x206f85b3u, 0xb966d409u, 0xce61e49fu,
    0x5edef90eu, 0x29d9c998u, 0xb0d09822u, 0xc7d7a8b4u,
    0x59b33d17u, 0x2eb40d81u, 0xb7bd5c3bu, 0xc0ba6cadu,
    0xedb88320u, 0x9abfb3b6u, 0x03b6e20cu, 0x74b1d29au,
    0xead54739u, 0x9dd277afu, 0x04db2615u, 0x73dc1683u,
    0xe3630b12u, 0x94643b84u, 0x0d6d6a3eu, 0x7a6a5aa8u,
    0xe40ecf0bu, 0x9309ff9du, 0x0a00ae27u, 0x7d079eb1u,
    0xf00f9344u, 0x8708a3d2u, 0x1e01f268u, 0x6906c2feu,
    0xf762575du, 0x806567cbu, 0x196c3671u, 0x6e6b06e7u,
    0xfed41b76u, 0x89d32be0u, 0x10da7a5au, 0x67dd4accu,
    0xf9b9df6fu, 0x8ebeeff9u, 0x17b7be43u, 0x60b08ed5u,
    0xd6d6a3e8u, 0xa1d1937eu, 0x38d8c2c4u, 0x4fdff252u,
    0xd1bb67f1u, 0xa6bc5767u, 0x3fb506ddu, 0x48b2364bu,
    0xd80d2bdau, 0xaf0a1b4cu, 0x36034af6u, 0x41047a60u,
    0xdf60efc3u, 0xa867df55u, 0x316e8eefu, 0x4669be79u,
    0xcb61b38cu, 0xbc66831au, 0x256fd2a0u, 0x5268e236u,
    0xcc0c7795u, 0xbb0b4703u, 0x220216b9u, 0x5505262fu,
    0xc5ba3bbeu, 0xb2bd0b28u, 0x2bb45a92u, 0x5cb36a04u,
    0xc2d7ffa7u, 0xb5d0cf31u, 0x2cd99e8bu, 0x5bdeae1du,
    0x9b64c2b0u, 0xec63f226u, 0x756aa39cu, 0x026d930au,
    0x9c0906a9u, 0xeb0e363fu, 0x72076785u, 0x05005713u,
    0x95bf4a82u, 0xe2b87a14u, 0x7bb12baeu, 0x0cb61b38u,
    0x92d28e9bu, 0xe5d5be0du, 0x7cdcefb7u, 0x0bdbdf21u,
    0x86d3d2d4u, 0xf1d4e242u, 0x68ddb3f8u, 0x1fda836eu,
    0x81be16cdu, 0xf6b9265bu, 0x6fb077e1u, 0x18b74777u,
    0x88085ae6u, 0xff0f6a70u, 0x66063bcau, 0x11010b5cu,
    0x8f659effu, 0xf862ae69u, 0x616bffd3u, 0x166ccf45u,
    0xa00ae278u, 0xd70dd2eeu, 0x4e048354u, 0x3903b3c2u,
    0xa7672661u, 0xd06016f7u, 0x4969474du, 0x3e6e77dbu,
    0xaed16a4au, 0xd9d65adcu, 0x40df0b66u, 0x37d83bf0u,
    0xa9bcae53u, 0xdebb9ec5u, 0x47b2cf7fu, 0x30b5ffe9u,
    0xbdbdf21cu, 0xcabac28au, 0x53b39330u, 0x24b4a3a6u,
    0xbad03605u, 0xcdd70693u, 0x54de5729u, 0x23d967bfu,
    0xb3667a2eu, 0xc4614ab8u, 0x5d681b02u, 0x2a6f2b94u,
    0xb40bbe37u, 0xc30c8ea1u, 0x5a05df1bu, 0x2d02ef8du,
};
static uint32_t crc(const uint8_t *p, uint32_t payload)
{
    uint32_t c = UINT32_MAX;
    for (unsigned i = 0; i < 64; ++i)
        c = (c >> 8) ^ ieee[(c ^ p[i]) & 255];
    for (unsigned i = 0; i < payload; ++i)
        c = (c >> 8) ^ ieee[(c ^ p[Z5_HEADER + i]) & 255];
    return ~c;
}

bool z5_decode(const uint8_t *p, uint32_t n, unsigned i, z5_job *j)
{
    if (n < Z5_HEADER || get(p) != 0x4d564e46 || get(p+4) != 1 ||
        get(p+8) != Z5_HEADER || get(p+12) > 1 || get(p+68) ||
        get(p+56) != z5_specs[i].id)
        return false;
    for (unsigned k = 0; k < 32; ++k)
        if (p[16+k] != z5_target[k])
            return false;
    j->gen = get(p+48) | (uint64_t)get(p+52) << 32;
    j->bytes = get(p+12) ? 0 : z5_specs[i].bytes;
    return j->gen && get(p+60) == j->bytes && n == Z5_HEADER + j->bytes &&
           get(p+64) == crc(p, j->bytes);
}

void z5_encode(uint8_t *p, unsigned i, const z5_job *j)
{
    put(p, 0x4d564e46);
    put(p+4, 1);
    put(p+8, Z5_HEADER);
    put(p+12, !j->bytes);
    z5_copy(p+16, z5_target, 32);
    put(p+48, (uint32_t)j->gen);
    put(p+52, (uint32_t)(j->gen >> 32));
    put(p+56, z5_specs[i].id);
    put(p+60, j->bytes);
    put(p+68, 0);
    put(p+64, crc(p, j->bytes));
}

static uint32_t unit(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8;
}

bool z5_card_entry(const uint8_t raw[0x220], bool prefer_alias, z5_entry *out)
{
    if (!raw || !out || (raw[0x20e] & 8))
        return false;
    unsigned len = 0;
    while (len < 12 && raw[len] >= 32 && raw[len] < 127 &&
           raw[len] != '/' && raw[len] != '\\')
        ++len;
    bool alias = len && !raw[len];
    unsigned wide = 0;
    while (wide < 510 && unit(raw+14+wide))
        wide += 2;
    if (alias && (prefer_alias || !wide)) {
        out->name = raw;
        out->bytes = len;
        out->utf16le = false;
    } else if (wide) {
        out->name = raw+14;
        out->bytes = wide;
        out->utf16le = true;
    } else {
        return false;
    }
    out->attr = raw[0x20e];
    return true;
}

/* Consume exactly one Unicode scalar. Reject overlong UTF-8 and surrogates. */
static unsigned scalar(const uint8_t *p, unsigned n, bool wide, uint32_t *out)
{
    unsigned used;
    uint32_t c;
    if (wide) {
        if (n < 2)
            return 0;
        c = unit(p);
        used = 2;
        if (c >= 0xd800 && c <= 0xdbff) {
            if (n < 4 || unit(p+2) - 0xdc00u >= 1024)
                return 0;
            c = 0x10000 + (c - 0xd800) * 1024 + unit(p+2) - 0xdc00;
            used = 4;
        }
    } else {
        c = *p;
        if (c < 128) {
            used = 1;
        } else {
            if (c < 0xc2 || c > 0xf4)
                return 0;
            used = c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
            if (used > n)
                return 0;
            c &= 127u >> used;
            for (unsigned k = 1; k < used; ++k) {
                if ((p[k] & 0xc0) != 0x80)
                    return 0;
                c = c * 64 + (p[k] & 63);
            }
            if ((used == 3 && c < 2048) || (used == 4 && c < 65536))
                return 0;
        }
    }
    if (c < 32 || c == '/' || c == '\\' || c > 0x10ffff ||
        (c >= 0xd800 && c <= 0xdfff))
        return 0;
    *out = c;
    return used;
}

static unsigned join(char *path, unsigned end, const z5_entry *e)
{
    if (!e->name || !e->bytes || e->bytes > 2 * Z5_PATH || end >= Z5_PATH - 1)
        return 0;
    path[end++] = '\\';
    unsigned start = end;
    for (unsigned pos = 0; pos < e->bytes;) {
        uint32_t c;
        unsigned step = scalar(e->name + pos, e->bytes - pos, e->utf16le, &c);
        if (!step)
            return 0;
        pos += step;
        unsigned n = c < 128 ? 1 : c < 2048 ? 2 : c < 65536 ? 3 : 4;
        if (end + n >= Z5_PATH)
            return 0;
        for (unsigned k = n - 1; k; --k) {
            path[end+k] = (char)(128 | (c & 63));
            c >>= 6;
        }
        path[end] = (char)(c | (n == 1 ? 0 : n == 2 ? 0xc0 : n == 3 ? 0xe0 : 0xf0));
        end += n;
    }
    path[end] = 0;
    if (path[start] == '.' && (end == start+1 ||
        (end == start+2 && path[start+1] == '.')))
        return 0;
    return end;
}

static bool walk(z5_guard *g, char *path, unsigned end, unsigned depth,
                 bool execute, unsigned *budget)
{
    const z5_port *p = g->p;
    uint32_t cursor = 0;
    for (;;) {
        path[end] = 0;
        if (!*budget || !z5_ready(g))
            return false;
        --*budget;
        z5_entry e;
        uint32_t prev = cursor;
        int rc = p->list(p->ctx, path, &cursor, &e);
        if (rc)
            return rc == 1 && z5_ready(g);
        unsigned len = join(path, end, &e);
        if (!len || cursor <= prev || (e.attr & 8) || !p->representable(p->ctx, path))
            return false;
        bool dir = (e.attr & 16) != 0;
        if (dir && (depth >= 16 || !walk(g, path, len, depth+1, execute, budget)))
            return false;
        if (!execute)
            continue;
        uint32_t attr = e.attr & ~16u;
        if ((attr & 1) && (!z5_ready(g) || p->setattr(p->ctx, path, attr & ~1u)))
            return false;
        if (!z5_ready(g))
            return false;
        if ((dir ? p->rmdir : p->unlink)(p->ctx, path)) {
            if ((attr & 1) && z5_ready(g))
                (void)p->setattr(p->ctx, path, attr);
            return false;
        }
#ifdef Z5_M2_FULL
        /* Native VFS reopens the directory, deleted entries have disappeared. */
        cursor=0;
#endif
    }
}

/* Never derive the media roots from untrusted directory entries. */
static int verify(z5_guard *g, uint64_t tokens[6], bool after, unsigned *mask)
{
    static const char keep[][16] = {
        "A:\\FENESTRA", "A:\\FWEXT", "A:\\FURRYKON", "A:\\SAPPLED.BIN",
        "A:\\SAFE.FLG", "A:\\SAFE.FLAG"
    };
    unsigned seen = 0;
    for (unsigned i = 0; i < 6; ++i) {
        uint64_t token = 0;
        if (!z5_ready(g))
            return -1;
        char name[16];
        z5_copy(name,keep[i],sizeof name);
        if (g->p->drive) name[0]=g->p->drive;
        int rc = g->p->stat(g->p->ctx, name, &token);
        if ((unsigned)rc > 1 || (after && !rc && tokens[i] != token))
            return -1;
        if (!rc) {
            if (i >= 4) {
                z5_event(g, 0, true);
                return -1;
            }
            seen |= 1u << i;
        }
        tokens[i] = token;
    }
    if (!z5_ready(g) || (after && seen != *mask))
        return -1;
    *mask = seen;
    return seen != 0;
}

int z5_safe_format(z5_guard *g)
{
    const z5_port *p = g->p;
    uint64_t tokens[6];
    unsigned mask = 0;
    atomic_store(&g->format_step, 3);
    int pre = verify(g, tokens, false, &mask);
    if (pre <= 0)
        return Z5_FMT_ERROR; /* Missing protected entries never authorize a stock wipe. */
    static const char roots[][8] = { "A:\\DCIM", "A:\\MISC" };
    char path[Z5_PATH];
    unsigned exists = 0;
    for (unsigned pass = 0; pass < 2; ++pass) {
        unsigned budget = 1000000;
        for (unsigned i = 0; i < 2; ++i) {
            atomic_store(&g->format_step, 4 + 2*pass + i);
            z5_copy(path, roots[i], 8);
            if (p->drive) path[0]=p->drive;
            uint64_t token;
            if (!z5_ready(g))
                return Z5_FMT_ERROR;
            int rc = p->stat(p->ctx, path, &token);
            if ((unsigned)rc > 1 || (pass && (!rc != !!(exists & (1u << i)))))
                return Z5_FMT_ERROR;
            if (!rc) {
                exists |= 1u << i;
                if (!walk(g, path, 7, 0, pass != 0, &budget))
                    return Z5_FMT_ERROR;
            }
        }
    }
    atomic_store(&g->format_step, 8);
    if (verify(g, tokens, true, &mask) != 1) return Z5_FMT_ERROR;
    atomic_store(&g->format_step, 9);
    return 0;
}
