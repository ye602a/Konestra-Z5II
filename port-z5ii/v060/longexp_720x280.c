#include "longexp_720x280.h"
#include "longexp_assets.inc"

/* 16x1 solid 0xFF strip in .rodata (stride = align16(16)*1 = 16 B) for flat fills */
static const uint8_t k_solid16_a8[16] = {
    255u,255u,255u,255u,255u,255u,255u,255u,
    255u,255u,255u,255u,255u,255u,255u,255u
};

/*
 * Exact FPW UIKIT (atelier/mod.rs) optical darkroom palettes (0xRRGGBBAA for 0x402F1F14):
 *   1. Darkroom (Obsidian 暗房): matte #0D0D0E, warm archival white #F4F2ED, FPW vermilion #E04426
 *   2. AstroNight (星野): deep #0E0809, warm Nikon amber-gold #F5D6A6, amber #E8A838, crimson #E2442F
 */
typedef struct {
    uint32_t shell_bg;        /* Matte outer shell fill (2B Vernier) */
    uint32_t well_bg;         /* Recessed vernier drum trough fill */
    uint32_t ink_color;       /* Primary VG_A_8 plane paint (hero, labels, ticks, bezels) */
    uint32_t signal_color;    /* Vernier razor needle, caret, breathing dot, 0s jewel */
    uint32_t danger_color;    /* LENR 45-deg crimson hatch, warning ticks, over-target alert */
    uint32_t traversed_fill;  /* Subtle optical traversed wash to the left of center needle */
    uint32_t danger_wash;     /* Translucent LENR danger zone wash to the right of center needle */
    uint8_t hero_alpha;       /* Primary hero numeral coverage */
    uint8_t ink2_alpha;       /* Title / major label coverage */
    uint8_t ink3_alpha;       /* Secondary meta / scale number coverage */
    uint8_t bezel_alpha;      /* Subtle hairline bezel alpha */
} Le720Theme;

static const Le720Theme k_themes[2] = {
    /* 1: 暗房 Darkroom — FPW Atelier Obsidian */
    {
        0x0D0D0EF7u, /* shell_bg:       #0D0D0E @ 97% */
        0x08080AFFu, /* well_bg:        #08080A @ 100% */
        0xF4F2EDFFu, /* ink_color:      warm archival white #F4F2ED */
        0xE04426FFu, /* signal_color:   FPW Atelier vermilion #E04426 */
        0xE04426FFu, /* danger_color:   FPW Atelier vermilion #E04426 */
        0xF4F2ED13u, /* traversed_fill: rgba(244,242,237,0.075) */
        0xE0442624u, /* danger_wash:    rgba(224,68,38,0.14) */
        244u, 212u, 152u, 32u
    },
    /* 2: 星野 AstroNight — FPW Atelier AstroNight */
    {
        0x0E0809F7u, /* shell_bg:       #0E0809 @ 97% */
        0x090405FFu, /* well_bg:        #090405 @ 100% */
        0xF5D6A6FFu, /* ink_color:      warm amber-gold #F5D6A6 */
        0xE8A838FFu, /* signal_color:   optical amber #E8A838 */
        0xE2442FFFu, /* danger_color:   dedicated crimson #E2442F */
        0xF5D6A614u, /* traversed_fill: rgba(245,214,166,0.078) */
        0xE2442F28u, /* danger_wash:    rgba(226,68,47,0.16) */
        244u, 216u, 168u, 42u
    }
};

/* ---------- Pure Integer Math & VG_A_8 Alpha Helpers (Zero libm, Zero Heap) ---------- */

static inline int iabs32(int v) {
    return v < 0 ? -v : v;
}

static uint32_t isqrt64(uint64_t n) {
    if (n == 0u) return 0u;
    uint64_t x = n;
    uint64_t y = (x + 1u) >> 1;
    while (y < x) {
        x = y;
        y = (x + n / x) >> 1;
    }
    return (uint32_t)x;
}

static inline uint32_t scale_rgba_alpha(uint32_t rgba, uint32_t op_q8) {
    if (op_q8 >= 255u) return rgba;
    uint32_t a = ((rgba & 0xFFu) * op_q8 + 127u) / 255u;
    return (rgba & 0xFFFFFF00u) | a;
}

static inline void plot_over(uint8_t *plane, int x, int y, uint32_t a) {
    if ((unsigned)x < LE720_W && (unsigned)y < LE720_H && a > 0u) {
        uint8_t *dst = &plane[(size_t)y * LE720_STRIDE + (size_t)x];
        if (a > 255u) a = 255u;
        uint32_t prev = *dst;
        uint32_t out = a + ((prev * (255u - a) + 127u) / 255u);
        *dst = (uint8_t)(out > 255u ? 255u : out);
    }
}

static void draw_hline(uint8_t *plane, int x0, int x1, int y, uint32_t alpha) {
    if (x0 < 0) x0 = 0;
    if (x1 >= (int)LE720_W) x1 = (int)LE720_W - 1;
    for (int x = x0; x <= x1; x++) {
        plot_over(plane, x, y, alpha);
    }
}

static void draw_vline(uint8_t *plane, int x, int y0, int y1, uint32_t alpha) {
    if (y0 < 0) y0 = 0;
    if (y1 >= (int)LE720_H) y1 = (int)LE720_H - 1;
    for (int y = y0; y <= y1; y++) {
        plot_over(plane, x, y, alpha);
    }
}

/* Sub-pixel Q4 anti-aliased vertical stroke (width_q4 in 1/16 px, smooth 30/60 Hz motion) */
static void draw_vline_q4(uint8_t *plane, int cx_q4, int y0, int y1,
                          int half_w_q4, uint32_t alpha) {
    if (alpha == 0u) return;
    int left_q4 = cx_q4 - half_w_q4;
    int right_q4 = cx_q4 + half_w_q4;
    int px0 = left_q4 >> 4;
    int px1 = (right_q4 - 1) >> 4;
    for (int px = px0; px <= px1; px++) {
        int a0 = (px << 4);
        int a1 = a0 + 16;
        int lo = (left_q4 > a0) ? left_q4 : a0;
        int hi = (right_q4 < a1) ? right_q4 : a1;
        if (hi > lo) {
            uint32_t cov_a = (alpha * (uint32_t)(hi - lo) + 8u) >> 4;
            if (cov_a > 0u) {
                draw_vline(plane, px, y0, y1, cov_a);
            }
        }
    }
}

/* Crisp rounded-rectangle hairline bezel drawn directly in Q4 analytical AA */
static void draw_round_rect_border(uint8_t *plane, int x, int y, int w, int h,
                                   int r, uint32_t alpha) {
    int x0 = x, y0 = y, x1 = x + w - 1, y1 = y + h - 1;
    draw_hline(plane, x0 + r, x1 - r, y0, alpha);
    draw_hline(plane, x0 + r, x1 - r, y1, alpha);
    draw_vline(plane, x0, y0 + r, y1 - r, alpha);
    draw_vline(plane, x1, y0 + r, y1 - r, alpha);

    int r_q4 = r << 4;
    for (int dy = 0; dy <= r; dy++) {
        for (int dx = 0; dx <= r; dx++) {
            int gx = (r - dx) << 4;
            int gy = (r - dy) << 4;
            int dist = (int)isqrt64((uint64_t)((int64_t)gx * gx + (int64_t)gy * gy));
            int err = iabs32(dist - r_q4);
            if (err < 18) {
                uint32_t cov = (uint32_t)(((18 - err) * 255) / 18);
                uint32_t a = (cov * alpha + 127u) / 255u;
                plot_over(plane, x0 + dx, y0 + dy, a);
                plot_over(plane, x1 - dx, y0 + dy, a);
                plot_over(plane, x0 + dx, y1 - dy, a);
                plot_over(plane, x1 - dx, y1 - dy, a);
            }
        }
    }
}

/* ---------- Real Google Sans Flex 4x4 Supersampled Scanline Rasterizer ----------
 * TrueType contours (wght=600, opsz=72) normalized to cap_top=8, baseline=240 (cap_span=232).
 * Uses 4 vertical sub-scanlines x exact Q4 horizontal coverage = 64 analytical AA levels.
 * Supports sub-pixel Q4 X positioning so scrolling vernier numerals glide with zero jitter!
 */
typedef struct {
    int16_t x0, y0, x1, y1;
    int8_t dir;
} GsfEdge;

typedef struct {
    int16_t x_q4;
    int8_t dir;
} GsfCross;

static const Le720GsfGlyph *find_gsf_glyph(char ch) {
    for (unsigned i = 0; i < LE720_GSF_COUNT; i++) {
        if (k_gsf_glyphs[i].ch == (uint8_t)ch) {
            return &k_gsf_glyphs[i];
        }
    }
    return NULL;
}

static int gsf_char_adv_q4(char ch, int cap_h) {
    if (ch == ' ') {
        return (cap_h * 16 * 88 + 116) / 232;
    }
    if (ch == '*') {
        return (cap_h * 16 * 120 + 116) / 232;
    }
    const Le720GsfGlyph *g = find_gsf_glyph(ch);
    if (!g) return 0;
    return ((int)g->adv * cap_h * 16 + 116) / 232;
}

static int draw_gsf_glyph_q4(uint8_t *plane, int dst_x_q4, int dst_y, int cap_h,
                             char ch, uint32_t alpha) {
    if (ch == ' ') {
        return dst_x_q4 + gsf_char_adv_q4(' ', cap_h);
    }
    if (ch == '*') {
        /* Genuine Google Sans Flex period elevated to optical center as middot */
        int adv = gsf_char_adv_q4('*', cap_h);
        int dot_w = gsf_char_adv_q4('.', cap_h);
        draw_gsf_glyph_q4(plane, dst_x_q4 + (adv - dot_w) / 2, dst_y - (cap_h * 42) / 100, cap_h, '.', alpha);
        return dst_x_q4 + adv;
    }
    const Le720GsfGlyph *g = find_gsf_glyph(ch);
    if (!g) return dst_x_q4;

    GsfEdge edges[192];
    int n_edges = 0;
    int min_x = (int)LE720_W, max_x = -1;
    int min_y = (int)LE720_H, max_y = -1;
    int dst_y_q4 = dst_y << 4;
    /* Precompute Q8->Q4 scale once per glyph: zero divisions inside contour vertex loop! */
    int sc_q8 = (cap_h * 4096 + 116) / 232;

    const uint8_t *p = &k_gsf_verts[g->off];
    for (unsigned c = 0; c < g->contours; c++) {
        unsigned n_pts = *p++;
        if (n_pts < 3u) {
            p += n_pts * 2u;
            continue;
        }
        int fx_q4 = dst_x_q4 + (((int)p[0] * sc_q8 + 128) >> 8);
        int fy_q4 = dst_y_q4 + ((((int)p[1] - 8) * sc_q8 + 128) >> 8);
        int px_q4 = fx_q4;
        int py_q4 = fy_q4;

        for (unsigned i = 1u; i <= n_pts; i++) {
            int nx_q4, ny_q4;
            if (i < n_pts) {
                nx_q4 = dst_x_q4 + (((int)p[i * 2u] * sc_q8 + 128) >> 8);
                ny_q4 = dst_y_q4 + ((((int)p[i * 2u + 1u] - 8) * sc_q8 + 128) >> 8);
            } else {
                nx_q4 = fx_q4;
                ny_q4 = fy_q4;
            }
            if (ny_q4 != py_q4 && n_edges < 192) {
                GsfEdge *e = &edges[n_edges++];
                if (ny_q4 > py_q4) {
                    e->x0 = (int16_t)px_q4; e->y0 = (int16_t)py_q4;
                    e->x1 = (int16_t)nx_q4; e->y1 = (int16_t)ny_q4;
                    e->dir = 1;
                } else {
                    e->x0 = (int16_t)nx_q4; e->y0 = (int16_t)ny_q4;
                    e->x1 = (int16_t)px_q4; e->y1 = (int16_t)py_q4;
                    e->dir = -1;
                }
                int bx0 = (px_q4 < nx_q4 ? px_q4 : nx_q4) >> 4;
                int bx1 = (px_q4 > nx_q4 ? px_q4 : nx_q4) >> 4;
                int by0 = (int)e->y0 >> 4;
                int by1 = (int)e->y1 >> 4;
                if (bx0 < min_x) min_x = bx0;
                if (bx1 + 1 > max_x) max_x = bx1 + 1;
                if (by0 < min_y) min_y = by0;
                if (by1 > max_y) max_y = by1;
            }
            px_q4 = nx_q4;
            py_q4 = ny_q4;
        }
        p += n_pts * 2u;
    }

    if (n_edges == 0) {
        return dst_x_q4 + gsf_char_adv_q4(ch, cap_h);
    }
    if (min_x < 0) min_x = 0;
    if (max_x >= (int)LE720_W) max_x = (int)LE720_W - 1;
    if (min_y < 0) min_y = 0;
    if (max_y >= (int)LE720_H) max_y = (int)LE720_H - 1;
    int span_w = max_x - min_x + 1;
    if (span_w <= 0 || span_w > 144) {
        return dst_x_q4 + gsf_char_adv_q4(ch, cap_h);
    }

    uint8_t row_cov[144];
    GsfCross cross[32];

    for (int py = min_y; py <= max_y; py++) {
        for (int i = 0; i < span_w; i++) {
            row_cov[i] = 0u;
        }
        for (int sub = 0; sub < 4; sub++) {
            int sy_q4 = (py << 4) + 2 + (sub << 2);
            int nc = 0;
            for (int ei = 0; ei < n_edges; ei++) {
                const GsfEdge *e = &edges[ei];
                if (e->y0 <= sy_q4 && sy_q4 < e->y1 && nc < 32) {
                    int32_t x_q4 = (int32_t)e->x0
                        + ((int32_t)(sy_q4 - e->y0) * (int32_t)(e->x1 - e->x0))
                          / (int32_t)(e->y1 - e->y0);
                    cross[nc].x_q4 = (int16_t)x_q4;
                    cross[nc].dir = e->dir;
                    nc++;
                }
            }
            /* Insertion sort active x-crossings */
            for (int i = 1; i < nc; i++) {
                GsfCross key = cross[i];
                int j = i - 1;
                while (j >= 0 && cross[j].x_q4 > key.x_q4) {
                    cross[j + 1] = cross[j];
                    j--;
                }
                cross[j + 1] = key;
            }
            int winding = 0;
            for (int i = 0; i + 1 < nc; i++) {
                winding += cross[i].dir;
                if (winding != 0) {
                    int xa = cross[i].x_q4;
                    int xb = cross[i + 1].x_q4;
                    if (xb <= xa) continue;
                    int c_lo = min_x << 4;
                    int c_hi = (max_x + 1) << 4;
                    if (xa < c_lo) xa = c_lo;
                    if (xb > c_hi) xb = c_hi;
                    if (xb <= xa) continue;
                    int px0 = xa >> 4;
                    int px1 = (xb - 1) >> 4;
                    if (px0 == px1) {
                        row_cov[px0 - min_x] = (uint8_t)(row_cov[px0 - min_x] + (xb - xa));
                    } else {
                        row_cov[px0 - min_x] = (uint8_t)(row_cov[px0 - min_x] + (16 - (xa & 15)));
                        for (int px = px0 + 1; px < px1; px++) {
                            row_cov[px - min_x] = (uint8_t)(row_cov[px - min_x] + 16);
                        }
                        row_cov[px1 - min_x] = (uint8_t)(row_cov[px1 - min_x] + (((xb - 1) & 15) + 1));
                    }
                }
            }
        }
        for (int i = 0; i < span_w; i++) {
            uint32_t c = row_cov[i];
            if (c > 0u) {
                uint32_t a = (c * alpha + 32u) >> 6;
                plot_over(plane, min_x + i, py, a);
            }
        }
    }
    return dst_x_q4 + gsf_char_adv_q4(ch, cap_h);
}

static int measure_gsf_str_q4(const char *s, int cap_h) {
    int w = 0;
    for (; *s; s++) {
        w += gsf_char_adv_q4(*s, cap_h);
    }
    return w;
}

static int draw_gsf_str_q4(uint8_t *plane, int x_q4, int y, int cap_h,
                           const char *s, uint32_t alpha) {
    for (; *s; s++) {
        x_q4 = draw_gsf_glyph_q4(plane, x_q4, y, cap_h, *s, alpha);
    }
    return x_q4;
}

static int format_uint(char *buf, uint32_t v, int min_digits) {
    char tmp[12];
    int n = 0;
    do {
        tmp[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    } while (v != 0u || n < min_digits);
    for (int i = 0; i < n; i++) {
        buf[i] = tmp[n - 1 - i];
    }
    buf[n] = '\0';
    return n;
}

static int draw_gsf_uint_q4(uint8_t *plane, int x_q4, int y, int cap_h,
                            uint32_t v, int min_digits, uint32_t alpha) {
    char buf[16];
    format_uint(buf, v, min_digits);
    return draw_gsf_str_q4(plane, x_q4, y, cap_h, buf, alpha);
}

/* Stamp 20x20 2-bit gamma-tuned SourceHanSansSC-Medium CJK micro-glyph */
static int draw_cjk(uint8_t *plane, int x, int y, uint32_t idx, uint32_t alpha) {
    static const uint8_t k_q2[4] = { 0u, 78u, 172u, 255u };
    if (idx >= LE720_CJK_COUNT) {
        return x + (int)LE720_CJK_DIM + 2;
    }
    const uint8_t *src = &k_cjk_a4[idx * LE720_CJK_STRIDE_BYTES];
    for (int row = 0; row < (int)LE720_CJK_DIM; row++) {
        for (int col = 0; col < (int)LE720_CJK_DIM; col += 4) {
            uint8_t b = *src++;
            for (int k = 0; k < 4; k++) {
                uint32_t a = k_q2[(b >> (6 - k * 2)) & 3u];
                if (a) {
                    plot_over(plane, x + col + k, y + row, (a * alpha + 127u) / 255u);
                }
            }
        }
    }
    return x + (int)LE720_CJK_DIM + 2;
}

/* ---------- 0x402F3AF4 VG_A_8 Command Emitter ---------- */

static void emit_vg_a8_cmd(Le720CmdList *list, uint32_t native_scale,
                           uint64_t pixels_va, uint32_t buf_w, uint32_t buf_h,
                           int16_t sx0, int16_t sy0, int16_t sx1, int16_t sy1,
                           int16_t dx0, int16_t dy0, int16_t dx1, int16_t dy1,
                           uint32_t color_rrggbbaa, uint32_t op_q8) {
    if (!list || list->count >= LE720_MAX_CMDS ||
        sx0 < 0 || sy0 < 0 || sx0 >= sx1 || sy0 >= sy1 ||
        (uint32_t)sx1 > buf_w || (uint32_t)sy1 > buf_h ||
        dx0 < 0 || dy0 < 0 || dx0 >= dx1 || dy0 >= dy1 ||
        dx1 > (int)LE720_W || dy1 > (int)LE720_H ||
        (native_scale && (dx1-dx0 != sx1-sx0 || dy1-dy0 != sy1-sy0))) {
        return;
    }
    uint32_t col = scale_rgba_alpha(color_rrggbbaa, op_q8);
    if ((col & 0xFFu) == 0u) {
        return;
    }
    Le720VgCmd *c = &list->cmds[list->count++];
    uint8_t *raw = (uint8_t *)c;
    for (size_t i = 0; i < sizeof(*c); i++) {
        raw[i] = 0u;
    }
    c->native_scale = native_scale;
    c->fmt_idx = 7u; /* 0x41F1D268[7] = 0x0B = VG_A_8 */
    c->pixels_va = pixels_va;
    c->src_rect[0] = sx0; c->src_rect[1] = sy0;
    c->src_rect[2] = sx1; c->src_rect[3] = sy1;
    c->dst_rect[0] = (int16_t)(LE720_LCD_X0 + dx0);
    c->dst_rect[1] = (int16_t)(LE720_LCD_Y0 + dy0);
    c->dst_rect[2] = (int16_t)(LE720_LCD_X0 + dx1);
    c->dst_rect[3] = (int16_t)(LE720_LCD_Y0 + dy1);
    c->color_rrggbbaa = col;
    c->flag_34 = 0u;
    c->flag_35 = 0u;
    c->flag_36 = 0u;
    c->src_over_flag = 1u;
    c->buf_w = buf_w;
    c->buf_h = buf_h;
}

static void emit_solid_rect(Le720CmdList *list, int x, int y, int w, int h,
                            uint32_t color, uint32_t op_q8) {
    if (w <= 0 || h <= 0) return;
    emit_vg_a8_cmd(list, 0u, (uint64_t)(uintptr_t)k_solid16_a8, 16u, 1u,
                   0, 0, 16, 1,
                   (int16_t)x, (int16_t)y, (int16_t)(x + w), (int16_t)(y + h), color, op_q8);
}

static inline uint32_t fade_at(int dist) {
    int idx = dist >> 1;
    if (idx < 0) idx = 0;
    if (idx > 166) idx = 166;
    return k_fade_lut[idx];
}

static void emit_sprite(Le720CmdList *list, const uint8_t *sprite, int w, int h,
                        int x, int y, uint32_t color, uint32_t op_q8) {
    emit_vg_a8_cmd(list, 1u, (uint64_t)(uintptr_t)sprite, (uint32_t)w, (uint32_t)h,
                   0, 0, (int16_t)w, (int16_t)h,
                   (int16_t)x, (int16_t)y, (int16_t)(x + w), (int16_t)(y + h), color, op_q8);
}

static void emit_plane_slice(Le720CmdList *list, uint64_t plane_va,
                             int x0, int y0, int x1, int y1, uint32_t color, uint32_t op_q8) {
    emit_vg_a8_cmd(list, 1u, plane_va, LE720_W, LE720_H,
                   (int16_t)x0, (int16_t)y0, (int16_t)x1, (int16_t)y1,
                   (int16_t)x0, (int16_t)y0, (int16_t)x1, (int16_t)y1, color, op_q8);
}

static void emit_rounded_shell_bg(Le720CmdList *list, uint32_t color, uint32_t op_q8) {
    static const uint8_t *const k_corners[4] = { k_corner_tl, k_corner_tr, k_corner_bl, k_corner_br };
    static const int16_t k_cx[4] = { 0, 704, 0, 704 };
    static const int16_t k_cy[4] = { 0, 0, 264, 264 };
    for (unsigned i = 0; i < 4u; i++) {
        emit_sprite(list, k_corners[i], 16, 16, k_cx[i], k_cy[i], color, op_q8);
    }
    emit_solid_rect(list, 16, 0, 688, 280, color, op_q8);
    emit_solid_rect(list, 0, 16, 16, 248, color, op_q8);
    emit_solid_rect(list, 704, 16, 16, 248, color, op_q8);
}

/* ---------- CJK Index Map (matches CJK_CHARS = "长曝光倒计时中降噪已目标达成暗帧按快门结束") ---------- */
enum {
    CJK_CHANG = 0, CJK_PU = 1, CJK_GUANG = 2, CJK_DAO = 3, CJK_JI = 4,
    CJK_SHI = 5, CJK_ZHONG = 6, CJK_JIANG = 7, CJK_ZAO = 8, CJK_YI = 9,
    CJK_MU = 10, CJK_BIAO = 11, CJK_DA = 12, CJK_CHENG = 13, CJK_AN = 14,
    CJK_ZHEN = 15, CJK_PRESS = 16, CJK_KUAI = 17, CJK_MEN = 18, CJK_JIE = 19,
    CJK_SHU = 20
};

/* Compute exact continuous millisecond values for silky 10/30/60 Hz vernier motion */
static void compute_motion_ms(const Le720Timer *t, int *out_val_ms, int *out_elapsed_ms, int *out_is_countdown) {
    int sub = (t->sub_ms < 100u) ? (int)t->sub_ms : 0;
    int elapsed_ms = (int)t->elapsed_ds * 100 + sub;
    int is_cd = (t->mode == LE720_MODE_TIMER || (t->mode == LE720_MODE_LENR && t->total_s > 0u));
    int val_ms;
    if (is_cd) {
        int disp_ms = (int)t->display_ds * 100 - sub;
        if (disp_ms < 0) disp_ms = 0;
        val_ms = disp_ms;
    } else {
        val_ms = elapsed_ms;
    }
    *out_val_ms = val_ms;
    *out_elapsed_ms = elapsed_ms;
    *out_is_countdown = is_cd;
}

/* Draw hero numeral (right-aligned for 2B or centered for 2C) in real Google Sans Flex */
static void draw_hero_numeral(uint8_t *plane, const Le720Timer *t, const Le720Theme *th,
                              int anchor_x, int hero_y, int cap_h, int centered) {
    uint32_t sec = t->display_ds / 10u;
    uint32_t rem = t->display_ds % 10u;
    char buf[16];
    int has_s = 0;

    if (sec >= 60u) {
        int is_cd = (t->mode == LE720_MODE_TIMER || (t->mode == LE720_MODE_LENR && t->total_s > 0u));
        uint32_t disp_s = sec + ((is_cd && rem > 0u) ? 1u : 0u);
        uint32_t mm = disp_s / 60u;
        uint32_t ss = disp_s % 60u;
        int n = format_uint(buf, mm, 2);
        buf[n++] = ':';
        format_uint(buf + n, ss, 2);
    } else {
        int n = format_uint(buf, sec, 2);
        buf[n++] = '.';
        buf[n++] = (char)('0' + rem);
        buf[n] = '\0';
        has_s = 1;
    }

    int main_w_q4 = measure_gsf_str_q4(buf, cap_h);
    int unit_h = (cap_h * 52) / 100;
    int unit_gap_q4 = has_s ? (4 << 4) : 0;
    int unit_w_q4 = has_s ? gsf_char_adv_q4('s', unit_h) : 0;
    int total_w_q4 = main_w_q4 + unit_gap_q4 + unit_w_q4;
    int x_q4 = centered ? ((anchor_x << 4) - (total_w_q4 / 2)) : ((anchor_x << 4) - total_w_q4);

    x_q4 = draw_gsf_str_q4(plane, x_q4, hero_y, cap_h, buf, th->hero_alpha);
    if (has_s) {
        int unit_y = hero_y + cap_h - unit_h;
        draw_gsf_glyph_q4(plane, x_q4 + unit_gap_q4, unit_y, unit_h, 's', th->ink3_alpha);
    }
}

static void draw_cjk_seq(uint8_t *plane, int *px, int y, const uint8_t *seq, unsigned n, uint32_t alpha) {
    int x = *px;
    for (unsigned i = 0; i < n; i++) {
        x = draw_cjk(plane, x, y, seq[i], alpha);
    }
    *px = x;
}

static int measure_meta_px(const Le720Timer *t) {
    if (t->mode == LE720_MODE_LENR) {
        if (t->total_s > 0u) return 196;
        return 96;
    }
    if (t->mode == LE720_MODE_BULB || t->mode == LE720_MODE_TIME) {
        if (t->target_s > 0u) return t->remind ? 186 : 138;
        return 120;
    }
    return 184;
}

static void draw_meta_line(uint8_t *plane, const Le720Timer *t, const Le720Theme *th,
                           int x, int y) {
    const int nh = 18;
    const int ny = y + 3;
    if (t->mode == LE720_MODE_LENR) {
        if (t->total_s > 0u) {
            static const uint8_t s_af[] = { CJK_AN, CJK_ZHEN };
            draw_cjk_seq(plane, &x, y, s_af, 2u, th->ink3_alpha);
            int xq = (x + 8) << 4;
            xq = draw_gsf_uint_q4(plane, xq, ny, nh, t->elapsed_ds / 10u, 1, th->ink2_alpha);
            xq = draw_gsf_glyph_q4(plane, xq, ny, nh, '.', th->ink2_alpha);
            xq = draw_gsf_uint_q4(plane, xq, ny, nh, t->elapsed_ds % 10u, 1, th->ink2_alpha);
            xq = draw_gsf_str_q4(plane, xq, ny, nh, " / ", th->ink3_alpha);
            xq = draw_gsf_uint_q4(plane, xq, ny, nh, t->total_s, 1, th->ink3_alpha);
            draw_gsf_glyph_q4(plane, xq, ny, nh, 's', th->ink3_alpha);
        } else {
            static const uint8_t s_nr[] = { CJK_AN, CJK_ZHEN, CJK_JIANG, CJK_ZAO };
            draw_cjk_seq(plane, &x, y, s_nr, 4u, th->ink3_alpha);
        }
        return;
    }
    if ((t->mode == LE720_MODE_BULB || t->mode == LE720_MODE_TIME) && t->target_s == 0u) {
        static const uint8_t s_press[] = { CJK_PRESS, CJK_KUAI, CJK_MEN, CJK_JIE, CJK_SHU };
        draw_cjk_seq(plane, &x, y, s_press, 5u, th->ink3_alpha);
        return;
    }
    if (t->target_s > 0u) {
        if (t->remind) {
            static const uint8_t s_hit[] = { CJK_MU, CJK_BIAO, CJK_DA, CJK_CHENG };
            draw_cjk_seq(plane, &x, y, s_hit, 4u, th->hero_alpha);
        } else {
            static const uint8_t s_tgt[] = { CJK_MU, CJK_BIAO };
            draw_cjk_seq(plane, &x, y, s_tgt, 2u, th->ink3_alpha);
        }
        int xq = (x + 8) << 4;
        uint32_t tm = t->target_s / 60u;
        uint32_t ts = t->target_s % 60u;
        xq = draw_gsf_uint_q4(plane, xq, ny, nh, tm, 2, th->ink2_alpha);
        xq = draw_gsf_glyph_q4(plane, xq, ny, nh, ':', th->ink2_alpha);
        draw_gsf_uint_q4(plane, xq, ny, nh, ts, 2, th->ink2_alpha);
        return;
    }
    /* TIMER countdown meta: 已曝 11.4s · 38% */
    static const uint8_t s_yp[] = { CJK_YI, CJK_PU };
    draw_cjk_seq(plane, &x, y, s_yp, 2u, th->ink3_alpha);
    int xq = (x + 8) << 4;
    xq = draw_gsf_uint_q4(plane, xq, ny, nh, t->elapsed_ds / 10u, 1, th->ink2_alpha);
    xq = draw_gsf_glyph_q4(plane, xq, ny, nh, '.', th->ink2_alpha);
    xq = draw_gsf_uint_q4(plane, xq, ny, nh, t->elapsed_ds % 10u, 1, th->ink2_alpha);
    xq = draw_gsf_glyph_q4(plane, xq, ny, nh, 's', th->ink3_alpha);
    if (t->total_s > 0u) {
        uint32_t pct = (t->elapsed_ds * 10u) / t->total_s;
        if (pct > 100u) pct = 100u;
        xq = draw_gsf_glyph_q4(plane, xq, ny, nh, '*', th->ink3_alpha);
        xq = draw_gsf_uint_q4(plane, xq, ny, nh, pct, 1, th->ink2_alpha);
        draw_gsf_glyph_q4(plane, xq, ny, nh, '%', th->ink3_alpha);
    }
}

static int measure_title_px(const Le720Timer *t) {
    const int step = (int)LE720_CJK_DIM + 2;
    if (t->mode == LE720_MODE_TIMER) return 6 * step;
    if (t->mode == LE720_MODE_LENR) return 5 * step;
    return (measure_gsf_str_q4(t->mode == LE720_MODE_BULB ? "BULB" : "TIME", 18) >> 4) + 10 + 3 * step;
}

static void draw_title_line(uint8_t *plane, const Le720Timer *t, int x, int y, uint32_t alpha) {
    if (t->mode == LE720_MODE_TIMER) {
        static const uint8_t s[] = { CJK_CHANG, CJK_PU, CJK_GUANG, CJK_DAO, CJK_JI, CJK_SHI };
        draw_cjk_seq(plane, &x, y, s, 6u, alpha);
    } else if (t->mode == LE720_MODE_BULB || t->mode == LE720_MODE_TIME) {
        int xq = draw_gsf_str_q4(plane, x << 4, y + 2, 18,
                                 t->mode == LE720_MODE_BULB ? "BULB" : "TIME", alpha);
        x = (xq >> 4) + 10;
        static const uint8_t s[] = { CJK_PU, CJK_GUANG, CJK_ZHONG };
        draw_cjk_seq(plane, &x, y, s, 3u, alpha);
    } else {
        static const uint8_t s[] = { CJK_CHANG, CJK_PU, CJK_GUANG, CJK_JIANG, CJK_ZAO };
        draw_cjk_seq(plane, &x, y, s, 5u, alpha);
    }
}

/* ---------- Style 0: Flagship 2B Precision Vernier Drum (FPW Atelier) ---------- */

static void render_2b_header(uint8_t *plane, const Le720Timer *t, const Le720Theme *th) {
    draw_title_line(plane, t, 62, 33, th->ink2_alpha);

    /* Calm telemetry meta row (x=36, y=78) — ZERO redundant progress bar! */
    draw_meta_line(plane, t, th, 36, 78);

    /* Right-aligned 82px genuine Google Sans Flex tabular hero numerals */
    draw_hero_numeral(plane, t, th, 684, 32, (int)LE720_HERO_DIGIT_H, 0);
}

static void render_2b_vernier_well(uint8_t *plane, const Le720Timer *t, const Le720Theme *th,
                                   int val_ms, int is_cd) {
    /* Recessed well bezel: x=28..692 (w=664), y=142..254 (h=112), center x=360 */
    draw_round_rect_border(plane, 28, 142, 664, 112, 10, th->bezel_alpha + 14u);

    /* Subtle drum floor hairline */
    draw_hline(plane, 38, 682, 247, 36u);

    /* LENR FPW signature 45-deg diagonal hatch strictly clipped inside rounded right half (r=10)
     * Phase is anchored directly to the moving drum so hatch glides seamlessly with ticks! */
    if (t->mode == LE720_MODE_LENR) {
        int drum_phase_q4 = (int)(((int64_t)val_ms * 448 + 500) / 1000) & 255;
        for (int py = 144; py <= 251; py++) {
            for (int px = 361; px <= 689; px++) {
                /* Clip strictly inside right r=10 rounded corners (center x=681, y=153 / y=243) */
                if (px > 681) {
                    int dx = px - 681;
                    int dy = (py < 153) ? (153 - py) : (py > 243 ? (py - 243) : 0);
                    if (dy > 0 && dx * dx + dy * dy > 81) continue;
                }
                int dist = px - 360;
                int v_q4 = (((px + py) << 4) + (is_cd ? -drum_phase_q4 : drum_phase_q4)) & 255;
                int d_q4 = (v_q4 < 128) ? v_q4 : (256 - v_q4);
                if (d_q4 < 20) {
                    uint32_t line_cov = (uint32_t)(((20 - d_q4) * 255) / 20);
                    uint32_t edge = fade_at(dist);
                    uint32_t a = (line_cov * edge * 116u) / (255u * 255u);
                    plot_over(plane, px, py, a);
                }
            }
        }
    }

    /* Scrolling precision vernier ticks & Google Sans Flex scale numerals (28 px/s, Q4 sub-pixel!) */
    int end_s = t->total_s ? (int)t->total_s : (int)t->target_s;
    int center_s = val_ms / 1000;
    int val_px_q4 = (int)(((int64_t)val_ms * 28 * 16 + 500) / 1000);

    for (int s = center_s - 13; s <= center_s + 14; s++) {
        if (s < 0 || (t->total_s > 0u && s > end_s)) {
            continue;
        }
        int x_q4 = (360 << 4) + ((s * 28) << 4) - val_px_q4;
        int x_px = (x_q4 + 8) >> 4;
        int dist = iabs32(x_px - 360);
        if (dist > 322) {
            continue;
        }
        uint32_t fade = fade_at(dist);
        int is_zero = (s == 0);
        int is_end = (end_s > 0 && s == end_s);
        int is_major = ((s % 5) == 0) || is_zero || is_end;

        /* Threshold vertical hairline at 0s (countdown finish gate) or target_s (BULB goal) */
        if ((is_cd && is_zero) || (!is_cd && t->target_s > 0u && is_end)) {
            uint32_t gate_a = (fade * 145u) / 255u;
            draw_vline_q4(plane, x_q4, 146, 246, 10, gate_a);
        }

        int tick_h = is_major ? 22 : 11;
        int half_w_q4 = is_major ? 16 : 10; /* 2.0 px major, 1.25 px minor */
        uint32_t tick_a = (fade * (is_major ? 224u : 116u)) / 255u;
        draw_vline_q4(plane, x_q4, 247 - tick_h, 247, half_w_q4, tick_a);

        if (is_major) {
            char nb[12];
            format_uint(nb, (uint32_t)s, 1);
            int nw_q4 = measure_gsf_str_q4(nb, 16);
            int half_nw_px = (nw_q4 >> 5) + 4;
            if (dist + half_nw_px < 312 && (is_zero || is_end || end_s == 0 || iabs32(end_s - s) >= 3)) {
                uint32_t num_a = (fade * (is_zero ? 215u : 168u)) / 255u;
                draw_gsf_str_q4(plane, x_q4 - (nw_q4 / 2), 174, 16, nb, num_a);
            }
        }
    }
}

static void emit_2b_commands(const Le720Timer *t, const Le720Theme *th,
                             uint64_t plane_va, int val_ms, int elapsed_ms, int is_cd,
                             uint32_t op_q8, Le720CmdList *out_cmds) {
    /* Layer 0: Matte darkroom outer shell */
    emit_rounded_shell_bg(out_cmds, th->shell_bg, op_q8);

    /* Layer 1: Recessed matte vernier well (inset 4px inside r=10 corners -> zero corner bleed!) */
    emit_solid_rect(out_cmds, 32, 146, 656, 104, th->well_bg, op_q8);

    /* Layer 1b: Optical traversed wash (left) OR LENR crimson dangerWash (right, inset inside r=10!) */
    int val_px = (int)(((int64_t)val_ms * 28 + 500) / 1000);
    if (t->mode == LE720_MODE_LENR) {
        emit_solid_rect(out_cmds, 360, 146, 328, 104, th->danger_wash, op_q8);
    } else {
        int left_x = 360 - val_px;
        if (left_x < 32) left_x = 32;
        if (left_x < 360) {
            emit_solid_rect(out_cmds, left_x, 146, 360 - left_x, 104, th->traversed_fill, op_q8);
        }
    }

    /* Layer 2: Native-scale (cmd+0x00=1) 720x280 VG_A_8 ink plane */
    out_cmds->primary_cmd_idx = out_cmds->count;
    if (t->mode == LE720_MODE_LENR) {
        emit_plane_slice(out_cmds, plane_va, 0,   0,   720, 144, th->ink_color, op_q8);
        emit_plane_slice(out_cmds, plane_va, 0,   144, 360, 280, th->ink_color, op_q8);
        emit_plane_slice(out_cmds, plane_va, 360, 144, 690, 252, th->danger_color, op_q8);
        emit_plane_slice(out_cmds, plane_va, 690, 144, 720, 280, th->ink_color, op_q8);
        emit_plane_slice(out_cmds, plane_va, 360, 252, 690, 280, th->ink_color, op_q8);
    } else {
        emit_plane_slice(out_cmds, plane_va, 0, 0, (int)LE720_W, (int)LE720_H, th->ink_color, op_q8);
    }

    /* Layer 3: Organic 32-step raised-cosine breathing status dot (faster cadence in final 3s or target hit) */
    uint32_t fast_cadence = ((is_cd && val_ms <= 3000) || t->remind) ? 1u : 0u;
    uint32_t breath_idx = (uint32_t)(((elapsed_ms * (fast_cadence ? 32 : 14)) / 1000) & 31);
    uint32_t pulse = k_breath_lut[breath_idx];
    uint32_t dot_rgb = ((t->mode == LE720_MODE_LENR || t->remind) ? th->danger_color : th->signal_color) & 0xFFFFFF00u;
    emit_sprite(out_cmds, k_dot16_a8, 16, 16, 36, 35, dot_rgb | pulse, op_q8);

    /* Layer 4: Boundary jewels at 0s and total_s/target_s along vernier baseline */
    int x_zero = 360 - val_px;
    if (iabs32(x_zero - 360) <= 316) {
        uint32_t fa = fade_at(iabs32(x_zero - 360));
        uint32_t col = is_cd ? th->signal_color : th->danger_color;
        emit_vg_a8_cmd(out_cmds, 0u, (uint64_t)(uintptr_t)k_dot16_a8, 16u, 16u,
                       0, 0, 16, 16, (int16_t)(x_zero - 5), 242, (int16_t)(x_zero + 5), 252,
                       (col & 0xFFFFFF00u) | fa, op_q8);
    }
    int end_s = t->total_s ? (int)t->total_s : (int)t->target_s;
    if (end_s > 0) {
        int x_end = 360 + end_s * 28 - val_px;
        if (iabs32(x_end - 360) <= 316) {
            uint32_t fa = fade_at(iabs32(x_end - 360));
            uint32_t col = (t->mode == LE720_MODE_LENR || t->remind) ? th->danger_color : th->signal_color;
            emit_vg_a8_cmd(out_cmds, 0u, (uint64_t)(uintptr_t)k_dot16_a8, 16u, 16u,
                           0, 0, 16, 16, (int16_t)(x_end - 5), 242, (int16_t)(x_end + 5), 252,
                           (col & 0xFFFFFF00u) | fa, op_q8);
        }
    }

    /* Layer 5: Full-height 2px razor center needle + inverted triangle caret */
    uint32_t needle_col = (t->mode == LE720_MODE_LENR || t->remind) ? th->danger_color : th->signal_color;
    emit_solid_rect(out_cmds, 359, 144, 2, 108, needle_col, op_q8);
    emit_sprite(out_cmds, k_tri32x12_a8, 32, 12, 344, 144, needle_col, op_q8);
}

/* ---------- Style 1: Borderless Pitch-Black QuietHover 2C (Ultra-Low-Light Astro) ---------- */

static void render_2c_quiet(uint8_t *plane, const Le720Timer *t, const Le720Theme *th,
                            uint64_t plane_va, int elapsed_ms, uint32_t op_q8, Le720CmdList *out_cmds) {
    draw_title_line(plane, t, 360 - measure_title_px(t) / 2, 24, th->ink3_alpha);

    /* Giant centered 96px genuine Google Sans Flex SemiBold numeral (y=68) */
    draw_hero_numeral(plane, t, th, 360, 68, 96, 1);

    /* Ultra-clean machined horizontal tick rail (x=80..640, w=560, y=204) with 11 notches */
    const int rx = 80, rw = 560, ry = 204;
    draw_hline(plane, rx, rx + rw, ry, 54u);
    for (int i = 0; i <= 10; i++) {
        int tx = rx + (rw * i) / 10;
        int major = (i % 5) == 0;
        int hh = major ? 8 : 5;
        draw_vline(plane, tx, ry - hh, ry + hh, major ? 128u : 64u);
    }

    /* Quiet centered footer (y=234) */
    int mw = measure_meta_px(t);
    draw_meta_line(plane, t, th, 360 - mw / 2, 234);

    /* Emit minimal 3-command OpenVG list (ZERO outer card fill -> >85% darker on OLED/LCD!) */
    out_cmds->primary_cmd_idx = out_cmds->count;
    emit_plane_slice(out_cmds, plane_va, 0, 0, (int)LE720_W, (int)LE720_H, th->ink_color, op_q8);

    uint32_t denom_ms = t->total_s ? (t->total_s * 1000u)
                      : (t->target_s ? (t->target_s * 1000u) : 60000u);
    uint32_t num_ms = (t->total_s || t->target_s) ? (uint32_t)elapsed_ms
                                                  : ((uint32_t)elapsed_ms % 60000u);
    if (num_ms > denom_ms) num_ms = denom_ms;
    int fill_w = (int)(((uint64_t)num_ms * (uint64_t)rw + denom_ms / 2u) / denom_ms);
    uint32_t sig = (t->mode == LE720_MODE_LENR || t->remind) ? th->danger_color : th->signal_color;
    if (fill_w > 0) {
        emit_solid_rect(out_cmds, rx, ry - 1, fill_w, 3, sig, op_q8);
    }
    int nx = rx + fill_w;
    emit_sprite(out_cmds, k_dot16_a8, 16, 16, nx - 8, ry - 8, sig, op_q8);
}

/* ---------- Core 720x280 VG_A_8 Procedural Renderer (Zero Heap!) ---------- */

int le720_render_a8(const Le720Timer *t, uint8_t *plane_a8, size_t plane_bytes,
                    uint64_t plane_va, Le720CmdList *out_cmds) {
    if (!plane_a8 || plane_bytes < LE720_PLANE_BYTES || !out_cmds) {
        return -1;
    }
    out_cmds->count = 0u;
    out_cmds->primary_cmd_idx = 0u;

    for (size_t i = 0; i < LE720_PLANE_BYTES; i++) {
        plane_a8[i] = 0u;
    }

    if (!t || !t->active || t->theme < LE720_THEME_DARKROOM || t->theme > LE720_THEME_ASTRONIGHT
        || t->mode < LE720_MODE_TIMER || t->mode > LE720_MODE_LENR
        || t->style > LE720_STYLE_QUIET_2C
        || t->display_ds >= 60000u || t->elapsed_ds >= 60000u
        || t->target_s > 5999u || t->total_s > 900u) {
        return 0;
    }

    const Le720Theme *th = &k_themes[t->theme - 1u];
    uint32_t op_q8 = (t->opacity_q8 == 0u) ? 255u : (uint32_t)t->opacity_q8;
    int val_ms = 0, elapsed_ms = 0, is_cd = 0;
    compute_motion_ms(t, &val_ms, &elapsed_ms, &is_cd);

    if (t->style == LE720_STYLE_QUIET_2C) {
        render_2c_quiet(plane_a8, t, th, plane_va, elapsed_ms, op_q8, out_cmds);
    } else {
        draw_round_rect_border(plane_a8, 0, 0, (int)LE720_W, (int)LE720_H, 14, th->bezel_alpha);
        render_2b_header(plane_a8, t, th);
        render_2b_vernier_well(plane_a8, t, th, val_ms, is_cd);
        emit_2b_commands(t, th, plane_va, val_ms, elapsed_ms, is_cd, op_q8, out_cmds);
    }
    return 1;
}

/* ---------- R201 Timer & Transient Double-Buffer Lifecycle ---------- */

int le720_parse_r201(Le720Exposure *e, const uint8_t *msg, size_t bytes,
                     uint32_t type2018, uint32_t initial20c2, uint32_t left24ce) {
    if (!e) return 0;
    e->event = LE720_EVT_CANCEL;
    if (!msg || bytes != 20u || msg[12] != 0u || type2018 != 1u
        || msg[0] > LE720_EVT_FINISH || msg[1] != 0u || msg[2] != 0u || msg[3] != 0u) {
        return 0;
    }
    e->event = msg[0];
    e->type2018 = type2018;
    e->initial20c2 = initial20c2;
    e->left24ce = left24ce;
    return 1;
}

static void release_double_buf(Le720Session *s) {
    if (s && s->double_buf) {
        for (size_t i = 0; i < LE720_DOUBLE_BYTES; i++) {
            s->double_buf[i] = 0u;
        }
        if (s->free_fn) {
            s->free_fn(s->double_buf, LE720_DOUBLE_BYTES, s->alloc_ctx);
        }
        s->double_buf = NULL;
        s->live_bytes = 0u;
        s->front_idx = 0u;
        s->free_count++;
    }
}

int le720_session_init(Le720Session *s, Le720AllocFn alloc_fn, Le720FreeFn free_fn, void *ctx) {
    if (!s || !alloc_fn || !free_fn) {
        return 0;
    }
    uint8_t *p = (uint8_t *)s;
    for (size_t i = 0; i < sizeof(*s); i++) {
        p[i] = 0u;
    }
    s->alloc_fn = alloc_fn;
    s->free_fn = free_fn;
    s->alloc_ctx = ctx;
    return 1;
}

void le720_session_abort(Le720Session *s) {
    if (!s) return;
    uint32_t prev_serial = s->timer.serial;
    s->timer = (Le720Timer){ .serial = prev_serial };
    release_double_buf(s);
}

static int stop_timer(Le720Timer *t) {
    int action = t->active ? LE720_ACT_ERASE : LE720_ACT_HIDDEN;
    uint32_t prev_serial = t->serial;
    *t = (Le720Timer){ .serial = prev_serial };
    return action;
}

static int step_timer(Le720Timer *t, const Le720Exposure *e) {
    if (!t) return LE720_ACT_HIDDEN;
    if (!e || !e->serial || e->visible != 1u
        || e->theme < LE720_THEME_DARKROOM || e->theme > LE720_THEME_ASTRONIGHT
        || e->mode < LE720_MODE_TIMER || e->mode > LE720_MODE_LENR
        || e->style > LE720_STYLE_QUIET_2C
        || e->event == LE720_EVT_FINISH || e->event >= LE720_EVT_CANCEL
        || (e->mode == LE720_MODE_TIMER && e->type2018 != 1u)) {
        return stop_timer(t);
    }
    if (e->event == LE720_EVT_START) {
        if (t->serial != 0u && (e->serial == t->serial || (e->serial - t->serial) > 0x7FFFFFFFu)) {
            return stop_timer(t);
        }
        if ((e->mode == LE720_MODE_TIMER && (e->initial20c2 < 4u || e->initial20c2 > 900u))
            || (e->mode == LE720_MODE_LENR && e->initial20c2 > 900u)
            || e->target_s > 5999u) {
            return stop_timer(t);
        }
        *t = (Le720Timer){
            .serial = e->serial,
            .start_ds = e->now_ds,
            .last_ds = e->now_ds,
            .anchor_ds = e->now_ds,
            .mode = e->mode,
            .target_s = (e->mode == LE720_MODE_TIMER || e->mode == LE720_MODE_LENR) ? 0u : e->target_s,
            .active = 1u
        };
        if (e->mode == LE720_MODE_TIMER || (e->mode == LE720_MODE_LENR && e->initial20c2 > 0u)) {
            t->remaining_s = e->initial20c2;
            t->total_s = e->initial20c2;
        }
    } else if (!t->active || t->serial != e->serial || t->mode != e->mode
               || (e->now_ds - t->last_ds) > 0x7FFFFFFFu) {
        return stop_timer(t);
    }

    t->theme = e->theme;
    t->style = e->style;
    t->sub_ms = (e->sub_ms < 100u) ? e->sub_ms : 0u;
    t->opacity_q8 = e->opacity_q8;
    t->last_ds = e->now_ds;

    if (t->mode == LE720_MODE_TIMER) {
        if (e->event == LE720_EVT_SAMPLE) {
            if (e->left24ce == 0u || e->left24ce > t->remaining_s) {
                return stop_timer(t);
            }
            if (e->left24ce < t->remaining_s) {
                t->remaining_s = e->left24ce;
                t->anchor_ds = e->now_ds;
            }
        }
        uint32_t dt = e->now_ds - t->anchor_ds;
        if (dt > 15u) {
            return stop_timer(t);
        }
        t->display_ds = t->remaining_s * 10u - (dt < 10u ? dt : 9u);
        t->elapsed_ds = t->total_s * 10u - t->display_ds;
    } else if (t->mode == LE720_MODE_LENR && t->total_s > 0u) {
        uint32_t el = e->now_ds - t->start_ds;
        if (el >= t->total_s * 10u) {
            el = t->total_s * 10u;
        }
        t->elapsed_ds = el;
        t->display_ds = t->total_s * 10u - el;
    } else {
        if ((e->now_ds - t->start_ds) >= 60000u) {
            return stop_timer(t);
        }
        t->elapsed_ds = e->now_ds - t->start_ds;
        t->display_ds = t->elapsed_ds;
        t->remind = (t->target_s > 0u && t->elapsed_ds >= 10u * t->target_s) ? 1u : 0u;
    }
    return LE720_ACT_DRAW;
}

int le720_session_step(Le720Session *s, const Le720Exposure *e, Le720CmdList *out_cmds) {
    if (!s || !out_cmds) {
        return -1;
    }
    out_cmds->count = 0u;
    out_cmds->primary_cmd_idx = 0u;

    int action = step_timer(&s->timer, e);
    if (action != LE720_ACT_DRAW) {
        /* Bridge releases both planes after the last synchronous image IPC. */
        return action;
    }

    if (!s->double_buf) {
        uint8_t *buf = (uint8_t *)s->alloc_fn(LE720_DOUBLE_BYTES, s->alloc_ctx);
        if (!buf) {
            stop_timer(&s->timer);
            return LE720_ACT_HIDDEN;
        }
        s->double_buf = buf;
        s->live_bytes = LE720_DOUBLE_BYTES;
        s->front_idx = 0u;
        s->alloc_count++;
    }

    uint32_t back_idx = s->front_idx ^ 1u;
    uint8_t *back_plane = s->double_buf + (size_t)back_idx * LE720_PLANE_BYTES;
    uint32_t allocs_before = s->alloc_count;
    int rc = le720_render_a8(&s->timer, back_plane, LE720_PLANE_BYTES,
                             (uint64_t)(uintptr_t)back_plane, out_cmds);
    if (s->alloc_count != allocs_before) {
        s->in_render_allocs += (s->alloc_count - allocs_before);
    }
    if (rc < 0) {
        stop_timer(&s->timer);
        return -1;
    }
    s->front_idx = back_idx;
    return LE720_ACT_DRAW;
}

/* ---------- Exact OpenVG VG_A_8 SRC_OVER Software Compositor (720x280 RGBA) ---------- */

int le720_composite_cmdlist_rgba(const Le720CmdList *list, uint8_t *rgba_out, size_t rgba_bytes) {
    if (!list || !rgba_out || rgba_bytes < (size_t)LE720_W * LE720_H * 4u) {
        return 0;
    }
    for (size_t i = 0; i < (size_t)LE720_W * LE720_H * 4u; i++) {
        rgba_out[i] = 0u;
    }
    for (uint32_t k = 0; k < list->count; k++) {
        const Le720VgCmd *c = &list->cmds[k];
        if (c->fmt_idx != 7u || c->pixels_va == 0u) {
            continue;
        }
        const uint8_t *src = (const uint8_t *)(uintptr_t)c->pixels_va;
        uint32_t stride = (c->buf_w + 15u) & ~15u;
        uint32_t sr = (c->color_rrggbbaa >> 24) & 0xFFu;
        uint32_t sg = (c->color_rrggbbaa >> 16) & 0xFFu;
        uint32_t sb = (c->color_rrggbbaa >> 8)  & 0xFFu;
        uint32_t sa = c->color_rrggbbaa & 0xFFu;

        int dx0 = c->dst_rect[0] - LE720_LCD_X0;
        int dy0 = c->dst_rect[1] - LE720_LCD_Y0;
        int dw = c->native_scale ? (c->src_rect[2] - c->src_rect[0]) : (c->dst_rect[2] - c->dst_rect[0]);
        int dh = c->native_scale ? (c->src_rect[3] - c->src_rect[1]) : (c->dst_rect[3] - c->dst_rect[1]);
        int sw = c->src_rect[2] - c->src_rect[0];
        int sh = c->src_rect[3] - c->src_rect[1];
        if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) {
            continue;
        }

        for (int j = 0; j < dh; j++) {
            int oy = dy0 + j;
            if ((unsigned)oy >= LE720_H) continue;
            int sy = c->src_rect[1] + (c->native_scale ? j : (j * sh) / dh);
            for (int i = 0; i < dw; i++) {
                int ox = dx0 + i;
                if ((unsigned)ox >= LE720_W) continue;
                int sx = c->src_rect[0] + (c->native_scale ? i : (i * sw) / dw);
                uint32_t mask = src[(size_t)sy * stride + (size_t)sx];
                if (mask == 0u) continue;
                uint32_t a = (mask * sa + 127u) / 255u;
                if (a == 0u) continue;

                uint8_t *dst = &rgba_out[((size_t)oy * LE720_W + (size_t)ox) * 4u];
                uint32_t da = dst[3];
                uint32_t inv_a = 255u - a;
                uint32_t out_a = a + ((da * inv_a + 127u) / 255u);
                if (out_a == 0u) continue;
                uint32_t dr = dst[0], dg = dst[1], db = dst[2];
                uint32_t num_r = sr * a * 255u + dr * da * inv_a;
                uint32_t num_g = sg * a * 255u + dg * da * inv_a;
                uint32_t num_b = sb * a * 255u + db * da * inv_a;
                uint32_t den = out_a * 255u;
                dst[0] = (uint8_t)((num_r + den / 2u) / den);
                dst[1] = (uint8_t)((num_g + den / 2u) / den);
                dst[2] = (uint8_t)((num_b + den / 2u) / den);
                dst[3] = (uint8_t)(out_a > 255u ? 255u : out_a);
            }
        }
    }
    return 1;
}
