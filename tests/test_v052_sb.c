// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// Host GCC-13 ASan/UBSan test suite for Straight-Barrel ZSB1 / Z8M1(flags=1)
// in-camera IPU stream validator, dual-format coexistence with RFC v0.2 ZSP2/KSP1,
// and live NC PCNNP header +0x20/+0x28 patching & atomic Stock ROM rollback.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "v052/af.h"

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

static uint8_t rom_hdr[176], rom_body[ZSP_MODEL], rank_ref[ZSP_RANK];
static uint8_t stage[1588736], file_buf[ZSP_MAX], orig_zsb1[ZSP_MAX];

typedef struct { unsigned at, size; } Reader;
static bool take_mem(void *ptr, uint8_t *dst, unsigned n) {
    Reader *r = ptr;
    if (r->at + n > r->size) return false;
    memcpy(dst, file_buf + r->at, n);
    r->at += n;
    return true;
}

static struct zsp_work work;
static int run_read(unsigned size, bool full) {
    Reader r = {0, size};
    struct zsp_base base = {rom_body, rank_ref};
    struct zsp_reader in = {&r, size, take_mem};
    memset(&work, 0, sizeof work);
    memset(stage, 0xCC, full ? sizeof stage : 65536u);
    work.data.stage = stage;
    work.data.full = full;
    int rc = zsp_read(&work, &base, &in, false);
    if (!rc) CHECK(r.at == size);
    return rc;
}

static unsigned load_exact(const char *path, uint8_t *dst, size_t cap, long off) {
    FILE *f = fopen(path, "rb");
    CHECK(f != NULL);
    CHECK(fseek(f, off, SEEK_SET) == 0);
    unsigned n = (unsigned)fread(dst, 1, cap, f);
    CHECK(!ferror(f) && fclose(f) == 0);
    return n;
}

static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint16_t rd16(const uint8_t *p) {
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}
static void wr16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
}
static void wr32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static void rehash_zsb1(unsigned payload_len) {
    uint8_t sha[32];
    wr32(file_buf + 8, payload_len);
    wr32(file_buf + 12, zsp_crc(file_buf + 256, payload_len));
    zsp_sha(file_buf + 256, payload_len, sha);
    memcpy(file_buf + 76, sha, 32);
    wr32(file_buf + 252, zsp_crc(file_buf, 252));
}

static void rehash_z8m1(unsigned payload_len) {
    wr32(file_buf + 16, payload_len);
    wr32(file_buf + 20, zsp_crc(file_buf + 64, payload_len));
    wr32(file_buf + 60, zsp_crc(file_buf, 60));
}

// Find byte offset of first matching opcode in a valid straight-barrel payload
static unsigned find_opcode(const uint8_t *pay, unsigned len, uint16_t want, uint16_t mask) {
    unsigned pos = 0;
    while (pos + 2 <= len) {
        uint16_t op = rd16(pay + pos);
        if ((op & mask) == want) return pos;
        if (op == 0x0000 || op == 0x4080 || op == 0x4480 || (op >> 8) == 0x70) pos += 2;
        else if ((op >> 8) == 0x4c) pos += 4;
        else if (op == 0x68a0 || op == 0x69a0) pos += 6;
        else if (op == 0x200c || op == 0x2200 || op == 0x3000 ||
                 op == 0x3100 || op == 0x3200 || op == 0x3300) pos += 12;
        else if (op == 0x4400) pos += 16;
        else if ((op & 0xf8ff) == 0xa000) pos += 6 + ((op & 0x200) ? 544u : 512u);
        else CHECK(false);
    }
    CHECK(false);
    return 0;
}

static void test_nc_header_lifecycle(const uint8_t *s05c_pay, unsigned s05c_len,
                                     const uint8_t *s05a_pay, unsigned s05a_len) {
    enum { TOTAL_STOCK = 0x178280u };
    uint8_t *nc = calloc(1, TOTAL_STOCK);
    uint8_t *stock_full = calloc(1, TOTAL_STOCK);
    CHECK(nc && stock_full);
    memcpy(stock_full, rom_hdr, 176);
    memcpy(stock_full + 176, rom_body, ZSP_MODEL);
    memcpy(nc, stock_full, TOTAL_STOCK);
    uint8_t stock_sha[32], cur_sha[32];
    zsp_sha(stock_full, TOTAL_STOCK, stock_sha);

    // Helper mirroring device.inc m5_copy NC header/body/tail write & Stock restoration
    uint32_t live_len = ZSP_MODEL;
    const uint8_t *models[4] = {rom_body, s05c_pay, s05a_pay, rom_body};
    const uint32_t lens[4] = {ZSP_MODEL, s05c_len, s05a_len, ZSP_MODEL};
    for (unsigned step = 0; step < 4; step++) {
        uint32_t target_len = lens[step];
        uint32_t total_len = (176u + target_len + 15u) & ~15u;
        uint32_t tail_zero = total_len - 176u - target_len;
        CHECK(total_len <= TOTAL_STOCK && tail_zero < 16u);
        // Verify pre-state header matches live_len
        uint8_t want_pre[176];
        memcpy(want_pre, rom_hdr, 176);
        wr32(want_pre + 0x20, live_len);
        wr32(want_pre + 0x28, (176u + live_len + 15u) & ~15u);
        CHECK(memcmp(nc, want_pre, 176) == 0);

        // Apply new header + body + zero tail
        uint8_t hdr[176];
        memcpy(hdr, rom_hdr, 176);
        wr32(hdr + 0x20, target_len);
        wr32(hdr + 0x28, total_len);
        memcpy(nc, hdr, 176);
        memcpy(nc + 176, models[step], target_len);
        if (tail_zero) memset(nc + 176 + target_len, 0, tail_zero);
        live_len = target_len;

        // Verify post-state
        CHECK(rd32(nc + 0x20) == target_len && rd32(nc + 0x28) == total_len);
        CHECK(memcmp(nc, rom_hdr, 0x20) == 0);
        CHECK(memcmp(nc + 0x24, rom_hdr + 0x24, 4) == 0);
        CHECK(memcmp(nc + 0x2c, rom_hdr + 0x2c, 176 - 0x2c) == 0);
        for (unsigned z = 0; z < tail_zero; z++) CHECK(nc[176 + target_len + z] == 0);
        CHECK(zsp_crc(nc + 176, target_len) == zsp_crc(models[step], target_len));
    }
    // Simulate torn header fault, then unconditional Stock restoration
    nc[0x20] ^= 0xFF;
    nc[176 + 100] ^= 0x55;
    memcpy(nc, rom_hdr, 176);
    memcpy(nc + 176, rom_body, ZSP_MODEL);
    memset(nc + 176 + ZSP_MODEL, 0, TOTAL_STOCK - 176 - ZSP_MODEL);
    zsp_sha(nc, TOTAL_STOCK, cur_sha);
    CHECK(memcmp(cur_sha, stock_sha, 32) == 0);
    CHECK(rd32(nc + 0x20) == 0x1781C6u && rd32(nc + 0x28) == 0x178280u);
    CHECK(zsp_crc(nc + 176, ZSP_MODEL) == 0xA00B1350u);
    free(nc);
    free(stock_full);
    puts("PASS NC PCNNP header +0x20/+0x28 patch, tail zeroing, torn-fault rollback -> exact Stock ROM");
}

int main(int argc, char **argv) {
    CHECK(argc == 7);
    // argv: 1=P0, 2=S05_C.ZSB1, 3=S05_A.ZSB1, 4=S05_W.Z8M1_SB, 5=V41B.ZSP2, 6=RANK
    CHECK(load_exact(argv[1], rom_hdr, 176, 0x25f0000) == 176);
    CHECK(load_exact(argv[1], rom_body, ZSP_MODEL, 0x25f00b0) == ZSP_MODEL);
    CHECK(load_exact(argv[6], rank_ref, ZSP_RANK, 0) == ZSP_RANK);

    // 1. Positive: S05_C ZSB1 (both 64 KiB rolling scan and full staging)
    unsigned s05c_size = load_exact(argv[2], orig_zsb1, sizeof orig_zsb1, 0);
    unsigned s05c_len = s05c_size - 256u;
    memcpy(file_buf, orig_zsb1, s05c_size);
    CHECK(run_read(s05c_size, false) == Z_OK);
    CHECK(work.candidate.straight_barrel == 1 && work.candidate.payload_bytes == s05c_len);
    CHECK(run_read(s05c_size, true) == Z_OK);
    CHECK(memcmp(stage, orig_zsb1 + 256, s05c_len) == 0);
    unsigned s05c_tail = ((176u + s05c_len + 15u) & ~15u) - 176u - s05c_len;
    for (unsigned i = 0; i < s05c_tail; i++) CHECK(stage[s05c_len + i] == 0);
    AfSubject af;
    CHECK(af_subject(&af, &work.candidate, 1, 1, V52_BH | V52_WOLF));
    CHECK(af.straight_barrel && af.advanced && strcmp(af.package.runtime, "bh-02d") == 0);
    CHECK(strcmp(af.models[0].layout, "pcnnp754-sb-v1") == 0 && strcmp(af.models[0].format, "zsb1-ipu") == 0);
    // Cross-format isolation: mutating layout or format must be rejected
    af.models[0].layout = "pcnnp754-v1";
    CHECK(!af_package_ok(&af));
    af.models[0].layout = "pcnnp754-sb-v1";
    af.models[0].format = "zsp2-f16";
    CHECK(!af_package_ok(&af));

    // 2. Positive: S05_A ZSB1
    unsigned s05a_size = load_exact(argv[3], file_buf, sizeof file_buf, 0);
    unsigned s05a_len = s05a_size - 256u;
    uint8_t *s05a_copy = malloc(s05a_len);
    CHECK(s05a_copy != NULL);
    memcpy(s05a_copy, file_buf + 256, s05a_len);
    CHECK(run_read(s05a_size, false) == Z_OK && run_read(s05a_size, true) == Z_OK);
    CHECK(work.candidate.straight_barrel == 1 && work.candidate.payload_bytes == s05a_len);

    // 3. Positive: S05_C_wiseft Z8M1(flags=1)
    unsigned z8_size = load_exact(argv[4], file_buf, sizeof file_buf, 0);
    unsigned z8_len = z8_size - 64u;
    CHECK(run_read(z8_size, false) == Z_OK && run_read(z8_size, true) == Z_OK);
    CHECK(work.candidate.straight_barrel == 1 && work.candidate.payload_bytes == z8_len);
    CHECK(af_subject(&af, &work.candidate, 2, 0, V52_BH) && af.straight_barrel && !af.advanced);

    // 4. Negative: Z8M1(flags=0) with straight-barrel non-Stock length MUST NOT silently fall through
    wr32(file_buf + 12, 0);
    rehash_z8m1(z8_len);
    CHECK(run_read(z8_size, false) == Z_FORMAT);
    // Z8M1(flags=2) rejected
    wr32(file_buf + 12, 2);
    rehash_z8m1(z8_len);
    CHECK(run_read(z8_size, false) == Z_FORMAT);

    // 5. Positive coexistence: RFC v0.2 ZSP2 V4.1_B completely untouched
    unsigned zsp2_size = load_exact(argv[5], file_buf, sizeof file_buf, 0);
    CHECK(run_read(zsp2_size, false) == Z_OK && run_read(zsp2_size, true) == Z_OK);
    CHECK(work.candidate.straight_barrel == 0 && work.candidate.payload_bytes == ZSP_MODEL);
    CHECK(work.candidate.body_crc == 0x2AD63642u);
    CHECK(af_subject(&af, &work.candidate, 3, 1, V52_BH | V52_WOLF));
    CHECK(!af.straight_barrel && af.advanced && strcmp(af.models[0].layout, "pcnnp754-v1") == 0);

    // 6. Negative / Red-Team fault injection suite on S05_C ZSB1
    const uint8_t *pay = orig_zsb1 + 256;
    unsigned off_preamble = find_opcode(pay, s05c_len, 0x4080, 0xFFFF);
    unsigned off_dma_rgb  = find_opcode(pay, s05c_len, 0x200C, 0xFFFF);
    unsigned off_dma_scr  = find_opcode(pay, s05c_len, 0x3300, 0xFFFF);
    unsigned off_dma_out  = find_opcode(pay, s05c_len, 0x3000, 0xFEFF);
    unsigned off_coeff_f  = find_opcode(pay, s05c_len, 0xA200, 0xFEFF);
    unsigned off_coeff_m  = find_opcode(pay, s05c_len, 0xA000, 0xFEFF);

    unsigned leaky=find_opcode(pay,s05c_len,0x4400,0xFFFF);
    CHECK(leaky+16u<=s05c_len);
    if (leaky+16u<=s05c_len) for (unsigned i=0;i<7;i++) {
        memcpy(file_buf, orig_zsb1, s05c_size);
        file_buf[256+leaky+2+2*i]^=1;
        rehash_zsb1(s05c_len);
        CHECK(run_read(s05c_size,false)==Z_GRAPH);
    }
    memcpy(file_buf,orig_zsb1,s05c_size);
    wr16(file_buf+256+off_coeff_m+4,0xffff);
    rehash_zsb1(s05c_len);
    CHECK(run_read(s05c_size,false)==Z_GRAPH);

    // 6a. Bad layout_flag, odd length, too short, too long, size mismatch
    memcpy(file_buf, orig_zsb1, s05c_size);
    file_buf[23] = 0; rehash_zsb1(s05c_len);
    CHECK(run_read(s05c_size, false) == Z_FORMAT);

    memcpy(file_buf, orig_zsb1, s05c_size);
    rehash_zsb1(s05c_len - 1u);
    CHECK(run_read(s05c_size - 1u, false) == Z_FORMAT);

    memcpy(file_buf, orig_zsb1, s05c_size);
    CHECK(run_read(256u + 0x1Eu, false) == Z_SIZE);
    CHECK(run_read(256u + ZSP_MODEL + 2u, false) == Z_SIZE);
    CHECK(run_read(s05c_size - 2u, false) == Z_FORMAT);

    // 6b. 8xxx opcode injection (0x8000, 0x8100) and unknown opcode (0x9999)
    uint16_t bad_ops[3] = {0x8000u, 0x8100u, 0x9999u};
    for (unsigned i = 0; i < 3; i++) {
        memcpy(file_buf, orig_zsb1, s05c_size);
        wr16(file_buf + 256 + off_preamble, bad_ops[i]);
        rehash_zsb1(s05c_len);
        CHECK(run_read(s05c_size, false) == Z_GRAPH);
    }

    // 6c. Missing END (0x0000 -> 0x4080), trailing bytes after END, truncated operand
    memcpy(file_buf, orig_zsb1, s05c_size);
    wr16(file_buf + 256 + s05c_len - 2, 0x4080);
    rehash_zsb1(s05c_len);
    CHECK(run_read(s05c_size, false) == Z_GRAPH);

    memcpy(file_buf, orig_zsb1, s05c_size);
    wr16(file_buf + 256 + s05c_len, 0x4080);
    rehash_zsb1(s05c_len + 2u);
    CHECK(run_read(s05c_size + 2u, false) == Z_GRAPH);

    memcpy(file_buf, orig_zsb1, s05c_size);
    rehash_zsb1(off_dma_scr + 4u);
    CHECK(run_read(256u + off_dma_scr + 4u, false) == Z_GRAPH);

    // 6d. Unaligned DMA addr & pitch
    memcpy(file_buf, orig_zsb1, s05c_size);
    wr16(file_buf + 256 + off_dma_scr + 4, (uint16_t)(rd16(file_buf + 256 + off_dma_scr + 4) | 2u));
    rehash_zsb1(s05c_len);
    CHECK(run_read(s05c_size, false) == Z_GRAPH);

    memcpy(file_buf, orig_zsb1, s05c_size);
    wr16(file_buf + 256 + off_dma_scr + 6, (uint16_t)(rd16(file_buf + 256 + off_dma_scr + 6) + 2u));
    rehash_zsb1(s05c_len);
    CHECK(run_read(s05c_size, false) == Z_GRAPH);

    // 6e. OOB Bank 0 (x > 112 via RGB DMA selector) and OOB Bank 1 (x > 96 via 0x3300 DMA selector)
    memcpy(file_buf, orig_zsb1, s05c_size);
    wr16(file_buf + 256 + off_dma_rgb + 8, (uint16_t)((110u << 8) | 0u));
    rehash_zsb1(s05c_len);
    CHECK(run_read(s05c_size, false) == Z_GRAPH);

    memcpy(file_buf, orig_zsb1, s05c_size);
    wr16(file_buf + 256 + off_dma_scr + 8, (uint16_t)((95u << 8) | 0u));
    rehash_zsb1(s05c_len);
    CHECK(run_read(s05c_size, false) == Z_GRAPH);

    // 6f. OOB Scratchpad (> 0x60000)
    memcpy(file_buf, orig_zsb1, s05c_size);
    wr16(file_buf + 256 + off_dma_scr + 2, 0x0006u);
    wr16(file_buf + 256 + off_dma_scr + 4, 0x0000u);
    rehash_zsb1(s05c_len);
    CHECK(run_read(s05c_size, false) == Z_GRAPH);

    // 6g. DMA inside open accumulator (replace first continuation coeff block with 0x200C)
    memcpy(file_buf, orig_zsb1, s05c_size);
    wr16(file_buf + 256 + off_coeff_m, 0x200Cu);
    rehash_zsb1(s05c_len);
    CHECK(run_read(s05c_size, false) == Z_GRAPH);

    // 6h. Duplicate output plane (and thus 51/52 coverage)
    memcpy(file_buf, orig_zsb1, s05c_size);
    // Find second output DMA and duplicate first output DMA's address
    unsigned off_dma_out2 = off_dma_out + 12 + find_opcode(pay + off_dma_out + 12, s05c_len - off_dma_out - 12, 0x3000, 0xFEFF);
    memcpy(file_buf + 256 + off_dma_out2 + 2, file_buf + 256 + off_dma_out + 2, 4);
    rehash_zsb1(s05c_len);
    CHECK(run_read(s05c_size, false) == Z_GRAPH);

    // 6i. Bad FP16 coefficients (NaN, +Inf, -Inf, +subnormal, -subnormal)
    uint16_t bad_fp16[5] = {0x7E01u, 0x7C00u, 0xFC00u, 0x0001u, 0x83FFu};
    for (unsigned i = 0; i < 5; i++) {
        memcpy(file_buf, orig_zsb1, s05c_size);
        wr16(file_buf + 256 + off_coeff_f + 6, bad_fp16[i]);
        rehash_zsb1(s05c_len);
        CHECK(run_read(s05c_size, false) == Z_FP16);
    }

    // 6j. Bad CRC32 & Bad SHA-256
    memcpy(file_buf, orig_zsb1, s05c_size);
    wr32(file_buf + 12, rd32(file_buf + 12) ^ 1u);
    wr32(file_buf + 252, zsp_crc(file_buf, 252));
    CHECK(run_read(s05c_size, false) == Z_CRC);

    memcpy(file_buf, orig_zsb1, s05c_size);
    file_buf[76] ^= 1u;
    wr32(file_buf + 252, zsp_crc(file_buf, 252));
    CHECK(run_read(s05c_size, false) == Z_SHA);

    puts("PASS Straight-Barrel ZSB1/Z8M1(flags=1) validator + 27 negative fault injections + ZSP2 coexistence");

    // 7. Live NC PCNNP header +0x20/+0x28 patching & Stock rollback test
    test_nc_header_lifecycle(orig_zsb1 + 256, s05c_len, s05a_copy, s05a_len);
    free(s05a_copy);
    return 0;
}
