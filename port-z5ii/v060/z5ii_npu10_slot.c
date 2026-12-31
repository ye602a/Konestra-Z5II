// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "z5ii_npu10_slot.h"
#ifdef Z5_V060
#include "unlocks_cfg.h"
#endif

_Static_assert(NPU10_CAVE_END - NPU10_CAVE_BASE == NPU10_CAVE_BYTES, "R284 cave size");
_Static_assert(NPU10_STAGE_BUDGET + NPU10_AUX_BUDGET == NPU10_CAVE_BYTES, "cave split");
_Static_assert(NPU10_MAX_SLOT_WINDOW + NPU10_MAX_HDR_BYTES + NPU10_RANK_BYTES <= NPU10_STAGE_BUDGET,
               "stage fits largest slot plus rank");

#ifdef Z5_V060
#define NPU10_SHA(...)
#else
#define NPU10_SHA(...) , {__VA_ARGS__}
#endif

static const Npu10SlotDesc k_slots[NPU10_SLOT_COUNT] = {
    { 0u, 700u, 700u, 0xF0u, 5u, 0u, 384u,256u,3u, 12u,8u,8u, 24u,16u,8u, 0u,
      0x42040000u,0x00000000u,0x00140000u,0x00060000u,1300972u,1301216u,0xC571F75Au
      NPU10_SHA(0x1C,0x3E,0x97,0x53,0xAA,0xF2,0x36,0x35,0xB0,0x33,0xAD,0x15,0xBE,0x35,0x05,0xAE,0x1F,0xDC,0x94,0x77,0xE5,0x33,0x63,0xEB,0x30,0x2E,0x79,0x54,0xBC,0x2F,0xBB,0xAD) },
    { 1u, 710u, 710u, 0x90u, 2u, 0u, 32u,32u,3u, 32u,32u,2u, 0u,0u,0u, 0u,
      0x421B0000u,0x00140000u,0x00030000u,0x00030000u,143332u,143488u,0xEB80312Bu
      NPU10_SHA(0x2D,0x18,0x41,0x5A,0x0E,0xEE,0x33,0xEA,0xAC,0x8A,0x02,0xAC,0xE3,0x39,0x79,0x80,0x31,0xC6,0x89,0x84,0x2B,0x4F,0x09,0x21,0xD0,0x84,0x45,0x05,0x42,0xE3,0x53,0x4B) },
    { 2u, 720u, 720u, 0x90u, 2u, 0u, 32u,32u,3u, 12u,1u,1u, 0u,0u,0u, 0u,
      0x421E0000u,0x00170000u,0x00050000u,0x00000000u,249124u,249280u,0x42E16E8Fu
      NPU10_SHA(0x37,0x3C,0xD2,0x88,0xCB,0x60,0x13,0x0A,0xD7,0x46,0x94,0x63,0x5A,0x09,0x17,0x90,0x6D,0x60,0xE0,0x32,0x6E,0xB6,0x74,0xFD,0x41,0x21,0x0A,0xA1,0x54,0xF1,0xD5,0x86) },
    { 3u, 740u, 740u, 0xB0u, 3u, 1u, 384u,256u,3u, 24u,16u,30u, 12u,8u,30u, 2215u,
      0x42230000u,0x001C0000u,0x00120000u,0x00060000u,1165636u,1165824u,0x2ECEB8FCu
      NPU10_SHA(0x2C,0xD4,0xC9,0x59,0xAD,0xD3,0x00,0x76,0xC8,0x72,0xA3,0x6D,0x42,0x75,0xEB,0xC8,0xE1,0x02,0xC4,0x69,0xB4,0x05,0xA9,0xE0,0x34,0x47,0x6C,0x08,0x72,0xFA,0xC4,0xD0) },
    { 4u, 750u, 750u, 0xB0u, 3u, 1u, 384u,256u,3u, 24u,16u,26u, 12u,8u,26u, 2147u,
      0x424D0000u,0x002E0000u,0x00120000u,0x00060000u,1130110u,1130288u,0xBA00C504u
      NPU10_SHA(0x67,0xE8,0xFF,0x4A,0x57,0x82,0x00,0xA9,0xA9,0x4F,0x67,0xB2,0x7B,0xF4,0x9A,0x9E,0x5F,0x29,0x49,0x71,0x80,0xD9,0x80,0xD7,0x18,0x12,0xB7,0x2D,0x24,0x57,0xDD,0x34) },
    { 5u, 760u, 760u, 0x90u, 2u, 0u, 384u,256u,3u, 7u,1u,1u, 0u,0u,0u, 0u,
      0x42770000u,0x00400000u,0x00100000u,0x000C0000u,810554u,810704u,0xF9430656u
      NPU10_SHA(0xBA,0x05,0x74,0xDA,0x3A,0xA0,0xE7,0x9F,0x72,0xE2,0xE2,0xD1,0xC3,0x8F,0x6E,0x6A,0xE8,0x0B,0xD1,0xC1,0xED,0x27,0x06,0x1A,0xCF,0xC5,0xDD,0x44,0x58,0x54,0x07,0xCC) },
    { 6u, 1100u, 1100u, 0x90u, 2u, 0u, 32u,32u,3u, 32u,32u,1u, 0u,0u,0u, 0u,
      0x42870000u,0x00500000u,0x00030000u,0x0001B000u,132412u,132560u,0x3CFB3BBFu
      NPU10_SHA(0xAA,0xA2,0x04,0x9C,0xDE,0x8A,0x4F,0x70,0xBB,0x37,0xE2,0x45,0x1A,0x5A,0x0F,0xC3,0x4C,0x6D,0xB3,0x7B,0x31,0x3C,0x1D,0x90,0x9B,0xB6,0x9C,0x34,0x6E,0xF9,0x08,0x59) },
    { 7u, 1104u, 1104u, 0x90u, 2u, 0u, 64u,64u,3u, 32u,32u,3u, 0u,0u,0u, 0u,
      0x428A0000u,0x00530000u,0x00030000u,0x00020000u,143016u,143168u,0x629582EEu
      NPU10_SHA(0x16,0x18,0xC4,0x9C,0xA1,0xDE,0x5B,0xE9,0xF9,0xE4,0xA1,0x71,0x06,0x1D,0x86,0xE8,0xB5,0x4F,0x3E,0x3D,0x62,0x2A,0x21,0xE0,0x6E,0x37,0x57,0xFC,0xF3,0xF4,0xF6,0x23) },
    { 8u, 744u, 4u, 0xB0u, 3u, 1u, 384u,256u,3u, 24u,16u,22u, 12u,8u,33u, 2941u,
      0x42350000u,0x00560000u,0x00180000u,0x00060000u,1543726u,1543904u,0xD6A044D5u
      NPU10_SHA(0xE8,0xD3,0x71,0xE7,0x7E,0xFC,0x30,0x35,0xD0,0xC6,0x33,0xC8,0xC9,0x0A,0xA4,0x85,0x1F,0x16,0x75,0xE5,0xAB,0xCF,0x79,0x99,0xED,0xB2,0x3A,0xDC,0x64,0x39,0x72,0x2B) },
    { 9u, 754u, 754u, 0xB0u, 3u, 1u, 384u,256u,3u, 24u,16u,26u, 12u,8u,26u, 2935u,
      0x425F0000u,0x006E0000u,0x00180000u,0x00060000u,1540550u,1540736u,0xA00B1350u
      NPU10_SHA(0x66,0xA3,0x4F,0x24,0x56,0x80,0x46,0x99,0x25,0x6B,0x3C,0x9D,0x79,0xDA,0x3B,0xB2,0x41,0xE2,0xD5,0xB6,0x17,0x87,0x7B,0x18,0x94,0x8C,0x37,0xBD,0xD8,0x98,0xD3,0x2D) }
};

static inline uint16_t rd_le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | (uint16_t)((uint16_t)p[1] << 8));
}

static inline uint32_t rd_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void wr_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static inline uint32_t align16(uint32_t n) { return (n + 15u) & ~15u; }

uint32_t npu10_crc32_step(uint32_t crc, const uint8_t *buf, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        crc ^= buf[i];
        for (unsigned b = 0; b < 8u; ++b) {
            uint32_t mask = (uint32_t)-(int32_t)(crc & 1u);
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return crc;
}

uint32_t npu10_crc32(const uint8_t *buf, size_t len) {
    if (!buf && len) return 0u;
#ifdef Z5_V060
    return unlocks_crc32(buf, len);
#else
    return ~npu10_crc32_step(0xFFFFFFFFu, buf, len);
#endif
}

bool npu10_equal(const void *a, const void *b, size_t len) {
    const uint8_t *x = (const uint8_t *)a, *y = (const uint8_t *)b;
    uint8_t diff = 0u;
    for (size_t i = 0; i < len; ++i) diff |= (uint8_t)(x[i] ^ y[i]);
    return diff == 0u;
}

void npu10_zero(void *dst, size_t len) {
    uint8_t *p = (uint8_t *)dst;
    for (size_t i = 0; i < len; ++i) p[i] = 0u;
}

void npu10_copy(void *dst, const void *src, size_t len) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0; i < len; ++i) d[i] = s[i];
}

const Npu10SlotDesc *npu10_get_slot(unsigned slot) {
    return slot < NPU10_SLOT_COUNT ? &k_slots[slot] : NULL;
}

const Npu10SlotDesc *npu10_find_by_model_id(uint16_t model_id) {
    for (unsigned i = 0; i < NPU10_SLOT_COUNT; ++i)
        if (k_slots[i].model_id == model_id) return &k_slots[i];
    return NULL;
}

uint64_t npu10_slot_dram_va(const Npu10SlotDesc *desc) {
    return desc ? (NPU10_NPU_DRAM + (uint64_t)desc->dram_offset) : 0u;
}

int npu10_map_z8m1_slot(uint32_t z8_slot, uint32_t z8_tag) {
    if (z8_slot == 0u) {
        if (z8_tag == 4u || z8_tag == 744u) return 8;
        if (z8_tag == 754u) return 9;
        if (z8_tag == 0u || z8_tag == 700u) return 0;
        for (unsigned i = 1u; i < 8u; ++i)
            if (z8_tag == k_slots[i].model_id) return (int)i;
        return -1;
    }
    if (z8_slot < NPU10_SLOT_COUNT) {
        const Npu10SlotDesc *d = &k_slots[z8_slot];
        if (z8_tag == 0u || z8_tag == d->model_id || z8_tag == d->z8_tag) return (int)z8_slot;
    }
    return -1;
}

Npu10Status npu10_plan_stage(unsigned slot, uint32_t payload_len,
                             bool with_rank, Npu10StagePlan *out) {
    if (!out) return NPU10_ERR_ARG;
    npu10_zero(out, sizeof(*out));
    const Npu10SlotDesc *d = npu10_get_slot(slot);
    if (!d) return NPU10_ERR_SLOT;
    if (payload_len < 0x20u || (payload_len & 1u)) return NPU10_ERR_SIZE;
    if ((uint64_t)d->hdr_size + payload_len > d->window_bytes) return NPU10_ERR_OVERFLOW;
    uint32_t total = align16((uint32_t)d->hdr_size + payload_len);
    if (total > d->window_bytes) return NPU10_ERR_OVERFLOW;
    uint32_t rank_off = 0u, used = (total + 63u) & ~63u;
    if (with_rank) {
        if (d->slot != 9u) return NPU10_ERR_POLICY;
        rank_off = used + 4u;
        used = (used + 4u + NPU10_RANK_BYTES + 63u) & ~63u;
    }
    if (used > NPU10_STAGE_BUDGET) return NPU10_ERR_OVERFLOW;
    out->cave_base = NPU10_CAVE_BASE;
    out->stage_bytes = used;
    out->pool0_bytes_used = 0u;
    out->slot = d->slot;
    out->hdr_size = d->hdr_size;
    out->payload_len = payload_len;
    out->rank_offset = rank_off;
    return NPU10_OK;
}

static inline int fp16_classify(uint16_t hw) {
    uint16_t mag = (uint16_t)(hw & 0x7FFFu);
    if (mag > 0x7C00u) return 1;
    if (mag == 0x7C00u) return 2;
    if (mag != 0u && mag < 0x0400u) return 3;
    return 0;
}

Npu10Status npu10_validate_fp16_words(const uint8_t *params, size_t len,
                                      Npu10ValidationReport *rep) {
    if (!params || !rep) return NPU10_ERR_ARG;
    if ((len & 1u) != 0u || len == 0u) return NPU10_ERR_SIZE;
    for (size_t off = 0; off < len; off += 2u) {
        uint16_t hw = rd_le16(params + off);
        int cls = fp16_classify(hw);
        if (cls != 0) {
            if (cls == 1) rep->nan_count++;
            else if (cls == 2) rep->inf_count++;
            else rep->subnormal_count++;
            rep->bad_op_off = (uint32_t)off;
            rep->bad_op = hw;
            return NPU10_ERR_FP16;
        }
    }
    return NPU10_OK;
}

Npu10Status npu10_validate_fp16_stream(const uint8_t *payload, size_t len,
                                       Npu10ValidationReport *rep) {
    if (!payload || !rep) return NPU10_ERR_ARG;
    if (len < 0x20u || (len & 1u) != 0u) return NPU10_ERR_SIZE;
    size_t pos = 0u;
    uint32_t blocks = 0u;
    bool ended = false, has_geom = false;
    while (pos + 2u <= len) {
        uint16_t op = rd_le16(payload + pos);
        if (op >= 0xA000u && op <= 0xA500u && (op & 0xFFu) == 0u) {
            if (!has_geom) { rep->bad_op_off = (uint32_t)pos; rep->bad_op = op; return NPU10_ERR_OPCODE; }
            size_t pbytes = (op == 0xA200u || op == 0xA300u) ? 544u : 512u;
            if (pos + 6u + pbytes > len) return NPU10_ERR_SIZE;
            Npu10Status fst = npu10_validate_fp16_words(payload + pos + 6u, pbytes, rep);
            if (fst != NPU10_OK) { rep->bad_op_off += (uint32_t)(pos + 6u); return fst; }
            blocks++;
            pos += 6u + pbytes;
        } else if (op == 0x0000u) {
            if (pos + 2u != len) { rep->bad_op_off = (uint32_t)pos; rep->bad_op = op; return NPU10_ERR_OPCODE; }
            ended = true;
            pos += 2u;
        } else if (op == 0x4080u || op == 0x4480u || (op >> 8) == 0x70u) {
            if ((op >> 8) == 0x70u) {
                uint8_t edge = (uint8_t)(op & 0xFFu);
                if ((edge & ~0x55u) || (edge & 0x05u) == 0x05u || (edge & 0x50u) == 0x50u) {
                    rep->bad_op_off = (uint32_t)pos; rep->bad_op = op; return NPU10_ERR_OPCODE;
                }
            }
            pos += 2u;
        } else if ((op >> 8) == 0x4Cu) {
            if ((op & 0xFFu) == 0u || pos + 4u > len) {
                rep->bad_op_off = (uint32_t)pos; rep->bad_op = op; return NPU10_ERR_OPCODE;
            }
            uint16_t geom = rd_le16(payload + pos + 2u);
            if ((geom & 0x0FFFu) == 0u || (geom >> 12) > 1u) {
                rep->bad_op_off = (uint32_t)pos; rep->bad_op = op; return NPU10_ERR_GEOMETRY;
            }
            has_geom = true;
            pos += 4u;
        } else if (op == 0x68A0u || op == 0x69A0u) {
            if (!has_geom || pos + 6u > len) { rep->bad_op_off = (uint32_t)pos; rep->bad_op = op; return NPU10_ERR_OPCODE; }
            pos += 6u;
        } else if (op == 0x200Cu || op == 0x2200u || op == 0x3000u ||
                   op == 0x3100u || op == 0x3200u || op == 0x3300u) {
            if (!has_geom || pos + 12u > len) { rep->bad_op_off = (uint32_t)pos; rep->bad_op = op; return NPU10_ERR_OPCODE; }
            pos += 12u;
        } else if (op == 0x4400u) {
            if (pos + 16u > len) return NPU10_ERR_SIZE;
            pos += 16u;
        } else {
            rep->bad_op_off = (uint32_t)pos; rep->bad_op = op; return NPU10_ERR_OPCODE;
        }
    }
    if (!ended || pos != len || blocks == 0u) return NPU10_ERR_OPCODE;
    rep->conv_blocks = blocks;
    return NPU10_OK;
}

static bool zsp2_text_ok(const uint8_t *p, bool require_nonempty_ascii) {
    if (p[22] != 0u || p[23] != 0u) return false;
    bool ended = false, has_char = false;
    for (unsigned i = 0; i < 12u; ++i) {
        uint16_t c = rd_le16(p + 2u * i);
        if (c == 0u) { ended = true; continue; }
        if (ended || c < 32u || (c >= 127u && c < 160u) ||
            (c >= 0xD800u && c <= 0xDFFFu) ||
            (c >= 0x202Au && c <= 0x202Eu) ||
            (c >= 0x2066u && c <= 0x2069u) ||
            (require_nonempty_ascii && c > 126u)) return false;
        has_char = true;
    }
    return ended && (!require_nonempty_ascii || has_char);
}

static Npu10Status validate_z8m1(const uint8_t *buf, size_t len,
                                 int expected_slot, Npu10ValidationReport *rep) {
    if (len < NPU10_Z8M1_HDR_BYTES + 0x20u) return NPU10_ERR_SIZE;
    uint32_t hcrc_file = rd_le32(buf + 60u);
    rep->hdr_crc32 = hcrc_file;
    if (npu10_crc32(buf, 60u) != hcrc_file) return NPU10_ERR_HDR_CRC;
    uint32_t ver = rd_le32(buf + 4u), slot_f = rd_le32(buf + 8u), flags = rd_le32(buf + 12u);
    uint32_t pl_len = rd_le32(buf + 16u), p_crc = rd_le32(buf + 20u);
    uint32_t res = rd_le32(buf + 24u), hdr_sz = rd_le32(buf + 28u), tag = rd_le32(buf + 32u);
    for (unsigned i = 36u; i < 60u; ++i) if (buf[i] != 0u) return NPU10_ERR_MAGIC;
    if (ver != 1u) return NPU10_ERR_VERSION;
    if (res != 0u || (flags != NPU10_Z8_FLAG_RAW && flags != NPU10_Z8_FLAG_SB)) return NPU10_ERR_POLICY;
    int mapped = npu10_map_z8m1_slot(slot_f, tag);
    if (mapped < 0) return NPU10_ERR_TAG;
    if (expected_slot >= 0 && mapped != expected_slot) return NPU10_ERR_SLOT;
    const Npu10SlotDesc *d = npu10_get_slot((unsigned)mapped);
    if (!d) return NPU10_ERR_SLOT;
    if (hdr_sz != d->hdr_size) return NPU10_ERR_GEOMETRY;
    if (len != (size_t)NPU10_Z8M1_HDR_BYTES + pl_len) return NPU10_ERR_SIZE;
    if (flags == NPU10_Z8_FLAG_RAW) {
        if (pl_len != d->payload_len) return NPU10_ERR_SIZE;
    } else if (!d->has_sb_validator || pl_len < 0x20u || pl_len > d->payload_len ||
               (pl_len & 1u) != 0u || align16((uint32_t)d->hdr_size + pl_len) > d->window_bytes) {
        return NPU10_ERR_SIZE;
    }
    uint32_t pcrc_calc = npu10_crc32(buf + NPU10_Z8M1_HDR_BYTES, pl_len);
    rep->payload_crc32 = pcrc_calc;
    if (p_crc == 0u || pcrc_calc != p_crc) return NPU10_ERR_PAYLOAD_CRC;
    rep->format = NPU10_FMT_Z8M1;
    rep->z5ii_slot = d->slot;
    rep->model_id = d->model_id;
    rep->hdr_size = d->hdr_size;
    rep->flags = (uint8_t)flags;
    rep->src_slot = slot_f;
    rep->src_tag = tag;
    rep->payload_off = NPU10_Z8M1_HDR_BYTES;
    rep->payload_len = pl_len;
    rep->total_len = align16((uint32_t)d->hdr_size + pl_len);
    if (d->has_sb_validator) {
        Npu10Status st = npu10_validate_fp16_stream(buf + NPU10_Z8M1_HDR_BYTES, pl_len, rep);
        if (st != NPU10_OK) return st;
        if (flags == NPU10_Z8_FLAG_RAW && d->conv_blocks != 0u && rep->conv_blocks != d->conv_blocks)
            return NPU10_ERR_GEOMETRY;
    }
    return NPU10_OK;
}

static Npu10Status validate_zsp2(const uint8_t *buf, size_t len,
                                 int expected_slot, Npu10ValidationReport *rep) {
    if (len < NPU10_ZSP2_HDR_BYTES + 0x20u) return NPU10_ERR_SIZE;
    uint32_t hcrc_file = rd_le32(buf + 252u);
    rep->hdr_crc32 = hcrc_file;
    if (npu10_crc32(buf, 252u) != hcrc_file) return NPU10_ERR_HDR_CRC;
    uint32_t idver = rd_le32(buf + 4u);
    uint16_t ver = (uint16_t)(idver & 0xFFFFu), mid = (uint16_t)(idver >> 16);
    uint32_t p_len = rd_le32(buf + 8u), p_crc = rd_le32(buf + 12u), id_crc = rd_le32(buf + 16u);
    if (ver != 2u) return NPU10_ERR_VERSION;
    if (!p_len || !p_crc || !id_crc || buf[23] != 0u) return NPU10_ERR_POLICY;
    const Npu10SlotDesc *d = npu10_find_by_model_id(mid);
    if (!d) return NPU10_ERR_TAG;
    if (expected_slot >= 0 && (int)d->slot != expected_slot) return NPU10_ERR_SLOT;
    if (len != (size_t)NPU10_ZSP2_HDR_BYTES + p_len) return NPU10_ERR_SIZE;
    if (mid == 754u && p_len != NPU10_ZSP2_754_PARAMS) return NPU10_ERR_SIZE;
    if ((uint64_t)d->hdr_size + p_len > d->window_bytes) return NPU10_ERR_OVERFLOW;
    if (!zsp2_text_ok(buf + 28u, true) || !zsp2_text_ok(buf + 52u, false) ||
        !zsp2_text_ok(buf + 76u, false) || !zsp2_text_ok(buf + 100u, false)) return NPU10_ERR_TEXT;
    uint32_t pcrc_calc = npu10_crc32(buf + NPU10_ZSP2_HDR_BYTES, p_len);
    rep->payload_crc32 = pcrc_calc;
    if (pcrc_calc != p_crc) return NPU10_ERR_PAYLOAD_CRC;
    Npu10Status st = npu10_validate_fp16_words(buf + NPU10_ZSP2_HDR_BYTES, p_len, rep);
    if (st != NPU10_OK) return st;
    rep->format = NPU10_FMT_ZSP2;
    rep->z5ii_slot = d->slot;
    rep->model_id = mid;
    rep->hdr_size = d->hdr_size;
    rep->is_param_only = 1u;
    rep->id_crc = id_crc;
    rep->payload_off = NPU10_ZSP2_HDR_BYTES;
    rep->payload_len = p_len;
    rep->total_len = align16((uint32_t)d->hdr_size + p_len);
    return NPU10_OK;
}

static Npu10Status validate_pcnnp(const uint8_t *buf, size_t len,
                                  int expected_slot, Npu10ValidationReport *rep) {
    if (len < 0x90u) return NPU10_ERR_SIZE;
    static const uint8_t magic[8] = {'P','C','N','N','P',0,0,0};
    if (!npu10_equal(buf, magic, 8u)) return NPU10_ERR_MAGIC;
    if (rd_le32(buf + 0x08u) != 0x48u || rd_le32(buf + 0x0Cu) != 1u) return NPU10_ERR_MAGIC;
    if (rd_le32(buf + 0x10u) != 0x201u) return NPU10_ERR_VERSION;
    uint32_t scratch = rd_le32(buf + 0x14u), hdr_sz = rd_le32(buf + 0x18u);
    uint32_t pl_len = rd_le32(buf + 0x20u), tl_len = rd_le32(buf + 0x28u);
    if (hdr_sz != 0x90u && hdr_sz != 0xB0u && hdr_sz != 0xF0u) return NPU10_ERR_GEOMETRY;
    if (len < hdr_sz || pl_len < 0x20u || (pl_len & 1u) != 0u) return NPU10_ERR_SIZE;
    if (tl_len != align16(hdr_sz + pl_len)) return NPU10_ERR_ALIGN;
    if (len != tl_len) return NPU10_ERR_SIZE;
    for (size_t i = (size_t)hdr_sz + pl_len; i < tl_len; ++i)
        if (buf[i] != 0u) return NPU10_ERR_PAD;
    const Npu10SlotDesc *d = NULL;
    if (expected_slot >= 0) {
        d = npu10_get_slot((unsigned)expected_slot);
    } else {
        uint32_t in_w = rd_le32(buf + 0x50u), in_h = rd_le32(buf + 0x54u), in_c = rd_le32(buf + 0x58u);
        for (unsigned i = 0; i < NPU10_SLOT_COUNT; ++i) {
            if (k_slots[i].hdr_size == hdr_sz && k_slots[i].payload_len == pl_len &&
                k_slots[i].in_w == in_w && k_slots[i].in_h == in_h && k_slots[i].in_c == in_c) {
                d = &k_slots[i];
                break;
            }
        }
    }
    if (!d) return NPU10_ERR_SLOT;
    if (hdr_sz != d->hdr_size) return NPU10_ERR_GEOMETRY;
    if (scratch > d->scratch_bytes) return NPU10_ERR_SCRATCH;
    if (tl_len > d->window_bytes) return NPU10_ERR_OVERFLOW;
    if (rd_le32(buf + 0x50u) != d->in_w || rd_le32(buf + 0x54u) != d->in_h ||
        rd_le32(buf + 0x58u) != d->in_c) return NPU10_ERR_GEOMETRY;
    if (rd_le32(buf + 0x70u) != d->out0_w || rd_le32(buf + 0x74u) != d->out0_h ||
        rd_le32(buf + 0x78u) != d->out0_c) return NPU10_ERR_GEOMETRY;
    if (d->io_count >= 3u && (rd_le32(buf + 0x90u) != d->out1_w ||
        rd_le32(buf + 0x94u) != d->out1_h || rd_le32(buf + 0x98u) != d->out1_c))
        return NPU10_ERR_GEOMETRY;
    if (pl_len != d->payload_len) return NPU10_ERR_SIZE;
    rep->format = NPU10_FMT_PCNNP2;
    rep->z5ii_slot = d->slot;
    rep->model_id = d->model_id;
    rep->hdr_size = d->hdr_size;
    rep->payload_off = hdr_sz;
    rep->payload_len = pl_len;
    rep->total_len = tl_len;
    rep->payload_crc32 = npu10_crc32(buf + hdr_sz, pl_len);
    if (d->has_sb_validator) return npu10_validate_fp16_stream(buf + hdr_sz, pl_len, rep);
    return NPU10_OK;
}

Npu10Status npu10_validate_container(const uint8_t *buf, size_t len,
                                     int expected_slot, Npu10ValidationReport *out) {
    if (!buf || !out) return NPU10_ERR_ARG;
    npu10_zero(out, sizeof(*out));
    if (expected_slot < -1 || expected_slot >= (int)NPU10_SLOT_COUNT) return NPU10_ERR_SLOT;
    if (len < 8u) return NPU10_ERR_SIZE;
    if (buf[0] == 'Z' && buf[1] == '8' && buf[2] == 'M' && buf[3] == '1')
        return validate_z8m1(buf, len, expected_slot, out);
    if (buf[0] == 'Z' && buf[1] == 'S' && buf[2] == 'P' && buf[3] == '2')
        return validate_zsp2(buf, len, expected_slot, out);
    if (buf[0] == 'P' && buf[1] == 'C' && buf[2] == 'N' && buf[3] == 'N')
        return validate_pcnnp(buf, len, expected_slot, out);
    return NPU10_ERR_MAGIC;
}

Npu10Status npu10_build_pcnnp_hdr(const Npu10SlotDesc *desc,
                                  const uint8_t *stock_hdr, size_t stock_hdr_len,
                                  uint32_t payload_len,
                                  uint8_t *out_hdr, size_t out_cap) {
    if (!desc || !stock_hdr || !out_hdr) return NPU10_ERR_ARG;
    if (stock_hdr_len < desc->hdr_size || out_cap < desc->hdr_size) return NPU10_ERR_SIZE;
    if (payload_len < 0x20u || (payload_len & 1u) != 0u) return NPU10_ERR_SIZE;
    uint32_t total = align16((uint32_t)desc->hdr_size + payload_len);
    if (total > desc->window_bytes) return NPU10_ERR_OVERFLOW;
    npu10_copy(out_hdr, stock_hdr, desc->hdr_size);
    wr_le32(out_hdr + 0x20u, payload_len);
    wr_le32(out_hdr + 0x28u, total);
    return NPU10_OK;
}

void npu10_cid_from_slot1_dram(const uint8_t raw16[16], uint8_t out16[16]) {
    for (unsigned i = 0; i < 15u; ++i) out16[i] = raw16[i];
    out16[15] = 0x01u;
}

void npu10_cid_from_slot2_dram(const uint8_t raw16[16], uint8_t out16[16]) {
    for (unsigned i = 0; i < 15u; ++i) out16[i] = raw16[14u - i];
    out16[15] = 0x01u;
}
