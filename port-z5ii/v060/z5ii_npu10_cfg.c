// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "z5ii_npu10_cfg.h"

enum {
    CFG_HDR_BYTES  = 32u,
    CFG_SLOT_BYTES = 40u,
    CFG_SLOTS_OFF  = 32u,
    CFG_TAIL_OFF   = CFG_SLOTS_OFF + NPU10_SLOT_COUNT * CFG_SLOT_BYTES,
    CFG_CRC_OFF    = 508u
};

_Static_assert(CFG_TAIL_OFF == 0x1B0u, "slot array end");
_Static_assert(CFG_CRC_OFF + 4u == NPU10_CFG_WIRE_BYTES, "wire sector size");

static inline uint16_t rd16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | (uint16_t)((uint16_t)p[1] << 8));
}
static inline uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline uint64_t rd64(const uint8_t *p) {
    return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4u) << 32);
}
static inline void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static inline void wr32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static inline void wr64(uint8_t *p, uint64_t v) { wr32(p, (uint32_t)v); wr32(p + 4u, (uint32_t)(v >> 32)); }

static bool is_name_char(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
}

static bool valid_filename83(const char *s, bool allow_empty) {
    if (!s) return false;
    if (s[0] == '\0') return allow_empty;
    unsigned base = 0u, ext = 0u, i = 0u;
    bool seen_dot = false;
    for (; i < NPU10_CFG_NAME_MAX; ++i) {
        char c = s[i];
        if (c == '\0') break;
        if (c == '.') { if (seen_dot || !base) return false; seen_dot = true; continue; }
        if (!is_name_char(c)) return false;
        if (!seen_dot) { if (++base > 8u) return false; }
        else { if (++ext > 3u) return false; }
    }
    return i < NPU10_CFG_NAME_MAX && !(seen_dot && !ext) && base > 0u;
}

static size_t cstr_len_bounded(const char *s, size_t maxn) {
    size_t n = 0u;
    while (n < maxn && s[n] != '\0') ++n;
    return n;
}

void npu10_cfg_init(Npu10Cfg *cfg) {
    if (!cfg) return;
    npu10_zero(cfg, sizeof(*cfg));
    cfg->master_enable = 1u;
}

Npu10CfgStatus npu10_cfg_encode(const Npu10Cfg *cfg, uint8_t out[NPU10_CFG_WIRE_BYTES]) {
    if (!cfg || !out || cfg->master_enable > 1u || cfg->generation == 0u) return NPU10_CFG_BAD_ARG;
    npu10_zero(out, NPU10_CFG_WIRE_BYTES);
    wr32(out + 0x00u, NPU10_CFG_MAGIC);
    wr16(out + 0x04u, NPU10_CFG_VERSION);
    out[0x06u] = cfg->master_enable;
    wr64(out + 0x08u, cfg->generation);
    uint16_t mask = 0u;
    for (unsigned i = 0u; i < NPU10_SLOT_COUNT; ++i) {
        const Npu10SlotCfg *s = &cfg->slots[i];
        if (s->enabled > 1u || s->format > NPU10_FMT_ZSP2 ||
            !valid_filename83(s->filename, s->enabled == 0u && s->expected_crc32 == 0u))
            return NPU10_CFG_BAD_ARG;
        uint8_t *p = out + CFG_SLOTS_OFF + i * CFG_SLOT_BYTES;
        p[0] = s->enabled;
        p[1] = s->format;
        wr16(p + 2u, s->z8_tag);
        wr32(p + 4u, s->expected_crc32);
        wr32(p + 8u, s->payload_len);
        npu10_copy(p + 12u, s->sd_cid, NPU10_CID_BYTES);
        npu10_copy(p + 28u, s->filename, cstr_len_bounded(s->filename, NPU10_CFG_NAME_MAX - 1u));
        if (s->enabled) mask |= (uint16_t)(1u << i);
    }
    wr16(out + 0x10u, mask);
    wr32(out + CFG_CRC_OFF, npu10_crc32(out, CFG_CRC_OFF));
    return NPU10_CFG_OK;
}

Npu10CfgStatus npu10_cfg_decode(const uint8_t in[NPU10_CFG_WIRE_BYTES], size_t len, Npu10Cfg *out) {
    if (!in || !out) return NPU10_CFG_BAD_ARG;
    if (len != NPU10_CFG_WIRE_BYTES) return NPU10_CFG_CORRUPT;
    if (rd32(in + CFG_CRC_OFF) != npu10_crc32(in, CFG_CRC_OFF)) return NPU10_CFG_CORRUPT;
    if (rd32(in + 0x00u) != NPU10_CFG_MAGIC || rd16(in + 0x04u) != NPU10_CFG_VERSION ||
        in[0x06u] > 1u || in[0x07u] != 0u) return NPU10_CFG_CORRUPT;
    uint64_t gen = rd64(in + 0x08u);
    if (gen == 0u) return NPU10_CFG_CORRUPT;
    for (unsigned i = 0x12u; i < CFG_HDR_BYTES; ++i) if (in[i] != 0u) return NPU10_CFG_CORRUPT;
    for (unsigned i = CFG_TAIL_OFF; i < CFG_CRC_OFF; ++i) if (in[i] != 0u) return NPU10_CFG_CORRUPT;

    Npu10Cfg tmp;
    npu10_zero(&tmp, sizeof(tmp));
    tmp.master_enable = in[0x06u];
    tmp.generation = gen;
    uint16_t mask = 0u;
    for (unsigned i = 0u; i < NPU10_SLOT_COUNT; ++i) {
        const uint8_t *p = in + CFG_SLOTS_OFF + i * CFG_SLOT_BYTES;
        Npu10SlotCfg *s = &tmp.slots[i];
        s->enabled = p[0];
        s->format = p[1];
        s->z8_tag = rd16(p + 2u);
        s->expected_crc32 = rd32(p + 4u);
        s->payload_len = rd32(p + 8u);
        npu10_copy(s->sd_cid, p + 12u, NPU10_CID_BYTES);
        npu10_copy(s->filename, p + 28u, NPU10_CFG_NAME_MAX);
        if (s->enabled > 1u || s->format > NPU10_FMT_ZSP2 || s->filename[NPU10_CFG_NAME_MAX - 1u] != '\0' ||
            !valid_filename83(s->filename, s->enabled == 0u && s->expected_crc32 == 0u))
            return NPU10_CFG_CORRUPT;
        for (size_t j = cstr_len_bounded(s->filename, NPU10_CFG_NAME_MAX); j < NPU10_CFG_NAME_MAX; ++j)
            if (s->filename[j] != '\0') return NPU10_CFG_CORRUPT;
        if (s->enabled) mask |= (uint16_t)(1u << i);
    }
    if (rd16(in + 0x10u) != mask) return NPU10_CFG_CORRUPT;
    npu10_copy(out, &tmp, sizeof(*out));
    return NPU10_CFG_OK;
}

static Npu10CfgStatus write_and_verify(const Npu10CfgIo *io, Npu10CfgFile which,
                                       const uint8_t wire[NPU10_CFG_WIRE_BYTES]) {
    if (io->write_file(io->ctx, which, wire, NPU10_CFG_WIRE_BYTES) != 0) return NPU10_CFG_IO_ERR;
    uint8_t rb[NPU10_CFG_WIRE_BYTES];
    size_t got = 0u;
    if (io->read_file(io->ctx, which, rb, sizeof(rb), &got) != 0 ||
        got != NPU10_CFG_WIRE_BYTES || !npu10_equal(rb, wire, NPU10_CFG_WIRE_BYTES))
        return NPU10_CFG_READBACK_ERR;
    return NPU10_CFG_OK;
}

Npu10CfgStatus npu10_cfg_load(const Npu10CfgIo *io, Npu10Cfg *out) {
    if (!io || !io->read_file || !out) return NPU10_CFG_BAD_ARG;
    uint8_t buf[NPU10_CFG_WIRE_BYTES], wire_new[NPU10_CFG_WIRE_BYTES];
    size_t got = 0u, got_new = 0u;
    Npu10Cfg c0, c1, cn, base;
    npu10_zero(&c0, sizeof(c0));
    npu10_zero(&c1, sizeof(c1));
    npu10_zero(&cn, sizeof(cn));
    npu10_zero(&base, sizeof(base));

    int r0 = io->read_file(io->ctx, NPU10_FILE_COPY0, buf, sizeof(buf), &got);
    bool ok0 = (r0 == 0 && npu10_cfg_decode(buf, got, &c0) == NPU10_CFG_OK);
    int r1 = io->read_file(io->ctx, NPU10_FILE_COPY1, buf, sizeof(buf), &got);
    bool ok1 = (r1 == 0 && npu10_cfg_decode(buf, got, &c1) == NPU10_CFG_OK);
    int rn = io->read_file(io->ctx, NPU10_FILE_NEW, wire_new, sizeof(wire_new), &got_new);
    bool new_exists = (rn != 1);
    bool ok_new = (rn == 0 && npu10_cfg_decode(wire_new, got_new, &cn) == NPU10_CFG_OK);

    uint64_t best_gen = 0u;
    bool have_base = false;
    if (ok0 && (!ok1 || c0.generation >= c1.generation)) {
        npu10_copy(&base, &c0, sizeof(base));
        base.last_copy = 0u;
        best_gen = c0.generation;
        have_base = true;
    } else if (ok1) {
        npu10_copy(&base, &c1, sizeof(base));
        base.last_copy = 1u;
        best_gen = c1.generation;
        have_base = true;
    }
    if (new_exists) {
        if (ok_new && (!have_base || cn.generation > best_gen)) {
            Npu10CfgFile target = !ok0 ? NPU10_FILE_COPY0 : !ok1 ? NPU10_FILE_COPY1
                                : (c0.generation <= c1.generation ? NPU10_FILE_COPY0 : NPU10_FILE_COPY1);
            if (io->write_file && io->remove_file &&
                write_and_verify(io, target, wire_new) == NPU10_CFG_OK)
                (void)io->remove_file(io->ctx, NPU10_FILE_NEW);
            cn.last_copy = (uint8_t)(target == NPU10_FILE_COPY0 ? 0u : 1u);
            npu10_copy(out, &cn, sizeof(*out));
            return NPU10_CFG_RECOVERED_NEW;
        }
        if (io->remove_file) (void)io->remove_file(io->ctx, NPU10_FILE_NEW);
        if (have_base) { npu10_copy(out, &base, sizeof(*out)); return NPU10_CFG_DROPPED_BAD_NEW; }
        return NPU10_CFG_CORRUPT;
    }
    if (have_base) { npu10_copy(out, &base, sizeof(*out)); return NPU10_CFG_OK; }
    return (r0 == 1 && r1 == 1) ? NPU10_CFG_ABSENT : NPU10_CFG_CORRUPT;
}

Npu10CfgStatus npu10_cfg_save(const Npu10CfgIo *io, Npu10Cfg *cfg) {
    if (!io || !io->read_file || !io->write_file || !io->remove_file || !cfg)
        return NPU10_CFG_BAD_ARG;
    if (cfg->generation == UINT64_MAX) return NPU10_CFG_GEN_EXHAUSTED;
    uint8_t tmp[NPU10_CFG_WIRE_BYTES], wire[NPU10_CFG_WIRE_BYTES];
    size_t got = 0u;
    Npu10Cfg c0, c1, staged;
    bool ok0 = (io->read_file(io->ctx, NPU10_FILE_COPY0, tmp, sizeof(tmp), &got) == 0 &&
                npu10_cfg_decode(tmp, got, &c0) == NPU10_CFG_OK);
    bool ok1 = (io->read_file(io->ctx, NPU10_FILE_COPY1, tmp, sizeof(tmp), &got) == 0 &&
                npu10_cfg_decode(tmp, got, &c1) == NPU10_CFG_OK);
    uint64_t next_gen = cfg->generation + 1u;
    if (ok0 && c0.generation >= next_gen) next_gen = c0.generation + 1u;
    if (ok1 && c1.generation >= next_gen) next_gen = c1.generation + 1u;
    Npu10CfgFile target = !ok0 ? NPU10_FILE_COPY0 : !ok1 ? NPU10_FILE_COPY1
                        : (c0.generation <= c1.generation ? NPU10_FILE_COPY0 : NPU10_FILE_COPY1);
    npu10_copy(&staged, cfg, sizeof(staged));
    staged.generation = next_gen;
    Npu10CfgStatus es = npu10_cfg_encode(&staged, wire);
    if (es != NPU10_CFG_OK) return es;
    Npu10CfgStatus ws = write_and_verify(io, NPU10_FILE_NEW, wire);
    if (ws != NPU10_CFG_OK) return ws;
    ws = write_and_verify(io, target, wire);
    if (ws != NPU10_CFG_OK) return ws;
    if (io->remove_file(io->ctx, NPU10_FILE_NEW) != 0) return NPU10_CFG_IO_ERR;
    cfg->generation = next_gen;
    cfg->last_copy = (uint8_t)(target == NPU10_FILE_COPY0 ? 0u : 1u);
    return NPU10_CFG_OK;
}

Npu10CfgStatus npu10_cfg_set_master(const Npu10CfgIo *io, Npu10Cfg *cfg, bool enabled) {
    if (!cfg) return NPU10_CFG_BAD_ARG;
    cfg->master_enable = enabled ? 1u : 0u;
    return io ? npu10_cfg_save(io, cfg) : NPU10_CFG_OK;
}

Npu10CfgStatus npu10_cfg_bind_slot(Npu10Cfg *cfg, unsigned slot,
                                   Npu10Format fmt, uint16_t z8_tag,
                                   uint32_t expected_crc32, uint32_t payload_len,
                                   const uint8_t sd_cid[NPU10_CID_BYTES],
                                   const char *filename83, bool enabled) {
    if (!cfg || slot >= NPU10_SLOT_COUNT || !sd_cid || !filename83 ||
        fmt == NPU10_FMT_UNKNOWN || fmt > NPU10_FMT_ZSP2 || !expected_crc32)
        return NPU10_CFG_BAD_ARG;
    const Npu10SlotDesc *d = npu10_get_slot(slot);
    if (!d || payload_len < 0x20u || (uint64_t)d->hdr_size + payload_len > d->window_bytes ||
        !valid_filename83(filename83, false)) return NPU10_CFG_BAD_ARG;
    Npu10SlotCfg *s = &cfg->slots[slot];
    npu10_zero(s, sizeof(*s));
    s->enabled = enabled ? 1u : 0u;
    s->format = (uint8_t)fmt;
    s->z8_tag = z8_tag;
    s->expected_crc32 = expected_crc32;
    s->payload_len = payload_len;
    npu10_copy(s->sd_cid, sd_cid, NPU10_CID_BYTES);
    npu10_copy(s->filename, filename83, cstr_len_bounded(filename83, NPU10_CFG_NAME_MAX - 1u));
    return NPU10_CFG_OK;
}

bool npu10_cfg_slot_runnable(const Npu10Cfg *cfg, unsigned slot,
                             const uint8_t live_cid[NPU10_CID_BYTES],
                             uint32_t live_payload_crc32,
                             uint32_t live_payload_len) {
    if (!cfg || !live_cid || slot >= NPU10_SLOT_COUNT || !cfg->master_enable) return false;
    const Npu10SlotCfg *s = &cfg->slots[slot];
    return s->enabled && s->expected_crc32 && s->payload_len &&
           s->expected_crc32 == live_payload_crc32 && s->payload_len == live_payload_len &&
           npu10_equal(s->sd_cid, live_cid, NPU10_CID_BYTES);
}
