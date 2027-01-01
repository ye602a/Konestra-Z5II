/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
/* Power-fail-safe ZCFG persistence adapter for v0.7.0-r5 (H-02 / H-03).
 *
 * Wraps Z5II C 1.20's non-atomic camera.card.rename (0x402E6F10 -> unlink dst)
 * with z5ii_cfg_save_atomic() / z5ii_cfg_recover_and_load():
 *   - Fixed .NEW + .BAK sidecars (zero 10-orphan .TMP lockout).
 *   - IEEE 802.3 CRC32 + monotonic sequence + (mount_gen, 128-bit SD CID).
 *   - Legacy raw .CFG fallback ONLY when file is pre-ZCFG (never bypasses CID mismatch).
 *
 * Caller holds card mutex across every call. Zero writable static BSS.
 */
#include "z5ii_cfg_atomic.h"
#include "z5ii_npu10_slot.h"

static bool owner_live(void);
static bool ticket(void);

/* Read and normalize 128-bit SD CID for active slot (0=Slot 1, 1=Slot 2).
 * Slot 1: 0x0A02E5EE44 (EXS SDHCI/UHS-II, big-endian [0..14] + 0x01; note
 *         0x402A3DE0 UHS-II branch byte order is HARDWARE UNCONFIRMED).
 * Slot 2: 0x0A02E5EF64 (PCIe BAR0 reader idx=0, little-endian -> reversed;
 *         runtime idx=0 vs idx=1 mapping is HARDWARE UNCONFIRMED).
 * Leaves cid_valid=false if DRAM buffer is all zeros (e.g. unpopulated QEMU mock). */
static void v060_read_card_id(Z5iiCardId *out) {
    memset(out, 0, sizeof *out);
#ifndef HOST_TEST
    unsigned slot = (unsigned)(z5_drive - 'A');
    out->mount_gen = (atomic_load(W(0x6ac)) >> (16u * (slot & 1u))) & 0xffffu;
    uintptr_t va = (slot == 0u) ? (uintptr_t)Z5II_SD1_CID_VA
                                : (uintptr_t)(Z5II_SD2_CID_BASE_VA + Z5II_SD2_CID_OFF);
    uint8_t raw[16];
    const volatile uint8_t *src = (const volatile uint8_t *)va;
    uint8_t nz = 0u;
    for (unsigned i = 0; i < 16u; i++) { raw[i] = src[i]; nz |= raw[i]; }
    if (nz) {
        if (slot == 0u) npu10_cid_from_slot1_dram(raw, out->cid);
        else npu10_cid_from_slot2_dram(raw, out->cid);
        out->cid_valid = true;
    }
#else
    out->mount_gen = (unsigned)(z5_drive - 'A') + 1u;
    out->cid_valid = false;
#endif
}

typedef struct {
    M3Media media;
    bool (*power_fn)(void);
} V060CfgCtx;

static bool vcfg_live(void *ctx) {
    V060CfgCtx *c = (V060CfgCtx *)ctx;
    /* Cold boot can read a valid card before battery telemetry is ready.
     * Every mutation still goes through the independent power/write gates. */
    return ticket() && live(&c->media);
}
static bool vcfg_power(void *ctx) {
    V060CfgCtx *c = (V060CfgCtx *)ctx;
    return c->power_fn ? c->power_fn() : !m3_power_file_refused(&m3_power);
}
static bool vcfg_cid(void *ctx, Z5iiCardId *out) {
    (void)ctx;
    v060_read_card_id(out);
    return true;
}
static int vcfg_read(void *ctx, const char *path, uint8_t *dst, uint32_t cap, uint32_t *out_len) {
    (void)ctx;
    if (!ticket()) return -1;
    int rc = load(NULL, guard, path, dst, cap, out_len);
    if (rc == 1) return 1;
    return rc == 0 ? 0 : -1;
}
static int vcfg_write(void *ctx, const char *path, const uint8_t *src, uint32_t len) {
    V060CfgCtx *c = (V060CfgCtx *)ctx;
    if (!ticket() || !m3_mutable(&c->media) || !vcfg_power(ctx)) return -1;
    int fd = FN(Z5_OPEN, Open)(path, 0x301u, 0);
    if (fd < 0) return -1;
    unsigned n = 0u;
    bool ok = ticket() && m3_mutable(&c->media) && vcfg_power(ctx) &&
              !private_write(&c->media, fd, src, len, &n) && n == len;
    if (!owner_live()) return -1;
    if (FN(Z5_CLOSE, Close)(fd) || !ok) return -1;
    return 0;
}
static int vcfg_rename(void *ctx, const char *src, const char *dst) {
    V060CfgCtx *c = (V060CfgCtx *)ctx;
    if (!ticket() || !m3_mutable(&c->media) || !vcfg_power(ctx)) return -1;
    return FN(0x402e6f10, unsigned (*)(const char *, const char *))(src, dst) ? -1 : 0;
}
static int vcfg_unlink(void *ctx, const char *path) {
    V060CfgCtx *c = (V060CfgCtx *)ctx;
    if (!ticket() || !m3_mutable(&c->media)) return -1;
    return m3_remove(path) ? -1 : 0;
}

static void vcfg_make_paths(char cfg[32], char nw[32], char bk[32], const char *cfg_in) {
    unsigned n = 0u;
    while (cfg_in[n] && n < 27u) { cfg[n] = nw[n] = bk[n] = cfg_in[n]; n++; }
    cfg[n] = nw[n] = bk[n] = '\0';
    cfg[0] = nw[0] = bk[0] = z5_drive;
    if (n >= 4u) {
        nw[n - 3u] = 'N'; nw[n - 2u] = 'E'; nw[n - 1u] = 'W';
        bk[n - 3u] = 'B'; bk[n - 2u] = 'A'; bk[n - 1u] = 'K';
    }
}

static uint32_t vcfg_seq;

/* Save payload via ZCFG (.NEW + .BAK + verify + rename + verify). */
static bool v060_cfg_save_zcfg(const char *cfg_in, const uint8_t *data, unsigned size,
                               bool (*power_fn)(void), bool *committed) {
    if (committed) *committed = false;
    if (!data || !size || size > Z5II_CFG_MAX_PAYLOAD) return false;
    char cfg_p[32], new_p[32], bak_p[32];
    vcfg_make_paths(cfg_p, new_p, bak_p, cfg_in);
    V060CfgCtx ctx = { m3_media(), power_fn };
    Z5iiCfgVfs vfs = { &ctx, vcfg_live, vcfg_power, vcfg_cid,
                       vcfg_read, vcfg_write, vcfg_rename, vcfg_unlink };
    Z5iiCfgPaths paths = { cfg_p, new_p, bak_p };
    Z5iiCardId card;
    v060_read_card_id(&card);
    uint16_t flags = (uint16_t)(Z5II_CFG_FLAG_BIND_GEN |
                                (card.cid_valid ? Z5II_CFG_FLAG_BIND_CID : 0u));
    uint8_t sc[2][Z5II_CFG_MAX_RECORD];
    uint32_t seq = ++vcfg_seq;
    Z5iiCfgStatus st = z5ii_cfg_save_atomic(&vfs, &paths, &card, seq, flags,
                                            data, size, sc, committed);
    return st == Z5II_CFG_OK;
}

/* Load payload with .NEW/.BAK boot self-healing.
 * Falls back to raw legacy read ONLY when no ZCFG header exists and CID did not mismatch.
 * Returns 0 on success (with *out_len), 1 if absent, -1 on error / CID mismatch. */
static int v060_cfg_load_zcfg(const char *cfg_in, uint8_t *out, unsigned cap, unsigned *out_len) {
    *out_len = 0u;
    char cfg_p[32], new_p[32], bak_p[32];
    vcfg_make_paths(cfg_p, new_p, bak_p, cfg_in);
    V060CfgCtx ctx = { m3_media(), NULL };
    Z5iiCfgVfs vfs = { &ctx, vcfg_live, vcfg_power, vcfg_cid,
                       vcfg_read, vcfg_write, vcfg_rename, vcfg_unlink };
    Z5iiCfgPaths paths = { cfg_p, new_p, bak_p };
    Z5iiCardId card;
    v060_read_card_id(&card);
    uint8_t sc[3][Z5II_CFG_MAX_RECORD];
    Z5iiCfgHeader hdr;
    bool healed = false;
    Z5iiCfgStatus st = z5ii_cfg_recover_and_load(&vfs, &paths, &card, sc, &hdr,
                                                 out, cap, &healed);
    if (st == Z5II_CFG_OK || st == Z5II_CFG_RECOVERED_FROM_NEW ||
        st == Z5II_CFG_RECOVERED_FROM_BAK || st == Z5II_CFG_LOADED_CLEAN_STALE) {
        if ((int32_t)(hdr.seq - vcfg_seq) > 0) vcfg_seq = hdr.seq;
        *out_len = hdr.payload_len;
        return 0;
    }
    if (st == Z5II_CFG_NOT_FOUND) return 1;
    if (st != Z5II_CFG_ERR_CORRUPT) return -1;
    /* Legacy pre-ZCFG migration fallback (raw file without ZCFG magic). */
    unsigned n = 0u;
    int rc = ticket() ? load(NULL, guard, cfg_p, out, cap, &n) : -1;
    if (rc == 0 && n >= 4u) {
        uint32_t m = (uint32_t)out[0] | ((uint32_t)out[1] << 8) |
                     ((uint32_t)out[2] << 16) | ((uint32_t)out[3] << 24);
        if (m == Z5II_CFG_MAGIC) return -1; /* Corrupt ZCFG must NOT bypass validation */
        *out_len = n;
        return 0;
    }
    return rc == 1 ? 1 : -1;
}
