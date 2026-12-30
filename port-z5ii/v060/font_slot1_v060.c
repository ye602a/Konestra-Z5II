/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#include "font_slot1_v060.h"

/*
 * Pinned SHA-256 of FONT_V060.HIF (120-glyph Tier B full v0.6.0 menu + 56 [?] help, 42,570 B):
 *   2fb26f8087eb08153a349d596db78249a7a233c4f684284db9eaef8d4bc1c5e2
 */
static const uint32_t k_pinned_sha256[8] = {
    0x2fb26f80u, 0x87eb0815u, 0x3a349d59u, 0x6db78249u,
    0xa7a233c4u, 0xf684284du, 0xb9eaef8du, 0x4bc1c5e2u
};

const uint32_t k_sha_k[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
    0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
    0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
    0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
    0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

#include "../z5_atomic.h"
static _Atomic(FontV060Pool *) g_active_pool;
static FontBindMainFn g_bypass_main = NULL;

static uint32_t ror32(uint32_t x, unsigned n) {
    return (x >> n) | (x << (32u - n));
}

static void sha256_block(uint32_t s[8], const uint8_t *in) {
    uint32_t a = s[0], b = s[1], c = s[2], d = s[3];
    uint32_t e = s[4], f = s[5], g = s[6], h = s[7];
    uint32_t w[16];
    for (unsigned i = 0; i < 64u; i++) {
        unsigned j = i & 15u;
        if (i < 16u) {
            w[j] = ((uint32_t)in[0] << 24) | ((uint32_t)in[1] << 16)
                 | ((uint32_t)in[2] << 8)  | (uint32_t)in[3];
            in += 4;
        } else {
            uint32_t x = w[(j + 1u) & 15u];
            uint32_t y = w[(j + 14u) & 15u];
            w[j] += (ror32(x, 7u) ^ ror32(x, 18u) ^ (x >> 3))
                  + w[(j + 9u) & 15u]
                  + (ror32(y, 17u) ^ ror32(y, 19u) ^ (y >> 10));
        }
        uint32_t t1 = h + (ror32(e, 6u) ^ ror32(e, 11u) ^ ror32(e, 25u))
                    + ((e & f) ^ (~e & g)) + k_sha_k[i] + w[j];
        uint32_t t2 = (ror32(a, 2u) ^ ror32(a, 13u) ^ ror32(a, 22u))
                    + ((a & b) ^ (a & c) ^ (b & c));
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    s[0] += a; s[1] += b; s[2] += c; s[3] += d;
    s[4] += e; s[5] += f; s[6] += g; s[7] += h;
}

int font_v060_verify_sha256(const uint8_t *buf, size_t n) {
    if (!buf || n != FONT_V060_PACK_BYTES) {
        return 0;
    }
    uint32_t s[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
    };
    const uint8_t *p = buf;
    size_t left = n;
    while (left >= 64u) {
        sha256_block(s, p);
        p += 64;
        left -= 64u;
    }
    uint8_t pad[128];
    for (unsigned i = 0; i < 128u; i++) {
        pad[i] = 0u;
    }
    for (size_t i = 0; i < left; i++) {
        pad[i] = p[i];
    }
    pad[left] = 0x80u;
    size_t total_pad = (left <= 55u) ? 64u : 128u;
    uint64_t bit_len = (uint64_t)n * 8u;
    for (unsigned i = 0; i < 8u; i++) {
        pad[total_pad - 1u - i] = (uint8_t)(bit_len >> (8u * i));
    }
    sha256_block(s, pad);
    if (total_pad == 128u) {
        sha256_block(s, pad + 64);
    }
    uint32_t diff = 0u;
    for (unsigned i = 0; i < 8u; i++) {
        diff |= (s[i] ^ k_pinned_sha256[i]);
    }
    return diff == 0u;
}

static uint64_t read_u64_at(const void *obj, size_t off) {
    const uint8_t *b = (const uint8_t *)obj + off;
    uint64_t v = 0u;
    for (unsigned i = 0; i < 8u; i++) {
        v |= ((uint64_t)b[i] << (8u * i));
    }
    return v;
}

static void *engine_slot(void *engine, unsigned idx) {
    return (void *)(uintptr_t)read_u64_at(engine, 0xE8u + 8u * idx);
}

static int face_eligible(const FontV060Pool *pool, void *face) {
    static const struct {
        uint32_t va;
        uint32_t bytes;
        uint32_t id;
    } k_stock_faces[] = {
        { 0x42A9240Au, 319432u,  2u },
        { 0x42C6B32Du, 170765u, 16u },
        { 0x42C97454u,  10591u, 18u },
        { 0x42C99DB3u,  10515u, 19u },
        { 0x42C9C6C6u,  11969u, 20u },
        { 0x42C9F587u,  11513u, 21u }
    };
    if (!face) {
        return 0;
    }
    uint64_t va = read_u64_at(face, 0x18u);
    uint32_t len = (uint32_t)read_u64_at(face, 0x20u);
    for (unsigned i = 0; i < sizeof(k_stock_faces) / sizeof(k_stock_faces[0]); i++) {
        if (va == k_stock_faces[i].va && len == k_stock_faces[i].bytes) {
            return ((pool->hdr.s.mask & (1u << k_stock_faces[i].id)) != 0u) ? 1 : 0;
        }
    }
    return 0;
}

int font_v060_prepare_deferred(FontV060Pool *pool, const FontV060Api *api,
                               const uint8_t *data, size_t n, uint32_t mask) {
    if (g_active_pool || !api || !api->bind_main) {
        return 0;
    }
    g_bypass_main = api->bind_main;
    if (!pool || (((uintptr_t)pool & 63u) != 0u) || !mask
        || (mask & ~FONT_V060_APPROVED_MASK) != 0u
        || !api->bind_slot || !api->open_face || !api->forget_cache
        || !data || n != FONT_V060_PACK_BYTES) {
        return 0;
    }
    for (size_t i = 0; i < n; i++) {
        pool->blob[i] = data[i];
    }
    for (size_t i = n; i < FONT_V060_SLOT_CAPACITY; i++) {
        pool->blob[i] = 0u;
    }
    if (!font_v060_verify_sha256(pool->blob, n)) {
        return 0;
    }
    __builtin_memset(&pool->hdr,0,sizeof pool->hdr);
    pool->hdr.s.api=*api;
    pool->hdr.s.mask=mask;
    pool->hdr.s.pack_bytes=(uint32_t)n;
    atomic_store_explicit(&g_active_pool,pool,memory_order_release);
    return 1;
}

/* Only the serialized native font consumer can touch lease pointers.
 * A successful open may be referenced by its native face even after
 * unbind. Until a destruction acknowledgement exists that HIF stays pinned. */
static void update(FontV060Pool *pool, void *engine, void *requested) {
    FontV060State *s=&pool->hdr.s;
    FontLease *l=NULL;
    for (unsigned i=0;i<4;i++) {
        if (s->leases[i].engine==engine) { l=&s->leases[i]; break; }
        if (!l && !s->leases[i].engine) l=&s->leases[i];
    }
    if (!l) return;
    bool want=!s->retired && engine_slot(engine,0)==requested && face_eligible(pool,requested);
    void *slot=engine_slot(engine,1);
    void *cache=(uint8_t *)engine+0x4798;
    if (l->main && (!want || l->main!=requested || slot!=l->extra)) {
        if (slot==l->extra && (s->api.bind_slot(engine,NULL,1) || engine_slot(engine,1)==l->extra)) return;
        s->api.forget_cache(cache,l->extra);
        s->api.forget_cache(cache,l->main);
        l->main=NULL;
        z5_drop(&s->bound,1);
    }
    if (!want || l->main || engine_slot(engine,1) || s->retired) return;
    if (!l->extra) {
        void *ext=s->api.open_face(engine,0,pool->blob,s->pack_bytes);
        if (!ext || read_u64_at(ext,8)!=(uintptr_t)engine) return;
        l->engine=engine;
        l->extra=ext;
    }
    if (s->retired || engine_slot(engine,1)) return;
    s->api.forget_cache(cache,requested);
    if (!s->api.bind_slot(engine,l->extra,1) && engine_slot(engine,1)==l->extra) {
        l->main=requested;
        z5_add(&s->bound,1);
        z5_add(&s->mount_count,1);
    }
}
int font_v060_slot1_router(void *engine,void *requested) {
    int rc=g_bypass_main(engine,requested);
    FontV060Pool *pool=atomic_load_explicit(&g_active_pool,memory_order_acquire);
    unsigned idle=0;
    if (!rc && engine && pool && z5_compare32(&pool->hdr.s.busy,&idle,1)) {
        update(pool,engine,requested);
        atomic_store_explicit(&pool->hdr.s.busy,0,memory_order_release);
    }
    return rc;
}
int font_v060_withdraw(int drained) {
    FontV060Pool *pool=g_active_pool;
    if (!pool) return 1;
    atomic_store_explicit(&pool->hdr.s.retired,1,memory_order_release);
    return drained && !pool->hdr.s.busy && !pool->hdr.s.bound;
}
bool font_v060_release_unused(void) {
    /* Only for failed publication, before any consumer acquired a lease. */
    FontV060Pool *p=g_active_pool;
    if (!p || p->hdr.s.busy || p->hdr.s.mount_count) return false;
    g_active_pool=NULL;
    return true;
}
int font_v060_is_online(void) {
    FontV060Pool *p=g_active_pool;
    return p && !p->hdr.s.retired;
}
uint32_t font_v060_mount_count(void) {
    FontV060Pool *p=g_active_pool;
    return p?p->hdr.s.mount_count:0;
}
