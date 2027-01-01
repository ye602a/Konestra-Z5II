// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* Host ASan/UBSan test for R296 BA2 / PR #40 rollback guard in service.inc logic:
 * - Single-writer dirty_slot_mask set BEFORE mutating DRAM (fail-closed).
 * - Slot 8 (744 Birds) apply with real PCNNP744_V2_SWA_HBAL.BIN -> verified CRC32.
 * - Corrupted write triggers ROM rollback & CRC32 check before clearing dirty bit.
 * - Failed rollback keeps dirty bit set so M5_READY=1 re-arm stays blocked. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "z5ii_npu10_slot.h"
#include "z5ii_npu10_cfg.h"
#include "unlocks_cfg.h"

static unsigned g_checks, g_fails;
#define CHECK(c, m) do { g_checks++; if (!(c)) { fprintf(stderr, "FAIL: %s\n", (m)); g_fails++; } } while (0)

static uint8_t g_rom[0x180000];
static uint8_t g_dram[0x180000];
static uint8_t g_ready, g_reset;
static uint32_t g_dirty, g_active;
static bool g_corrupt_next_write;
static Npu10Cfg g_cfg;

static void m5_write(uint8_t *dst, const uint8_t *src, size_t n) {
    memcpy(dst, src, n);
    if (g_corrupt_next_write && n > 64) {
        dst[n / 2] ^= 0x5Au;
        g_corrupt_next_write = false;
    }
}
static bool af_readback(const uint8_t *a, const uint8_t *b, size_t n) { return memcmp(a, b, n) == 0; }

static bool sim_rollback_slot(unsigned slot) {
    const Npu10SlotDesc *d = npu10_get_slot(slot);
    if (!d || g_ready || !(g_reset & 1u)) return false;
    g_active &= ~(1u << slot);
    uint32_t pad = d->total_len - ((uint32_t)d->hdr_size + d->payload_len);
    static const uint8_t zeros[16] = {0};
    m5_write(g_dram, g_rom, d->hdr_size);
    m5_write(g_dram + d->hdr_size, g_rom + d->hdr_size, d->payload_len);
    if (pad) m5_write(g_dram + d->hdr_size + d->payload_len, zeros, pad);
    if (!af_readback(g_dram, g_rom, d->hdr_size) ||
        unlocks_crc32(g_dram + d->hdr_size, d->payload_len) != d->stock_payload_crc32)
        return false;
    g_dirty &= ~(1u << slot);
    g_active &= ~(1u << slot);
    return true;
}

static bool sim_apply_slot(unsigned slot, const uint8_t *buf, size_t len, const uint8_t cid[16]) {
    if (slot >= 9u || !buf || !cid || g_ready || !(g_reset & 1u)) return false;
    const Npu10SlotDesc *d = npu10_get_slot(slot);
    if (!d) return false;
    Npu10ValidationReport rep;
    if (npu10_validate_container(buf, len, (int)slot, &rep) != NPU10_OK) return false;
    if (!npu10_cfg_slot_runnable(&g_cfg, slot, cid, rep.payload_crc32, rep.payload_len)) return false;
    uint8_t hdr[NPU10_MAX_HDR_BYTES];
    if (npu10_build_pcnnp_hdr(d, g_rom, d->hdr_size, rep.payload_len, hdr, sizeof hdr) != NPU10_OK) return false;
    uint32_t pad = rep.total_len - ((uint32_t)d->hdr_size + rep.payload_len);
    static const uint8_t zeros[16] = {0};
    g_active &= ~(1u << slot);
    g_dirty |= (1u << slot);
    m5_write(g_dram, hdr, d->hdr_size);
    m5_write(g_dram + d->hdr_size, buf + rep.payload_off, rep.payload_len);
    if (pad) m5_write(g_dram + d->hdr_size + rep.payload_len, zeros, pad);
    if (!af_readback(g_dram, hdr, d->hdr_size) ||
        unlocks_crc32(g_dram + d->hdr_size, rep.payload_len) != rep.payload_crc32) {
        (void)sim_rollback_slot(slot);
        return false;
    }
    g_active |= (1u << slot);
    return true;
}

static bool sim_can_rearm_ready(void) {
    return (g_dirty & ~g_active) == 0u;
}

int main(int argc, char **argv) {
    const char *p0 = argc > 1 ? argv[1]
        : "/mnt/g/OneDrive/FPW参考/Z5II_Antigravity_RD/11_跨电脑接续_私有备份与脚本/backups_z5ii_c120/P0_read1.bin";
    const char *v2 = argc > 2 ? argv[2]
        : "/mnt/g/OneDrive/FPW参考/Z5II_Antigravity_RD/85_furrykon_744_zerohook_universal_prototype/v2/PCNNP744_V2_SWA_HBAL.BIN";
    const Npu10SlotDesc *d8 = npu10_get_slot(8);
    CHECK(d8 != NULL, "slot 8 desc");
    FILE *fp = fopen(p0, "rb"); CHECK(fp != NULL, "open P0");
    CHECK(fseek(fp, (long)(d8->rom_va - 0x40000000u), SEEK_SET) == 0, "seek slot 8");
    CHECK(fread(g_rom, 1, d8->total_len, fp) == d8->total_len, "read stock slot 8");
    fclose(fp);
    memcpy(g_dram, g_rom, d8->total_len);

    FILE *fv = fopen(v2, "rb"); CHECK(fv != NULL, "open v2");
    CHECK(fseek(fv, 0, SEEK_END) == 0, "seek v2 end");
    long vlen = ftell(fv); CHECK(vlen == 1543790L, "v2 len");
    CHECK(fseek(fv, 0, SEEK_SET) == 0, "seek v2 start");
    uint8_t *vbuf = (uint8_t *)malloc((size_t)vlen); CHECK(vbuf != NULL, "alloc v2");
    CHECK(fread(vbuf, 1, (size_t)vlen, fv) == (size_t)vlen, "read v2");
    fclose(fv);

    uint8_t cid[16] = {3,1,2,3,4,5,6,7,8,9,10,11,12,13,14,1};
    uint8_t bad_cid[16]; memcpy(bad_cid, cid, 16); bad_cid[3] ^= 1u;
    npu10_cfg_init(&g_cfg);
    CHECK(npu10_cfg_bind_slot(&g_cfg, 8, NPU10_FMT_Z8M1, 4u, 0xB3F83E64u, 1543726u, cid, "FK744V2.BIN", true) == NPU10_CFG_OK, "bind 8");

    /* Refuse while M5_READY=1 or M5_RESET=0 */
    g_ready = 1; g_reset = 1;
    CHECK(!sim_apply_slot(8, vbuf, (size_t)vlen, cid), "reject when M5_READY=1");
    g_ready = 0; g_reset = 0;
    CHECK(!sim_apply_slot(8, vbuf, (size_t)vlen, cid), "reject when M5_RESET=0");

    /* Reject CID mismatch */
    g_reset = 1;
    CHECK(!sim_apply_slot(8, vbuf, (size_t)vlen, bad_cid) && g_dirty == 0, "reject bad CID");

    /* Positive apply -> dirty & active both set, re-arm allowed */
    CHECK(sim_apply_slot(8, vbuf, (size_t)vlen, cid), "apply real 744 v2");
    CHECK(g_dirty == (1u << 8) && g_active == (1u << 8) && sim_can_rearm_ready(), "active slot allowed");
    CHECK(unlocks_crc32(g_dram + d8->hdr_size, 1543726u) == 0xB3F83E64u, "live DRAM CRC32 matches v2");

    /* A failed restore of a previously active slot must revoke authorization. */
    g_corrupt_next_write = true;
    CHECK(!sim_rollback_slot(8) && g_dirty == (1u << 8) && !g_active && !sim_can_rearm_ready(),
          "partial rollback must not inherit active bit");
    /* Rollback to stock ROM restores exact stock CRC32 */
    CHECK(sim_rollback_slot(8) && g_dirty == 0 && g_active == 0 && sim_can_rearm_ready(), "rollback clean");
    CHECK(unlocks_crc32(g_dram + d8->hdr_size, d8->payload_len) == d8->stock_payload_crc32, "stock CRC32 restored");

    /* Corrupted write auto-rolls back to ROM cleanly */
    g_corrupt_next_write = true;
    CHECK(!sim_apply_slot(8, vbuf, (size_t)vlen, cid) && g_dirty == 0 && g_active == 0, "corrupt write rolled back");
    CHECK(unlocks_crc32(g_dram + d8->hdr_size, d8->payload_len) == d8->stock_payload_crc32, "stock CRC32 after auto-rollback");

    /* BA2 / PR #40: dirty without active blocks re-arming M5_READY=1 */
    g_dirty = (1u << 8); g_active = 0;
    CHECK(!sim_can_rearm_ready(), "PR #40 blocks M5_READY=1 while dirty");
    CHECK(sim_rollback_slot(8) && sim_can_rearm_ready(), "unblocks after verified ROM rollback");

    free(vbuf);
    printf("PASS test_npu10_rollback: checks=%u fails=%u\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
