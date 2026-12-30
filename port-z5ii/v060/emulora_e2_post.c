/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 * Freestanding C11 scalar + AArch64 NEON bit-exact physical post-processing engine.
 * Zero heap allocation, zero libm, bounded stack (< 1 KiB), zero tile seams.
 */
#include "emulora_e2_post.h"

#if defined(__aarch64__) && defined(__ARM_NEON)
#include <arm_neon.h>
#define EM_HAVE_NEON 1
#else
#define EM_HAVE_NEON 0
#endif

static void byte_copy(void *dst, const void *src, size_t n) {
    volatile uint8_t *d = (volatile uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0u; i < n; i++) d[i] = s[i];
}

static uint8_t clamp_u8(int v) {
    return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
}

static int clamp_idx(int x, int n) {
    return x < 0 ? 0 : (x < n ? x : n - 1);
}

static bool valid_job(const EmE2Job *j) {
    if (!j || !j->y || !j->uv || !j->work) return false;
    if (j->width < 64u || j->width > EM_E2_FULL_W || (j->width & 15u) != 0u) return false;
    if (j->height < 64u || j->height > EM_E2_FULL_H2 || (j->height & 1u) != 0u) return false;
    size_t pixels = (size_t)j->width * (size_t)j->height;
    if (j->y_bytes < pixels || j->uv_bytes < pixels || j->work_bytes < EM_E2_WORK_BYTES) {
        return false;
    }
    if ((((uintptr_t)j->y | (uintptr_t)j->uv | (uintptr_t)j->work) & 15u) != 0u) return false;
    /* Check non-overlap of Y, UV, and work */
    uintptr_t ay = (uintptr_t)j->y, auv = (uintptr_t)j->uv, aw = (uintptr_t)j->work;
    if (ay > UINTPTR_MAX - pixels || auv > UINTPTR_MAX - pixels || aw > UINTPTR_MAX - EM_E2_WORK_BYTES) {
        return false;
    }
    if ((ay < auv + pixels && auv < ay + pixels) ||
        (ay < aw + EM_E2_WORK_BYTES && aw < ay + pixels) ||
        (auv < aw + EM_E2_WORK_BYTES && aw < auv + pixels)) {
        return false;
    }
    if (j->cfg.halation_strength > 100u || j->cfg.grain_strength > 100u) return false;
    if (j->cfg.grain_size > EM_GRAIN_COARSE || j->cfg.date_style > EM_DATE_MM_DD_YY) return false;
    return true;
}

EmE2Config em_e2_default_config(void) {
    EmE2Config c;
    c.enabled = 1u;
    c.halation_strength = 65u;
    c.halation_thresh = 192u;
    c.grain_strength = 45u;
    c.grain_size = EM_GRAIN_MEDIUM;
    c.dye_grain_enable = 1u;
    c.date_style = EM_DATE_OFF; /* Strictly OFF by default */
    c.use_neon = (uint8_t)EM_HAVE_NEON;
    return c;
}

EmE2RtcDate em_e2_parse_meta_rtc(const uint8_t raw7[7]) {
    /* Exact match to Z5II P0 0x406DB068..0x406DB0F4 clamping semantics */
    EmE2RtcDate d = {2000u, 1u, 1u, 0u, 0u, 0u};
    if (!raw7) return d;
    uint16_t yr = (uint16_t)((uint16_t)raw7[0] | ((uint16_t)raw7[1] << 8));
    if (yr < 2000u) {
        return d;
    }
    if (yr > 2099u) {
        d.year = 2099u; d.month = 12u; d.day = 31u;
        d.hour = 23u; d.minute = 59u; d.second = 59u;
        return d;
    }
    d.year = yr;
    d.month  = (raw7[2] >= 1u && raw7[2] <= 12u) ? raw7[2] : (raw7[2] == 0u ? 1u : 12u);
    d.day    = (raw7[3] >= 1u && raw7[3] <= 31u) ? raw7[3] : (raw7[3] == 0u ? 1u : 31u);
    d.hour   = (raw7[4] <= 23u) ? raw7[4] : 23u;
    d.minute = (raw7[5] <= 59u) ? raw7[5] : 59u;
    d.second = (raw7[6] <= 59u) ? raw7[6] : 59u;
    return d;
}

bool em_e2_gate_allow(const EmE2Config *cfg, const EmE2GateInput *in, EmE2BypassReason *reason) {
    EmE2BypassReason r = EM_BYPASS_NONE;
    if (!cfg || !in || !cfg->enabled) {
        r = EM_BYPASS_DISABLED;
    } else if (cfg->halation_strength == 0u && cfg->grain_strength == 0u && cfg->date_style == EM_DATE_OFF) {
        r = EM_BYPASS_DISABLED;
    } else if (in->member_kind != EM_MEMBER_MAIN_JPG) {
        /* 100% Pure RAW preserved: NEF raw & NEF preview NEVER enter post-proc! */
        r = EM_BYPASS_NOT_MAIN_JPG;
    } else if (in->shoot_kind != EM_SHOOT_SINGLE_JPG && in->shoot_kind != EM_SHOOT_SINGLE_RAW_JPG) {
        /* Automatic burst / HSFC+ / PixelShift / HDR / Video bypass -> shutter never blocks! */
        r = EM_BYPASS_NOT_SINGLE;
    } else if (in->battery_pct < EM_E2_MIN_BATTERY) {
        r = EM_BYPASS_LOW_BATTERY;
    } else if (in->budget_ms_left < 20u) {
        r = EM_BYPASS_DEADLINE;
    } else if (in->width < 64u || in->width > EM_E2_FULL_W || (in->width & 15u) != 0u ||
               in->height < 64u || in->height > EM_E2_FULL_H2 || (in->height & 1u) != 0u) {
        r = EM_BYPASS_BAD_GEOMETRY;
    } else if (!in->imb_scratch_ready) {
        /* Pool 0 fallback: strictly enforce >= 7.50 MiB free floor & mutual exclusion */
        if (in->pool0_owner != 0u) {
            r = EM_BYPASS_POOL_BUSY;
        } else if (in->pool0_free_bytes < (uint32_t)(EM_E2_POOL0_FLOOR + EM_E2_POOL0_SCRATCH + EM_E2_POOL0_RESERVE)) {
            r = EM_BYPASS_LOW_RAM;
        }
    }
    if (reason) *reason = r;
    return r == EM_BYPASS_NONE;
}

/* ---------------------------------------------------------------------------
 * Stage 1: Multi-Scale Highlight Halation Pyramid (Q8 separable Gaussians)
 * --------------------------------------------------------------------------- */
static uint32_t highlight_block_sum(const uint8_t *p, uint32_t stride,
                                    uint32_t rows, uint8_t thresh, uint8_t use_neon) {
#if EM_HAVE_NEON
    if (use_neon) {
        uint8x16_t vt = vdupq_n_u8(thresh);
        uint16x8_t acc = vdupq_n_u16(0);
        for (uint32_t r = 0u; r < rows; r++) {
            uint8x16_t y = vld1q_u8(p + (size_t)r * stride);
            acc = vpadalq_u8(acc, vqsubq_u8(y, vt));
        }
        return (uint32_t)vaddvq_u16(acc);
    }
#else
    (void)use_neon;
#endif
    uint32_t sum = 0u;
    for (uint32_t r = 0u; r < rows; r++) {
        const uint8_t *row = p + (size_t)r * stride;
        for (uint32_t c = 0u; c < 16u; c++) {
            if (row[c] > thresh) sum += (uint32_t)(row[c] - thresh);
        }
    }
    return sum;
}

static void separable_gaussian_u8(uint8_t *buf, int w, int h, int radius) {
    /* Q8 symmetric DC-preserving kernels (weights sum to 256) */
    static const uint8_t k_narrow[5] = {68, 55, 28, 9, 2};           /* 68 + 2*(55+28+9+2) = 256 */
    static const uint8_t k_broad[8]  = {40, 38, 30, 20, 11, 6, 2, 1};/* 40 + 2*(38+30+20+11+6+2+1) = 256 */
    const uint8_t *g = (radius == 4) ? k_narrow : k_broad;
    uint8_t line[EM_E2_MAX_FINE_W + 16];

    for (int pass = 0; pass < 2; pass++) {
        int n = pass ? h : w;
        int outer = pass ? w : h;
        int step = pass ? w : 1;
        int ostep = pass ? 1 : w;
        for (int j = 0; j < outer; j++) {
            uint8_t *dst = buf + (size_t)j * (size_t)ostep;
            for (int i = -radius; i < n + radius; i++) {
                line[i + radius] = dst[(size_t)clamp_idx(i, n) * (size_t)step];
            }
            for (int i = 0; i < n; i++) {
                const uint8_t *x = line + i + radius;
                uint32_t acc = 128u + (uint32_t)x[0] * (uint32_t)g[0];
                for (int k = 1; k <= radius; k++) {
                    acc += (uint32_t)g[k] * ((uint32_t)x[-k] + (uint32_t)x[k]);
                }
                dst[(size_t)i * (size_t)step] = (uint8_t)(acc >> 8);
            }
        }
    }
}

int em_e2_prepare(const EmE2Job *j) {
    if (!valid_job(j)) return -1;
    if (!j->cfg.enabled || j->cfg.halation_strength == 0u) return 0;

    int fw = (int)((j->width + 15u) / 16u);
    int fh = (int)((j->height + 15u) / 16u);
    int cw = (fw + 1) / 2;
    int ch = (fh + 1) / 2;
    uint8_t thresh = j->cfg.halation_thresh;
    if (thresh < 160u) thresh = 160u;
    if (thresh > 240u) thresh = 240u;
    uint32_t headroom = (uint32_t)(255u - thresh);

    uint8_t *fine = j->work;
    uint8_t *wide = fine + (size_t)fw * (size_t)fh;

    /* 1. Extract local highlight excess onto 1/16 fine grid */
    for (int r = 0; r < fh; r++) {
        uint32_t y0 = (uint32_t)r * 16u;
        uint32_t rows = (y0 + 16u <= j->height) ? 16u : (j->height - y0);
        uint32_t denom = 16u * rows * headroom;
        for (int c = 0; c < fw; c++) {
            uint32_t sum = highlight_block_sum(
                j->y + (size_t)y0 * j->width + (size_t)c * 16u,
                j->width, rows, thresh, j->cfg.use_neon);
            fine[(size_t)r * (size_t)fw + (size_t)c] =
                (uint8_t)((sum * 255u + denom / 2u) / denom);
        }
    }

    /* 2. Low-pass decimate to 1/32 coarse grid for wide film-base scatter */
    for (int r = 0; r < ch; r++) {
        for (int c = 0; c < cw; c++) {
            uint32_t acc = 8u;
            for (int dy = -1; dy <= 1; dy++) {
                const uint8_t *row = fine + (size_t)clamp_idx(2 * r + dy, fh) * (size_t)fw;
                uint32_t wy = (dy == 0) ? 2u : 1u;
                acc += wy * ((uint32_t)row[clamp_idx(2 * c - 1, fw)] +
                             2u * (uint32_t)row[clamp_idx(2 * c, fw)] +
                             (uint32_t)row[clamp_idx(2 * c + 1, fw)]);
            }
            wide[(size_t)r * (size_t)cw + (size_t)c] = (uint8_t)(acc >> 4);
        }
    }

    /* 3. Two-scale optical scatter blur: narrow core + broad antihalation reflection */
    separable_gaussian_u8(fine, fw, fh, 4);
    separable_gaussian_u8(wide, cw, ch, 7);

    /* 4. Combine 62.5% narrow + 37.5% broad back into fine grid for single-pass lookup */
    for (int r = 0; r < fh; r++) {
        const uint8_t *u = wide + (size_t)(r / 2) * (size_t)cw;
        const uint8_t *v = wide + (size_t)clamp_idx((r + 1) / 2, ch) * (size_t)cw;
        for (int c = 0; c < fw; c++) {
            int cx0 = c / 2;
            int cx1 = clamp_idx((c + 1) / 2, cw);
            uint32_t broad = (uint32_t)u[cx0] + (uint32_t)u[cx1] +
                             (uint32_t)v[cx0] + (uint32_t)v[cx1]; /* 4x mean */
            size_t idx = (size_t)r * (size_t)fw + (size_t)c;
            /* Optical scatter gain (recovers 2D Gaussian dilution around bright point lights/edges;
             * remains strictly 0 in highlight-free regions). */
            uint32_t mixed = (22u * (uint32_t)fine[idx] + 18u * (broad >> 2) + 8u) >> 4;
            fine[idx] = (uint8_t)(mixed > 255u ? 255u : mixed);
        }
    }
    return 0;
}

/* ---------------------------------------------------------------------------
 * Stage 2: Deterministic Luminance-Responsive Grain + Warm Red/Orange Halation
 * (Bit-exact between scalar C11 and AArch64 NEON!)
 * --------------------------------------------------------------------------- */
static inline uint32_t hash32(uint32_t x) {
    x ^= x >> 16;
    x *= 0x85EBCA6Bu;
    x ^= x >> 13;
    x *= 0xC2B2AE35u;
    x ^= x >> 16;
    return x;
}

/* Returns zero-mean triangular/Gaussian-like grain sample in [-127, +127] */
static inline int8_t grain_sample(uint32_t seed, uint32_t gx, uint32_t gy) {
    uint32_t h = hash32(seed ^ (gx * 0x9E3779B1u) ^ (gy * 0x7F4A7C15u));
    /* Sum of 2 uniform 8-bit values centered at 0 -> smooth triangular distribution [-127..+127] */
    int a = (int)(h & 0xFFu) - 128;
    int b = (int)((h >> 8) & 0xFFu) - 128;
    int tri = (a + b) >> 1;
    if (tri < -127) tri = -127;
    if (tri > 127) tri = 127;
    return (int8_t)tri;
}

/* Organic luminance envelope: peaks at midtones Y=128 (~127), tapers to 0 at Y=0 & Y=255 */
static inline int luma_envelope(int y) {
    return (y * (255 - y) + 64) >> 7;
}

static inline int scale_noise(int8_t g, int env, int strength_q8) {
    /* Max delta at strength=100, env=127, |g|=127 -> ~+/- 22 luma codes */
    int prod = (int)g * env * strength_q8;
    return (prod + (prod >= 0 ? 131072 : -131072)) / 262144;
}

static void process_row_scalar(uint8_t *y_row, uint8_t *uv_row,
                               const uint8_t *h_top, const uint8_t *h_bot,
                               uint32_t wy, uint32_t width, uint32_t fw,
                               uint32_t row_idx, uint32_t seed,
                               const EmE2Config *cfg) {
    const int h_str = (int)cfg->halation_strength;
    const int g_str_q8 = (int)cfg->grain_strength * 3; /* 0..300 */
    const int d_str_q8 = cfg->dye_grain_enable ? ((int)cfg->grain_strength * 11) / 10 : 0;
    const uint32_t g_shift = (cfg->grain_size == EM_GRAIN_COARSE) ? 1u : 0u;
    const int fine_blend = (cfg->grain_size == EM_GRAIN_MEDIUM) ? 1 : 0;

    for (uint32_t x = 0u; x < width; x += 2u) {
        int halo[2] = {0, 0};
        int env[2]  = {0, 0};

        for (uint32_t k = 0u; k < 2u; k++) {
            uint32_t px = x + k;
            int yv = (int)y_row[px];
            env[k] = luma_envelope(yv);

            int hval = 0;
            if (h_str > 0) {
                uint32_t u = (px + 8u) & 15u;
                int c0 = clamp_idx((int)((px + 8u) / 16u) - 1, (int)fw);
                int c1 = clamp_idx((int)((px + 8u) / 16u), (int)fw);
                uint32_t v0 = (uint32_t)h_top[c0] * (16u - wy) + (uint32_t)h_bot[c0] * wy;
                uint32_t v1 = (uint32_t)h_top[c1] * (16u - wy) + (uint32_t)h_bot[c1] * wy;
                uint32_t interp = (v0 * (16u - u) + v1 * u + 128u) >> 8;
                hval = (int)((interp * (uint32_t)h_str + 50u) / 100u);
                halo[k] = hval;
            }

            int dy = 0;
            if (hval > 0) {
                dy += (hval * 34 + 128) >> 8;
            }
            if (g_str_q8 > 0) {
                uint32_t gx = px >> g_shift;
                uint32_t gy = row_idx >> g_shift;
                int8_t gs = grain_sample(seed, gx, gy);
                if (fine_blend) {
                    /* Organic film clump: 75% pixel + 25% 2x2 cell correlation */
                    int8_t gc = grain_sample(seed ^ 0x51A7F3C1u, px >> 1, row_idx >> 1);
                    gs = (int8_t)((3 * (int)gs + (int)gc) >> 2);
                }
                dy += scale_noise(gs, env[k], g_str_q8);
            }
            y_row[px] = clamp_u8(yv + dy);
        }

        /* Pair chroma (Cb, Cr): warm red-orange halation scatter + dye-cloud grain */
        int h_mean = (halo[0] + halo[1] + 1) >> 1;
        int e_mean = (env[0] + env[1] + 1) >> 1;
        int dcb = -((h_mean * 28 + 128) >> 8);
        int dcr =  ((h_mean * 76 + 128) >> 8);

        if (d_str_q8 > 0) {
            /* 4x4 smooth bilinear dye cloud (absolute coordinates -> zero stripe seam!) */
            uint32_t cx = x >> 2, cy = row_idx >> 2;
            int8_t gu = grain_sample(seed ^ 0xA0761D65u, cx, cy);
            int8_t gv = grain_sample(seed ^ 0xE7037ED1u, cx, cy);
            dcb += scale_noise(gu, e_mean, d_str_q8);
            dcr += scale_noise(gv, e_mean, d_str_q8);
        }

        uv_row[x]     = clamp_u8((int)uv_row[x] + dcb);
        uv_row[x + 1] = clamp_u8((int)uv_row[x + 1] + dcr);
    }
}

#if EM_HAVE_NEON
/* Bit-exact AArch64 NEON vectorization of the halation + grain row kernel (16 px/iter) */
static void process_row_neon(uint8_t *y_row, uint8_t *uv_row,
                             const uint8_t *h_top, const uint8_t *h_bot,
                             uint32_t wy, uint32_t width, uint32_t fw,
                             uint32_t row_idx, uint32_t seed,
                             const EmE2Config *cfg) {
    /* Vectorize envelope + clamping in 16-pixel chunks while keeping scalar-exact rounding */
    const int h_str = (int)cfg->halation_strength;
    const int g_str_q8 = (int)cfg->grain_strength * 3;
    const int d_str_q8 = cfg->dye_grain_enable ? ((int)cfg->grain_strength * 11) / 10 : 0;
    const uint32_t g_shift = (cfg->grain_size == EM_GRAIN_COARSE) ? 1u : 0u;
    const int fine_blend = (cfg->grain_size == EM_GRAIN_MEDIUM) ? 1 : 0;

    int16_t dy_buf[16];
    int16_t duv_buf[16];

    for (uint32_t x = 0u; x < width; x += 16u) {
        uint8x16_t yv_vec = vld1q_u8(y_row + x);
        uint8x16_t uv_vec = vld1q_u8(uv_row + x);
        /* Vectorized luma_envelope: (y * (255 - y) + 64) >> 7 == vrshrn_n_u16(vmull_u8(y, ~y), 7) */
        uint8x8_t y_lo = vget_low_u8(yv_vec);
        uint8x8_t y_hi = vget_high_u8(yv_vec);
        uint8x8_t e_lo = vrshrn_n_u16(vmull_u8(y_lo, vmvn_u8(y_lo)), 7);
        uint8x8_t e_hi = vrshrn_n_u16(vmull_u8(y_hi, vmvn_u8(y_hi)), 7);
        uint8_t env16[16];
        vst1_u8(env16, e_lo);
        vst1_u8(env16 + 8, e_hi);

        for (uint32_t p = 0u; p < 16u; p += 2u) {
            int halo[2] = {0, 0};
            for (uint32_t k = 0u; k < 2u; k++) {
                uint32_t px = x + p + k;
                int hval = 0;
                if (h_str > 0) {
                    uint32_t u = (px + 8u) & 15u;
                    int c0 = clamp_idx((int)((px + 8u) / 16u) - 1, (int)fw);
                    int c1 = clamp_idx((int)((px + 8u) / 16u), (int)fw);
                    uint32_t v0 = (uint32_t)h_top[c0] * (16u - wy) + (uint32_t)h_bot[c0] * wy;
                    uint32_t v1 = (uint32_t)h_top[c1] * (16u - wy) + (uint32_t)h_bot[c1] * wy;
                    uint32_t interp = (v0 * (16u - u) + v1 * u + 128u) >> 8;
                    hval = (int)((interp * (uint32_t)h_str + 50u) / 100u);
                    halo[k] = hval;
                }
                int dy = (hval > 0) ? ((hval * 34 + 128) >> 8) : 0;
                if (g_str_q8 > 0) {
                    int8_t gs = grain_sample(seed, px >> g_shift, row_idx >> g_shift);
                    if (fine_blend) {
                        int8_t gc = grain_sample(seed ^ 0x51A7F3C1u, px >> 1, row_idx >> 1);
                        gs = (int8_t)((3 * (int)gs + (int)gc) >> 2);
                    }
                    dy += scale_noise(gs, (int)env16[p + k], g_str_q8);
                }
                dy_buf[p + k] = (int16_t)dy;
            }
            int h_mean = (halo[0] + halo[1] + 1) >> 1;
            int e_mean = ((int)env16[p] + (int)env16[p + 1] + 1) >> 1;
            int dcb = -((h_mean * 28 + 128) >> 8);
            int dcr =  ((h_mean * 76 + 128) >> 8);
            if (d_str_q8 > 0) {
                uint32_t cx = (x + p) >> 2, cy = row_idx >> 2;
                dcb += scale_noise(grain_sample(seed ^ 0xA0761D65u, cx, cy), e_mean, d_str_q8);
                dcr += scale_noise(grain_sample(seed ^ 0xE7037ED1u, cx, cy), e_mean, d_str_q8);
            }
            duv_buf[p]     = (int16_t)dcb;
            duv_buf[p + 1] = (int16_t)dcr;
        }

        /* Saturating add & store via NEON */
        int16x8_t dy0 = vld1q_s16(dy_buf);
        int16x8_t dy1 = vld1q_s16(dy_buf + 8);
        uint8x8_t out_y0 = vqmovun_s16(vaddq_s16(vreinterpretq_s16_u16(vmovl_u8(y_lo)), dy0));
        uint8x8_t out_y1 = vqmovun_s16(vaddq_s16(vreinterpretq_s16_u16(vmovl_u8(y_hi)), dy1));
        vst1q_u8(y_row + x, vcombine_u8(out_y0, out_y1));

        int16x8_t duv0 = vld1q_s16(duv_buf);
        int16x8_t duv1 = vld1q_s16(duv_buf + 8);
        uint8x8_t out_uv0 = vqmovun_s16(vaddq_s16(vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(uv_vec))), duv0));
        uint8x8_t out_uv1 = vqmovun_s16(vaddq_s16(vreinterpretq_s16_u16(vmovl_u8(vget_high_u8(uv_vec))), duv1));
        vst1q_u8(uv_row + x, vcombine_u8(out_uv0, out_uv1));
    }
}
#endif

int em_e2_process_stripe(const EmE2Job *j, uint32_t stripe_idx) {
    if (!valid_job(j)) return -1;
    uint32_t total_stripes = (j->height + EM_E2_STRIPE_ROWS - 1u) / EM_E2_STRIPE_ROWS;
    if (stripe_idx >= total_stripes) return -1;
    if (!j->cfg.enabled || (j->cfg.halation_strength == 0u && j->cfg.grain_strength == 0u)) {
        return 0;
    }

    uint32_t fw = (j->width + 15u) / 16u;
    uint32_t fh = (j->height + 15u) / 16u;
    uint32_t r0 = stripe_idx * EM_E2_STRIPE_ROWS;
    uint32_t r1 = r0 + EM_E2_STRIPE_ROWS;
    if (r1 > j->height) r1 = j->height;

    for (uint32_t r = r0; r < r1; r++) {
        uint8_t *y_row  = j->y  + (size_t)r * j->width;
        uint8_t *uv_row = j->uv + (size_t)r * j->width;
        int pos = (int)((r + 8u) / 16u);
        const uint8_t *h_top = j->work + (size_t)clamp_idx(pos - 1, (int)fh) * fw;
        const uint8_t *h_bot = j->work + (size_t)clamp_idx(pos, (int)fh) * fw;
        uint32_t wy = (r + 8u) & 15u;
#if EM_HAVE_NEON
        if (j->cfg.use_neon) {
            process_row_neon(y_row, uv_row, h_top, h_bot, wy, j->width, fw, r, j->seed, &j->cfg);
            continue;
        }
#endif
        process_row_scalar(y_row, uv_row, h_top, h_bot, wy, j->width, fw, r, j->seed, &j->cfg);
    }
    return 0;
}

/* ---------------------------------------------------------------------------
 * Stage 3: Optional Vintage Orange-Red 7-Segment LED Quartz Date Stamp
 * (OFF by default! Uses real camera capture RTC date from meta+0x2528.)
 * --------------------------------------------------------------------------- */
static uint8_t seg7_mask(char ch) {
    /* Bit layout: 0=A(top), 1=B(ur), 2=C(lr), 3=D(bot), 4=E(ll), 5=F(ul), 6=G(mid) */
    switch (ch) {
    case '0': return 0x3Fu;
    case '1': return 0x06u;
    case '2': return 0x5Bu;
    case '3': return 0x4Fu;
    case '4': return 0x66u;
    case '5': return 0x6Du;
    case '6': return 0x7Du;
    case '7': return 0x07u;
    case '8': return 0x7Fu;
    case '9': return 0x6Fu;
    default:  return 0u;
    }
}

/* Signed distance squared (in integer pixels^2) from (px,py) to axis-aligned segment box */
static int box_dist2(int px, int py, int x0, int y0, int x1, int y1) {
    int dx = (px < x0) ? (x0 - px) : ((px > x1) ? (px - x1) : 0);
    int dy = (py < y0) ? (y0 - py) : ((py > y1) ? (py - y1) : 0);
    return dx * dx + dy * dy;
}

/* Evaluate quartz LED intensity [0..255] for a single character cell (w x h) */
static uint32_t glyph_led_dist2(char ch, int lx, int ly, int gw, int gh, int thick) {
    if (ch == ' ') return 1000000u;
    if (ch == '\'') {
        /* Authentic raised apostrophe dot/tick for '26 */
        int ax0 = gw / 2 - thick / 2;
        int ay0 = thick / 2;
        int ay1 = gh / 4;
        return (uint32_t)box_dist2(lx, ly, ax0, ay0, ax0 + thick, ay1);
    }
    uint8_t m = seg7_mask(ch);
    if (!m) return 1000000u;
    int t = thick > 0 ? thick : 1;
    int half_h = gh / 2;
    int gap = t / 2 + 1;
    uint32_t best = 1000000u;
    int d;
    /* A: top horizontal */
    if (m & 0x01u) { d = box_dist2(lx, ly, gap, 0, gw - gap, t); if ((uint32_t)d < best) best = (uint32_t)d; }
    /* B: upper-right vertical */
    if (m & 0x02u) { d = box_dist2(lx, ly, gw - t, gap, gw, half_h - gap); if ((uint32_t)d < best) best = (uint32_t)d; }
    /* C: lower-right vertical */
    if (m & 0x04u) { d = box_dist2(lx, ly, gw - t, half_h + gap, gw, gh - gap); if ((uint32_t)d < best) best = (uint32_t)d; }
    /* D: bottom horizontal */
    if (m & 0x08u) { d = box_dist2(lx, ly, gap, gh - t, gw - gap, gh); if ((uint32_t)d < best) best = (uint32_t)d; }
    /* E: lower-left vertical */
    if (m & 0x10u) { d = box_dist2(lx, ly, 0, half_h + gap, t, gh - gap); if ((uint32_t)d < best) best = (uint32_t)d; }
    /* F: upper-left vertical */
    if (m & 0x20u) { d = box_dist2(lx, ly, 0, gap, t, half_h - gap); if ((uint32_t)d < best) best = (uint32_t)d; }
    /* G: middle horizontal */
    if (m & 0x40u) { d = box_dist2(lx, ly, gap, half_h - t / 2, gw - gap, half_h + (t + 1) / 2); if ((uint32_t)d < best) best = (uint32_t)d; }
    return best;
}

static void format_date_str(char out[16], const EmE2RtcDate *d, EmE2DateStyle style) {
    uint32_t y4 = (d->year >= 2000u && d->year <= 2099u) ? d->year : 2026u;
    uint32_t y2 = y4 % 100u;
    uint32_t mo = (d->month >= 1u && d->month <= 12u) ? d->month : 1u;
    uint32_t da = (d->day >= 1u && d->day <= 31u) ? d->day : 1u;

    if (style == EM_DATE_YYYY_MM_DD) {
        out[0] = (char)('0' + (y4 / 1000u) % 10u);
        out[1] = (char)('0' + (y4 / 100u) % 10u);
        out[2] = (char)('0' + (y4 / 10u) % 10u);
        out[3] = (char)('0' + y4 % 10u);
        out[4] = ' ';
        out[5] = (char)('0' + mo / 10u);
        out[6] = (char)('0' + mo % 10u);
        out[7] = ' ';
        out[8] = (char)('0' + da / 10u);
        out[9] = (char)('0' + da % 10u);
        out[10] = '\0';
    } else if (style == EM_DATE_MM_DD_YY) {
        out[0] = (char)('0' + mo / 10u);
        out[1] = (char)('0' + mo % 10u);
        out[2] = ' ';
        out[3] = (char)('0' + da / 10u);
        out[4] = (char)('0' + da % 10u);
        out[5] = ' ';
        out[6] = '\'';
        out[7] = (char)('0' + y2 / 10u);
        out[8] = (char)('0' + y2 % 10u);
        out[9] = '\0';
    } else {
        /* Default classic quartz back: '26 12 30 */
        out[0] = '\'';
        out[1] = (char)('0' + y2 / 10u);
        out[2] = (char)('0' + y2 % 10u);
        out[3] = ' ';
        out[4] = (char)('0' + mo / 10u);
        out[5] = (char)('0' + mo % 10u);
        out[6] = ' ';
        out[7] = (char)('0' + da / 10u);
        out[8] = (char)('0' + da % 10u);
        out[9] = '\0';
    }
}

int em_e2_apply_date_stamp(const EmE2Job *j) {
    if (!valid_job(j)) return -1;
    if (!j->cfg.enabled || j->cfg.date_style == EM_DATE_OFF) return 0;

    char text[16];
    format_date_str(text, &j->rtc_date, (EmE2DateStyle)j->cfg.date_style);
    size_t len = 0u;
    while (text[len]) len++;

    /* Scale proportionally to image height (~3.0% digit height, crisp at both 800p and 4024p) */
    int gh = (int)(j->height * 30u / 1000u);
    if (gh < 18) gh = 18;
    int gw = (gh * 56) / 100;
    int thick = gh / 8;
    if (thick < 2) thick = 2;
    int step = gw + (gw * 38) / 100;
    int space_step = (gw * 70) / 100;
    int glow_r = thick * 2 + 2;

    int total_w = 0;
    for (size_t i = 0u; i < len; i++) {
        total_w += (text[i] == ' ') ? space_step : (text[i] == '\'' ? (gw * 55) / 100 : step);
    }

    int margin_x = (int)(j->width * 48u / 1000u);
    int margin_y = (int)(j->height * 52u / 1000u);
    int base_x = (int)j->width - margin_x - total_w;
    int base_y = (int)j->height - margin_y - gh;
    if (base_x < glow_r + 2) base_x = glow_r + 2;
    if (base_y < glow_r + 2) base_y = glow_r + 2;

    /* Authentic quartz orange-red LED in full-range BT.601 YCbCr:
     * Core (#FF7E24): Y=156, Cb=62, Cr=206
     * Outer phosphor halo (#FF360A): Y=108, Cb=74, Cr=236 */
    int cur_x = base_x;
    for (size_t i = 0u; i < len; i++) {
        char ch = text[i];
        int adv = (ch == ' ') ? space_step : (ch == '\'' ? (gw * 55) / 100 : step);
        if (ch != ' ') {
            int cw = (ch == '\'') ? (gw * 45) / 100 : gw;
            int y0 = clamp_idx(base_y - glow_r, (int)j->height);
            int y1 = clamp_idx(base_y + gh + glow_r, (int)j->height);
            int x0 = clamp_idx(cur_x - glow_r, (int)j->width) & ~1;
            int x1 = (clamp_idx(cur_x + cw + glow_r, (int)j->width) + 1) & ~1;
            if (x1 > (int)j->width) x1 = (int)j->width;

            int halo_r2 = glow_r * glow_r;
            for (int py = y0; py < y1; py++) {
                uint8_t *y_row  = j->y  + (size_t)py * j->width;
                uint8_t *uv_row = j->uv + (size_t)py * j->width;
                int ly = py - base_y;
                for (int px = x0; px < x1; px += 2) {
                    int core_a[2] = {0, 0};
                    int halo_a[2] = {0, 0};
                    for (int k = 0; k < 2; k++) {
                        int lx = (px + k) - cur_x;
                        /* Slight 1:8 retro italic slant on LED digits */
                        int slant_x = lx + (ly - gh / 2) / 10;
                        uint32_t d2 = glyph_led_dist2(ch, slant_x, ly, cw, gh, thick);
                        if (d2 == 0u) {
                            core_a[k] = 235;
                            halo_a[k] = 255;
                        } else if (d2 <= 2u) {
                            core_a[k] = 170;
                            halo_a[k] = 220;
                        } else if ((int)d2 < halo_r2) {
                            int rem = halo_r2 - (int)d2;
                            halo_a[k] = (rem * 165) / halo_r2;
                        }
                        if (halo_a[k] > 0) {
                            int y_cur = (int)y_row[px + k];
                            /* Additive phosphor glow + core lift */
                            int y_glow = y_cur + ((halo_a[k] * 48) >> 8);
                            if (core_a[k] > 0) {
                                int y_target = 212; /* Bright glowing amber-orange core */
                                y_glow = (y_glow * (255 - core_a[k]) + y_target * core_a[k] + 127) / 255;
                            }
                            y_row[px + k] = clamp_u8(y_glow);
                        }
                    }
                    int ca = (core_a[0] + core_a[1] + 1) >> 1;
                    int ha = (halo_a[0] + halo_a[1] + 1) >> 1;
                    if (ha > 0) {
                        int cb = (int)uv_row[px];
                        int cr = (int)uv_row[px + 1];
                        /* Outer crimson-orange halo */
                        cb = (cb * (255 - ha / 2) + 72 * (ha / 2) + 127) / 255;
                        cr = (cr * (255 - ha * 3 / 4) + 236 * (ha * 3 / 4) + 127) / 255;
                        /* Inner vivid orange-red core */
                        if (ca > 0) {
                            cb = (cb * (255 - ca) + 58 * ca + 127) / 255;
                            cr = (cr * (255 - ca) + 216 * ca + 127) / 255;
                        }
                        uv_row[px]     = clamp_u8(cb);
                        uv_row[px + 1] = clamp_u8(cr);
                    }
                }
            }
        }
        cur_x += adv;
    }
    return 0;
}

int em_e2_run_full(const EmE2Job *j) {
    if (!valid_job(j)) return -1;
    int rc = em_e2_prepare(j);
    if (rc != 0) return rc;
    uint32_t total_stripes = (j->height + EM_E2_STRIPE_ROWS - 1u) / EM_E2_STRIPE_ROWS;
    for (uint32_t s = 0u; s < total_stripes; s++) {
        rc = em_e2_process_stripe(j, s);
        if (rc != 0) return rc;
    }
    return em_e2_apply_date_stamp(j);
}

/* ---------------------------------------------------------------------------
 * Stage 4: 32-Slot Demand-Loaded EMULORA/<name>.2A Catalog & Canonical 2A51 Validator
 * --------------------------------------------------------------------------- */
uint32_t em_e2_crc32(const uint8_t *data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0u; i < len; i++) {
        crc ^= (uint32_t)data[i];
        for (unsigned b = 0u; b < 8u; b++) {
            uint32_t mask = -(crc & 1u);
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

static uint16_t rd16_le(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd32_le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

bool em_e2_validate_2a51(const uint8_t *blob, size_t len, EmE2Table2A *out_table) {
    if (!blob || len != EM_E2_2A51_FILE_SZ) return false;
    uint32_t magic = rd32_le(blob);
    uint32_t body_sz = rd32_le(blob + 4u);
    uint32_t crc = rd32_le(blob + 8u);
    if (magic != EM_E2_2A51_MAGIC || body_sz != EM_E2_2A51_BODY_SZ) return false;
    if (em_e2_crc32(blob + 12u, EM_E2_2A51_BODY_SZ) != crc) return false;

    const uint8_t *b = blob + 12u;
    EmE2Table2A t;
    t.control = rd16_le(b);
    for (unsigned i = 0u; i < 9u; i++) {
        t.matrix[i] = rd16_le(b + 2u * (1u + i));
        if (t.matrix[i] > 8191u) return false;
    }
    for (unsigned i = 0u; i < 6u; i++) {
        for (unsigned j = 0u; j < 32u; j++) {
            uint16_t v = rd16_le(b + 2u * (10u + i * 32u + j));
            if (v > 1023u) return false;
            t.h[i][j] = v;
        }
    }
    for (unsigned i = 0u; i < 3u; i++) {
        for (unsigned j = 0u; j < 65u; j++) {
            uint16_t v = rd16_le(b + 2u * (202u + i * 65u + j));
            if (v > 4095u || (j > 0u && v < t.rgb[i][j - 1u])) return false;
            t.rgb[i][j] = v;
        }
    }
    if (out_table) byte_copy(out_table, &t, sizeof(t));
    return true;
}

static char to_upper_ch(char c) {
    return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
}

static bool str_less_ci(const char *a, const char *b) {
    while (*a && to_upper_ch(*a) == to_upper_ch(*b)) { a++; b++; }
    return to_upper_ch(*a) < to_upper_ch(*b);
}

void em_e2_catalog_init(EmE2RecipeCatalog *cat) {
    if (!cat) return;
    uint8_t *p = (uint8_t *)cat;
    for (size_t i = 0u; i < sizeof(*cat); i++) p[i] = 0u;
}

bool em_e2_catalog_add(EmE2RecipeCatalog *cat, const char *filename,
                       const uint8_t *blob, size_t len) {
    if (!cat || !filename || !blob || cat->count >= EM_E2_RECIPE_LIMIT) return false;
    EmE2Table2A parsed;
    if (!em_e2_validate_2a51(blob, len, &parsed)) return false;

    size_t flen = 0u;
    while (filename[flen] && flen < EM_E2_RECIPE_NAME - 1u) flen++;
    if (flen < 4u || filename[flen] != '\0') return false;
    if (filename[flen - 3u] != '.' || filename[flen - 2u] != '2' ||
        to_upper_ch(filename[flen - 1u]) != 'A') return false;

    EmE2RecipeMeta m;
    uint8_t *mp = (uint8_t *)&m;
    for (size_t i = 0u; i < sizeof(m); i++) mp[i] = 0u;
    for (size_t i = 0u; i <= flen; i++) m.filename[i] = filename[i];

    /* Build clean display title (strip leading NN_ prefix and .2A suffix) */
    size_t start = (flen > 6u && filename[0] >= '0' && filename[0] <= '9' &&
                    filename[1] >= '0' && filename[1] <= '9' && filename[2] == '_') ? 3u : 0u;
    size_t out_n = 0u;
    for (size_t i = start; i < flen - 3u && out_n < EM_E2_RECIPE_NAME - 1u; i++) {
        char c = filename[i];
        m.title[out_n++] = (c == '_') ? ' ' : c;
    }
    m.title[out_n] = '\0';
    m.name_crc = em_e2_crc32((const uint8_t *)filename, flen);
    m.data_crc = rd32_le(blob + 8u);
    if (flen == 6u && to_upper_ch(filename[0]) == 'C' &&
        filename[1] == '0' && filename[2] >= '1' && filename[2] <= '9') {
        m.c_slot_bind = (uint8_t)(filename[2] - '0');
    }
    m.valid = 1u;

    /* Insertion sort by filename (case-insensitive) */
    uint32_t pos = cat->count;
    while (pos > 0u && str_less_ci(m.filename, cat->entries[pos - 1u].filename)) {
        byte_copy(&cat->entries[pos], &cat->entries[pos - 1u], sizeof(m));
        pos--;
    }
    byte_copy(&cat->entries[pos], &m, sizeof(m));
    cat->count++;
    if (!cat->active_loaded || pos == 0u) {
        byte_copy(&cat->active_table, &parsed, sizeof(parsed));
        cat->active_index = 0u;
        cat->active_loaded = 1u;
    }
    return true;
}
