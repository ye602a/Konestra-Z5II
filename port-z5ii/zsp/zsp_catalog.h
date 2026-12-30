/* R169 - Konestra Subject Pack v1. No libc, allocation or file-system ABI. */
#ifndef ZSP_CATALOG_H
#define ZSP_CATALOG_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    ZSP_MODEL=1540550, ZSP_STAGE=1540608, ZSP_RANK=48068, ZSP_TOP=201,
    ZSP_ICONS=6824, ZSP_MAX=1600000, ZSP_CFG=48, ZSP_LEGACY=9,
    ZSP_HAS_RANK=1, ZSP_HAS_ICONS=2, ZSP_HAS_AF=4
};
enum zsp_result {
    Z_OK, Z_ABSENT, Z_IO, Z_SIZE, Z_FORMAT, Z_CRC, Z_SHA, Z_TEXT, Z_POLICY,
    Z_RANK, Z_TOP, Z_PNG, Z_GRAPH, Z_FP16, Z_DUP, Z_CONFIG, Z_CONFLICT,
    Z_BUSY, Z_DENIED, Z_STALE, Z_LOW, Z_CANCELED, Z_RESTORED, Z_ISOLATED,
    Z_VOLATILE, Z_NOOP, Z_DEFERRED, Z_BOOT_LOW_MEM
};
struct zsp_span { uint16_t repeat, mutable_words, fixed_words; };
extern const struct zsp_span zsp_geometry[36];
extern const uint8_t zsp_order[1769];
struct zsp_base {
    const uint8_t *model, *rank;    /* pinned, independent ROM / test baselines */
};
struct zsp_reader {
    void *ctx;
    uint64_t size;
    /* Exact sequential transfer or false. Assemble short reads in the Port.
       Check media generation and revocation before each transfer. */
    bool (*read)(void *, uint8_t *, unsigned);
};
struct zsp_fs {
    void *ctx;
    enum zsp_result (*open)(void *, const char *, struct zsp_reader *);
    bool (*finish)(void *); /* close and confirm EOF, generation and size */
};
struct zsp_entry {
    uint32_t id_crc;
    uint8_t key[32];  /* SHA256(header), legacy SHA256(payload) */
    char en[34], zh[34];
    uint8_t flags;
};
struct zsp_info {
    struct zsp_entry item;
    char id[65];
    uint32_t revision;
    uint8_t af[12];
#ifdef Z5_V052
    uint32_t header_crc, parameter_crc, body_crc;
#ifdef Z5_V060
    uint32_t payload_bytes;
    uint8_t straight_barrel;
#endif
#endif
};
struct zsp_catalog {
    struct zsp_entry slot[9];
    uint8_t status[9]; /* entry 0 always Stock */
};
struct zsp_data {
#ifdef Z5_V050
    #ifdef Z5_V052
    bool full;
    #endif
    uint8_t *stage; /* one 64 KiB window, never a full legacy body */
    uint8_t digest[32];
    bool (*chunk)(unsigned,const uint8_t *,unsigned);
#else
    uint8_t *stage; /* separate, align64, ZSP_STAGE bytes */
#endif
#if defined(Z5_V050)
    /* Optional TLVs are validated in the model window and discarded. */
#elif defined(ZSP_PORT)
    uint8_t *rank, top[ZSP_TOP];
    uint8_t (*png)[ZSP_ICONS];
    /* Review-only mode uses the upper half of the resident DMA buffer. */
    uint8_t *stream;
    uint8_t digest[32];
    uint32_t crc;
#else
    uint8_t rank[ZSP_RANK], top[ZSP_TOP];
    uint8_t png[2][ZSP_ICONS]; /* active + spare, reuse only after UI fence */
#endif
};
struct zsp_work {
    struct zsp_data data;
    struct zsp_info candidate;
    unsigned bank; /* spare bank 0/1, selected by supervisor */
};
struct zsp_choice {
    unsigned slot; /* 0 Stock, 1..8 KSP1, 9 implicit Z8M1 */
    unsigned request; /* only legacy: 1 pinned, 3 extended */
    uint8_t key[32];
};
#ifdef Z5_V052
bool v052_rank_valid(const uint8_t *,const uint8_t *);
#endif
uint32_t zsp_crc(const uint8_t *, unsigned);
void zsp_sha(const uint8_t *, unsigned, uint8_t out[32]);
bool zsp_equal(const void *, const void *, unsigned);
unsigned zsp_icon_size(unsigned index); /* index 0..3 */
enum zsp_result zsp_read(struct zsp_work *, const struct zsp_base *, struct zsp_reader *, bool legacy);
enum zsp_result zsp_load(struct zsp_work *, const struct zsp_base *, struct zsp_fs *, unsigned slot);
void zsp_scan(struct zsp_catalog *, struct zsp_work *, const struct zsp_base *, struct zsp_fs *);
void zsp_encode(uint8_t out[ZSP_CFG], const struct zsp_choice *);
/* Both physical slots surveyed first. Peer intent blocks auto activation.
   cfg_size=0 only for ENOENT, SIZE_MAX for empty/unreadable. req=0 only if absent. */
enum zsp_result zsp_resolve(struct zsp_choice *, const uint8_t *cfg, size_t cfg_size,
                            int req, bool peer_intent);
#endif
