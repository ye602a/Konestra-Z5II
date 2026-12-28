// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "z5_icon_host.h"
#include <assert.h>
#include <stdio.h>
#include <pthread.h>
#include <string.h>

void test_slots(void);
void test_lang(void);

typedef struct { uint32_t id, pad[4], bytes, rest[2]; } Node;
typedef struct { Node node[301]; int32_t count; } List;
static List a, b;
static Z5IconHost h;
static uintptr_t base = 128;
static uint32_t capacity, live = 3;
static int32_t map_data[] = {2, -1, 1};
static const int32_t *map = map_data;
static unsigned fault, reads;
static uint8_t png[33] = {137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,
                          0,0,0,1,0,0,0,1,8}; /* synthetic IHDR fixtures */
static uint8_t stock[33], big[33];
static Z5IconDesc desc[3];
static Z5IconOverride entries[] = {{1, png, 33}, {2, big, 33}};

static uint32_t empty(void *p) { return (((List *)p)->count == 0) ^ (fault == 1); }
static int32_t count(void *p) { return ((List *)p)->count + (fault == 4 && ++reads == 2); }
static void *begin(void *p) { return ((List *)p)->count ? ((List *)p)->node : NULL; }
static void *next(void *p, void **iter)
{
    List *l = p;
    Node *cur = *iter;
    assert(cur && cur >= l->node && cur < l->node + l->count);
    if (fault == 2 && cur == l->node + 1)
        return NULL;
    *iter = cur + 1 == l->node + l->count && fault != 3 ? NULL : cur + 1;
    if (fault == 5) {
        assert(z5_icon_before_query(&h, Z5_POOL_A, 0, 0) == Z5_RETRY);
        assert(!z5_icon_after_clear(&h));
        int32_t id = 1;
        uint32_t len;
        const void *data;
        Z5IconDesc d;
        assert(z5_icon_by_ptr(&h, &id, &d));
        assert(z5_icon_direct(&h, 1, &len, &data));
    }
    return cur;
}

static const Z5IconNative native = {{&b,&a},empty,begin,count,next,&base,&capacity,&live,&map,3,desc};

static void add(List *l, uint32_t id, uint32_t bytes)
{
    Node *n = &l->node[l->count++];
    n->id = id;
    n->bytes = bytes;
}

static void validate(void)
{
    Z5IconNative real = Z5_ICON_C120;
    assert((uintptr_t)real.list[0] == 0xa02fba678 && (uintptr_t)real.list[1] == 0xa02fba6c8);
    assert((uintptr_t)real.next == 0x40c7a8d4 && (uintptr_t)real.count == 0x40c7a768);
    assert((uintptr_t)real.empty == 0x40c7a680 && (uintptr_t)real.begin == 0x40c7ab18);
    memcpy(stock, png, 33);
    memcpy(big, png, 33);
    big[19] = 129; /* 256 aligned */
    desc[1] = (Z5IconDesc){0x100,0,33,0,stock};
    desc[2] = (Z5IconDesc){0x100,0,33,0,big};
    assert(!z5_icon_bind(&h,&native,entries,0));
    entries[0].png_len = 32;
    assert(!z5_icon_bind(&h,&native,entries,1));
    entries[0].png_len = 33;
    unsigned offsets[] = {0,4,8,12,24,25,19,23,16};
    for (size_t i = 0; i < sizeof offsets / sizeof offsets[0]; ++i) {
        png[offsets[i]] ^= i == 8 ? 128 : 1;
        assert(!z5_icon_bind(&h,&native,entries,1));
        memcpy(png, stock, 33);
    }
    desc[1].flags = 0;
    assert(!z5_icon_bind(&h,&native,entries,1));
    desc[1].flags = 0x100;
    desc[1].data = NULL;
    assert(!z5_icon_bind(&h,&native,entries,1));
    desc[1].data = stock;
    for (unsigned i = 0; i < 3; ++i) {
        stock[19] = i == 0 ? 129 : i == 1 ? 2 : 1;
        stock[23] = i == 2 ? 2 : 1;
        assert(!z5_icon_bind(&h,&native,entries,1));
    }
    memcpy(stock, png, 33);
    assert(z5_icon_bind(&h,&native,entries,2));
    assert(h.cost[0] == 128 && h.cost[1] == 256);
}

static void lookups(void)
{
    const void *data = NULL;
    uint32_t size = 42;
    int32_t id = 1;
    Z5IconDesc d = {5,6,7,8,NULL};
    assert(!z5_icon_by_ptr(&h,&id,&d) && d.flags == 5 && d.size == 7 && !d.data);
    assert(z5_icon_set_enabled(&h.engine,true));
    assert(!z5_icon_by_ptr(&h,NULL,&d) && !z5_icon_by_ptr(&h,&id,NULL));
    assert(z5_icon_by_ptr(&h,&id,&d) && id == 1 && d.flags == 0x100 && d.size == 33 &&
           d.data == png && d.pad == 6 && d.unknown == 8);
    atomic_store(&h.busy, 1);
    assert(z5_icon_before_query(&h,Z5_POOL_B,0,0) == Z5_RETRY);
    base = 0;
    assert(!z5_icon_after_clear(&h));
    base = 128;
    assert(z5_icon_direct(&h,2,&size,&data) && data == big && size == 33);
    atomic_store(&h.busy, 0);
    assert(!z5_icon_direct(&h,2,NULL,&data) && !z5_icon_direct(&h,2,&size,NULL));
    assert(!z5_icon_direct(&h,0,&size,&data) && !z5_icon_direct(&h,3,&size,&data));
    assert(!z5_icon_direct(&h,-1,&size,&data));
    assert(!z5_icon_mapped(&h,1,&size,&data) && !z5_icon_mapped(&h,3,&size,&data));
    map = NULL;
    assert(!z5_icon_mapped(&h,0,&size,&data));
    map = map_data;
    live = 2;
    assert(!z5_icon_mapped(&h,0,&size,&data));
    live = 3;
    assert(z5_icon_mapped(&h,0xf000,&size,&data) && data == big && size == 33);
    assert(z5_icon_direct(&h,1,&size,&data) && data == png);
}

static void *parallel_queries(void *unused)
{
    (void)unused;
    for (unsigned k = 0; k < 5000; ++k) {
        int32_t id = 1;
        Z5IconDesc d;
        uint32_t size;
        const void *data;
        assert(z5_icon_by_ptr(&h, &id, &d) && d.data == png);
        assert(z5_icon_direct(&h, 1, &size, &data) && data == png);
        assert(z5_icon_mapped(&h, 0, &size, &data) && data == big);
        (void)z5_icon_before_query(&h, Z5_POOL_A, 0, 0);
        (void)z5_icon_after_clear(&h);
    }
    return NULL;
}

static void pools(void)
{
    assert(z5_icon_before_query(&h,Z5_POOL_COUNT,0,0) == Z5_UNAVAILABLE);
    pthread_t threads[4];
    base = 0;
    for (unsigned i = 0; i < 4; ++i)
        assert(!pthread_create(&threads[i], NULL, parallel_queries, NULL));
    for (unsigned i = 0; i < 4; ++i)
        assert(!pthread_join(threads[i], NULL));
    assert(!atomic_load(&h.busy));
    assert(z5_icon_bind(&h, &native, entries, 2) && z5_icon_set_enabled(&h.engine, true));
    base = 128;
    b.count = 301;
    assert(z5_icon_before_query(&h,Z5_POOL_B,0,0) == Z5_UNAVAILABLE);
    b.count = -1;
    assert(z5_icon_before_query(&h,Z5_POOL_B,0,0) == Z5_UNAVAILABLE);
    b.count = 0;
    add(&b,1,123); add(&b,42,1); add(&b,2,128);
    for (fault = 1; fault <= 4; ++fault) {
        reads = 0;
        assert(z5_icon_before_query(&h,Z5_POOL_B,0,0) == (fault == 1 ? Z5_UNAVAILABLE : Z5_RETRY));
        assert(b.node[0].id == 1 && b.node[2].id == 2);
    }
    assert(z5_icon_before_query(&h,Z5_POOL_B,0,0) == Z5_INVALIDATED);
    fault = 0;
    assert(b.node[0].id == UINT32_MAX && b.node[1].id == 42 && b.node[2].id == UINT32_MAX);
    assert(z5_icon_before_query(&h,Z5_POOL_B,0,0) == Z5_CURRENT);
    add(&a,1,1); add(&a,2,129); add(&a,8,128);
    assert(!z5_icon_after_clear(&h));
    base = 0;
    assert(z5_icon_before_query(&h,Z5_POOL_A,0,0) == Z5_WAIT_CLEAR);
    base = 128; capacity = UINT32_MAX;
    assert(z5_icon_before_query(&h,Z5_POOL_A,0,0) == Z5_WAIT_CLEAR);
    capacity = 512 + 384;
    assert(z5_icon_before_query(&h,Z5_POOL_A,0,41) == Z5_WAIT_CLEAR);
    assert(z5_icon_before_query(&h,Z5_POOL_A,0,36) == Z5_WAIT_CLEAR);
    assert(z5_icon_before_query(&h,Z5_POOL_A,1,0) == Z5_WAIT_CLEAR && h.safe_redecodes == 1);
    assert(a.node[0].id == 1 && a.node[1].id == 2 && !h.engine.pool_a_tombstones);
    assert(z5_icon_before_query(&h,Z5_POOL_A,0,0) == Z5_INVALIDATED && h.safe_redecodes == 2);
    assert(a.node[0].id == UINT32_MAX && a.node[1].id == UINT32_MAX && a.node[2].id == 8);
    assert(h.engine.pool_a_tombstones == 2);
    add(&a,1,1);
    assert(z5_icon_set_enabled(&h.engine,false));
    /* ID 2 has not reappeared yet. Its 256 bytes are still reserved. */
    assert(z5_icon_before_query(&h,Z5_POOL_A,0,0) == Z5_WAIT_CLEAR);
    capacity += 128;
    assert(z5_icon_before_query(&h,Z5_POOL_A,0,0) == Z5_INVALIDATED);
    assert(h.engine.pool_a_tombstones == 3);
    base = 0;
    assert(!z5_icon_after_clear(&h));
    capacity = 0;
    assert(!z5_icon_after_clear(&h));
    a.count = 0; fault = 1;
    assert(!z5_icon_after_clear(&h));
    fault = 0;
    assert(z5_icon_after_clear(&h) && !h.engine.pool_a_tombstones && !h.outstanding[1]);
    base = 128;
    capacity = 65536;
    for (unsigned i = 0; i <= 16; ++i) {
        add(&a,1,1);
        assert(z5_icon_set_enabled(&h.engine,!(i%2)));
        assert(z5_icon_before_query(&h,Z5_POOL_A,0,0) ==
               (i == 16 ? Z5_WAIT_CLEAR : Z5_INVALIDATED));
    }
    assert(a.node[16].id == 1 && h.engine.pool_a_tombstones == 16);
    assert(z5_icon_begin_unload(&h.engine) && !z5_icon_can_free_buffers(&h.engine));
    a.count = 0;
    base = capacity = 0;
    assert(z5_icon_after_clear(&h) && !z5_icon_can_free_buffers(&h.engine));
    assert(z5_icon_before_query(&h,Z5_POOL_B,0,0) == Z5_INVALIDATED);
    assert(z5_icon_can_free_buffers(&h.engine));
    assert(!z5_icon_publish(&h.engine,true) && !z5_icon_publish(&h.engine,false));
    assert(atomic_load(&h.engine.desired)==UINT64_MAX-1);
    Z5IconEngine engine={0};
    assert(z5_icon_publish(&engine,true)==1 && atomic_load(&engine.desired)==3);
    assert(z5_icon_publish(&engine,true)==2 && atomic_load(&engine.desired)==5);
    atomic_store(&engine.desired,UINT64_MAX-5);
    assert(z5_icon_publish(&engine,true)==(UINT64_MAX>>1)-1);
    assert(!z5_icon_publish(&engine,true) && atomic_load(&engine.desired)==UINT64_MAX-2);
    assert(z5_icon_begin_unload(&engine) && !z5_icon_publish(&engine,true));
    assert(atomic_load(&engine.desired)==UINT64_MAX-1);
}

/* Read only the four stock descriptors and PNGs. Host runs on LE x86-64. */
static void real_pngs(const char *path)
{
    static Z5IconDesc table[Z5_ICON_COUNT];
    static uint8_t buf[4][512];
    Z5IconOverride icons[4];
    Z5IconNative n = native;
    n.stock = table;
    FILE *f = fopen(path, "rb");
    assert(f);
    uint32_t total = 0;
    for (unsigned i = 0; i < 4; ++i) {
        uint32_t id = Z5II_C120_AIRPLANE_ICON_IDS[i];
        assert(fseek(f, 0x316beb8 + id * 24, SEEK_SET) == 0);
        uint32_t raw[6];
        assert(fread(raw, 1, sizeof raw, f) == sizeof raw);
        assert(raw[1] <= sizeof buf[i] && raw[4] >= 0x40000000 && !raw[5]);
        assert(fseek(f, raw[4] - 0x40000000, SEEK_SET) == 0);
        assert(fread(buf[i], 1, raw[1], f) == raw[1]);
        table[id] = (Z5IconDesc){(uint16_t)raw[0],0,raw[1],0,buf[i]};
        icons[i] = (Z5IconOverride){id,buf[i],raw[1]};
    }
    assert(!fclose(f));
    assert(z5_icon_bind(&h,&n,icons,4));
    live = Z5_ICON_COUNT;
    assert(z5_icon_set_enabled(&h.engine,true));
    for (unsigned i = 0; i < 4; ++i) {
        int32_t id = (int32_t)icons[i].icon_id;
        Z5IconDesc d;
        assert(z5_icon_by_ptr(&h,&id,&d) && d.data == buf[i] && d.size == icons[i].png_len);
        total += h.cost[i];
        add(&a,(uint32_t)id,h.cost[i]);
    }
    assert(total == 6528);
    base = 128;
    capacity = 2 * total;
    assert(z5_icon_before_query(&h,Z5_POOL_A,1,0) == Z5_WAIT_CLEAR);
    assert(z5_icon_before_query(&h,Z5_POOL_A,0,0) == Z5_INVALIDATED);
    assert(h.safe_redecodes == 4);
    puts("PASS: P0 4 stock grayscale PNGs, 6528 aligned bytes");
}

int main(int argc, char **argv)
{
    test_slots();
    test_lang();
    validate();
    lookups();
    pools();
    assert(argc == 2);
    real_pngs(argv[1]);
    puts("PASS: dual-slot, language, icon host with original engine");
}
