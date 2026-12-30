#include "focus_box_color.h"

void focus_box_init(FocusBoxColorCtx *ctx,
                    const UnlocksRuntimeGate *gate,
                    F2StockDrawRectFn stock_draw_rect,
                    uint8_t **palette_ptrs,
                    uint32_t palette_count,
                    bool strict_dram_ptr_check) {
    if (!ctx) {
        return;
    }
    for (unsigned i=0;i<14;i++) ctx->owner[i]=NULL;
    ctx->gate                  = gate;
    ctx->stock_draw_rect       = stock_draw_rect;
    ctx->palette_ptrs          = palette_ptrs;
    ctx->palette_count         = (palette_count > Z5II_PAL_BUFFER_COUNT)
                                     ? Z5II_PAL_BUFFER_COUNT
                                     : palette_count;
    ctx->strict_dram_ptr_check = strict_dram_ptr_check;
    ctx->cyan_palette_seeded   = false;
    ctx->border_drawn_ever     = false;
    ctx->state_remaps          = 0u;
    ctx->border_draws          = 0u;
    ctx->white_draws           = 0u;
    ctx->cyan_draws            = 0u;
    ctx->passthrough_draws     = 0u;
    ctx->expanded_erases       = 0u;
}

static uint32_t active_color_mode(const FocusBoxColorCtx *ctx) {
    if (!ctx || !unlocks_gate_is_live(ctx->gate)) {
        return (uint32_t)F2_AF_COLOR_STOCK;
    }
    uint32_t mode = ctx->gate->focus_box_color;
    if (mode >= (uint32_t)F2_AF_COLOR_COUNT) {
        return (uint32_t)F2_AF_COLOR_STOCK;
    }
    return mode;
}

uint32_t focus_box_filter_state_color(FocusBoxColorCtx *ctx,
                                      uint32_t af_state,
                                      uint32_t logic_color) {
    uint32_t mode = active_color_mode(ctx);
    if (mode == (uint32_t)F2_AF_COLOR_STOCK) {
        return logic_color;
    }
    /* Strict idle-only guard: locked green (2) & warning/searching red (6) never pass */
    if (logic_color != Z5II_AF_LOGIC_IDLE_RED) {
        return logic_color;
    }
    if (af_state >= Z5II_AF_STATE_COUNT) {
        return logic_color;
    }
    if (((Z5II_AF_IDLE_STATE_MASK >> af_state) & 1u) == 0u) {
        return logic_color;
    }
    ctx->state_remaps++;
    return Z5II_AF_LOGIC_WHITE_SLOT;
}

static bool ptr_is_writable_palette(const FocusBoxColorCtx *ctx, const uint8_t *p) {
    if (!p) {
        return false;
    }
    if (!ctx->strict_dram_ptr_check) {
        return true;
    }
    uintptr_t addr = (uintptr_t)p;
    uintptr_t base = UINT64_C(0xA1A518400);
    if (addr >= UINT64_C(0xE00000000)) addr -= UINT64_C(0x400000000);
    return addr >= base && addr <= base+13*0x400 && !(addr & 0x3ff);
}

static void clean_dcache_line_if_arm64(const void *addr) {
#if defined(__aarch64__) && !defined(UNLOCKS_NO_CACHE_OPS)
    __asm__ volatile("dc cvac, %0" :: "r"(addr) : "memory");
#else
    (void)addr;
#endif
}

static void dsb_if_arm64(void) {
#if defined(__aarch64__) && !defined(UNLOCKS_NO_CACHE_OPS)
    __asm__ volatile("dsb sy" ::: "memory");
#endif
}

static const uint8_t cyan[2][8] = {
    {0,255,255,255, 0,63,63,255},
    {0xb2,0xab,1,255, 0x2c,0x8a,0x61,255}
};

void focus_box_restore(FocusBoxColorCtx *ctx) {
    for (unsigned i=0;i<ctx->palette_count;i++) {
        uint8_t *p=ctx->owner[i];
        if (!p) continue;
        bool owned=true;
        for (unsigned j=0;j<8;j++) owned &= p[j]==cyan[i>=7][j];
        if (owned) {
            for (unsigned j=0;j<8;j++) p[j]=ctx->saved[i][j];
            if ((uintptr_t)p < UINT64_C(0xE00000000)) clean_dcache_line_if_arm64(p);
        }
        ctx->owner[i]=NULL;
    }
    dsb_if_arm64();
    ctx->cyan_palette_seeded=false;
}

uint32_t focus_box_seed_cyan_palettes(FocusBoxColorCtx *ctx) {
    if (!ctx || !ctx->palette_ptrs || !ctx->palette_count) return 0;
    for (unsigned i=0;i<ctx->palette_count;i++) {
        uint8_t *pal=ctx->palette_ptrs[i];
        uintptr_t va=(uintptr_t)pal;
        if (!ptr_is_writable_palette(ctx,pal) ||
            (ctx->strict_dram_ptr_check &&
             (va & ~UINT64_C(0x400000000)) != UINT64_C(0xA1A518400)+0x400*i)) return 0;
    }
    for (unsigned i=0;i<ctx->palette_count;i++) {
        uint8_t *p=ctx->palette_ptrs[i]+4*Z5II_PAL_CYAN_NORM;
        if (ctx->owner[i]) continue;
        for (unsigned j=0;j<8;j++) {
            ctx->saved[i][j]=p[j];
            p[j]=cyan[i>=7][j];
        }
        ctx->owner[i]=p;
        if ((uintptr_t)p < UINT64_C(0xE00000000)) clean_dcache_line_if_arm64(p);
    }
    dsb_if_arm64();
    ctx->cyan_palette_seeded=true;
    return ctx->palette_count;
}

void focus_box_expand_rect_1px(const F2ScreenDims *dims,
                               const F2BoxRect *in_rect,
                               F2BoxRect *out_rect) {
    if (!in_rect || !out_rect) {
        return;
    }
    int32_t max_x = (dims && dims->width > 1) ? ((int32_t)dims->width - 1) : 32767;
    int32_t max_y = (dims && dims->height > 1) ? ((int32_t)dims->height - 1) : 32767;

    int32_t x0 = (int32_t)in_rect->x0 - 1;
    int32_t y0 = (int32_t)in_rect->y0 - 1;
    int32_t x1 = (int32_t)in_rect->x1 + 1;
    int32_t y1 = (int32_t)in_rect->y1 + 1;

    if (x0 < 0) {
        x0 = 0;
    }
    if (y0 < 0) {
        y0 = 0;
    }
    if (x1 > max_x) {
        x1 = max_x;
    }
    if (y1 > max_y) {
        y1 = max_y;
    }
    if (x0 > x1) {
        x0 = x1;
    }
    if (y0 > y1) {
        y0 = y1;
    }

    out_rect->x0 = (int16_t)x0;
    out_rect->y0 = (int16_t)y0;
    out_rect->x1 = (int16_t)x1;
    out_rect->y1 = (int16_t)y1;
}

void focus_box_hook_draw_bar(FocusBoxColorCtx *ctx,
                             uint32_t screen,
                             uint32_t kind,
                             void *fb,
                             const F2ScreenDims *dims,
                             const F2BoxRect *rect,
                             uint32_t color_enum) {
    if (!ctx || !ctx->stock_draw_rect) {
        return;
    }

    uint32_t mode = active_color_mode(ctx);

    /*
     * Transparent erase path (color_enum == 0):
     * If a 1px dark border was ever drawn, expand the erase rect by 1px even right
     * after mode switches back to Stock so zero 1px dark border ghosts can remain!
     */
    if (color_enum == Z5II_PAL_TRANSPARENT) {
        if ((mode != (uint32_t)F2_AF_COLOR_STOCK || ctx->border_drawn_ever) && rect) {
            F2BoxRect expanded;
            focus_box_expand_rect_1px(dims, rect, &expanded);
            ctx->expanded_erases++;
            ctx->stock_draw_rect(screen, kind, fb, dims, &expanded, Z5II_PAL_TRANSPARENT);
            return;
        }
        ctx->passthrough_draws++;
        ctx->stock_draw_rect(screen, kind, fb, dims, rect, color_enum);
        return;
    }

    /* Stock OFF / card ejected -> bit-exact stock call */
    if (mode == (uint32_t)F2_AF_COLOR_STOCK) {
        ctx->passthrough_draws++;
        ctx->stock_draw_rect(screen, kind, fb, dims, rect, color_enum);
        return;
    }

    /* ONLY idle AF boxes remapped by hook 1 arrive as enum 6 (Normal) or 25 (Warm).
     * Locked-AF Green (2/21), Warning Red (7/26), Tracking Yellow (3/22) pass untouched! */
    bool is_warm = (color_enum == Z5II_PAL_IDLE_WHITE_WARM);
    bool is_idle = (color_enum == Z5II_PAL_IDLE_WHITE_NORM) || is_warm;
    if (!is_idle || !rect) {
        ctx->passthrough_draws++;
        ctx->stock_draw_rect(screen, kind, fb, dims, rect, color_enum);
        return;
    }

    uint32_t target_color = color_enum;
    if (mode == (uint32_t)F2_AF_COLOR_WHITE) {
        target_color = is_warm ? Z5II_PAL_IDLE_WHITE_WARM : Z5II_PAL_PURE_WHITE;
        ctx->white_draws++;
    } else if (mode == (uint32_t)F2_AF_COLOR_CYAN) {
        if (!ctx->cyan_palette_seeded) {
            (void)focus_box_seed_cyan_palettes(ctx);
        }
        if (ctx->cyan_palette_seeded) {
            target_color = is_warm ? Z5II_PAL_CYAN_WARM : Z5II_PAL_CYAN_NORM;
            ctx->cyan_draws++;
        } else {
            /* Safe fallback if palette table not yet initialized: Pure White instead of broken index */
            target_color = is_warm ? Z5II_PAL_IDLE_WHITE_WARM : Z5II_PAL_PURE_WHITE;
            ctx->white_draws++;
        }
    }

    /* Optional 1px thin Pure Black border for crisp legibility on bright snow/sky (both LCD & EVF) */
    if (ctx->gate && ctx->gate->focus_box_border != 0u) {
        F2BoxRect border_rect;
        focus_box_expand_rect_1px(dims, rect, &border_rect);
        ctx->border_drawn_ever = true;
        ctx->border_draws++;
        ctx->stock_draw_rect(screen, kind, fb, dims, &border_rect, Z5II_PAL_PURE_BLACK);
    }

    ctx->stock_draw_rect(screen, kind, fb, dims, rect, target_color);
}
