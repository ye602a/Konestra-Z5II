// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* Host ASan/UBSan test suite for z5ii_npu10_slot & z5ii_npu10_cfg.
 * Tests against user-supplied PCNNP744_V2_SWA_HBAL.BIN (1,543,790 B), local Z5II C 1.20 NOR image
 * stock PCNNP slots (0..9), and synthetic negative/power-loss vectors.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "z5ii_npu10_slot.h"
#include "z5ii_npu10_cfg.h"

static int g_fails = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); \
        g_fails++; \
    } \
} while (0)

static void wr_le16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}
static void wr_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint8_t *read_entire(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz < 0 || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return NULL; }
    uint8_t *b = (uint8_t *)malloc((size_t)sz);
    if (!b) { fclose(f); return NULL; }
    if (fread(b, 1, (size_t)sz, f) != (size_t)sz) { free(b); fclose(f); return NULL; }
    fclose(f);
    *out_len = (size_t)sz;
    return b;
}

static uint8_t *read_slice(const char *path, size_t off, size_t len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, (long)off, SEEK_SET) != 0) { fclose(f); return NULL; }
    uint8_t *b = (uint8_t *)malloc(len);
    if (!b) { fclose(f); return NULL; }
    if (fread(b, 1, len, f) != len) { free(b); fclose(f); return NULL; }
    fclose(f);
    return b;
}

/* Mock SD card filesystem for zero-SNOR dual-copy persistence testing. */
typedef struct {
    bool     exists[3];
    size_t   len[3];
    uint8_t  data[3][1024];
    int      fail_write_which; /* -1 none, else Npu10CfgFile */
    int      fail_remove_which;
    bool     corrupt_readback_which[3];
    bool     truncate_write;
    size_t   truncate_len;
} MockFs;

static void mock_reset(MockFs *m) {
    memset(m, 0, sizeof(*m));
    m->fail_write_which = -1;
    m->fail_remove_which = -1;
}

static int mock_read(void *ctx, Npu10CfgFile w, uint8_t *buf, size_t cap, size_t *out_len) {
    MockFs *m = (MockFs *)ctx;
    if (!m->exists[w]) return 1;
    size_t n = m->len[w];
    if (n > cap) n = cap;
    memcpy(buf, m->data[w], n);
    *out_len = m->len[w];
    return 0;
}

static int mock_write(void *ctx, Npu10CfgFile w, const uint8_t *buf, size_t len) {
    MockFs *m = (MockFs *)ctx;
    if (m->fail_write_which == (int)w) return -1;
    if (len > sizeof(m->data[w])) return -2;
    size_t actual = (m->truncate_write && len > m->truncate_len) ? m->truncate_len : len;
    memcpy(m->data[w], buf, actual);
    if (m->corrupt_readback_which[w] && actual > 16) m->data[w][16] ^= 0x01u;
    m->len[w] = actual;
    m->exists[w] = true;
    return 0;
}

static int mock_remove(void *ctx, Npu10CfgFile w) {
    MockFs *m = (MockFs *)ctx;
    if (m->fail_remove_which == (int)w) return -1;
    m->exists[w] = false;
    m->len[w] = 0;
    return 0;
}

static void build_synthetic_zsp2(uint8_t *out, uint16_t mid, uint32_t param_len,
                                 uint32_t id_crc, const char *en, uint16_t fill_fp16) {
    memset(out, 0, NPU10_ZSP2_HDR_BYTES + param_len);
    memcpy(out, "ZSP2", 4);
    wr_le32(out + 4, ((uint32_t)mid << 16) | 2u);
    wr_le32(out + 8, param_len);
    for (uint32_t i = 0; i < param_len; i += 2u) {
        wr_le16(out + NPU10_ZSP2_HDR_BYTES + i, fill_fp16);
    }
    wr_le32(out + 12, npu10_crc32(out + NPU10_ZSP2_HDR_BYTES, param_len));
    wr_le32(out + 16, id_crc);
    out[20] = 3u;
    for (size_t i = 0; en[i] && i < 11u; ++i) {
        wr_le16(out + 28 + 2 * i, (uint16_t)(unsigned char)en[i]);
    }
    wr_le32(out + 252, npu10_crc32(out, 252));
}

static void test_slot_table_and_real_vectors(const char *p0_path, const char *v2_path) {
    printf("[1] Slot table geometry & Z5II C 1.20 stock PCNNP vectors...\n");
    uint64_t expected_off = 0u;
    for (unsigned i = 0; i < NPU10_SLOT_COUNT; ++i) {
        const Npu10SlotDesc *d = npu10_get_slot(i);
        CHECK(d != NULL, "slot desc null");
        CHECK(d->dram_offset == expected_off, "contiguous DRAM offset");
        expected_off += d->window_bytes;
        uint8_t *blob = read_slice(p0_path, d->rom_va - 0x40000000u, d->total_len);
        CHECK(blob != NULL, "read stock P0 slot slice");
        if (blob) {
            uint32_t crc = npu10_crc32(blob + d->hdr_size, d->payload_len);
            CHECK(crc == d->stock_payload_crc32, "stock slot CRC32 mismatch");
            Npu10ValidationReport rep;
            Npu10Status st = npu10_validate_container(blob, d->total_len, (int)i, &rep);
            CHECK(st == NPU10_OK, "stock PCNNP failed validation");
            CHECK(rep.z5ii_slot == i && rep.model_id == d->model_id, "stock slot/mid mismatch");
            if (d->has_sb_validator) {
                CHECK(rep.conv_blocks == d->conv_blocks, "stock conv block count mismatch");
            }
            /* Check auto-map too! */
            Npu10ValidationReport rep_auto;
            CHECK(npu10_validate_container(blob, d->total_len, -1, &rep_auto) == NPU10_OK,
                  "stock PCNNP auto-map failed");
            CHECK(rep_auto.z5ii_slot == i, "stock PCNNP auto-map wrong slot");
            /* Negative: wrong expected slot */
            unsigned wrong = (i + 1u) % NPU10_SLOT_COUNT;
            CHECK(npu10_validate_container(blob, d->total_len, (int)wrong, &rep) != NPU10_OK,
                  "stock PCNNP accepted wrong slot");
            /* Negative: non-zero padding byte */
            if (d->total_len > d->hdr_size + d->payload_len) {
                blob[d->hdr_size + d->payload_len] = 0xAAu;
                CHECK(npu10_validate_container(blob, d->total_len, (int)i, &rep) == NPU10_ERR_PAD,
                      "non-zero align pad not rejected");
            }
            free(blob);
        }
    }
    CHECK(expected_off == NPU10_WINDOW_TOTAL, "total window == 0x860000");

    /* Real FurryKON-744 v2 binary (1,543,790 B, Z8M1 v1, slot=0, tag=4, hdr=0xB0)! */
    printf("[2] Real PCNNP744_V2_SWA_HBAL.BIN (Z8M1 v1 slot=0, tag=4 -> Z5II Slot 8)...\n");
    size_t v2_len = 0;
    uint8_t *v2 = read_entire(v2_path, &v2_len);
    CHECK(v2 != NULL && v2_len == 1543790u, "read real v2 binary");
    if (v2) {
        Npu10ValidationReport rep;
        Npu10Status st = npu10_validate_container(v2, v2_len, -1, &rep);
        CHECK(st == NPU10_OK, "real v2 failed auto-map validation");
        CHECK(rep.format == NPU10_FMT_Z8M1, "v2 format Z8M1");
        CHECK(rep.z5ii_slot == 8u && rep.model_id == 744u, "v2 maps to Z5II Slot 8 (744)");
        CHECK(rep.src_slot == 0u && rep.src_tag == 4u, "v2 header slot=0, tag=4");
        CHECK(rep.hdr_size == 0xB0u && rep.payload_len == 1543726u, "v2 hdr=0xB0, pl=1543726");
        CHECK(rep.conv_blocks == 2941u, "v2 conv_blocks == 2941");
        CHECK(rep.nan_count == 0u && rep.inf_count == 0u && rep.subnormal_count == 0u,
              "v2 FP16 clean");
        CHECK(rep.payload_crc32 == 0xB3F83E64u, "v2 payload CRC32");

        /* Plan staging inside R284 3.17 MiB cave with 0 B Pool 0! */
        Npu10StagePlan sp;
        CHECK(npu10_plan_stage(rep.z5ii_slot, rep.payload_len, false, &sp) == NPU10_OK,
              "stage plan for Slot 8");
        CHECK(sp.cave_base == NPU10_CAVE_BASE && sp.pool0_bytes_used == 0u,
              "stage uses cave with 0 B Pool 0");
        CHECK(sp.stage_bytes <= NPU10_STAGE_BUDGET, "stage fits 1600 KiB budget");
        /* Rank table disallowed on non-754 slot */
        CHECK(npu10_plan_stage(8u, rep.payload_len, true, &sp) == NPU10_ERR_POLICY,
              "rank disallowed on Slot 8");
        CHECK(npu10_plan_stage(9u, 1540550u, true, &sp) == NPU10_OK &&
              sp.stage_bytes <= NPU10_STAGE_BUDGET && sp.pool0_bytes_used == 0u,
              "Slot 9 + rank fits cave budget");

        /* Explicit slot check: accept 8, reject 9! */
        CHECK(npu10_validate_container(v2, v2_len, 8, &rep) == NPU10_OK, "v2 explicit slot 8");
        CHECK(npu10_validate_container(v2, v2_len, 9, &rep) == NPU10_ERR_SLOT, "v2 reject slot 9");

        /* Negative vector: corrupted header CRC32 */
        v2[40] ^= 0x55u;
        CHECK(npu10_validate_container(v2, v2_len, 8, &rep) == NPU10_ERR_HDR_CRC, "bad hdr CRC");
        v2[40] ^= 0x55u;

        /* Negative vector: corrupted payload byte (CRC32 mismatch) */
        v2[1000] ^= 0x01u;
        CHECK(npu10_validate_container(v2, v2_len, 8, &rep) == NPU10_ERR_PAYLOAD_CRC, "bad payload CRC");
        v2[1000] ^= 0x01u;

        /* Negative vector: truncated file */
        CHECK(npu10_validate_container(v2, v2_len - 2u, 8, &rep) == NPU10_ERR_SIZE, "truncated v2");

        /* Negative vector: wrong tag (tag=754 inside 1,543,726 B Bird payload) */
        uint8_t *bad = (uint8_t *)malloc(v2_len);
        CHECK(bad != NULL, "alloc bad");
        if (bad) {
            memcpy(bad, v2, v2_len);
            wr_le32(bad + 32, 754u);
            wr_le32(bad + 60, npu10_crc32(bad, 60));
            CHECK(npu10_validate_container(bad, v2_len, -1, &rep) == NPU10_ERR_SIZE, "wrong tag 754 vs 744 size");
            /* slot=9 with tag=4 -> cross-wired tag error */
            wr_le32(bad + 8, 9u);
            wr_le32(bad + 32, 4u);
            wr_le32(bad + 60, npu10_crc32(bad, 60));
            CHECK(npu10_validate_container(bad, v2_len, -1, &rep) == NPU10_ERR_TAG, "slot=9 tag=4 rejected");
            /* slot=8 with tag=754 -> cross-wired tag error */
            wr_le32(bad + 8, 8u);
            wr_le32(bad + 32, 754u);
            wr_le32(bad + 60, npu10_crc32(bad, 60));
            CHECK(npu10_validate_container(bad, v2_len, -1, &rep) == NPU10_ERR_TAG, "slot=8 tag=754 rejected");

            /* Negative FP16 vectors: find first conv block coeff (after 0xA000..0xA500 + 6 B). */
            size_t fp_pos = 0;
            for (size_t p = 64u; p + 8u < v2_len; p += 2u) {
                uint16_t op = (uint16_t)v2[p] | ((uint16_t)v2[p + 1] << 8);
                if (op >= 0xA000u && op <= 0xA500u && (op & 0xFFu) == 0u) {
                    fp_pos = p + 6u;
                    break;
                }
            }
            CHECK(fp_pos > 64u, "located real conv FP16 word");
            const uint16_t bad_fp16s[] = {0x7E00u, 0xFC01u, 0x7C00u, 0xFC00u, 0x0001u, 0x83FFu};
            for (size_t k = 0; k < sizeof(bad_fp16s) / sizeof(bad_fp16s[0]); ++k) {
                memcpy(bad, v2, v2_len);
                wr_le16(bad + fp_pos, bad_fp16s[k]);
                wr_le32(bad + 20, npu10_crc32(bad + 64u, 1543726u));
                wr_le32(bad + 60, npu10_crc32(bad, 60));
                Npu10Status fst = npu10_validate_container(bad, v2_len, 8, &rep);
                CHECK(fst == NPU10_ERR_FP16, "bad FP16 (NaN/Inf/subnormal) rejected");
                if (k < 2) CHECK(rep.nan_count == 1u, "NaN counted");
                else if (k < 4) CHECK(rep.inf_count == 1u, "Inf counted");
                else CHECK(rep.subnormal_count == 1u, "subnormal counted");
            }

            /* Negative opcode vector: inject 0x8000 right at payload start */
            memcpy(bad, v2, v2_len);
            wr_le16(bad + 64u, 0x8000u);
            wr_le32(bad + 20, npu10_crc32(bad + 64u, 1543726u));
            wr_le32(bad + 60, npu10_crc32(bad, 60));
            CHECK(npu10_validate_container(bad, v2_len, 8, &rep) == NPU10_ERR_OPCODE, "0x8000 opcode rejected");

            /* Positive straight-barrel Z8M1 (flags=1) with Slot 9 header.
             * Minimal valid stream: 4080, 4c10 0010, a000 0000 0000 + 512B 0x3C00, 0000. */
            uint8_t sb2[64u + 526u];
            memset(sb2, 0, sizeof(sb2));
            memcpy(sb2, "Z8M1", 4);
            wr_le32(sb2 + 4, 1u);
            wr_le32(sb2 + 8, 0u);
            wr_le32(sb2 + 12, NPU10_Z8_FLAG_SB);
            wr_le32(sb2 + 16, 526u);
            wr_le32(sb2 + 28, 0xB0u);
            wr_le32(sb2 + 32, 754u);
            uint8_t *pl = sb2 + 64u;
            wr_le16(pl + 0, 0x4080u);
            wr_le16(pl + 2, 0x4C10u);
            wr_le16(pl + 4, 0x0010u);
            wr_le16(pl + 6, 0xA000u);
            for (unsigned w = 0; w < 256u; ++w) wr_le16(pl + 12u + 2u * w, 0x3C00u); /* 1.0 in FP16 */
            wr_le16(pl + 524u, 0x0000u);
            wr_le32(sb2 + 20, npu10_crc32(pl, 526u));
            wr_le32(sb2 + 60, npu10_crc32(sb2, 60));
            CHECK(npu10_validate_container(sb2, sizeof(sb2), 9, &rep) == NPU10_OK, "valid SB Z8M1 Slot 9");
            CHECK(rep.z5ii_slot == 9u && rep.flags == NPU10_Z8_FLAG_SB && rep.conv_blocks == 1u,
                  "SB Z8M1 metadata");

            /* Rebuild PCNNP header test using stock Slot 8 header */
            uint8_t *s8_hdr = read_slice(p0_path, 0x2350000u, 0xB0u);
            uint8_t out_hdr[0xB0u];
            CHECK(s8_hdr != NULL, "read s8 hdr");
            if (s8_hdr) {
                CHECK(npu10_build_pcnnp_hdr(npu10_get_slot(8), s8_hdr, 0xB0u, 1543726u, out_hdr, sizeof(out_hdr)) == NPU10_OK,
                      "build PCNNP hdr s8");
                CHECK(memcmp(s8_hdr, out_hdr, 0xB0u) == 0, "rebuilt s8 hdr matches stock byte-for-byte");
                CHECK(npu10_build_pcnnp_hdr(npu10_get_slot(8), s8_hdr, 0xB0u, 0x180000u, out_hdr, sizeof(out_hdr)) == NPU10_ERR_OVERFLOW,
                      "overflow hdr rejected");
                free(s8_hdr);
            }
            free(bad);
        }
        free(v2);
    }

    /* ZSP2 v2 positive & negative tests */
    printf("[3] ZSP2 v2 header/CRC/text/FP16 validation...\n");
    uint8_t zsp[NPU10_ZSP2_HDR_BYTES + 64u];
    build_synthetic_zsp2(zsp, 744u, 64u, 0x12345678u, "FK744", 0x3C00u);
    Npu10ValidationReport zrep;
    CHECK(npu10_validate_container(zsp, sizeof(zsp), 8, &zrep) == NPU10_OK, "valid ZSP2 744");
    CHECK(zrep.format == NPU10_FMT_ZSP2 && zrep.z5ii_slot == 8u && zrep.is_param_only == 1u, "ZSP2 metadata");
    CHECK(npu10_validate_container(zsp, sizeof(zsp), 9, &zrep) == NPU10_ERR_SLOT, "ZSP2 744 rejected on slot 9");
    /* Bad bidi text character */
    wr_le16(zsp + 28, 0x202Eu);
    wr_le32(zsp + 252, npu10_crc32(zsp, 252));
    CHECK(npu10_validate_container(zsp, sizeof(zsp), 8, &zrep) == NPU10_ERR_TEXT, "ZSP2 bidi rejected");
    /* NaN in ZSP2 param stream */
    build_synthetic_zsp2(zsp, 744u, 64u, 0x12345678u, "FK744", 0x7E00u);
    CHECK(npu10_validate_container(zsp, sizeof(zsp), 8, &zrep) == NPU10_ERR_FP16, "ZSP2 NaN rejected");
    /* Wrong 754 compact size */
    build_synthetic_zsp2(zsp, 754u, 64u, 0x12345678u, "FK754", 0x3C00u);
    CHECK(npu10_validate_container(zsp, sizeof(zsp), 9, &zrep) == NPU10_ERR_SIZE, "ZSP2 754 short size rejected");
}

static void test_dual_copy_cfg_and_cid(void) {
    printf("[4] Zero-SNOR dual-copy SD cfg (NPU0/NPU1/.NEW) & 128-bit SD CID binding...\n");
    MockFs fs;
    mock_reset(&fs);
    Npu10CfgIo io = { &fs, mock_read, mock_write, mock_remove };

    Npu10Cfg cfg;
    CHECK(npu10_cfg_load(&io, &cfg) == NPU10_CFG_ABSENT, "empty card returns ABSENT");

    /* Normalize Slot 1 vs Slot 2 DRAM CID bytes into identical 16-byte canonical CID! */
    const uint8_t s1_dram[16] = {0x03,0x53,0x44,0x53,0x43,0x36,0x34,0x47,0x80,0x11,0x22,0x33,0x44,0x01,0x99,0x01};
    const uint8_t s2_dram[16] = {0x99,0x01,0x44,0x33,0x22,0x11,0x80,0x47,0x34,0x36,0x43,0x53,0x44,0x53,0x03,0x00};
    uint8_t cid_a[16], cid_b[16], cid_bad[16];
    npu10_cid_from_slot1_dram(s1_dram, cid_a);
    npu10_cid_from_slot2_dram(s2_dram, cid_b);
    CHECK(npu10_equal(cid_a, cid_b, 16), "Slot 1 & Slot 2 CID normalization matches");
    memcpy(cid_bad, cid_a, 16);
    cid_bad[7] ^= 0x01u; /* 1-bit flip */

    npu10_cfg_init(&cfg);
    CHECK(npu10_cfg_bind_slot(&cfg, 8, NPU10_FMT_Z8M1, 4u, 0xB3F83E64u, 1543726u, cid_a, "FK744V2.BIN", true) == NPU10_CFG_OK,
          "bind slot 8");
    CHECK(npu10_cfg_bind_slot(&cfg, 9, NPU10_FMT_ZSP2, 754u, 0xEEDC884Bu, 1506336u, cid_b, "FK754.ZSP", true) == NPU10_CFG_OK,
          "bind slot 9");
    CHECK(npu10_cfg_bind_slot(&cfg, 8, NPU10_FMT_Z8M1, 4u, 0x11111111u, 100u, cid_a, "LONGFILENAME.BIN", true) == NPU10_CFG_BAD_ARG,
          "reject non-8.3 filename");
    CHECK(npu10_cfg_save(&io, &cfg) == NPU10_CFG_OK, "save gen=1");
    CHECK(cfg.generation == 1u && cfg.last_copy == 0u, "gen=1 wrote COPY0");
    CHECK(fs.exists[NPU10_FILE_COPY0] && !fs.exists[NPU10_FILE_NEW], "NEW cleaned after save");

    /* Save gen=2 -> must write COPY1 leaving COPY0 untouched! */
    CHECK(npu10_cfg_set_master(&io, &cfg, false) == NPU10_CFG_OK, "master OFF save gen=2");
    CHECK(cfg.generation == 2u && cfg.last_copy == 1u, "gen=2 wrote COPY1");
    CHECK(fs.exists[NPU10_FILE_COPY0] && fs.exists[NPU10_FILE_COPY1], "both copies exist");

    /* Reload: master OFF, both remembered slots STILL intact, runnable==false! */
    Npu10Cfg loaded;
    CHECK(npu10_cfg_load(&io, &loaded) == NPU10_CFG_OK, "load gen=2");
    CHECK(loaded.generation == 2u && loaded.master_enable == 0u, "master OFF persisted");
    CHECK(loaded.slots[8].enabled == 1u && loaded.slots[8].expected_crc32 == 0xB3F83E64u, "slot 8 remembered");
    CHECK(loaded.slots[9].enabled == 1u && loaded.slots[9].expected_crc32 == 0xEEDC884Bu, "slot 9 remembered");
    CHECK(!npu10_cfg_slot_runnable(&loaded, 8, cid_a, 0xB3F83E64u, 1543726u), "master OFF blocks run");

    /* Master back ON -> gen=3 overwrites older COPY0! */
    CHECK(npu10_cfg_set_master(&io, &loaded, true) == NPU10_CFG_OK, "master ON gen=3");
    CHECK(loaded.generation == 3u && loaded.last_copy == 0u, "gen=3 overwrote older COPY0");
    CHECK(npu10_cfg_slot_runnable(&loaded, 8, cid_a, 0xB3F83E64u, 1543726u), "matching CID+CRC runs");
    CHECK(!npu10_cfg_slot_runnable(&loaded, 8, cid_bad, 0xB3F83E64u, 1543726u), "1-bit CID mismatch blocked");
    CHECK(!npu10_cfg_slot_runnable(&loaded, 8, cid_a, 0xB3F83E65u, 1543726u), "CRC mismatch blocked");
    CHECK(!npu10_cfg_slot_runnable(&loaded, 8, cid_a, 0xB3F83E64u, 1543724u), "length mismatch blocked");

    /* Power-loss simulation 1: valid newer .NEW left behind before commit -> RECOVERED_NEW! */
    Npu10Cfg next = loaded;
    next.generation = 4u;
    next.slots[8].expected_crc32 = 0xDEADBEEFu;
    uint8_t wire_new[NPU10_CFG_WIRE_BYTES];
    CHECK(npu10_cfg_encode(&next, wire_new) == NPU10_CFG_OK, "encode gen=4 NEW");
    memcpy(fs.data[NPU10_FILE_NEW], wire_new, NPU10_CFG_WIRE_BYTES);
    fs.len[NPU10_FILE_NEW] = NPU10_CFG_WIRE_BYTES;
    fs.exists[NPU10_FILE_NEW] = true;
    CHECK(npu10_cfg_load(&io, &loaded) == NPU10_CFG_RECOVERED_NEW, "recover valid newer NEW");
    CHECK(loaded.generation == 4u && loaded.slots[8].expected_crc32 == 0xDEADBEEFu, "recovered gen=4 state");
    CHECK(!fs.exists[NPU10_FILE_NEW], "recovered NEW deleted");

    /* Power-loss simulation 2: truncated/corrupt .NEW -> DROPPED_BAD_NEW, gen=4 intact! */
    memcpy(fs.data[NPU10_FILE_NEW], wire_new, 123u);
    fs.len[NPU10_FILE_NEW] = 123u;
    fs.exists[NPU10_FILE_NEW] = true;
    CHECK(npu10_cfg_load(&io, &loaded) == NPU10_CFG_DROPPED_BAD_NEW, "drop torn NEW");
    CHECK(loaded.generation == 4u && !fs.exists[NPU10_FILE_NEW], "kept gen=4, removed torn NEW");

    /* Power-loss simulation 3: corrupt COPY0 (gen=3), COPY1 (gen=4) survives! */
    fs.data[NPU10_FILE_COPY0][100] ^= 0xFFu;
    CHECK(npu10_cfg_load(&io, &loaded) == NPU10_CFG_OK && loaded.generation == 4u, "fallback to valid COPY1");

    /* Corrupt BOTH copies -> CORRUPT! */
    fs.data[NPU10_FILE_COPY1][100] ^= 0xFFu;
    CHECK(npu10_cfg_load(&io, &loaded) == NPU10_CFG_CORRUPT, "both corrupt -> CORRUPT");

    /* Readback mismatch failure during save returns READBACK_ERR! */
    mock_reset(&fs);
    npu10_cfg_init(&cfg);
    CHECK(npu10_cfg_bind_slot(&cfg, 8, NPU10_FMT_Z8M1, 4u, 0xB3F83E64u, 1543726u, cid_a, "FK744V2.BIN", true) == NPU10_CFG_OK, "rebind");
    fs.corrupt_readback_which[NPU10_FILE_NEW] = true;
    CHECK(npu10_cfg_save(&io, &cfg) == NPU10_CFG_READBACK_ERR, "readback mismatch caught");
    CHECK(cfg.generation == 0u, "failed save did not advance caller gen");
}

int main(int argc, char **argv) {
    const char *p0_path = argc > 1 ? argv[1] : getenv("Z5II_P0");
    const char *v2_path = argc > 2 ? argv[2] : getenv("FK_744_BIN");
    if (!p0_path || !v2_path) {
        fprintf(stderr, "Usage: %s <z5ii_c120_nor.bin> <PCNNP744_V2.BIN> (or set Z5II_P0 and FK_744_BIN)\n", argv[0]);
        return 2;
    }

    test_slot_table_and_real_vectors(p0_path, v2_path);
    test_dual_copy_cfg_and_cid();

    if (g_fails == 0) {
        printf("ALL NPU10 TESTS PASSED (0 failures)\n");
        return 0;
    }
    fprintf(stderr, "TOTAL FAILURES: %d\n", g_fails);
    return 1;
}
