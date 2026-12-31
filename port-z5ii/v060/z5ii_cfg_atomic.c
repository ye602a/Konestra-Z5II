/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#include "z5ii_cfg_atomic.h"
#ifdef Z5_V060
#include "unlocks_cfg.h"
#endif

static uint16_t rd_le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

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

static void copy_bytes(uint8_t *dst, const uint8_t *src, size_t n) {
    for (size_t i = 0; i < n; i++) dst[i] = src[i];
}

static bool bytes_equal(const uint8_t *a, const uint8_t *b, size_t n) {
    uint8_t diff = 0u;
    for (size_t i = 0; i < n; i++) diff |= (uint8_t)(a[i] ^ b[i]);
    return diff == 0u;
}

static uint32_t crc32_update(uint32_t crc, const uint8_t *p, size_t len) {
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint32_t)p[i];
        for (unsigned b = 0; b < 8u; b++) {
            uint32_t mask = (uint32_t)(-(int32_t)(crc & 1u));
            crc = (crc >> 1) ^ (UINT32_C(0xEDB88320) & mask);
        }
    }
    return crc;
}

uint32_t z5ii_cfg_crc32(const void *data, size_t len) {
    if (!data && len) return 0u;
#ifdef Z5_V060
    return unlocks_crc32(data, len);
#else
    return ~crc32_update(UINT32_C(0xFFFFFFFF), (const uint8_t *)data, len);
#endif
}

bool z5ii_cfg_cid_equal(const uint8_t a[Z5II_CFG_CID_BYTES],
                        const uint8_t b[Z5II_CFG_CID_BYTES]) {
    return a && b && bytes_equal(a, b, Z5II_CFG_CID_BYTES);
}

static uint32_t record_crc32(const uint8_t *buf, uint32_t payload_len) {
    uint32_t crc = UINT32_C(0xFFFFFFFF);
    crc = crc32_update(crc, buf, 36u);
    if (payload_len) crc = crc32_update(crc, buf + Z5II_CFG_HEADER_BYTES, payload_len);
    return ~crc;
}

static bool cid_nonzero(const uint8_t cid[Z5II_CFG_CID_BYTES]) {
    uint8_t acc = 0u;
    for (unsigned i = 0; i < Z5II_CFG_CID_BYTES; i++) acc |= cid[i];
    return acc != 0u;
}

static bool card_matches(const Z5iiCfgVfs *vfs, const Z5iiCardId *expected) {
    if (!vfs || !vfs->media_live || !vfs->card_id || !expected) return false;
    if (!vfs->media_live(vfs->ctx)) return false;
    Z5iiCardId now;
    if (!vfs->card_id(vfs->ctx, &now)) return false;
    if (now.mount_gen != expected->mount_gen) return false;
    if (expected->cid_valid &&
        (!now.cid_valid || !z5ii_cfg_cid_equal(now.cid, expected->cid))) return false;
    return true;
}

size_t z5ii_cfg_encode(const uint8_t *payload, uint32_t payload_len,
                       uint32_t seq, const Z5iiCardId *card, uint16_t flags,
                       uint8_t *out, size_t cap) {
    if (!out || payload_len > Z5II_CFG_MAX_PAYLOAD || (payload_len && !payload)) return 0u;
    if ((flags & ~(uint16_t)(Z5II_CFG_FLAG_BIND_CID | Z5II_CFG_FLAG_BIND_GEN)) != 0u) return 0u;
    if ((flags & Z5II_CFG_FLAG_BIND_CID) && (!card || !card->cid_valid || !cid_nonzero(card->cid)))
        return 0u;
    if ((flags & Z5II_CFG_FLAG_BIND_GEN) && !card) return 0u;
    size_t total = (size_t)Z5II_CFG_HEADER_BYTES + (size_t)payload_len;
    if (cap < total) return 0u;
    wr_le32(out + 0u, Z5II_CFG_MAGIC);
    wr_le16(out + 4u, (uint16_t)Z5II_CFG_VERSION);
    wr_le16(out + 6u, flags);
    wr_le32(out + 8u, payload_len);
    wr_le32(out + 12u, seq);
    wr_le32(out + 16u, card ? card->mount_gen : 0u);
    if (card && card->cid_valid) copy_bytes(out + 20u, card->cid, Z5II_CFG_CID_BYTES);
    else for (unsigned i = 0; i < Z5II_CFG_CID_BYTES; i++) out[20u + i] = 0u;
    wr_le32(out + 36u, 0u);
    if (payload_len) copy_bytes(out + Z5II_CFG_HEADER_BYTES, payload, payload_len);
    wr_le32(out + 36u, record_crc32(out, payload_len));
    return total;
}

Z5iiCfgStatus z5ii_cfg_decode(const uint8_t *buf, size_t len,
                              const Z5iiCardId *expected_card,
                              Z5iiCfgHeader *out_hdr,
                              uint8_t *out_payload, size_t payload_cap) {
    if (!buf || len < Z5II_CFG_HEADER_BYTES) return Z5II_CFG_ERR_CORRUPT;
    uint32_t magic = rd_le32(buf + 0u);
    uint16_t ver = rd_le16(buf + 4u);
    uint16_t flags = rd_le16(buf + 6u);
    uint32_t plen = rd_le32(buf + 8u);
    if (magic != Z5II_CFG_MAGIC || ver != Z5II_CFG_VERSION) return Z5II_CFG_ERR_CORRUPT;
    if ((flags & ~(uint16_t)(Z5II_CFG_FLAG_BIND_CID | Z5II_CFG_FLAG_BIND_GEN)) != 0u)
        return Z5II_CFG_ERR_CORRUPT;
    if (plen > Z5II_CFG_MAX_PAYLOAD || len != (size_t)Z5II_CFG_HEADER_BYTES + (size_t)plen)
        return Z5II_CFG_ERR_CORRUPT;
    uint32_t stored_crc = rd_le32(buf + 36u);
    if (stored_crc != record_crc32(buf, plen)) return Z5II_CFG_ERR_CORRUPT;
    Z5iiCfgHeader h;
    h.magic = magic;
    h.version = ver;
    h.flags = flags;
    h.payload_len = plen;
    h.seq = rd_le32(buf + 12u);
    h.mount_gen = rd_le32(buf + 16u);
    copy_bytes(h.cid, buf + 20u, Z5II_CFG_CID_BYTES);
    h.crc32 = stored_crc;

    if ((flags & Z5II_CFG_FLAG_BIND_CID) &&
        (!expected_card || !expected_card->cid_valid ||
         !cid_nonzero(h.cid) || !z5ii_cfg_cid_equal(h.cid, expected_card->cid)))
        return Z5II_CFG_ERR_CID_MISMATCH;
    if ((flags & Z5II_CFG_FLAG_BIND_GEN) &&
        (!expected_card || h.mount_gen != expected_card->mount_gen))
        return Z5II_CFG_ERR_CID_MISMATCH;
    if (out_payload) {
        if (payload_cap < plen) return Z5II_CFG_ERR_OVERFLOW;
        if (plen) copy_bytes(out_payload, buf + Z5II_CFG_HEADER_BYTES, plen);
    }
    if (out_hdr) *out_hdr = h;
    return Z5II_CFG_OK;
}

static bool seq_newer(uint32_t a, uint32_t b) {
    return (a != b) && ((uint32_t)(a - b) < UINT32_C(0x80000000));
}

static bool vfs_valid(const Z5iiCfgVfs *vfs, const Z5iiCfgPaths *paths) {
    return vfs && vfs->media_live && vfs->power_ok && vfs->card_id &&
           vfs->read_file && vfs->write_file && vfs->rename_file && vfs->unlink_file &&
           paths && paths->cfg_path && paths->new_path;
}

typedef struct {
    int           rc;
    uint32_t      len;
    Z5iiCfgHeader hdr;
} ProbeSlot;

static ProbeSlot probe_one(const Z5iiCfgVfs *vfs, const char *path,
                           const Z5iiCardId *card, uint8_t buf[Z5II_CFG_MAX_RECORD]) {
    ProbeSlot s = { 1, 0u, {0} };
    if (!path) return s;
    int r = vfs->read_file(vfs->ctx, path, buf, Z5II_CFG_MAX_RECORD, &s.len);
    if (r == 1) { s.rc = 1; return s; }
    if (r != 0 || s.len > Z5II_CFG_MAX_RECORD) { s.rc = -1; return s; }
    Z5iiCfgStatus dec = z5ii_cfg_decode(buf, s.len, card, &s.hdr, NULL, 0u);
    s.rc = (dec == Z5II_CFG_OK) ? 0 : (dec == Z5II_CFG_ERR_CID_MISMATCH) ? -3 : -2;
    return s;
}

Z5iiCfgStatus z5ii_cfg_recover_and_load(const Z5iiCfgVfs *vfs,
                                        const Z5iiCfgPaths *paths,
                                        const Z5iiCardId *boot_card,
                                        uint8_t scratch[3][Z5II_CFG_MAX_RECORD],
                                        Z5iiCfgHeader *out_hdr,
                                        uint8_t *out_payload,
                                        size_t payload_cap,
                                        bool *out_healed) {
    if (out_healed) *out_healed = false;
    if (!vfs_valid(vfs, paths) || !boot_card || !scratch || !out_hdr) return Z5II_CFG_ERR_ARG;
    if (!card_matches(vfs, boot_card)) return Z5II_CFG_ERR_MEDIA;

    ProbeSlot p_cfg = probe_one(vfs, paths->cfg_path, boot_card, scratch[0]);
    ProbeSlot p_new = probe_one(vfs, paths->new_path, boot_card, scratch[1]);
    ProbeSlot p_bak = probe_one(vfs, paths->bak_path, boot_card, scratch[2]);
    if (!card_matches(vfs, boot_card)) return Z5II_CFG_ERR_MEDIA;
    if (p_cfg.rc == -1 || p_new.rc == -1 || p_bak.rc == -1) return Z5II_CFG_ERR_IO;

    bool any_cid_bad = (p_cfg.rc == -3 || p_new.rc == -3 || p_bak.rc == -3);
    bool can_write = card_matches(vfs, boot_card) && vfs->power_ok(vfs->ctx);

    if (p_new.rc == 0 && (p_cfg.rc != 0 || seq_newer(p_new.hdr.seq, p_cfg.hdr.seq))) {
        Z5iiCfgStatus dec = z5ii_cfg_decode(scratch[1], p_new.len, boot_card,
                                            out_hdr, out_payload, payload_cap);
        if (dec != Z5II_CFG_OK) return dec;
        if (can_write && card_matches(vfs, boot_card) &&
            vfs->rename_file(vfs->ctx, paths->new_path, paths->cfg_path) == 0 && out_healed)
            *out_healed = true;
        return Z5II_CFG_RECOVERED_FROM_NEW;
    }
    if (p_cfg.rc == 0) {
        Z5iiCfgStatus dec = z5ii_cfg_decode(scratch[0], p_cfg.len, boot_card,
                                            out_hdr, out_payload, payload_cap);
        if (dec != Z5II_CFG_OK) return dec;
        if (p_new.rc != 1) {
            if (can_write && card_matches(vfs, boot_card) &&
                vfs->unlink_file(vfs->ctx, paths->new_path) == 0 && out_healed)
                *out_healed = true;
            return Z5II_CFG_LOADED_CLEAN_STALE;
        }
        return Z5II_CFG_OK;
    }
    if (p_bak.rc == 0) {
        Z5iiCfgStatus dec = z5ii_cfg_decode(scratch[2], p_bak.len, boot_card,
                                            out_hdr, out_payload, payload_cap);
        if (dec != Z5II_CFG_OK) return dec;
        if (can_write && card_matches(vfs, boot_card)) {
            uint32_t back_len = 0u;
            if (vfs->write_file(vfs->ctx, paths->new_path, scratch[2], p_bak.len) == 0 &&
                vfs->read_file(vfs->ctx, paths->new_path, scratch[1], Z5II_CFG_MAX_RECORD, &back_len) == 0 &&
                back_len == p_bak.len && bytes_equal(scratch[1], scratch[2], back_len) &&
                card_matches(vfs, boot_card) && vfs->power_ok(vfs->ctx) &&
                vfs->rename_file(vfs->ctx, paths->new_path, paths->cfg_path) == 0 && out_healed)
                *out_healed = true;
        }
        return Z5II_CFG_RECOVERED_FROM_BAK;
    }
    if (any_cid_bad) return Z5II_CFG_ERR_CID_MISMATCH;
    if (p_cfg.rc == -2 || p_new.rc == -2 || p_bak.rc == -2) return Z5II_CFG_ERR_CORRUPT;
    return Z5II_CFG_NOT_FOUND;
}

Z5iiCfgStatus z5ii_cfg_save_atomic(const Z5iiCfgVfs *vfs,
                                   const Z5iiCfgPaths *paths,
                                   const Z5iiCardId *boot_card,
                                   uint32_t next_seq,
                                   uint16_t flags,
                                   const uint8_t *payload,
                                   uint32_t payload_len,
                                   uint8_t scratch[2][Z5II_CFG_MAX_RECORD],
                                   bool *out_committed) {
    if (out_committed) *out_committed = false;
    if (!vfs_valid(vfs, paths) || !boot_card || !scratch) return Z5II_CFG_ERR_ARG;
    if (!card_matches(vfs, boot_card)) return Z5II_CFG_ERR_MEDIA;
    if (!vfs->power_ok(vfs->ctx)) return Z5II_CFG_ERR_POWER;

    size_t encoded_len = z5ii_cfg_encode(payload, payload_len, next_seq, boot_card,
                                         flags, scratch[0], Z5II_CFG_MAX_RECORD);
    if (!encoded_len) return Z5II_CFG_ERR_ARG;

    if (paths->bak_path) {
        ProbeSlot cur = probe_one(vfs, paths->cfg_path, boot_card, scratch[1]);
        if (!card_matches(vfs, boot_card)) return Z5II_CFG_ERR_MEDIA;
        if (cur.rc == 0) {
            if (!vfs->power_ok(vfs->ctx)) return Z5II_CFG_ERR_POWER;
            if (vfs->write_file(vfs->ctx, paths->bak_path, scratch[1], cur.len) != 0)
                return Z5II_CFG_ERR_IO;
        }
    }

    if (!card_matches(vfs, boot_card)) return Z5II_CFG_ERR_MEDIA;
    if (!vfs->power_ok(vfs->ctx)) return Z5II_CFG_ERR_POWER;
    if (vfs->write_file(vfs->ctx, paths->new_path, scratch[0], (uint32_t)encoded_len) != 0)
        return Z5II_CFG_ERR_IO;

    uint32_t verify_len = 0u;
    if (!card_matches(vfs, boot_card)) return Z5II_CFG_ERR_MEDIA;
    if (vfs->read_file(vfs->ctx, paths->new_path, scratch[1], Z5II_CFG_MAX_RECORD, &verify_len) != 0 ||
        verify_len != (uint32_t)encoded_len || !bytes_equal(scratch[0], scratch[1], encoded_len)) {
        if (card_matches(vfs, boot_card) && vfs->power_ok(vfs->ctx))
            (void)vfs->unlink_file(vfs->ctx, paths->new_path);
        return Z5II_CFG_ERR_IO;
    }

    if (!card_matches(vfs, boot_card)) return Z5II_CFG_ERR_MEDIA;
    if (!vfs->power_ok(vfs->ctx)) return Z5II_CFG_ERR_POWER;
    if (vfs->rename_file(vfs->ctx, paths->new_path, paths->cfg_path) != 0) {
        ProbeSlot still = probe_one(vfs, paths->cfg_path, boot_card, scratch[1]);
        if (still.rc == 0 && card_matches(vfs, boot_card) && vfs->power_ok(vfs->ctx))
            (void)vfs->unlink_file(vfs->ctx, paths->new_path);
        return Z5II_CFG_ERR_IO;
    }

    if (out_committed) *out_committed = true;
    if (!card_matches(vfs, boot_card)) return Z5II_CFG_ERR_COMMIT_UNVER;
    verify_len = 0u;
    if (vfs->read_file(vfs->ctx, paths->cfg_path, scratch[1], Z5II_CFG_MAX_RECORD, &verify_len) != 0 ||
        verify_len != (uint32_t)encoded_len || !bytes_equal(scratch[0], scratch[1], encoded_len))
        return Z5II_CFG_ERR_COMMIT_UNVER;
    return Z5II_CFG_OK;
}
