/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#include "emulora15_mipu.h"
#ifdef Z5_V060
#include "unlocks_cfg.h"
#endif

_Static_assert(sizeof(Em15Table) == 794u, "Em15Table must match 2A51 794-byte body");

const uint16_t em15_dual_y_offsets[EM15_DUAL_SLOTS] = {
    0x318u,                                         /* M1 */
    0x388u, 0x398u, 0x3a8u, 0x3b8u, 0x3c8u, 0x3d8u, /* H Set 0 (even flags 0,2,4,6,8,10) */
    0x390u, 0x3a0u, 0x3b0u, 0x3c0u, 0x3d0u, 0x3e0u, /* H Set 1 (odd flags  1,3,5,7,9,11) */
    0x3f8u, 0x400u, 0x408u                          /* RGB 65-knot curves */
};

const uint8_t em15_dual_lane_bytes[EM15_DUAL_SLOTS] = {
    20u,
    64u, 64u, 64u, 64u, 64u, 64u,
    64u, 64u, 64u, 64u, 64u, 64u,
    130u, 130u, 130u
};

/* Verified directly against Z5II C 1.20 NOR image 0x44B5C290. */
const uint8_t em15_axis_order[EM15_SECTORS] = {
    0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u,
    16u, 15u, 14u, 13u, 12u, 11u, 10u, 9u,
    8u, 25u, 26u, 27u, 28u, 29u, 30u, 31u,
    24u, 23u, 22u, 21u, 20u, 19u, 18u, 17u
};

const int32_t em15_axis_edge[EM15_SECTORS + 1u] = {
    0, 8157, 9443, 12606, 16384, 20162, 23325, 24611,
    32768, 40925, 42211, 45373, 49152, 52930, 56094, 57379,
    65536, 73694, 74979, 78142, 81920, 85698, 88861, 90146,
    98304, 106461, 107747, 110910, 114688, 118466, 121630, 122916,
    131072
};

static inline int32_t sign_ext(uint32_t raw, uint32_t sign_bit) {
    return (int32_t)(raw & (sign_bit - 1u)) - (int32_t)(raw & sign_bit);
}

static inline int32_t clamp_i32(int32_t v, int32_t lo, int32_t hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static inline int32_t mix_pct_round(int32_t a, int32_t b, int32_t pct) {
    int32_t num = a * (100 - pct) + b * pct;
    return (num + (num < 0 ? -50 : 50)) / 100;
}

static inline int32_t div_round_i64(int64_t num, int64_t den) {
    return num >= 0 ? (int32_t)((num + den / 2) / den) : (int32_t)((num - den / 2) / den);
}

int em15_validate_table(const Em15Table *t) {
    if (!t) return 0;
    for (uint32_t i = 0u; i < EM15_M1_LANES; i++)
        if (t->matrix[i] > 8191u) return 0;
    for (uint32_t r = 0u; r < EM15_H_LANES; r++)
        for (uint32_t k = 0u; k < EM15_SECTORS; k++)
            if (t->h[r][k] > 1023u) return 0;
    for (uint32_t c = 0u; c < EM15_RGB_LANES; c++)
        for (uint32_t j = 0u; j < EM15_RGB_KNOTS; j++) {
            uint16_t v = t->rgb[c][j];
            if (v > EM15_MAX_CODE12 || (j > 0u && v < t->rgb[c][j - 1u])) return 0;
        }
    return 1;
}

int em15_is_zero_chroma_table(const Em15Table *film) {
    if (!film) return 0;
    for (uint32_t r = 0u; r < 4u; r++)
        for (uint32_t k = 0u; k < EM15_SECTORS; k++)
            if ((film->h[r][k] & 1023u) != 0u) return 0;
    return 1;
}

void em15_pav_monotone_rgb65(const int32_t in[EM15_RGB_KNOTS],
                             uint16_t out[EM15_RGB_KNOTS],
                             int strict,
                             int anchor_ends) {
    int64_t bsum[EM15_RGB_KNOTS];
    int32_t bcnt[EM15_RGB_KNOTS];
    int32_t bend[EM15_RGB_KNOTS];
    int32_t top = 0;

    for (int32_t i = 0; i < (int32_t)EM15_RGB_KNOTS; i++) {
        int32_t v = clamp_i32(in[i], 0, (int32_t)EM15_MAX_CODE12);
        if (strict) v -= i;
        bsum[top] = (int64_t)v;
        bcnt[top] = 1;
        bend[top] = i;
        top++;
        while (top >= 2 && bsum[top - 2] * (int64_t)bcnt[top - 1] >
                           bsum[top - 1] * (int64_t)bcnt[top - 2]) {
            bsum[top - 2] += bsum[top - 1];
            bcnt[top - 2] += bcnt[top - 1];
            bend[top - 2] = bend[top - 1];
            top--;
        }
    }

    int32_t idx = 0;
    for (int32_t b = 0; b < top; b++) {
        int32_t mean = div_round_i64(bsum[b], (int64_t)bcnt[b]);
        while (idx <= bend[b]) {
            int32_t y = strict ? (mean + idx) : mean;
            int32_t hi = strict ? ((int32_t)EM15_MAX_CODE12 - ((int32_t)EM15_RGB_KNOTS - 1 - idx))
                                : (int32_t)EM15_MAX_CODE12;
            out[idx] = (uint16_t)clamp_i32(y, strict ? idx : 0, hi);
            idx++;
        }
    }

    if (anchor_ends) {
        out[0] = 0u;
        out[EM15_RGB_KNOTS - 1u] = (uint16_t)EM15_MAX_CODE12;
    }
    if (strict) {
        for (int32_t i = 1; i < (int32_t)EM15_RGB_KNOTS; i++) {
            int32_t minv = (int32_t)out[i - 1] + 1;
            int32_t maxv = (int32_t)EM15_MAX_CODE12 - ((int32_t)EM15_RGB_KNOTS - 1 - i);
            out[i] = (uint16_t)clamp_i32((int32_t)out[i], minv, maxv);
        }
        if (anchor_ends) {
            out[0] = 0u;
            out[EM15_RGB_KNOTS - 1u] = (uint16_t)EM15_MAX_CODE12;
        }
    } else {
        for (int32_t i = 1; i < (int32_t)EM15_RGB_KNOTS; i++)
            if (out[i] < out[i - 1]) out[i] = out[i - 1];
    }
}

static int32_t pchip_slope_q10(const uint16_t row[EM15_RGB_KNOTS], int32_t k) {
    if (k <= 0 || k >= (int32_t)(EM15_RGB_KNOTS - 1u)) {
        int32_t d0 = (k <= 0) ? ((int32_t)(row[1] & 4095u) - (int32_t)(row[0] & 4095u))
                              : ((int32_t)(row[64] & 4095u) - (int32_t)(row[63] & 4095u));
        int32_t d1 = (k <= 0) ? ((int32_t)(row[2] & 4095u) - (int32_t)(row[1] & 4095u))
                              : ((int32_t)(row[63] & 4095u) - (int32_t)(row[62] & 4095u));
        if (d0 == 0) return 0;
        int32_t m = (3 * d0 - d1) * 512;
        if ((m > 0 && d0 < 0) || (m < 0 && d0 > 0)) return 0;
        int32_t lim = 3 * d0 * 1024;
        if (d0 > 0) return clamp_i32(m, 0, lim);
        return (d1 >= 0 && m < lim) ? lim : m;
    }
    int32_t dl = (int32_t)(row[k] & 4095u) - (int32_t)(row[k - 1] & 4095u);
    int32_t dr = (int32_t)(row[k + 1] & 4095u) - (int32_t)(row[k] & 4095u);
    if (dl <= 0 || dr <= 0) return 0;
    int32_t m = div_round_i64(2LL * (int64_t)dl * (int64_t)dr * 1024LL, (int64_t)dl + (int64_t)dr);
    int32_t lim = 3 * (dl < dr ? dl : dr) * 1024;
    return m > lim ? lim : m;
}

int32_t em15_pchip_eval_rgb65(const uint16_t row[EM15_RGB_KNOTS], uint32_t x) {
    if (x == 0u) return (int32_t)(row[0] & 4095u);
    if (x >= EM15_MAX_CODE12) return (int32_t)(row[64] & 4095u);
    uint32_t k = x >> 6, r = x & 63u;
    if (r == 0u) return (int32_t)(row[k] & 4095u);
    int32_t y0 = (int32_t)(row[k] & 4095u);
    int32_t y1 = (int32_t)(row[k + 1u] & 4095u);
    if (y0 == y1) return y0;
    int32_t t = (int32_t)(r << 6);
    int32_t t2 = (int32_t)(((int64_t)t * t + 2048) >> 12);
    int32_t t3 = (int32_t)(((int64_t)t2 * t + 2048) >> 12);
    int32_t h00 = 2 * t3 - 3 * t2 + 4096;
    int32_t h10 = t3 - 2 * t2 + t;
    int32_t h01 = -2 * t3 + 3 * t2;
    int32_t h11 = t3 - t2;
    int32_t m0 = pchip_slope_q10(row, (int32_t)k);
    int32_t m1 = pchip_slope_q10(row, (int32_t)(k + 1u));
    int64_t acc = ((int64_t)h00 * y0 + (int64_t)h01 * y1) * 1024LL
                + (int64_t)h10 * m0 + (int64_t)h11 * m1;
    int32_t val = div_round_i64(acc, 1LL << 22);
    return clamp_i32(val, y0 < y1 ? y0 : y1, y0 > y1 ? y0 : y1);
}

int32_t em15_linear_eval_rgb65(const uint16_t row[EM15_RGB_KNOTS], uint32_t x) {
    if (x >= EM15_MAX_CODE12) return (int32_t)(row[64] & 4095u);
    uint32_t k = x >> 6, r = x & 63u;
    int32_t y0 = (int32_t)(row[k] & 4095u);
    int32_t y1 = (int32_t)(row[k + 1u] & 4095u);
    return (y0 * (int32_t)(64u - r) + y1 * (int32_t)r + 32) >> 6;
}

int32_t em15_light_less_q10(int32_t v, int32_t rolloff_q10) {
    const int32_t knee = 2867;
    const int32_t span = (int32_t)EM15_MAX_CODE12 - knee;
    v = clamp_i32(v, 0, (int32_t)EM15_MAX_CODE12);
    if (v <= knee || rolloff_q10 <= 0) return v;
    if (rolloff_q10 > 1024) rolloff_q10 = 1024;
    int32_t d = v - knee;
    int64_t num = (int64_t)d * (int64_t)(span - d) * (int64_t)rolloff_q10 * 358LL;
    int32_t pull = div_round_i64(num, (int64_t)span * 1024LL * 1024LL);
    return clamp_i32(v - pull, knee, (int32_t)EM15_MAX_CODE12);
}

static int32_t tone_warmth_curve(int32_t v, uint32_t ch, uint32_t tone, int32_t warmth) {
    int32_t bell = v * ((int32_t)EM15_MAX_CODE12 - v) / (int32_t)EM15_MAX_CODE12;
    if (tone == 1u) v += bell * ((int32_t)EM15_MAX_CODE12 - v) / 16384;
    else if (tone == 2u) v -= (v - 2048) * bell / 6144;
    else if (tone == 3u) v += (v - 2048) * bell / 4096;
    if (ch != 1u && warmth != 0) v += (ch == 0u ? warmth : -warmth) * bell / 32;
    return clamp_i32(v, 0, (int32_t)EM15_MAX_CODE12);
}

void em15_cpxs_compose(Em15Table *out,
                       const Em15Table *native,
                       const Em15Table *film,
                       int pct,
                       int zero_chroma) {
    int32_t strength = clamp_i32(pct, 0, 100);
    for (uint32_t i = 0u; i < EM15_SECTORS; i++) {
        uint32_t k = em15_axis_order[i];
        int32_t a[EM15_H_LANES], b[EM15_H_LANES];
        for (uint32_t r = 0u; r < EM15_H_LANES; r++)
            a[r] = sign_ext(native->h[r][k], 512u);

        int32_t x = em15_axis_edge[i] % 32768;
        int32_t u = (i < 8u) ? (32768 - x) : (i < 16u) ? (-x) : (i < 24u) ? (x - 32768) : x;
        int32_t v = (i < 8u) ? x : (i < 16u) ? (32768 - x) : (i < 24u) ? (-x) : (x - 32768);
        int32_t cb = a[0] * u + a[1] * v;
        int32_t cr = a[2] * u + a[3] * v;
        int32_t ax = cb < 0 ? -cb : cb;
        int32_t ay = cr < 0 ? -cr : cr;
        int32_t sum = ax + ay;
        int32_t key = sum ? div_round_i64((int64_t)ay * 32768LL, (int64_t)sum) : 0;
        if (cb < 0) key = 65536 - key;
        if (cr < 0 && key > 0) key = 131072 - key;

        uint32_t j = 0u;
        for (uint32_t bit = 16u; bit > 0u; bit >>= 1)
            if (em15_axis_edge[j + bit] <= key) j += bit;
        if (j >= EM15_SECTORS) j = EM15_SECTORS - 1u;
        int32_t span = em15_axis_edge[j + 1u] - em15_axis_edge[j];
        int32_t w = clamp_i32(span ? div_round_i64((int64_t)(key - em15_axis_edge[j]) * 256LL, (int64_t)span) : 0, 0, 256);

        uint32_t k0 = em15_axis_order[j];
        uint32_t k1 = em15_axis_order[(j + 1u) & 31u];
        for (uint32_t r = 0u; r < EM15_H_LANES; r++) {
            int32_t lo = sign_ext(film->h[r][k0], 512u);
            int32_t hi = sign_ext(film->h[r][k1], 512u);
            b[r] = (lo * (256 - w) + hi * w + 128) >> 8;
        }

        for (uint32_t r = 0u; r < EM15_H_LANES; r++) {
            int32_t t;
            if (zero_chroma && r < 4u) t = 0;
            else if (zero_chroma && r >= 4u) t = sign_ext(film->h[r][k], 512u) + a[r];
            else {
                t = (b[r & ~1u] * a[r & 1u] + b[r | 1u] * a[2u + (r & 1u)] + 128) >> 8;
                if (r >= 4u) t += a[r];
            }
            int32_t mixed = mix_pct_round(a[r], t, strength);
            if (zero_chroma && strength == 100 && r < 4u) mixed = 0;
            out->h[r][k] = (uint16_t)((uint32_t)clamp_i32(mixed, -512, 511) & 1023u);
        }
    }
}

void em15_synth(Em15Table *out,
                const Em15Table *native,
                const Em15Table *film,
                const Em15SynthOpts *opts) {
    if (!out || !native || !film || !opts) return;
    if (opts->strength_pct == 0u) {
        const uint16_t *s = &native->control;
        uint16_t *d = &out->control;
        for (uint32_t i = 0u; i < EM15_TABLE_WORDS; i++) d[i] = s[i];
        return;
    }
    int32_t strength = opts->strength_pct >= 100u ? 100 : (int32_t)opts->strength_pct;
    int32_t warmth = clamp_i32((int32_t)opts->warmth, -2, 2);
    int zero_chroma = opts->zero_chroma ? 1 : em15_is_zero_chroma_table(film);
    int rolloff = clamp_i32((int32_t)opts->light_less_q10, 0, 1024);
    int use_pchip = opts->use_pchip ? 1 : 0;

    out->control = native->control;
    for (uint32_t i = 0u; i < EM15_M1_LANES; i++) {
        if (film->control != 0u && film->control != EM15_CTRL_BW) {
            int32_t a = sign_ext(native->matrix[i], 4096u);
            int32_t b = sign_ext(film->matrix[i], 4096u);
            out->matrix[i] = (uint16_t)((uint32_t)mix_pct_round(a, b, strength) & 8191u);
        } else {
            out->matrix[i] = native->matrix[i];
        }
    }

    em15_cpxs_compose(out, native, film, strength, zero_chroma);

    int32_t work[EM15_RGB_LANES][EM15_RGB_KNOTS];
    for (uint32_t c = 0u; c < EM15_RGB_LANES; c++) {
        for (uint32_t j = 0u; j < EM15_RGB_KNOTS; j++) {
            uint32_t nx = (uint32_t)(native->rgb[c][j] & 4095u);
            int32_t fe = use_pchip ? em15_pchip_eval_rgb65(film->rgb[c], nx)
                                   : em15_linear_eval_rgb65(film->rgb[c], nx);
            if (rolloff > 0) fe = em15_light_less_q10(fe, rolloff);
            work[c][j] = mix_pct_round((int32_t)nx, tone_warmth_curve(fe, c, opts->tone, warmth), strength);
        }
    }

    if (zero_chroma && strength == 100 && warmth == 0) {
        int32_t mono[EM15_RGB_KNOTS];
        uint16_t mono_out[EM15_RGB_KNOTS];
        for (uint32_t j = 0u; j < EM15_RGB_KNOTS; j++)
            mono[j] = div_round_i64(4897LL * work[0][j] + 9621LL * work[1][j] + 1866LL * work[2][j], 16384LL);
        em15_pav_monotone_rgb65(mono, mono_out, 1, 1);
        for (uint32_t c = 0u; c < EM15_RGB_LANES; c++)
            for (uint32_t j = 0u; j < EM15_RGB_KNOTS; j++)
                out->rgb[c][j] = mono_out[j];
    } else {
        for (uint32_t c = 0u; c < EM15_RGB_LANES; c++)
            em15_pav_monotone_rgb65(work[c], out->rgb[c], 1, 1);
    }
}

void em15_publish_dual(uintptr_t y_base, const Em15Table *dst, int matrix_override) {
    if (!y_base || !dst) return;
    if (matrix_override)
        *(volatile uint64_t *)(y_base + em15_dual_y_offsets[0]) = (uint64_t)(uintptr_t)&dst->control;
    for (uint32_t r = 0u; r < EM15_H_LANES; r++) {
        uint64_t hp = (uint64_t)(uintptr_t)&dst->h[r][0];
        *(volatile uint64_t *)(y_base + em15_dual_y_offsets[1u + r]) = hp; /* Set 0 */
        *(volatile uint64_t *)(y_base + em15_dual_y_offsets[7u + r]) = hp; /* Set 1 */
    }
    for (uint32_t c = 0u; c < EM15_RGB_LANES; c++)
        *(volatile uint64_t *)(y_base + em15_dual_y_offsets[13u + c]) = (uint64_t)(uintptr_t)&dst->rgb[c][0];
}

uint32_t em15_crc32(const uint8_t *data, uint32_t len) {
#ifdef Z5_V060
    return unlocks_crc32(data, len);
#else
    uint32_t crc = 0xffffffffu;
    for (uint32_t i = 0u; i < len; i++) {
        crc ^= (uint32_t)data[i];
        for (uint32_t b = 0u; b < 8u; b++) {
            uint32_t mask = (uint32_t)-(int32_t)(crc & 1u);
            crc = (crc >> 1) ^ (0xedb88320u & mask);
        }
    }
    return ~crc;
#endif
}
