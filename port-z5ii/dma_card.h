// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#ifndef Z5_DMA_CARD_H
#define Z5_DMA_CARD_H
#include <stdint.h>
#include <stdatomic.h>

#ifdef Z5_V050
enum { Z5_CHUNK = 4096 };
extern _Alignas(64) uint8_t v050_bounce[Z5_CHUNK];
#include "z5_atomic.h"
extern _Atomic unsigned v050_dma_busy;
#elif defined(Z5_M2_FULL)
enum { Z5_CHUNK = 8192 };
#else
enum { Z5_CHUNK = 2048 };
#endif

#ifndef Z5_DMA_TEST
static inline int z5_mounted(void) {
#ifdef Z5_M2_FULL
    uint32_t owner = atomic_load((const _Atomic uint32_t *)0x401ff6a0);
    if (owner > 1) return 0;
    uint32_t drive = atomic_load((const _Atomic uint32_t *)0x401ff6d0) - 1u;
#else
    uint32_t drive = ((uint32_t (*)(const char *))0x408d14c8)("A:");
#endif
    return drive <= 1 && !((uint32_t (*)(uint32_t))0x408d1468)(drive);
}
static inline int z5_media_ready(void) {
#ifdef Z5_M2_FULL
    unsigned owner = atomic_load((const _Atomic uint32_t *)0x401ff6a0);
    if (owner > 1) return 0;
    uint32_t changed = atomic_load((const _Atomic uint32_t *)0x401ff6ac) ^
                       atomic_load((const _Atomic uint32_t *)0x401ff6c8);
    if ((changed >> (16 * owner)) & 0xffffu) return 0;
#endif
    return !(atomic_load((const _Atomic uint32_t *)0x401ff004) & 4u) && z5_mounted();
}
#ifdef Z5_M3_SD
static inline void z5_sync_range(uint8_t *p, int before, unsigned bytes) {
#else
static inline void z5_sync(uint8_t *p, int before) {
    enum { bytes = Z5_CHUNK };
#endif
    uint64_t ctr;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
    unsigned stride = 4u << ((ctr >> 16) & 15u);
    if (stride > 64u) stride = 64u;
    for (unsigned i = 0; i < bytes; i += stride) {
#ifdef Z5_V060
        (void)before;
        __asm__ volatile("dc civac, %0" :: "r"(p+i) : "memory");
#else
        if (before) __asm__ volatile("dc civac, %0" :: "r"(p+i) : "memory");
        else __asm__ volatile("dc ivac, %0" :: "r"(p+i) : "memory");
#endif
    }
    __asm__ volatile("dsb sy" ::: "memory");
}
#ifdef Z5_M3_SD
static inline void z5_sync(uint8_t *p, int before) {
    z5_sync_range(p, before, Z5_CHUNK);
}
#endif
#define Z5_NATIVE_READ ((uint32_t (*)(int32_t, void *, uint32_t, uint32_t *))0x402e6bd4)
#endif

/* Each transfer owns both boundary cache lines. In v050 the native
 * card mutex serializes regular calls. An independent, nonblocking claim
 * also covers early calls and rejects re-entry instead of aliasing DMA. */
#ifdef Z5_V050
static inline uint32_t v050_transfer(int32_t fd,void *dst,uint32_t n,uint32_t *actual) {
    uint8_t *bounce=v050_bounce;
#else
static inline uint32_t z5_dma_read(int32_t fd, void *dst, uint32_t n, uint32_t *actual) {
    _Alignas(64) uint8_t bounce[Z5_CHUNK];
#endif
    if (!actual) return 1;
    *actual = 0;
    if (fd < 0 || !dst || (uintptr_t)dst > UINTPTR_MAX - n) return 1;
    uint8_t *out = dst;
    for (uint32_t done = 0; done < n;) {
        if (!z5_media_ready()) return 1;
        uint32_t want = n-done < Z5_CHUNK ? n-done : Z5_CHUNK, got = 0;
        z5_sync(bounce, 1);
        uint32_t rc = Z5_NATIVE_READ(fd, bounce, want, &got);
        z5_sync(bounce, 0);
        if (rc) return rc;
        if (got > want || !z5_media_ready()) return 1;
        for (uint32_t j = 0; j < got; ++j) out[done+j] = bounce[j];
        done += got;
        *actual = done;
        if (got != want) break;
    }
    return 0;
}
#ifdef Z5_V050
static inline uint32_t z5_dma_read(int32_t fd,void *dst,uint32_t n,uint32_t *actual) {
    if (!actual) return 1;
    *actual=0;
    if (z5_take(&v050_dma_busy,1)) return 1;
    uint32_t rc=v050_transfer(fd,dst,n,actual);
    atomic_store_explicit(&v050_dma_busy,0,memory_order_release);
    return rc;
}
#endif
#endif
