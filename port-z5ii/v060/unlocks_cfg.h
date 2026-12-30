#ifndef KONESTRA_V060_UNLOCKS_CFG_H
#define KONESTRA_V060_UNLOCKS_CFG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Konestra-Z5II v0.6.0 Community Unlocks Configuration & Runtime Gate
 *
 * Design invariants:
 *   1. All 4 unlocks default to 0 (Safe / OFF / 100% Stock behavior).
 *   2. Stored exclusively on SD card (UX.CFG v2 extension; backward-compatible
 *      with v0.5.2 UX.CFG v1 16-byte files) -- ZERO VNVM / SNOR writes!
 *   3. Card-eject, safe_bypass, or quiesced immediately forces ALL gates to 0
 *      (instant stock fallback at NOR trampoline level).
 *   4. Native Nikon menu widgets only: W_PILL (0x20901001) & W_VALUE (0x00101008).
 */

/* Compatible with v053-unified port-z5ii/v050/ux.h */
#define UX_CFG_MAGIC_V1      0x31355855u /* "UX51" */
#define UX_CFG_MAGIC_V2      0x32365855u /* "UX62" */
#define UX_CFG_VERSION_V1    1u
#define UX_CFG_VERSION_V2    2u

/* Native Nikon Z5II UI widget kinds (verified from v053-unified wave_pages.inc) */
#define NIKON_WIDGET_W_PILL  0x20901001u
#define NIKON_WIDGET_W_VALUE 0x00101008u

/* Feature 2: High-contrast idle AF focus box color modes */
typedef enum {
    F2_AF_COLOR_STOCK = 0u, /* Stock Red (0xFF0000B3) */
    F2_AF_COLOR_WHITE = 1u, /* High-Contrast Pure White (0xFFFFFFFF) + 1px Black border */
    F2_AF_COLOR_CYAN  = 2u, /* High-Contrast Vivid Cyan (0x00FFFFFF) + 1px Black border */
    F2_AF_COLOR_COUNT = 3u
} FocusBoxColorMode;

/* Feature 3B: Highlight-Weighted Metering fine-tune extension bounds (sixths of EV) */
#define HL_EXTRA_SIXTHS_MIN  (-12) /* -2.0 EV */
#define HL_EXTRA_SIXTHS_MAX  (+12) /* +2.0 EV */
#define HL_EXTRA_STEP_THIRD  2     /* 1/3 EV step for ergonomic W_VALUE cycling */

/* Feature 4: Virtual Fn3 (Fn1 + Fn2) configurable shortcut targets */
typedef enum {
    FN3_ACTION_OFF             = 0u,
    FN3_ACTION_EMULORA_PREVIEW = 1u,
    FN3_ACTION_FENESTRA_MENU   = 2u,
    FN3_ACTION_FRAME_GUIDES    = 3u,
    FN3_ACTION_BATTERY_HUD     = 4u,
    FN3_ACTION_COUNT           = 5u
} Fn3ShortcutAction;

/*
 * Persisted UX.CFG v2 record (32 bytes, little-endian, CRC-32 protected).
 * All new fields default to 0 (Safe / OFF).
 */
typedef struct {
    uint32_t magic;              /* UX_CFG_MAGIC_V2 */
    uint32_t version;            /* UX_CFG_VERSION_V2 */
    uint32_t legacy_v052_mode;   /* Preserved v0.5.2 UX_ALL bitmask (bits 0..5) */
    uint8_t  usb_c_unlock;       /* 0=OFF (Stock), 1=ON (Playback/Control/Movie-Rec while idle USB) */
    uint8_t  focus_box_color;    /* FocusBoxColorMode: 0=Stock, 1=White, 2=Cyan */
    uint8_t  focus_box_border;   /* 0=No dark border, 1=1px Pure Black border (auto-enabled for White/Cyan) */
    uint8_t  disable_auto_dx;    /* 0=OFF (Stock Auto DX Crop), 1=ON (Allow FX full-frame on DX lens) */
    int8_t   hl_extra_sixths;    /* [-12..+12] sixths of EV (-2.0..+2.0 EV), RAM/SD-only, 0=Stock */
    uint8_t  fn3_action;         /* Fn3ShortcutAction: 0=OFF, 1..4=shortcut */
    uint8_t  fn3_hold_fn1_only;  /* 0=Bidirectional chord or Fn1+Fn2, 1=Strict Fn1-held + Fn2-press */
    uint8_t  reserved0;          /* Must be 0 */
    uint32_t reserved1;          /* Must be 0 */
    uint32_t reserved2;          /* Must be 0 */
    uint32_t crc32;              /* IEEE 802.3 CRC-32 over preceding 28 bytes */
} UxUnlocksCfg;

/*
 * Live runtime gate read directly by U31 AArch64 NOR trampolines and DDR handlers.
 * Fixed layout & offsets are shared with asm/nor_trampolines.S!
 *
 * Offsets (verified by _Static_assert in unlocks_cfg.c):
 *   +0x00: uint32_t magic            (0x56303630 = "V060")
 *   +0x04: uint32_t card_mounted     (1=SD mounted & runtime active, 0=card ejected -> INSTANT STOCK)
 *   +0x08: uint32_t safe_bypass      (1=safe-mode bypass active -> INSTANT STOCK)
 *   +0x0C: uint32_t quiesced         (1=shutdown/unmount quiesce -> INSTANT STOCK)
 *   +0x10: uint32_t usb_c_unlock     (0 or 1)
 *   +0x14: uint32_t focus_box_color  (0=Stock, 1=White, 2=Cyan)
 *   +0x18: uint32_t focus_box_border (0 or 1)
 *   +0x1C: uint32_t disable_auto_dx  (0 or 1)
 *   +0x20: int32_t  hl_extra_sixths  (-12..+12)
 *   +0x24: uint32_t fn3_action       (0..4)
 *   +0x28: uint32_t fn3_hold_fn1_only(0 or 1)
 *   +0x2C: uint32_t reserved
 *   +0x30: uintptr_t fn_usb_pb_ok    (DDR C handler for 0x404059E8)
 *   +0x38: uintptr_t fn_usb_subview  (DDR C handler for 0x4062C8D4..0x4062CBE0)
 *   +0x40: uintptr_t fn_usb_movie    (DDR C handler for 0x40D462B8)
 *   +0x48: uintptr_t fn_f2_draw_bar  (DDR C handler for 0x40389330 & 0x403895A0)
 *   +0x50: uintptr_t fn_hl_program   (DDR C handler for 0x40D7C818)
 *   +0x58: uintptr_t fn_hl_direct    (DDR C handler for 0x40D7EE68 & 0x40D84140)
 *   +0x60: uintptr_t fn_fn3_filter   (DDR C handler for 0x40D2AB8C)
 *   +0x68: uintptr_t fn_reserved
 */
#define UNLOCKS_GATE_MAGIC 0x56303630u

typedef struct {
    uint32_t  magic;
    uint32_t  card_mounted;
    uint32_t  safe_bypass;
    uint32_t  quiesced;
    uint32_t  usb_c_unlock;
    uint32_t  focus_box_color;
    uint32_t  focus_box_border;
    uint32_t  disable_auto_dx;
    int32_t   hl_extra_sixths;
    uint32_t  fn3_action;
    uint32_t  fn3_hold_fn1_only;
    uint32_t  reserved;
    uintptr_t fn_usb_pb_ok;
    uintptr_t fn_usb_subview;
    uintptr_t fn_usb_movie;
    uintptr_t fn_f2_draw_bar;
    uintptr_t fn_hl_program;
    uintptr_t fn_hl_direct;
    uintptr_t fn_fn3_filter;
    uintptr_t fn_reserved;
} UnlocksRuntimeGate;

/* Nikon native menu descriptor for v0.6.0 Community Unlocks subpage */
typedef struct {
    uint8_t     id;
    uint32_t    widget_kind; /* NIKON_WIDGET_W_PILL or NIKON_WIDGET_W_VALUE */
    const char *label_en;
    const char *label_zh;
    const char *help_en;     /* [?] Nikon help text */
    const char *help_zh;
} UnlocksMenuItem;

#define UNLOCKS_MENU_ITEM_COUNT 5u

/* Config lifecycle & serialization */
uint32_t unlocks_crc32(const void *data, size_t len);
void unlocks_cfg_set_defaults(UxUnlocksCfg *cfg);
bool unlocks_cfg_validate(const UxUnlocksCfg *cfg);
size_t unlocks_cfg_encode(const UxUnlocksCfg *cfg, uint8_t *out, size_t cap);
/* Decodes UX.CFG v2 or legacy v1 (migrating v1 safely with all v0.6.0 unlocks=0) */
bool unlocks_cfg_decode(const uint8_t *buf, size_t len, UxUnlocksCfg *out);

/* Runtime gate sync & safety transitions */
void unlocks_gate_init(UnlocksRuntimeGate *gate);
void unlocks_gate_apply_cfg(UnlocksRuntimeGate *gate, const UxUnlocksCfg *cfg);
void unlocks_gate_on_card_eject(UnlocksRuntimeGate *gate);
void unlocks_gate_set_safe_bypass(UnlocksRuntimeGate *gate, bool bypass);
void unlocks_gate_set_quiesced(UnlocksRuntimeGate *gate, bool quiesced);
bool unlocks_gate_is_live(const UnlocksRuntimeGate *gate);

/* Menu descriptors & formatting helpers */
const UnlocksMenuItem *unlocks_menu_items(size_t *out_count);
const char *unlocks_focus_box_label_en(uint32_t mode);
const char *unlocks_focus_box_label_zh(uint32_t mode);
const char *unlocks_fn3_action_label_en(uint32_t action);
const char *unlocks_fn3_action_label_zh(uint32_t action);
int32_t unlocks_hl_cycle_third_ev(int32_t cur_sixths, int32_t dir);

#endif /* KONESTRA_V060_UNLOCKS_CFG_H */
