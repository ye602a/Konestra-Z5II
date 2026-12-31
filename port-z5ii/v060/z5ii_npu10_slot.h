// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* Clean-room Z5II C 1.20 10-slot PCNNP metadata & staging validator.
 * Freestanding C11, -mgeneral-regs-only, zero FP/SIMD, zero BSS/data.
 */
#ifndef Z5II_NPU10_SLOT_H
#define Z5II_NPU10_SLOT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    NPU10_SLOT_COUNT        = 10u,
    NPU10_BA2_ROM_VA        = 0x41F40000u,
    NPU10_BA2_BYTES         = 0x00080000u,
    NPU10_BA2_DRAM_VA_LO    = 0x00200000u,
    NPU10_BA2_DRAM_VA_HI    = 0x0000000Au,
    NPU10_H80_OFFSET        = 0x00AEC000u,
    NPU10_WINDOW_TOTAL      = 0x00860000u,
    NPU10_MAX_SLOT_WINDOW   = 0x00180000u,
    NPU10_MAX_HDR_BYTES     = 0xF0u,
    NPU10_RANK_BYTES        = 48068u,

    NPU10_CAVE_BYTES        = 3325952u,
    NPU10_STAGE_BUDGET      = 1638400u,
    NPU10_AUX_BUDGET        = 1687552u,

    NPU10_Z8M1_HDR_BYTES    = 64u,
    NPU10_ZSP2_HDR_BYTES    = 256u,
    NPU10_ZSP2_754_PARAMS   = 1506336u,
    NPU10_Z8_FLAG_RAW       = 0u,
    NPU10_Z8_FLAG_SB        = 1u,

    NPU10_CID_SLOT1_LO      = 0x02E5EE44u,
    NPU10_CID_SLOT2_0_LO    = 0x02E5EF64u,
    NPU10_CID_SLOT2_1_LO    = 0x02E5F06Cu
};

#define NPU10_CAVE_BASE UINT64_C(0xA162D4000)
#define NPU10_CAVE_END  UINT64_C(0xA16600000)
#define NPU10_BA2_DRAM  UINT64_C(0xA00200000)
#define NPU10_NPU_DRAM  UINT64_C(0xA00CEC000)

typedef enum {
    NPU10_OK = 0,
    NPU10_ERR_ARG,
    NPU10_ERR_SLOT,
    NPU10_ERR_MAGIC,
    NPU10_ERR_VERSION,
    NPU10_ERR_TAG,
    NPU10_ERR_SIZE,
    NPU10_ERR_HDR_CRC,
    NPU10_ERR_PAYLOAD_CRC,
    NPU10_ERR_ALIGN,
    NPU10_ERR_PAD,
    NPU10_ERR_SCRATCH,
    NPU10_ERR_GEOMETRY,
    NPU10_ERR_OPCODE,
    NPU10_ERR_FP16,
    NPU10_ERR_TEXT,
    NPU10_ERR_POLICY,
    NPU10_ERR_OVERFLOW
} Npu10Status;

typedef enum {
    NPU10_FMT_UNKNOWN = 0,
    NPU10_FMT_PCNNP2  = 1,
    NPU10_FMT_Z8M1    = 2,
    NPU10_FMT_ZSP2    = 3
} Npu10Format;

typedef struct {
    uint8_t  slot;
    uint16_t model_id;
    uint16_t z8_tag;
    uint8_t  hdr_size;
    uint8_t  io_count;
    uint8_t  has_sb_validator;
    uint16_t in_w, in_h, in_c;
    uint16_t out0_w, out0_h, out0_c;
    uint16_t out1_w, out1_h, out1_c;
    uint16_t conv_blocks;
    uint32_t rom_va;
    uint32_t dram_offset;
    uint32_t window_bytes;
    uint32_t scratch_bytes;
    uint32_t payload_len;
    uint32_t total_len;
    uint32_t stock_payload_crc32;
#ifndef Z5_V060
    uint8_t  stock_payload_sha256[32];
#endif
} Npu10SlotDesc;

typedef struct {
    Npu10Format format;
    uint8_t     z5ii_slot;
    uint16_t    model_id;
    uint16_t    hdr_size;
    uint8_t     flags;
    uint8_t     is_param_only;
    uint32_t    src_slot;
    uint32_t    src_tag;
    uint32_t    id_crc;
    uint32_t    payload_off;
    uint32_t    payload_len;
    uint32_t    total_len;
    uint32_t    hdr_crc32;
    uint32_t    payload_crc32;
    uint32_t    conv_blocks;
    uint32_t    nan_count;
    uint32_t    inf_count;
    uint32_t    subnormal_count;
    uint32_t    bad_op_off;
    uint16_t    bad_op;
} Npu10ValidationReport;

typedef struct {
    uint64_t cave_base;
    uint32_t stage_bytes;
    uint32_t pool0_bytes_used;
    uint8_t  slot;
    uint8_t  hdr_size;
    uint32_t payload_len;
    uint32_t rank_offset;
} Npu10StagePlan;

uint32_t npu10_crc32_step(uint32_t crc, const uint8_t *buf, size_t len);
uint32_t npu10_crc32(const uint8_t *buf, size_t len);
bool     npu10_equal(const void *a, const void *b, size_t len);
void     npu10_zero(void *dst, size_t len);
void     npu10_copy(void *dst, const void *src, size_t len);

const Npu10SlotDesc *npu10_get_slot(unsigned slot);
const Npu10SlotDesc *npu10_find_by_model_id(uint16_t model_id);
uint64_t             npu10_slot_dram_va(const Npu10SlotDesc *desc);
int                  npu10_map_z8m1_slot(uint32_t z8_slot, uint32_t z8_tag);

Npu10Status npu10_plan_stage(unsigned slot, uint32_t payload_len,
                             bool with_rank, Npu10StagePlan *out);

Npu10Status npu10_validate_container(const uint8_t *buf, size_t len,
                                     int expected_slot,
                                     Npu10ValidationReport *out);

Npu10Status npu10_validate_fp16_stream(const uint8_t *payload, size_t len,
                                       Npu10ValidationReport *rep);

Npu10Status npu10_validate_fp16_words(const uint8_t *params, size_t len,
                                      Npu10ValidationReport *rep);

Npu10Status npu10_build_pcnnp_hdr(const Npu10SlotDesc *desc,
                                  const uint8_t *stock_hdr, size_t stock_hdr_len,
                                  uint32_t payload_len,
                                  uint8_t *out_hdr, size_t out_cap);

void npu10_cid_from_slot1_dram(const uint8_t raw16[16], uint8_t out16[16]);
void npu10_cid_from_slot2_dram(const uint8_t raw16[16], uint8_t out16[16]);

#ifdef __cplusplus
}
#endif

#endif /* Z5II_NPU10_SLOT_H */
