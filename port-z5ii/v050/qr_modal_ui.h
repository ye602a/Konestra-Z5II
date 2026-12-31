// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* FPW Atelier Darkroom QR + Live Info Modal (632x422 visible panel, +0U, 0 B Pool 0 heap).
 *  - Pure integer 4x4 supersampled non-zero winding scanline rasterizer for authentic
 *    Google Sans Flex (wght=600) contours + 2-bit gamma-tuned SourceHanSansSC-Medium CJK.
 *  - Zero libm, zero floating point, zero dynamic allocation inside render path.
 *  - Uses exact FPW Atelier Obsidian darkroom palette (#0D0D0E / #151518 / #F4F2ED / #F5D6A6 / #E04426).
 */
#ifndef Z5_QR_MODAL_UI_H
#define Z5_QR_MODAL_UI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "qr_min.h"

/* Compact snapshot passed from webdrop.inc to m3_display.c (read-only by value) */
typedef struct {
    uint32_t stage;       /* 1 = Step 1 Wi-Fi AP QR, 2 = Step 2 Download URL QR */
    uint32_t net_mode;    /* 1=BORROW, 2=STA, 3=AP, 4=AP_PORTAL */
    uint32_t ap_band;     /* 0, 2, or 5 */
    uint32_t state;       /* wd.state */
    uint32_t ip_be32;     /* IPv4 big-endian */
    uint32_t port;        /* HTTP port (default 53317) */
    uint32_t photo_total; /* bytes */
    uint32_t bytes_sent;  /* bytes */
    uint32_t p2f_mode;    /* 0=OFF, 1=PROTECT, 2=PROTECT_OR_STAR */
    uint32_t p2f_queued;
    uint32_t p2f_sent;
    uint8_t  zh;          /* 1 = Simplified Chinese, 0 = English */
    uint8_t  has_s1;      /* 1 if Stage-1 Wi-Fi QR exists (allows OK flip) */
    uint8_t  has_s2;      /* 1 if Stage-2 URL QR exists */
    uint8_t  pad;
    char     ssid[36];
    char     psk[65];
    char     pin[16];
    char     photo_name[64];
    char     client_ip[20];
} WdQrCardInfo;

/* Strip dimensions: 296 x 30 RGBA8888 = 35,520 B static BSS (0 B Pool 0 heap!) */
#define QRM_STRIP_W 296u
#define QRM_STRIP_H 30u

/* Exact visible layout coordinates inside the 632 x 422 menu content viewport */
#define QRM_VIS_W        632
#define QRM_VIS_H        422
#define QRM_MIN_VIS_W    200
#define QRM_MIN_VIS_H    160
#define QRM_QR_QUIET_MOD 4
#define QRM_QR_MAT_RGBA  0xF4F2EDFFu /* Matte warm off-white (#F4F2ED) matching Darkroom palette */

typedef struct {
    int x, y, w, h;
} QrmRect;

/* R266 [M-1] + R267 [M-2]: Compute exact visible intersection of 0x4034C668 signed int16_t
 * [sx0, sy0, sx1, sy1] (confirmed via ldrsh at P0 0x403A8A98!) clamped to [0..surf_w, 0..surf_h].
 * Returns false if degenerate (< 200x160) so caller defers cleanly and retries on next draw.
 */
static inline bool qrm_intersect_viewport(int surf_w, int surf_h,
                                          bool has_vis, const int16_t vis[4],
                                          QrmRect *out) {
    if (!out || surf_w <= 0 || surf_h <= 0) return false;
    int x0 = 0, y0 = 0, x1 = surf_w, y1 = surf_h;
    if (has_vis && vis) {
        int vx0 = (int)vis[0], vy0 = (int)vis[1];
        int vx1 = (int)vis[2], vy1 = (int)vis[3];
        if (vx0 > x0) x0 = vx0;
        if (vy0 > y0) y0 = vy0;
        if (vx1 < x1) x1 = vx1;
        if (vy1 < y1) y1 = vy1;
    }
    if (x1 <= x0 || y1 <= y0) return false;
    int vw = x1 - x0;
    int vh = y1 - y0;
    if (vw < QRM_MIN_VIS_W || vh < QRM_MIN_VIS_H) return false;
    out->x = x0;
    out->y = y0;
    out->w = vw;
    out->h = vh;
    return true;
}
/* ZUI_HELLO uses a logical content surface, not the 1024x682 LCD.
 * Never replace a complete modal with a scaled QR during a scroll. */
static inline bool qrm_modal_rect(int width,int height,bool visible,
                                  const int16_t vis[4],QrmRect *r) {
    if (!qrm_intersect_viewport(width,height,visible,vis,r) ||
        r->w<QRM_VIS_W || r->h<QRM_VIS_H) return false;
    r->x+=(r->w-QRM_VIS_W)/2;
    r->y+=(r->h-QRM_VIS_H)/2;
    r->w=QRM_VIS_W;
    r->h=QRM_VIS_H;
    return true;
}

/* The caller verifies the surface identity first. Erase the old footprint
 * in its entirety on move or dismissal, even during viewport collapse. */
static inline bool qrm_clear_previous(bool same_surface, bool erase, QrmRect old, QrmRect next) {
    return same_surface && (erase || old.x!=next.x || old.y!=next.y);
}

/* Both native OK paths (695/730) may fire for the same press. Suppress
 * the trailing edge even when the first event dismissed a one-step QR. */
static inline bool qrm_accept_ok(uint64_t *previous, uint64_t now) {
    if (*previous && now-*previous<200u) return false;
    *previous=now;
    return true;
}

static inline bool qrm_dirty(unsigned session,unsigned stage,unsigned gen,
                             unsigned painted_session,unsigned painted_stage,unsigned painted_gen) {
    return session && stage && (session!=painted_session ||
                               stage!=painted_stage || gen!=painted_gen);
}
#endif /* Z5_QR_MODAL_UI_H */

#if defined(Z5_QR_MODAL_IMPL) && !defined(Z5_QR_MODAL_UI_IMPL_DONE)
#define Z5_QR_MODAL_UI_IMPL_DONE 1
#include "qr_modal_assets.inc"

/* Alpha-blend RGBA onto top-down sABGR_8888 (memory byte order [R, G, B, A]) */
static inline void qrm_blend_px(uint8_t *buf, unsigned w, unsigned h,
                                int x, int y, uint8_t r, uint8_t g, uint8_t b, uint32_t a) {
    if ((unsigned)x >= w || (unsigned)y >= h || a == 0u) return;
    if (a > 255u) a = 255u;
    uint8_t *p = buf + ((size_t)y * w + (size_t)x) * 4u;
    if (a == 255u) {
        p[0] = r; p[1] = g; p[2] = b; p[3] = 255u;
        return;
    }
    uint32_t ia = 255u - a;
    p[0] = (uint8_t)((r * a + p[0] * ia + 127u) / 255u);
    p[1] = (uint8_t)((g * a + p[1] * ia + 127u) / 255u);
    p[2] = (uint8_t)((b * a + p[2] * ia + 127u) / 255u);
    p[3] = 255u;
}

static void qrm_fill_strip(uint8_t *buf, unsigned w, unsigned h,
                           uint8_t r, uint8_t g, uint8_t b) {
    size_t n = (size_t)w * (size_t)h;
    for (size_t i = 0; i < n; i++) {
        buf[i * 4u + 0u] = r;
        buf[i * 4u + 1u] = g;
        buf[i * 4u + 2u] = b;
        buf[i * 4u + 3u] = 255u;
    }
}

static void qrm_fill_circle(uint8_t *buf, unsigned w, unsigned h,
                            int cx, int cy, int rad, uint8_t r, uint8_t g, uint8_t b, bool hollow) {
    int r_q4 = rad * 4;
    int r2_out = (r_q4 + 2) * (r_q4 + 2);
    int r2_in = hollow ? (r_q4 - 6) * (r_q4 - 6) : -1;
    for (int y = cy - rad - 1; y <= cy + rad + 1; y++) {
        for (int x = cx - rad - 1; x <= cx + rad + 1; x++) {
            uint32_t hits = 0u;
            for (int sy = 0; sy < 4; sy++) {
                int dy = (y - cy) * 4 + sy - 1;
                for (int sx = 0; sx < 4; sx++) {
                    int dx = (x - cx) * 4 + sx - 1;
                    int d2 = dx * dx + dy * dy;
                    if (d2 <= r2_out && (!hollow || d2 >= r2_in)) hits++;
                }
            }
            if (hits) qrm_blend_px(buf, w, h, x, y, r, g, b, (hits * 255u + 8u) / 16u);
        }
    }
}

static int qrm_find_gsf(uint8_t ch) {
    for (unsigned i = 0; i < QRM_GSF_COUNT; i++) {
        if (k_qrm_gsf_glyphs[i].ch == ch) return (int)i;
    }
    if (ch >= 'a' && ch <= 'z') {
        uint8_t up = (uint8_t)(ch - 32u);
        for (unsigned i = 0; i < QRM_GSF_COUNT; i++) {
            if (k_qrm_gsf_glyphs[i].ch == up) return (int)i;
        }
    }
    return -1;
}

static int qrm_find_cjk(uint16_t cp) {
    for (unsigned i = 0; i < QRM_CJK_COUNT; i++) {
        if (k_qrm_cjk_unicode[i] == cp) return (int)i;
    }
    return -1;
}

/* 4x4 supersampled non-zero winding scanline rasterizer for Google Sans Flex contours */
static int qrm_draw_gsf_glyph(uint8_t *buf, unsigned w, unsigned h,
                              int x0_px, int y0_px, int cap_h_px, uint8_t ch,
                              uint8_t r, uint8_t g, uint8_t b, uint8_t alpha) {
    if (ch == ' ') return (cap_h_px * 38) / 100;
    int gi = qrm_find_gsf(ch);
    if (gi < 0) return (cap_h_px * 45) / 100;
    const QrmGsfGlyph *gl = &k_qrm_gsf_glyphs[gi];
    int adv_px = ((int)gl->adv * cap_h_px + 50) / 100;
    if (gl->c_cnt == 0u) return adv_px;

    /* Precompute bounding box in pixel space (Q4 = 1/4 px for 4x4 supersampling) */
    int min_x = adv_px + 4, max_x = -4, min_y = cap_h_px + 8, max_y = -4;
    uint32_t p_idx = gl->p_off;
    for (unsigned c = 0; c < gl->c_cnt; c++) {
        unsigned n = k_qrm_gsf_ccnts[gl->c_off + c];
        for (unsigned k = 0; k < n; k++) {
            int px = ((int)k_qrm_gsf_pts[(p_idx + k) * 2u] * cap_h_px) / 100;
            int py = ((int)k_qrm_gsf_pts[(p_idx + k) * 2u + 1u] * cap_h_px) / 100;
            if (px < min_x) min_x = px;
            if (px > max_x) max_x = px;
            if (py < min_y) min_y = py;
            if (py > max_y) max_y = py;
        }
        p_idx += n;
    }
    if (min_x > max_x || min_y > max_y) return adv_px;
    min_x -= 1; max_x += 1; min_y -= 1; max_y += 1;
    int span_w = max_x - min_x + 1;
    if (span_w <= 0 || span_w > 64) return adv_px;

    /* Edge crossing buffer for 1 scanline (up to 32 crossings per sub-row) */
    int16_t xs[32];
    int8_t  dirs[32];
    uint8_t row_cov[64];

    for (int py = min_y; py <= max_y; py++) {
        int dst_y = y0_px + py;
        if (dst_y < 0 || dst_y >= (int)h) continue;
        for (int zi = 0; zi < span_w; zi++) row_cov[zi] = 0u;

        for (int sy = 0; sy < 4; sy++) {
            int y_q4 = py * 4 + sy; /* sample at y + (sy + 0.5)/4 -> scale *2 -> 2*py*4 + 2*sy + 1 */
            int y_q8 = y_q4 * 2 + 1;
            unsigned nc = 0u;
            uint32_t pi = gl->p_off;
            for (unsigned c = 0; c < gl->c_cnt; c++) {
                unsigned n = k_qrm_gsf_ccnts[gl->c_off + c];
                for (unsigned k = 0; k < n; k++) {
                    unsigned k2 = (k + 1u < n) ? (k + 1u) : 0u;
                    int x1 = ((int)k_qrm_gsf_pts[(pi + k) * 2u] * cap_h_px * 8 + 50) / 100;
                    int y1 = ((int)k_qrm_gsf_pts[(pi + k) * 2u + 1u] * cap_h_px * 8 + 50) / 100;
                    int x2 = ((int)k_qrm_gsf_pts[(pi + k2) * 2u] * cap_h_px * 8 + 50) / 100;
                    int y2 = ((int)k_qrm_gsf_pts[(pi + k2) * 2u + 1u] * cap_h_px * 8 + 50) / 100;
                    if ((y1 <= y_q8 && y2 > y_q8) || (y2 <= y_q8 && y1 > y_q8)) {
                        int x_hit = x1 + ((x2 - x1) * (y_q8 - y1)) / (y2 - y1);
                        if (nc < 32u) {
                            xs[nc] = (int16_t)x_hit;
                            dirs[nc] = (int8_t)((y2 > y1) ? 1 : -1);
                            nc++;
                        }
                    }
                }
                pi += n;
            }
            /* Insertion sort crossings by X */
            for (unsigned i = 1; i < nc; i++) {
                int16_t vx = xs[i];
                int8_t vd = dirs[i];
                unsigned j = i;
                while (j > 0 && xs[j - 1] > vx) {
                    xs[j] = xs[j - 1];
                    dirs[j] = dirs[j - 1];
                    j--;
                }
                xs[j] = vx;
                dirs[j] = vd;
            }
            int wind = 0;
            unsigned ci = 0u;
            for (int px = min_x; px <= max_x; px++) {
                for (int sx = 0; sx < 4; sx++) {
                    int x_q8 = (px * 4 + sx) * 2 + 1;
                    while (ci < nc && xs[ci] <= x_q8) {
                        wind += dirs[ci];
                        ci++;
                    }
                    if (wind != 0) row_cov[px - min_x] = (uint8_t)(row_cov[px - min_x] + 1u);
                }
            }
        }
        for (int px = min_x; px <= max_x; px++) {
            uint32_t cov = row_cov[px - min_x];
            if (cov) {
                uint32_t a = (cov * (uint32_t)alpha + 8u) / 16u;
                qrm_blend_px(buf, w, h, x0_px + px, dst_y, r, g, b, a);
            }
        }
    }
    return adv_px;
}

static int qrm_draw_cjk_glyph(uint8_t *buf, unsigned w, unsigned h,
                              int x0_px, int y0_px, uint16_t cp,
                              uint8_t r, uint8_t g, uint8_t b, uint8_t alpha) {
    static const uint8_t k_lvl[4] = {0u, 82u, 174u, 255u};
    int ci = qrm_find_cjk(cp);
    if (ci < 0) return (int)QRM_CJK_DIM;
    const uint8_t *bits = k_qrm_cjk_bits[ci];
    for (unsigned gy = 0; gy < QRM_CJK_DIM; gy++) {
        for (unsigned gx = 0; gx < QRM_CJK_DIM; gx++) {
            unsigned idx = gy * QRM_CJK_DIM + gx;
            uint32_t q = (bits[idx >> 2] >> ((idx & 3u) * 2u)) & 3u;
            if (q) {
                uint32_t a = ((uint32_t)k_lvl[q] * (uint32_t)alpha + 127u) / 255u;
                qrm_blend_px(buf, w, h, x0_px + (int)gx, y0_px + (int)gy, r, g, b, a);
            }
        }
    }
    return (int)QRM_CJK_DIM + 1;
}

/* Draw UTF-8 mixed ASCII (Google Sans Flex) + CJK (SourceHanSansSC-Medium) into strip */
static int qrm_draw_utf8(uint8_t *buf, unsigned w, unsigned h,
                         int x, int y_baseline_top, int cap_h_px, const char *s,
                         uint8_t r, uint8_t g, uint8_t b, uint8_t alpha, int track_px) {
    if (!s) return x;
    const uint8_t *p = (const uint8_t *)s;
    int cjk_y = y_baseline_top + (cap_h_px - (int)QRM_CJK_DIM) / 2 - (cap_h_px <= 14 ? 1 : 0);
    while (*p && x < (int)w - 2) {
        if (*p < 0x80u) {
            int adv = qrm_draw_gsf_glyph(buf, w, h, x, y_baseline_top, cap_h_px, *p, r, g, b, alpha);
            x += adv + track_px;
            p++;
        } else if ((p[0] & 0xF0u) == 0xE0u && p[1] && p[2]) {
            uint16_t cp = (uint16_t)(((uint16_t)(p[0] & 0x0Fu) << 12) |
                                     ((uint16_t)(p[1] & 0x3Fu) << 6) |
                                     (uint16_t)(p[2] & 0x3Fu));
            if (cp == 0x00B7u || cp == 0x2022u) {
                qrm_fill_circle(buf, w, h, x + 4, y_baseline_top + cap_h_px / 2, 2, r, g, b, false);
                x += 9;
            } else {
                x += qrm_draw_cjk_glyph(buf, w, h, x, cjk_y, cp, r, g, b, alpha);
            }
            p += 3;
        } else if ((p[0] & 0xE0u) == 0xC0u && p[1]) {
            uint16_t cp = (uint16_t)(((uint16_t)(p[0] & 0x1Fu) << 6) | (uint16_t)(p[1] & 0x3Fu));
            if (cp == 0x00B7u) {
                qrm_fill_circle(buf, w, h, x + 4, y_baseline_top + cap_h_px / 2, 2, r, g, b, false);
                x += 9;
            }
            p += 2;
        } else {
            p++;
        }
    }
    return x;
}

static unsigned qrm_u32_to_str(char *dst, unsigned pos, unsigned cap, uint32_t v) {
    char tmp[12];
    unsigned n = 0;
    do { tmp[n++] = (char)('0' + (v % 10u)); v /= 10u; } while (v && n < 12u);
    while (n && pos + 1u < cap) dst[pos++] = tmp[--n];
    dst[pos] = '\0';
    return pos;
}

static unsigned qrm_cat(char *dst, unsigned pos, unsigned cap, const char *s) {
    while (s && *s && pos + 1u < cap) dst[pos++] = *s++;
    dst[pos] = '\0';
    return pos;
}

static void qrm_fmt_grouped_8(char *dst, unsigned cap, const char *src) {
    unsigned len = 0;
    while (src && src[len]) len++;
    if (len == 8u && cap >= 10u) {
        for (unsigned i = 0; i < 4u; i++) dst[i] = src[i];
        dst[4] = ' ';
        for (unsigned i = 0; i < 4u; i++) dst[5u + i] = src[4u + i];
        dst[9] = '\0';
    } else {
        qrm_cat(dst, 0, cap, (src && src[0]) ? src : "--------");
    }
}

static void qrm_fmt_ip_port(char *dst, unsigned cap, uint32_t ip_be32, uint32_t port) {
    unsigned p = 0;
    for (unsigned i = 0; i < 4u; i++) {
        if (i) p = qrm_cat(dst, p, cap, ".");
        p = qrm_u32_to_str(dst, p, cap, (ip_be32 >> (24u - 8u * i)) & 0xFFu);
    }
    p = qrm_cat(dst, p, cap, ":");
    qrm_u32_to_str(dst, p, cap, port ? port : 53317u);
}

static void qrm_fmt_mb(char *dst, unsigned cap, uint32_t bytes) {
    unsigned p = 0;
    if (bytes >= 1048576u) {
        uint32_t tenths = (uint32_t)(((uint64_t)bytes * 10u + 524288u) / 1048576u);
        p = qrm_u32_to_str(dst, p, cap, tenths / 10u);
        p = qrm_cat(dst, p, cap, ".");
        p = qrm_u32_to_str(dst, p, cap, tenths % 10u);
        qrm_cat(dst, p, cap, " MB");
    } else {
        p = qrm_u32_to_str(dst, p, cap, (bytes + 512u) / 1024u);
        qrm_cat(dst, p, cap, " KB");
    }
}

/* Callback invoked by qrm_render_card() for every visual element so BOTH OpenVG
 * (m3_display.c) and host PNG preview share 100% IDENTICAL geometry & pixels! */
typedef struct {
    void (*fill_rect)(void *ctx, int x, int y, int w, int h, uint32_t rgba_be);
    void (*blit_strip)(void *ctx, int x, int y, unsigned w, unsigned h, const uint8_t *rgba_topdown);
    void (*draw_qr)(void *ctx, int x, int y, int sz, const QrMinMatrix *qr);
} QrmBackend;

static void qrm_render_card(const QrmBackend *bk, void *ctx,
                            const QrMinMatrix *qr, const WdQrCardInfo *info,
                            uint8_t *strip_buf /* >= QRM_STRIP_W * QRM_STRIP_H * 4 */) {
    if (!bk || !qr || !info || !strip_buf) return;
    bool zh = info->zh != 0u;
#ifdef Z5_V060
    bool is_borrow = !info->has_s1;
#else
    bool is_borrow = (info->net_mode == 1u || info->net_mode == 2u || !info->has_s1);
#endif
    bool is_step1 = (!is_borrow && info->stage == 1u);

    /* 1. Full 632x422 matte FPW Atelier Obsidian backdrop (#0D0D0E) */
    bk->fill_rect(ctx, 0, 0, QRM_VIS_W, QRM_VIS_H, 0x0D0D0EFFu);

    /* 2. Left QR Plinth (x=22..310, y=40..328) + crisp tight #F4F2ED 4-module quiet zone */
    bk->fill_rect(ctx, 22, 40, 288, 288, 0x2D2C29FFu); /* 1px hairline border */
    bk->fill_rect(ctx, 23, 41, 286, 286, 0x151518FFu); /* matte recessed darkroom plinth */
    bk->draw_qr(ctx, 27, 45, 278, qr);

    /* 3. Left Footer: 2-step indicator strip below QR (x=20, y=354, 292x30) */
    qrm_fill_strip(strip_buf, 292u, 28u, 13u, 13u, 14u);
    if (is_borrow) {
        qrm_fill_circle(strip_buf, 292u, 28u, 10, 14, 4, 245u, 214u, 166u, false);
        qrm_draw_utf8(strip_buf, 292u, 28u, 22, 6, 15,
#ifdef Z5_V060
                      zh ? "连入相机热点  扫码下载" : "JOIN CAMERA WI-FI FIRST",
#else
                      zh ? "原厂热点  扫码存相册" : "STOCK AP  SCAN TO SAVE",
#endif
                      218u, 214u, 206u, 240u, 0);
    } else {
        /* Step 1 node */
        qrm_fill_circle(strip_buf, 292u, 28u, 10, 14, 4,
                        is_step1 ? 224u : 112u, is_step1 ? 68u : 110u, is_step1 ? 38u : 104u, !is_step1);
        qrm_draw_utf8(strip_buf, 292u, 28u, 22, 6, 15,
                      zh ? "1 连网" : "1 WI-FI",
                      is_step1 ? 244u : 122u, is_step1 ? 242u : 119u, is_step1 ? 237u : 112u, 245u, 0);
        /* Connector line */
        for (int lx = 96; lx < 146; lx++) {
            qrm_blend_px(strip_buf, 292u, 28u, lx, 14, 62u, 60u, 56u, 255u);
        }
        /* Step 2 node */
        qrm_fill_circle(strip_buf, 292u, 28u, 160, 14, 4,
                        !is_step1 ? 245u : 112u, !is_step1 ? 214u : 110u, !is_step1 ? 166u : 104u, is_step1);
        qrm_draw_utf8(strip_buf, 292u, 28u, 172, 6, 15,
                      zh ? "2 传图" : "2 SAVE",
                      !is_step1 ? 244u : 122u, !is_step1 ? 242u : 119u, !is_step1 ? 237u : 112u, 245u, 0);
    }
    bk->blit_strip(ctx, 20, 354, 292u, 28u, strip_buf);

    /* 4. Vertical hairline divider separating QR from Right Atelier Panel */
    bk->fill_rect(ctx, 328, 36, 1, 350, 0x262523FFu);

    /* 5. Right Column (x=344..616, w=272) */
    const unsigned RW = 272u;
    char line[64];

    /* 5a. Top Mode Badge Pill (y=36, h=28) */
    qrm_fill_strip(strip_buf, RW, 28u, 13u, 13u, 14u);
    if (is_borrow) {
        qrm_fill_circle(strip_buf, RW, 28u, 6, 14, 4, 245u, 214u, 166u, false);
        qrm_draw_utf8(strip_buf, RW, 28u, 18, 6, 15,
                      zh ? "无线快传  原厂热点" : "CAMERA WI-FI",
                      245u, 214u, 166u, 245u, 0);
    } else if (is_step1) {
        qrm_fill_circle(strip_buf, RW, 28u, 6, 14, 4, 224u, 68u, 38u, false);
        unsigned p = qrm_cat(line, 0, sizeof(line), info->ap_band == 5u ? "5G AP  " : info->ap_band ? "2.4G AP  " : "WI-FI  ");
        qrm_cat(line, p, sizeof(line), zh ? "步 1/2" : "STEP 1/2");
        qrm_draw_utf8(strip_buf, RW, 28u, 18, 6, 15, line, 245u, 214u, 166u, 245u, 0);
    } else {
        qrm_fill_circle(strip_buf, RW, 28u, 6, 14, 4, 245u, 214u, 166u, false);
        qrm_draw_utf8(strip_buf, RW, 28u, 18, 6, 15,
                      zh ? "步 2/2" : "STEP 2/2",
                      245u, 214u, 166u, 245u, 0);
    }
    bk->blit_strip(ctx, 344, 36, RW, 28u, strip_buf);

    /* 5b. Primary Action Headline (y=72, h=28) */
    qrm_fill_strip(strip_buf, RW, 28u, 13u, 13u, 14u);
    qrm_draw_utf8(strip_buf, RW, 28u, 0, 5, 17,
                  is_step1 ? (zh ? "手机扫码连网" : "SCAN TO JOIN WI-FI")
                           : (zh ? "扫码直存相册" : "SCAN TO DOWNLOAD"),
                  244u, 242u, 237u, 250u, 0);
    bk->blit_strip(ctx, 344, 72, RW, 28u, strip_buf);

    /* 5c. Recessed Credential Well (x=342..618, y=114..260) */
    bk->fill_rect(ctx, 342, 114, 274, 146, 0x2D2C29FFu); /* 1px hairline border */
    bk->fill_rect(ctx, 343, 115, 272, 144, 0x151518FFu); /* matte obsidian well */

    /* Well Field 1 Label (y=124) */
    qrm_fill_strip(strip_buf, 252u, 22u, 21u, 21u, 24u);
    qrm_draw_utf8(strip_buf, 252u, 22u, 0, 4, 12,
                  is_step1 ? (zh ? "热点 SSID" : "WI-FI SSID")
                           : (zh ? "网址 URL" : "WEB URL"),
                  140u, 137u, 130u, 230u, 1);
    bk->blit_strip(ctx, 354, 124, 252u, 22u, strip_buf);

    /* Well Field 1 Value (y=148) */
    qrm_fill_strip(strip_buf, 252u, 28u, 21u, 21u, 24u);
    if (is_step1) {
        qrm_draw_utf8(strip_buf, 252u, 28u, 0, 4, 19,
                      info->ssid[0] ? info->ssid : "Z5II-AP",
                      244u, 242u, 237u, 255u, 1);
    } else {
        qrm_fmt_ip_port(line, sizeof(line), info->ip_be32, info->port);
        qrm_draw_utf8(strip_buf, 252u, 28u, 0, 5, 16, line, 244u, 242u, 237u, 255u, 0);
    }
    bk->blit_strip(ctx, 354, 148, 252u, 28u, strip_buf);

    /* Inner well divider */
    bk->fill_rect(ctx, 354, 184, 250, 1, 0x262523FFu);

    /* Well Field 2 Label (y=194) */
    qrm_fill_strip(strip_buf, 252u, 22u, 21u, 21u, 24u);
    qrm_draw_utf8(strip_buf, 252u, 22u, 0, 4, 12,
                  is_step1 ? (zh ? "密码 PASS" : "PASSWORD")
                           : "PIN",
                  140u, 137u, 130u, 230u, 1);
    bk->blit_strip(ctx, 354, 194, 252u, 22u, strip_buf);

    /* Well Field 2 Value (y=218, Amber-Gold #F5D6A6, group PIN only) */
    qrm_fill_strip(strip_buf, 252u, 30u, 21u, 21u, 24u);
    /* An inserted space changes a manually entered WPA password. */
    if (is_step1) qrm_cat(line,0,sizeof(line),info->psk);
    else qrm_fmt_grouped_8(line,sizeof(line),info->pin);
    qrm_draw_utf8(strip_buf, 252u, 30u, 0, 4, 21, line, 245u, 214u, 166u, 255u, 1);
    bk->blit_strip(ctx, 354, 218, 252u, 30u, strip_buf);

    /* 5d. Photo Filename + Size (y=276, h=26) */
    qrm_fill_strip(strip_buf, RW, 26u, 13u, 13u, 14u);
    unsigned pos = qrm_cat(line, 0, sizeof(line), info->photo_name[0] ? info->photo_name : "READY");
    if (info->photo_total > 0u) {
        char mb[20];
        qrm_fmt_mb(mb, sizeof(mb), info->photo_total);
        pos = qrm_cat(line, pos, sizeof(line), "  ");
        qrm_cat(line, pos, sizeof(line), mb);
    }
    qrm_draw_utf8(strip_buf, RW, 26u, 0, 5, 14, line, 214u, 210u, 202u, 240u, 0);
    bk->blit_strip(ctx, 344, 276, RW, 26u, strip_buf);

    /* 5e. P2F Queue or Live Client Status (y=308, h=26) */
    qrm_fill_strip(strip_buf, RW, 26u, 13u, 13u, 14u);
    if (info->p2f_mode != 0u) {
        unsigned p = qrm_cat(line, 0, sizeof(line), zh ? "保护即飞  待传 " : "P2F  WAIT ");
        p = qrm_u32_to_str(line, p, sizeof(line), info->p2f_queued);
        p = qrm_cat(line, p, sizeof(line), zh ? "  已飞 " : "  SENT ");
        qrm_u32_to_str(line, p, sizeof(line), info->p2f_sent);
        qrm_draw_utf8(strip_buf, RW, 26u, 0, 5, 14, line, 245u, 214u, 166u, 230u, 0);
    } else if (info->client_ip[0]) {
        unsigned p = qrm_cat(line, 0, sizeof(line), zh ? "已连入 " : "PEER ");
        qrm_cat(line, p, sizeof(line), info->client_ip);
        qrm_draw_utf8(strip_buf, RW, 26u, 0, 5, 14, line, 245u, 214u, 166u, 230u, 0);
    } else {
        qrm_draw_utf8(strip_buf, RW, 26u, 0, 5, 14,
                      is_step1 ? (zh ? "等手机扫码连网..." : "WAITING FOR SCAN...")
                               : (zh ? "等手机扫码下载..." : "READY TO DOWNLOAD..."),
                      148u, 144u, 136u, 220u, 0);
    }
    bk->blit_strip(ctx, 344, 308, RW, 26u, strip_buf);

    /* 5f. Footer Key Legend (y=356, h=26) */
    qrm_fill_strip(strip_buf, RW, 26u, 13u, 13u, 14u);
    qrm_draw_utf8(strip_buf, RW, 26u, 0, 6, 13,
                  (!is_borrow && info->has_s1 && info->has_s2)
                      ? (zh ? "[OK] 切步    [MENU] 关闭" : "[OK] FLIP   [MENU] CLOSE")
                      : (zh ? "[OK/MENU] 关闭返回" : "[OK/MENU] CLOSE"),
                  132u, 129u, 122u, 220u, 0);
    bk->blit_strip(ctx, 344, 356, RW, 26u, strip_buf);
}
#endif /* Z5_QR_MODAL_IMPL */
