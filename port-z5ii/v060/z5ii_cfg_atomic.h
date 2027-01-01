/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
/* Clean-room power-fail-safe config persistence for Nikon Z5II (C 1.20).
 *
 * Addresses Z5II C 1.20 P0-verified pitfall PF-03:
 *   - camera.card.rename (0x402E6F10, U46) -> 0x408CC7E8 (U140) calls
 *     0x408CC4B4(dst, 0) (unlink dst) BEFORE renaming src -> dst.
 *   - Dual-copy (.BAK) + .NEW staging + boot recovery + IEEE CRC32 +
 *     (mount_gen, 128-bit SD CID) binding prevents lost configs and
 *     10-orphan .TMP lockout.
 *
 * Z5II C 1.20 NOR-verified 128-bit SD CID RAM locations (Z5II C 1.20):
 *   - Slot 1 (SDHCI 0x17820000, U41): 0x0A02E5EE44 (16 B, big-endian [0..14] + 0x01).
 *   - Slot 2 (PCIe SDHCI 0x600010000, U42): 0x0A02E5EF48 + idx*0x108 + 0x1C
 *     (idx=0 -> 0x0A02E5EF64, little-endian RESP0..3 -> reversed [14..0] + 0x01).
 *     Runtime Slot 2 idx mapping and Slot 1 0x402A3DE0 LE branch: HARDWARE UNCONFIRMED.
 */
#ifndef Z5II_CFG_ATOMIC_H
#define Z5II_CFG_ATOMIC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define Z5II_CFG_MAGIC           UINT32_C(0x4746435A) /* "ZCFG" */
#define Z5II_CFG_VERSION         1u
#define Z5II_CFG_HEADER_BYTES    40u
#define Z5II_CFG_CID_BYTES       16u
#define Z5II_CFG_MAX_PAYLOAD     256u
#define Z5II_CFG_MAX_RECORD      (Z5II_CFG_HEADER_BYTES + Z5II_CFG_MAX_PAYLOAD)

#define Z5II_CFG_FLAG_BIND_CID   (1u << 0)
#define Z5II_CFG_FLAG_BIND_GEN   (1u << 1)

#define Z5II_SD1_CID_VA          UINT64_C(0x0A02E5EE44)
#define Z5II_SD2_CID_BASE_VA     UINT64_C(0x0A02E5EF48)
#define Z5II_SD2_CID_OFF         0x1Cu
#define Z5II_SD2_CID_STRIDE      0x108u

typedef enum {
    Z5II_CFG_OK                  = 0,
    Z5II_CFG_RECOVERED_FROM_NEW  = 1,
    Z5II_CFG_RECOVERED_FROM_BAK  = 2,
    Z5II_CFG_LOADED_CLEAN_STALE  = 3,
    Z5II_CFG_NOT_FOUND           = 4,
    Z5II_CFG_ERR_ARG             = -1,
    Z5II_CFG_ERR_MEDIA           = -2,
    Z5II_CFG_ERR_POWER           = -3,
    Z5II_CFG_ERR_CID_MISMATCH    = -4,
    Z5II_CFG_ERR_IO              = -5,
    Z5II_CFG_ERR_CORRUPT         = -6,
    Z5II_CFG_ERR_OVERFLOW        = -7,
    Z5II_CFG_ERR_COMMIT_UNVER    = -8
} Z5iiCfgStatus;

typedef struct {
    uint32_t mount_gen;
    uint8_t  cid[Z5II_CFG_CID_BYTES];
    bool     cid_valid;
} Z5iiCardId;

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t flags;
    uint32_t payload_len;
    uint32_t seq;
    uint32_t mount_gen;
    uint8_t  cid[Z5II_CFG_CID_BYTES];
    uint32_t crc32;
} Z5iiCfgHeader;

typedef struct {
    void *ctx;
    bool (*media_live)(void *ctx);
    bool (*power_ok)(void *ctx);
    bool (*card_id)(void *ctx, Z5iiCardId *out);
    int  (*read_file)(void *ctx, const char *path, uint8_t *dst, uint32_t cap, uint32_t *out_len);
    int  (*write_file)(void *ctx, const char *path, const uint8_t *src, uint32_t len);
    int  (*rename_file)(void *ctx, const char *src, const char *dst);
    int  (*unlink_file)(void *ctx, const char *path);
} Z5iiCfgVfs;

typedef struct {
    const char *cfg_path;
    const char *new_path;
    const char *bak_path;
} Z5iiCfgPaths;

uint32_t z5ii_cfg_crc32(const void *data, size_t len);
bool     z5ii_cfg_cid_equal(const uint8_t a[Z5II_CFG_CID_BYTES],
                            const uint8_t b[Z5II_CFG_CID_BYTES]);

size_t   z5ii_cfg_encode(const uint8_t *payload, uint32_t payload_len,
                         uint32_t seq, const Z5iiCardId *card, uint16_t flags,
                         uint8_t *out, size_t cap);

Z5iiCfgStatus z5ii_cfg_decode(const uint8_t *buf, size_t len,
                              const Z5iiCardId *expected_card,
                              Z5iiCfgHeader *out_hdr,
                              uint8_t *out_payload, size_t payload_cap);

Z5iiCfgStatus z5ii_cfg_recover_and_load(const Z5iiCfgVfs *vfs,
                                        const Z5iiCfgPaths *paths,
                                        const Z5iiCardId *boot_card,
                                        uint8_t scratch[3][Z5II_CFG_MAX_RECORD],
                                        Z5iiCfgHeader *out_hdr,
                                        uint8_t *out_payload,
                                        size_t payload_cap,
                                        bool *out_healed);

Z5iiCfgStatus z5ii_cfg_save_atomic(const Z5iiCfgVfs *vfs,
                                   const Z5iiCfgPaths *paths,
                                   const Z5iiCardId *boot_card,
                                   uint32_t next_seq,
                                   uint16_t flags,
                                   const uint8_t *payload,
                                   uint32_t payload_len,
                                   uint8_t scratch[2][Z5II_CFG_MAX_RECORD],
                                   bool *out_committed);

#endif /* Z5II_CFG_ATOMIC_H */
