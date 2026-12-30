#ifndef KONESTRA_V060_FOCUS_BOX_COLOR_H
#define KONESTRA_V060_FOCUS_BOX_COLOR_H

#include "unlocks_cfg.h"

/*
 * Feature 2: High-Contrast Idle Focus Box Color (Nikon Z5II C 1.20)
 *
 * Community references audited:
 *   - QHXWL/zf-mods (docs/features/focus-box-color.md & 40-focus-box-color.json)
 *   - M6GA-Fenestra / d158689a audit (+1U U56)
 *
 * Verified Z5II C 1.20 C 1.20 ROM internals:
 *   - AF State Color Table: 0x429910A8 (24 states x 21 area modes x 8B)
 *     Exact Idle-Only State Bitmask: 0x000A0821u = states {0, 5, 11, 17, 19}
 *     Locked-AF Green states {3, 8, 16, 22} (code=2) and AF-Warning/Searching Red
 *     states (code=6) are NEVER modified!
 *   - Palette Table (ROM source): 0x44892F60 (30 stock entries x 4B big-endian RRGGBBAA)
 *     DRAM Palette Pointers (14 buffers x 256 entries each): 0x0A030641B0[0..13]
 *       [0]  0x00000000 Transparent (erase)
 *       [1]  0xFF0000B3 Stock Idle Red (70% alpha)
 *       [2]  0x00FF00FF Locked-AF Pure Green (UNTOUCHED)
 *       [3]  0xFFFF00FF Tracking Yellow (UNTOUCHED)
 *       [5]  0x000000FF Pure Black (100% opaque - used for 1px dark border!)
 *       [6]  0xD8D8D8FF Native Light White (remapped idle color from 0x4038D308)
 *       [7]  0xFF0000FF AF-Warning / Searching Pure Red (UNTOUCHED)
 *       [15] 0xFFFFFFFF Pure White (100% opaque - High-Contrast White mode)
 *       [25] 0x363636FF Warm Display Light White
 *       [30] 0x00FFFFFF Vivid Cyan (injected into unused DRAM slot 30)
 *       [31] 0x003F3FFF Warm Display Cyan (injected into unused DRAM slot 31)
 *   - ALL 3 hook sites sit inside ONE single NOR unit (U56 = +1U):
 *       0x4038D308 (U56): F2_af_state_color      (stp w10, w11, [x19, #12]; preserves cmp w22, #0x12!)
 *       0x40389330 (U56): F2_af_box_draw_fresh   (BL 0x403FDFA8; LCD screen=1 & EVF screen=2)
 *       0x403895A0 (U56): F2_af_box_draw_cached  (BL 0x403FDFA8; cached-rect redraw on LCD & EVF)
 */

#define Z5II_AF_IDLE_STATE_MASK  0x000A0821u /* bits {0, 5, 11, 17, 19} */
#define Z5II_AF_STATE_COUNT      24u

/* Logical color IDs in 0x429910A8 */
#define Z5II_AF_LOGIC_IDLE_RED   1u
#define Z5II_AF_LOGIC_LOCK_GREEN 2u
#define Z5II_AF_LOGIC_WHITE_SLOT 5u
#define Z5II_AF_LOGIC_WARN_RED   6u

/* Palette enum indices passed in w5 to 0x403FDFA8 */
#define Z5II_PAL_TRANSPARENT     0u
#define Z5II_PAL_LOCK_GREEN      2u
#define Z5II_PAL_PURE_BLACK      5u
#define Z5II_PAL_IDLE_WHITE_NORM 6u
#define Z5II_PAL_WARN_RED        7u
#define Z5II_PAL_PURE_WHITE      15u
#define Z5II_PAL_IDLE_WHITE_WARM 25u
#define Z5II_PAL_CYAN_NORM       30u
#define Z5II_PAL_CYAN_WARM       31u

#define Z5II_PAL_BUFFER_COUNT    14u
#define Z5II_PAL_ENTRIES_MAX     256u
#define Z5II_DRAM_PTR_MIN        0x0A00000000ULL
#define Z5II_DRAM_PTR_MAX        0x0A40000000ULL

/* Screen bitmask passed in w0 to 0x403FDFA8 */
#define Z5II_SCREEN_LCD          1u
#define Z5II_SCREEN_EVF          2u
#define Z5II_SCREEN_HDMI         4u

/* Verified layout of x3 (&dims at sp+0x8c) and x4 (&rect at sp+0x60) */
typedef struct {
    int16_t width;
    int16_t height;
} F2ScreenDims;

typedef struct {
    int16_t x0;
    int16_t y0;
    int16_t x1;
    int16_t y1;
} F2BoxRect;

typedef void (*F2StockDrawRectFn)(uint32_t screen,
                                  uint32_t kind,
                                  void *fb,
                                  const F2ScreenDims *dims,
                                  const F2BoxRect *rect,
                                  uint32_t color_enum);

typedef struct {
    const UnlocksRuntimeGate *gate;
    F2StockDrawRectFn         stock_draw_rect; /* 0x403FDFA8 */
    uint8_t                 **palette_ptrs;    /* 0x0A030641B0[0..13] */
    uint32_t                  palette_count;
    bool                      strict_dram_ptr_check; /* true on real Z5II DDR; false on host heap tests */
    uint8_t saved[14][8];
    uint8_t *owner[14];

    bool                      cyan_palette_seeded;
    bool                      border_drawn_ever;
    uint32_t                  state_remaps;
    uint32_t                  border_draws;
    uint32_t                  white_draws;
    uint32_t                  cyan_draws;
    uint32_t                  passthrough_draws;
    uint32_t                  expanded_erases;
} FocusBoxColorCtx;

void focus_box_init(FocusBoxColorCtx *ctx,
                    const UnlocksRuntimeGate *gate,
                    F2StockDrawRectFn stock_draw_rect,
                    uint8_t **palette_ptrs,
                    uint32_t palette_count,
                    bool strict_dram_ptr_check);

/*
 * Hook 1 (0x4038D308): Filters logical AF color code w10 using AF state index w9 (0..23).
 * ONLY remaps idle states (mask 0x000A0821) whose stock code is 1 -> 5 (White framebuffer slot).
 */
uint32_t focus_box_filter_state_color(FocusBoxColorCtx *ctx,
                                      uint32_t af_state,
                                      uint32_t logic_color);

/* Lazily seeds Cyan slots [30] and [31] into all valid DRAM palette tables */
void focus_box_restore(FocusBoxColorCtx *ctx);
uint32_t focus_box_seed_cyan_palettes(FocusBoxColorCtx *ctx);

/* Computes clamped 1px expanded rectangle for thin dark border or clean ghost-free erase */
void focus_box_expand_rect_1px(const F2ScreenDims *dims,
                               const F2BoxRect *in_rect,
                               F2BoxRect *out_rect);

/*
 * Hooks 2 & 3 (0x40389330 fresh draw & 0x403895A0 cached redraw):
 * Draws optional 1px Pure Black outline + Pure White / Vivid Cyan core ONLY for
 * idle AF boxes (enum 6 / Warm 25), leaving Locked Green (2/21) & Warning Red (7/26) untouched.
 */
void focus_box_hook_draw_bar(FocusBoxColorCtx *ctx,
                             uint32_t screen,
                             uint32_t kind,
                             void *fb,
                             const F2ScreenDims *dims,
                             const F2BoxRect *rect,
                             uint32_t color_enum);

#endif /* KONESTRA_V060_FOCUS_BOX_COLOR_H */
