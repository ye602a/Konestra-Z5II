#include "unlocks_cfg.h"
_Static_assert(offsetof(UnlocksRuntimeGate, wind_trace)==0x68, "U243 trace ABI");

/* Compile-time verification of ABI offsets shared with asm/nor_trampolines.S */
_Static_assert(sizeof(UxUnlocksCfg) == 32u, "UxUnlocksCfg must be 32 bytes");
_Static_assert(offsetof(UnlocksRuntimeGate, magic) == 0x00u, "gate.magic offset");
_Static_assert(offsetof(UnlocksRuntimeGate, card_mounted) == 0x04u, "gate.card_mounted offset");
_Static_assert(offsetof(UnlocksRuntimeGate, safe_bypass) == 0x08u, "gate.safe_bypass offset");
_Static_assert(offsetof(UnlocksRuntimeGate, quiesced) == 0x0Cu, "gate.quiesced offset");
_Static_assert(offsetof(UnlocksRuntimeGate, usb_c_unlock) == 0x10u, "gate.usb_c_unlock offset");
_Static_assert(offsetof(UnlocksRuntimeGate, focus_box_color) == 0x14u, "gate.focus_box_color offset");
_Static_assert(offsetof(UnlocksRuntimeGate, focus_box_border) == 0x18u, "gate.focus_box_border offset");
_Static_assert(offsetof(UnlocksRuntimeGate, disable_auto_dx) == 0x1Cu, "gate.disable_auto_dx offset");
_Static_assert(offsetof(UnlocksRuntimeGate, hl_extra_sixths) == 0x20u, "gate.hl_extra_sixths offset");
_Static_assert(offsetof(UnlocksRuntimeGate, fn3_action) == 0x24u, "gate.fn3_action offset");
_Static_assert(offsetof(UnlocksRuntimeGate, fn3_hold_fn1_only) == 0x28u, "gate.fn3_hold_fn1_only offset");
_Static_assert(offsetof(UnlocksRuntimeGate, fn_usb_pb_ok) == 0x30u, "gate.fn_usb_pb_ok offset");
_Static_assert(offsetof(UnlocksRuntimeGate, fn_usb_subview) == 0x38u, "gate.fn_usb_subview offset");
_Static_assert(offsetof(UnlocksRuntimeGate, fn_usb_movie) == 0x40u, "gate.fn_usb_movie offset");
_Static_assert(offsetof(UnlocksRuntimeGate, fn_f2_draw_bar) == 0x48u, "gate.fn_f2_draw_bar offset");
_Static_assert(offsetof(UnlocksRuntimeGate, fn_hl_program) == 0x50u, "gate.fn_hl_program offset");
_Static_assert(offsetof(UnlocksRuntimeGate, fn_hl_direct) == 0x58u, "gate.fn_hl_direct offset");
_Static_assert(offsetof(UnlocksRuntimeGate, fn_fn3_filter) == 0x60u, "gate.fn_fn3_filter offset");

static uint32_t read_le32(const uint8_t *p) {
    return ((uint32_t)p[0]) |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static void write_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

/* Matches v053-unified UX.CFG legacy CRC-32 (IEEE 802.3 reflected polynomial 0xEDB88320) */
uint32_t unlocks_crc32(const void *data, size_t len) {
    const uint8_t *bytes = (const uint8_t *)data;
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= (uint32_t)bytes[i];
        for (unsigned bit = 0; bit < 8u; ++bit) {
            uint32_t mask = (uint32_t)(-(int32_t)(crc & 1u));
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

void unlocks_cfg_set_defaults(UxUnlocksCfg *cfg) {
    if (!cfg) {
        return;
    }
    cfg->magic             = UX_CFG_MAGIC_V2;
    cfg->version           = UX_CFG_VERSION_V2;
    cfg->legacy_v052_mode  = 0u;
    cfg->usb_c_unlock      = 0u;
    cfg->focus_box_color   = (uint8_t)F2_AF_COLOR_STOCK;
    cfg->focus_box_border  = 1u; /* Applies only when focus_box_color != STOCK */
    cfg->disable_auto_dx   = 0u;
    cfg->hl_extra_sixths   = 0;
    cfg->fn3_action        = (uint8_t)FN3_ACTION_OFF;
    cfg->fn3_hold_fn1_only = 0u;
    cfg->reserved0         = 0u;
    cfg->reserved1         = 0u;
    cfg->reserved2         = 0u;
    cfg->crc32             = 0u;
}

bool unlocks_cfg_validate(const UxUnlocksCfg *cfg) {
    if (!cfg) {
        return false;
    }
    if (cfg->magic != UX_CFG_MAGIC_V2 || cfg->version != UX_CFG_VERSION_V2) {
        return false;
    }
    if (cfg->usb_c_unlock > 1u) {
        return false;
    }
    if (cfg->focus_box_color >= (uint8_t)F2_AF_COLOR_COUNT) {
        return false;
    }
    if (cfg->focus_box_border > 1u) {
        return false;
    }
    if (cfg->disable_auto_dx > 1u) {
        return false;
    }
    if ((int32_t)cfg->hl_extra_sixths < HL_EXTRA_SIXTHS_MIN ||
        (int32_t)cfg->hl_extra_sixths > HL_EXTRA_SIXTHS_MAX || cfg->hl_extra_sixths % 3) {
        return false;
    }
    if (cfg->fn3_action >= (uint8_t)FN3_ACTION_COUNT) {
        return false;
    }
    if (cfg->fn3_hold_fn1_only > 1u) {
        return false;
    }
    if (cfg->reserved0 != 0u || cfg->reserved1 != 0u || cfg->reserved2 != 0u) {
        return false;
    }
    return true;
}

size_t unlocks_cfg_encode(const UxUnlocksCfg *cfg, uint8_t *out, size_t cap) {
    if (!cfg || !out || cap < 32u || !unlocks_cfg_validate(cfg)) {
        return 0u;
    }
    write_le32(out + 0u, cfg->magic);
    write_le32(out + 4u, cfg->version);
    write_le32(out + 8u, cfg->legacy_v052_mode);
    out[12] = cfg->usb_c_unlock;
    out[13] = cfg->focus_box_color;
    out[14] = cfg->focus_box_border;
    out[15] = 0; /* RC2 reserved */
    out[16] = (uint8_t)cfg->hl_extra_sixths;
    out[17] = cfg->fn3_action;
    out[18] = cfg->fn3_hold_fn1_only;
    out[19] = 0u;
    write_le32(out + 20u, 0u);
    write_le32(out + 24u, 0u);
    uint32_t crc = unlocks_crc32(out, 28u);
    write_le32(out + 28u, crc);
    return 32u;
}

bool unlocks_cfg_decode(const uint8_t *buf, size_t len, UxUnlocksCfg *out) {
    if (!out) {
        return false;
    }
    unlocks_cfg_set_defaults(out);
    if (!buf || len < 16u) {
        return false;
    }
    uint32_t magic = read_le32(buf + 0u);
    uint32_t ver   = read_le32(buf + 4u);

    /* Backward compatibility with v0.5.2 16-byte UX.CFG (v1) */
    if (magic == UX_CFG_MAGIC_V1 && ver == UX_CFG_VERSION_V1 && len >= 16u) {
        uint32_t mode = read_le32(buf + 8u);
        uint32_t stored_crc = read_le32(buf + 12u);
        /* v0.5.2 CRC-32 covers bytes [0..11] */
        if (stored_crc != unlocks_crc32(buf, 12u)) {
            return false;
        }
        out->legacy_v052_mode = mode & 0x3Fu;
        /* All v0.6.0 unlocks remain strictly 0 (OFF) on migration */
        return true;
    }

    if (magic != UX_CFG_MAGIC_V2 || ver != UX_CFG_VERSION_V2 || len < 32u) {
        return false;
    }
    uint32_t stored_crc = read_le32(buf + 28u);
    if (stored_crc != unlocks_crc32(buf, 28u)) {
        return false;
    }

    UxUnlocksCfg tmp;
    unlocks_cfg_set_defaults(&tmp);
    tmp.legacy_v052_mode  = read_le32(buf + 8u);
    tmp.usb_c_unlock      = buf[12];
    tmp.focus_box_color   = buf[13];
    tmp.focus_box_border  = buf[14];
    tmp.disable_auto_dx   = buf[15];
    tmp.hl_extra_sixths   = (int8_t)buf[16];
    tmp.fn3_action        = buf[17];
    tmp.fn3_hold_fn1_only = buf[18];
    tmp.reserved0         = buf[19];
    tmp.reserved1         = read_le32(buf + 20u);
    tmp.reserved2         = read_le32(buf + 24u);
    tmp.crc32             = stored_crc;

    if (!unlocks_cfg_validate(&tmp)) {
        unlocks_cfg_set_defaults(out);
        return false;
    }
    out->magic             = tmp.magic;
    out->version           = tmp.version;
    out->legacy_v052_mode  = tmp.legacy_v052_mode;
    out->usb_c_unlock      = tmp.usb_c_unlock;
    out->focus_box_color   = tmp.focus_box_color;
    out->focus_box_border  = tmp.focus_box_border;
    out->disable_auto_dx   = 0;
    out->hl_extra_sixths   = tmp.hl_extra_sixths;
    out->fn3_action        = tmp.fn3_action == FN3_ACTION_RESERVED_3 ? 0u : tmp.fn3_action;
    out->fn3_hold_fn1_only = tmp.fn3_hold_fn1_only;
    out->reserved0         = tmp.reserved0;
    out->reserved1         = tmp.reserved1;
    out->reserved2         = tmp.reserved2;
    out->crc32             = tmp.crc32;
    return true;
}

void unlocks_gate_init(UnlocksRuntimeGate *gate) {
    if (!gate) {
        return;
    }
    gate->magic             = UNLOCKS_GATE_MAGIC;
    gate->card_mounted      = 0u;
    gate->safe_bypass       = 0u;
    gate->quiesced          = 0u;
    gate->usb_c_unlock      = 0u;
    gate->focus_box_color   = (uint32_t)F2_AF_COLOR_STOCK;
    gate->focus_box_border  = 1u;
    gate->disable_auto_dx   = 0u;
    gate->hl_extra_sixths   = 0;
    gate->fn3_action        = (uint32_t)FN3_ACTION_OFF;
    gate->fn3_hold_fn1_only = 0u;
    gate->reserved          = 0u;
    gate->fn_usb_pb_ok      = 0u;
    gate->fn_usb_subview    = 0u;
    gate->fn_usb_movie      = 0u;
    gate->fn_f2_draw_bar    = 0u;
    gate->fn_hl_program     = 0u;
    gate->fn_hl_direct      = 0u;
    gate->fn_fn3_filter     = 0u;
    atomic_init(&gate->wind_trace, 0u);
}

void unlocks_gate_apply_cfg(UnlocksRuntimeGate *gate, const UxUnlocksCfg *cfg) {
    if (!gate) {
        return;
    }
    if (!cfg || !unlocks_cfg_validate(cfg)) {
        unlocks_gate_on_card_eject(gate);
        return;
    }
    gate->magic             = UNLOCKS_GATE_MAGIC;
    gate->usb_c_unlock      = (uint32_t)cfg->usb_c_unlock;
    gate->focus_box_color   = (uint32_t)cfg->focus_box_color;
    gate->focus_box_border  = (uint32_t)cfg->focus_box_border;
    gate->disable_auto_dx   = 0;
    gate->hl_extra_sixths   = (int32_t)cfg->hl_extra_sixths;
    gate->fn3_action        = (uint32_t)cfg->fn3_action;
    gate->fn3_hold_fn1_only = (uint32_t)cfg->fn3_hold_fn1_only;
    gate->card_mounted      = 1u;
}

void unlocks_gate_on_card_eject(UnlocksRuntimeGate *gate) {
    if (!gate) {
        return;
    }
    /* Instant stock restore: clear mounted flag AND zero every feature knob */
    gate->card_mounted      = 0u;
    gate->usb_c_unlock      = 0u;
    gate->focus_box_color   = (uint32_t)F2_AF_COLOR_STOCK;
    gate->disable_auto_dx   = 0u;
    gate->hl_extra_sixths   = 0;
    gate->fn3_action        = (uint32_t)FN3_ACTION_OFF;
    gate->fn3_hold_fn1_only = 0u;
}

void unlocks_gate_set_safe_bypass(UnlocksRuntimeGate *gate, bool bypass) {
    if (!gate) {
        return;
    }
    gate->safe_bypass = bypass ? 1u : 0u;
}

void unlocks_gate_set_quiesced(UnlocksRuntimeGate *gate, bool quiesced) {
    if (!gate) {
        return;
    }
    gate->quiesced = quiesced ? 1u : 0u;
}

bool unlocks_gate_is_live(const UnlocksRuntimeGate *gate) {
    if (!gate) {
        return false;
    }
    return gate->magic == UNLOCKS_GATE_MAGIC &&
           gate->card_mounted != 0u &&
           gate->safe_bypass == 0u &&
           gate->quiesced == 0u;
}
