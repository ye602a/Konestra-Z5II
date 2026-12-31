// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* Clean-room zero-SNOR dual-copy SD persistence engine (NPU0.CFG / NPU1.CFG). */
#ifndef Z5II_NPU10_CFG_H
#define Z5II_NPU10_CFG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "z5ii_npu10_slot.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    NPU10_CFG_MAGIC       = 0x4330314Eu,
    NPU10_CFG_VERSION     = 1u,
    NPU10_CFG_WIRE_BYTES  = 512u,
    NPU10_CFG_NAME_MAX    = 12u,
    NPU10_CID_BYTES       = 16u
};

typedef enum {
    NPU10_CFG_OK = 0,
    NPU10_CFG_RECOVERED_NEW,
    NPU10_CFG_DROPPED_BAD_NEW,
    NPU10_CFG_ABSENT,
    NPU10_CFG_CORRUPT,
    NPU10_CFG_IO_ERR,
    NPU10_CFG_BAD_ARG,
    NPU10_CFG_READBACK_ERR,
    NPU10_CFG_GEN_EXHAUSTED
} Npu10CfgStatus;

typedef enum {
    NPU10_FILE_COPY0 = 0,
    NPU10_FILE_COPY1 = 1,
    NPU10_FILE_NEW   = 2
} Npu10CfgFile;

typedef struct {
    uint8_t  enabled;
    uint8_t  format;
    uint16_t z8_tag;
    uint32_t expected_crc32;
    uint32_t payload_len;
    uint8_t  sd_cid[NPU10_CID_BYTES];
    char     filename[NPU10_CFG_NAME_MAX];
} Npu10SlotCfg;

typedef struct {
    uint8_t      master_enable;
    uint8_t      last_copy;
    uint64_t     generation;
    Npu10SlotCfg slots[NPU10_SLOT_COUNT];
} Npu10Cfg;

typedef struct {
    void *ctx;
    int (*read_file)(void *ctx, Npu10CfgFile which, uint8_t *buf, size_t cap, size_t *out_len);
    int (*write_file)(void *ctx, Npu10CfgFile which, const uint8_t *buf, size_t len);
    int (*remove_file)(void *ctx, Npu10CfgFile which);
} Npu10CfgIo;

void npu10_cfg_init(Npu10Cfg *cfg);
Npu10CfgStatus npu10_cfg_encode(const Npu10Cfg *cfg, uint8_t out[NPU10_CFG_WIRE_BYTES]);
Npu10CfgStatus npu10_cfg_decode(const uint8_t in[NPU10_CFG_WIRE_BYTES], size_t len, Npu10Cfg *out);
Npu10CfgStatus npu10_cfg_load(const Npu10CfgIo *io, Npu10Cfg *out);
Npu10CfgStatus npu10_cfg_save(const Npu10CfgIo *io, Npu10Cfg *cfg);
Npu10CfgStatus npu10_cfg_set_master(const Npu10CfgIo *io, Npu10Cfg *cfg, bool enabled);
Npu10CfgStatus npu10_cfg_bind_slot(Npu10Cfg *cfg, unsigned slot,
                                   Npu10Format fmt, uint16_t z8_tag,
                                   uint32_t expected_crc32, uint32_t payload_len,
                                   const uint8_t sd_cid[NPU10_CID_BYTES],
                                   const char *filename83, bool enabled);
bool npu10_cfg_slot_runnable(const Npu10Cfg *cfg, unsigned slot,
                             const uint8_t live_cid[NPU10_CID_BYTES],
                             uint32_t live_payload_crc32,
                             uint32_t live_payload_len);

#ifdef __cplusplus
}
#endif

#endif /* Z5II_NPU10_CFG_H */
